/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/** sim_net.h – gespielter WLAN-Treiber des Simulators (Beschreibung in sim_net.c). */
#pragma once

#include <stdbool.h>

#define SIM_NET_HTTP_PORT 8080 /* Einrichtungsseite: http://127.0.0.1:8080/ */

/** WLAN-Ablauf mit gespieltem Treiber starten; setup_mode = ohne gespeicherte Zugangsdaten beginnen. */
bool sim_net_start(const char *font_dir, bool setup_mode);
