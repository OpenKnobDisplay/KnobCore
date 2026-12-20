/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_panel_init.c – Panel dunkel einschalten (kein weißes Aufblitzen beim Start).
 *
 * Die Board-Beschreibung von Waveshare legt das Panel mit den Vorgabe-Befehlen des CO5300-Treibers an.
 * Die setzen die Helligkeit auf voll (0x51 = 0xFF) und schalten das Bild ein (0x29), bevor der
 * Bilddatenstrom läuft: Das Panel zeigt dann kurz seinen ungefüllten Bildspeicher, meist weiß.
 *
 * Abhilfe: Der Linker leitet esp_lcd_new_panel_co5300 hierher um (-Wl,--wrap, siehe CMakeLists.txt).
 * Wir geben dieselbe Befehlsliste mit Helligkeit 0 mit; die Firmware stellt die Helligkeit erst ein,
 * wenn das erste Bild steht (main.c, START_BRIGHTNESS und Startbildschirm).
 */
#include "esp_lcd_co5300.h"

/* Wie vendor_specific_init_code_default in esp_lcd_co5300_mipi.c (2.0.2), nur 0x51 = 0x00 */
static const co5300_lcd_init_cmd_t s_init_dark[] = {
    {0xFE, (uint8_t[]){0x20}, 1, 0},
    {0xF4, (uint8_t[]){0x5A}, 1, 0},
    {0xF5, (uint8_t[]){0x59}, 1, 0},
    {0xFE, (uint8_t[]){0x80}, 1, 0},
    {0x03, (uint8_t[]){0x00}, 1, 0},
    {0xFE, (uint8_t[]){0x00}, 1, 0},
    {0x35, (uint8_t[]){0x00}, 1, 0},
    {0x53, (uint8_t[]){0x20}, 1, 0},
    {0x51, (uint8_t[]){0x00}, 1, 0}, /* Helligkeit 0 statt voll */
    {0x63, (uint8_t[]){0xAB}, 1, 0},
    {0x2A, (uint8_t[]){0x00, 0x06, 0x01, 0xD7}, 4, 0},
    {0x2B, (uint8_t[]){0x00, 0x00, 0x01, 0xD1}, 4, 0},
    {0x11, NULL, 0, 400},
    {0x29, NULL, 0, 0},
};

esp_err_t __real_esp_lcd_new_panel_co5300(const esp_lcd_panel_io_handle_t io,
                                          const esp_lcd_panel_dev_config_t *panel_dev_config,
                                          esp_lcd_panel_handle_t *ret_panel);

esp_err_t __wrap_esp_lcd_new_panel_co5300(const esp_lcd_panel_io_handle_t io,
                                          const esp_lcd_panel_dev_config_t *panel_dev_config,
                                          esp_lcd_panel_handle_t *ret_panel)
{
    if (!panel_dev_config || !panel_dev_config->vendor_config) {
        return __real_esp_lcd_new_panel_co5300(io, panel_dev_config, ret_panel);
    }
    /* Kopien: die Vorlage der Board-Beschreibung bleibt unverändert */
    co5300_vendor_config_t vendor = *(const co5300_vendor_config_t *)panel_dev_config->vendor_config;
    if (!vendor.init_cmds) {
        vendor.init_cmds = s_init_dark;
        vendor.init_cmds_size = sizeof s_init_dark / sizeof s_init_dark[0];
    }
    esp_lcd_panel_dev_config_t cfg = *panel_dev_config;
    cfg.vendor_config = &vendor;
    return __real_esp_lcd_new_panel_co5300(io, &cfg, ret_panel);
}
