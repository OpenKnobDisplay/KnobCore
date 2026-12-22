/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_lv_mem.c – Speicherverwaltung für LVGL auf dem ESP32-P4 (LV_STDLIB_CUSTOM).
 *
 * Der interne RAM ist schnell, aber knapp (WLAN, lwIP und DMA brauchen ihn zwingend). Das PSRAM ist
 * groß, aber langsamer. LVGL legt beim Zeichnen sehr viele kleine Stücke an (Zeichenaufträge, Objekte,
 * Stile); liegen die im PSRAM, werden Animationen träge. Liegen sie ungebremst intern, verhungert das
 * WLAN.
 *
 * Mittelweg: kleine Stücke intern, aber nur solange dort mehr als INTERNAL_FLOOR frei bleibt; sonst
 * und für alles Große (Bildpuffer, Ebenen) das PSRAM. malloc() im übrigen Code geht immer ins PSRAM
 * (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=0).
 */
#include "esp_heap_caps.h"
#include "lvgl.h"
#include "sk_board.h"

#include <stdlib.h>

#define SMALL_MAX      2048        /* bis zu dieser Größe intern versuchen */
#define INTERNAL_FLOOR (80 * 1024) /* so viel interner RAM bleibt immer für WLAN und Co. */
/* … und so viel, bis der WLAN-Treiber gestartet ist: Er holt sich seine Puffer auf einmal. Beim Start zeichnet
 * die Oberfläche gleichzeitig alles vorab; mit mehreren Apps blieb ihm sonst zu wenig (kein WLAN). */
#define INTERNAL_FLOOR_BOOT (190 * 1024) /* gemessen: der Treiber braucht gut 100 KB */

static volatile size_t s_floor = INTERNAL_FLOOR_BOOT;

void sk_lv_mem_wifi_started(void)
{
    s_floor = INTERNAL_FLOOR;
}

void lv_mem_init(void)
{
}

void lv_mem_deinit(void)
{
}

lv_mem_pool_t lv_mem_add_pool(void *mem, size_t bytes)
{
    (void)mem;
    (void)bytes;
    return NULL; /* keine eigenen Pools */
}

void lv_mem_remove_pool(lv_mem_pool_t pool)
{
    (void)pool;
}

void *lv_malloc_core(size_t size)
{
    if (size <= SMALL_MAX && heap_caps_get_free_size(MALLOC_CAP_INTERNAL) > s_floor + size) {
        void *p = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (p) return p;
    }
    return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

void *lv_realloc_core(void *p, size_t new_size)
{
    if (!p) return lv_malloc_core(new_size);
    /* Bleibt im selben Bereich, wenn es dort passt; sonst wandert es (bei malloc: ins PSRAM) */
    return realloc(p, new_size);
}

void lv_free_core(void *p)
{
    free(p); /* free() erkennt selbst, ob der Block intern oder im PSRAM liegt */
}

void lv_mem_monitor_core(lv_mem_monitor_t *mon_p)
{
    (void)mon_p;
}

lv_result_t lv_mem_test_core(void)
{
    return LV_RESULT_OK;
}
