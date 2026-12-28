/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_palm.h – Hand auf dem Display erkennen (Handfläche, Ärmel) und vom Finger unterscheiden.
 *
 * Der Touch-Chip meldet je Berührung ein Bit „flächig aufgelegt“. Eine Berührung mit diesem Bit bedient
 * nichts: Der angefangene Tipp wird abgebrochen (SK_PALM_CANCEL), bis zum Abheben kommt nichts mehr an.
 * Bleibt die Hand liegen, meldet SK_PALM_HELD das einmal; die Oberfläche geht dann in den Standby.
 *
 * Kein Thread, keine Sperre, kein Treiber: alle Aufrufe aus dem Task, der den Touch liest. Die Uhr darf
 * überlaufen.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SK_PALM_HOLD_MS 150 /* so lange liegt die Hand, bis sie zählt (600 war dem Nutzer zu träge; das Bit kommt nach 0–75 ms) */
#define SK_PALM_GAP_MS  250 /* so lange ohne Berührung: abgehoben. Die Hand wackelt, kurze Lücken zählen nicht */
#define SK_PALM_MIN     2   /* so viele Meldungen mit Bit, bis die Berührung als Hand gilt */
#define SK_PALM_SHARE   70  /* … und so viel Prozent der Meldungen müssen das Bit tragen (seit dem ersten) */

enum { SK_PALM_NONE = 0, SK_PALM_CANCEL = 1, SK_PALM_HELD = 2, SK_PALM_END = 4 };

typedef struct {
    bool on;                  /* Berührung läuft (oder kurze Lücke) */
    bool palm, held;          /* gilt als Hand; schon gemeldet */
    uint32_t t0, t_bit, t_last;
    int n, n_bit, n_since;    /* Meldungen, davon mit Bit, Meldungen seit dem ersten Bit */
    int run, run_max;         /* Meldungen mit Bit in Folge */
} sk_palm_t;

/** Eine Meldung des Chips auswerten; bit zählt nur bei touched. Gibt SK_PALM_…-Bits zurück. Bei SK_PALM_END stehen
 * die Zahlen der beendeten Berührung noch in p, die nächste setzt sie zurück. */
static inline int sk_palm_update(sk_palm_t *p, bool touched, bool bit, uint32_t now)
{
    int ev = SK_PALM_NONE;
    if (p->on && now - p->t_last >= SK_PALM_GAP_MS) {
        p->on = false;
        ev |= SK_PALM_END;
        if (touched) return ev; /* neue Berührung: ab der nächsten Meldung (die Zahlen bleiben so lesbar) */
    }
    if (!touched) return ev;
    if (!p->on) *p = (sk_palm_t){.on = true, .t0 = now};
    p->t_last = now;
    p->n++;
    if (bit) {
        if (!p->n_bit) p->t_bit = now;
        p->n_bit++;
        if (++p->run > p->run_max) p->run_max = p->run;
    } else {
        p->run = 0;
    }
    if (p->n_bit) p->n_since++;
    if (!p->palm && p->n_bit >= SK_PALM_MIN && p->n_bit * 100 >= p->n_since * SK_PALM_SHARE) {
        p->palm = true;
        ev |= SK_PALM_CANCEL;
    }
    if (p->palm && !p->held && now - p->t_bit >= SK_PALM_HOLD_MS && p->n_bit * 100 >= p->n_since * SK_PALM_SHARE) {
        p->held = true;
        ev |= SK_PALM_HELD;
    }
    return ev;
}

/** Liegt gerade eine Hand auf (auch in einer kurzen Lücke)? Dann keine Berührung weitergeben. */
static inline bool sk_palm_blocks(const sk_palm_t *p) { return p->on && p->palm; }
