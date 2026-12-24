/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_panel_init.c – Panel dunkel einschalten (kein weißes Aufblitzen beim Start).
 *
 * Befehlsliste wie vendor_specific_init_code_default in esp_lcd_co5300_mipi.c (2.0.2), aber mit Helligkeit 0:
 * Die Vorgabe schaltet voll hell ein, bevor der Bilddatenstrom läuft; das Panel zeigt dann kurz seinen
 * ungefüllten Bildspeicher, meist weiß. Die Firmware stellt die Helligkeit erst ein, wenn das erste Bild steht.
 */
#include "esp_check.h"
#include "esp_lcd_panel_io.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sk_board.h"

typedef struct {
    uint8_t cmd, data[4], n;
    uint16_t wait_ms;
} init_cmd_t;

static const init_cmd_t INIT[] = {
    {0x36, {0x00}, 1, 0}, /* Farbfolge RGB */
    {0x3A, {0x55}, 1, 0}, /* RGB565 */
    {0xFE, {0x20}, 1, 0},
    {0xF4, {0x5A}, 1, 0},
    {0xF5, {0x59}, 1, 0},
    {0xFE, {0x80}, 1, 0},
    {0x03, {0x00}, 1, 0},
    {0xFE, {0x00}, 1, 0},
    {0x35, {0x00}, 1, 0},
    {0x53, {0x20}, 1, 0},
    {0x51, {0x00}, 1, 0}, /* Helligkeit 0 statt voll */
    {0x63, {0xAB}, 1, 0},
    {0x2A, {0x00, 0x06, 0x01, 0xD7}, 4, 0},
    {0x2B, {0x00, 0x00, 0x01, 0xD1}, 4, 0},
    {0x11, {0}, 0, 400},
    {0x29, {0}, 0, 0},
};

esp_err_t sk_panel_init(esp_lcd_panel_io_handle_t io)
{
    for (size_t i = 0; i < sizeof INIT / sizeof INIT[0]; i++) {
        const init_cmd_t *c = &INIT[i];
        ESP_RETURN_ON_ERROR(esp_lcd_panel_io_tx_param(io, c->cmd, c->n ? c->data : NULL, c->n), "sk_panel",
                            "Befehl 0x%02x", c->cmd);
        if (c->wait_ms) vTaskDelay(pdMS_TO_TICKS(c->wait_ms));
    }
    return ESP_OK;
}
