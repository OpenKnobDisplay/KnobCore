/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_theme.h – Farben, Maße, Zeiten und Schriften von SoKnob.
 *
 * Entspricht ui_kit.py und screens/common.py im Python-Emulator. Werte von dort übernehmen,
 * nicht neu schätzen: So sehen Emulator und Gerät gleich aus.
 */
#pragma once

#include "lvgl.h"

/* Bild aus dem Bild-Cache von LVGL werfen, wenn sich seine Pixel geändert haben. Im LVGL-Stand des
 * Simulators steht die Funktion in lv_image_decoder.h, im Release 9.6.0 (Gerät) nur im internen
 * Header lv_image_cache.h. Eine zweite, gleiche Deklaration ist in C erlaubt. */
void lv_image_cache_drop(const void *src);

/* ------------------------------------------------------------------ Geometrie (ui_kit.py) */
#define UI_D 466          /* Displaydurchmesser in Pixeln */
#define UI_R (UI_D / 2)   /* Radius / Mittelpunkt */

/* ------------------------------------------------------------------ Farben (ui_kit.py) */
#define UI_COL_BG          lv_color_make(8, 8, 10)
#define UI_COL_PANEL       lv_color_make(11, 11, 13)
#define UI_COL_WHITE       lv_color_make(245, 245, 247)
#define UI_COL_LIGHT       lv_color_make(212, 212, 216)
#define UI_COL_GREY        lv_color_make(150, 150, 156)
/* Lichthof hinter Titel und Interpret der Coveransicht ohne Steuerung (beide Designs, ui_cover.c):
 * nur auf hellen Covern, so stark, dass die Fläche unter dem Text höchstens UI_HALO_MAX_LUMA hell ist */
#define UI_HALO_MAX_LUMA 0.36f
#define UI_HALO_CY       225   /* Mitte zwischen Titel (203) und Interpret (247) */
#define UI_HALO_RX       330   /* Halbachsen der Ellipse (Gauß, breiter als der Kreis: wirkt wie ein Schattenband) */
#define UI_HALO_RY       105
#define UI_HALO_TINT_LUMA 0.22f /* der Lichthof tönt in die Akzentfarbe, abgedunkelt auf diese Helligkeit */
#define UI_COL_GLASS_SUB   lv_color_make(190, 190, 196) /* Nebentext im Glas-Design (über wechselnden Covern) */
#define UI_COL_DIM         lv_color_make(92, 92, 98)
#define UI_COL_TRACK       lv_color_make(58, 58, 64)
/* Bedienung: so viele Pixel neben einer Trefferfläche zählen noch als Treffer (Fingerbreite ≈ 9 mm
 * ≈ 95 px bei 266 ppi) */
#define UI_TOUCH_SLACK 14
#define UI_COL_PROGRESS    lv_color_make(64, 64, 70) /* Spur von Fortschrittsring und -balken (gleich) */
/* Akzentfarbe aus der Einstellung „Akzentfarbe“ (Grün, Blau …; bei „Aus Cover“ Grün für Bedienelemente
 * und Cover ohne kräftige Farbe). Die Farbe des Covers selbst gleitet über ui.accent. */
#define UI_COL_ACCENT      ui_col_accent()
#define UI_COL_ACCENT_DARK ui_col_accent_dark()
lv_color_t ui_col_accent(void);
lv_color_t ui_col_accent_dark(void); /* gedämpft, z. B. als Fläche hinter Text */
#define UI_COL_BLACK       lv_color_make(0, 0, 0)

/* ------------------------------------------------------------------ Bewegung (screens/common.py)
 * Drei Dauern, zwei Kurven, eine Feder. Auf dem Gerät: lv_anim mit lv_anim_path_ease_out /
 * lv_anim_path_ease_in_out. Angaben in Millisekunden. */
#define UI_DUR_SHORT   140
#define UI_DUR_MEDIUM  340
#define UI_DUR_LONG    550
#define UI_OVERLAY_MS  5000  /* Steuerung blendet nach dieser Zeit wieder aus */
#define UI_HUD_MS      1600  /* Lautstärkeanzeige nach dem letzten Drehen */
#define UI_VOLUME_HOLD_MS 2000

/* ------------------------------------------------------------------ Schriften
 * Inter (SIL Open Font License) in vier Gewichten, wie im Emulator. */
typedef enum {
    UI_FONT_LIGHT,
    UI_FONT_REGULAR,
    UI_FONT_SEMIBOLD,
    UI_FONT_BOLD,
    UI_FONT_WEIGHT_COUNT
} ui_font_weight_t;

/** Lädt die Schriftdateien aus einem Ordner (Simulator). */
bool ui_fonts_init(const char *font_dir);

/** Schrift aus dem Speicher (Gerät: in die Firmware eingebettet). Die Daten müssen bestehen bleiben. */
bool ui_fonts_add(ui_font_weight_t weight, const void *data, size_t size);

/* Textgröße: Das Display misst nur rund 45 mm, die Größen aus dem Emulator wirken dort zu klein.
 * Fließtext (unter UI_TEXT_SCALE_MAX px) wird um diesen Faktor vergrößert, große Ziffern (Uhr,
 * Lautstärke) bleiben, wie sie sind. */
#define UI_TEXT_SCALE     1.2f
#define UI_TEXT_SCALE_MAX 30

/** Schrift in Pixelgröße und Gewicht (wie font(size, weight) in ui_kit.py), Fließtext mit
 *  UI_TEXT_SCALE vergrößert. Wird zwischengespeichert. */
const lv_font_t *ui_font(int size, ui_font_weight_t weight);

/** Nutzbare Breite einer Textzeile in Höhe y auf dem runden Display (chord_width in ui_kit.py). */
int32_t ui_chord_width(int32_t y, int32_t margin);
