/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_estimate.h – grobe Schätzung: wie lange der Akku hält und wie lange er lädt (ohne LVGL, Host-Tests in
 * test_estimate.c).
 *
 * Der Power-Chip misst keinen Strom. Die Restlaufzeit kommt daher aus Messwerten je Zustand (wach, Uhr, Display aus),
 * gewichtet mit den aktuellen Einstellungen und der gelernten Bedienzeit je Tag; die Ladedauer aus einer gemessenen Ladekurve.
 * Alle Messwerte stehen oben in ui_estimate.c.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define UI_EST_USE_MIN 30 /* angenommene Bedienung in Minuten je Tag, bis das Gerät sie selbst kennt */

/** Was den Verbrauch im Akkubetrieb bestimmt. */
typedef struct {
    int brightness;       /* Helligkeit wach, in % */
    bool clock;           /* im Schlafmodus Uhr statt Display aus */
    int clock_brightness; /* Helligkeit der Uhr, in % */
    int night_dark;       /* Uhr nachts aus (sk_night.h), 0 = nie */
    bool never_sleeps;    /* Schlafmodus „Nie“ */
    int use_min;          /* wach in Minuten je Tag */
} ui_estimate_cfg_t;

/** Restlaufzeit in Minuten, auf eine ehrliche Genauigkeit gerundet (Stunden, ab 2 Tagen Tage). 0 = leer. */
int ui_estimate_runtime(int percent, const ui_estimate_cfg_t *c);

/** Minuten bis voll, gerundet auf 5 (ab 2 Stunden auf 30). 0 = gleich voll. */
int ui_estimate_charge(int percent);

/** Mitzählen, wie lange das Gerät am Akku wach ist. */
typedef struct {
    uint32_t last;
    bool started, battery, awake; /* Zustand seit last */
    uint32_t total_s, awake_s, rest_ms;
} ui_estimate_use_t;

/** Bei jedem Lesen des Akkus aufrufen (now in ms). Nach einem Tag Akkubetrieb und nur wach (dann darf gespeichert werden) liefert
 * es die neue Bedienzeit je Tag (Mittel aus alter und gemessener), sonst -1. */
int ui_estimate_use(ui_estimate_use_t *u, uint32_t now, bool battery, bool awake, int old_min);
