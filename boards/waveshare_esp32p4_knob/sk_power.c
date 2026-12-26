/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_power.c – Akkustand und USB vom Power-Chip AXP2101.
 *
 * Register wie in der Werks-Firmware von Waveshare (examples/factory, power_service.c, und
 * examples/esp-idf/05_axp2101):
 *   0x00 Status 1: Bit 5 USB-Spannung gut, Bit 3 Akku erkannt
 *   0x01 Status 2: Bit 6..5 Richtung (1 = lädt, 2 = entlädt, 0 = Ruhe)
 *                  Bit 2..0 Ladephase (0 schwach, 1 Vorladen, 2 konstanter Strom, 3 konstante Spannung, 4 fertig, 5 lädt nicht)
 *   0x03 Chip-Kennung (0x47 oder 0x4A)
 *   0x10 Bit 0: ausschalten
 *   0x27 Einschalttaste (gelesen 19.12.: 0x14 = ein nach 128 ms, aus nach 6 s, „lang“ ab 1,5 s)
 *   0x30 Messwandler (ADC) je Kanal ein: Bit 0 Akkuspannung, Bit 3 Systemspannung
 *   0x34/0x35 Akkuspannung in mV (oberes Byte nur Bit 4..0; wie examples/esp-idf/05_axp2101)
 *   0x3A/0x3B Systemspannung in mV (oberes Byte Bit 5..0)
 *   0x61..0x64 Laden: Vorladestrom, Ladestrom, Endstrom, Ladespannung (nur gelesen, fürs Log); 0x16 Bit 2..0 Grenze am USB
 *   Einen Strom misst der Chip nicht, auch keine Restzeit: beides schätzt ui_estimate.c.
 *   0xA4 Ladestand in % (Ladezustandsschätzung des Chips, „Fuel Gauge“)
 *   0x18 Bit 3 Schätzung ein, 0x68 Bit 0 Akkuerkennung ein (beim Start gesetzt, wie die Werks-Firmware)
 *
 * Den I2C-Bus richtet der Board Manager für den Touch ein; hier wird er nur mitbenutzt (der
 * I2C-Treiber sperrt den Bus je Übertragung selbst). Gelesen wird im LVGL-Task, alle 5 s.
 */
#include "sk_power.h"
#include "sk_board.h"

#include "driver/i2c_master.h"
#include "esp_log.h"

static const char *TAG = "sk_power";

#define AXP_ADDR       0x34
#define AXP_HZ         400000
#define AXP_TIMEOUT_MS 20
#define REG_STATUS1    0x00
#define REG_CHIP_ID    0x03
#define REG_POWER_OFF  0x10
#define REG_GAUGE_CTRL 0x18
#define REG_ADC_CTRL   0x30
#define REG_VBAT       0x34
#define REG_VSYS       0x3A
#define REG_BAT_DET    0x68
#define REG_PERCENT    0xA4
#define REG_USB_LIMIT  0x16
#define REG_CHARGE     0x61
#define PHASE_DONE     4

static i2c_master_dev_handle_t s_dev;
static ui_battery_t s_last;
static int s_phase = -1;
static bool s_logged;

static esp_err_t rd(uint8_t reg, uint8_t *buf, size_t n)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, buf, n, AXP_TIMEOUT_MS);
}

static esp_err_t set_bits(uint8_t reg, uint8_t bits)
{
    uint8_t v;
    esp_err_t err = rd(reg, &v, 1);
    if (err != ESP_OK || (v & bits) == bits) return err;
    uint8_t w[2] = {reg, (uint8_t)(v | bits)};
    return i2c_master_transmit(s_dev, w, sizeof w, AXP_TIMEOUT_MS);
}

esp_err_t sk_power_init(void)
{
    if (s_dev) return ESP_OK;
    i2c_master_bus_handle_t bus = sk_board_i2c_bus();
    if (!bus) {
        ESP_LOGW(TAG, "kein I2C-Bus – keine Akkuanzeige");
        return ESP_ERR_NOT_FOUND;
    }
    const i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = AXP_ADDR,
        .scl_speed_hz = AXP_HZ,
    };
    esp_err_t err = i2c_master_bus_add_device(bus, &cfg, &s_dev);
    if (err != ESP_OK) return err;
    uint8_t id = 0;
    if (rd(REG_CHIP_ID, &id, 1) != ESP_OK || (id != 0x47 && id != 0x4A)) {
        ESP_LOGW(TAG, "AXP2101 antwortet nicht (Kennung 0x%02x) – keine Akkuanzeige", id);
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
        return ESP_ERR_NOT_FOUND;
    }
    if (set_bits(REG_GAUGE_CTRL, 1 << 3) != ESP_OK || set_bits(REG_BAT_DET, 1 << 0) != ESP_OK) {
        ESP_LOGW(TAG, "AXP2101: Ladestandsschätzung nicht eingeschaltet");
    }
    if (set_bits(REG_ADC_CTRL, (1 << 0) | (1 << 3)) != ESP_OK) {
        ESP_LOGW(TAG, "AXP2101: Spannungsmessung nicht eingeschaltet");
    }
    ESP_LOGI(TAG, "AXP2101 gefunden (Kennung 0x%02x)", id);
    uint8_t ch[4], lim;
    if (rd(REG_CHARGE, ch, sizeof ch) == ESP_OK && rd(REG_USB_LIMIT, &lim, 1) == ESP_OK) {
        const int i = ch[1] & 0x1F; /* bis Stufe 8 je 25 mA, darüber je 100 mA */
        ESP_LOGI(TAG, "Laden: %d mA (Register 61..64: %02x %02x %02x %02x, 16: %02x)", i <= 8 ? 25 * i : 200 + 100 * (i - 8),
                 ch[0], ch[1], ch[2], ch[3], lim);
    }
    return ESP_OK;
}

/* Stromschienen einmal ins Log (Entwicklung): welche Wandler und LDOs an sind und mit welcher
 * Spannungsstufe. 0x80 DCDC1..5 an (Bit 0..4), 0x82..0x86 deren Spannung; 0x90 ALDO1..4, BLDO1..2,
 * CPUSLDO, DLDO1 an (Bit 0..7), 0x91 Bit 0 DLDO2; 0x92..0x9A deren Spannung (Stufen laut Datenblatt). */
void sk_power_log_rails(void)
{
    uint8_t dc[7], ldo[11];
    if (!s_dev || rd(0x80, dc, sizeof dc) != ESP_OK || rd(0x90, ldo, sizeof ldo) != ESP_OK) return;
    ESP_LOGW(TAG, "Schienen: DCDC an=0x%02x V=%02x %02x %02x %02x %02x | LDO an=0x%02x 0x%02x "
             "V=%02x %02x %02x %02x %02x %02x %02x %02x %02x",
             dc[0], dc[2], dc[3], dc[4], dc[5], dc[6], ldo[0], ldo[1], ldo[2], ldo[3], ldo[4], ldo[5], ldo[6],
             ldo[7], ldo[8], ldo[9], ldo[10]);
}

bool sk_power_read(ui_battery_t *out)
{
    if (!s_dev) return false;
    uint8_t st[2], pct;
    if (rd(REG_STATUS1, st, sizeof st) != ESP_OK || rd(REG_PERCENT, &pct, 1) != ESP_OK) return false;
    out->present = st[0] & (1 << 3);
    out->usb = st[0] & (1 << 5);
    out->charging = ((st[1] >> 5) & 0x03) == 1;
    out->percent = pct > 100 ? 100 : pct;
    out->full = out->usb && (st[1] & 0x07) == PHASE_DONE;
    if (out->usb && (st[1] & 0x07) != s_phase) { /* für die Ladekurve: wann der Regler umschaltet */
        s_phase = st[1] & 0x07;
        ESP_LOGI(TAG, "Ladephase %d bei %d %%", s_phase, pct);
    }
    /* Log nur bei Wechsel (USB, Akku, Laden) oder je 10 % */
    if (!s_logged || out->present != s_last.present || out->usb != s_last.usb ||
        out->charging != s_last.charging || out->percent / 10 != s_last.percent / 10) {
        ESP_LOGI(TAG, "Akku %s, %d %%, USB %s%s", out->present ? "da" : "fehlt", out->percent,
                 out->usb ? "an" : "aus", out->charging ? ", lädt" : "");
        s_logged = true;
    }
    s_last = *out;
    return true;
}

/* Messwert in mV aus zwei Registern (oberes Byte zuerst, mask = gültige Bits darin) */
static int rd_mv(uint8_t reg, uint8_t mask)
{
    uint8_t v[2];
    if (rd(reg, v, sizeof v) != ESP_OK) return 0;
    return ((v[0] & mask) << 8) | v[1];
}

bool sk_power_measure(sk_power_meas_t *out)
{
    if (!s_dev) return false;
    uint8_t st[2], pct;
    if (rd(REG_STATUS1, st, sizeof st) != ESP_OK || rd(REG_PERCENT, &pct, 1) != ESP_OK) return false;
    out->bat.present = st[0] & (1 << 3);
    out->bat.usb = st[0] & (1 << 5);
    out->bat.charging = ((st[1] >> 5) & 0x03) == 1;
    out->bat.percent = pct > 100 ? 100 : pct;
    out->vbat_mv = out->bat.present ? rd_mv(REG_VBAT, 0x1F) : 0;
    out->vsys_mv = rd_mv(REG_VSYS, 0x3F);
    return true;
}

/* Ausschalten über den Power-Chip: Register 0x10 Bit 0 (wie das Halten des Knopfs über 6 s, eingestellt
 * in 0x27/0x22). Einschalten danach mit kurzem Druck auf den Knopf. */
void sk_power_off(void)
{
    if (!s_dev) {
        ESP_LOGW(TAG, "kein Power-Chip – Ausschalten nicht möglich");
        return;
    }
    ESP_LOGW(TAG, "Ausschalten");
    esp_err_t err = set_bits(REG_POWER_OFF, 1 << 0);
    if (err != ESP_OK) ESP_LOGE(TAG, "Ausschalten fehlgeschlagen (%s)", esp_err_to_name(err));
}
