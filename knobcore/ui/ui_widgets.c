/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_widgets.c – wiederkehrende Bausteine der Menü-Screens (ui_kit.py im Emulator):
 * Kopfzeile mit Seitenpunkten, Pillenknopf, Vorschau-Kachel mit Platzhalter, Ladeanzeige.
 */
#include "ui_core.h"
#include "lvgl_private.h" /* Lauftext: aktueller Versatz des Labels */

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

lv_obj_t *ui_plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

lv_obj_t *ui_label(lv_obj_t *parent, int size, ui_font_weight_t w, lv_color_t c)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, ui_font(size, w), 0);
    lv_obj_set_style_text_color(l, c, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_clickable(l, false);
    return l;
}

/* ------------------------------------------------------------------ Lauftext mit weichen Rändern */

#define MARQUEE_FADE  18 /* weiche Ränder links/rechts (MARQUEE_FADE in ui_kit.py) */
#define MARQUEE_MASKS 32 /* so viele Maskengrößen höchstens (Breiten ergeben sich aus wenigen Zeilen) */

typedef struct {
    int32_t w, h;
    bool left;
    lv_image_dsc_t dsc;
} fade_mask_t;
static fade_mask_t s_masks[MARQUEE_MASKS];
static int s_n_masks;

/* A8-Maske: innen deckend, an den Rändern linear ausblendend; je Größe einmal gerechnet und behalten
 * (wird von Labels benutzt, daher nie freigegeben) */
static const lv_image_dsc_t *fade_mask(int32_t w, int32_t h, bool left)
{
    for (int i = 0; i < s_n_masks; i++) {
        if (s_masks[i].w == w && s_masks[i].h == h && s_masks[i].left == left) return &s_masks[i].dsc;
    }
    if (s_n_masks >= MARQUEE_MASKS || w < 4 || h < 1) return NULL;
    uint8_t *px = malloc((size_t)w * (size_t)h);
    if (!px) return NULL;
    int32_t fade = MARQUEE_FADE < w / 2 ? MARQUEE_FADE : w / 2;
    for (int32_t x = 0; x < w; x++) {
        int32_t a = 255;
        if (x >= w - fade) a = 255 * (w - x) / (fade + 1);
        if (left && x < fade && 255 * (x + 1) / (fade + 1) < a) a = 255 * (x + 1) / (fade + 1);
        for (int32_t y = 0; y < h; y++) px[y * w + x] = (uint8_t)a;
    }
    fade_mask_t *m = &s_masks[s_n_masks++];
    m->w = w, m->h = h, m->left = left;
    memset(&m->dsc, 0, sizeof m->dsc);
    m->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    m->dsc.header.cf = LV_COLOR_FORMAT_A8;
    m->dsc.header.w = (uint32_t)w;
    m->dsc.header.h = (uint32_t)h;
    m->dsc.header.stride = (uint32_t)w;
    m->dsc.data_size = (uint32_t)(w * h);
    m->dsc.data = px;
    return &m->dsc;
}

/* Ist t der Text des Labels? Im Modus „…“ (LV_LABEL_LONG_MODE_DOTS) überschreibt LVGL das Textende im
 * Puffer mit Punkten und merkt sich die ersetzten Bytes (dot, dot_begin). Ein schlichtes strcmp fand dann
 * in jedem Takt eine Änderung: Text neu setzen, neu vermessen, neu zeichnen – für jedes gekürzte Label. */
bool ui_label_text_is(lv_obj_t *l, const char *t)
{
    const lv_label_t *lb = (const lv_label_t *)l;
    const char *cur = lb->text;
    if (!cur) return false;
    if (lb->dot_begin == 0xFFFFFFFFu || lb->static_txt) return strcmp(cur, t) == 0; /* LV_LABEL_DOT_BEGIN_INV (nur in lv_label.c) */
    uint32_t n = lb->dot_begin;
    if (strncmp(cur, t, n) != 0) return false;
    for (uint32_t i = 0; i <= LV_LABEL_DOT_NUM; i++) { /* ersetzte Bytes */
        if (lb->dot[i] == '\0') return t[n + i] == '\0';
        if (t[n + i] != lb->dot[i]) return false;
    }
    return strcmp(cur + n + LV_LABEL_DOT_NUM + 1, t + n + LV_LABEL_DOT_NUM + 1) == 0; /* Rest unverändert */
}

/* Lauftext eingegrenzt: startet nach MARQUEE_START_MS, läuft eine Runde und steht dann MARQUEE_PAUSE_MS
 * am Anfang still (dabei wird nichts neu gezeichnet). Ohne Pause zeichnete das Gerät in Ruhe ~35-mal je
 * Sekunde neu (je ~7–12 ms; kostet Akku und Bildrate beim Cover-Laden). Im Emulator läuft er ohne Pause;
 * bewusst abweichend (18.12.). Eine feste Rundenzahl geht nicht: Am Ende wechselt die Randmaske, das
 * baut das Label neu und startet den Lauf von vorn. */
#define MARQUEE_START_MS 1500
#define MARQUEE_PAUSE_MS 6000

static const lv_anim_t *marquee_anim(void)
{
    static lv_anim_t a;
    static bool init;
    if (!init) {
        init = true;
        lv_anim_init(&a);
        lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
        lv_anim_set_repeat_delay(&a, MARQUEE_PAUSE_MS);
        a.act_time = -MARQUEE_START_MS; /* erste Runde verzögert (wie lv_anim_set_delay) */
    }
    return &a;
}

void ui_marquee_fade(lv_obj_t *l)
{
    const void *want = NULL;
    if (lv_label_get_long_mode(l) == LV_LABEL_LONG_MODE_SCROLL_CIRCULAR) {
        if (lv_obj_get_style_anim(l, 0) != marquee_anim()) lv_obj_set_style_anim(l, marquee_anim(), 0);
        const lv_font_t *f = lv_obj_get_style_text_font(l, 0);
        int32_t w = lv_obj_get_style_width(l, 0), h = lv_font_get_line_height(f);
        if (w > 0 && !LV_COORD_IS_SPEC(w)) {
            lv_point_t sz;
            lv_text_get_size(&sz, lv_label_get_text(l), f, lv_obj_get_style_text_letter_space(l, 0), 0, LV_COORD_MAX,
                             LV_TEXT_FLAG_NONE);
            /* nur wenn der Text wirklich läuft; links erst ausblenden, sobald er sich bewegt hat.
             * Danach links bleiben: Der Lauftext läuft endlos ohne Pause und springt am Ende jeder
             * Runde auf Versatz 0 zurück – nur nach offset.x entschieden, fiel die linke Ausblendung
             * dort für ein Bild weg (Flackern der Texte unter den Kacheln, einmal je Runde). */
            const void *cur = lv_obj_get_style_bitmap_mask_src(l, 0);
            bool left = ((lv_label_t *)l)->offset.x != 0 || (cur && cur == fade_mask(w, h, true));
            const lv_anim_t *run = lv_anim_get(l, NULL); /* die Laufanimation des Labels */
            if (run && run->act_time < 0) left = false; /* Pause: steht am Anfang (Versatz −Runde sieht gleich aus) */
            if (sz.x > w) want = fade_mask(w, h, left);
        }
    }
    if (lv_obj_get_style_bitmap_mask_src(l, 0) != want) lv_obj_set_style_bitmap_mask_src(l, want, 0);
}

void ui_label_center(lv_obj_t *l, int32_t cy, int32_t margin, bool scroll)
{
    const lv_font_t *f = lv_obj_get_style_text_font(l, 0);
    int32_t h = lv_font_get_line_height(f);
    int32_t top = cy - h / 2;
    int32_t w = ui_chord_width(top, margin), w2 = ui_chord_width(top + h, margin);
    if (w2 < w) w = w2;
    if (w < 20) w = 20;
    lv_label_long_mode_t mode = scroll ? LV_LABEL_LONG_MODE_SCROLL_CIRCULAR : LV_LABEL_LONG_MODE_DOTS;
    if (lv_label_get_long_mode(l) != mode) lv_label_set_long_mode(l, mode);
    lv_obj_set_size(l, w, h); /* genau eine Zeile: zu Langes wird gekürzt bzw. läuft durch */
    lv_obj_set_pos(l, UI_R - w / 2, top);
    ui_marquee_fade(l);
}

lv_color_t ui_mix(lv_color_t c, lv_color_t bg, float a)
{
    if (a < 0) a = 0;
    if (a > 1) a = 1;
    return lv_color_mix(c, bg, (uint8_t)(a * 255));
}

/* ------------------------------------------------------------------ Kopfzeile */

void ui_header_create(ui_header_t *h, lv_obj_t *parent)
{
    h->title = ui_label(parent, 19, UI_FONT_SEMIBOLD, UI_COL_LIGHT);
    h->subtitle = ui_label(parent, 15, UI_FONT_REGULAR, UI_COL_GREY);
    ui_label_center(h->title, 38 + h->dy, 14, false);
    ui_label_center(h->subtitle, 64 + h->dy, 40, false);
    for (int i = 0; i < 8; i++) {
        h->dots[i] = ui_plain(parent);
        lv_obj_set_size(h->dots[i], 7, 7);
        lv_obj_set_style_radius(h->dots[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(h->dots[i], LV_OPA_COVER, 0);
    }
}

void ui_header_set(ui_header_t *h, const char *title, const char *subtitle, int pages, int page)
{
    ui_text(h->title, title);
    ui_text(h->subtitle, subtitle ? subtitle : "");
    lv_obj_set_hidden(h->subtitle, !subtitle || !subtitle[0]);
    int32_t y = (subtitle && subtitle[0] ? 90 : 72) + h->dy;
    /* höchstens 8 Punkte: bei mehr Seiten ein Fenster, das der aktuellen Seite folgt */
    int n = pages > 8 ? 8 : pages, first = 0;
    if (pages > 8) {
        first = page - 3;
        if (first < 0) first = 0;
        if (first > pages - 8) first = pages - 8;
    }
    for (int i = 0; i < 8; i++) {
        bool on = pages >= 2 && i < n;
        lv_obj_set_hidden(h->dots[i], !on);
        if (!on) continue;
        int p = first + i;
        bool more = (i == 0 && first > 0) || (i == n - 1 && first + n < pages); /* dahinter liegen weitere */
        int32_t d = more ? 5 : 7;
        int32_t x = UI_R + (int32_t)((i - (n - 1) / 2.0f) * 16);
        lv_obj_set_size(h->dots[i], d, d);
        lv_obj_set_pos(h->dots[i], x - d / 2, y - d / 2);
        ui_bg(h->dots[i], p == page ? ui_accent() : lv_color_make(70, 70, 76));
    }
}

/* ------------------------------------------------------------------ Knopf */

/* Knopf: klassisch grüne Pille mit schwarzer Schrift, im Glas-Design eine mit der Akzentfarbe getönte
 * Glaspille mit weißer Schrift (_button in screens/design.py). Die Glasfläche liegt als Kind in der
 * Pille, damit sie mit ihr verschwindet. */
typedef struct {
    lv_obj_t *label;
    ui_glass_t glass;
} pill_t;

lv_obj_t *ui_pill_create(lv_obj_t *parent, int size, int32_t h)
{
    lv_obj_t *p = ui_plain(parent);
    lv_obj_set_height(p, h);
    lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(p, UI_COL_ACCENT, 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    pill_t *pd = lv_malloc_zeroed(sizeof *pd);
    LV_ASSERT_MALLOC(pd);
    ui_glass_create(&pd->glass, p); /* zuerst: liegt unter der Schrift */
    pd->label = ui_label(p, size, UI_FONT_SEMIBOLD, UI_COL_BLACK);
    lv_label_set_long_mode(pd->label, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_user_data(p, pd);
    return p;
}

void ui_pill_set(lv_obj_t *pill, const char *text, int32_t cx, int32_t cy)
{
    pill_t *pd = lv_obj_get_user_data(pill);
    lv_obj_t *l = pd->label;
    if (strcmp(lv_label_get_text(l), text) != 0) lv_label_set_text(l, text);
    lv_obj_set_width(l, LV_SIZE_CONTENT);
    lv_obj_update_layout(l);
    bool glass = ui_glass_on();
    int32_t h0 = lv_obj_get_style_height(pill, 0);
    int32_t w = lv_obj_get_width(l) + (glass ? 42 : 36), h = h0;
    lv_obj_set_width(pill, w);
    lv_obj_set_pos(pill, cx - w / 2, cy - h / 2);
    /* lv_obj_center setzt die Ausrichtung ohne Vergleich und löst so in jedem Takt Neuzeichnen aus */
    if (lv_obj_get_style_align(l, 0) != LV_ALIGN_CENTER) lv_obj_center(l);
    ui_color(l, glass ? UI_COL_WHITE : UI_COL_BLACK);
    lv_opa_t bg = glass ? LV_OPA_TRANSP : LV_OPA_COVER;
    if (lv_obj_get_style_bg_opa(pill, 0) != bg) lv_obj_set_style_bg_opa(pill, bg, 0);
    if (glass) {
        ui_glass_style_t st;
        ui_glass_style(&st, UI_GLASS_BUTTON_DARK, ui_accent_target(), UI_GLASS_BUTTON_TINT);
        pd->glass.ox = cx - w / 2;
        pd->glass.oy = cy - h / 2;
        ui_glass_place(&pd->glass, cx - w / 2, cy - h / 2, w, h, h / 2, &st, 1);
    } else {
        ui_bg(pill, UI_COL_ACCENT); /* folgt der Einstellung „Akzentfarbe“ */
        ui_glass_hide(&pd->glass);
    }
}

/* ------------------------------------------------------------------ Platzhalter und Kachel */

void ui_initials(const char *name, char out[8])
{
    /* erste Buchstaben der ersten zwei Wörter (bei einem Wort: die ersten zwei Buchstaben) */
    const char *w[2] = {NULL, NULL};
    int n = 0;
    for (const char *p = name; *p && n < 2; p++) {
        bool start = (p == name || p[-1] == ' ' || p[-1] == '-') && *p != ' ' && *p != '-';
        if (start) w[n++] = p;
    }
    if (!n) {
        snprintf(out, 8, "?");
        return;
    }
    /* UTF-8: ganze Zeichen kopieren */
    int o = 0;
    for (int k = 0; k < 2; k++) {
        const char *p = n == 2 ? w[k] : (k == 0 ? w[0] : NULL);
        if (k == 1 && n == 1) { /* zweiter Buchstabe des einzigen Worts */
            p = w[0] + 1;
            while ((*p & 0xC0) == 0x80) p++;
            if (!*p || *p == ' ') break;
        }
        int len = 1;
        if ((*p & 0xE0) == 0xC0) len = 2;
        else if ((*p & 0xF0) == 0xE0) len = 3;
        else if ((*p & 0xF8) == 0xF0) len = 4;
        if (o + len >= 8) break;
        if (len == 1) out[o++] = (char)toupper((unsigned char)*p);
        else if (len == 2 && (unsigned char)p[0] == 0xC3 && (unsigned char)p[1] >= 0xA0 && (unsigned char)p[1] <= 0xBE) {
            out[o++] = (char)0xC3; /* ä→Ä, ö→Ö, ü→Ü … */
            out[o++] = (char)(p[1] - 0x20);
        } else {
            memcpy(out + o, p, (size_t)len);
            o += len;
        }
    }
    out[o] = 0;
}

void ui_seed_colors(const char *seed, lv_color_t *c1, lv_color_t *c2)
{
    /* wie placeholder() im Emulator: Farbton aus den Zeichen, zwei Töne für einen Verlauf */
    unsigned h = 0;
    int i = 0;
    for (const unsigned char *p = (const unsigned char *)seed; *p; p++, i++) h += (unsigned)*p * (unsigned)(i + 1);
    h %= 360;
    *c1 = lv_color_hsv_to_rgb((uint16_t)h, 45, 45);
    *c2 = lv_color_hsv_to_rgb((uint16_t)((h + 40) % 360), 60, 22);
}

void ui_tile_create(ui_tile_t *t, lv_obj_t *parent)
{
    memset(t, 0, sizeof *t);
    t->box = ui_plain(parent);
    lv_obj_set_style_clip_corner(t->box, true, 0);
    lv_obj_set_style_bg_opa(t->box, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_grad_dir(t->box, LV_GRAD_DIR_VER, 0);
    t->initials = ui_label(t->box, 20, UI_FONT_SEMIBOLD, UI_COL_WHITE);
    lv_label_set_long_mode(t->initials, LV_LABEL_LONG_MODE_CLIP);
    t->img = lv_image_create(t->box);
    lv_image_set_inner_align(t->img, LV_IMAGE_ALIGN_STRETCH);
    lv_obj_set_clickable(t->img, false);
    lv_obj_set_hidden(t->img, true);
    lv_obj_set_style_image_recolor(t->img, UI_COL_BLACK, 0);
    lv_obj_move_foreground(t->initials); /* Initialen über dem Platzhalterbild */
}

static const lv_image_dsc_t *(*s_tile_image)(const char *url);
static const lv_image_dsc_t *(*s_tile_placeholder)(const char *seed);

void ui_tile_set_loader(const lv_image_dsc_t *(*image)(const char *url),
                        const lv_image_dsc_t *(*placeholder)(const char *seed))
{
    s_tile_image = image;
    s_tile_placeholder = placeholder;
}

void ui_tile_set(ui_tile_t *t, const char *url, const char *name)
{
    const lv_image_dsc_t *d = s_tile_image ? s_tile_image(url) : NULL;
    bool ph = false;
    if (!d && s_tile_placeholder) { /* kein Cover: Verlauf als vorgerechnetes Bild mit Raster (ohne Farbstufen) */
        d = s_tile_placeholder(name);
        ph = d != NULL;
    }
    if (d != t->src) {
        t->src = d;
        t->ph = ph;
        if (d) lv_image_set_src(t->img, d);
        /* Platzhalter nicht glätten: Beim Skalieren bliebe das Raster sonst nicht erhalten */
        lv_image_set_antialias(t->img, !ph);
        lv_obj_set_hidden(t->img, d == NULL);
        /* Hintergrundfarbe nur ohne Bild: sonst blitzt sie am Rand durch, wenn das verkleinerte Bild
         * um einen Pixel schmaler ausfällt als die Kachel */
        lv_obj_set_style_bg_opa(t->box, d ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    }
    bool cover = d && !ph;
    if (!cover && strncmp(t->seed, name, sizeof t->seed - 1) != 0) {
        snprintf(t->seed, sizeof t->seed, "%s", name);
        lv_color_t c1, c2;
        ui_seed_colors(name, &c1, &c2); /* Rückfall, falls kein Platzhalterbild frei ist */
        lv_obj_set_style_bg_color(t->box, c1, 0);
        lv_obj_set_style_bg_grad_color(t->box, c2, 0);
        char ini[8];
        ui_initials(name, ini);
        lv_label_set_text(t->initials, ini);
    }
    lv_obj_set_hidden(t->initials, cover);
}

void ui_tile_place(ui_tile_t *t, int32_t cx, int32_t cy, int32_t size, float dim, float opa)
{
    if (opa <= 0.02f) {
        lv_obj_set_hidden(t->box, true);
        return;
    }
    lv_obj_set_hidden(t->box, false);
    lv_obj_set_size(t->box, size, size);
    lv_obj_set_pos(t->box, cx - size / 2, cy - size / 2);
    int32_t radius = size / 9 > 6 ? size / 9 : 6;
    ui_style_num(t->box, LV_STYLE_RADIUS, radius, 0);
    lv_obj_set_size(t->img, size, size);
    /* Nachbarn abdunkeln: Bild schwarz einfärben, Platzhalter über seine Deckkraft */
    bool cover = t->src && !t->ph;
    lv_opa_t shade = cover ? (lv_opa_t)((1.0f - dim) * 255) : 0;
    ui_style_num(t->img, LV_STYLE_IMAGE_RECOLOR_OPA, shade, 0);
    ui_style_num(t->box, LV_STYLE_OPA, (lv_opa_t)(opa * 255 * (cover ? 1.0f : 0.4f + 0.6f * dim)), 0);
    /* Initialen in 8-px-Stufen: Die Kachelgröße ändert sich beim Blättern fließend; jede Größe wäre sonst
     * eine eigene Schrift und füllte den Schrift-Zwischenspeicher (danach fehlen anderen Texten die Schriften) */
    int font = (size * 34 / 100 + 4) / 8 * 8;
    ui_style_ptr(t->initials, LV_STYLE_TEXT_FONT, ui_font(font < 16 ? 16 : font, UI_FONT_SEMIBOLD), 0);
    ui_center(t->initials);
}

/* ------------------------------------------------------------------ Ladeanzeige */

/* Alle Ladeanzeigen teilen sich einen Stil: So folgt ihre Farbe der Einstellung „Akzentfarbe“, ohne dass
 * jede Seite sie selbst nachzieht. */
static lv_style_t s_spin_style;
static bool s_spin_ready;

void ui_spinner_color(lv_color_t c)
{
    if (!s_spin_ready) return; /* noch keine angelegt: Die erste nimmt die geltende Farbe */
    lv_style_set_arc_color(&s_spin_style, c);
    lv_obj_report_style_change(&s_spin_style);
}

lv_obj_t *ui_spinner_create(lv_obj_t *parent, int32_t cx, int32_t cy, int32_t r)
{
    if (!s_spin_ready) {
        lv_style_init(&s_spin_style);
        lv_style_set_arc_color(&s_spin_style, UI_COL_ACCENT);
        s_spin_ready = true;
    }
    lv_obj_t *s = lv_spinner_create(parent);
    lv_spinner_set_anim_params(s, 1200, 100);
    lv_obj_set_size(s, 2 * r, 2 * r);
    lv_obj_set_pos(s, cx - r, cy - r);
    lv_obj_set_style_arc_width(s, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(s, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s, 6, LV_PART_INDICATOR);
    lv_obj_add_style(s, &s_spin_style, LV_PART_INDICATOR);
    lv_obj_set_clickable(s, false);
    return s;
}

/* ------------------------------------------------------------------ Text auf einem Bogen */

typedef struct {
    int32_t radius;
    char text[96];
} arc_text_t;

static void arc_text_draw_cb(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_current_target(e);
    const arc_text_t *a = lv_event_get_user_data(e);
    const lv_font_t *font = lv_obj_get_style_text_font(o, 0);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t box;
    lv_obj_get_coords(o, &box);
    const float cx = (float)(box.x1 + box.x2 + 1) / 2, cy = (float)(box.y1 + box.y2 + 1) / 2, r = (float)a->radius;
    lv_draw_letter_dsc_t d;
    lv_draw_letter_dsc_init(&d);
    d.font = font;
    d.color = lv_obj_get_style_text_color(o, 0);
    d.opa = LV_OPA_MIX2(layer->opa, lv_obj_get_style_text_opa(o, 0));
    float w = 0;
    /* erst messen, dann zeichnen: mittig um den höchsten Punkt */
    for (int pass = 0; pass < 2; pass++) {
        float pos = -w / 2;
        uint32_t i = 0;
        while (a->text[i]) {
            uint32_t c = 0, next = 0;
            lv_text_encoded_letter_next_2(a->text, &c, &next, &i);
            const float cw = (float)lv_font_get_glyph_width(font, c, next);
            if (pass) {
                const float ang = (pos + cw / 2) / r; /* 0 = oben, im Uhrzeigersinn */
                const lv_point_t p = {(int32_t)lroundf(cx + sinf(ang) * r), (int32_t)lroundf(cy - cosf(ang) * r)};
                d.unicode = c;
                d.rotation = (int32_t)lroundf(ang * 1800 / (float)M_PI);
                lv_draw_letter(layer, &d, &p);
            }
            pos += cw;
        }
        if (!pass) w = pos;
    }
}

static void arc_text_free_cb(lv_event_t *e)
{
    lv_free(lv_event_get_user_data(e));
}

lv_obj_t *ui_arc_text_create(lv_obj_t *parent, int32_t radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    arc_text_t *a = lv_zalloc(sizeof *a);
    LV_ASSERT_MALLOC(a);
    a->radius = radius;
    lv_obj_set_user_data(o, a);
    lv_obj_add_event_cb(o, arc_text_draw_cb, LV_EVENT_DRAW_MAIN, a);
    lv_obj_add_event_cb(o, arc_text_free_cb, LV_EVENT_DELETE, a);
    return o;
}

void ui_arc_text_set(lv_obj_t *o, const char *text)
{
    arc_text_t *a = lv_obj_get_user_data(o);
    if (!strcmp(a->text, text)) return;
    snprintf(a->text, sizeof a->text, "%s", text);
    /* nicht mitten in einem Zeichen (UTF-8) enden */
    size_t n = strlen(a->text);
    if (n == sizeof a->text - 1) {
        while (n && ((unsigned char)a->text[n - 1] & 0xC0) == 0x80) n--;
        a->text[n ? n - 1 : 0] = 0;
    }
    lv_obj_invalidate(o);
}
