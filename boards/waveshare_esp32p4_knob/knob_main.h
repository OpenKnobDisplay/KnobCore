/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * knob_main.h – allgemeiner Start einer App auf dem Gerät.
 *
 * Eine App ruft in ihrem app_main() nur knob_start() mit ihrer Beschreibung auf. Den Rest übernimmt der
 * Kern: Display und Touch, Oberfläche mit dem Modul der App, Drehring, Taste, Lagesensor, Akku, WLAN samt
 * Einrichtung, Uhrzeit, Update über WLAN, Debug-Anzeige und der Wächter (Speicher, Hänger, Rollback).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ui_module.h"

typedef struct {
    const char *product;              /* Name, z. B. „SoKnob“ (Log, Menü der Gehäusetaste) */
    const char *hostname;             /* Anfang des Hostnamens im Router, z. B. "soknob" */
    const ui_module_t *module;        /* Inhalt des Displays (ui_module.h) */
    void (*before_ui)(void);          /* vor ui_init, z. B. Threads einrichten, die das Modul startet; NULL = nichts */
    void (*start)(void);              /* nach dem WLAN-Start: Dienste der App (z. B. Sonos-Task); NULL = nichts */
    void (*net_online)(bool on);      /* IP da bzw. weg; NULL = egal */
    void (*roam_grace)(uint32_t ms);  /* WLAN gleich kurz getrennt (Wechsel des Access Points); NULL = egal */
} knob_app_t;

/** Gerät und App starten (aus app_main, kehrt zurück, sobald alles läuft). */
void knob_start(const knob_app_t *app);

/** Threads, die dieser Task danach anlegt (pthread_create, auch deren Threads): Stack im PSRAM, Name und
 *  Priorität (FreeRTOS, höher = wichtiger; LVGL-Task 6, Zeichenthreads 3). */
void knob_threads_in_psram(const char *name, int prio);
