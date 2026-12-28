/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_script.h – Testabläufe und Bildzeit-Messung, gleich in Simulator und Gerät.
 *
 * Ein Ablauf ist ein Text mit Schritten, durch „;“ getrennt, z. B.
 *   "wait 15000; echo ruhe; wait 5000; echo musik; key up; wait 3000; echo ende"
 * Schritte: wait MS, tap X Y, long X Y, press X Y, move X Y, release, palm [off], hold, turn N, key NAME, shot DATEI,
 * echo TEXT, quit. „echo“ schließt einen Messabschnitt ab: Die Bildzeiten seit dem letzten „echo“
 * erscheinen unter dem Namen des vorigen Abschnitts. So misst man dieselbe Szene auf Mac und Gerät und
 * erhält den Umrechnungsfaktor (Python-Vergleich: wie ein kleines Makro mit timeit je Abschnitt).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

/** Was nur die Plattform kann; jeder Eintrag darf NULL sein (Schritt wird dann übersprungen). */
typedef struct {
    void (*finger)(int x, int y, bool down); /* press/move/release: virtueller Finger */
    bool (*shot)(const char *path);          /* Bildschirmfoto speichern */
    void (*echo)(const char *text);          /* zusätzlich zur Messung (z. B. Profiler zurücksetzen) */
    void (*quit)(void);                      /* Ablauf ist fertig und soll das Programm beenden */
} ui_script_hooks_t;

/** Ablauf starten (Text wird kopiert). Im LVGL-Kontext bzw. unter der LVGL-Sperre aufrufen. */
void ui_script_start(const char *script, const ui_script_hooks_t *hooks);

/** Bildzeiten an einem Display messen; now_us liefert eine Uhr in Mikrosekunden. */
void ui_frames_attach(lv_display_t *disp, uint64_t (*now_us)(void));

/** Zusatzarbeit außerhalb der Bildereignisse mitzählen (Schnappschüsse, Würfelbild):
 *  t0 = ui_frames_clock(); …Arbeit…; ui_frames_extra(t0). Ohne Messung kostet das fast nichts. */
uint64_t ui_frames_clock(void);
void ui_frames_extra(uint64_t t0);
/** Dauer eines UI-Takts (Zustand übernehmen, Screens aufbauen) mitzählen, wie ui_frames_extra. */
void ui_frames_tick(uint64_t t0);

/** lv_snapshot_take mit Zeitmessung (für Übergänge der Oberfläche). */
lv_draw_buf_t *ui_snapshot(lv_obj_t *obj, lv_color_format_t cf);

/** Arbeitszeit eines Hintergrund-Threads in jeder Ausgabe mitnennen (z. B. „Cover-Thread“, ms seit Start). */
void ui_frames_set_worker(const char *name, uint32_t (*ms)(void));

/** Messabschnitt abschließen und ausgeben (printf), dann neu beginnen. name = Name des Abschnitts. */
void ui_frames_section(const char *name);
