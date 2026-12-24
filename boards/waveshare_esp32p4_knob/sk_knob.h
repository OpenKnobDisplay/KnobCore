/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_knob.h – Drehring und Vibrationsmotor des Waveshare ESP32-P4 Knob.
 *
 * Drehring: zwei getrennte Taster (GPIO20 = im Uhrzeigersinn, GPIO21 = dagegen), je Raste zieht einer
 * kurz nach Masse. Entprellt wird wie in der Werks-Firmware: Ein Pegel zählt erst, wenn er 2 ms hält.
 * Die Rasten gehen gesammelt an ui_input_detent() (unter der LVGL-Sperre).
 *
 * Vibrationsmotor: DRV8837 an GPIO22 (IN1) und GPIO23 (IN2). IN1 per PWM = Stärke, IN2 bleibt low.
 */
#pragma once

#include "esp_err.h"

/** Drehring einrichten und den Auswerte-Task starten. Danach erst Rasten an die UI. */
esp_err_t sk_knob_start(void);

/** Raste, die den Prozessor geweckt hat (sk_sleep.c); ihre Flanke hat kein Interrupt gesehen. */
void sk_knob_woke(int step);

/** Vibrationsmotor einrichten (einmal, vor dem ersten sk_haptic_pulse). */
esp_err_t sk_haptic_init(void);

/** Kurzer Impuls: ms Millisekunden mit Stärke 0.0–1.0; kehrt sofort zurück. */
void sk_haptic_pulse(int ms, float strength);
