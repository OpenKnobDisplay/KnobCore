/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_button.c – Knopf am Gehäuse (PWR) an die Oberfläche melden.
 *
 * Gemessen am Gerät (19.12.): GPIO2 ist gedrückt HIGH, in Ruhe LOW (anders als im Waveshare-Beispiel
 * 02_buttons beschrieben), ohne Prellen. Derselbe Knopf hängt am Power-Chip AXP2101: kurz drücken
 * schaltet ein, 6 s halten hart aus (Register 0x27). Kurz/halten erkennt ui_button.c.
 *
 * Ein Interrupt weckt den Task beim Drücken; nur solange der Knopf gedrückt ist, fragt er alle 10 ms
 * ab (für „halten“). In Ruhe schläft er ganz (wichtig fürs Energiesparen).
 */
#include "sk_button.h"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sk_board.h"
#include "lvgl.h"
#include "ui.h"

#include <stdint.h>

static const char *TAG = "sk_button";

#define BUTTON_GPIO      GPIO_NUM_2
#define BUTTON_POLL_MS   10
#define BUTTON_TASK_PRIO 5

static TaskHandle_t s_task;

static void IRAM_ATTR button_isr(void *arg)
{
    (void)arg;
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_task, &woken);
    portYIELD_FROM_ISR(woken);
}

/* Im LVGL-Task ausführen: das Menü rechnet beim Öffnen den Glas-Hintergrund und braucht mehr Stack,
 * als dieser kleine Task hat (Stacküberlauf am Gerät, 19.12.) */
static void button_ui(void *arg)
{
    ui_input_button((ui_btn_event_t)(intptr_t)arg);
}

static volatile bool s_woke;
static volatile uint32_t s_woke_ms;

void sk_button_woke(uint32_t t_ms)
{
    s_woke_ms = t_ms;
    s_woke = true;
    if (s_task) xTaskNotifyGive(s_task);
}

static void button_task(void *arg)
{
    (void)arg;
    ui_btn_t b = {0};
    for (;;) {
        ulTaskNotifyTake(pdTRUE, b.down ? pdMS_TO_TICKS(BUTTON_POLL_MS) : portMAX_DELAY);
        if (s_woke) { /* das Drücken nachreichen */
            s_woke = false;
            if (!b.down) ui_btn_update(&b, true, s_woke_ms);
        }
        bool down = gpio_get_level(BUTTON_GPIO) == 1;
        ui_btn_event_t ev = ui_btn_update(&b, down, (uint32_t)(esp_timer_get_time() / 1000));
        if (ev != UI_BTN_NONE && sk_board_lock(-1)) {
            lv_async_call(button_ui, (void *)(intptr_t)ev);
            sk_board_unlock();
        }
    }
}

esp_err_t sk_button_start(void)
{
    if (s_task) return ESP_OK;
    const gpio_config_t io = {
        .pin_bit_mask = BIT64(BUTTON_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE, /* Ruhe = LOW; hält den Pegel, falls die Schaltung loslässt */
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "GPIO einrichten");
    ESP_RETURN_ON_FALSE(xTaskCreate(button_task, "button", 3072, NULL, BUTTON_TASK_PRIO, &s_task) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "Task anlegen");
    ESP_RETURN_ON_ERROR(gpio_isr_handler_add(BUTTON_GPIO, button_isr, NULL), TAG, "Interrupt");
    return ESP_OK;
}
