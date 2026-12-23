/* SPDX-FileCopyrightText: 2026 KnobCore contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_netwait.h – nach dem Wecken auf die Verbindung warten, ohne die Bedienung aufzuhalten.
 *
 * Im Standby ist der Funkchip aus; nach dem Wecken dauert es einige Sekunden, bis das Netz wieder da ist.
 * Regel für alle Apps: So lange bleibt der letzte Stand sichtbar und bedienbar. Eingaben ändern die Anzeige
 * sofort und werden gesammelt; steht die Verbindung, geht nur der letzte Stand hinaus. Kommt sie nicht
 * rechtzeitig, verfallen die Eingaben (nichts passiert erst Minuten später), die Anzeige springt zurück und
 * die Oberfläche zeigt ui_toast_unsent().
 *
 * Hier steht nur der gemeinsame Ablauf; das Sammeln und Senden kennt die App. Kein Thread, keine Sperre:
 * alle Aufrufe aus demselben Task oder unter der Sperre der App. Die Uhr darf überlaufen.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SK_NETWAIT_MS 8000 /* so lange warten; üblich sind etwa 3 s */

typedef enum {
    SK_NETWAIT_IDLE,    /* wartet nicht */
    SK_NETWAIT_WAITING, /* Eingaben sammeln */
    SK_NETWAIT_UP,      /* Verbindung steht: jetzt senden (nur einmal gemeldet) */
    SK_NETWAIT_FAILED,  /* nicht rechtzeitig: Eingaben verwerfen (nur einmal gemeldet) */
} sk_netwait_state_t;

typedef struct {
    bool on;
    uint32_t t0; /* Zeitpunkt des Weckens */
} sk_netwait_t;

/** Geweckt, Verbindung fehlt noch. */
static inline void sk_netwait_start(sk_netwait_t *w, uint32_t now)
{
    w->on = true;
    w->t0 = now;
}

/** Abbrechen (z. B. wieder Standby). Eingaben verwirft die App selbst. */
static inline void sk_netwait_cancel(sk_netwait_t *w) { w->on = false; }

/** Zustand weiterschalten; up = Verbindung steht. */
static inline sk_netwait_state_t sk_netwait_poll(sk_netwait_t *w, uint32_t now, bool up)
{
    if (!w->on) return SK_NETWAIT_IDLE;
    if (up) {
        w->on = false;
        return SK_NETWAIT_UP;
    }
    if (now - w->t0 < SK_NETWAIT_MS) return SK_NETWAIT_WAITING;
    w->on = false;
    return SK_NETWAIT_FAILED;
}
