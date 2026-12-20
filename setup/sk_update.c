/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_update.c – Versionen vergleichen und ota.json lesen (siehe sk_update.h). Reine Funktionen, ohne Netz.
 */
#include "sk_update.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ ota.json */

/* Wert zu "key" im (flachen) JSON-Objekt suchen; liefert den Anfang des Werts hinter dem Doppelpunkt */
static const char *find_value(const char *json, size_t len, const char *key)
{
    char pat[24];
    int pl = snprintf(pat, sizeof pat, "\"%s\"", key);
    if (pl <= 0 || (size_t)pl >= sizeof pat) return NULL;
    for (size_t i = 0; i + (size_t)pl <= len; i++) {
        if (memcmp(json + i, pat, (size_t)pl)) continue;
        size_t k = i + (size_t)pl;
        while (k < len && (json[k] == ' ' || json[k] == '\t' || json[k] == '\r' || json[k] == '\n')) k++;
        if (k >= len || json[k] != ':') continue;
        k++;
        while (k < len && (json[k] == ' ' || json[k] == '\t' || json[k] == '\r' || json[k] == '\n')) k++;
        return k < len ? json + k : NULL;
    }
    return NULL;
}

/* Zeichenkette ohne Escapes (reicht für Versionen und Dateinamen); false bei Escape, Steuerzeichen oder zu lang */
static bool get_string(const char *json, size_t len, const char *key, char *out, size_t cap)
{
    const char *v = find_value(json, len, key);
    if (!v || *v != '"') return false;
    const char *end = json + len;
    size_t n = 0;
    for (const char *p = v + 1; p < end; p++) {
        if (*p == '"') {
            out[n] = 0;
            return n > 0;
        }
        if (*p == '\\' || (unsigned char)*p < 0x20 || n + 1 >= cap) return false;
        out[n++] = *p;
    }
    return false;
}

bool sk_update_parse(const char *json, size_t len, sk_update_info_t *out)
{
    memset(out, 0, sizeof *out);
    if (!json) return false;
    if (!get_string(json, len, "version", out->version, sizeof out->version)) return false;
    if (!get_string(json, len, "file", out->file, sizeof out->file)) return false;
    if (strchr(out->file, '/') || strchr(out->file, '?') || strchr(out->file, '#') || strstr(out->file, "..")) {
        return false;
    }
    const char *s = find_value(json, len, "size");
    if (s && *s >= '0' && *s <= '9') {
        unsigned long v = 0;
        const char *end = json + len;
        for (; s < end && *s >= '0' && *s <= '9' && v < 0x10000000UL; s++) v = v * 10 + (unsigned long)(*s - '0');
        out->size = (uint32_t)v;
    }
    return true;
}

/* ------------------------------------------------------------------ Versionen */

typedef struct {
    long num[3];  /* Haupt-, Neben-, Fehlerkorrekturnummer */
    long commits; /* git describe: Commits nach dem Tag („-3-gabc1234“) */
    bool pre;     /* Vorabversion („-rc1“, „-beta“) */
} version_t;

/* Ist s „-N-g<hex>“ (ggf. mit „-dirty“ dahinter)? Dann N in *n. */
static bool describe_suffix(const char *s, long *n)
{
    if (*s != '-' || s[1] < '0' || s[1] > '9') return false;
    char *e;
    long v = strtol(s + 1, &e, 10);
    if (e[0] != '-' || e[1] != 'g') return false;
    const char *h = e + 2;
    int hex = 0;
    while ((*h >= '0' && *h <= '9') || (*h >= 'a' && *h <= 'f')) h++, hex++;
    if (hex < 4 || (*h && strcmp(h, "-dirty"))) return false;
    *n = v;
    return true;
}

static bool parse_version(const char *s, version_t *v)
{
    memset(v, 0, sizeof *v);
    if (!s) return false;
    if (*s == 'v' || *s == 'V') s++;
    for (int i = 0; i < 3; i++) {
        if (*s < '0' || *s > '9') return false;
        char *e;
        v->num[i] = strtol(s, &e, 10);
        s = e;
        if (i < 2) {
            if (*s != '.') return false;
            s++;
        }
    }
    if (!*s || !strcmp(s, "-dirty")) return true;
    if (describe_suffix(s, &v->commits)) return true;
    if (*s != '-') return false;
    /* Vorabversion, evtl. selbst mit git-describe-Anhang („-rc1-2-gabc1234“) */
    v->pre = true;
    if (!strncmp(s, "-dev.", 5) && s[5] >= '0' && s[5] <= '9') { /* Entwicklungsstand (cmake/version.cmake) */
        v->commits = strtol(s + 5, NULL, 10);
        return true;
    }
    const char *d = strchr(s + 1, '-');
    if (d) describe_suffix(d, &v->commits);
    return true;
}

int sk_update_compare(const char *a, const char *b)
{
    version_t va, vb;
    bool oa = parse_version(a, &va), ob = parse_version(b, &vb);
    if (!oa || !ob) return (int)oa - (int)ob;
    for (int i = 0; i < 3; i++) {
        if (va.num[i] != vb.num[i]) return va.num[i] < vb.num[i] ? -1 : 1;
    }
    if (va.pre != vb.pre) return va.pre ? -1 : 1; /* v0.2.0-rc1 < v0.2.0 */
    if (va.commits != vb.commits) return va.commits < vb.commits ? -1 : 1;
    return 0;
}

bool sk_update_newer(const char *remote, const char *local)
{
    version_t v;
    if (!parse_version(remote, &v)) return false;
    if (!parse_version(local, &v)) return true;
    return sk_update_compare(remote, local) > 0;
}
