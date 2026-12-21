/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_glass.c – Design-Schicht „Klassisch“ / „Glas“ (screens/design.py) für LVGL.
 *
 * Eine Glasfläche (ui_glass_t) ist ein LVGL-Bild mit Deckkraft, das ui_glass_argb() einmal
 * berechnet. Neu gerechnet wird nur, wenn sich der Hintergrund (das Cover des Titels) oder Lage,
 * Größe bzw. Stil der Fläche ändern – pro Bild wird nur kopiert. Bewegt sich eine Fläche (Auswahl im
 * Mehr-Menü), wandert das fertige Bild mit, statt neu zu entstehen.
 *
 * Hintergrund des Glases ist der „Frost“ des angezeigten Covers; ohne Cover ein weicher Verlauf in
 * der Akzentfarbe (gradient_frost im Emulator).
 */
#include "ui_core.h"
#include "ui_glassproc.h"
#include "ui_imgproc.h"

#include <stdlib.h>

static uint8_t *s_gradient;        /* Ersatz-Frost (RGB888, klein wie der Frost der Cover) */
static uint8_t s_gradient_col[3];
static uint32_t s_source_seq = 1;  /* ändert sich, wenn der Hintergrund wechselt */
static uint32_t s_seq_next = 2;    /* nächste freie Nummer */

/* Unveränderliche Quellen (ui_glass_source_t.stable): jeder Puffer behält seine Nummer */
#define STABLE_N 16
static struct {
    const void *p;
    uint32_t seq;
} s_stable[STABLE_N];

static uint32_t stable_seq(const void *p)
{
    for (int i = 0; i < STABLE_N; i++) {
        if (s_stable[i].p == p) return s_stable[i].seq;
    }
    static int next;
    s_stable[next].p = p;
    s_stable[next].seq = s_seq_next++;
    uint32_t seq = s_stable[next].seq;
    next = (next + 1) % STABLE_N;
    return seq;
}
static const void *s_source_id;

bool ui_glass_on(void)
{
    return ui_cfg.design == 1;
}

static const ui_glass_source_t *s_src; /* Hintergrund vom Modul (Musik: Cover); NULL = Verlauf */

void ui_glass_set_source(const ui_glass_source_t *src)
{
    s_src = src;
}

/* Hintergrund aller Glasflächen; merkt sich, wann er sich ändert */
static const uint8_t *source(void)
{
    const uint8_t *src = s_src && s_src->frost ? s_src->frost() : NULL;
    if (!src) {
        lv_color_t acc = ui_accent();
        uint8_t col[3] = {(uint8_t)(acc.red / 16 * 16), (uint8_t)(acc.green / 16 * 16), (uint8_t)(acc.blue / 16 * 16)};
        int fs = UI_GLASS_FROST_SIZE(UI_D);
        if (!s_gradient) s_gradient = malloc((size_t)fs * fs * 3);
        if (!s_gradient) return NULL;
        if (memcmp(col, s_gradient_col, 3) != 0 || s_source_id != s_gradient) {
            memcpy(s_gradient_col, col, 3);
            ui_glass_make_gradient(col, fs, s_gradient);
            s_source_id = NULL; /* erzwingt neue Nummer */
        }
        src = s_gradient;
    }
    if (src != s_source_id) {
        s_source_id = src;
        s_source_seq = s_src && s_src->stable && src != s_gradient ? stable_seq(src) : s_seq_next++;
    }
    return src;
}

/* Menühintergrund ohne Cover: der Verlauf (source()) in voller Größe, abgedunkelt wie der eines Covers.
 * Zwei Puffer im Wechsel: Ein Bild, das noch den alten zeigt, bekommt beim nächsten Takt den neuen
 * (ui_glass_backdrop_img vergleicht den Zeiger), liest bis dahin aber nie freigegebenen Speicher. */
static uint16_t *s_grad_bd[2];
static lv_image_dsc_t s_grad_dsc[2];
static int s_grad_cur = -1;
static uint8_t s_grad_col[3]; /* Farbe des Verlaufs beim Rechnen (Wechsel Cover ↔ Verlauf rechnet nicht neu) */

static const lv_image_dsc_t *gradient_backdrop(void)
{
    const uint8_t *src = source();
    if (!src || src != s_gradient) return NULL; /* Frost aus einem Cover, aber (noch) kein Hintergrund */
    if (s_grad_cur >= 0 && memcmp(s_grad_col, s_gradient_col, 3) == 0) return &s_grad_dsc[s_grad_cur];
    int k = s_grad_cur < 0 ? 0 : 1 - s_grad_cur;
    size_t n = (size_t)UI_D * UI_D;
    if (!s_grad_bd[k]) s_grad_bd[k] = malloc(n * 2);
    uint8_t *tmp = malloc(n * 3);
    if (!s_grad_bd[k] || !tmp) {
        free(tmp);
        return s_grad_cur >= 0 ? &s_grad_dsc[s_grad_cur] : NULL;
    }
    int fs = UI_GLASS_FROST_SIZE(UI_D);
    ui_img_resize(src, fs, fs, tmp, UI_D, UI_D);
    ui_img_color(tmp, n, 1.0f, UI_GLASS_BACKDROP);
    ui_img_to_rgb565(tmp, UI_D, UI_D, s_grad_bd[k], true);
    free(tmp);
    lv_image_dsc_t *d = &s_grad_dsc[k];
    lv_image_cache_drop(d);
    memset(d, 0, sizeof *d);
    d->header.magic = LV_IMAGE_HEADER_MAGIC;
    d->header.cf = LV_COLOR_FORMAT_RGB565;
    d->header.w = UI_D;
    d->header.h = UI_D;
    d->header.stride = UI_D * 2;
    d->data_size = (uint32_t)(n * 2);
    d->data = (const uint8_t *)s_grad_bd[k];
    s_grad_cur = k;
    memcpy(s_grad_col, s_gradient_col, 3);
    return d;
}

const lv_image_dsc_t *ui_glass_backdrop(void)
{
    const lv_image_dsc_t *b = s_src && s_src->backdrop ? s_src->backdrop() : NULL;
    return b ? b : gradient_backdrop();
}

lv_color_t ui_glass_tone(void)
{
    if (!ui_glass_on()) return UI_COL_PANEL;
    const lv_image_dsc_t *b = ui_glass_backdrop();
    if (!b) return ui_mix(ui_accent(), UI_COL_BLACK, 0.3f);
    /* mittlere Farbe des Menühintergrunds (grob abgetastet) */
    const uint16_t *px = (const uint16_t *)b->data;
    unsigned long r = 0, g = 0, bl = 0, n = 0;
    for (int y = 0; y < UI_D; y += 29) {
        for (int x = 0; x < UI_D; x += 29, n++) {
            uint16_t v = px[y * UI_D + x];
            r += (v >> 11) << 3;
            g += ((v >> 5) & 63) << 2;
            bl += (v & 31) << 3;
        }
    }
    return lv_color_make((uint8_t)(r / n), (uint8_t)(g / n), (uint8_t)(bl / n));
}

void ui_glass_create(ui_glass_t *g, lv_obj_t *parent)
{
    memset(g, 0, sizeof *g);
    g->img = lv_image_create(parent);
    lv_obj_set_clickable(g->img, false);
    lv_obj_set_hidden(g->img, true);
}

void ui_glass_hide(ui_glass_t *g)
{
    lv_obj_set_hidden(g->img, true);
}

static void place(ui_glass_t *g, const uint8_t *src, int div, uint32_t seq, int32_t x0, int32_t y0, int32_t w,
                  int32_t h, int32_t radius, const ui_glass_style_t *st, float opa);

void ui_glass_place(ui_glass_t *g, int32_t x0, int32_t y0, int32_t w, int32_t h, int32_t radius,
                    const ui_glass_style_t *st, float opa)
{
    if (opa <= 0.01f || w < 4 || h < 4) {
        ui_glass_hide(g);
        return;
    }
    const uint8_t *src = source(); /* klein (Frost), beim Abtasten vergrößert */
    if (src) place(g, src, UI_GLASS_FROST_SCALE, s_source_seq, x0, y0, w, h, radius, st, opa);
}

void ui_glass_place_on(ui_glass_t *g, const uint8_t *bg, uint32_t bg_seq, int32_t x0, int32_t y0, int32_t w,
                       int32_t h, int32_t radius, const ui_glass_style_t *st, float opa)
{
    if (opa <= 0.01f || w < 4 || h < 4 || !bg) {
        ui_glass_hide(g);
        return;
    }
    place(g, bg, 1, bg_seq | 0x80000000u, x0, y0, w, h, radius, st, opa); /* eigener Nummernkreis */
}

void ui_glass_place_frost(ui_glass_t *g, const uint8_t *frost, uint32_t seq, int32_t x0, int32_t y0, int32_t w,
                          int32_t h, int32_t radius, const ui_glass_style_t *st, float opa)
{
    if (opa <= 0.01f || w < 4 || h < 4 || !frost) {
        ui_glass_hide(g);
        return;
    }
    place(g, frost, UI_GLASS_FROST_SCALE, seq | 0x40000000u, x0, y0, w, h, radius, st, opa); /* eigener Nummernkreis */
}

/* src ist (UI_D / div)² groß */
static void place(ui_glass_t *g, const uint8_t *src, int div, uint32_t seq, int32_t x0, int32_t y0, int32_t w,
                  int32_t h, int32_t radius, const ui_glass_style_t *st, float opa)
{
    /* Neu rechnen, wenn Hintergrund, Größe oder Stil anders sind – oder die Fläche weit wandert
     * (dann zeigt sie einen anderen Ausschnitt des Hintergrunds). Kleine Bewegungen verschieben nur. */
    bool moved = abs(x0 - g->x0) > 24 || abs(y0 - g->y0) > 24;
    if (!g->px || g->seq != seq || w != g->w || h != g->h || radius != g->r || moved ||
        memcmp(st, &g->st, sizeof *st) != 0) {
        if (w != g->w || h != g->h || !g->px) {
            lv_image_cache_drop(&g->dsc);
            free(g->px);
            g->px = malloc((size_t)w * h * 4);
            if (!g->px) return;
        }
        ui_glass_argb(g->px, src, div, UI_D, UI_D, x0, y0, w, h, radius, st);
        lv_image_cache_drop(&g->dsc);
        memset(&g->dsc, 0, sizeof g->dsc);
        g->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        g->dsc.header.cf = LV_COLOR_FORMAT_ARGB8888;
        g->dsc.header.w = (uint32_t)w;
        g->dsc.header.h = (uint32_t)h;
        g->dsc.header.stride = (uint32_t)w * 4;
        g->dsc.data_size = (uint32_t)(w * h * 4);
        g->dsc.data = g->px;
        g->seq = seq;
        g->w = w;
        g->h = h;
        g->r = radius;
        g->st = *st;
        g->x0 = x0;
        g->y0 = y0;
        lv_image_set_src(g->img, &g->dsc);
        lv_obj_invalidate(g->img);
    }
    lv_obj_set_pos(g->img, x0 - g->ox, y0 - g->oy);
    ui_opa(g->img, opa); /* ui_opa erwartet 0–1 */
    lv_obj_set_hidden(g->img, false);
}

void ui_glass_style(ui_glass_style_t *st, float dark, lv_color_t tint, float tint_a)
{
    memset(st, 0, sizeof *st);
    st->dark = dark;
    /* Tönung grob stufen: Gleitet die Akzentfarbe zum neuen Cover, wird nicht jedes Bild neu gerechnet */
    st->tint[0] = (uint8_t)(tint.red & 0xF8);
    st->tint[1] = (uint8_t)(tint.green & 0xF8);
    st->tint[2] = (uint8_t)(tint.blue & 0xF8);
    st->tint_a = tint_a;
    st->level = ui_glass_level();
}

bool ui_glass_backdrop_img(lv_obj_t *img)
{
    const lv_image_dsc_t *b = ui_glass_on() ? ui_glass_backdrop() : NULL;
    if (b && lv_image_get_src(img) != b) lv_image_set_src(img, b);
    lv_obj_set_hidden(img, !b);
    return b != NULL;
}

lv_color_t ui_dim(void)
{
    return ui_glass_on() ? lv_color_make(128, 128, 136) : UI_COL_DIM;
}
