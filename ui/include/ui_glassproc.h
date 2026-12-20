/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_glassproc.h – Glasflächen berechnen (ui_glass.py im Emulator), ohne LVGL und testbar am PC.
 *
 * Eine Glasfläche ist ein abgerundetes Rechteck, das den Hintergrund („frost“ bzw. in der
 * Coveransicht das fast scharfe Cover) zeigt. Sie wird wie ein echter Glaskörper gerechnet: flache
 * Mitte, gewölbte Kante, die den Hintergrund bricht (mit leichtem Farbsaum) und die Umgebung
 * spiegelt, dazu eine scharfe Glanzkante zur Lichtquelle; auf Wunsch weicher Schatten darunter.
 *
 * Gerechnet wird nur, wenn sich der Hintergrund ändert (einmal pro Titel) oder eine Fläche neu
 * entsteht. Pro Bild zeigt die Oberfläche nur noch fertige Pixel an.
 *
 * Alle Bilder RGB888 ohne Auffüllung; der Hintergrund hat Displaygröße (Koordinaten wie auf dem Display).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* ============================================================== Stellschrauben (wie ui_glass.py) */
#define UI_GLASS_CLEAR_BLUR      2.5f  /* Coveransicht: Unschärfe des Covers im Glas (σ in Pixeln) */
#define UI_GLASS_CLEAR_SAT       1.15f /* Coveransicht: Sättigung im Glas */
#define UI_GLASS_FROST_SCALE     4     /* Frost auf 1/4 Größe weichzeichnen (schnell, weicher) */
/* Kantenlänge des gespeicherten Frosts: Er bleibt klein (weich genug, beim Abtasten bilinear
 * vergrößert) – 41 KB statt 651 KB je Cover */
#define UI_GLASS_FROST_SIZE(size) ((size) / UI_GLASS_FROST_SCALE)
#define UI_GLASS_FROST_BLUR      3.0f  /* Menüs: Unschärfe auf der verkleinerten Fläche */
#define UI_GLASS_FROST_SAT       1.3f  /* Menüs: Sättigung des Frosts */
#define UI_GLASS_BACKDROP        0.34f /* Helligkeit des Menühintergrunds */
#define UI_GLASS_MAX_LUMA        0.5f  /* Glasfläche nie heller als das (weißer Text bleibt lesbar) */
/* Lesbarkeit auf hellen Covern: Helligkeit hell gewichtet gemessen (ui_img_luma_bright), dann höchstens so
 * hell. Dunkle Cover ändern sich nicht (dort greift die feste Abdunkelung). */
#define UI_GLASS_BACKDROP_MAX_LUMA 0.2f  /* Menühintergrund (grauer Text darauf) */
#define UI_GLASS_CARD_MAX_LUMA     0.3f  /* Infokarte der Coveransicht (kleine, auch graue Schrift) */
#define UI_GLASS_CTL_MAX_LUMA      0.45f /* Cover hinter der Steuerung (Raumname oben) */
/* Glaskörper statt Milchglas: flache Mitte, runde Kante. Die Wölbung bricht und spiegelt echten
 * Bildinhalt; es gibt keinen weißen Schleier und keinen weichen Lichtfleck mehr (wirkten milchig). */
#define UI_GLASS_LENS            0.16f /* Stärke der Brechung (Anteil der kürzeren Seite) */
#define UI_GLASS_LENS_BAND       0.26f /* Breite der gewölbten Kante */
#define UI_GLASS_REFRACT         3.0f  /* Faktor auf die Brechung ganz außen */
#define UI_GLASS_DISPERSION_K    0.12f /* Farbsaum: Rot 12 % stärker, Blau 12 % schwächer gebrochen */
#define UI_GLASS_REFLECT         0.75f /* Spiegelung der Umgebung an der Kante (Fresnel), 0 = aus */
#define UI_GLASS_BEVEL_LIGHT     0.5f  /* Kante zur Lichtquelle aufhellen */
#define UI_GLASS_INNER_SHADE     1.0f  /* Kante gegenüber abdunkeln (Tiefe) */
#define UI_GLASS_EDGE_LINE       1.4f  /* Glanzkante */
#define UI_GLASS_SPEC_WIDTH      1.8f  /* Breite der Glanzkante (Pixel) – klein = scharf */
#define UI_GLASS_SPEC_POWER      2.2f  /* wie eng die Glanzkante auf die Lichtseite gebündelt ist */
#define UI_GLASS_EDGE_COLOR_SAT  1.8f  /* Sättigung der Spiegelung */
#define UI_GLASS_EDGE_COLOR_BRT  1.6f  /* Helligkeit der Spiegelung */
#define UI_GLASS_LIGHT_DEG       -115.0f /* Lichtrichtung (−90 = oben); fest, das Gerät hat keine Maus */
#define UI_GLASS_SHADOW_A        60    /* Schatten: Deckkraft 0…255 */
#define UI_GLASS_SHADOW_DY       7     /* Schatten: Versatz nach unten */
#define UI_GLASS_SHADOW_BLUR     12    /* Schatten: Weichheit */

/* Abdunkelung und Tönung je Element */
#define UI_GLASS_DARK        0.14f
#define UI_GLASS_BUTTON_DARK 0.16f
#define UI_GLASS_BUTTON_TINT 0.42f
#define UI_GLASS_PLAY_DARK   0.16f
#define UI_GLASS_PLAY_TINT   0.16f
#define UI_GLASS_SKIP_DARK   0.3f
#define UI_GLASS_CARD_DARK   0.4f
#define UI_GLASS_VOLUME_DARK 0.35f
#define UI_GLASS_MENU_DARK   0.2f
#define UI_GLASS_MENU_TINT   0.25f
#define UI_GLASS_TOAST_DARK  0.55f
#define UI_GLASS_SEL_DARK    0.08f /* gewählte Karte in Einstellungen und Listen … */
#define UI_GLASS_SEL_TINT    0.2f /* … leicht in der Akzentfarbe getönt, hebt sich vom Hintergrund ab */
#define UI_GLASS_ROW_NEAR    0.55f  /* Einstellungen: Deckkraft der Nachbarzeilen direkt neben der Karte … */
#define UI_GLASS_ROW_FAR     0.3f  /* … und der weiter entfernten (rücken in den Hintergrund) */
#define UI_GLASS_ROW_SIZE    17    /* Schriftgröße einer Zeile, die gerade zur Karte gleitet … */
#define UI_GLASS_ROW_SIZE_FAR 15   /* … und der übrigen (in der Tiefe kleiner) */
#define UI_GLASS_ROW_BLUR    2     /* Unschärfe der übrigen Zeilen (Pixel, LVGL blur_radius) */

/* Einstellung „Glaseffekt“: Stufen Dezent, Normal, Kräftig. Normal = die Werte oben; die Stufen verschieben
 * nur diese Stellschrauben gemeinsam (keine zusätzliche Rechenzeit, Glas wird nur beim Wechsel neu gerechnet). */
typedef struct {
    float lens, refract, reflect, bevel; /* Brechung, Spiegelung und Aufhellung der Kante */
    float edge, spec_width, spec_power;  /* Glanzkante: Stärke, Breite, Bündelung */
    float sel_dark, sel_tint;            /* gewählte Karte (Einstellungen, Listen) */
    float row_near, row_far;             /* Deckkraft der Nachbarzeilen in den Einstellungen */
    int row_size_far, row_blur;          /* Schriftgröße und Unschärfe der Zeilen in der Tiefe */
} ui_glass_level_t;

#define UI_GLASS_LEVELS 3
/** Stufe setzen (0 Dezent, 1 Normal, 2 Kräftig) und lesen. */
void ui_glass_set_level(int level);
int ui_glass_level(void);
const ui_glass_level_t *ui_glass_lv(void);

typedef struct {
    float dark;      /* Grundabdunkelung 0…1 */
    uint8_t tint[3]; /* Tönungsfarbe */
    float tint_a;    /* 0 = keine Tönung */
    bool shadow;     /* weicher Schatten darunter (nur ui_glass_composite) */
    float max_luma;  /* höchstens so hell (0…1); 0 = UI_GLASS_MAX_LUMA */
    int level;       /* Stufe „Glaseffekt“ beim Setzen (Glas neu rechnen, wenn sie wechselt) */
} ui_glass_style_t;

/** Zusätzlicher Rand um eine Fläche, den der Schatten braucht (links/rechts/oben; unten + Versatz). */
#define UI_GLASS_PAD (2 * UI_GLASS_SHADOW_BLUR)

/**
 * Glasfläche (x0,y0)–(x1,y1) mit Eckradius direkt in dst zeichnen (dst und bg: dw × dh, RGB888).
 * bg ist, was durch das Glas zu sehen ist; dst darf derselbe Puffer sein wie bg nicht – bg bleibt unverändert.
 */
void ui_glass_composite(uint8_t *dst, const uint8_t *bg, int dw, int dh, int x0, int y0, int x1, int y1,
                        int radius, const ui_glass_style_t *st);

/**
 * Glasfläche als eigenes Bild mit Deckkraft (w × h, je Pixel B, G, R, A wie LVGL ARGB8888), ohne
 * Schatten – für Flächen, die über wechselndem Inhalt liegen (Hinweise, Knöpfe).
 */
void ui_glass_argb(uint8_t *out, const uint8_t *bg, int bg_div, int dw, int dh, int x0, int y0, int w, int h,
                   int radius, const ui_glass_style_t *st);

/**
 * Hintergründe aus einem Cover (RGB888 size × size, schon zugeschnitten) ableiten:
 * clear (fast scharf, für die Coveransicht, size × size), frost (weich, für Menüs,
 * UI_GLASS_FROST_SIZE(size)² – klein, beim Abtasten vergrößert).
 */
void ui_glass_make_clear(const uint8_t *cover, int size, uint8_t *clear);
void ui_glass_make_frost(const uint8_t *cover, int size, uint8_t *frost);

/** Ersatz-Frost ohne Cover: weicher Verlauf aus einer Farbe (gradient_frost im Emulator). */
void ui_glass_make_gradient(const uint8_t color[3], int size, uint8_t *frost);

/* Coveransicht im Glas-Design: Lage der Glasflächen (wie screens/playback.py, Displaygröße 466) */
#define UI_GLASS_CTL_SHADE 0.22f /* Cover hinter der Steuerung so weit abdunkeln */
#define UI_GLASS_PLAY_CY   172   /* Mitte der Transportknöpfe */
#define UI_GLASS_PLAY_R    44
#define UI_GLASS_SKIP_OFF  (UI_GLASS_PLAY_R + 62)
#define UI_GLASS_SKIP_R    31    /* 0,72 × PLAY_R */
#define UI_GLASS_CARD_X0   66    /* Infokarte: so klein, dass Ecken und Schatten im Kreis liegen */
#define UI_GLASS_CARD_Y0   236
#define UI_GLASS_CARD_Y1   396
#define UI_GLASS_CARD_R    36

/**
 * Hintergrund der Coveransicht mit Steuerung im Glas-Design: Cover abgedunkelt, darauf Play-,
 * Zurück-/Weiter-Knopf und Infokarte aus Glas (Durchsicht: clear). Alles size × size RGB888.
 */
void ui_glass_playback(const uint8_t *cover, const uint8_t *clear, int size, uint8_t *dst);
