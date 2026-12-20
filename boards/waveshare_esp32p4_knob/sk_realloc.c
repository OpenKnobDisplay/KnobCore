/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_realloc.c – realloc ohne Kopieren unter der Heap-Sperre.
 *
 * ESP-IDF (multi_heap_realloc_impl) hält beim Vergrößern eines Blocks die Heap-Sperre, während es den
 * alten Inhalt in den neuen Block kopiert – bei gesperrten Interrupts. Bei großen Blöcken im PSRAM
 * dauert das Millisekunden: gemessen 11,5 ms, als LVGL ein PNG entpackte (lodepng vergrößert seinen
 * Ausgabepuffer schrittweise). In dieser Zeit kann der Display-DMA nicht neu starten → rotes Aufblitzen
 * (firmware/README.md, „Türkises Aufblitzen“). Dasselbe träfe die Download-Puffer der Cover.
 *
 * Abhilfe: Der Linker leitet jeden Aufruf von realloc() hierher um (-Wl,--wrap=realloc, siehe
 * main/CMakeLists.txt; __real_realloc ist das Original). Große Blöcke wachsen als neu anlegen,
 * kopieren (ohne Sperre), alten freigeben. Kleine Blöcke und Verkleinern gehen unverändert ans Original
 * (dort wird nichts oder nur wenig kopiert).
 */
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"

#include <stdlib.h>
#include <string.h>

#define SAFE_FROM 4096 /* ab dieser Blockgröße außerhalb der Sperre kopieren (~0,1 ms im PSRAM) */

void *__real_realloc(void *p, size_t size);

void *__wrap_realloc(void *p, size_t size)
{
    if (!p || !size) return __real_realloc(p, size); /* wie malloc bzw. free */
    size_t old = heap_caps_get_allocated_size(p);
    if (old < SAFE_FROM || size <= old) return __real_realloc(p, size); /* klein oder Verkleinern */
    /* im selben Speicher bleiben (intern bzw. PSRAM), sonst irgendwo */
    uint32_t caps = (esp_ptr_external_ram(p) ? MALLOC_CAP_SPIRAM : MALLOC_CAP_INTERNAL) | MALLOC_CAP_8BIT;
    void *q = heap_caps_malloc(size, caps);
    if (!q) q = malloc(size);
    if (!q) return NULL; /* wie realloc: alter Block bleibt gültig */
    memcpy(q, p, old);
    free(p);
    return q;
}
