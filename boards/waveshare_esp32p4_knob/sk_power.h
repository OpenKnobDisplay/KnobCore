/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_power.h – Akku und USB über den Power-Chip AXP2101 (I2C 0x34, am selben Bus wie der Touch).
 */
#pragma once

#include "esp_err.h"
#include "ui.h"

#include <stdbool.h>

/** Nach dem Display-Start aufrufen (der Touch richtet den I2C-Bus ein). */
esp_err_t sk_power_init(void);

/** Akkustand lesen (~0,2 ms I2C). Für ui_config_t.battery; false = Chip fehlt oder antwortet nicht. */
bool sk_power_read(ui_battery_t *out);
/** Messung für das Akkuprotokoll (sk_powerlog.c): Stand wie sk_power_read, dazu Spannungen in mV
 * (0 = nicht gemessen). Ohne Log; aus jedem Task aufrufbar (der I2C-Treiber sperrt den Bus selbst). */
typedef struct {
    ui_battery_t bat;
    int vbat_mv; /* Akkuspannung */
    int vsys_mv; /* Systemspannung (hinter dem Power-Chip) */
} sk_power_meas_t;
bool sk_power_measure(sk_power_meas_t *out);

/** Gerät ausschalten (Power-Chip). Kehrt bei Erfolg nicht zurück; Einschalten mit dem Knopf. */
void sk_power_off(void);

/** Stromschienen des AXP2101 einmal ins Log (Entwicklung). */
void sk_power_log_rails(void);
