/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_apps.h – mehrere Apps auf einem Gerät (KnobOS), bedient wie eine Smartwatch.
 *
 * ui_apps_module() liefert ein Modul (ui_module.h), das der Rahmen wie eine einzelne App antreibt. Es
 * legt jede App in einen eigenen Behälter, gibt Takt und Eingaben an die vordere App weiter und bringt
 * zwei eigene Ansichten mit:
 *   - App-Auswahl: Symbole gleichmäßig im Kreis (zwei Apps: 12 und 6 Uhr), der Ring oder der Finger am
 *     Rand wählt, Tippen auf ein Symbol öffnet es, Tippen in die Mitte die gewählte App;
 *   - App „Einstellungen“: Geräte-Einstellungen und je App eine Unterseite (ui_module_t.settings).
 * Gehäusetaste wie bei watchOS: in einer App → App-Auswahl, in der Auswahl → Uhr (Standby), auf der
 * Uhr → App-Auswahl. Halten bleibt das Menü Ausschalten/Neu starten. Öffnen zoomt ins Symbol hinein,
 * zurück zur Auswahl zoomt aus ihm heraus (wie watchOS).
 */
#pragma once

#include <stdbool.h>

#include "ui_module.h"

#define UI_APPS_MAX 8

/** Umschalter für apps[0..n-1] (Zeiger bleiben gültig). Die App „Einstellungen“ hängt er selbst an. */
const ui_module_t *ui_apps_module(const ui_module_t *const *apps, int n);

/** Grundform der App-Symbole (dunkle Scheibe mit feinem Rand, wie das SoKnob-Logo), size × size px in
 *  parent. Eine App zeichnet ihr Symbol (ui_module_t.icon) darauf, damit alle zusammenpassen. */
lv_obj_t *ui_apps_icon_base(lv_obj_t *parent, int32_t size);

/** Kurzes Startbild mit Wortmarke (thin dünn, bold kräftig, z. B. „Knob“ + „OS“), vor ui_init aufrufen.
 *  Ohne Aufruf startet die App-Auswahl sofort. */
void ui_apps_set_splash(const char *thin, const char *bold);

/** Läuft der Umschalter? Dann zeigen Apps in ihren eigenen Einstellungen keine Geräte-Einstellungen. */
bool ui_apps_running(void);
