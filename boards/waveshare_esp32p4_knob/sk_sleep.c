/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_sleep.c – Prozessorschlaf im Standby (Light-Sleep).
 *
 * Bisher lief der Prozessor im Standby nur langsamer und schickte dem Display ununterbrochen Bilder. Jetzt
 * schläft er, sobald die Oberfläche es erlaubt (ui_doze: Akkubetrieb, Funk aus, Bild steht):
 *
 *   1. LVGL anhalten, Bilddatenstrom und DSI-Verbindung abbauen (sk_board_link_down).
 *   2. Mit Uhr: das Bild der Uhr in den Speicher des Displays schreiben; das Display zeigt es allein weiter.
 *   3. Light-Sleep. Programm und Speicher bleiben erhalten, alle Tasks stehen still. Einmal je Minute kurz wach:
 *      Akku, automatisches Ausschalten, Uhr neu zeichnen (nur Geändertes geht ans Display).
 *   4. Drehring, Berührung, Taste oder Anheben: Verbindung neu, LVGL läuft weiter, dann erst bekommt die
 *      Oberfläche die Eingabe, als hätte sie nie geschlafen.
 *
 * Die GPIO-Interrupts melden im Betrieb Flanken; aus dem Schlaf wecken nur Pegel. Deshalb stellt nap() die Pins
 * davor um und danach zurück. Die Flanke, die geweckt hat, sieht kein Interrupt: sie wird nachgereicht.
 *
 * Zeit: Im Schlaf läuft die Systemzeit über einen ungenauen RC-Takt weiter, und ohne Funk stellt sie niemand
 * nach. Der Uhren-Chip PCF85063A (Quarz) dient als Maßstab: vor dem Schlaf gestellt, danach verglichen.
 *
 * Der Task braucht viel Stack (LVGL rastert Schriften darauf), also PSRAM; der Schlaf selbst braucht einen
 * Stack im internen RAM und läuft deshalb über sk_flash_call().
 */
#include "sk_sleep.h"

#include "sdkconfig.h"

#if CONFIG_SOKNOB_SLEEP_STANDBY

#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "sk_board.h"
#include "sk_button.h"
#include "sk_imu.h"
#include "sk_knob.h"
#include "sk_ota.h"
#include "sk_pm.h"
#include "sk_settings.h"
#include "sk_wifi.h"
#include "ui.h"

static const char *TAG = "sk_sleep";

#define PIN_CW    GPIO_NUM_20
#define PIN_CCW   GPIO_NUM_21
#define PIN_KEY   GPIO_NUM_2  /* gedrückt HIGH */
#define PIN_TOUCH GPIO_NUM_26 /* INT des Touch, bei Berührung LOW */
#define PIN_IMU   GPIO_NUM_4  /* INT1 des Lagesensors, bei Bewegung HIGH */

#define N          SK_BOARD_LCD_RES
#define IMG_BYTES  (N * N * 2)
#define CHECK_MS   300     /* so oft fragen, ob geschlafen werden darf */
#define DARK_NAP_S 60      /* „Display aus“: so oft nach Akku und Ausschalten sehen */
#define IMU_QUIET_S 2      /* Sensor meldet noch Bewegung: so lange nicht durch ihn wecken lassen */

typedef enum { WAKE_TIME, WAKE_CW, WAKE_CCW, WAKE_TOUCH, WAKE_KEY, WAKE_MOTION } wake_t;

static TaskHandle_t s_task;
static volatile bool s_allow;

/* ------------------------------------------------------------------ Schlaf */

typedef struct {
    int64_t us;
    bool motion; /* Lagesensor darf wecken */
    bool touch;  /* Touch darf wecken (false: sein Chip schläft, der Pegel an INT sagt dann nichts) */
    esp_err_t err;
    wake_t why;
} nap_t;

static const struct {
    gpio_num_t pin;
    gpio_int_type_t wake, normal;
    wake_t why;
} PINS[] = {
    {PIN_CW, GPIO_INTR_LOW_LEVEL, GPIO_INTR_ANYEDGE, WAKE_CW},
    {PIN_CCW, GPIO_INTR_LOW_LEVEL, GPIO_INTR_ANYEDGE, WAKE_CCW},
    {PIN_KEY, GPIO_INTR_HIGH_LEVEL, GPIO_INTR_ANYEDGE, WAKE_KEY},
    {PIN_TOUCH, GPIO_INTR_LOW_LEVEL, GPIO_INTR_NEGEDGE, WAKE_TOUCH},
    {PIN_IMU, GPIO_INTR_HIGH_LEVEL, GPIO_INTR_POSEDGE, WAKE_MOTION},
};
#define N_PINS (sizeof PINS / sizeof PINS[0])

static bool may_wake(const nap_t *n, size_t i)
{
    return (PINS[i].why != WAKE_MOTION || n->motion) && (PINS[i].why != WAKE_TOUCH || n->touch);
}

static bool pin_active(size_t i)
{
    return gpio_get_level(PINS[i].pin) == (PINS[i].wake == GPIO_INTR_HIGH_LEVEL);
}

static void nap(void *arg)
{
    nap_t *n = arg;
    for (size_t i = 0; i < N_PINS; i++) {
        gpio_intr_disable(PINS[i].pin);
        if (may_wake(n, i)) gpio_wakeup_enable(PINS[i].pin, PINS[i].wake);
    }
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    esp_sleep_enable_timer_wakeup((uint64_t)n->us);
    esp_sleep_enable_gpio_wakeup();
    n->err = esp_light_sleep_start();
    n->why = WAKE_TIME;
    if (n->err == ESP_OK && (esp_sleep_get_wakeup_causes() & BIT(ESP_SLEEP_WAKEUP_GPIO))) {
        /* Reihenfolge der Tabelle: eine Bedienung zählt mehr als die Bewegung, die sie auslöst. Kein Pin mehr
         * aktiv (sehr kurzer Impuls): war der Touch, der pulst; die anderen halten länger. */
        n->why = n->touch ? WAKE_TOUCH : WAKE_TIME;
        for (size_t i = 0; i < N_PINS; i++) {
            if (!may_wake(n, i) || !pin_active(i)) continue;
            n->why = PINS[i].why;
            break;
        }
    }
    for (size_t i = 0; i < N_PINS; i++) {
        gpio_wakeup_disable(PINS[i].pin);
        gpio_set_intr_type(PINS[i].pin, PINS[i].normal);
        gpio_intr_enable(PINS[i].pin);
    }
}

/* ------------------------------------------------------------------ Uhren-Chip PCF85063A */

static i2c_master_dev_handle_t s_rtc;
static bool s_rtc_set;

static bool rtc_wr(const uint8_t *d, size_t n)
{
    return i2c_master_transmit(s_rtc, d, n, 20) == ESP_OK;
}

static void rtc_open(void)
{
    i2c_master_bus_handle_t bus = sk_board_i2c_bus();
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7, .device_address = 0x51, .scl_speed_hz = 400000};
    if (!bus || i2c_master_probe(bus, 0x51, 20) != ESP_OK || i2c_master_bus_add_device(bus, &cfg, &s_rtc) != ESP_OK) {
        s_rtc = NULL;
        ESP_LOGW(TAG, "Uhren-Chip nicht gefunden – Uhr geht im Schlaf ungenau");
    }
}

/* Uhren-Chip nach der Systemzeit stellen (UTC, BCD) */
static void rtc_set(void)
{
    s_rtc_set = false;
    time_t t = time(NULL);
    struct tm tm;
    gmtime_r(&t, &tm);
    if (!s_rtc || tm.tm_year < 120) return; /* Uhr noch nie gestellt */
#define BCD(v) (uint8_t)(((v) / 10) << 4 | (v) % 10)
    const uint8_t stop[2] = {0x00, 0x20}, run[2] = {0x00, 0x00};
    const uint8_t d[8] = {0x04, BCD(tm.tm_sec), BCD(tm.tm_min), BCD(tm.tm_hour), BCD(tm.tm_mday),
                          (uint8_t)tm.tm_wday, BCD(tm.tm_mon + 1), BCD(tm.tm_year - 100)};
    s_rtc_set = rtc_wr(stop, 2) && rtc_wr(d, sizeof d);
    s_rtc_set = rtc_wr(run, 2) && s_rtc_set;
}

/* Systemzeit nachstellen, wenn sie 2 s oder mehr abweicht (der Chip zählt nur ganze Sekunden) */
static void rtc_check(void)
{
    uint8_t reg = 0x04, d[3];
    if (!s_rtc_set || i2c_master_transmit_receive(s_rtc, &reg, 1, d, 3, 20) != ESP_OK || (d[0] & 0x80)) return;
#define DEC(v) (((v) >> 4) * 10 + ((v) & 0x0F))
    struct timeval tv;
    gettimeofday(&tv, NULL);
    int diff = DEC(d[2] & 0x3F) * 3600 + DEC(d[1] & 0x7F) * 60 + DEC(d[0] & 0x7F) - (int)(tv.tv_sec % 86400);
    if (diff > 43200) diff -= 86400;
    if (diff < -43200) diff += 86400;
    if (diff > -2 && diff < 2) return;
    tv.tv_sec += diff;
    settimeofday(&tv, NULL);
    ESP_LOGW(TAG, "Uhr um %d s nachgestellt", diff);
}

/* ------------------------------------------------------------------ Bild der Uhr */

static uint16_t *s_img[2]; /* gezeigtes und neues Bild, gedreht wie das Panel */
static uint8_t *s_draw;    /* Zeichenpuffer für LVGL */
static lv_draw_buf_t s_buf;

static bool images_ready(void)
{
    if (s_draw) return true;
    for (int i = 0; i < 2; i++) {
        if (!s_img[i]) s_img[i] = heap_caps_malloc(IMG_BYTES, MALLOC_CAP_SPIRAM);
    }
    const uint32_t stride = lv_draw_buf_width_to_stride(N, LV_COLOR_FORMAT_RGB565);
    uint8_t *p = heap_caps_aligned_alloc(128, stride * N + 128, MALLOC_CAP_SPIRAM);
    if (!s_img[0] || !s_img[1] || !p ||
        lv_draw_buf_init(&s_buf, N, N, LV_COLOR_FORMAT_RGB565, stride, p, stride * N) != LV_RESULT_OK) {
        heap_caps_free(p);
        return false;
    }
    s_draw = p;
    return true;
}

/* Uhr zeichnen (unter der LVGL-Sperre) und wie der Adapter drehen; Zuordnung wie touch_rotate in sk_board.c */
static bool clock_image(uint16_t *out)
{
    if (!ui_doze_draw(&s_buf)) return false;
    const int stride = (int)(s_buf.header.stride / 2), rot = sk_board_rotation();
    const uint16_t *in = (const uint16_t *)s_buf.data;
    for (int y = 0; y < N; y++) {
        for (int x = 0; x < N; x++) {
            int sx = x, sy = y;
            if (rot == 90) sx = y, sy = N - 1 - x;
            else if (rot == 180) sx = N - 1 - x, sy = N - 1 - y;
            else if (rot == 270) sx = N - 1 - y, sy = x;
            *out++ = in[sy * stride + sx];
        }
    }
    return true;
}

/* ------------------------------------------------------------------ Ablauf */

static int64_t s_tick_us; /* bis hierher kennt LVGL die Zeit (sein Zeitgeber steht) */

static void ticks_catch_up(void)
{
    int64_t ms = (esp_timer_get_time() - s_tick_us) / 1000;
    s_tick_us += ms * 1000;
    lv_tick_inc((uint32_t)ms);
}

static ui_doze_t doze_now(void)
{
    sk_board_lock(-1);
    ui_doze_t d = ui_doze();
    sk_board_unlock();
    return d;
}

/* Darf es losgehen? Keine Taste gedrückt, kein Finger, Funkchip wirklich aus, bei „Display aus“ Panel im Schlaf */
static bool ready(ui_doze_t d)
{
    if (d == UI_DOZE_NO || !sk_wifi_radio_off() || sk_ota_busy()) return false;
    for (size_t i = 0; i < N_PINS; i++) {
        if (PINS[i].why != WAKE_MOTION && pin_active(i)) return false;
    }
    return d != UI_DOZE_DARK || sk_board_panel_asleep();
}

static int64_t until_minute_us(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (60 - tv.tv_sec % 60) * 1000000LL - tv.tv_usec + 20000;
}

static void doze(ui_doze_t mode)
{
    const bool clock = mode == UI_DOZE_CLOCK;
    int cur = 0;
    if (clock) {
        sk_board_lock(-1);
        bool ok = images_ready() && clock_image(s_img[0]);
        sk_board_unlock();
        if (!ok) {
            ESP_LOGE(TAG, "Bild der Uhr fehlt – kein Schlaf");
            vTaskDelay(pdMS_TO_TICKS(60000));
            return;
        }
    }
    if (!sk_board_link_down()) return;
    const int64_t t0 = esp_timer_get_time();
    int64_t awake = 0;
    s_tick_us = t0;
    if (clock) sk_board_hold_image(s_img[0], NULL);
    rtc_set();
    ESP_LOGW(TAG, "Prozessor schläft (%s)", clock ? "Uhr" : "dunkel");

    sk_board_lock(-1);
    const bool touch = clock || ui_touch_wanted(); /* zur Uhr gehört das Tippen dazu */
    sk_board_unlock();
    const bool touch_off = !touch && sk_board_touch_sleep(true);
    nap_t n = {.motion = true, .touch = !touch_off};
    int naps = 0;
    for (int64_t t = t0;; naps++) {
        sk_board_lock(-1);
        const bool lift = ui_motion_wanted();
        const int32_t left = ui_doze_left(); /* die Uhr geht vor der nächsten Minute aus */
        sk_board_unlock();
        const bool quiet = !gpio_get_level(PIN_IMU);
        n.motion = lift && quiet;
        n.us = clock ? until_minute_us() : DARK_NAP_S * 1000000LL;
        if (left >= 0 && n.us > left * 1000LL + 20000) n.us = left * 1000LL + 20000;
        if (lift && !quiet && n.us > IMU_QUIET_S * 1000000LL) n.us = IMU_QUIET_S * 1000000LL;
        awake += esp_timer_get_time() - t;
        n.err = ESP_FAIL;
        sk_flash_call(nap, &n);
        t = esp_timer_get_time();
        if (n.err != ESP_OK) { /* Weckgrund lag schon an */
            vTaskDelay(pdMS_TO_TICKS(20));
            n.why = WAKE_TIME;
        }
        if (n.why == WAKE_MOTION) {
            /* erst die verschlafene Zeit nachholen: Sonst gilt das Anheben als bis zu einer Minute alt, und die Oberfläche
             * geht gleich wieder schlafen */
            sk_board_lock(-1);
            ticks_catch_up();
            sk_board_unlock();
            sk_imu_check(); /* prüft die Lage und weckt die Oberfläche nur beim Anheben (bis ~1 s) */
        } else if (n.why != WAKE_TIME) {
            break;
        }
        rtc_check();
        sk_board_lock(-1);
        ticks_catch_up();
        bool redraw = ui_doze_tick();
        const bool stay = s_allow && ui_doze() == mode;
        redraw = redraw && stay && clock && clock_image(s_img[!cur]);
        sk_board_unlock();
        if (!stay) break;
        if (redraw) {
            sk_board_hold_image(s_img[!cur], s_img[cur]);
            cur = !cur;
        }
    }

    const int64_t t1 = esp_timer_get_time();
    if (touch_off) sk_board_touch_sleep(false);
    sk_pm_set_saving(false); /* voller Takt: sonst kommen die ersten Bilder zu spät beim Panel an (Unterlauf) */
    rtc_check();
    sk_board_lock(-1);
    ticks_catch_up();
    sk_board_unlock();
    if (!sk_board_link_up(clock ? s_img[cur] : NULL)) {
        esp_restart(); /* ohne Display unbedienbar */
    }
    if (n.why == WAKE_CW) sk_knob_woke(1);
    else if (n.why == WAKE_CCW) sk_knob_woke(-1);
    else if (n.why == WAKE_KEY) sk_button_woke((uint32_t)(t1 / 1000));
    else if (n.why == WAKE_TOUCH && sk_board_lock(-1)) {
        ui_doze_touch();
        sk_board_unlock();
    }
    if (n.why == WAKE_TIME) sk_pm_set_saving(s_allow); /* sonst senkt ihn der nächste Standby */
    static const char *const WHY[] = {"Zeit/Oberfläche", "Ring rechts", "Ring links", "Touch", "Taste", "Bewegung"};
    ESP_LOGW(TAG, "wach durch %s: %lld s geschlafen (%d-mal), dabei %lld ms wach; Bild nach %lld ms", WHY[n.why],
             (t1 - t0) / 1000000, naps + 1, awake / 1000, (esp_timer_get_time() - t1) / 1000);
}

static void task(void *arg)
{
    (void)arg;
    rtc_open();
    for (;;) {
        if (!s_allow) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        while (s_allow) {
            vTaskDelay(pdMS_TO_TICKS(CHECK_MS));
            ui_doze_t d = doze_now();
            if (ready(d)) doze(d);
        }
    }
}

void sk_sleep_start(void)
{
    static const gpio_num_t KEEP[] = {PIN_CW, PIN_CCW, PIN_KEY, PIN_TOUCH, PIN_IMU, GPIO_NUM_7, GPIO_NUM_8,
                                      GPIO_NUM_22, GPIO_NUM_23, GPIO_NUM_27, GPIO_NUM_29, GPIO_NUM_53, GPIO_NUM_54};
    /* Diese Pins behalten im Schlaf ihren Zustand: Eingaben, I2C, Motor, Reset von Touch und Display, Verstärker,
     * Funkchip (sonst startete der im Schlaf) */
    for (size_t i = 0; i < sizeof KEEP / sizeof KEEP[0]; i++) gpio_sleep_sel_dis(KEEP[i]);
    if (xTaskCreateWithCaps(task, "sleep", 32 * 1024, NULL, 4, &s_task, MALLOC_CAP_SPIRAM) != pdPASS)
        ESP_LOGE(TAG, "Task startet nicht – kein Prozessorschlaf");
}

void sk_sleep_allow(bool on)
{
    s_allow = on;
    if (s_task) xTaskNotifyGive(s_task);
}

#else

void sk_sleep_start(void) {}
void sk_sleep_allow(bool on) { (void)on; }

#endif
