/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_module.h – Schnittstelle zwischen Rahmen (Shell) und App-Modul.
 *
 * Der Rahmen (ui_app.c) kümmert sich um alles, was zum Gerät gehört: Takt, Helligkeit, Dimmen, Standby
 * mit Uhr, Akku, Hinweise, Gehäusetaste, Sparen, WLAN-Einrichtung, Einstellungsspeicher. Was auf dem
 * Display läuft, liefert ein Modul. In SoKnob ist das die App SoKnob (sok_app.c); ein Rahmenprogramm mit
 * mehreren Apps reicht stattdessen sein eigenes Modul herein (ui_config_t.module), etwa einen Umschalter,
 * der die Aufrufe an die gerade aktive App weitergibt.
 *
 * Vergleich mit Python: eine Klasse mit Methoden, die der Rahmen aufruft; hier eine Tabelle mit
 * Funktionszeigern. NULL heißt jeweils „nicht nötig“. Alle Aufrufe laufen im LVGL-Thread.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

typedef struct ui_module_s {
    const char *name; /* Anzeigename, z. B. für einen App-Umschalter */

    /* Start, in dieser Reihenfolge: register_settings vor dem Laden der Einstellungen (ui_settings_register),
     * init danach, create legt die Objekte an (unter den Hinweisen des Rahmens), create_top darüber (z. B.
     * ein Startbild, das auch Hinweise verdeckt). Die Standby-Uhr und die WLAN-Einrichtung liegen über allem. */
    void (*register_settings)(void);
    void (*init)(void);
    void (*create)(lv_obj_t *parent);
    void (*create_top)(lv_obj_t *parent);

    /* Takt (alle 16 ms, im Standby seltener): poll immer zuerst (Daten aus Hintergrund-Threads holen),
     * tick danach (Anzeige; awake = false im Standby). */
    void (*poll)(uint32_t now, float dt);
    void (*tick)(uint32_t now, float dt, bool awake);

    /* Drehring: n Rasten, dt_ms Abstand je Raste (für die Beschleunigung). Der Rahmen hat schon geweckt. */
    void (*detent)(int n, uint32_t dt_ms);
    /* Tastatur im Simulator (ui_input_key, ui_key_t aus ui.h) und Gesten aus Messabläufen (ui_input_tap,
     * ui_input_long_press). Touch selbst wertet das Modul in seinen eigenen Objekten aus. NULL = nichts. */
    void (*key)(int key);
    void (*tap)(int x, int y);
    void (*long_press)(int x, int y);

    /* Standby beginnt bzw. endet (z. B. Abfragen seltener stellen). */
    void (*sleep)(void);
    void (*wake)(void);
    /* Zur Startansicht: silently = true beim Einschlafen (ohne Übergang). Ohne Bedienung ruft der Rahmen
     * home(false) nach UI_HOME_AFTER_MS auf; das Modul entscheidet, ob es gerade passt (z. B. nicht während
     * einer Eingabe). */
    void (*home)(bool silently);
    bool (*at_home)(void); /* Startansicht sichtbar (Punkt „Update bereit“ nur dort) */

    /* Modul hat seine Verbindung (z. B. Lautsprecher gefunden): danach sucht der Rahmen einmal leise nach
     * einem Update. NULL = nie automatisch suchen. */
    bool (*online)(void);
    /* Modul ist beschäftigt (z. B. Musik läuft): Funkchip bleibt im Standby an, Ausschalten wartet. */
    bool (*busy)(void);
    /* Akzentfarbe aus dem Inhalt (z. B. Cover), wenn die Einstellung „Akzentfarbe“ auf automatisch steht.
     * false = keine, dann gilt die feste Farbe. */
    bool (*accent_hint)(lv_color_t *out);
    /* Die angezeigte Akzentfarbe hat sich geändert (gleitet weich zur neuen Farbe). */
    void (*accent_changed)(lv_color_t c);
} ui_module_t;
