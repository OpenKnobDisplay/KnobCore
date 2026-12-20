/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_profile.c – Zeitmessung der LVGL-Zeichenschritte auf dem Gerät (Fehlersuche).
 *
 * Nur aktiv mit CONFIG_LV_USE_PROFILER_BUILTIN (lokal in sdkconfig einschalten). LVGL meldet Beginn
 * und Ende jeder gemessenen Funktion; statt diese Spur über die langsame serielle Leitung zu
 * schicken, summiert sk_profile die Dauer je Funktion und gibt jede Sekunde die größten Posten aus.
 * Die Zeiten sind „inklusiv“ (eine Funktion enthält die Zeit der von ihr gerufenen) und über alle
 * Tasks summiert – zwei Zeichen-Tasks können zusammen mehr als 1000 ms je Sekunde ergeben.
 */
#include "sk_profile.h"

#include "sdkconfig.h"

#if CONFIG_LV_USE_PROFILER_BUILTIN

#include "esp_cpu.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "src/debugging/profiler/lv_profiler_builtin_private.h" /* Konfigurationsstruktur */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_FUNCS 96
#define MAX_TIDS  8
#define MAX_DEPTH 24

typedef struct {
    const char *name; /* Zeichenkette aus LVGL (__func__), bleibt gültig */
    char copy[48]; /* so groß wie name in flush_line */
    uint64_t us;
    uint32_t calls;
} func_t;

typedef struct {
    int tid;
    int depth;
    uint64_t start[MAX_DEPTH];
} stack_t;

static func_t s_funcs[MAX_FUNCS];
static int s_n_funcs;
static stack_t s_stacks[MAX_TIDS];

static uint64_t tick_us(void)
{
    return (uint64_t)esp_timer_get_time();
}

static int tid(void)
{
    return (int)((uintptr_t)xTaskGetCurrentTaskHandle() & 0x7fffffff);
}

static int cpu(void)
{
    return (int)esp_cpu_get_core_id();
}

static func_t *func_of(const char *name)
{
    for (int i = 0; i < s_n_funcs; i++) {
        if (!strcmp(s_funcs[i].copy, name)) return &s_funcs[i];
    }
    if (s_n_funcs >= MAX_FUNCS) return NULL;
    func_t *f = &s_funcs[s_n_funcs++];
    snprintf(f->copy, sizeof f->copy, "%s", name);
    return f;
}

static stack_t *stack_of(int t)
{
    for (int i = 0; i < MAX_TIDS; i++) {
        if (s_stacks[i].tid == t) return &s_stacks[i];
    }
    for (int i = 0; i < MAX_TIDS; i++) {
        if (s_stacks[i].tid == 0) {
            s_stacks[i].tid = t;
            return &s_stacks[i];
        }
    }
    return NULL;
}

/* Eine Zeile der LVGL-Spur: "   LVGL-<tid> [<cpu>] <s>.<ns>: tracing_mark_write: B|1|<func>\n" */
static void flush_line(const char *buf)
{
    int t = 0, c = 0;
    unsigned long long sec = 0, nsec = 0;
    char tag = 0, name[48];
    if (sscanf(buf, " LVGL-%d [%d] %llu.%llu: tracing_mark_write: %c|1|%47[^\n]", &t, &c, &sec, &nsec, &tag,
               name) != 6) {
        return;
    }
    uint64_t at = sec * 1000000ULL + nsec / 1000ULL;
    stack_t *st = stack_of(t);
    if (!st) return;
    if (tag == 'B') {
        if (st->depth < MAX_DEPTH) st->start[st->depth] = at;
        st->depth++;
    } else if (tag == 'E' && st->depth > 0) {
        st->depth--;
        if (st->depth < MAX_DEPTH) {
            func_t *f = func_of(name);
            if (f) {
                f->us += at - st->start[st->depth];
                f->calls++;
            }
        }
    }
}

static void report(void)
{
    /* größte Posten zuerst */
    for (int i = 0; i < s_n_funcs; i++) {
        for (int k = i + 1; k < s_n_funcs; k++) {
            if (s_funcs[k].us > s_funcs[i].us) {
                func_t tmp = s_funcs[i];
                s_funcs[i] = s_funcs[k];
                s_funcs[k] = tmp;
            }
        }
    }
    if (s_n_funcs == 0 || s_funcs[0].us < 20000) { /* weniger als 20 ms je Sekunde: nichts los */
        s_n_funcs = 0;
        return;
    }
    printf("[profil] ms/s:");
    for (int i = 0; i < s_n_funcs && i < 12; i++) {
        printf(" %s %u(%u)", s_funcs[i].copy, (unsigned)(s_funcs[i].us / 1000), (unsigned)s_funcs[i].calls);
    }
    printf("\n");
    s_n_funcs = 0;
}

static void *profile_main(void *arg)
{
    (void)arg;
    for (;;) {
        sleep(1);
        lv_profiler_builtin_flush(); /* ruft flush_line für jede Zeile */
        report();
    }
    return NULL;
}

void sk_profile_start(void)
{
    lv_profiler_builtin_config_t cfg;
    lv_profiler_builtin_config_init(&cfg);
    cfg.buf_size = 256 * 1024; /* reicht für eine Sekunde Animation */
    cfg.tick_per_sec = 1000000;
    cfg.tick_get_cb = tick_us;
    cfg.tid_get_cb = tid;
    cfg.cpu_get_cb = cpu;
    cfg.flush_cb = flush_line;
    lv_profiler_builtin_init(&cfg);
    pthread_t t;
    if (pthread_create(&t, NULL, profile_main, NULL) == 0) pthread_detach(t);
}

#else

void sk_profile_start(void)
{
}

#endif
