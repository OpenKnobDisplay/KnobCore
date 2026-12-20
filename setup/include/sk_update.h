/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_update.h – Updates über WLAN (OTA): die Logik ohne Netz, damit sie am PC testbar ist.
 *
 * Ablauf am Gerät (sk_ota.c im Board):
 *   1. <Update-Adresse>/ota.json laden. Die Datei legt firmware/tools/release.sh neben soknob.bin in
 *      jedes Release, z. B. {"version":"0.2.0","file":"soknob.bin","size":2345678}.
 *   2. sk_update_newer(): Ist die Version neuer als die laufende, bietet die Einstellung „Update“ sie an.
 *   3. Auf Wunsch <Update-Adresse>/<file> in den freien App-Bereich schreiben und neu starten. Startet das
 *      neue Programm nicht sauber, kehrt der Bootloader zum alten zurück (Rollback).
 *
 * Versionen (firmware/cmake/version.cmake): „0.2.0“ bei einem Release, „0.2.0-dev.5“ als Entwicklungsstand
 * auf dem Weg dorthin (Vorabversion, älter als 0.2.0; höheres N = neuer), „0.2.0-rc1“ als Vorabversion.
 * Ein führendes „v“ ist erlaubt. Ältere Formen aus `git describe` werden auch verstanden:
 * „v0.2.0-3-gabc1234“ (drei Commits nach dem Tag, neuer als v0.2.0) und „-dirty“ (wird ignoriert).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SK_UPDATE_VERSION_LEN 32
#define SK_UPDATE_FILE_LEN    64

/** Inhalt von ota.json. */
typedef struct {
    char version[SK_UPDATE_VERSION_LEN]; /* z. B. "v0.2.0" */
    char file[SK_UPDATE_FILE_LEN];       /* Dateiname neben ota.json, z. B. "soknob.bin" */
    uint32_t size;                       /* Größe in Bytes, 0 = unbekannt */
} sk_update_info_t;

/**
 * ota.json lesen (json muss nicht mit 0 enden, len zählt). Liefert false, wenn version oder file fehlen
 * oder unbrauchbar sind: file darf nur ein Dateiname sein (keine Schrägstriche, kein „..“), damit eine
 * fremde Angabe nicht auf eine andere Adresse zeigt.
 */
bool sk_update_parse(const char *json, size_t len, sk_update_info_t *out);

/**
 * Versionen vergleichen: < 0, wenn a älter als b ist, 0 bei gleich, > 0, wenn a neuer ist. Eine Version,
 * die sich nicht lesen lässt, gilt als älteste.
 */
int sk_update_compare(const char *a, const char *b);

/** Soll remote angeboten werden? true, wenn remote lesbar und neuer als local ist, oder local unlesbar
 *  (z. B. nur ein Commit-Kürzel ohne Tag). */
bool sk_update_newer(const char *remote, const char *local);
