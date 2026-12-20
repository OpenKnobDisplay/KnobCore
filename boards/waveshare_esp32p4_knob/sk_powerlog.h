/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_powerlog.h – Akkuprotokoll für die Laufzeitmessung, Abruf über WLAN (menuconfig SOKNOB_POWERLOG).
 */
#pragma once

/** Nach ui_init und dem Start des WLAN aufrufen. Ohne SOKNOB_POWERLOG ohne Wirkung. */
void sk_powerlog_start(void);
