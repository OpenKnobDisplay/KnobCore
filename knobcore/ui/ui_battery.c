/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_battery.c – Akkuanzeige: Sichtbarkeit, Füllstand, Warnung (Zeichnen in ui_app.c).
 */
#include "ui_battery.h"

static int clamp_percent(int p)
{
    return p < 0 ? 0 : p > 100 ? 100 : p;
}

static bool on_battery(const ui_battery_t *b, bool ok)
{
    return ok && b->present && !b->usb;
}

ui_battery_mode_t ui_battery_mode(const ui_battery_t *b, bool ok)
{
    if (!ok || !b->present) return UI_BATT_NONE;
    if (!b->usb) return UI_BATT_DISCHARGING;
    return b->charging ? UI_BATT_CHARGING : UI_BATT_USB;
}

int ui_battery_percent(const ui_battery_t *b)
{
    return clamp_percent(b->percent);
}

ui_battery_view_t ui_battery_view(const ui_battery_t *b, bool ok)
{
    ui_battery_view_t v = {0};
    if (!on_battery(b, ok)) return v;
    int p = clamp_percent(b->percent);
    v.show = true;
    v.fill = (p + 4) / 5 * 5;
    v.low = p <= UI_BATTERY_LOW;
    return v;
}

bool ui_battery_warn(const ui_battery_t *b, bool ok, bool *armed)
{
    if (!ok || !b->present) return false;
    int p = clamp_percent(b->percent);
    if (b->usb || p >= UI_BATTERY_REARM) {
        *armed = true;
        return false;
    }
    if (*armed && p <= UI_BATTERY_WARN) {
        *armed = false;
        return true;
    }
    return false;
}
