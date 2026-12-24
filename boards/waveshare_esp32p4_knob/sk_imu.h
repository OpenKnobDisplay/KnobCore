/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_imu.h – Lagesensor QMI8658: „Anheben weckt“ im Standby.
 */
#pragma once

#include <stdbool.h>

/** Sensor einstellen und Abfrage-Task starten (nach dem I2C-Bus und ui_init). false = kein Sensor. */
bool sk_imu_start(void);

/** Bewegung hat den Prozessor geweckt (sk_sleep.c): Lage prüfen und bei Anheben die Oberfläche wecken. Kehrt
 *  zurück, wenn das entschieden ist (bis ~1 s). */
void sk_imu_check(void);
