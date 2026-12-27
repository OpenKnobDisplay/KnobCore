/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_estimate.c – Restlaufzeit und Ladedauer schätzen.
 */
#include "ui_estimate.h"

#include <math.h>
#include <string.h>

/* --- Startwerte (neue Messungen nur hier eintragen); den eingebauten Akku lernt das Gerät selbst dazu */

/* Verbrauch in % des Ladestands je Stunde: Grundwert + Anteil je % Helligkeit.
 * Wach: aus ~280 mA bei 50 % und angenommenen 800 mAh gerechnet, noch nicht nachgemessen.
 * Display aus: Nacht 23./24.12.2026. Uhr: Nacht 25./26.12.2026 (rund 1 %/h bei 20 % Helligkeit). */
#define AWAKE_BASE 25.0f
#define AWAKE_LIGHT 0.2f
#define DARK_RATE 0.9f
#define CLOCK_LIGHT 0.007f

/* Ladekurve: Sekunden je Prozent bis zu diesem Ladestand (Protokolle 20. und 25.12.2026, ab 77 % gemessen;
 * darunter angenommen). Zum Ende hin senkt der Laderegler den Strom. */
static const struct {
    int until, sec;
} CHARGE[] = {{80, 90}, {85, 100}, {90, 120}, {95, 200}, {100, 245}};

/* --- */

#define LEARN_STEP 10 /* so viele Prozent je Lernschritt */
#define LEARN_JUMP 3  /* größere Sprünge: Der Power-Chip hat sich neu eingeschätzt, das ist kein Verbrauch */
#define SCALE_MIN 20
#define SCALE_MAX 500

#define DAY_S 86400u

static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static int round_to(int v, int step)
{
    return (v + step / 2) / step * step;
}

static float factor(int scale)
{
    return (float)clamp(scale ? scale : 100, SCALE_MIN, SCALE_MAX) / 100;
}

/* Verbrauch in % je Stunde */
static float rate(ui_estimate_state_t state, const ui_estimate_cfg_t *c, const ui_estimate_scale_t *s)
{
    if (state == UI_EST_AWAKE) return (AWAKE_BASE + AWAKE_LIGHT * (float)clamp(c->brightness, 0, 100)) * factor(s->awake);
    if (state == UI_EST_CLOCK) return (DARK_RATE + CLOCK_LIGHT * (float)clamp(c->clock_brightness, 0, 100)) * factor(s->clock);
    return DARK_RATE * factor(s->dark);
}

int ui_estimate_runtime(int percent, const ui_estimate_cfg_t *c)
{
    percent = clamp(percent, 0, 100);
    if (!percent) return 0;
    const float awake = rate(UI_EST_AWAKE, c, &c->scale);
    const float asleep = rate(c->clock ? UI_EST_CLOCK : UI_EST_DARK, c, &c->scale);
    const float use = c->never_sleeps ? 1 : (float)clamp(c->use_min, 0, 1440) / 1440;
    const int min = (int)((float)percent * 60 / (use * awake + (1 - use) * asleep));
    if (min < 60) return round_to(min, 10) > 10 ? round_to(min, 10) : 10;
    if (min < 10 * 60) return round_to(min, 60);
    if (min < 45 * 60) return round_to(min, 5 * 60);
    return round_to(min, 24 * 60);
}

/* Ladedauer nach der Kurve im Code, in Sekunden */
static int charge_sec(int from, int to)
{
    int sec = 0;
    unsigned k = 0;
    for (int p = from; p < to; p++) {
        while (p >= CHARGE[k].until) k++;
        sec += CHARGE[k].sec;
    }
    return sec;
}

int ui_estimate_charge(int percent, int scale)
{
    const int min = (int)ceilf((float)charge_sec(clamp(percent, 0, 100), 100) * factor(scale) / 60);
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

static int scaled(int scale, float by)
{
    return clamp((int)lroundf(factor(scale) * 100 * by), SCALE_MIN, SCALE_MAX);
}

static bool learn_battery(const ui_estimate_learn_t *l, ui_estimate_scale_t *s)
{
    float sum = 0;
    for (int i = 0; i < UI_EST_STATES; i++) sum += l->at_edge[i];
    if (sum <= 0) return false;
    const float ratio = fminf(4, fmaxf(0.25f, (float)(l->from - l->percent) / sum)); /* echter zu erwartetem Verbrauch */
    /* Jeder Zustand wird so weit korrigiert, wie er beteiligt war: Eine dunkle Nacht sagt nichts über „wach“ */
    int *const f[UI_EST_STATES] = {&s->awake, &s->clock, &s->dark};
    for (int i = 0; i < UI_EST_STATES; i++) *f[i] = scaled(*f[i], powf(ratio, l->at_edge[i] / sum));
    return true;
}

bool ui_estimate_learn(ui_estimate_learn_t *l, uint32_t now, int percent, ui_estimate_source_t source, ui_estimate_state_t state,
                       const ui_estimate_cfg_t *c, ui_estimate_scale_t *scale)
{
    percent = clamp(percent, 0, 100);
    const int moved = source == UI_EST_BATTERY ? l->percent - percent : percent - l->percent; /* > 0: erwartete Richtung */
    if (!l->started || source != l->source || source == UI_EST_IDLE || moved < 0 || moved > LEARN_JUMP) {
        /* im Schlaf angesteckt: Der Verbrauch bis dahin ist noch nicht ausgewertet, jetzt darf gespeichert werden */
        const bool changed = l->started && l->source == UI_EST_BATTERY && source != UI_EST_BATTERY &&
                             l->from - l->percent >= LEARN_STEP && learn_battery(l, scale);
        memset(l, 0, sizeof *l);
        l->started = true;
        l->source = source;
        l->percent = l->from = percent;
        l->last = now;
        l->state = state;
        return changed;
    }
    const float sec = (float)(now - l->last) / 1000; /* die vergangene Zeit gehört zum vorigen Zustand */
    l->want[l->state] += rate(l->state, c, scale) * sec / 3600;
    l->sec += sec;
    l->last = now;
    l->state = state;
    if (moved) {
        l->percent = percent;
        if (l->edge) {
            memcpy(l->at_edge, l->want, sizeof l->want);
            l->sec_at_edge = l->sec;
        } else { /* erster Wechsel: Der Stand davor war angebrochen */
            l->edge = true;
            l->from = percent;
            memset(l->want, 0, sizeof l->want);
            l->sec = 0;
        }
    }
    const int done = l->from > l->percent ? l->from - l->percent : l->percent - l->from;
    if (done < LEARN_STEP || (source == UI_EST_BATTERY && state != UI_EST_AWAKE)) return false;
    bool changed;
    if (source == UI_EST_BATTERY) {
        changed = learn_battery(l, scale);
    } else { /* Mittel aus bisher und gemessen */
        const float measured = l->sec_at_edge / (float)charge_sec(l->from, l->percent);
        scale->charge = scaled(scale->charge, (1 + measured / factor(scale->charge)) / 2);
        changed = true;
    }
    /* weiter ab dem letzten Wechsel; die Zeit seitdem zählt schon zum nächsten Abschnitt */
    l->from = l->percent;
    for (int i = 0; i < UI_EST_STATES; i++) l->want[i] -= l->at_edge[i], l->at_edge[i] = 0;
    l->sec -= l->sec_at_edge;
    l->sec_at_edge = 0;
    return changed;
}
