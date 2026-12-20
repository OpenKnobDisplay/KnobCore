/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_settings.h – Einstellungen der Oberfläche und Spotify-Anmeldung im NVS.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Gespeicherten Text lesen (malloc, NUL-terminiert) oder NULL beim ersten Start. */
char *sk_settings_read(void);
/** Text speichern (ersetzt den vorigen vollständig). */
void sk_settings_write(const char *text, size_t len);

/** Spotify-Anmeldung für sk_smapi_set_store(): key wie in smapi_tokens.json („<Dienst-ID>#<Haushalt>“). */
bool sk_tokens_load(const char *key, char *token, size_t token_len, char *pkey, size_t pkey_len);
/** Speichern; leerer Token entfernt die Anmeldung. */
void sk_tokens_save(const char *key, const char *token, const char *pkey);

/** Schneller Start: zuletzt genutzter Access Point (BSSID + Kanal, 7 Byte) und ein Lautsprecher, der zuletzt
 *  antwortete (IP). Laden liefert false, wenn nichts gespeichert ist. Speichern nur bei Änderung, aus
 *  jedem Task (über sk_flash_call). */
bool sk_hint_ap_load(uint8_t ap[7]);
void sk_hint_ap_save(const uint8_t ap[7]);
bool sk_hint_speaker_load(char *ip, size_t len);
void sk_hint_speaker_save(const char *ip);

/** Einstellungen und Spotify-Anmeldung löschen (ganzer Bereich sk_cfg). Teil der Werkseinstellungen (main.c). */
void sk_settings_erase_all(void);

/** fn(arg) so aufrufen, dass es in den Flash schreiben darf: aus einem Task mit PSRAM-Stack in einem
 *  kurzen Hilfstask mit internem Stack (wartet, bis fertig). Für alles, was NVS, OTA-Daten o. Ä. schreibt. */
void sk_flash_call(void (*fn)(void *), void *arg);
