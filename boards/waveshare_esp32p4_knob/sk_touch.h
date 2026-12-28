/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/** sk_touch.h – Touch-Chip CST9217 lesen, mit Erkennung einer aufgelegten Hand (sk_palm.h). */
#pragma once

#include "esp_lcd_touch.h"

/** Lesefunktion des Treibers ersetzen; vor dem Anmelden bei LVGL aufrufen. */
void sk_touch_attach(esp_lcd_touch_handle_t tp);
