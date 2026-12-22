/* SPDX-FileCopyrightText: 2026 KnobCore contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_start.h – Startbild mit Fortschritt, gemeinsam für alle Firmwares.
 *
 * Gibt ein Modul in ui_module_t.start seine Wortmarke an, zeigt der Rahmen beim Einschalten das Startbild und ruft
 * so lange ui_module_t.warm auf (Glas, Hintergründe, Schriften vorab rechnen), bis alles fertig ist. Der Bogen zeigt
 * den echten Fortschritt. WLAN und Netz-Tasks laufen derweil weiter; Eingaben sind gesperrt.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

typedef struct ui_start_s {
    const char *a, *b;  /* Wortmarke aus zwei Teilen, z. B. „Knob“ und „OS“ (NULL = Teil fehlt) */
    bool a_bold, b_bold; /* welcher Teil kräftig steht */
    uint32_t color;     /* Farbe des Bogens als 0xRRGGBB, 0 = Akzentfarbe */
} ui_start_t;

void ui_start_create(lv_obj_t *parent, const ui_start_t *cfg);
bool ui_start_showing(void); /* bis zum Ende des Ausblendens: Eingaben gesperrt */
bool ui_start_fading(void);  /* blendet gerade aus (die Ansicht darunter kann ihren Auftritt beginnen) */
void ui_start_tick(uint32_t now, float dt, float (*warm)(void));
