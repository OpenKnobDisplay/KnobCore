/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_gesture.h – Auswertung von Wischgesten (ohne LVGL, testbar): Geschwindigkeit am Ende der Geste und
 * die Entscheidung beim Loslassen, ob ein an den Finger gekoppelter Seitenwechsel weiterläuft.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/** Ein Touch-Punkt entlang der Wischachse: Zeit (ms) und Lage (px). */
typedef struct {
    uint32_t t;
    int32_t pos;
} ui_gesture_sample_t;

#define UI_GESTURE_COMMIT     0.22f /* Anteil der Wischstrecke, ab dem der Wechsel weiterläuft */
#define UI_GESTURE_FLICK      0.3f  /* … oder schneller Wisch (px/ms) */
#define UI_GESTURE_BACK       0.25f /* zieht der Finger am Ende so schnell zurück: zurückfedern (px/ms) */
#define UI_GESTURE_WINDOW_MS  120   /* Geschwindigkeit über die letzten so viele ms */
#define UI_GESTURE_QUICK_MS   300   /* kürzere Gesten zählen auch mit ihrer Durchschnittsgeschwindigkeit */
#define UI_GESTURE_MIN_PROG   0.04f /* ein Schwung braucht wenigstens diesen Anteil der Strecke */

/** Geschwindigkeit (px/ms, Vorzeichen wie pos) über die letzten window_ms der Punkte s[0..n-1]
 *  (aufsteigend nach Zeit). Mindestens die letzten beiden Punkte; 0 ohne messbare Zeit. */
float ui_gesture_speed(const ui_gesture_sample_t *s, int n, uint32_t window_ms);

/** Loslassen: weiterlaufen? progress 0–1 der Wischstrecke, recent = ui_gesture_speed in Wischrichtung,
 *  along = zurückgelegte Pixel in Wischrichtung, dur_ms = Dauer der ganzen Geste. */
bool ui_gesture_commit(float progress, float recent, float along, uint32_t dur_ms);
