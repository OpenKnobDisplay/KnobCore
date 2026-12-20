/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_cube.h – 3D-Würfel als Bildschirmwechsel (cube.py im Emulator), ohne LVGL und testbar am PC.
 *
 * Alter und neuer Screen sind zwei benachbarte Würfelseiten. Der Würfel dreht um eine Achse; dabei
 * wird jede Spalte einer Seite (bei senkrechtem Wechsel: jede Zeile) nur gestreckt und verschoben.
 * Gerechnet wird deshalb ohne 3D-Pipeline: pro Spalte einmal die Perspektive (Gleitkomma), pro Pixel
 * nur Festkomma-Schritte und eine Kopie. Die Seiten sind rund wie das Display, die Ecken bleiben
 * schwarz; je schräger eine Seite steht, desto dunkler ist sie.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* ============================================================== Stellschrauben (wie cube.py) */
#define UI_CUBE_PERSPECTIVE 2.0f  /* Kameraabstand in Würfelkanten – kleiner = stärkere Perspektive */
#define UI_CUBE_PULL_BACK   0.1f  /* so weit (in Kanten) weicht der Würfel zur Hälfte der Drehung zurück */
#define UI_CUBE_ZOOM_OUT    0.25f /* zwischen den Seiten 25 % kleiner (sinusförmig, 0 an den Enden) */
#define UI_CUBE_MIN_LIGHT   0.22f /* Helligkeit einer Seite, die fast seitlich steht */

/**
 * Ein Bild der Würfeldrehung zeichnen.
 * old, new_, out: size × size RGB565 ohne Auffüllung; out wird ganz beschrieben.
 * p: Fortschritt 0…1 (schon geglättet bzw. direkt vom Finger).
 * dir +1: neuer Screen kommt von rechts (vertical = false) bzw. von unten (vertical = true).
 */
void ui_cube_frame(const uint16_t *old, const uint16_t *new_, uint16_t *out, int size, float p, int dir,
                   bool vertical);
