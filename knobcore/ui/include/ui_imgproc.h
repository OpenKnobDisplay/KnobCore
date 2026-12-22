/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_imgproc.h – Bildrechnung für Cover (ohne LVGL, testbar am PC).
 * Eingabe jeweils RGB888, Zeile für Zeile, ohne Auffüllung.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/** Mittiges Quadrat aus src auf size×size als RGB565 skalieren (Mittelwert über Flächen). */
void ui_img_fill_rgb565(const uint8_t *src, int w, int h, uint16_t *dst, int size);

/**
 * Wie ui_img_fill_rgb565, aber aus RGB565 (Pixel als uint16_t, Zeilenlänge stride Pixel, darf aufgefüllt
 * sein). Für den Hardware-Dekoder des Geräts: Er liefert RGB565 direkt, das halbiert den Speicherverkehr.
 */
void ui_img_fill_rgb565_from565(const uint16_t *src, int w, int h, int stride, uint16_t *dst, int size);

/**
 * Kräftigste prägende Farbe (vivid_color im Emulator): Farbtöne in 12 Fächer, gewichtet nach
 * Sättigung × Helligkeit; das stärkste Fach gewinnt, aufgehellt für dunklen Grund.
 * Liefert false bei grauen Bildern.
 */
bool ui_img_vivid_color(const uint8_t *src, int w, int h, uint8_t rgb[3]);

#include <stddef.h>

/** Wie ui_img_fill_rgb565, aber Ergebnis als RGB888 (size × size). */
void ui_img_fill_rgb888(const uint8_t *src, int w, int h, uint8_t *dst, int size);

/** Weichzeichnen an Ort und Stelle (drei Kastenfilter ≈ Gauß mit σ in Pixeln). Höchstens 2048 Pixel breit/hoch. */
void ui_img_blur(uint8_t *px, int w, int h, float sigma);

/** Sättigung (1 = unverändert, wie PIL ImageEnhance.Color) und Helligkeit (Faktor) für n Pixel. */
void ui_img_color(uint8_t *px, size_t n, float saturation, float brightness);

/** Bilinear skalieren (RGB888). */
void ui_img_resize(const uint8_t *src, int sw, int sh, uint8_t *dst, int dw, int dh);

/** RGB888 → RGB565, wahlweise mit feinem Raster gegen Farbstufen in weichen Verläufen. */
void ui_img_to_rgb565(const uint8_t *src, int w, int h, uint16_t *dst, bool dither);
/** RGB888 → RGB565 mit Fehlerverteilung (Floyd-Steinberg, Zeilen im Wechsel): glättet dunkle, weiche Verläufe
 *  deutlich besser als das Raster, kostet aber etwas mehr Rechenzeit (einmal beim Vorab-Rechnen). Braucht
 *  2 × (w + 2) × 3 int16 Hilfsspeicher; ohne Speicher fällt es auf das Raster zurück. */
void ui_img_to_rgb565_fine(const uint8_t *src, int w, int h, uint16_t *dst);
/** Kleines RGB888-Bild (weicher Verlauf, Frost) in einem Zug auf w × h vergrößern, Helligkeit anpassen und mit
 *  Fehlerverteilung nach RGB565 bringen. Ersetzt resize + color + to_rgb565_fine: kein großes Zwischenbild, ganze
 *  Zahlen statt Gleitkomma (auf dem Gerät mehrfach schneller) und feiner, weil nicht auf 8 Bit gerundet wird. */
void ui_img_upscale_rgb565_fine(const uint8_t *src, int sw, int sh, float brightness, uint16_t *dst, int w, int h);

/** Helligkeit eines RGB888-Bilds (0…1), hell gewichtet: Mittel aus Durchschnitt und 90-%-Wert, damit
 *  große helle Flächen nicht im Durchschnitt untergehen. Jedes step-te Pixel wird gezählt. */
float ui_img_luma_bright(const uint8_t *rgb, size_t n, int step);
/** Wie ui_img_luma_bright, aber nur im Rechteck [x0,x1)×[y0,y1) eines w breiten Bilds. */
float ui_img_luma_bright_rect(const uint8_t *rgb, int w, int x0, int y0, int x1, int y1, int step);

/** Weicher dunkler Lichthof (Ellipse um cx,cy mit Halbachsen rx,ry): in der Mitte bleibt der Anteil k
 *  (0…1) des Bilds, der Rest ist die Tönung tint (RGB; {0,0,0} = Schwarz); zum Rand flach auslaufend.
 *  k ≥ 1 = kein Lichthof. */
typedef struct {
    float cx, cy, rx, ry, k;
    uint8_t tint[3];
} ui_halo_t;

/** Wie ui_img_to_rgb565 (mit Raster), dabei den Lichthof einrechnen (halo darf NULL sein). */
void ui_img_to_rgb565_halo(const uint8_t *src, int w, int h, uint16_t *dst, const ui_halo_t *halo);

/** Senkrechter Verlauf top → bottom (RGB888) als RGB565 mit Bayer-Raster (w×h, Zeilenlänge w).
 *  Ersetzt LVGLs Verlauf, der in RGB565 bei dunklen Farben sichtbare Stufen zeigt. */
void ui_img_vgrad_rgb565(const uint8_t top[3], const uint8_t bottom[3], int w, int h, uint16_t *dst);
