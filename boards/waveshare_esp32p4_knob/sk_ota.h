/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_ota.h – Update über WLAN (OTA) aus den GitHub-Releases (Logik ohne Netz: sk_update.h).
 *
 * Die Update-Adresse steht in menuconfig → SoKnob → „Update-Adresse“ (CONFIG_SOKNOB_OTA_URL), z. B.
 * https://github.com/<name>/<repo>/releases/latest/download/ . Leer = Updates aus (Einstellung zeigt „Aus“).
 * Das Repository muss öffentlich sein: Downloads aus privaten Repositories brauchen eine Anmeldung.
 */
#pragma once

#include "ui.h"

#include <stdbool.h>

/** Zustand für die Einstellung „Update“ (ui_config_t.ota_status; jeder Task). */
void sk_ota_status(ui_ota_t *out);
/** Suchen (install = false) oder die gefundene Version installieren (ui_config_t.ota_start). Kehrt sofort
 *  zurück; die Arbeit läuft in einem eigenen Task. Läuft schon etwas, passiert nichts. */
void sk_ota_start(bool install);
/** Lädt oder schreibt gerade? */
bool sk_ota_busy(void);

/** Kennung der Anfragen (User-Agent), z. B. „SoKnob/0.3.1 (+https://…)“; leer = Vorgabe von ESP-IDF. */
void sk_ota_set_user_agent(const char *ua);
