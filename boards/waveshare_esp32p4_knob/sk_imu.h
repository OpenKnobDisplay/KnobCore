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
