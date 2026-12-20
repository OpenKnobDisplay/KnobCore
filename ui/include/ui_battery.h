/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_battery.h – Akkuanzeige: was gezeigt wird (ohne LVGL, Host-Tests in test_battery.c).
 *
 * Wie die Werks-Firmware von Waveshare: Symbol nur im Akkubetrieb (Akku erkannt, kein USB).
 */
#pragma once

#include "ui.h"

#include <stdbool.h>

#define UI_BATTERY_LOW  15 /* ab hier (in %) rote Füllung */
#define UI_BATTERY_WARN 10 /* einmal „Akku fast leer“ melden … */
#define UI_BATTERY_REARM 15 /* … und erst wieder, wenn der Akku darüber lag oder USB dran war */

typedef struct {
    bool show; /* Symbol sichtbar */
    int fill;  /* Füllung in %, auf 5er-Stufen gerundet (aufgerundet: 1 % zeigt noch etwas) */
    bool low;  /* rot */
} ui_battery_view_t;

/** Anzeige aus dem gemessenen Stand. ok = false: Messung fehlgeschlagen (Symbol aus). */
ui_battery_view_t ui_battery_view(const ui_battery_t *b, bool ok);

/** Zustand für die Einstellung „Akku“ (Text in scr_opts.c). */
typedef enum {
    UI_BATT_NONE = 0, /* kein Akku oder Messung fehlgeschlagen */
    UI_BATT_DISCHARGING, /* Akkubetrieb */
    UI_BATT_CHARGING,    /* USB, lädt */
    UI_BATT_USB,         /* USB, lädt nicht (voll) */
} ui_battery_mode_t;

ui_battery_mode_t ui_battery_mode(const ui_battery_t *b, bool ok);

/** Ladestand 0–100 (begrenzt). */
int ui_battery_percent(const ui_battery_t *b);

/** true genau einmal, wenn der Akku im Akkubetrieb auf UI_BATTERY_WARN % fällt. armed: Zustand des
 * Aufrufers, anfangs true. */
bool ui_battery_warn(const ui_battery_t *b, bool ok, bool *armed);
