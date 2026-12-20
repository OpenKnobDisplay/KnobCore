/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_i18n.c – Nachschlagen in den Sprachpaketen.
 *
 * Die Pakete erzeugt tools/i18n.py beim Bauen aus den Katalogen von Kern und App (knob_lang_gen.c). Beim Umschalten wird
 * einmal ein sortierter Index gebaut; danach kostet TR() eine binäre Suche (bei ~200 Einträgen
 * höchstens 8 Vergleiche).
 */
#include "sk_i18n.h"

#include <stdlib.h>
#include <string.h>

extern const sk_lang_pack_t *const sk_lang_packs[];
extern const int sk_lang_pack_count;

static const sk_lang_pack_t LANG_DE = {"de", "Deutsch", NULL, 0};

static volatile int s_lang = SK_LANG_DE;
static const sk_tr_entry_t **s_index; /* nach src sortiert */
static int s_count;

static int cmp_entry(const void *a, const void *b)
{
    return strcmp((*(const sk_tr_entry_t *const *)a)->src, (*(const sk_tr_entry_t *const *)b)->src);
}

int sk_i18n_count(void)
{
    return 1 + sk_lang_pack_count;
}

const sk_lang_pack_t *sk_i18n_pack(int lang)
{
    if (lang == SK_LANG_DE) return &LANG_DE;
    return lang > 0 && lang < sk_i18n_count() ? sk_lang_packs[lang - 1] : NULL;
}

/* Sortierter Index je Sprache: einmal gebaut, danach wiederverwendet und nie freigegeben. Ein anderer Task
 * könnte einen Index gerade lesen, deshalb wird keiner ersetzt (wenige KB je Sprache). */
#define MAX_INDEXED 8
static const sk_tr_entry_t **s_built[MAX_INDEXED];

static const sk_tr_entry_t **build_index(int lang, const sk_lang_pack_t *p)
{
    if (lang >= 0 && lang < MAX_INDEXED && s_built[lang]) return s_built[lang];
    const sk_tr_entry_t **idx = p->count ? malloc(sizeof *idx * (size_t)p->count) : NULL;
    if (!idx) return NULL;
    for (int i = 0; i < p->count; i++) idx[i] = &p->entries[i];
    qsort(idx, (size_t)p->count, sizeof *idx, cmp_entry);
    if (lang >= 0 && lang < MAX_INDEXED) s_built[lang] = idx;
    return idx;
}

void sk_i18n_set(int lang)
{
    const sk_lang_pack_t *p = sk_i18n_pack(lang);
    if (!p) lang = SK_LANG_DE, p = &LANG_DE;
    const sk_tr_entry_t **idx = build_index(lang, p);
    int n = idx ? p->count : 0;
    /* Reihenfolge so, dass ein gleichzeitiger Leser (Sonos-Task) nie einen halben Index sieht: erst auf
     * Deutsch (Leser liefern den Quelltext), dann Index tauschen, dann neue Sprache. */
    s_lang = SK_LANG_DE;
    s_count = 0;
    s_index = idx;
    s_count = n;
    s_lang = idx ? lang : SK_LANG_DE;
}

void sk_i18n_set_code(const char *code)
{
    for (int i = 0; code && i < sk_i18n_count(); i++) {
        if (!strcmp(sk_i18n_pack(i)->code, code)) {
            sk_i18n_set(i);
            return;
        }
    }
    sk_i18n_set(SK_LANG_DE);
}

int sk_i18n_get(void)
{
    return s_lang;
}

const char *sk_i18n_code(void)
{
    return sk_i18n_pack(s_lang)->code;
}

const char *sk_tr(const char *de)
{
    if (!de || s_lang == SK_LANG_DE) return de;
    const sk_tr_entry_t *const *idx = s_index;
    int lo = 0, hi = s_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, c = strcmp(de, idx[mid]->src);
        if (c == 0) return idx[mid]->text;
        if (c < 0) hi = mid - 1;
        else lo = mid + 1;
    }
    return de;
}
