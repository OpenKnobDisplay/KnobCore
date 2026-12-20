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

#include <stdio.h>

#include "dev_display_lcd.h"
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

static dev_display_lcd_handles_t *s_lcd;
static dev_lcd_touch_handles_t *s_touch;
static lv_display_t *s_disp;

/* Helligkeit im Hintergrund senden (Erklärung bei sk_board_set_level) */
#define LEVEL_GAP_MS    25
#define LEVEL_TASK_PRIO 2 /* unter LVGL (6) und Zeichenthreads (3) */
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

lv_display_t *sk_board_display_start(void)
{
    if (s_disp) {
        return s_disp;
    }
    if (start_device(DEV_LCD, (void **)&s_lcd) != ESP_OK || !s_lcd) {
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
        s_lcd->panel_handle, s_lcd->io_handle, SK_BOARD_LCD_RES, SK_BOARD_LCD_RES, rot);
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
    ESP_RETURN_ON_FALSE(s_lcd, ESP_ERR_INVALID_STATE, TAG, "Display noch nicht gestartet");
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    uint8_t level = (uint8_t)(percent * 255 / 100);
    return esp_lcd_panel_io_tx_param(s_lcd->io_handle, LCD_CMD_BRIGHTNESS, &level, 1);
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
static bool s_panel_asleep;

static void panel_sleep(bool sleep)
{
    if (!s_lcd || sleep == s_panel_asleep) return;
    s_panel_asleep = sleep;
    if (sleep) {
        esp_lcd_panel_io_tx_param(s_lcd->io_handle, LCD_CMD_DISPOFF, NULL, 0);
        esp_lcd_panel_io_tx_param(s_lcd->io_handle, LCD_CMD_SLPIN, NULL, 0);
        sk_pm_panel_asleep(true); /* jetzt darf der Takt sinken (Standby, Akku) */
    } else {
        sk_pm_panel_asleep(false); /* voller Takt, bevor das Panel wieder Bilder zeigt */
        esp_lcd_panel_io_tx_param(s_lcd->io_handle, LCD_CMD_SLPOUT, NULL, 0);
        vTaskDelay(pdMS_TO_TICKS(120)); /* Panel braucht nach Sleep Out 120 ms */
        esp_lcd_panel_io_tx_param(s_lcd->io_handle, LCD_CMD_DISPON, NULL, 0);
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
            esp_lcd_panel_io_tx_param(s_lcd->io_handle, LCD_CMD_BRIGHTNESS, &v, 1);
            sent = want;
            vTaskDelay(pdMS_TO_TICKS(LEVEL_GAP_MS)); /* inzwischen neue Werte sammeln */
        }
    }
}

void sk_board_set_level(float level)
{
    if (!s_lcd) return;
    if (level < 0) level = 0;
    if (level > 1) level = 1;
    int v = (int)(level * 255 + 0.5f);
    if (!s_level_task) { /* Task fehlt (kein Speicher): wie bisher direkt senden */
        uint8_t b = (uint8_t)v;
        s_level_cmds++;
        esp_lcd_panel_io_tx_param(s_lcd->io_handle, LCD_CMD_BRIGHTNESS, &b, 1);
        return;
    }
    s_level_want = v;
    xTaskNotifyGive(s_level_task);
}

void sk_board_underrun_red(bool on)
{
    MIPI_DSI_BRIDGE.dpi_rsv_dpi_data.dpi_rsv_data = on ? 0xF800 : 0x0000; /* RGB565 Rot bzw. Schwarz */
    MIPI_DSI_BRIDGE.dpi_config_update.dpi_config_update = 1; /* gilt ab dem nächsten Bild */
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
    if (!s_lcd) return;
    uint32_t st0 = MIPI_DSI_HOST.int_st0.val, st1 = MIPI_DSI_HOST.int_st1.val;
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
