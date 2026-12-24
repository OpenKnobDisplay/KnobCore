/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_wifi.h – WLAN über den Funk-Coprozessor des Boards (esp-extconn, SDIO).
 *
 * Der ESP32-P4 hat kein eigenes WLAN. Ein zweiter Chip auf dem Board (ein ESP32) übernimmt den Funk;
 * esp-extconn stellt darüber dieselbe esp_wifi-API bereit wie bei einem ESP32 mit WLAN.
 * Zugangsdaten kommen aus der Einrichtung übers Handy (knobcore/setup, gespeichert im NVS); für die
 * Entwicklung weiter auch aus menuconfig (Menü „SoKnob“), solange nichts gespeichert ist.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/** Schriften für die Einrichtungsseite (dieselben wie am Display) und Anbindung der App. */
typedef struct {
    const void *font_regular;
    size_t font_regular_len;
    const void *font_semibold;
    size_t font_semibold_len;
    const char *hostname;               /* Anfang des Hostnamens im Router, z. B. "soknob" → soknob-<MAC> */
    void (*online)(bool on);            /* IP da bzw. weg (z. B. Suche nach Geräten anhalten); NULL = egal */
    void (*roam_grace)(uint32_t ms);    /* gleich kurz getrennt (Wechsel des Access Points); NULL = egal */
} sk_wifi_web_t;

/** WLAN starten (kehrt sofort zurück; Verbinden, Wiederverbinden und Einrichtung im Hintergrund). */
esp_err_t sk_wifi_start(const sk_wifi_web_t *web);

/** Warten, bis eine IP-Adresse da ist. false nach Ablauf von timeout_ms. */
bool sk_wifi_wait_connected(uint32_t timeout_ms);

/** Standby: Funk-Sparmodus an (true) bzw. aus (Kconfig SOKNOB_WIFI_PS_STANDBY). */
void sk_wifi_power_save(bool on);

/** Funkchip ganz abgeschaltet (Standby)? Erst dann darf der Prozessor schlafen. */
bool sk_wifi_radio_off(void);

/** WLAN vergessen (wie „vergessen“ in der Einrichtung): Zugangsdaten löschen und auch die aus menuconfig
 *  nicht mehr nehmen. Beim nächsten Start kommt die Einrichtung. */
void sk_wifi_erase_creds(void);
