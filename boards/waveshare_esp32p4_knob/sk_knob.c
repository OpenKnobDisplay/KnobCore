/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_knob.c – Drehring und Vibrationsmotor (siehe sk_knob.h).
 *
 * Ablauf Drehring: Jede Flanke an einem der Taster löst einen Interrupt aus. Der merkt sich nur die
 * Zeit und weckt den Task. Der Task wartet, bis der Pegel 2 ms ruhig ist (Prellen und das kurze
 * Mitschalten des Gegentasters dauern deutlich unter 1 ms, eine Raste hält ≥ 5 ms), und zählt eine
 * Raste, wenn ein Taster neu gedrückt (low) ist. Mehrere Rasten, die zusammen bestätigt werden oder
 * während die UI beschäftigt war, kommen als eine Bewegung an – wie Python-Ereignisse in einer Queue,
 * die man gesammelt abholt.
 */
#include "sk_knob.h"

#include "sk_board.h"
#include "ui.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define KNOB_GPIO_CW   GPIO_NUM_20
#define KNOB_GPIO_CCW  GPIO_NUM_21
#define KNOB_SETTLE_US 2000 /* so lange muss ein Pegel halten, um zu zählen */
#define KNOB_TASK_PRIO 7    /* über dem LVGL-Task: Rasten gehen nie verloren */

#define HAPTIC_GPIO_IN1 GPIO_NUM_22
#define HAPTIC_GPIO_IN2 GPIO_NUM_23
#define HAPTIC_PWM_HZ   20000 /* über dem Hörbereich: kein Pfeifen des Motors */

static const char *TAG = "sk_knob";

typedef struct {
    gpio_num_t gpio;
    int step;               /* +1 im Uhrzeigersinn, −1 dagegen */
    volatile int64_t edge;  /* Zeit der letzten Flanke (µs), vom Interrupt gesetzt */
    volatile bool unsettled; /* Flanke noch nicht bestätigt */
    bool down;              /* bestätigter Zustand (nur im Task) */
} knob_pin_t;

static knob_pin_t s_pins[2] = {
    {.gpio = KNOB_GPIO_CW, .step = 1},
    {.gpio = KNOB_GPIO_CCW, .step = -1},
};
static TaskHandle_t s_task;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static void IRAM_ATTR knob_isr(void *arg)
{
    knob_pin_t *p = arg;
    portENTER_CRITICAL_ISR(&s_mux);
    p->edge = esp_timer_get_time();
    p->unsettled = true;
    portEXIT_CRITICAL_ISR(&s_mux);
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_task, &woken);
    portYIELD_FROM_ISR(woken);
}

/* Bestätigt ruhige Pegel; zählt neue Rasten in *steps. Rückgabe: wie lange bis zur nächsten Prüfung. */
static TickType_t settle(int *steps)
{
    int64_t wait = -1;
    for (int i = 0; i < 2; i++) {
        knob_pin_t *p = &s_pins[i];
        portENTER_CRITICAL(&s_mux);
        bool unsettled = p->unsettled;
        int64_t held = esp_timer_get_time() - p->edge;
        bool ready = unsettled && held >= KNOB_SETTLE_US;
        bool down = false;
        if (ready) {
            p->unsettled = false;
            down = gpio_get_level(p->gpio) == 0; /* in derselben Sperre wie die Flanke */
        }
        portEXIT_CRITICAL(&s_mux);
        if (unsettled && !ready) {
            int64_t left = KNOB_SETTLE_US - held;
            if (wait < 0 || left < wait) wait = left;
            continue;
        }
        if (!ready) continue;
        if (down && !p->down) *steps += p->step; /* Raste zählt beim Drücken */
        p->down = down;
    }
    if (wait < 0) return portMAX_DELAY;
    TickType_t t = pdMS_TO_TICKS((wait + 999) / 1000);
    return t > 0 ? t : 1;
}

static volatile int s_woke;

void sk_knob_woke(int step)
{
    s_woke = step;
    if (s_task) xTaskNotifyGive(s_task);
}

static void knob_task(void *arg)
{
    (void)arg;
    TickType_t wait = portMAX_DELAY;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, wait);
        int steps = s_woke;
        if (steps) { /* aus dem Schlaf: schon gezählt, der Taster darf noch gedrückt sein */
            s_woke = 0;
            for (int i = 0; i < 2; i++) s_pins[i].down = gpio_get_level(s_pins[i].gpio) == 0;
        }
        wait = settle(&steps);
        if (steps && sk_board_lock(-1)) {
            ui_input_detent(steps);
            sk_board_unlock();
        }
    }
}

esp_err_t sk_knob_start(void)
{
    if (s_task) return ESP_OK;
    const gpio_config_t io = {
        .pin_bit_mask = BIT64(KNOB_GPIO_CW) | BIT64(KNOB_GPIO_CCW),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "GPIO einrichten");
    for (int i = 0; i < 2; i++) s_pins[i].down = gpio_get_level(s_pins[i].gpio) == 0;
    ESP_RETURN_ON_FALSE(xTaskCreate(knob_task, "knob", 3072, NULL, KNOB_TASK_PRIO, &s_task) == pdPASS,
                        ESP_ERR_NO_MEM, TAG, "Task anlegen");
    for (int i = 0; i < 2; i++) {
        esp_err_t err = gpio_isr_handler_add(s_pins[i].gpio, knob_isr, &s_pins[i]);
        if (err == ESP_ERR_INVALID_STATE) { /* Interrupt-Dienst noch nicht da (sonst vom Touch) */
            ESP_RETURN_ON_ERROR(gpio_install_isr_service(0), TAG, "Interrupt-Dienst");
            err = gpio_isr_handler_add(s_pins[i].gpio, knob_isr, &s_pins[i]);
        }
        ESP_RETURN_ON_ERROR(err, TAG, "Interrupt GPIO%d", s_pins[i].gpio);
    }
    ESP_LOGI(TAG, "Drehring an GPIO%d (rechts) und GPIO%d (links)", KNOB_GPIO_CW, KNOB_GPIO_CCW);
    return ESP_OK;
}

/* ------------------------------------------------------------------ Vibrationsmotor */

static esp_timer_handle_t s_haptic_off;
static bool s_haptic_ok;

static void haptic_stop(void *arg)
{
    (void)arg;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

esp_err_t sk_haptic_init(void)
{
    /* IN2 dauerhaft low: der Motor dreht nur in eine Richtung, Stärke über die Pulsbreite an IN1 */
    const gpio_config_t io = {.pin_bit_mask = BIT64(HAPTIC_GPIO_IN2), .mode = GPIO_MODE_OUTPUT};
    ESP_RETURN_ON_ERROR(gpio_config(&io), TAG, "IN2");
    gpio_set_level(HAPTIC_GPIO_IN2, 0);
    const ledc_timer_config_t tc = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = HAPTIC_PWM_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&tc), TAG, "PWM-Takt");
    const ledc_channel_config_t cc = {
        .gpio_num = HAPTIC_GPIO_IN1,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&cc), TAG, "PWM-Kanal");
    const esp_timer_create_args_t ta = {.callback = haptic_stop, .name = "haptic"};
    ESP_RETURN_ON_ERROR(esp_timer_create(&ta, &s_haptic_off), TAG, "Zeitgeber");
    s_haptic_ok = true;
    return ESP_OK;
}

void sk_haptic_pulse(int ms, float strength)
{
    if (!s_haptic_ok || ms <= 0 || strength <= 0) return;
    if (strength > 1) strength = 1;
    esp_timer_stop(s_haptic_off); /* läuft noch ein Impuls: verlängern statt stapeln */
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, (uint32_t)(strength * 1023));
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    esp_timer_start_once(s_haptic_off, (uint64_t)ms * 1000);
}
