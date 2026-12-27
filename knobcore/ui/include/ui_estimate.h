/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_estimate.h – grobe Schätzung: wie lange der Akku hält und wie lange er lädt (ohne LVGL, Host-Tests in
 * test_estimate.c).
 *
 * Der Power-Chip misst keinen Strom. Die Restlaufzeit kommt daher aus Messwerten je Zustand (wach, Uhr, Display aus),
 * gewichtet mit den aktuellen Einstellungen und der gelernten Bedienzeit je Tag; die Ladedauer aus einer gemessenen Ladekurve.
 * Die Messwerte oben in ui_estimate.c sind nur Startwerte: Das Gerät vergleicht sie mit dem Verlauf des Ladestands und lernt
 * daraus Faktoren (ui_estimate_scale_t). So passt die Schätzung auch nach dem Einbau eines anderen Akkus.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define UI_EST_USE_MIN 30 /* angenommene Bedienung in Minuten je Tag, bis das Gerät sie selbst kennt */

/** Gelernte Faktoren zu den Startwerten in %, 100 = wie im Code; 0 gilt als 100. */
typedef struct {
    int awake, clock, dark; /* Verbrauch */
    int charge;             /* Ladedauer */
} ui_estimate_scale_t;

/** Was den Verbrauch im Akkubetrieb bestimmt. */
typedef struct {
    int brightness;       /* Helligkeit wach, in % */
    bool clock;           /* im Schlafmodus dauernd Uhr statt Display aus */
    int clock_brightness; /* Helligkeit der Uhr, in % */
    bool never_sleeps;    /* Schlafmodus „Nie“ */
    int use_min;          /* wach in Minuten je Tag */
    ui_estimate_scale_t scale;
} ui_estimate_cfg_t;

/** Restlaufzeit in Minuten, auf eine ehrliche Genauigkeit gerundet (Stunden, ab 2 Tagen Tage). 0 = leer. */
int ui_estimate_runtime(int percent, const ui_estimate_cfg_t *c);

/** Minuten bis voll, gerundet auf 5 (ab 2 Stunden auf 30). 0 = gleich voll. scale: ui_estimate_scale_t.charge */
int ui_estimate_charge(int percent, int scale);

typedef enum { UI_EST_AWAKE, UI_EST_CLOCK, UI_EST_DARK, UI_EST_STATES } ui_estimate_state_t;
typedef enum { UI_EST_IDLE, UI_EST_BATTERY, UI_EST_CHARGING } ui_estimate_source_t; /* IDLE: USB ohne Laden, kein Akku */

/** Einmessen auf den eingebauten Akku. Mit Nullen beginnen. */
typedef struct {
    bool started, edge; /* edge: Ein Wechsel des Ladestands ist erlebt, ab da wird gezählt */
    uint32_t last;
    ui_estimate_source_t source;
    ui_estimate_state_t state;
    int percent, from;            /* zuletzt gelesen; Beginn des Abschnitts */
    float want[UI_EST_STATES];    /* erwarteter Verbrauch seit from in %, je Zustand */
    float at_edge[UI_EST_STATES]; /* derselbe beim letzten Wechsel */
    float sec, sec_at_edge;       /* Laden: Sekunden seit from */
} ui_estimate_learn_t;

/** Bei jedem Lesen des Akkus aufrufen (now in ms). Alle 10 % werden die Faktoren in scale angepasst; true = geändert, speichern.
 * Am Akku geschieht das nur im Zustand wach oder beim Anstecken (sonst schläft der Prozessor), beim Laden jederzeit. */
bool ui_estimate_learn(ui_estimate_learn_t *l, uint32_t now, int percent, ui_estimate_source_t source, ui_estimate_state_t state,
                       const ui_estimate_cfg_t *c, ui_estimate_scale_t *scale);

/** Mitzählen, wie lange das Gerät am Akku wach ist. */
typedef struct {
    uint32_t last;
    bool started, battery, awake; /* Zustand seit last */
    uint32_t total_s, awake_s, rest_ms;
} ui_estimate_use_t;

/** Bei jedem Lesen des Akkus aufrufen (now in ms). Nach einem Tag Akkubetrieb und nur wach (dann darf gespeichert werden) liefert
 * es die neue Bedienzeit je Tag (Mittel aus alter und gemessener), sonst -1. */
int ui_estimate_use(ui_estimate_use_t *u, uint32_t now, bool battery, bool awake, int old_min);
