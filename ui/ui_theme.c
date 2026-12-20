/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_theme.c – Schriften und Geometrie-Helfer.
 *
 * Schriften: Die TTF-Dateien werden mit Tiny TTF (in LVGL enthalten) zur Laufzeit gerastert. Der
 * Simulator liest sie aus einem Ordner, das Gerät hat sie in die Firmware eingebettet
 * (ui_fonts_add). Falls Tiny TTF auf dem ESP32-P4 zu langsam ist, kommen fertige Bitmap-Schriften
 * (lv_font_conv) dazu; die Schnittstelle ui_font() bleibt gleich.
 */
#include "ui_theme.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static const char *const FONT_FILES[UI_FONT_WEIGHT_COUNT] = {
    "Inter-Light.ttf",
    "Inter-Regular.ttf",
    "Inter-SemiBold.ttf",
    "Inter-Bold.ttf",
};

typedef struct {
    const void *data;
    size_t size;
} ttf_file_t;

static ttf_file_t s_ttf[UI_FONT_WEIGHT_COUNT];

typedef struct {
    int size;
    ui_font_weight_t weight;
    lv_font_t *font;
} font_entry_t;

/* Jede Größe/Stärke ist eine eigene Schrift (TinyTTF mit eigenem Glyphen-Speicher). Ist die Liste voll,
 * bekommt jede weitere Größe die kleine LVGL-Standardschrift – deshalb Größen nur in Stufen anfordern. */
#define FONT_CACHE_MAX 64
static font_entry_t s_cache[FONT_CACHE_MAX];
static int s_cache_n;

static bool read_file(const char *path, ttf_file_t *out)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *buf = malloc((size_t)n);
    bool ok = buf && fread(buf, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (!ok) {
        free(buf);
        return false;
    }
    out->data = buf;
    out->size = (size_t)n;
    return true;
}

bool ui_fonts_add(ui_font_weight_t weight, const void *data, size_t size)
{
    if ((int)weight < 0 || weight >= UI_FONT_WEIGHT_COUNT || !data || !size) {
        return false;
    }
    s_ttf[weight] = (ttf_file_t){data, size};
    return true;
}

bool ui_fonts_init(const char *font_dir)
{
    bool ok = true;
    for (int i = 0; i < UI_FONT_WEIGHT_COUNT; i++) {
        char path[512];
        snprintf(path, sizeof path, "%s/%s", font_dir, FONT_FILES[i]);
        if (!read_file(path, &s_ttf[i])) {
            LV_LOG_WARN("Schrift fehlt: %s", path);
            fprintf(stderr, "Schrift fehlt: %s\n", path);
            ok = false;
        }
    }
    return ok;
}

const lv_font_t *ui_font(int size, ui_font_weight_t weight)
{
    if (size < UI_TEXT_SCALE_MAX) size = (int)lroundf((float)size * UI_TEXT_SCALE);
    for (int i = 0; i < s_cache_n; i++) {
        if (s_cache[i].size == size && s_cache[i].weight == weight) {
            return s_cache[i].font;
        }
    }
    const ttf_file_t *ttf = &s_ttf[weight];
    if (!ttf->data) return LV_FONT_DEFAULT;
    if (s_cache_n >= FONT_CACHE_MAX) {
        static bool warned;
        if (!warned) {
            warned = true;
            LV_LOG_WARN("Schrift-Zwischenspeicher voll (%d Größen), %d px fällt auf die Standardschrift", FONT_CACHE_MAX,
                        size);
            fprintf(stderr, "Schrift-Zwischenspeicher voll (%d Größen): %d px fällt auf die Standardschrift\n",
                    FONT_CACHE_MAX, size);
        }
        return LV_FONT_DEFAULT;
    }
    lv_font_t *f = lv_tiny_ttf_create_data(ttf->data, ttf->size, size);
    if (!f) {
        return LV_FONT_DEFAULT;
    }
    s_cache[s_cache_n++] = (font_entry_t){size, weight, f};
    return f;
}

int32_t ui_chord_width(int32_t y, int32_t margin)
{
    float dy = (float)(y - UI_R);
    float half = sqrtf(fmaxf(0.0f, (float)(UI_R * UI_R) - dy * dy)) - (float)margin;
    return half > 0 ? (int32_t)(2 * half) : 0;
}
