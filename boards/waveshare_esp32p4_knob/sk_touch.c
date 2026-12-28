/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_touch.c – Touch-Chip CST9217 lesen, mit Erkennung einer aufgelegten Hand.
 *
 * Der Treiber von Waveshare liest dieselben zehn Bytes ab Register 0xD000, gibt aber nur die Koordinaten
 * weiter. Byte 4 Bit 7 heißt „flächig aufgelegt“. Es bleibt nach dem Abheben stehen und gilt deshalb nur
 * zusammen mit einer Berührung (Byte 0, untere vier Bit = 6) in einer gültigen Meldung (Byte 6 = 0xAB).
 * Schlägt das Lesen fehl, übernimmt der Treiber: Er setzt den Chip zurück.
 */
#include "sk_touch.h"

#include "sk_palm.h"
#include "ui_core.h"

#include "esp_lcd_panel_io.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"

#define REG_HI 0xD0
#define REG_LO 0x00
#define N_DATA 10

static esp_err_t (*s_orig)(esp_lcd_touch_handle_t tp);
static sk_palm_t s_palm;
/* Abbruch des angefangenen Tipps: Die Berührung bleibt gemeldet, bis LVGL weiß, dass ihr Loslassen nichts auslöst */
static enum { C_NO, C_ASKED, C_DONE, C_RELEASED } s_cancel;

static void cancel_cb(void *arg)
{
    (void)arg;
    ui_touch_cancel(true);
    s_cancel = C_DONE;
}

static void uncancel_cb(void *arg)
{
    (void)arg;
    ui_touch_cancel(false);
}

static void held_cb(void *arg)
{
    (void)arg;
    ui_input_palm();
}

static esp_err_t read_data(esp_lcd_touch_handle_t tp)
{
    uint8_t d[N_DATA] = {0}, lo = REG_LO;
    if (esp_lcd_panel_io_tx_param(tp->io, REG_HI, &lo, 1) != ESP_OK) return s_orig(tp);
    vTaskDelay(pdMS_TO_TICKS(2)); /* wie im Treiber: Der Chip braucht die Pause */
    if (esp_lcd_panel_io_rx_param(tp->io, -1, d, sizeof d) != ESP_OK) return s_orig(tp);
    if (d[6] != 0xAB) return ESP_ERR_INVALID_RESPONSE;

    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    const bool touched = (d[0] & 0x0F) == 0x06 && (d[5] & 0x7F) > 0;
    const int ev = sk_palm_update(&s_palm, touched, d[4] & 0x80, now); /* im LVGL-Task */
    if (ev & SK_PALM_END) {
        if (s_cancel == C_DONE) lv_async_call(uncancel_cb, NULL);
        s_cancel = C_NO;
    }
    if ((ev & SK_PALM_CANCEL) && ui_palm_wanted()) {
        s_cancel = C_ASKED;
        lv_async_call(cancel_cb, NULL);
    }
    if ((ev & SK_PALM_HELD) && ui_palm_wanted()) lv_async_call(held_cb, NULL);

    const bool hide = sk_palm_blocks(&s_palm) && s_cancel >= C_DONE;
    if (hide && s_cancel == C_DONE) { /* LVGL verarbeitet das Loslassen gleich nach diesem Lesen, dann aufheben */
        s_cancel = C_RELEASED;
        lv_async_call(uncancel_cb, NULL);
    }
    portENTER_CRITICAL(&tp->data.lock);
    tp->data.points = touched && !hide ? 1 : 0;
    if (tp->data.points) {
        tp->data.coords[0].x = (uint16_t)((d[1] << 4) | (d[3] >> 4));
        tp->data.coords[0].y = (uint16_t)((d[2] << 4) | (d[3] & 0x0F));
    }
    portEXIT_CRITICAL(&tp->data.lock);
    return ESP_OK;
}

void sk_touch_attach(esp_lcd_touch_handle_t tp)
{
    s_orig = tp->read_data;
    tp->read_data = read_data;
}
