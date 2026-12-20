/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_button.h – Knopf am Gehäuse (PWR): kurz und halten erkennen. Ohne LVGL, testbar.
 *
 * Aufrufer meldet regelmäßig (z. B. alle 10 ms) den Pegel; die Erkennung liefert höchstens ein
 * Ereignis je Aufruf:
 *   kurz:   beim Loslassen, wenn kürzer als UI_BTN_CLICK_MAX_MS (länger, aber unter „halten“: nichts)
 *   halten: UI_BTN_HOLD_MS gedrückt, sofort (das Loslassen danach zählt nicht)
 * Der Power-Chip schaltet nach 6 s Halten selbst hart aus; halten muss deutlich darunter liegen.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define UI_BTN_HOLD_MS 2000 /* halten; Power-Chip: 6 s = aus */
#define UI_BTN_MIN_MS  30   /* kürzere Drücke sind Störungen */
#define UI_BTN_CLICK_MAX_MS 600 /* länger ist kein kurzer Druck mehr (gemessen: 110–190 ms) */

typedef enum {
    UI_BTN_NONE,
    UI_BTN_CLICK,
    UI_BTN_HOLD,
} ui_btn_event_t;

typedef struct {
    bool down;         /* zuletzt gemeldeter Pegel */
    bool held;         /* halten schon gemeldet: Rest des Drucks ignorieren */
    uint32_t t_change; /* Zeit des letzten Pegelwechsels */
} ui_btn_t;

ui_btn_event_t ui_btn_update(ui_btn_t *b, bool down, uint32_t now_ms);
