/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_plog.c – Ringpuffer und CSV-Zeilen des Akkuprotokolls (siehe sk_plog.h).
 */
#include "sk_plog.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void sk_plog_init(sk_plog_t *p, sk_plog_sample_t *buf, uint32_t cap)
{
    p->buf = buf;
    p->cap = cap;
    p->count = 0;
}

void sk_plog_add(sk_plog_t *p, const sk_plog_sample_t *s)
{
    if (!p->buf || !p->cap) return;
    p->buf[p->count % p->cap] = *s;
    p->count++;
}

uint32_t sk_plog_oldest(const sk_plog_t *p)
{
    return p->count > p->cap ? p->count - p->cap : 0;
}

const char *sk_plog_header(void)
{
    return "seq,up_s,unix_s,modus,hell,prozent,mv,usb,laedt,musik,rssi,grund\n";
}

const char *sk_plog_mode_name(int mode)
{
    static const char *const names[] = {"betrieb", "gedimmt", "uhr", "aus", "tief"};
    return mode >= 0 && mode < (int)(sizeof names / sizeof names[0]) ? names[mode] : "?";
}

int sk_plog_line(const sk_plog_t *p, uint32_t seq, char *buf, size_t n)
{
    if (seq >= p->count || seq < sk_plog_oldest(p)) return -1;
    const sk_plog_sample_t *s = &p->buf[seq % p->cap];
    int len = snprintf(buf, n, "%lu,%lu,%lu,%s,%u,%u,%u,%d,%d,%d,%d,%u\n", (unsigned long)seq,
                       (unsigned long)s->up_s, (unsigned long)s->unix_s, sk_plog_mode_name(s->mode),
                       s->level, s->percent, s->vbat_mv, !!(s->flags & SK_PLOG_USB),
                       !!(s->flags & SK_PLOG_CHARGING), !!(s->flags & SK_PLOG_PLAYING), s->rssi, s->reason);
    return len > 0 && (size_t)len < n ? len : -1;
}

uint32_t sk_plog_parse_from(const char *path)
{
    const char *q = strchr(path, '?');
    while (q) {
        q++;
        if (strncmp(q, "ab=", 3) == 0) return (uint32_t)strtoul(q + 3, NULL, 10);
        q = strchr(q, '&');
    }
    return 0;
}
