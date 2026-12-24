/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_night.h – Nachtzeit für „Nachts dunkel“: Im Akkubetrieb bleibt das Display im Standby dunkel statt die Uhr zu zeigen.
 *
 * Der Zeitraum steht als eine Zahl in den Einstellungen: Beginn × 100 + Ende in vollen Stunden (2306 = 23 bis
 * 6 Uhr, 7 = 0 bis 7 Uhr), 0 = aus.
 */
#ifndef SK_NIGHT_H
#define SK_NIGHT_H

#include <stdbool.h>

static inline bool sk_night(int range, int hour)
{
    if (range <= 0) return false;
    const int from = range / 100, to = range % 100;
    return from < to ? hour >= from && hour < to : hour >= from || hour < to;
}

#endif
