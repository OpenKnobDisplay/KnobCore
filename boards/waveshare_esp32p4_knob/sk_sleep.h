/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/** sk_sleep.h – Prozessorschlaf im Standby (Light-Sleep), siehe sk_sleep.c. */
#pragma once

#include <stdbool.h>

/** Task starten, nach Drehring, Knopf und Lagesensor. */
void sk_sleep_start(void);

/** Sparen erlaubt (UI-Callback power_save); weckt den Task. */
void sk_sleep_allow(bool on);
