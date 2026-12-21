/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * knob_sim.h – PC-Simulator für Apps auf KnobCore (Gegenstück zu knob_start() auf dem Gerät).
 *
 * Ersetzt die Hardware des Waveshare ESP32-P4 Knob:
 *   Display 466×466 (rund)  → SDL-Fenster mit schwarzer Maske außerhalb des Kreises
 *   Touch (CST9217)         → Maus (Klicken = Tippen, Ziehen = Wischen)
 *   Drehring (GPIO20/21)    → Mausrad oder Tasten + / –; Pfeiltasten = Wischen; P/H = Gehäusetaste
 *
 * Die App ruft in main() nur knob_sim_run() auf. Allgemeine Optionen (Bildschirmfoto, Testabläufe,
 * Akku, WLAN-Einrichtung) wertet der Rahmen aus, eigene Optionen die App (arg). Vergleich mit Python:
 * ein Rahmenprogramm, dem man Rückruffunktionen übergibt.
 */
#pragma once

#include <stdbool.h>

#include "ui.h"
#include "ui_module.h"

typedef struct {
    const char *product;    /* Fenstertitel und Menü der Gehäusetaste, z. B. "SoKnob" */
    const char *config_dir; /* Ordner unter ~/.config für settings.ini, z. B. "soknob" */
    const ui_module_t *module;
    /* Eigene Option ab argv[i] auswerten: Zahl der verbrauchten Einträge, 0 = unbekannt. */
    int (*arg)(int argc, char **argv, int i);
    void (*usage)(void); /* eigene Optionen ausgeben (vor den allgemeinen) */
    /* Nach dem Auswerten der Optionen, vor LVGL: Hintergrund-Threads starten. dir = Einstellungsordner. */
    void (*start)(const char *dir);
    /* Vor ui_init: Konfiguration anpassen (z. B. Einstellungen aus einer Demo statt aus der Datei). */
    void (*config)(ui_config_t *cfg);
    void (*after_ui)(void); /* nach ui_init (z. B. Demo-Zustand einspielen) */
} knob_sim_app_t;

/** Startet den Simulator und kehrt nicht zurück (außer mit einem Fehlercode bei falschen Optionen). */
int knob_sim_run(int argc, char **argv, const knob_sim_app_t *app);

/** Schriften des Kerns (Inter), z. B. für eigene Bildschirme der App. */
const char *knob_sim_font_dir(void);
