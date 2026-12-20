/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_time.h – Uhrzeit aus dem Internet (SNTP).
 *
 * Stellt die Systemuhr per SNTP (Zeitserver aus menuconfig) und setzt die Zeitzone. Danach liefern time() und localtime_r() die Ortszeit – wie
 * time.time() und time.localtime() in Python. Die Standby-Uhr nutzt genau das.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

/** Zeitzone setzen und SNTP starten. Erst aufrufen, wenn das Netz (esp_netif) läuft. */
esp_err_t sk_time_start(void);

/** true, sobald die Uhr einmal gestellt wurde. */
bool sk_time_valid(void);
