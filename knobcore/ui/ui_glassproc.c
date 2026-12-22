/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_glassproc.c – Glasflächen (siehe ui_glassproc.h).
 *
 * Der Emulator baut jede Lage als eigene Maske (PIL) und legt sie übereinander. Hier wird dasselbe
 * Pixel für Pixel aus dem Abstand zur Kante gerechnet (Signed Distance Field des abgerundeten
 * Rechtecks): Weichzeichner-Masken werden zu glatten Abfallkurven über diesem Abstand. Das Ergebnis
 * sieht gleich aus, braucht keine Zwischenbilder und lässt sich auf dem ESP im Hintergrund rechnen.
 */
#include "ui_glassproc.h"
#include "ui_imgproc.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const ui_glass_level_t LEVELS[UI_GLASS_LEVELS] = {
    /* Dezent: flache Kante, mattes, getöntes Glas (wirkt fast massiv), alle Zeilen voll sichtbar und scharf */
    {0.06f, 1.5f, 0.35f, 0.25f, 0.5f, 0.8f, 4.0f, 0.3f, 0.45f, 1.0f, 0.75f, 17, 0},
    /* Normal */
    {UI_GLASS_LENS, UI_GLASS_REFRACT, UI_GLASS_REFLECT, UI_GLASS_BEVEL_LIGHT, UI_GLASS_EDGE_LINE,
     UI_GLASS_SPEC_WIDTH, UI_GLASS_SPEC_POWER, UI_GLASS_SEL_DARK, UI_GLASS_SEL_TINT, UI_GLASS_ROW_NEAR,
     UI_GLASS_ROW_FAR, UI_GLASS_ROW_SIZE_FAR, UI_GLASS_ROW_BLUR},
    /* Kräftig: klares Glas ohne Tönung, breite, helle Kante, starke Brechung, Tiefe deutlich */
    {0.26f, 4.0f, 1.0f, 0.9f, 2.6f, 3.4f, 1.4f, 0.0f, 0.0f, 0.4f, 0.18f, 14, 4},
};
static int s_level = 1;

void ui_glass_set_level(int level)
{
    s_level = level < 0 ? 0 : level >= UI_GLASS_LEVELS ? UI_GLASS_LEVELS - 1 : level;
}

int ui_glass_level(void)
{
    return s_level;
}

const ui_glass_level_t *ui_glass_lv(void)
{
    return &LEVELS[s_level];
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* Abstand zur Kante eines abgerundeten Rechtecks (Mitte 0,0; Halbmaße hw, hh): innen negativ */
static float sdf_rrect(float px, float py, float hw, float hh, float r)
{
    float qx = fabsf(px) - (hw - r), qy = fabsf(py) - (hh - r);
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    float in = qx > qy ? qx : qy;
    return sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - r;
}

/* Hintergrund des Glases: bw × bh Pixel, sx/sy rechnen Anzeige-Koordinaten darauf um */
typedef struct {
    const uint8_t *px;
    int bw, bh;
    float sx, sy;
} back_t;

static back_t back_of(const uint8_t *bg, int dw, int dh, int div)
{
    back_t b = {bg, dw / div, dh / div, 0, 0};
    b.sx = (float)b.bw / dw;
    b.sy = (float)b.bh / dh;
    return b;
}

/* Lage im Hintergrund (außerhalb: Randpixel): vier Nachbarn und Gewichte */
typedef struct {
    const uint8_t *a, *b, *c, *d;
    float tx, ty;
} spot_t;

static inline int clampi(int v, int hi) { return v < 0 ? 0 : v > hi ? hi : v; }

static inline void spot(const back_t *g, float x, float y, spot_t *o)
{
    x = x * g->sx - 0.5f;
    y = y * g->sy - 0.5f;
    const int x0 = (int)(x + 1024) - 1024, y0 = (int)(y + 1024) - 1024; /* abrunden; floorf wäre ein Funktionsaufruf */
    o->tx = x - (float)x0, o->ty = y - (float)y0;
    const int xa = clampi(x0, g->bw - 1) * 3, xb = clampi(x0 + 1, g->bw - 1) * 3;
    const uint8_t *ra = g->px + (size_t)clampi(y0, g->bh - 1) * g->bw * 3;
    const uint8_t *rb = g->px + (size_t)clampi(y0 + 1, g->bh - 1) * g->bw * 3;
    o->a = ra + xa, o->b = ra + xb, o->c = rb + xa, o->d = rb + xb;
}

static inline float mix_at(const spot_t *o, int i)
{
    const float top = o->a[i] + (float)(o->b[i] - o->a[i]) * o->tx, bot = o->c[i] + (float)(o->d[i] - o->c[i]) * o->tx;
    return top + (bot - top) * o->ty;
}

/* Hintergrund bilinear abtasten */
static inline void sample(const back_t *g, float x, float y, float out[3])
{
    spot_t o;
    spot(g, x, y, &o);
    for (int i = 0; i < 3; i++) out[i] = mix_at(&o, i);
}

/* ------------------------------------------------------------------ Form und Licht einer Fläche */

typedef struct {
    struct tables_s *tab; /* siehe tables_make */
    float edge_k;         /* Tabellenschritte je Pixel */
    int x0, y0, w, h;
    float hw, hh, r, minside;
    float lx, ly;         /* Richtung zur Lichtquelle */
    float band, lens_m;   /* gewölbte Kante: Breite und Brechung */
    float k;              /* Abdunkelung (aus mittlerer Helligkeit) */
    float flat;           /* ab diesem Abstand zur Kante ist das Glas flach: nur noch Durchsicht */
} shape_t;

static void shape_init(shape_t *s, int x0, int y0, int w, int h, int radius)
{
    memset(s, 0, sizeof *s);
    s->x0 = x0;
    s->y0 = y0;
    s->w = w;
    s->h = h;
    s->hw = w / 2.0f;
    s->hh = h / 2.0f;
    s->minside = (float)(w < h ? w : h);
    s->r = clampf((float)radius, 0, s->minside / 2);
    float a = UI_GLASS_LIGHT_DEG * (float)M_PI / 180;
    s->lx = cosf(a);
    s->ly = sinf(a);
    s->band = fmaxf(4, s->minside * UI_GLASS_LENS_BAND);
    if (s->band > s->r + 6 && s->r > 0) s->band = fmaxf(s->r + 6, s->minside * 0.12f); /* Pillen: nicht zu breit */
    s->lens_m = s->minside >= 20 ? fmaxf(2, s->minside * LEVELS[s_level].lens) : 0;
    /* keine Neigung mehr, und die Glanzlinie (exp) ist unter 0,05 von 255 Stufen gefallen */
    s->flat = fmaxf(s->band, fmaxf(12, 10 * LEVELS[s_level].spec_width));
}

/* Verlauf quer zur Kante, hängt nur vom Abstand zu ihr ab */
typedef struct {
    float slope;     /* Neigung der Oberfläche */
    float fres;      /* Stärke der Spiegelung */
    float rim;       /* Glanzlinie außen */
    float inner_rim; /* innere Reflexion */
} edge_t;

/* Potenzen und Exponentialfunktionen kosten auf dem Gerät je Hunderte Takte, und ein Kantenpixel braucht fünf davon.
 * Alle hängen nur vom Kantenabstand bzw. von der Richtung zum Licht ab: je Fläche einmal als Tabelle gerechnet,
 * dazwischen linear gemischt. */
#define EDGE_N 256
#define POW_N 128
typedef struct tables_s {
    edge_t e[EDGE_N + 2];
    float pw[POW_N + 2];
} tables_t;

static void edge_exact(const shape_t *s, float inside, edge_t *o)
{
    float t = clampf(1 - inside / s->band, 0, 1);  /* 1 an der Kante */
    o->slope = 1 - sqrtf(1 - t * t * 0.985f);      /* Viertelkreis: flach innen, steil außen */
    o->fres = LEVELS[s_level].reflect * powf(o->slope, 2.2f);
    o->rim = expf(-inside / LEVELS[s_level].spec_width);
    o->inner_rim = expf(-(inside - 2.2f) * (inside - 2.2f) / 2.0f);
}

static void tables_make(shape_t *s)
{
    tables_t *t = malloc(sizeof *t);
    s->tab = t; /* NULL = kein Speicher: dann wird je Pixel genau gerechnet */
    if (!t) return;
    s->edge_k = EDGE_N / s->flat;
    for (int i = 0; i < EDGE_N + 2; i++) edge_exact(s, (float)i / s->edge_k, &t->e[i]);
    for (int i = 0; i < POW_N + 2; i++) t->pw[i] = powf((float)i / POW_N, LEVELS[s_level].spec_power);
}

static inline void edge_at(const shape_t *s, float inside, edge_t *o)
{
    if (!s->tab) {
        edge_exact(s, inside, o);
        return;
    }
    const float f = inside * s->edge_k; /* inside < flat, also < EDGE_N */
    const int i = (int)f;
    const float k = f - (float)i;
    const edge_t *a = &s->tab->e[i], *b = a + 1;
    o->slope = a->slope + (b->slope - a->slope) * k;
    o->fres = a->fres + (b->fres - a->fres) * k;
    o->rim = a->rim + (b->rim - a->rim) * k;
    o->inner_rim = a->inner_rim + (b->inner_rim - a->inner_rim) * k;
}

/* v (0…1) hoch Bündelung der Glanzkante */
static inline float pow_at(const shape_t *s, float v)
{
    if (v <= 0) return 0;
    if (!s->tab) return powf(v, LEVELS[s_level].spec_power);
    const float f = (v > 1 ? 1 : v) * POW_N;
    const int i = (int)f;
    return s->tab->pw[i] + (s->tab->pw[i + 1] - s->tab->pw[i]) * (f - (float)i);
}

/* Nach außen zeigende Normale des abgerundeten Rechtecks (Gradient des Kantenabstands) */
static void normal_rrect(float px, float py, float hw, float hh, float r, float *nx, float *ny)
{
    float qx = fabsf(px) - (hw - r), qy = fabsf(py) - (hh - r);
    float sx = px < 0 ? -1.0f : 1.0f, sy = py < 0 ? -1.0f : 1.0f;
    if (qx > 0 && qy > 0) {
        float l = sqrtf(qx * qx + qy * qy);
        *nx = sx * qx / l;
        *ny = sy * qy / l;
    } else if (qx > qy) {
        *nx = sx, *ny = 0;
    } else {
        *nx = 0, *ny = sy;
    }
}

/*
 * Durchsicht durch einen echten Glaskörper: flach in der Mitte, zur Kante hin rund abfallend
 * (Viertelkreis über die Breite bevel). Wo die Oberfläche geneigt ist, wird das Licht gebrochen:
 * Der Hintergrund wird entlang der Normalen von außen nach innen gezogen – stark erst ganz am Rand,
 * so wie bei einer Linse. Rot wird etwas stärker gebrochen als Blau (Dispersion).
 * slope ist die Neigung 0…1 (0 = flach, 1 = senkrecht an der Kante), siehe edge_exact.
 */
static void see_through(const shape_t *s, const back_t *bg, float lx, float ly, float slope, float nx, float ny,
                         float out[3])
{
    float gx = s->x0 + lx, gy = s->y0 + ly;
    if (s->lens_m <= 0 || slope <= 0.0005f) {
        sample(bg, gx, gy, out);
        return;
    }
    float disp = s->lens_m * LEVELS[s_level].refract * slope;
    for (int ch = 0; ch < 3; ch++) {
        float k = ch == 0 ? 1 + UI_GLASS_DISPERSION_K : ch == 2 ? 1 - UI_GLASS_DISPERSION_K : 1;
        spot_t o;
        spot(bg, gx + nx * disp * k, gy + ny * disp * k, &o);
        out[ch] = mix_at(&o, ch);
    }
}

/* Helligkeit der Durchsicht (hell gewichtet wie ui_img_luma_bright) → Abdunkelung: nie heller als
 * max_luma, mindestens dark */
static void shape_darkness(shape_t *s, const back_t *bg, float dark, float max_luma)
{
    uint32_t hist[64] = {0};
    float sum = 0; /* double rechnet der Chip nur in Software */
    int n = 0;
    for (int y = 0; y < s->h; y += 3) {
        for (int x = 0; x < s->w; x += 3) {
            float c[3];
            sample(bg, s->x0 + x + 0.5f, s->y0 + y + 0.5f, c);
            float l = (0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2]) / 255;
            sum += l;
            hist[(int)clampf(l * 63.999f, 0, 63)]++;
            n++;
        }
    }
    float luma = 0;
    if (n) {
        int need = n - n / 10, acc = 0, b = 0; /* 90-%-Wert */
        while (b < 63 && (acc += (int)hist[b]) < need) b++;
        luma = ((float)(sum / n) + (b + 0.5f) / 64) / 2;
    }
    if (max_luma <= 0) max_luma = UI_GLASS_MAX_LUMA;
    s->k = fminf(1 - dark, luma > 0 ? max_luma / luma : 1);
}

/* Farbe und Deckkraft eines Pixels der Glasfläche (lokale Koordinaten, Pixelmitte) */
static float glass_pixel(const shape_t *s, const back_t *bg, const ui_glass_style_t *st, float lx, float ly,
                         float out[3])
{
    float px = lx - s->hw, py = ly - s->hh;
    float d = sdf_rrect(px, py, s->hw, s->hh, s->r);
    float cover = clampf(0.5f - d, 0, 1);
    if (cover <= 0) return 0;
    float inside = fmaxf(0, -d);
    if (inside >= s->flat) { /* der größte Teil jeder Fläche: ohne Wurzeln und Potenzen (Gerät: mehrfach schneller) */
        sample(bg, s->x0 + lx, s->y0 + ly, out);
        for (int c = 0; c < 3; c++) {
            out[c] *= s->k;
            if (st->tint_a > 0) out[c] += (st->tint[c] - out[c]) * st->tint_a;
            out[c] = clampf(out[c], 0, 255);
        }
        return cover;
    }
    float nx, ny;
    normal_rrect(px, py, s->hw, s->hh, s->r, &nx, &ny);

    /* 1. Durchsicht mit Brechung am Rand */
    float src[3];
    edge_t e;
    edge_at(s, inside, &e);
    const float slope = e.slope;
    see_through(s, bg, lx, ly, slope, nx, ny, src);
    float col[3];
    for (int c = 0; c < 3; c++) {
        col[c] = src[c] * s->k;
        if (st->tint_a > 0) col[c] += (st->tint[c] - col[c]) * st->tint_a;
    }

    /* 2. Spiegelung: An der geneigten Kante spiegelt die Oberfläche die Umgebung (Fresnel – je flacher
     *    der Blickwinkel, desto mehr). Gespiegelt wird echter Bildinhalt von außerhalb der Fläche,
     *    deshalb wirkt es klar statt milchig. */
    const float fres = e.fres;
    if (fres > 0.003f) {
        float m = 2 * inside + 4 + s->lens_m * 0.6f;
        float ref[3];
        sample(bg, s->x0 + lx + nx * m, s->y0 + ly + ny * m, ref);
        float l = 0.299f * ref[0] + 0.587f * ref[1] + 0.114f * ref[2];
        for (int c = 0; c < 3; c++) {
            float r = clampf((l + (ref[c] - l) * UI_GLASS_EDGE_COLOR_SAT) * UI_GLASS_EDGE_COLOR_BRT, 0, 255);
            col[c] += (r - col[c]) * fres;
        }
    }

    /* 3. Licht: Neigung zur Lichtquelle (n·L) */
    float nl = nx * s->lx + ny * s->ly;
    float toward = nl > 0 ? nl : 0, away = nl < 0 ? -nl : 0;

    /* Kante zur Lichtquelle hin etwas heller (die Wölbung fängt Licht), gegenüber etwas dunkler */
    float bevel = slope * (LEVELS[s_level].bevel * toward - UI_GLASS_INNER_SHADE * 0.35f * away);
    for (int c = 0; c < 3; c++) col[c] = clampf(col[c] * (1 + bevel), 0, 255);

    /* 4. Glanzkante: scharfe, dünne Lichtlinie ganz außen zur Lichtquelle, dazu eine schwächere
     *    innere Reflexion auf der Gegenseite (Licht, das im Glas zurückgeworfen wird). */
    float spec = LEVELS[s_level].edge * (e.rim * (0.10f + 0.90f * pow_at(s, toward)) +
                                       e.inner_rim * 0.45f * pow_at(s, away));
    spec = clampf(spec, 0, 1);
    for (int c = 0; c < 3; c++) out[c] = col[c] + (255 - col[c]) * spec;
    return cover;
}

/* Weicher Schatten eines Rechtecks (Gaußkante): Deckkraft 0…1 an Stelle (lokal, ohne Versatz) */
static float shadow_alpha(const shape_t *s, float lx, float ly)
{
    float d = sdf_rrect(lx - s->hw, ly - s->hh - UI_GLASS_SHADOW_DY, s->hw - 2, s->hh - 2, fmaxf(0, s->r - 2));
    float sigma = UI_GLASS_SHADOW_BLUR * 0.6f;
    return (UI_GLASS_SHADOW_A / 255.0f) * 0.5f * erfcf(d / (sigma * 1.41421356f));
}

/* ------------------------------------------------------------------ Schnittstelle */

void ui_glass_composite(uint8_t *dst, const uint8_t *bg, int dw, int dh, int x0, int y0, int x1, int y1,
                        int radius, const ui_glass_style_t *st)
{
    const back_t back = back_of(bg, dw, dh, 1); /* Hintergrund in voller Größe */
    int w = x1 - x0, h = y1 - y0;
    if (w < 4 || h < 4) return;
    shape_t s;
    shape_init(&s, x0, y0, w, h, radius);
    shape_darkness(&s, &back, st->dark, st->max_luma);
    tables_make(&s);
    int pad = st->shadow ? UI_GLASS_PAD : 0, pad_b = st->shadow ? UI_GLASS_PAD + UI_GLASS_SHADOW_DY : 0;
    for (int y = y0 - pad; y < y1 + pad_b; y++) {
        if (y < 0 || y >= dh) continue;
        for (int x = x0 - pad; x < x1 + pad; x++) {
            if (x < 0 || x >= dw) continue;
            uint8_t *p = dst + ((size_t)y * dw + x) * 3;
            float lx = x - x0 + 0.5f, ly = y - y0 + 0.5f;
            float c[3] = {p[0], p[1], p[2]};
            if (st->shadow) {
                float sa = shadow_alpha(&s, lx, ly);
                for (int i = 0; i < 3; i++) c[i] *= 1 - sa;
            }
            float g[3] = {0};
            float a = glass_pixel(&s, &back, st, lx, ly, g);
            for (int i = 0; i < 3; i++) p[i] = (uint8_t)clampf(c[i] + (g[i] - c[i]) * a + 0.5f, 0, 255);
        }
    }
    free(s.tab);
}

static const uint8_t BAYER[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5}; /* 4×4, 0…15 */

void ui_glass_argb(uint8_t *out, const uint8_t *bg, int div, int dw, int dh, int x0, int y0, int w, int h,
                   int radius, const ui_glass_style_t *st)
{
    const back_t back = back_of(bg, dw, dh, div);
    shape_t s;
    shape_init(&s, x0, y0, w, h, radius);
    shape_darkness(&s, &back, st->dark, st->max_luma);
    tables_make(&s);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float g[3] = {0};
            float a = glass_pixel(&s, &back, st, x + 0.5f, y + 0.5f, g);
            uint8_t *p = out + ((size_t)y * w + x) * 4;
            /* Dithering: LVGL kürzt beim Mischen auf RGB565 (Rot/Blau 5, Grün 6 Bit) und mischt in
             * 32 Deckkraftstufen. Ein Bayer-Muster (fest am Bildschirm, x0/y0) vor dem Kürzen verteilt
             * den Rundungsfehler, sonst sieht man in weichen Verläufen Stufen. */
            float t = (float)BAYER[((y0 + y) & 3) * 4 + ((x0 + x) & 3)];
            p[0] = (uint8_t)clampf(g[2] + t * 0.5f, 0, 255);
            p[1] = (uint8_t)clampf(g[1] + t * 0.25f, 0, 255);
            p[2] = (uint8_t)clampf(g[0] + t * 0.5f, 0, 255);
            p[3] = a <= 0 ? 0 : a >= 1 ? 255 : (uint8_t)clampf(a * 255 + (t - 7.5f) * 0.5f + 0.5f, 0, 255);
        }
    }
    free(s.tab);
}

void ui_glass_make_clear(const uint8_t *cover, int size, uint8_t *clear)
{
    memcpy(clear, cover, (size_t)size * size * 3);
    ui_img_blur(clear, size, size, UI_GLASS_CLEAR_BLUR);
    ui_img_color(clear, (size_t)size * size, UI_GLASS_CLEAR_SAT, 1.0f);
}

void ui_glass_make_frost(const uint8_t *cover, int size, uint8_t *frost)
{
    /* frost ist UI_GLASS_FROST_SIZE(size)² groß: verkleinern, weichzeichnen, Farbe – fertig.
     * Vergrößert wird erst beim Abtasten (bilinear), das ergibt dasselbe Bild. */
    int small = UI_GLASS_FROST_SIZE(size);
    ui_img_resize(cover, size, size, frost, small, small);
    ui_img_blur(frost, small, small, UI_GLASS_FROST_BLUR);
    ui_img_color(frost, (size_t)small * small, UI_GLASS_FROST_SAT, 1.0f);
}

void ui_glass_make_gradient(const uint8_t color[3], int size, uint8_t *frost)
{
    /* Zwei weiche Lichtflecken in derselben Farbe auf dunklem Grund (ruhiges, dunkles Hintergrundbild):
     * ein großer oben links (Lichtquelle), ein kleinerer, schwächerer unten rechts. Glas darüber bekommt so
     * Struktur zum Brechen, die Fläche bleibt ruhig. Gerechnet wird nur beim Wechsel der Akzentfarbe. */
    /* exp(x² + y²) = exp(x²) · exp(y²): je Spalte und Zeile einmal rechnen statt je Pixel */
    float *ex = malloc((size_t)size * 2 * sizeof *ex);
    if (!ex) {
        memset(frost, 0, (size_t)size * size * 3);
        return;
    }
    for (int x = 0; x < size; x++) {
        const float u = (float)x / size;
        ex[x * 2] = 0.78f * expf(-(u - 0.24f) * (u - 0.24f) / 0.30f);
        ex[x * 2 + 1] = 0.36f * expf(-(u - 0.84f) * (u - 0.84f) / 0.16f);
    }
    for (int y = 0; y < size; y++) {
        const float v = (float)y / size;
        const float ea = expf(-(v - 0.16f) * (v - 0.16f) / 0.30f), eb = expf(-(v - 0.80f) * (v - 0.80f) / 0.16f);
        for (int x = 0; x < size; x++) {
            float k = 0.10f + ex[x * 2] * ea + ex[x * 2 + 1] * eb;
            k = k > 0.92f ? 0.92f : k;
            uint8_t *p = frost + ((size_t)y * size + x) * 3;
            for (int c = 0; c < 3; c++) p[c] = (uint8_t)clampf(color[c] * k, 0, 255);
        }
    }
    free(ex);
}

void ui_glass_playback(const uint8_t *cover, const uint8_t *clear, int size, uint8_t *dst)
{
    /* abdunkeln: mindestens CTL_SHADE, bei hellen Covern so weit, dass der Raumname oben lesbar bleibt */
    float l = ui_img_luma_bright(cover, (size_t)size * size, 7);
    float k = fminf(1 - UI_GLASS_CTL_SHADE, l > 0 ? UI_GLASS_CTL_MAX_LUMA / l : 1);
    for (size_t i = 0; i < (size_t)size * size * 3; i++) dst[i] = (uint8_t)(cover[i] * k);
    int r = size / 2, cy = UI_GLASS_PLAY_CY, pr = UI_GLASS_PLAY_R, sr = UI_GLASS_SKIP_R;
    ui_glass_style_t play = {UI_GLASS_PLAY_DARK, {255, 255, 255}, UI_GLASS_PLAY_TINT, true, 0, 0};
    ui_glass_style_t skip = {UI_GLASS_SKIP_DARK, {0, 0, 0}, 0, true, 0, 0};
    ui_glass_style_t card = {UI_GLASS_CARD_DARK, {0, 0, 0}, 0, true, UI_GLASS_CARD_MAX_LUMA, 0};
    ui_glass_composite(dst, clear, size, size, r - pr, cy - pr, r + pr, cy + pr, pr, &play);
    for (int side = -1; side <= 1; side += 2) {
        int cx = r + side * UI_GLASS_SKIP_OFF;
        ui_glass_composite(dst, clear, size, size, cx - sr, cy - sr, cx + sr, cy + sr, sr, &skip);
    }
    ui_glass_composite(dst, clear, size, size, UI_GLASS_CARD_X0, UI_GLASS_CARD_Y0, size - UI_GLASS_CARD_X0,
                       UI_GLASS_CARD_Y1, UI_GLASS_CARD_R, &card);
}
