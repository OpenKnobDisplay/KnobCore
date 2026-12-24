/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_imu.c – Lagesensor QMI8658 (I2C 0x6B): „Anheben weckt“ im Standby.
 *
 * Der Sensor erkennt Bewegung selbst („Any-Motion“) und meldet sie über INT1 (GPIO4); der Prozessor fragt
 * nichts ab. Nur der Beschleunigungssensor läuft, im Stromsparmodus (21 Hz, ±2 g, laut Datenblatt etwa
 * 42 µA); der Drehratensensor bleibt aus. Any-Motion vergleicht aufeinanderfolgende Messwerte: ändert sich
 * eine Achse um mehr als ANY_THR, und das ANY_WINDOW Werte lang, geht INT1 auf High, bis es wieder ruhig ist.
 * Das reagiert auch auf Klopfen neben dem Gerät. Deshalb bestätigt der Task: Er liest danach bis zu
 * CONFIRM_MS lang die Lage und weckt nur, wenn sie CONFIRM_HITS Werte hintereinander um mehr als
 * CONFIRM_MG vom ersten Wert abweicht (Anheben, Kippen). Klopfen lässt die Lage gleich, es schwingt nur kurz.
 *
 * Register laut Datenblatt QMI8658A Rev D (Kapitel 5 und 9):
 *   0x00 WHO_AM_I (0x05)   0x02 CTRL1 (Bit 6 Adresse zählt mit, Bit 3 INT1 als Ausgang)
 *   0x03 CTRL2 (Bereich, Datenrate)   0x08 CTRL7 (Bit 0 Beschleunigung an)
 *   0x09 CTRL8 (Bit 7 Quittung über STATUSINT statt INT1, Bit 6 Bewegung auf INT1, Bit 1 Any-Motion an)
 *   0x0A CTRL9 (Kommandos; 0x0E Bewegungserkennung einstellen, 0x00 Quittung)   0x0B..0x12 CAL1_L..CAL4_H
 *   0x2D STATUSINT (Bit 7 Kommando fertig)   0x2F STATUS1 (Bit 5 Any-Motion)   0x60 RESET (0xB0)
 */
#include "sk_imu.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sk_board.h"
#include "ui.h"

static const char *TAG = "sk_imu";

#define IMU_ADDR    0x6B
#define IMU_HZ      400000
#define IMU_TIMEOUT 20
#define IMU_INT1    GPIO_NUM_4 /* INT1 des Sensors (Board-Beschreibung gpio_imu_int1) */

#define ANY_THR    2 /* Schwelle je Achse in 1/32 g zwischen zwei Messwerten (2 = 62 mg) */
#define ANY_WINDOW 2 /* so viele Messwerte hintereinander (bei 21 Hz etwa 0,1 s) */

#define CONFIRM_MS   1000 /* so lange nach dem Interrupt die Lage prüfen */
#define CONFIRM_STEP 50   /* Abstand der Messwerte (Sensor liefert 21 Hz) */
#define CONFIRM_MG   150  /* Abweichung vom ersten Wert in mg (1000 mg = Erdbeschleunigung) */
#define CONFIRM_HITS 3    /* so viele Werte hintereinander darüber */
#define LSB_PER_G    16384 /* ±2 g */

static i2c_master_dev_handle_t s_dev;
static TaskHandle_t s_task;

static esp_err_t wr(uint8_t reg, uint8_t v)
{
    uint8_t w[2] = {reg, v};
    return i2c_master_transmit(s_dev, w, sizeof w, IMU_TIMEOUT);
}

static esp_err_t rd(uint8_t reg, uint8_t *v)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, v, 1, IMU_TIMEOUT);
}

/* CTRL9-Kommando mit Parametern aus CAL1_L..CAL4_H (8 Bytes): schreiben, auf „fertig“ warten, quittieren */
static esp_err_t ctrl9(uint8_t cmd, const uint8_t cal[8])
{
    for (int i = 0; i < 8; i++) {
        if (wr(0x0B + i, cal[i]) != ESP_OK) return ESP_FAIL;
    }
    if (wr(0x0A, cmd) != ESP_OK) return ESP_FAIL;
    uint8_t st = 0;
    for (int i = 0; i < 50 && !(st & 0x80); i++) {
        vTaskDelay(pdMS_TO_TICKS(2));
        if (rd(0x2D, &st) != ESP_OK) st = 0;
    }
    wr(0x0A, 0x00); /* Quittung */
    return (st & 0x80) ? ESP_OK : ESP_ERR_TIMEOUT;
}

/* Beschleunigung in mg (AX_L..AZ_H ab 0x35, LSB zuerst) */
static bool accel(int v[3])
{
    uint8_t reg = 0x35, d[6];
    if (i2c_master_transmit_receive(s_dev, &reg, 1, d, sizeof d, IMU_TIMEOUT) != ESP_OK) return false;
    for (int i = 0; i < 3; i++) v[i] = (int16_t)(d[2 * i] | d[2 * i + 1] << 8) * 1000 / LSB_PER_G;
    return true;
}

/* Nach dem Interrupt: ändert sich die Lage dauerhaft (Anheben, Kippen) oder war es nur Klopfen? */
static bool confirm_lift(void)
{
    int base[3], v[3], hits = 0;
    if (!accel(base)) return false;
    for (int t = 0; t < CONFIRM_MS; t += CONFIRM_STEP) {
        vTaskDelay(pdMS_TO_TICKS(CONFIRM_STEP));
        if (!accel(v)) return false;
        int d2 = 0;
        for (int i = 0; i < 3; i++) d2 += (v[i] - base[i]) * (v[i] - base[i]);
        hits = d2 > CONFIRM_MG * CONFIRM_MG ? hits + 1 : 0;
        if (hits >= CONFIRM_HITS) return true;
    }
    return false;
}

static void IRAM_ATTR on_int(void *arg)
{
    (void)arg;
    BaseType_t woke = pdFALSE;
    vTaskNotifyGiveFromISR(s_task, &woke);
    portYIELD_FROM_ISR(woke);
}

static volatile bool s_checking;

void sk_imu_check(void)
{
    if (!s_task) return;
    s_checking = true;
    xTaskNotifyGive(s_task);
    for (int i = 0; i < 150 && s_checking; i++) vTaskDelay(pdMS_TO_TICKS(10));
}

static void task(void *arg)
{
    (void)arg;
    for (;;) {
        s_checking = false;
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        uint8_t st = 0;
        if (rd(0x2F, &st) != ESP_OK || !(st & 0x20)) continue; /* STATUS1: wirklich Any-Motion? */
        bool want = false;
        if (sk_board_lock(-1)) {
            want = ui_motion_wanted();
            sk_board_unlock();
        }
        if (!want) continue; /* Einstellung aus */
        if (!confirm_lift()) {
            ESP_LOGI(TAG, "Bewegung ohne Lageänderung (Klopfen?) – nichts tun");
            continue;
        }
        if (sk_board_lock(-1)) {
            if (ui_motion_wanted()) {
                ESP_LOGI(TAG, "Bewegung: wecken bzw. Dimmen zurücksetzen");
                ui_input_motion();
            }
            sk_board_unlock();
        }
    }
}

static esp_err_t setup(void)
{
    wr(0x60, 0xB0); /* Reset, dann neu einstellen */
    vTaskDelay(pdMS_TO_TICKS(20));
    esp_err_t err = wr(0x08, 0x00); /* CTRL7: erst alles aus (Bewegung nur so einstellbar) */
    err |= wr(0x02, 0x40);          /* CTRL1: Adresse zählt mit, INT1 noch hochohmig */
    err |= wr(0x09, 0xC0);          /* CTRL8: Quittung über STATUSINT, Bewegung auf INT1 */
    if (err != ESP_OK) return ESP_FAIL;
    /* 1. Satz: Schwellen Any X/Y/Z, No X/Y/Z, MOTION_MODE_CTRL (Any: X|Y|Z, ODER-verknüpft), Satz 1 */
    const uint8_t set1[8] = {ANY_THR, ANY_THR, ANY_THR, 0, 0, 0, 0x07, 0x01};
    /* 2. Satz: Any-Fenster, No-Fenster, Wartezeiten Sig-Motion (ungenutzt), Satz 2 */
    const uint8_t set2[8] = {ANY_WINDOW, 0, 0, 0, 0, 0, 0, 0x02};
    if (ctrl9(0x0E, set1) != ESP_OK || ctrl9(0x0E, set2) != ESP_OK) return ESP_FAIL;
    err = wr(0x03, 0x0D);  /* CTRL2: ±2 g, 21 Hz im Stromsparmodus */
    err |= wr(0x09, 0xC2); /* CTRL8: Any-Motion an */
    err |= wr(0x02, 0x48); /* CTRL1: INT1 als Ausgang (Gegentakt) */
    err |= wr(0x08, 0x01); /* CTRL7: Beschleunigung an */
    return err;
}

bool sk_imu_start(void)
{
    i2c_master_bus_handle_t bus = sk_board_i2c_bus();
    if (!bus || i2c_master_probe(bus, IMU_ADDR, IMU_TIMEOUT) != ESP_OK) {
        ESP_LOGW(TAG, "Lagesensor nicht gefunden – kein Wecken durch Anheben");
        return false;
    }
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = IMU_ADDR,
        .scl_speed_hz = IMU_HZ,
    };
    if (i2c_master_bus_add_device(bus, &cfg, &s_dev) != ESP_OK) return false;
    uint8_t id = 0;
    if (rd(0x00, &id) != ESP_OK || id != 0x05 || setup() != ESP_OK) {
        ESP_LOGW(TAG, "QMI8658: Einstellen fehlgeschlagen (Kennung 0x%02x)", id);
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
        return false;
    }
    if (xTaskCreate(task, "imu", 3072, NULL, 2, &s_task) != pdPASS) return false;
    const gpio_config_t io = {
        .pin_bit_mask = 1ULL << IMU_INT1,
        .mode = GPIO_MODE_INPUT,
        .intr_type = GPIO_INTR_POSEDGE, /* Bewegung beginnt */
    };
    /* Der Interrupt-Dienst läuft schon (sk_knob_start) */
    if (gpio_config(&io) != ESP_OK || gpio_isr_handler_add(IMU_INT1, on_int, NULL) != ESP_OK) {
        ESP_LOGW(TAG, "QMI8658: Interrupt an GPIO%d fehlgeschlagen", IMU_INT1);
        return false;
    }
    ESP_LOGW(TAG, "Lagesensor bereit (Anheben weckt, Interrupt)");
    return true;
}
