/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_pm.h – Prozessortakt im Standby senken (Power-Management von ESP-IDF, DFS).
 *
 * Der Treiber des Bilddatenstroms (esp_lcd_panel_dpi.c) hält ab dem Start eine Sperre, die den
 * Prozessor auf dem *eingestellten* Höchsttakt hält. Statt das Panel abzubauen, setzen wir diesen
 * Höchsttakt im Standby herab: Sind Sparen erlaubt (UI: Standby, Akku) und das Panel im Schlaf
 * (Display aus), laufen beide Kerne mit 40 MHz; zeigt der Standby die Uhr (Panel wach), mit
 * SOKNOB_PM_CLOCK_MHZ (menuconfig, Vorgabe 100). Im Betrieb immer voller Takt.
 */
#pragma once

#include <stdbool.h>

/** Früh in app_main aufrufen (vor Display und UI). */
void sk_pm_init(void);

/** Sparen erlaubt (UI-Callback power_save: Standby, Akkubetrieb bzw. SOKNOB_SAVE_ON_USB). */
void sk_pm_set_saving(bool on);

/** Panel schläft (true) bzw. wird gleich geweckt (false, vor Sleep Out). Aus dem Helligkeits-Task. */
void sk_pm_panel_asleep(bool asleep);
