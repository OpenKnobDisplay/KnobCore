/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_spin.h – Karussell mit Schwung: Schnelles Drehen wirft es an wie ein Glücksrad, danach rollt es aus und
 * bleibt immer auf dem nächsten Platz stehen, gezählt ab dem, bei dem das Drehen begann (kein Zufall).
 *
 * Langsame Rasten gehen das nichts an (ui_spin_detent liefert false, die Auswahl wechselt wie gewohnt um einen
 * Platz). Erst mehrere schnelle Rasten hintereinander werfen an, jede weitere gibt Schwung dazu. Die Strecke zum
 * Ausrollen wird auf ganze Runden bis dorthin gerundet und die Bremse daran angepasst: kein Ruck und kein Zurückspringen am Ende.
 * Längen in Plätzen, Geschwindigkeit in Plätzen je Sekunde. Ohne LVGL, damit es sich testen lässt.
 */
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define UI_SPIN_FAST_MS 70    /* Rasten in kürzerem Abstand gelten als schnell … */
#define UI_SPIN_START   4     /* … so viele Rasten in einem Zug werfen an */
#define UI_SPIN_V0      6.0f  /* Tempo beim Anwerfen */
#define UI_SPIN_KICK    0.9f  /* … und je weiterer Raste dazu */
#define UI_SPIN_VMAX    11.0f /* schneller ließen sich die Symbole nicht mehr verfolgen */
#define UI_SPIN_BRAKE   6.0f  /* Bremse beim Ausrollen (Plätze/s²) */
#define UI_SPIN_COAST   130   /* ms ohne Raste: ausrollen */
#define UI_SPIN_VMIN    0.5f  /* letztes Stück: nicht beliebig langsam werden */

typedef struct {
    bool on, landing;
    int dir;          /* +1/−1 */
    int fast, last;   /* Rasten in einem Zug (Betrag) und ihre Richtung */
    int from;         /* Platz vor der ersten Raste des Zugs */
    float v, brake, to;
    uint32_t t;       /* letzte Raste */
} ui_spin_t;

/** Raste(n) auswerten; dt_ms = Abstand je Raste. true = gehört dem Schwung, nicht selbst weiterschalten; ist on
 * danach false, wurde das Rad angehalten. at = gewählter Platz vor dieser Raste. */
static inline bool ui_spin_detent(ui_spin_t *s, int n, uint32_t dt_ms, int at, uint32_t now)
{
    const int dir = n < 0 ? -1 : 1, k = n < 0 ? -n : n;
    const bool fast = dt_ms < UI_SPIN_FAST_MS;
    if (!s->on) {
        if (fast && dir == s->last && s->fast) {
            s->fast += k;
        } else { /* neuer Zug; die erste Raste hat noch den Abstand der Ruhe davor */
            s->fast = k;
            s->from = at;
        }
        s->last = dir;
        if (!fast || s->fast < UI_SPIN_START) return false;
        s->on = true;
        s->landing = false;
        s->dir = dir;
        s->v = UI_SPIN_V0;
        s->t = now;
        return true;
    }
    if (dir != s->dir) { /* gegengedreht: anhalten, der Aufrufer rastet auf dem nächsten Platz ein */
        *s = (ui_spin_t){0};
        return true;
    }
    if (!fast) return true; /* rollt aus: einzelne Rasten stören nicht */
    s->v = fminf(UI_SPIN_VMAX, s->v + UI_SPIN_KICK * (float)k);
    s->landing = false;
    s->t = now;
    return true;
}

/** Einen Takt weiter; places = Plätze im Kreis. Liefert die neue Lage. Steht das Rad, ist on danach false und die Lage ein ganzer Platz. */
static inline float ui_spin_step(ui_spin_t *s, float pos, float dt, int places, uint32_t now)
{
    if (!s->on) return pos;
    const float d = (float)s->dir;
    if (!s->landing && now - s->t >= UI_SPIN_COAST) {
        const float way = s->v * s->v / (2 * UI_SPIN_BRAKE);
        /* Strecke bis zum nächsten Platz nach from, dazu so viele Runden, dass sie way am nächsten kommt; nie
         * unter dem halben way, das sähe nach Vollbremsung aus */
        float rest = fmodf(((float)(s->from + s->dir) - pos) * d, (float)places);
        if (rest < 0) rest += (float)places;
        while (rest < way * 0.5f || rest + (float)places / 2 < way) rest += (float)places;
        s->to = roundf(pos + d * rest);
        s->brake = s->v * s->v / (2 * rest);
        s->landing = true;
    }
    if (!s->landing) return pos + d * s->v * dt;
    const float rest = (s->to - pos) * d;
    s->v = fmaxf(UI_SPIN_VMIN, sqrtf(fmaxf(0, 2 * s->brake * rest)));
    if (rest <= s->v * dt) {
        s->on = s->landing = false;
        s->fast = 0;
        return s->to;
    }
    return pos + d * s->v * dt;
}
