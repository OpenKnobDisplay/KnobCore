/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_periph.h – ungenutzte Bauteile (Verstärker, Audio-Chips) beim Start stilllegen.
 */
#pragma once

/** Verstärker aus, ES8389 und ES7210 schlafen legen (im Hintergrund). Nach dem Start des I2C-Busses. */
void sk_periph_quiet(void);
