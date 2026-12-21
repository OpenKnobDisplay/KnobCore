/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Messzähler für den Simulator, siehe sim_prof.h. Der Simulator läuft in einem Thread, deshalb
 * genügt ein einfacher Aufrufstapel. Gezählt wird nach Name (Zeiger auf den Text genügt nicht,
 * gleiche Namen können an verschiedenen Stellen stehen).
 */
#include "sim_prof.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <execinfo.h>
#include <unistd.h>

#define MAX_FN    256
#define MAX_DEPTH 128

typedef struct {
    const char *name;
    uint64_t calls, self_ns, incl_ns;
} fn_t;

typedef struct {
    int fn;
    uint64_t start, child;
} frame_t;

static fn_t s_fn[MAX_FN];
static int s_n_fn;
static frame_t s_stack[MAX_DEPTH];
static int s_depth;
static uint64_t s_last_report;

/* Gemeldete ungültige Bereiche (gleiche zusammengezählt) */
#define MAX_INV 12
typedef struct {
    int x1, y1, x2, y2, n;
} inv_t;
static inv_t s_inv[MAX_INV];
static int s_n_inv;

static int s_traced;
static int s_seen[64][4];

void sim_prof_trace_reset(void)
{
    s_traced = 0;
}

void sim_prof_invalidated(int x1, int y1, int x2, int y2)
{
    for (int i = 0; i < s_n_inv; i++) {
        inv_t *v = &s_inv[i];
        if (v->x1 == x1 && v->y1 == y1 && v->x2 == x2 && v->y2 == y2) {
            v->n++;
            return;
        }
    }
    if (s_n_inv < MAX_INV) s_inv[s_n_inv++] = (inv_t){x1, y1, x2, y2, 1};
    /* Mit SIM_PROF_TRACE=1: beim ersten Auftreten eines Bereichs die Aufrufer ausgeben */
    if (getenv("SIM_PROF_TRACE") && s_traced < 64) {
        int traced = s_traced;
        int (*seen)[4] = s_seen;
        for (int i = 0; i < traced; i++) {
            if (seen[i][0] == x1 && seen[i][1] == y1 && seen[i][2] == x2 && seen[i][3] == y2) return;
        }
        seen[traced][0] = x1, seen[traced][1] = y1, seen[traced][2] = x2, seen[traced][3] = y2;
        s_traced++;
        void *bt[14];
        int n = backtrace(bt, 14);
        fprintf(stderr, "[trace] %d,%d–%d,%d\n", x1, y1, x2, y2);
        backtrace_symbols_fd(bt, n, 2);
    }
}

static uint64_t now_ns(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static int lookup(const char *name)
{
    for (int i = 0; i < s_n_fn; i++) {
        if (s_fn[i].name == name || !strcmp(s_fn[i].name, name)) return i;
    }
    if (s_n_fn == MAX_FN) return MAX_FN - 1;
    s_fn[s_n_fn].name = name;
    return s_n_fn++;
}

static int by_self(const void *a, const void *b)
{
    const fn_t *x = a, *y = b;
    return x->self_ns < y->self_ns ? 1 : x->self_ns > y->self_ns ? -1 : 0;
}

static uint64_t calls_of(const char *name)
{
    for (int i = 0; i < s_n_fn; i++) {
        if (!strcmp(s_fn[i].name, name)) return s_fn[i].calls;
    }
    return 0;
}

static void report(uint64_t t)
{
    double sec = (t - s_last_report) / 1e9;
    /* Bilder = Aufrufe von refr_invalid_areas mit etwas zu tun ≈ draw_buf_flush */
    uint64_t frames = calls_of("call_flush_cb");
    fprintf(stderr, "[prof] %.1f s, %llu Flushes, je Flush: Ebenen %.1f, Puffer %.1f, Zeichenaufträge %.1f, Buchstaben %.1f\n",
            sec, (unsigned long long)frames, frames ? (double)calls_of("lv_draw_layer_alloc_buf") / frames : 0,
            frames ? (double)calls_of("lv_draw_buf_create") / frames : 0,
            frames ? (double)calls_of("execute_drawing") / frames : 0,
            frames ? (double)calls_of("lv_draw_unit_draw_letter_internal") / frames : 0);
    fn_t sorted[MAX_FN];
    memcpy(sorted, s_fn, sizeof(fn_t) * (size_t)s_n_fn);
    qsort(sorted, (size_t)s_n_fn, sizeof(fn_t), by_self);
    fprintf(stderr, "[prof]   selbst ms/s (Aufrufe):");
    for (int i = 0; i < s_n_fn && i < 16; i++) {
        if (sorted[i].self_ns < 2000000) break;
        fprintf(stderr, " %s %.0f(%llu)", sorted[i].name, sorted[i].self_ns / 1e6 / sec,
                (unsigned long long)sorted[i].calls);
    }
    fprintf(stderr, "\n");
    /* eigene Messmarken (sk_…) mit Gesamtzeit inklusive Unteraufrufen */
    fprintf(stderr, "[prof]   gesamt ms/s (Aufrufe):");
    for (int i = 0; i < s_n_fn; i++) {
        if (!strncmp(s_fn[i].name, "sk_", 3) || !strcmp(s_fn[i].name, "lv_display_refr_timer"))
            fprintf(stderr, " %s %.1f(%llu)", s_fn[i].name, s_fn[i].incl_ns / 1e6 / sec,
                    (unsigned long long)s_fn[i].calls);
    }
    fprintf(stderr, "\n");
    if (s_n_inv) {
        fprintf(stderr, "[prof]   neu zu zeichnen (x1,y1–x2,y2 ×Anzahl):");
        for (int i = 0; i < s_n_inv; i++)
            fprintf(stderr, " %d,%d–%d,%d×%d", s_inv[i].x1, s_inv[i].y1, s_inv[i].x2, s_inv[i].y2, s_inv[i].n);
        fprintf(stderr, "%s\n", s_n_inv == MAX_INV ? " …" : "");
        s_n_inv = 0;
    }
    for (int i = 0; i < s_n_fn; i++) s_fn[i].calls = s_fn[i].self_ns = s_fn[i].incl_ns = 0;
    s_last_report = t;
}

void sim_prof_begin(const char *name)
{
    if (s_depth == MAX_DEPTH) {
        s_depth++; /* zu tief: nur mitzählen, damit end() passt */
        return;
    }
    if (s_depth > MAX_DEPTH) {
        s_depth++;
        return;
    }
    frame_t *f = &s_stack[s_depth++];
    f->fn = lookup(name);
    f->child = 0;
    f->start = now_ns();
}

void sim_prof_end(const char *name)
{
    (void)name;
    if (s_depth == 0) return;
    if (s_depth > MAX_DEPTH) {
        s_depth--;
        return;
    }
    uint64_t t = now_ns();
    frame_t *f = &s_stack[--s_depth];
    uint64_t d = t - f->start;
    fn_t *fn = &s_fn[f->fn];
    fn->calls++;
    fn->incl_ns += d;
    fn->self_ns += d - f->child;
    if (s_depth > 0) s_stack[s_depth - 1].child += d;
    if (s_depth == 0) {
        if (!s_last_report) s_last_report = t;
        if (t - s_last_report >= 1000000000u) report(t);
    }
}
