/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_estimate.c – Restlaufzeit und Ladedauer schätzen.
 */
#include "ui_estimate.h"

#include "sk_night.h"

/* --- Messwerte (vorläufig; neue Messungen nur hier eintragen) */

/* Verbrauch in % des Ladestands je Stunde: Grundwert + Anteil je % Helligkeit.
 * Wach: aus ~280 mA bei 50 % und angenommenen 800 mAh gerechnet, noch nicht nachgemessen.
 * Display aus: Nacht 23./24.12.2026. Uhr: Nacht 25./26.12.2026 (rund 1 %/h). */
#define AWAKE_BASE 25.0f
#define AWAKE_LIGHT 0.2f
#define DARK_RATE 0.9f
#define CLOCK_LIGHT 0.004f

/* Ladekurve: Sekunden je Prozent bis zu diesem Ladestand (Protokolle 20. und 25.12.2026, ab 77 % gemessen;
 * darunter angenommen). Zum Ende hin senkt der Laderegler den Strom. */
static const struct {
    int until, sec;
} CHARGE[] = {{80, 90}, {85, 100}, {90, 120}, {95, 200}, {100, 245}};

/* --- */

#define DAY_S 86400u

static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static int round_to(int v, int step)
{
    return (v + step / 2) / step * step;
}

int ui_estimate_runtime(int percent, const ui_estimate_cfg_t *c)
{
    percent = clamp(percent, 0, 100);
    if (!percent) return 0;
    const float awake = AWAKE_BASE + AWAKE_LIGHT * (float)clamp(c->brightness, 0, 100);
    const float clock = DARK_RATE + CLOCK_LIGHT * (float)clamp(c->clock_brightness, 0, 100);
    float asleep = 0; /* Mittel über den Tag */
    for (int h = 0; h < 24; h++) asleep += (c->clock && !sk_night(c->night_dark, h) ? clock : DARK_RATE) / 24;
    const float use = c->never_sleeps ? 1 : (float)clamp(c->use_min, 0, 1440) / 1440;
    const int min = (int)((float)percent * 60 / (use * awake + (1 - use) * asleep));
    if (min < 60) return round_to(min, 10) > 10 ? round_to(min, 10) : 10;
    if (min < 10 * 60) return round_to(min, 60);
    if (min < 45 * 60) return round_to(min, 5 * 60);
    return round_to(min, 24 * 60);
}

int ui_estimate_charge(int percent)
{
    int sec = 0;
    unsigned k = 0;
    for (int p = clamp(percent, 0, 100); p < 100; p++) {
        while (p >= CHARGE[k].until) k++;
        sec += CHARGE[k].sec;
    }
    const int min = (sec + 59) / 60;
    return min < 115 ? round_to(min, 5) : round_to(min, 30);
}

int ui_estimate_use(ui_estimate_use_t *u, uint32_t now, bool battery, bool awake, int old_min)
{
    if (u->started && u->battery) { /* die vergangene Zeit gehört zum vorigen Zustand */
        const uint64_t ms = (uint64_t)(now - u->last) + u->rest_ms;
        const uint32_t s = (uint32_t)(ms / 1000);
        u->rest_ms = (uint32_t)(ms % 1000);
        u->total_s += s;
        if (u->awake) u->awake_s += s;
    }
    u->started = true;
    u->last = now;
    u->battery = battery;
    u->awake = awake;
    if (u->total_s < DAY_S || !awake) return -1;
    const int min = (int)((uint64_t)u->awake_s * 1440 / u->total_s);
    u->total_s = u->awake_s = 0;
    return (clamp(old_min, 0, 1440) + min + 1) / 2;
}
