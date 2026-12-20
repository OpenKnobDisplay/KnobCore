/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_periph.c – ungenutzte Bauteile der Platine beim Start stilllegen (Strom sparen).
 *
 * SoKnob spielt keinen Ton und hört nicht zu. Auf der Platine sitzen trotzdem:
 *   - Verstärker für den Lautsprecher, Freigabe an GPIO53 (high = an). Der Pin wird sonst nirgends
 *     gesetzt; hier fest auf low, damit er nicht offen schwebt.
 *   - ES8389 (Wiedergabe, I2C 0x10) und ES7210 (zwei Mikrofone, I2C 0x40). Beide hängen am selben
 *     I2C-Bus wie Touch und AXP2101. Abschaltfolgen wie im Treiber esp_codec_dev
 *     (es8389_suspend, es7210_stop); die Chips werden vorher nie eingeschaltet, die Folgen legen
 *     Analogteil, Referenzspannung und Takte trotzdem sicher still.
 * Lage-Sensor (QMI8658) und Uhr-Chip (PCF85063) schlafen ab Werk bzw. brauchen kaum Strom.
 *
 * Die Codecs brauchen zusammen gut eine halbe Sekunde Wartezeit; das läuft in einem kurzen eigenen
 * Task, damit der Start nicht wartet.
 */
#include "sk_periph.h"
#include "sk_board.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "sk_periph";

#define PA_GPIO      53
#define ES8389_ADDR  0x10
#define ES7210_ADDR  0x40
#define I2C_HZ       400000
#define I2C_TIMEOUT  20

typedef struct {
    uint8_t reg, val;
    uint16_t wait_ms; /* nach dem Schreiben warten */
} reg_step_t;

/* ES7210: Mikrofone, Vorverstärker und ADC aus, Analogteil aus, Takte aus, Power-Down */
static const reg_step_t ES7210_OFF[] = {
    {0x47, 0xff, 0}, {0x48, 0xff, 0}, {0x49, 0xff, 0}, {0x4A, 0xff, 0},
    {0x4B, 0xff, 0}, {0x4C, 0xff, 0}, {0x40, 0xc0, 0}, {0x01, 0x7f, 0}, {0x06, 0x07, 0},
};

/* ES8389: wie es8389_suspend (DAC stumm, Takte aus, Referenzspannung VMID aus, Ausgänge isoliert).
 * Register 0x40 ändert der Treiber nur in Bit 1..0 (stumm); hier wird es ganz geschrieben, der DAC
 * wird nie benutzt. */
static const reg_step_t ES8389_OFF[] = {
    {0x40, 0x03, 0}, {0x10, 0xD4, 70}, {0x61, 0x59, 0}, {0x64, 0x00, 0}, {0x03, 0x00, 0},
    {0x00, 0x7E, 0}, {0x40, 0x00, 0}, {0x01, 0x28, 0}, {0x60, 0x00, 0}, {0x00, 0x00, 0},
    {0x10, 0xCC, 500}, {0x10, 0x00, 0}, {0x61, 0x08, 0}, {0xF3, 0xC1, 0}, {0xF2, 0x00, 0},
};

/* Folge an einen Chip schreiben; false, wenn er nicht antwortet */
static bool run_steps(i2c_master_bus_handle_t bus, uint8_t addr, const reg_step_t *steps, int n, const char *name)
{
    if (i2c_master_probe(bus, addr, I2C_TIMEOUT) != ESP_OK) {
        ESP_LOGW(TAG, "%s (0x%02x) antwortet nicht", name, addr);
        return false;
    }
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = I2C_HZ,
    };
    i2c_master_dev_handle_t dev;
    if (i2c_master_bus_add_device(bus, &cfg, &dev) != ESP_OK) return false;
    int fails = 0;
    for (int i = 0; i < n; i++) {
        uint8_t w[2] = {steps[i].reg, steps[i].val};
        if (i2c_master_transmit(dev, w, sizeof w, I2C_TIMEOUT) != ESP_OK) fails++;
        if (steps[i].wait_ms) vTaskDelay(pdMS_TO_TICKS(steps[i].wait_ms));
    }
    i2c_master_bus_rm_device(dev);
    if (fails) ESP_LOGW(TAG, "%s: %d von %d Schreibzugriffen fehlgeschlagen", name, fails, n);
    else ESP_LOGW(TAG, "%s schläft", name);
    return fails == 0;
}

static void codecs_task(void *arg)
{
    i2c_master_bus_handle_t bus = arg;
    run_steps(bus, ES7210_ADDR, ES7210_OFF, sizeof ES7210_OFF / sizeof ES7210_OFF[0], "ES7210 (Mikrofone)");
    run_steps(bus, ES8389_ADDR, ES8389_OFF, sizeof ES8389_OFF / sizeof ES8389_OFF[0], "ES8389 (Wiedergabe)");
    vTaskDelete(NULL);
}

void sk_periph_quiet(void)
{
    const gpio_config_t pa = {
        .pin_bit_mask = 1ULL << PA_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
    };
    if (gpio_config(&pa) == ESP_OK) gpio_set_level(PA_GPIO, 0);
    else ESP_LOGW(TAG, "Verstärker-Pin nicht einstellbar");

    i2c_master_bus_handle_t bus = sk_board_i2c_bus();
    if (!bus) {
        ESP_LOGW(TAG, "kein I2C-Bus – Audio-Chips bleiben, wie sie sind");
        return;
    }
    if (xTaskCreate(codecs_task, "periph", 3072, bus, 2, NULL) != pdPASS) {
        ESP_LOGW(TAG, "Task für die Audio-Chips nicht gestartet");
    }
}
