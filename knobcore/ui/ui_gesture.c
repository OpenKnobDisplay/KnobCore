/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_gesture.c – Wischgesten auswerten (siehe ui_gesture.h).
 *
 * Früher (wie im Emulator): weiter ab 35 % der Strecke oder bei mehr als 0,6 px/ms über die letzten sechs
 * Touch-Punkte. Am Gerät reichte das oft nicht: Das Display ist klein (35 % ≈ 13 mm), und beim Abheben
 * bremst der Finger – die letzten Punkte sind langsam, ein kurzer schneller Wisch fiel durch und musste
 * wiederholt werden. Jetzt kürzere Strecke, Schwung über ein Zeitfenster, kurze Gesten auch über ihren
 * Durchschnitt, und wer am Ende zurückzieht, bricht ab.
 */
#include "ui_gesture.h"

float ui_gesture_speed(const ui_gesture_sample_t *s, int n, uint32_t window_ms)
{
    if (n < 2) return 0;
    const ui_gesture_sample_t *last = &s[n - 1];
    int i = n - 2; /* ältester Punkt im Fenster, mindestens der vorletzte */
    while (i > 0 && last->t - s[i - 1].t <= window_ms) i--;
    uint32_t dt = last->t - s[i].t;
    if (!dt) return 0;
    return (float)(last->pos - s[i].pos) / (float)dt;
}

bool ui_gesture_commit(float progress, float recent, float along, uint32_t dur_ms)
{
    if (recent <= -UI_GESTURE_BACK) return false; /* am Ende deutlich zurückgezogen */
    if (progress >= UI_GESTURE_COMMIT) return true;
    if (progress <= UI_GESTURE_MIN_PROG) return false;
    if (recent >= UI_GESTURE_FLICK) return true;
    float avg = dur_ms ? along / (float)dur_ms : 0;
    return dur_ms <= UI_GESTURE_QUICK_MS && avg >= UI_GESTURE_FLICK;
}
