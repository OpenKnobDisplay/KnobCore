/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_apps.h – mehrere Apps auf einem Gerät (KnobOS), bedient wie eine Smartwatch.
 *
 * ui_apps_module() liefert ein Modul (ui_module.h), das der Rahmen wie eine einzelne App antreibt. Es
 * legt jede App in einen eigenen Behälter, gibt Takt und Eingaben an die vordere App weiter und bringt
 * zwei eigene Ansichten mit:
 *   - App-Auswahl: Karussell, die gewählte App groß in der Mitte; Drehring oder waagrechtes Wischen
 *     blättert (nach der letzten kommt die erste), Tippen auf ein Symbol öffnet es;
 *   - App „Einstellungen“: Geräte-Einstellungen und je App eine Unterseite (ui_module_t.settings).
 * Gehäusetaste: in einer App → App-Auswahl, in der Auswahl → Uhr (Standby), auf der
 * Uhr → App-Auswahl. Halten bleibt das Menü Ausschalten/Neu starten. Öffnen zoomt ins Symbol hinein,
 * zurück zur Auswahl zoomt aus ihm heraus.
 */
#pragma once

#include <stdbool.h>

#include "ui_module.h"

#define UI_APPS_MAX 8

/** Umschalter für apps[0..n-1] (Zeiger bleiben gültig). Die App „Einstellungen“ hängt er selbst an. */
const ui_module_t *ui_apps_module(const ui_module_t *const *apps, int n);

/** Grundform der App-Symbole, size × size px in parent: dunkle Scheibe mit feinem Rand; durchsichtig, wenn
 *  darunter schon Glas liegt (ui_apps_icon_on_glass). Eine App zeichnet ihr Symbol (ui_module_t.icon) darauf, damit alle zusammenpassen. */
lv_obj_t *ui_apps_icon_base(lv_obj_t *parent, int32_t size);

/** Liegt das Symbol gerade auf Glas in der Farbe der App (Design „Glas“, ui_module_t.color)? Dann zeichnet
 *  icon() Weiß darauf, ui_apps_icon_base() ist durchsichtig. */
bool ui_apps_icon_on_glass(void);
/** Fertiges Bild als Symbol (aus knobcore/tools/icon.py), dazu ui_module_t.icon_full setzen. */
lv_obj_t *ui_apps_icon_image(lv_obj_t *parent, int32_t size, const lv_image_dsc_t *img);

/** Kurzes Startbild mit Wortmarke (thin dünn, bold kräftig, z. B. „Knob“ + „OS“), vor ui_init aufrufen.
 *  Ohne Aufruf startet die App-Auswahl sofort. */
void ui_apps_set_splash(const char *thin, const char *bold);

/** Läuft der Umschalter? Dann zeigen Apps in ihren eigenen Einstellungen keine Geräte-Einstellungen. */
bool ui_apps_running(void);
