/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_board.c – Display und Touch über den Board Manager an LVGL anbinden.
 *
 * Ablauf wie im Waveshare-Beispiel 15_lvgl_demo_v9: Gerät „display_lcd“ starten, LVGL-Adapter
 * einrichten, Display registrieren, dann „lcd_touch“ als Eingabegerät, zuletzt den LVGL-Task starten.
 */
#include "sk_board.h"
#include "sk_pm.h"
#include "sk_touch.h"

#include <stdio.h>
#include <string.h>

#include "dev_display_lcd.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_ldo_regulator.h"
#include "dev_lcd_touch.h"
#include "esp_board_manager.h"
#include "esp_check.h"
#include "esp_lcd_panel_io.h"
#include "esp_log.h"
#include "esp_lv_adapter.h"
#include "esp_system.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/axi_icm_ll.h"
#include "soc/mipi_dsi_bridge_struct.h"
#include "soc/mipi_dsi_host_struct.h"

static const char *TAG = "sk_board";

/* Gerätenamen aus der Board-Beschreibung von Waveshare */
#define DEV_LCD   "display_lcd"
#define DEV_TOUCH "lcd_touch"

/* CO5300: MIPI-DCS-Befehl „Write Display Brightness“ */
#define LCD_CMD_BRIGHTNESS 0x51

#define PER_LDO   "ldo_mipi"
#define PER_DSI   "dsi_display"

/* Verbindung zum Display. Im Prozessorschlaf wird sie abgebaut (sk_board_link_down) und danach neu angelegt;
 * s_link schützt sie gegen Zugriffe des Helligkeits-Tasks und des Wächters in dieser Zeit. Auch die Register
 * der DSI-Einheit dürfen nur gelesen werden, solange sie Takt hat. */
static struct {
    const dev_display_lcd_config_t *cfg;
    esp_ldo_channel_handle_t ldo;
    esp_lcd_dsi_bus_handle_t bus;
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_handle_t dpi; /* Bilddatenstrom; NULL = nur Befehle */
} s_lcd;
static SemaphoreHandle_t s_link;
static bool s_underrun_red;
static dev_lcd_touch_handles_t *s_touch;
static lv_display_t *s_disp;

/* Helligkeit im Hintergrund senden (Erklärung bei sk_board_set_level) */
#define LEVEL_GAP_MS    25
#define LEVEL_TASK_PRIO 2 /* unter LVGL (6) und Zeichenthreads (3) */
#define LINK_TRIES 3 /* so oft wird das Display nach dem Schlaf eingeschaltet, bevor das Gerät neu startet */
#define PANEL_OFF_AFTER_MS 2000 /* so lange Helligkeit 0, dann schläft das Panel (Strom sparen) */
static TaskHandle_t s_level_task;
static void level_task(void *arg);

esp_err_t sk_board_init(void)
{
    return esp_board_manager_prepare();
}

i2c_master_bus_handle_t sk_board_i2c_bus(void)
{
    /* Direkt beim Board-Manager nach dem Namen fragen: Ports durchprobieren (i2c_master_get_bus_handle)
     * schreibt für jeden nicht eingerichteten Port einen Fehler ins Log */
    void *bus = NULL;
    if (esp_board_manager_get_periph_handle("i2c_master", &bus) != ESP_OK) return NULL;
    return (i2c_master_bus_handle_t)bus;
}

static esp_err_t start_device(const char *name, void **handle)
{
    ESP_RETURN_ON_ERROR(esp_board_manager_init_device_by_name(name), TAG, "%s: Start fehlgeschlagen", name);
    return esp_board_manager_get_device_handle(name, handle);
}

/* Drehung: Einstellung „Ausrichtung“ im NVS, Vorgabe aus menuconfig („Bild drehen“) */
#define ROT_NS  "sk_board"
#define ROT_KEY "rotation"
static int s_rotation = -1;

int sk_board_rotation(void)
{
    if (s_rotation >= 0) return s_rotation;
    s_rotation = CONFIG_SOKNOB_DISPLAY_ROTATION;
    nvs_handle_t h;
    uint16_t v;
    /* Das Display startet vor dem WLAN: NVS hier schon öffnen (ein zweites nvs_flash_init schadet nicht;
     * ist der Bereich unbrauchbar, legt ihn sk_wifi neu an) */
    if (nvs_flash_init() == ESP_OK && nvs_open(ROT_NS, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u16(h, ROT_KEY, &v) == ESP_OK && (v == 0 || v == 90 || v == 180 || v == 270)) s_rotation = v;
        nvs_close(h);
    }
    return s_rotation;
}

void sk_board_set_rotation_and_restart(int degrees)
{
    nvs_handle_t h;
    if (nvs_open(ROT_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u16(h, ROT_KEY, (uint16_t)degrees);
        nvs_commit(h);
        nvs_close(h);
    } else {
        ESP_LOGE(TAG, "Drehung nicht gespeichert");
    }
    ESP_LOGI(TAG, "Drehung %d° gespeichert, Neustart", degrees);
    sk_board_set_level(0); /* Bild ausblenden statt hart abzuschneiden */
    vTaskDelay(pdMS_TO_TICKS(400));
    esp_restart();
}

/* Touch passend zur Drehung umrechnen. Die Board-Beschreibung spiegelt den Touch schon ab Werk in beiden
 * Achsen (das Touch-Panel sitzt um 180° gedreht); die Drehung kommt darauf (XOR), statt sie zu ersetzen.
 * Gegenüber den Bildkoordinaten (Umkehrung von display_coord_to_phy im Adapter; der Treiber spiegelt
 * erst, dann tauscht er x und y):
 *   90°: x spiegeln, tauschen;  180°: beide spiegeln;  270°: y spiegeln, tauschen
 * Am Gerät geprüft (19.12.): 90° und 180°. */
static void touch_rotate(esp_lcd_touch_handle_t tp, esp_lv_adapter_rotation_t rot)
{
    if (rot == ESP_LV_ADAPTER_ROTATE_0) return;
    bool mx = false, my = false, sw = false;
    esp_lcd_touch_get_mirror_x(tp, &mx);
    esp_lcd_touch_get_mirror_y(tp, &my);
    esp_lcd_touch_get_swap_xy(tp, &sw);
    bool flip_x = rot == ESP_LV_ADAPTER_ROTATE_90 || rot == ESP_LV_ADAPTER_ROTATE_180;
    bool flip_y = rot == ESP_LV_ADAPTER_ROTATE_270 || rot == ESP_LV_ADAPTER_ROTATE_180;
    esp_lcd_touch_set_mirror_x(tp, mx != flip_x);
    esp_lcd_touch_set_mirror_y(tp, my != flip_y);
    esp_lcd_touch_set_swap_xy(tp, sw != (rot != ESP_LV_ADAPTER_ROTATE_180));
    ESP_LOGI(TAG, "Bild um %d° gedreht (Touch ab Werk: Spiegel x %d, y %d, Tausch %d)", (int)rot, mx, my, sw);
}

static void underrun_apply(void);

/* Befehl ans Display; ohne Verbindung (Prozessorschlaf) verworfen */
static esp_err_t cmd(uint8_t c, const void *d, size_t n)
{
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (!s_link) return err;
    xSemaphoreTake(s_link, portMAX_DELAY);
    if (s_lcd.io) err = esp_lcd_panel_io_tx_param(s_lcd.io, c, d, n);
    xSemaphoreGive(s_link);
    return err;
}

/* Spannung, DSI-Bus und Befehlsweg anlegen (0,3–1 ms) */
static esp_err_t link_open(void)
{
    void *ldo_cfg = NULL, *dsi_cfg = NULL;
    ESP_RETURN_ON_ERROR(esp_board_manager_get_periph_config(PER_LDO, &ldo_cfg), TAG, "LDO-Beschreibung");
    ESP_RETURN_ON_ERROR(esp_board_manager_get_periph_config(PER_DSI, &dsi_cfg), TAG, "DSI-Beschreibung");
    if (!s_lcd.ldo) ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(ldo_cfg, &s_lcd.ldo), TAG, "LDO");
    if (!s_lcd.bus) ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(dsi_cfg, &s_lcd.bus), TAG, "DSI-Bus");
    if (!s_lcd.io)
        ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(s_lcd.bus, &s_lcd.cfg->sub_cfg.dsi.dbi_config, &s_lcd.io), TAG,
                            "Befehlsweg");
    return ESP_OK;
}

static void link_close(bool ldo_off)
{
    if (s_lcd.dpi) {
        if (s_lcd.cfg->sub_cfg.dsi.use_dma2d) esp_lcd_dpi_panel_disable_dma2d(s_lcd.dpi);
        esp_lcd_panel_del(s_lcd.dpi);
    }
    if (s_lcd.io) esp_lcd_panel_io_del(s_lcd.io);
    if (s_lcd.bus) esp_lcd_del_dsi_bus(s_lcd.bus);
    s_lcd.dpi = NULL;
    s_lcd.io = NULL;
    s_lcd.bus = NULL;
    if (ldo_off && s_lcd.ldo) {
        esp_ldo_release_channel(s_lcd.ldo);
        s_lcd.ldo = NULL;
    }
}

/* Bilddatenstrom starten; img (RGB565, wie das Panel es zeigt) steht im ersten Bild, sonst Schwarz */
static esp_err_t video_open(const uint16_t *img)
{
    const dev_display_lcd_dsi_sub_config_t *d = &s_lcd.cfg->sub_cfg.dsi;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_dpi(s_lcd.bus, &d->dpi_config, &s_lcd.dpi), TAG, "Bilddatenstrom");
    if (d->use_dma2d) ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_enable_dma2d(s_lcd.dpi), TAG, "DMA2D");
    /* Bei gedrehtem Bild ist Puffer 0 die Arbeitsfläche des Adapters: LVGL zeichnet dort ungedreht, gezeigt werden
     * nur 1 und 2. Der Treiber beginnt aber immer mit Puffer 0; beim Aufwachen stand die Uhr deshalb kurz falsch
     * herum. Also gleich mit Puffer 1 anfangen (draw_bitmap schaltet auf den übergebenen Puffer um). */
    const bool rotated = sk_board_rotation() != 0;
    void *fb = NULL, *fb1 = NULL;
    esp_err_t err = rotated ? esp_lcd_dpi_panel_get_frame_buffer(s_lcd.dpi, 2, &fb, &fb1)
                  : img     ? esp_lcd_dpi_panel_get_frame_buffer(s_lcd.dpi, 1, &fb) : ESP_OK;
    if (err != ESP_OK) fb = NULL;
    else if (rotated) fb = fb1;
    if (img && fb) memcpy(fb, img, SK_BOARD_LCD_RES * SK_BOARD_LCD_RES * 2);
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_lcd.dpi), TAG, "Bilddatenstrom starten");
    if (fb) esp_lcd_panel_draw_bitmap(s_lcd.dpi, 0, 0, SK_BOARD_LCD_RES, SK_BOARD_LCD_RES, fb); /* Cache schreiben */
    underrun_apply();
    return ESP_OK;
}

/* Erster Start: Reset, Startbefehle (sk_panel_init.c), dann der Bilddatenstrom. Nicht über den Board Manager:
 * Dessen CO5300-Treiber (2.0.2) löscht den Bilddatenstrom beim Abbauen doppelt. */
static esp_err_t panel_start(void)
{
    void *cfg = NULL;
    s_link = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_link, ESP_ERR_NO_MEM, TAG, "Sperre");
    ESP_RETURN_ON_ERROR(esp_board_manager_get_device_config(DEV_LCD, &cfg), TAG, "Display-Beschreibung");
    s_lcd.cfg = cfg;
    const gpio_num_t rst = s_lcd.cfg->sub_cfg.dsi.reset_gpio_num;
    const gpio_config_t io = {.pin_bit_mask = BIT64(rst), .mode = GPIO_MODE_OUTPUT};
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "Reset-Pin");
    ESP_RETURN_ON_ERROR(link_open(), TAG, "Verbindung");
    gpio_set_level(rst, 1);
    vTaskDelay(pdMS_TO_TICKS(5));
    gpio_set_level(rst, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(rst, 1);
    vTaskDelay(pdMS_TO_TICKS(120));
    ESP_RETURN_ON_ERROR(sk_panel_init(s_lcd.io), TAG, "Startbefehle");
    return video_open(NULL);
}

/* ------------------------------------------------------------------ Prozessorschlaf (sk_sleep.c) */

bool sk_board_link_down(void)
{
    /* hält den LVGL-Task an und wartet auf laufende Übertragungen */
    if (esp_lv_adapter_sleep_prepare() != ESP_OK) return false;
    xSemaphoreTake(s_link, portMAX_DELAY);
    link_close(true);
    xSemaphoreGive(s_link);
    return true;
}

/* Ausschnitt in den Speicher des Displays (Command Mode 0x2C/0x3C). Farben gepackt wie im Bilddatenstrom von DSI:
 * unteres Byte zuerst, Rot in den unteren 5 Bit, Blau in den oberen (umgekehrt zu LVGL). x0 und w müssen gerade
 * sein: Das Display nimmt Spalten nur paarweise an. */
static void ram_window(const uint16_t *img, int x0, int y0, int w, int h)
{
    static uint8_t buf[240]; /* größere Stücke nimmt der Befehlsweg nicht an; nur unter s_link benutzt */
    const int xa = x0 + 6, xe = xa + w - 1, ye = y0 + h - 1; /* das Bild beginnt im Speicher bei Spalte 6 */
    const uint8_t cx[4] = {xa >> 8, xa, xe >> 8, xe}, cy[4] = {y0 >> 8, y0, ye >> 8, ye};
    esp_lcd_panel_io_tx_param(s_lcd.io, 0x2A, cx, 4);
    esp_lcd_panel_io_tx_param(s_lcd.io, 0x2B, cy, 4);
    uint8_t c = 0x2C;
    size_t n = 0;
    for (int y = y0; y <= ye; y++) {
        const uint16_t *p = img + y * SK_BOARD_LCD_RES + x0;
        for (int x = 0; x < w; x++) {
            const uint16_t v = (uint16_t)(p[x] >> 11 | (p[x] & 0x07E0) | p[x] << 11);
            buf[n++] = v & 0xFF;
            buf[n++] = v >> 8;
            if (n < sizeof buf) continue;
            esp_lcd_panel_io_tx_param(s_lcd.io, c, buf, n);
            c = 0x3C;
            n = 0;
        }
    }
    if (n) esp_lcd_panel_io_tx_param(s_lcd.io, c, buf, n);
}

/* Touch-Chip CST9217 schlafen legen (Befehlsmodus, dann Schlaf) bzw. über seine Reset-Leitung wecken. Im Schlaf
 * antwortet er nicht; nach dem Reset meldet er nach ~50 ms wieder Berührungen. */
bool sk_board_touch_sleep(bool on)
{
    if (!s_touch || !s_touch->touch_handle) return false;
    esp_lcd_touch_handle_t tp = s_touch->touch_handle;
    const gpio_num_t rst = tp->config.rst_gpio_num;
    if (rst == GPIO_NUM_NC) return false; /* bekäme ihn nicht wieder wach */
    if (on) {
        const uint8_t mode = 0x01, sleep = 0x05;
        esp_err_t err = esp_lcd_panel_io_tx_param(tp->io, 0xD1, &mode, 1);
        vTaskDelay(pdMS_TO_TICKS(10));
        if (err == ESP_OK) err = esp_lcd_panel_io_tx_param(tp->io, 0xD1, &sleep, 1);
        if (err == ESP_OK) return true;
        ESP_LOGW(TAG, "Touch schläft nicht ein: %s", esp_err_to_name(err));
    }
    gpio_set_level(rst, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(rst, 1);
    return false;
}

bool sk_board_hold_image(const uint16_t *img, const uint16_t *old)
{
    const int N = SK_BOARD_LCD_RES, BAND = 16;
    xSemaphoreTake(s_link, portMAX_DELAY);
    bool ok = link_open() == ESP_OK;
    if (ok && !old) ram_window(img, 0, 0, N, N);
    /* Nur Geändertes: je Streifen von 16 Zeilen der Bereich zwischen erster und letzter Änderung */
    for (int y0 = 0; ok && old && y0 < N; y0 += BAND) {
        const int h = y0 + BAND > N ? N - y0 : BAND;
        int a = N, b = -1;
        for (int y = y0; y < y0 + h; y++) {
            const uint16_t *p = img + y * N, *q = old + y * N;
            if (!memcmp(p, q, (size_t)N * 2)) continue;
            int l = 0, r = N - 1;
            while (p[l] == q[l]) l++;
            while (p[r] == q[r]) r--;
            if (l < a) a = l;
            if (r > b) b = r;
        }
        if (b < a) continue;
        a &= ~1; /* gerade Spalte bis ungerade Spalte */
        b |= 1;
        ram_window(img, a, y0, b - a + 1, h);
    }
    vTaskDelay(pdMS_TO_TICKS(3)); /* letztes Stück hinausgehen lassen */
    link_close(true);
    xSemaphoreGive(s_link);
    return ok;
}

static esp_err_t link_up_once(const uint16_t *img)
{
    static const uint8_t CX[4] = {0x00, 0x06, 0x01, 0xD7}, CY[4] = {0x00, 0x00, 0x01, 0xD1}; /* ganzes Bild */
    xSemaphoreTake(s_link, portMAX_DELAY);
    esp_err_t err = link_open();
    if (err == ESP_OK) {
        esp_lcd_panel_io_tx_param(s_lcd.io, 0x2A, CX, 4);
        esp_lcd_panel_io_tx_param(s_lcd.io, 0x2B, CY, 4);
        err = video_open(img);
    }
    if (err != ESP_OK) link_close(true); /* Halbfertiges abbauen, der nächste Versuch beginnt von vorn */
    xSemaphoreGive(s_link);
    return err;
}

/* Mehrere Versuche: Am 26.12.2026 scheiterte das Einschalten nach dem Schlaf einmal (gleichzeitig startete der
 * Funkchip), und sk_sleep.c startet das Gerät dann neu. */
bool sk_board_link_up(const uint16_t *img)
{
    esp_err_t err = ESP_FAIL;
    for (int i = 0; i < LINK_TRIES && err != ESP_OK; i++) {
        if (i > 0) vTaskDelay(pdMS_TO_TICKS(50));
        err = link_up_once(img);
        if (err != ESP_OK) ESP_LOGE(TAG, "Display nach dem Schlaf (Versuch %d): %s", i + 1, esp_err_to_name(err));
    }
    if (err != ESP_OK) return false;
    err = esp_lv_adapter_sleep_recover(s_disp, s_lcd.dpi, s_lcd.io);
    if (err != ESP_OK) ESP_LOGE(TAG, "Oberfläche nach dem Schlaf: %s", esp_err_to_name(err));
    return err == ESP_OK;
}

lv_display_t *sk_board_display_start(void)
{
    if (s_disp) {
        return s_disp;
    }
    if (panel_start() != ESP_OK) {
        ESP_LOGE(TAG, "Display nicht verfügbar");
        return NULL;
    }

    esp_lv_adapter_config_t adapter = ESP_LV_ADAPTER_DEFAULT_CONFIG();
    /* LVGL-Task: Tiny TTF rastert Schriften auf dem Stack; die Voreinstellung ließ nur 2 KB Reserve.
     * 32 KB im PSRAM schonen den knappen internen RAM. */
    adapter.task_stack_size = 32 * 1024;
    adapter.stack_in_psram = true;
    /* Längste Pause des LVGL-Tasks (Vorgabe 15 ms): im Betrieb ist ohnehin alle 15 ms ein Takt fällig,
     * im ruhigen Standby (ui_app.c, set_calm) wacht er so nur noch alle 100 ms auf. Eingaben aus anderen
     * Tasks (Drehring, Taste) kommen dann höchstens 100 ms später an. */
    adapter.task_max_delay_ms = 100;
    if (esp_lv_adapter_init(&adapter) != ESP_OK) {
        ESP_LOGE(TAG, "LVGL-Adapter: Einrichten fehlgeschlagen");
        return NULL;
    }
    /* Drehung (Einstellung „Ausrichtung“, sonst menuconfig „Bild drehen“): Das Panel kann es nicht, der
     * Adapter dreht jedes Bild mit der PPA in den Bildpuffer, den das Display liest (drei Bildpuffer, die
     * Board-Beschreibung hat sie). Gilt ab dem Start; ein Wechsel startet das Gerät neu. */
    const esp_lv_adapter_rotation_t rot = (esp_lv_adapter_rotation_t)sk_board_rotation();
    esp_lv_adapter_display_config_t dcfg = ESP_LV_ADAPTER_DISPLAY_MIPI_DEFAULT_CONFIG(
        s_lcd.dpi, s_lcd.io, SK_BOARD_LCD_RES, SK_BOARD_LCD_RES, rot);
    dcfg.profile.use_psram = true; /* Bildpuffer im PSRAM (32 MB), der interne RAM ist knapp */
    /* Zeichenmodus (menuconfig „Zeichenmodus des Displays“):
     * Direkt: LVGL zeichnet nur geänderte Bereiche, direkt in zwei Vollbildpuffer im PSRAM, und
     * wechselt sie im Bildtakt (kein Tearing). Seitdem tritt das türkise Aufblitzen auf: LVGL schreibt
     * dabei über den Cache verstreut ins PSRAM, und bei jedem Bildwechsel schreibt der Treiber den
     * Cache für das ganze Bild zurück – Konkurrenz für den Display-DMA, der rechtzeitig lesen muss.
     * Streifen: LVGL zeichnet in einen Streifen im internen RAM, DMA2D kopiert ihn am Stück ins PSRAM;
     * ein Vollbild braucht dafür mehrere Durchgänge (466 / Streifenhöhe). */
#if CONFIG_SOKNOB_DISPLAY_DOUBLE_PARTIAL
    dcfg.tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_DOUBLE_PARTIAL;
    dcfg.profile.buffer_height = CONFIG_SOKNOB_PARTIAL_LINES;
#elif CONFIG_SOKNOB_DISPLAY_TRIPLE_PARTIAL
    dcfg.tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_TRIPLE_PARTIAL;
    dcfg.profile.buffer_height = CONFIG_SOKNOB_PARTIAL_LINES;
#else
    dcfg.tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_DOUBLE_DIRECT;
#endif
    ESP_LOGI(TAG, "Zeichenmodus %d (3 = Direkt, 6 = Streifen/2, 4 = Streifen/3)", (int)dcfg.tear_avoid_mode);
    lv_display_t *disp = esp_lv_adapter_register_display(&dcfg);
    if (!disp) {
        ESP_LOGE(TAG, "LVGL: Display nicht registriert");
        return NULL;
    }
    /* Speicherbus (AXI-ICM): Der DMA, der das Bild aus dem PSRAM zum Display schickt (DW-GDMA), liest
     * mit höchster Priorität. Ab Werk sind alle Teilnehmer gleichrangig (0); zeichnet die CPU viel ins
     * PSRAM, kommt der Display-Datenstrom zu spät („underrun“) und das Display blitzt kurz blau/türkis. */
    axi_icm_ll_set_dw_gdma_qos_arbiter_prio(0, 0, 15);
    axi_icm_ll_set_dw_gdma_qos_arbiter_prio(1, 0, 15);
    /* Füllwert der DSI-Brücke bei leerem FIFO (Unterlauf). ESP-IDF setzt dieses Register nie; ab Werk
     * 0x3FFF = Türkis, das auf der dunklen Oberfläche grell aufblitzt. Am Gerät geprüft (18.12.): Die
     * Brücke nutzt die unteren 16 Bit als RGB565. Im Betrieb Schwarz (fällt kaum auf), mit „Debug“ rot
     * (sk_board_underrun_red). */
    sk_board_underrun_red(false);

    if (start_device(DEV_TOUCH, (void **)&s_touch) != ESP_OK || !s_touch) {
        ESP_LOGE(TAG, "Touch nicht verfügbar");
        return NULL;
    }
    touch_rotate(s_touch->touch_handle, rot);
    sk_touch_attach(s_touch->touch_handle); /* erkennt eine aufgelegte Hand */
    const esp_lv_adapter_touch_config_t tcfg = ESP_LV_ADAPTER_TOUCH_DEFAULT_CONFIG(disp, s_touch->touch_handle);
    if (!esp_lv_adapter_register_touch(&tcfg)) {
        ESP_LOGE(TAG, "LVGL: Touch nicht registriert");
        return NULL;
    }

    if (esp_lv_adapter_start() != ESP_OK) {
        ESP_LOGE(TAG, "LVGL-Task startet nicht");
        return NULL;
    }
    /* Helligkeit im Hintergrund (siehe level_task); Stack intern, der Task ruft den LCD-Treiber auf */
    if (xTaskCreate(level_task, "lcd_level", 3072, NULL, LEVEL_TASK_PRIO, &s_level_task) != pdPASS) {
        ESP_LOGW(TAG, "Helligkeits-Task startet nicht – sende direkt");
        s_level_task = NULL;
    }
    s_disp = disp;
    return s_disp;
}

bool sk_board_lock(int timeout_ms)
{
    return esp_lv_adapter_lock(timeout_ms) == ESP_OK;
}

void sk_board_unlock(void)
{
    esp_lv_adapter_unlock();
}

esp_err_t sk_board_brightness(int percent)
{
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    uint8_t level = (uint8_t)(percent * 255 / 100);
    return cmd(LCD_CMD_BRIGHTNESS, &level, 1);
}

/* DCS-Standardbefehle (MIPI): gelten für den CO5300 wie für andere AMOLED-Treiber */
#define LCD_CMD_DISPOFF 0x28
#define LCD_CMD_SLPIN   0x10
#define LCD_CMD_SLPOUT  0x11
#define LCD_CMD_DISPON  0x29

/* Panel schlafen lassen (Display Off, Sleep In) bzw. wecken. Nur aus dem Helligkeits-Task, damit die
 * Befehle nicht gleichzeitig aus zwei Tasks kommen.
 * Der Bilddatenstrom (DPI) läuft dabei weiter: Ihn über die DSI-Brücke anzuhalten (wie
 * esp_lcd_dpi_panel_set_pattern) ließ das Bild nach dem Fortsetzen schwarz – der DMA, der das Bild aus
 * dem PSRAM liefert, lief nicht wieder an (am Gerät 20.12.). */
static volatile bool s_panel_asleep;

bool sk_board_panel_asleep(void)
{
    return s_panel_asleep;
}

static void panel_sleep(bool sleep)
{
    if (sleep == s_panel_asleep) return;
    if (sleep) {
        cmd(LCD_CMD_DISPOFF, NULL, 0);
        cmd(LCD_CMD_SLPIN, NULL, 0);
        s_panel_asleep = true; /* erst jetzt: danach darf die Verbindung weg */
        sk_pm_panel_asleep(true); /* jetzt darf der Takt sinken (Standby, Akku) */
    } else {
        sk_pm_panel_asleep(false); /* voller Takt, bevor das Panel wieder Bilder zeigt */
        s_panel_asleep = false;
        cmd(LCD_CMD_SLPOUT, NULL, 0);
        vTaskDelay(pdMS_TO_TICKS(120)); /* Panel braucht nach Sleep Out 120 ms */
        cmd(LCD_CMD_DISPON, NULL, 0);
    }
    ESP_LOGW(TAG, "Panel %s", sleep ? "schläft" : "wach"); /* selten, auch im Release-Log */
}

static volatile uint32_t s_level_cmds; /* gesendete Helligkeitsbefehle (seit letzter Prüfung) */

/* Helligkeit im Hintergrund senden. Die UI blendet weich (Start, Dimmen, Aufwecken) und meldet dabei
 * in jedem Takt (16 ms) eine neue Stufe. Ein DCS-Befehl geht im Videobetrieb erst in einer Austastlücke
 * hinaus und kann den Aufrufer bis zu einem Bild lang aufhalten – bisher den LVGL-Task, und mit ihm den
 * Drehring (der auf die LVGL-Sperre wartet). Jetzt merkt sich sk_board_set_level() nur den neuesten
 * Wert; ein kleiner Task sendet ihn, höchstens alle LEVEL_GAP_MS (Zwischenstufen fallen weg). */
static volatile int s_level_want = -1; /* gewünschte Stufe 0–255, -1 = nichts */

static void level_task(void *arg)
{
    (void)arg;
    int sent = -1;
    for (;;) {
        /* Bei Helligkeit 0 nach PANEL_OFF_AFTER_MS schlafen legen (Display aus); kurze
         * Nullen beim Überblenden zur Uhr lassen das Panel wach */
        bool dark = sent == 0 && !s_panel_asleep;
        if (!ulTaskNotifyTake(pdTRUE, dark ? pdMS_TO_TICKS(PANEL_OFF_AFTER_MS) : portMAX_DELAY)) {
            if (dark && s_level_want == 0) panel_sleep(true);
            continue;
        }
        for (int want = s_level_want; want >= 0 && want != sent; want = s_level_want) {
            uint8_t v = (uint8_t)want;
            if (want > 0) panel_sleep(false); /* erst wecken, dann hell */
            s_level_cmds++;
            cmd(LCD_CMD_BRIGHTNESS, &v, 1);
            sent = want;
            vTaskDelay(pdMS_TO_TICKS(LEVEL_GAP_MS)); /* inzwischen neue Werte sammeln */
        }
    }
}

void sk_board_set_level(float level)
{
    if (!s_link) return;
    if (level < 0) level = 0;
    if (level > 1) level = 1;
    int v = (int)(level * 255 + 0.5f);
    if (!s_level_task) { /* Task fehlt (kein Speicher): wie bisher direkt senden */
        uint8_t b = (uint8_t)v;
        s_level_cmds++;
        cmd(LCD_CMD_BRIGHTNESS, &b, 1);
        return;
    }
    s_level_want = v;
    xTaskNotifyGive(s_level_task);
}

static void underrun_apply(void)
{
    MIPI_DSI_BRIDGE.dpi_rsv_dpi_data.dpi_rsv_data = s_underrun_red ? 0xF800 : 0x0000; /* RGB565 Rot bzw. Schwarz */
    MIPI_DSI_BRIDGE.dpi_config_update.dpi_config_update = 1; /* gilt ab dem nächsten Bild */
}

void sk_board_underrun_red(bool on)
{
    s_underrun_red = on;
    if (!s_link) return;
    xSemaphoreTake(s_link, portMAX_DELAY);
    if (s_lcd.dpi) underrun_apply(); /* sonst beim nächsten Start des Bilddatenstroms */
    xSemaphoreGive(s_link);
}

/* Der DSI-Host (Synopsys) sammelt Fehler in INT_ST0/INT_ST1; Lesen setzt sie zurück. ESP-IDF wertet sie
 * nicht aus, nur den Unterlauf der Brücke (Log „underrun happens“). Gesucht: Überlauf/Unterlauf des
 * Bilddatenpuffers (dpi_pld_wr_err, dpi_buff_pld_under), Übertragungsfehler, Fehlermeldungen des Panels. */
void sk_board_check_display(void)
{
    static const char *const ST1[] = {"to_hs_tx", "to_lp_rx", "ecc_single", "ecc_multi", "crc", "pkt_size", "eopt",
                                      "dpi_pld_wr_err", "gen_cmd_wr", "gen_pld_wr", "gen_pld_send", "gen_pld_rd",
                                      "gen_pld_recev"};
    static uint32_t total;
    if (!s_link) return;
    xSemaphoreTake(s_link, portMAX_DELAY);
    uint32_t st0 = 0, st1 = 0;
    if (s_lcd.dpi) st0 = MIPI_DSI_HOST.int_st0.val, st1 = MIPI_DSI_HOST.int_st1.val;
    xSemaphoreGive(s_link);
    uint32_t cmds = s_level_cmds;
    s_level_cmds = 0;
    if (!st0 && !st1) return;
    total++;
    char names[160] = "";
    int len = 0;
    for (int i = 0; i < 13; i++) {
        if (st1 & (1u << i)) len += snprintf(names + len, sizeof names - (size_t)len, " %s", ST1[i]);
    }
    if (st1 & (1u << 19)) len += snprintf(names + len, sizeof names - (size_t)len, " dpi_buff_pld_under");
    ESP_LOGW(TAG, "DSI-Fehler #%lu: INT_ST0=0x%08lx INT_ST1=0x%08lx%s (Helligkeitsbefehle in dieser Sekunde: %lu)",
             (unsigned long)total, (unsigned long)st0, (unsigned long)st1, names, (unsigned long)cmds);
}
