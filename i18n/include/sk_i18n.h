/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_i18n.h – Sprachauswahl mit Sprachdateien.
 *
 * Quelltext ist Deutsch: Jeder sichtbare Text steht im Code als TR("…") (sofort übersetzen) oder
 * N_("…") (nur markieren, z. B. in statischen Tabellen; übersetzt wird bei der Anzeige mit TR()).
 * Die Übersetzungen liegen als gettext-Dateien in zwei Katalogen: knobcore/lang/xx.po (Kern) und
 * lang/xx.po der App (KNOB_APP_LANG_DIR). Beim Bauen führt tools/i18n.py beide je Sprache zu C-Tabellen
 * zusammen (knob_lang_gen.c). Fehlt eine Übersetzung, bleibt der deutsche Text.
 *
 * Neue Sprache: in beiden Katalogen die Vorlage (.pot) nach xx.po kopieren, Kopf (Language,
 * X-Language-Name) und msgstr ausfüllen, neu bauen. Sprache 0 ist immer Deutsch.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define SK_LANG_DE 0 /* Deutsch (Quelltext), immer vorhanden */

typedef struct {
    const char *src;  /* deutscher Quelltext, genau wie im Code */
    const char *text; /* Übersetzung */
} sk_tr_entry_t;

typedef struct {
    const char *code; /* z. B. "en" */
    const char *name; /* Name in der eigenen Sprache, z. B. "English" */
    const sk_tr_entry_t *entries;
    int count;
} sk_lang_pack_t;

/** Anzahl Sprachen (Deutsch plus alle Sprachdateien) und ihre Pakete. */
int sk_i18n_count(void);
const sk_lang_pack_t *sk_i18n_pack(int lang);

/** Sprache per Nummer bzw. Kürzel („en“) umschalten; wirkt sofort auf alle folgenden TR()-Aufrufe.
 *  Unbekannt → Deutsch. */
void sk_i18n_set(int lang);
void sk_i18n_set_code(const char *code);
int sk_i18n_get(void);
const char *sk_i18n_code(void);

/** Übersetzung eines deutschen Quelltexts in die aktuelle Sprache; unbekannt → unverändert. */
const char *sk_tr(const char *de);

#define TR(s) sk_tr(s)
#define N_(s) (s)

#ifdef __cplusplus
}
#endif
