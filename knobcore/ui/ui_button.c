/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_button.c – Knopf am Gehäuse: kurz, halten (siehe ui_button.h).
 */
#include "ui_button.h"

ui_btn_event_t ui_btn_update(ui_btn_t *b, bool down, uint32_t now_ms)
{
    uint32_t dt = now_ms - b->t_change;
    if (down != b->down) {
        b->down = down;
        b->t_change = now_ms;
        if (down) return UI_BTN_NONE; /* gedrückt: erst beim Loslassen oder Halten entscheiden */
        if (b->held) {                /* Ende eines gemeldeten Haltens */
            b->held = false;
            return UI_BTN_NONE;
        }
        /* zu kurz: Störung; zu lang: weder kurz noch halten */
        return dt < UI_BTN_MIN_MS || dt > UI_BTN_CLICK_MAX_MS ? UI_BTN_NONE : UI_BTN_CLICK;
    }
    if (down && !b->held && dt >= UI_BTN_HOLD_MS) {
        b->held = true;
        return UI_BTN_HOLD;
    }
    return UI_BTN_NONE;
}
