/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_imgproc.c – Bildrechnung für Cover: Zuschnitt, Skalierung, Akzentfarbe.
 *
 * Reines C ohne LVGL, damit die Host-Tests es prüfen können. Auf dem ESP32-P4 übernimmt die PPA
 * später das Skalieren; die Akzentfarbe bleibt Software (24×24 Felder, vernachlässigbar).
 */
#include "ui_imgproc.h"

#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stddef.h>

static inline uint16_t rgb565(unsigned r, unsigned g, unsigned b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

/* Mittelwert der Quellfläche [x0,x1)×[y0,y1) (RGB888) */
static void box_average(const uint8_t *src, int w, int x0, int x1, int y0, int y1, unsigned rgb[3])
{
    unsigned long sum[3] = {0, 0, 0}, n = 0;
    for (int y = y0; y < y1; y++) {
        const uint8_t *p = src + ((size_t)y * w + x0) * 3;
        for (int x = x0; x < x1; x++, p += 3) {
            sum[0] += p[0];
            sum[1] += p[1];
            sum[2] += p[2];
            n++;
        }
    }
    for (int i = 0; i < 3; i++) rgb[i] = n ? (unsigned)(sum[i] / n) : 0;
}

/* Quadratischen Ausschnitt (Seitenlänge s, Ursprung ox/oy) in size×size Felder teilen */
static void crop_cell(int s, int size, int i, int *a, int *b)
{
    *a = (int)((long)i * s / size);
    *b = (int)((long)(i + 1) * s / size);
    if (*b <= *a) *b = *a + 1; /* Vergrößern: mindestens ein Quellpixel */
}

static const uint8_t FILL_BAYER[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};

void ui_img_fill_rgb565(const uint8_t *src, int w, int h, uint16_t *dst, int size)
{
    int s = w < h ? w : h;
    int ox = (w - s) / 2, oy = (h - s) / 2;
    for (int y = 0; y < size; y++) {
        int y0, y1;
        crop_cell(s, size, y, &y0, &y1);
        for (int x = 0; x < size; x++) {
            int x0, x1;
            crop_cell(s, size, x, &x0, &x1);
            unsigned rgb[3];
            box_average(src, w, ox + x0, ox + x1, oy + y0, oy + y1, rgb);
            /* Bayer-Raster wie in ui_img_to_rgb565: weiche Flächen (Geräte-Icons) ohne Stufen */
            int t = FILL_BAYER[(y & 3) * 4 + (x & 3)];
            unsigned r = rgb[0] + t / 2, g = rgb[1] + t / 4, b = rgb[2] + t / 2;
            dst[(size_t)y * size + x] = rgb565(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b);
        }
    }
}

/* Mittelwert der Quellfläche [x0,x1)×[y0,y1) aus RGB565 (Zeilenlänge stride Pixel), auf 8 Bit je Kanal
 * gestreckt wie LVGL (5 Bit: r<<3 | r>>2) */
static void box_average_565(const uint16_t *src, int stride, int x0, int x1, int y0, int y1, unsigned rgb[3])
{
    unsigned long sum[3] = {0, 0, 0}, n = 0;
    for (int y = y0; y < y1; y++) {
        const uint16_t *p = src + (size_t)y * stride + x0;
        for (int x = x0; x < x1; x++, p++) {
            unsigned v = *p, r = v >> 11, g = (v >> 5) & 0x3F, b = v & 0x1F;
            sum[0] += (r << 3) | (r >> 2);
            sum[1] += (g << 2) | (g >> 4);
            sum[2] += (b << 3) | (b >> 2);
            n++;
        }
    }
    for (int i = 0; i < 3; i++) rgb[i] = n ? (unsigned)(sum[i] / n) : 0;
}

void ui_img_fill_rgb565_from565(const uint16_t *src, int w, int h, int stride, uint16_t *dst, int size)
{
    int s = w < h ? w : h;
    int ox = (w - s) / 2, oy = (h - s) / 2;
    for (int y = 0; y < size; y++) {
        int y0, y1;
        crop_cell(s, size, y, &y0, &y1);
        for (int x = 0; x < size; x++) {
            int x0, x1;
            crop_cell(s, size, x, &x0, &x1);
            unsigned rgb[3];
            box_average_565(src, stride, ox + x0, ox + x1, oy + y0, oy + y1, rgb);
            int t = FILL_BAYER[(y & 3) * 4 + (x & 3)];
            unsigned r = rgb[0] + t / 2, g = rgb[1] + t / 4, b = rgb[2] + t / 2;
            dst[(size_t)y * size + x] = rgb565(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b);
        }
    }
}

static void rgb_to_hsv(float r, float g, float b, float *h, float *s, float *v)
{
    float mx = fmaxf(r, fmaxf(g, b)), mn = fminf(r, fminf(g, b)), d = mx - mn;
    *v = mx;
    *s = mx > 0 ? d / mx : 0;
    if (d <= 0) {
        *h = 0;
    } else if (mx == r) {
        *h = fmodf((g - b) / d, 6.0f) / 6.0f;
    } else if (mx == g) {
        *h = ((b - r) / d + 2.0f) / 6.0f;
    } else {
        *h = ((r - g) / d + 4.0f) / 6.0f;
    }
    if (*h < 0) *h += 1.0f;
}

static void hsv_to_rgb(float h, float s, float v, float out[3])
{
    float c = v * s, hp = h * 6.0f, x = c * (1 - fabsf(fmodf(hp, 2.0f) - 1)), m = v - c;
    float r = 0, g = 0, b = 0;
    int i = (int)hp % 6;
    switch (i) {
    case 0: r = c, g = x; break;
    case 1: r = x, g = c; break;
    case 2: g = c, b = x; break;
    case 3: g = x, b = c; break;
    case 4: r = x, b = c; break;
    default: r = c, b = x; break;
    }
    out[0] = r + m;
    out[1] = g + m;
    out[2] = b + m;
}

bool ui_img_vivid_color(const uint8_t *src, int w, int h, uint8_t rgb[3])
{
    enum { N = 24, BINS = 12 };
    int s = w < h ? w : h, ox = (w - s) / 2, oy = (h - s) / 2;
    float bins[BINS][4] = {{0}}; /* Gewicht, r, g, b */
    for (int y = 0; y < N; y++) {
        int y0, y1;
        crop_cell(s, N, y, &y0, &y1);
        for (int x = 0; x < N; x++) {
            int x0, x1;
            crop_cell(s, N, x, &x0, &x1);
            unsigned c[3];
            box_average(src, w, ox + x0, ox + x1, oy + y0, oy + y1, c);
            float hh, ss, vv;
            rgb_to_hsv(c[0] / 255.0f, c[1] / 255.0f, c[2] / 255.0f, &hh, &ss, &vv);
            float wgt = vv > 0.18f ? ss * vv : 0;
            if (ss < 0.25f || wgt <= 0) continue;
            float *k = bins[(int)(hh * BINS) % BINS];
            k[0] += wgt;
            k[1] += c[0] * wgt;
            k[2] += c[1] * wgt;
            k[3] += c[2] * wgt;
        }
    }
    int best = 0;
    for (int i = 1; i < BINS; i++) {
        if (bins[i][0] > bins[best][0]) best = i;
    }
    if (bins[best][0] < 8) return false; /* kaum Farbe im Cover */
    float hh, ss, vv, out[3];
    rgb_to_hsv(bins[best][1] / bins[best][0] / 255.0f, bins[best][2] / bins[best][0] / 255.0f,
               bins[best][3] / bins[best][0] / 255.0f, &hh, &ss, &vv);
    ss = fminf(0.85f, fmaxf(0.5f, ss)); /* kräftig, aber nicht grell */
    vv = fmaxf(0.82f, vv);              /* hell genug für dunklen Grund */
    hsv_to_rgb(hh, ss, vv, out);
    for (int i = 0; i < 3; i++) rgb[i] = (uint8_t)(out[i] * 255.0f + 0.5f);
    return true;
}

/* ------------------------------------------------------------------ Bausteine für Glas und Hintergründe */

void ui_img_fill_rgb888(const uint8_t *src, int w, int h, uint8_t *dst, int size)
{
    int s = w < h ? w : h;
    int ox = (w - s) / 2, oy = (h - s) / 2;
    for (int y = 0; y < size; y++) {
        int y0, y1;
        crop_cell(s, size, y, &y0, &y1);
        for (int x = 0; x < size; x++) {
            int x0, x1;
            crop_cell(s, size, x, &x0, &x1);
            unsigned rgb[3];
            box_average(src, w, ox + x0, ox + x1, oy + y0, oy + y1, rgb);
            uint8_t *d = dst + ((size_t)y * size + x) * 3;
            d[0] = (uint8_t)rgb[0];
            d[1] = (uint8_t)rgb[1];
            d[2] = (uint8_t)rgb[2];
        }
    }
}

/* Ein Durchgang Kastenfilter (Radius r) entlang einer Zeile bzw. Spalte; Ränder werden fortgesetzt */
static void box_pass(uint8_t *px, int n, int step, int r, uint8_t *tmp)
{
    int sum[3] = {0, 0, 0}, width = 2 * r + 1;
    for (int i = -r; i <= r; i++) {
        int k = i < 0 ? 0 : i >= n ? n - 1 : i;
        for (int c = 0; c < 3; c++) sum[c] += px[(size_t)k * step + c];
    }
    for (int i = 0; i < n; i++) {
        for (int c = 0; c < 3; c++) tmp[i * 3 + c] = (uint8_t)((sum[c] + width / 2) / width);
        int out = i - r < 0 ? 0 : i - r, in = i + r + 1 >= n ? n - 1 : i + r + 1;
        for (int c = 0; c < 3; c++) sum[c] += px[(size_t)in * step + c] - px[(size_t)out * step + c];
    }
    for (int i = 0; i < n; i++) {
        for (int c = 0; c < 3; c++) px[(size_t)i * step + c] = tmp[i * 3 + c];
    }
}

void ui_img_blur(uint8_t *px, int w, int h, float sigma)
{
    if (sigma <= 0.3f) return;
    /* drei Kastenfilter nacheinander ≈ Gauß (Breite aus σ² = 3·(b²−1)/12) */
    int r = (int)lroundf((sqrtf(4.0f * sigma * sigma + 1.0f) - 1.0f) / 2.0f);
    if (r < 1) r = 1;
    uint8_t tmp[3 * 2048];
    if (w > 2048 || h > 2048) return;
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < h; y++) box_pass(px + (size_t)y * w * 3, w, 3, r, tmp);
        for (int x = 0; x < w; x++) box_pass(px + (size_t)x * 3, h, w * 3, r, tmp);
    }
}

static uint8_t clamp8(float v)
{
    return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5f);
}

void ui_img_color(uint8_t *px, size_t n, float saturation, float brightness)
{
    for (size_t i = 0; i < n; i++, px += 3) {
        /* wie PIL ImageEnhance.Color: zwischen Grauwert und Farbe mischen, dann aufhellen/abdunkeln */
        float l = 0.299f * px[0] + 0.587f * px[1] + 0.114f * px[2];
        for (int c = 0; c < 3; c++) px[c] = clamp8((l + (px[c] - l) * saturation) * brightness);
    }
}

void ui_img_resize(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh)
{
    for (int y = 0; y < dh; y++) {
        float fy = (y + 0.5f) * sh / dh - 0.5f;
        int y0 = (int)floorf(fy);
        float ty = fy - y0;
        int ya = y0 < 0 ? 0 : y0 >= sh ? sh - 1 : y0, yb = y0 + 1 >= sh ? sh - 1 : y0 + 1 < 0 ? 0 : y0 + 1;
        for (int x = 0; x < dw; x++) {
            float fx = (x + 0.5f) * sw / dw - 0.5f;
            int x0 = (int)floorf(fx);
            float tx = fx - x0;
            int xa = x0 < 0 ? 0 : x0 >= sw ? sw - 1 : x0, xb = x0 + 1 >= sw ? sw - 1 : x0 + 1 < 0 ? 0 : x0 + 1;
            const uint8_t *p00 = src + ((size_t)ya * sw + xa) * 3, *p01 = src + ((size_t)ya * sw + xb) * 3;
            const uint8_t *p10 = src + ((size_t)yb * sw + xa) * 3, *p11 = src + ((size_t)yb * sw + xb) * 3;
            uint8_t *d = dst + ((size_t)y * dw + x) * 3;
            for (int c = 0; c < 3; c++) {
                float top = p00[c] + (p01[c] - p00[c]) * tx, bot = p10[c] + (p11[c] - p10[c]) * tx;
                d[c] = clamp8(top + (bot - top) * ty);
            }
        }
    }
}

void ui_img_to_rgb565(const uint8_t *src, int w, int h, uint16_t *dst, bool dither)
{
    /* 4×4-Bayer-Raster: weiche Verläufe zeigen in RGB565 sonst Farbstufen */
    static const int8_t BAYER[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            const uint8_t *p = src + ((size_t)y * w + x) * 3;
            /* rgb565() schneidet ab: Schwelle 0…15 auf eine Stufe (Rot/Blau 8, Grün 4) verteilt,
             * ohne Raster mit halber Stufe = runden */
            int t = dither ? BAYER[(y & 3) * 4 + (x & 3)] : 8;
            int r = p[0] + t / 2, g = p[1] + t / 4, b = p[2] + t / 2;
            r = r < 0 ? 0 : r > 255 ? 255 : r;
            g = g < 0 ? 0 : g > 255 ? 255 : g;
            b = b < 0 ? 0 : b > 255 ? 255 : b;
            dst[(size_t)y * w + x] = rgb565((unsigned)r, (unsigned)g, (unsigned)b);
        }
    }
}

/* 8 Bit → n Bit (5 oder 6) und zurück, gerundet */
static inline int q_level(int v, int bits)
{
    int max = (1 << bits) - 1, q = (v * max + 127) / 255;
    return q < 0 ? 0 : q > max ? max : q;
}

static inline int q_back(int q, int bits)
{
    return bits == 5 ? (q << 3) | (q >> 2) : (q << 2) | (q >> 4);
}

void ui_img_to_rgb565_fine(const uint8_t *src, int w, int h, uint16_t *dst)
{
    /* Fehler der aktuellen und der nächsten Zeile, je Kanal, mit einem Pixel Rand links und rechts;
     * in 1/16 (Gewichte 7, 3, 5, 1) */
    int16_t *err = calloc((size_t)2 * (w + 2) * 3, sizeof *err);
    if (!err) {
        ui_img_to_rgb565(src, w, h, dst, true);
        return;
    }
    static const int BITS[3] = {5, 6, 5};
    for (int y = 0; y < h; y++) {
        int16_t *cur = err + (size_t)(y & 1) * (w + 2) * 3, *nxt = err + (size_t)((y + 1) & 1) * (w + 2) * 3;
        memset(nxt, 0, (size_t)(w + 2) * 3 * sizeof *nxt);
        bool rev = y & 1; /* Zeilen im Wechsel: keine Schlieren in eine Richtung */
        for (int i = 0; i < w; i++) {
            int x = rev ? w - 1 - i : i, d = rev ? -1 : 1;
            const uint8_t *p = src + ((size_t)y * w + x) * 3;
            int q[3];
            for (int c = 0; c < 3; c++) {
                int e16 = cur[(x + 1) * 3 + c];
                int v = p[c] + (e16 >= 0 ? (e16 + 8) / 16 : -((-e16 + 8) / 16)); /* symmetrisch runden */
                v = v < 0 ? 0 : v > 255 ? 255 : v;
                q[c] = q_level(v, BITS[c]);
                int e = v - q_back(q[c], BITS[c]);
                cur[(x + 1 + d) * 3 + c] += (int16_t)(e * 7);
                nxt[(x + 1 - d) * 3 + c] += (int16_t)(e * 3);
                nxt[(x + 1) * 3 + c] += (int16_t)(e * 5);
                nxt[(x + 1 + d) * 3 + c] += (int16_t)e;
            }
            dst[(size_t)y * w + x] = (uint16_t)((q[0] << 11) | (q[1] << 5) | q[2]);
        }
    }
    free(err);
}

void ui_img_upscale_rgb565_fine(const uint8_t *src, int sw, int sh, float brightness, uint16_t *dst, int w, int h)
{
    /* Zeilen erst senkrecht mischen (nur sw Werte), dann waagerecht: ganze Zahlen, Werte in 1/256 Stufe.
     * Spalten und Gewichte sind für alle Zeilen gleich und werden einmal gerechnet. */
    enum { F = 8 };
    typedef struct {
        uint16_t a, b; /* Nachbarspalten × 3 */
        int32_t t;     /* Gewicht von b, 0…256 */
    } col_t;
    col_t *col = malloc((size_t)w * sizeof *col);
    int32_t *row = malloc((size_t)sw * 3 * sizeof *row);
    int32_t *err = calloc((size_t)2 * (w + 2) * 3, sizeof *err);
    if (!col || !row || !err) {
        memset(dst, 0, (size_t)w * h * 2); /* kein Speicher: schwarz statt Zufallswerten */
        goto done;
    }
    for (int x = 0; x < w; x++) {
        float fx = (x + 0.5f) * sw / w - 0.5f;
        int x0 = (int)floorf(fx);
        col[x].t = (int32_t)((fx - x0) * 256 + 0.5f);
        col[x].a = (uint16_t)((x0 < 0 ? 0 : x0 >= sw ? sw - 1 : x0) * 3);
        col[x].b = (uint16_t)((x0 + 1 < 0 ? 0 : x0 + 1 >= sw ? sw - 1 : x0 + 1) * 3);
    }
    const int32_t br = (int32_t)(brightness * 256 + 0.5f);
    for (int y = 0; y < h; y++) {
        float fy = (y + 0.5f) * sh / h - 0.5f;
        int y0 = (int)floorf(fy);
        int32_t ty = (int32_t)((fy - y0) * 256 + 0.5f);
        const uint8_t *ra = src + (size_t)(y0 < 0 ? 0 : y0 >= sh ? sh - 1 : y0) * sw * 3;
        const uint8_t *rb = src + (size_t)(y0 + 1 < 0 ? 0 : y0 + 1 >= sh ? sh - 1 : y0 + 1) * sw * 3;
        for (int i = 0; i < sw * 3; i++) row[i] = (((ra[i] << F) + (rb[i] - ra[i]) * ty) * br) >> 8;
        int32_t *cur = err + (size_t)(y & 1) * (w + 2) * 3, *nxt = err + (size_t)((y + 1) & 1) * (w + 2) * 3;
        memset(nxt, 0, (size_t)(w + 2) * 3 * sizeof *nxt);
        const int d = y & 1 ? -3 : 3; /* Zeilen im Wechsel: keine Schlieren in eine Richtung */
        for (int i = 0; i < w; i++) {
            const int x = y & 1 ? w - 1 - i : i;
            const int32_t *ca = row + col[x].a, *cb = row + col[x].b, t = col[x].t;
            int32_t *ec = cur + (x + 1) * 3, *en = nxt + (x + 1) * 3;
            int q[3];
            for (int c = 0; c < 3; c++, ec++, en++) {
                const int bits = c == 1 ? 6 : 5, max = (1 << bits) - 1;
                int32_t v = ca[c] + (((cb[c] - ca[c]) * t) >> 8) + (*ec + 8) / 16;
                v = v < 0 ? 0 : v > (255 << F) ? 255 << F : v;
                q[c] = (int)((v * max + (255 << (F - 1))) / (255 << F));
                const int32_t e = v - (q_back(q[c], bits) << F);
                ec[d] += e * 7;
                en[-d] += e * 3;
                en[0] += e * 5;
                en[d] += e;
            }
            dst[(size_t)y * w + x] = (uint16_t)((q[0] << 11) | (q[1] << 5) | q[2]);
        }
    }
done:
    free(col);
    free(row);
    free(err);
}

void ui_img_vgrad_rgb565(const uint8_t top[3], const uint8_t bottom[3], int w, int h, uint16_t *dst)
{
    for (int y = 0; y < h; y++) {
        /* Farbe der Zeile in 1/16 Stufen (8 Bit × 16): so bleibt der Bruchteil für das Raster erhalten */
        int c16[3];
        for (int i = 0; i < 3; i++) {
            int d = h > 1 ? h - 1 : 1;
            c16[i] = (top[i] * 16 * (d - y) + bottom[i] * 16 * y + d / 2) / d;
        }
        for (int x = 0; x < w; x++) {
            /* Schwelle 0…15 auf eine RGB565-Stufe verteilt (Rot/Blau 8, Grün 4 Stufen von 8 Bit) */
            int t = FILL_BAYER[(y & 3) * 4 + (x & 3)];
            int r = (c16[0] + t * 8) / 16, g = (c16[1] + t * 4) / 16, b = (c16[2] + t * 8) / 16;
            dst[(size_t)y * w + x] = rgb565(r > 255 ? 255 : (unsigned)r, g > 255 ? 255 : (unsigned)g,
                                            b > 255 ? 255 : (unsigned)b);
        }
    }
}

static float luma_bright_hist(const uint32_t hist[256], uint64_t sum, size_t cnt)
{
    if (!cnt) return 0;
    size_t need = cnt - cnt / 10, acc = 0; /* 90-%-Wert: 90 % der Pixel sind höchstens so hell */
    int p90 = 0;
    while (p90 < 255 && (acc += hist[p90]) < need) p90++;
    return ((float)sum / cnt + p90) / (2 * 255.0f);
}

static inline unsigned luma8(const uint8_t *p)
{
    return (77u * p[0] + 150u * p[1] + 29u * p[2]) >> 8; /* 0,299 R + 0,587 G + 0,114 B */
}

float ui_img_luma_bright(const uint8_t *rgb, size_t n, int step)
{
    uint32_t hist[256] = {0};
    uint64_t sum = 0;
    size_t cnt = 0;
    if (step < 1) step = 1;
    for (size_t i = 0; i < n; i += (size_t)step) {
        unsigned l = luma8(rgb + i * 3);
        hist[l]++;
        sum += l;
        cnt++;
    }
    return luma_bright_hist(hist, sum, cnt);
}

float ui_img_luma_bright_rect(const uint8_t *rgb, int w, int x0, int y0, int x1, int y1, int step)
{
    uint32_t hist[256] = {0};
    uint64_t sum = 0;
    size_t cnt = 0;
    if (step < 1) step = 1;
    for (int y = y0; y < y1; y += step) {
        for (int x = x0; x < x1; x += step) {
            unsigned l = luma8(rgb + ((size_t)y * w + x) * 3);
            hist[l]++;
            sum += l;
            cnt++;
        }
    }
    return luma_bright_hist(hist, sum, cnt);
}

void ui_img_to_rgb565_halo(const uint8_t *src, int w, int h, uint16_t *dst, const ui_halo_t *halo)
{
    if (!halo || halo->k >= 0.999f) {
        ui_img_to_rgb565(src, w, h, dst, true);
        return;
    }
    for (int y = 0; y < h; y++) {
        float dy = (y + 0.5f - halo->cy) / halo->ry;
        for (int x = 0; x < w; x++) {
            /* Gauß: weich auslaufend, ohne sichtbaren Rand */
            float dx = (x + 0.5f - halo->cx) / halo->rx, d2 = dx * dx + dy * dy;
            float m = d2 < 16 ? 1 - (1 - halo->k) * expf(-2 * d2) : 1;
            const uint8_t *p = src + ((size_t)y * w + x) * 3;
            int t = FILL_BAYER[(y & 3) * 4 + (x & 3)];
            float tm = 1 - m; /* Anteil der Tönung */
            int r = (int)(p[0] * m + halo->tint[0] * tm) + t / 2, g = (int)(p[1] * m + halo->tint[1] * tm) + t / 4,
                b = (int)(p[2] * m + halo->tint[2] * tm) + t / 2;
            dst[(size_t)y * w + x] = rgb565(r > 255 ? 255 : (unsigned)r, g > 255 ? 255 : (unsigned)g,
                                            b > 255 ? 255 : (unsigned)b);
        }
    }
}
