/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_profile.h – Zeitmessung der LVGL-Zeichenschritte (nur mit CONFIG_LV_USE_PROFILER_BUILTIN).
 */
#pragma once

/** Startet die Messung; gibt jede Sekunde die teuersten LVGL-Funktionen aus. Ohne Profiler leer. */
void sk_profile_start(void);
