/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_button.h – Knopf am Gehäuse (PWR, GPIO2) an die Oberfläche melden.
 */
#pragma once

#include <stdint.h>

#include "esp_err.h"

/** Knopf einrichten und Task starten. Nach sk_knob_start (der richtet den Interrupt-Dienst ein). */
esp_err_t sk_button_start(void);

/** Der Knopf hat den Prozessor geweckt (sk_sleep.c), gedrückt seit t_ms; auch wenn er schon wieder los ist. */
void sk_button_woke(uint32_t t_ms);
