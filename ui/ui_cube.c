/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_cube.c – Würfelübergang (siehe ui_cube.h).
 *
 * Rechenweg für eine Seite bei Drehung um die senkrechte Achse:
 *   1. Die Oberkante der Seite ist im Raum eine Strecke A→B (y = −h); gedreht um die Würfelmitte
 *      bleibt sie eine Strecke: x(s) = X0 + s·DX, z(s) = Z0 + s·DZ mit s = 0…1 entlang der Seite.
 *   2. Projektion auf das Display: X = h + x·P / (P + z). Für eine Displayspalte lässt sich s daraus
 *      direkt auflösen (eine Division) – das ist die Quellspalte u = s·size.
 *   3. Die Spalte ist dann nur gestreckt: Höhe = size · P / (P + z(s)), mittig um h.
 * Bei senkrechtem Wechsel ist alles transponiert: Zeilen statt Spalten.
 *
 * Das Ausgabebild wird nicht vorab ganz gelöscht (434 KB im PSRAM, auf dem Gerät mehrere ms je Bild):
 * Jede Displayspalte, die eine Seite zeichnet, setzt ihre Pixel außerhalb der Seite selbst auf
 * Schwarz; Spalten ohne Seite werden ganz gelöscht. Teilen sich beide Seiten eine Spalte, löscht nur
 * die zuerst gezeichnete – die zweite übermalt wie bisher nur ihren eigenen Bereich.
 */
#include "ui_cube.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    float x0, dx, z0, dz; /* gedrehte Oberkante: x(s), z(s) */
    uint32_t light;       /* Helligkeit 0…256 */
} face_t;

/* Kante A→B (Koordinaten x, z im Würfel; Mitte bei z = h) um phi drehen und zurückschieben */
static void face_init(face_t *f, float ax, float az, float bx, float bz, float h, float phi, float push, float facing)
{
    float c = cosf(phi), sn = sinf(phi);
    f->x0 = ax * c + (az - h) * sn;
    f->dx = (bx - ax) * c + (bz - az) * sn;
    f->z0 = -ax * sn + (az - h) * c + h + push;
    f->dz = -(bx - ax) * sn + (bz - az) * c;
    float l = UI_CUBE_MIN_LIGHT + (1 - UI_CUBE_MIN_LIGHT) * facing;
    f->light = (uint32_t)lroundf(fminf(1.0f, fmaxf(0.0f, l)) * 256);
}

static inline uint16_t shade(uint16_t px, uint32_t light)
{
    if (light >= 256) return px;
    uint32_t r = ((uint32_t)(px >> 11) * light) >> 8, g = ((uint32_t)((px >> 5) & 63) * light) >> 8,
             b = ((uint32_t)(px & 31) * light) >> 8;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* Displayspalte xs (bei senkrechtem Wechsel: Zeile xs) von Zeile y0 bis y1 einschließlich schwarz */
static void clear_line(uint16_t *out, int size, int xs, int y0, int y1, bool vertical)
{
    if (y0 < 0) y0 = 0;
    if (y1 > size - 1) y1 = size - 1;
    if (y0 > y1) return;
    if (vertical) {
        memset(out + (size_t)xs * size + y0, 0, (size_t)(y1 - y0 + 1) * 2); /* zusammenhängend */
    } else {
        for (int ys = y0; ys <= y1; ys++) out[(size_t)ys * size + xs] = 0;
    }
}

/* Zeichnet eine Seite; c0_out und c1_out erhalten die bearbeiteten Displayspalten [c0, c1) (leer, wenn keine).
 * Spalten in [keep0, keep1) hat schon die andere Seite gezeichnet: dort nichts löschen. */
static void draw_face(const face_t *f, const uint16_t *src, uint16_t *out, int size, float zoom, bool vertical,
                      int keep0, int keep1, int *c0_out, int *c1_out)
{
    float h = size / 2.0f, P = UI_CUBE_PERSPECTIVE * size;
    *c0_out = *c1_out = 0;
    /* projizierte Ränder der Seite; von hinten gesehen (Ränder vertauscht): nicht zeichnen */
    float xa = h + (f->x0 * P / (P + f->z0)) * zoom;
    float xb = h + ((f->x0 + f->dx) * P / (P + f->z0 + f->dz)) * zoom;
    if (xb <= xa + 0.5f) return;
    int c0 = (int)floorf(xa), c1 = (int)ceilf(xb);
    if (c0 < 0) c0 = 0;
    if (c1 > size) c1 = size;
    if (c0 >= c1) return;
    *c0_out = c0;
    *c1_out = c1;
    for (int xs = c0; xs < c1; xs++) {
        bool keep = xs >= keep0 && xs < keep1; /* Spalte gehört schon der anderen Seite */
        int y0 = 0, y1 = -1;                   /* gezeichnete Zeilen dieser Spalte (leer) */
        float q = (xs + 0.5f - h) / zoom;      /* Abstand zur Mitte ohne Zoom */
        float den = P * f->dx - q * f->dz;
        float s = fabsf(den) < 1e-6f ? -1 : (q * (P + f->z0) - P * f->x0) / den;
        float half = 0;
        int u = 0;
        if (s >= 0 && s < 1) {
            u = (int)(s * size);
            float k = P / (P + f->z0 + s * f->dz);
            half = h * k * zoom;
        }
        /* runde Seite: in Quellspalte u nur die Zeilen innerhalb des Kreises */
        float du = u + 0.5f - h, rr = h * h - du * du;
        if (half >= 0.5f && rr > 0) {
            float dv = sqrtf(rr), vmin = h - dv, vmax = h + dv;
            float top = h - half, step = size / (2 * half); /* Quellzeilen je Displayzeile */
            y0 = (int)ceilf(top + vmin / step - 0.5f);
            y1 = (int)floorf(top + vmax / step - 0.5f);
            if (y0 < 0) y0 = 0;
            if (y1 > size - 1) y1 = size - 1;
            /* Festkomma 16.16: Quellzeile wächst pro Displayzeile um step */
            int32_t v_fp = (int32_t)lroundf(((y0 + 0.5f - top) * step) * 65536.0f);
            int32_t st_fp = (int32_t)lroundf(step * 65536.0f);
            for (int ys = y0; ys <= y1; ys++, v_fp += st_fp) {
                int v = v_fp >> 16;
                uint16_t px = 0;
                if (v >= 0 && v < size) {
                    px = vertical ? src[(size_t)u * size + v] : src[(size_t)v * size + u];
                    px = shade(px, f->light);
                } else if (keep) {
                    continue; /* wie früher: Pixel der anderen Seite stehen lassen */
                }
                if (vertical) out[(size_t)xs * size + ys] = px;
                else out[(size_t)ys * size + xs] = px;
            }
        }
        if (keep) continue;
        if (y0 > y1) {
            clear_line(out, size, xs, 0, size - 1, vertical); /* Spalte ohne Bild */
        } else {
            clear_line(out, size, xs, 0, y0 - 1, vertical);
            clear_line(out, size, xs, y1 + 1, size - 1, vertical);
        }
    }
}

void ui_cube_frame(const uint16_t *old, const uint16_t *new_, uint16_t *out, int size, float p, int dir,
                   bool vertical)
{
    float e = p < 0 ? 0 : p > 1 ? 1 : p;
    float h = size / 2.0f, s = (float)size;
    float zoom = 1 - UI_CUBE_ZOOM_OUT * sinf((float)M_PI * e);
    float phi = (float)dir * (float)M_PI / 2 * e;
    float push = UI_CUBE_PULL_BACK * s * sinf((float)M_PI * e);
    float f_old = cosf(phi), f_new = fabsf(sinf(phi));
    face_t f;
    int a0 = 0, a1 = 0, b0 = 0, b1 = 0; /* von den Seiten bearbeitete Spalten */
    if (f_old >= 0.02f) {
        face_init(&f, -h, 0, h, 0, h, phi, push, f_old); /* Vorderseite */
        draw_face(&f, old, out, size, zoom, vertical, 0, 0, &a0, &a1);
    }
    if (f_new >= 0.02f) {
        if (dir > 0) face_init(&f, h, 0, h, s, h, phi, push, f_new); /* rechte bzw. untere Seite */
        else face_init(&f, -h, s, -h, 0, h, phi, push, f_new);       /* linke bzw. obere Seite */
        draw_face(&f, new_, out, size, zoom, vertical, a0, a1, &b0, &b1);
    }
    /* Spalten, die keine Seite bearbeitet hat, ganz löschen */
    for (int xs = 0; xs < size; xs++) {
        if ((xs >= a0 && xs < a1) || (xs >= b0 && xs < b1)) continue;
        clear_line(out, size, xs, 0, size - 1, vertical);
    }
}
