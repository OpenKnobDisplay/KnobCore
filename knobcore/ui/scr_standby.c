/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * scr_standby.c – Standby-Uhr (screens/standby.py): schlanke analoge oder digitale Uhr auf Schwarz.
 *
 * Auf dem AMOLED leuchten nur die Pixel der Uhr; der Rest ist echtes Schwarz und braucht keinen
 * Strom. Neu gezeichnet wird nur einmal pro Minute (kein Sekundenzeiger). Damit nichts einbrennt,
 * wandert die Uhr dabei langsam: höchstens 1 Pixel je Minute auf Kreisen um die Mitte (bis SHIFT_MAX),
 * so dass man kein Springen sieht. Beim Wecken blendet sie über die App aus (FADE_MS).
 *
 * Im Akkubetrieb zeigen beide Uhren eine sparsame Fassung (apply_eco): Ein AMOLED braucht Strom je leuchtendem
 * Teilpixel, Blau am meisten, und Blau trägt zur Helligkeit fürs Auge am wenigsten bei. Deshalb warmes statt
 * neutrales Weiß mit gleicher Leuchtdichte, der Stundenzeiger als Kontur, keine Minutenpunkte und keine
 * führende Null. Größe und Helligkeit bleiben, damit die Uhr genauso gut lesbar ist.
 * Auf dem Gerät: Zeit aus der RTC (PCF85063) bzw. per SNTP, zwischen den Minuten Light-Sleep.
 */
#include "ui_core.h"

#include <math.h>
#include <stdio.h>
#include <time.h>

#define SHIFT_MAX 6
#define FADE_MS 320 /* Wecken: Uhr blendet aus, die App erscheint darunter */

static const char *const WEEKDAYS[] = {N_("So."), N_("Mo."), N_("Di."), N_("Mi."), N_("Do."), N_("Fr."), N_("Sa.")};
static const char *const MONTHS[] = {N_("Jan."), N_("Feb."), N_("März"), N_("Apr."), N_("Mai"), N_("Juni"),
                                     N_("Juli"), N_("Aug."), N_("Sep."), N_("Okt."), N_("Nov."), N_("Dez.")};
#define INK  lv_color_make(232, 232, 236)
#define SOFT lv_color_make(120, 120, 128)
/* gleiche Leuchtdichte wie INK und SOFT, etwa ein Drittel des Blauanteils (linear) */
#define ECO_INK  lv_color_make(255, 230, 140)
#define ECO_SOFT lv_color_make(131, 118, 72)
#define HOUR_W      7
#define ECO_HOUR_W  12 /* Kontur: breiter, innen schwarz, Rand 3 px */
#define ECO_HOUR_IN 6

static lv_obj_t *s_root, *s_face, *s_caption[2]; /* Vorschau in den Einstellungen */
static lv_obj_t *s_digits[5], *s_date;            /* digital */
static lv_obj_t *s_analog, *s_ticks[60], *s_hour, *s_hour_in, *s_min, *s_hub, *s_hub_hole, *s_day;
static lv_obj_t *s_batt; /* Ladestand in %, nur mit Akku; wandert mit der Uhr, neu einmal pro Minute */
static lv_point_precise_t s_hour_pts[2], s_min_pts[2];
static int s_view = -1, s_last_minute = -1;
static bool s_eco; /* sparsame Fassung (Akkubetrieb) */

/* Versatz je Minute: ein Kreis pro Stunde, der Radius wechselt stündlich um 1 (3 … SHIFT_MAX … 4).
 * Von Minute zu Minute ändert sich die Lage höchstens um 1 Pixel je Achse. */
static void pixel_shift(int minute_index, int32_t *dx, int32_t *dy)
{
    static const int R[] = {3, 4, 5, SHIFT_MAX, 5, 4};
    int k = minute_index % 60, h = (minute_index / 60) % 6;
    float a = (float)k / 60 * 2 * (float)M_PI;
    *dx = (int32_t)lroundf(R[h] * cosf(a));
    *dy = (int32_t)lroundf(R[h] * sinf(a));
}

static void fade_cb(void *obj, int32_t v) { lv_obj_set_style_opa(obj, (lv_opa_t)v, 0); }

static void fade_done(lv_anim_t *a)
{
    (void)a;
    lv_obj_set_hidden(s_root, true);
    lv_obj_set_style_opa(s_root, LV_OPA_COVER, 0);
}

static lv_obj_t *hand(lv_obj_t *parent, lv_point_precise_t *pts, int32_t width)
{
    lv_obj_t *l = lv_line_create(parent);
    lv_line_set_points_mutable(l, pts, 2);
    lv_obj_set_style_line_width(l, width, 0);
    lv_obj_set_style_line_color(l, INK, 0);
    lv_obj_set_style_line_rounded(l, true, 0);
    return l;
}

static lv_obj_t *circle(lv_obj_t *parent, int32_t r, lv_color_t c)
{
    lv_obj_t *o = ui_plain(parent);
    lv_obj_set_size(o, 2 * r, 2 * r);
    lv_obj_set_pos(o, UI_R - r, UI_R - r);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, c, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

void scr_standby_create(lv_obj_t *parent)
{
    s_root = ui_plain(parent);
    lv_obj_set_size(s_root, UI_D, UI_D);
    lv_obj_set_style_bg_color(s_root, UI_COL_BLACK, 0);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
    s_face = ui_plain(s_root);
    lv_obj_set_size(s_face, UI_D, UI_D);

    /* digital: Ziffern in festen Zellen, damit beim Wechsel nichts springt */
    for (int i = 0; i < 5; i++) {
        s_digits[i] = ui_label(s_face, 104, UI_FONT_LIGHT, i == 2 ? SOFT : INK);
        lv_label_set_long_mode(s_digits[i], LV_LABEL_LONG_MODE_CLIP);
    }
    s_date = ui_label(s_face, 19, UI_FONT_REGULAR, SOFT);
    ui_label_center(s_date, UI_R + 62, 42, false);
    s_batt = ui_label(s_face, 17, UI_FONT_REGULAR, SOFT);
    lv_obj_set_hidden(s_batt, true);

    /* analog: Minutenstriche, Zeiger, Nabe */
    s_analog = ui_plain(s_face);
    lv_obj_set_size(s_analog, UI_D, UI_D);
    for (int i = 0; i < 60; i++) {
        float a = (i * 6 - 90) * (float)M_PI / 180;
        if (i % 5 == 0) {
            lv_point_precise_t *pts = lv_malloc(2 * sizeof *pts);
            pts[0] = (lv_point_precise_t){UI_R + (UI_R - 58) * cosf(a), UI_R + (UI_R - 58) * sinf(a)};
            pts[1] = (lv_point_precise_t){UI_R + (UI_R - 40) * cosf(a), UI_R + (UI_R - 40) * sinf(a)};
            s_ticks[i] = lv_line_create(s_analog);
            lv_line_set_points(s_ticks[i], pts, 2); /* Punkte bleiben für die ganze Laufzeit */
            lv_obj_set_style_line_width(s_ticks[i], 3, 0);
            lv_obj_set_style_line_color(s_ticks[i], i % 15 == 0 ? INK : SOFT, 0);
        } else {
            s_ticks[i] = ui_plain(s_analog);
            lv_obj_set_size(s_ticks[i], 2, 2);
            lv_obj_set_style_radius(s_ticks[i], 1, 0);
            lv_obj_set_style_bg_color(s_ticks[i], lv_color_make(70, 70, 76), 0);
            lv_obj_set_style_bg_opa(s_ticks[i], LV_OPA_COVER, 0);
            lv_obj_set_pos(s_ticks[i], UI_R + (int32_t)lroundf((UI_R - 42) * cosf(a)) - 1,
                           UI_R + (int32_t)lroundf((UI_R - 42) * sinf(a)) - 1);
        }
    }
    s_day = ui_label(s_analog, 18, UI_FONT_REGULAR, SOFT);
    ui_label_center(s_day, UI_R + 92, 42, false);
    s_hour = hand(s_analog, s_hour_pts, HOUR_W);
    s_hour_in = hand(s_analog, s_hour_pts, ECO_HOUR_IN); /* schwarzer Kern, nur sparsam */
    lv_obj_set_style_line_color(s_hour_in, UI_COL_BLACK, 0);
    lv_obj_set_hidden(s_hour_in, true);
    s_min = hand(s_analog, s_min_pts, 4);
    s_hub = circle(s_analog, 7, INK);
    s_hub_hole = circle(s_analog, 3, UI_COL_BLACK);
    s_caption[0] = ui_label(s_root, 15, UI_FONT_SEMIBOLD, UI_COL_GREY);
    s_caption[1] = ui_label(s_root, 14, UI_FONT_REGULAR, lv_color_make(110, 110, 116));
    lv_obj_set_hidden(s_caption[0], true);
    lv_obj_set_hidden(s_caption[1], true);
    lv_obj_set_hidden(s_root, true);
}

void scr_standby_preview(const char *line)
{
    for (int i = 0; i < 2; i++) lv_obj_set_hidden(s_caption[i], line == NULL);
    if (!line) return;
    ui_text(s_caption[0], line);
    ui_label_center(s_caption[0], UI_D - 118, 40, false); /* über den Strichen bei 5 und 7 Uhr */
    ui_text(s_caption[1], TR("Vorschau · Tippen beendet"));
    ui_label_center(s_caption[1], UI_D - 96, 40, false);
}

static void set_hand(lv_obj_t *l, lv_point_precise_t *pts, float deg, float length)
{
    float a = (deg - 90) * (float)M_PI / 180;
    pts[0] = (lv_point_precise_t){UI_R - 18 * cosf(a), UI_R - 18 * sinf(a)};
    pts[1] = (lv_point_precise_t){UI_R + length * cosf(a), UI_R + length * sinf(a)};
    lv_line_set_points_mutable(l, pts, 2);
}

/* Zwischen normaler und sparsamer Fassung umschalten */
static void apply_eco(bool eco)
{
    if (eco == s_eco) return;
    s_eco = eco;
    const lv_color_t ink = eco ? ECO_INK : INK, soft = eco ? ECO_SOFT : SOFT;
    for (int i = 0; i < 5; i++) lv_obj_set_style_text_color(s_digits[i], i == 2 ? soft : ink, 0);
    lv_obj_set_style_text_color(s_date, soft, 0);
    lv_obj_set_style_text_color(s_batt, soft, 0);
    lv_obj_set_style_text_color(s_day, soft, 0);
    for (int i = 0; i < 60; i++) {
        if (i % 5 == 0) lv_obj_set_style_line_color(s_ticks[i], i % 15 == 0 ? ink : soft, 0);
        else lv_obj_set_hidden(s_ticks[i], eco);
    }
    lv_obj_set_style_line_color(s_hour, ink, 0);
    lv_obj_set_style_line_width(s_hour, eco ? ECO_HOUR_W : HOUR_W, 0);
    lv_obj_set_style_line_color(s_min, ink, 0);
    lv_obj_set_style_bg_color(s_hub, ink, 0);
}

static void draw(void)
{
    apply_eco(ui_on_battery());
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    s_last_minute = tm.tm_hour * 60 + tm.tm_min;
    int32_t dx, dy;
    pixel_shift(s_last_minute, &dx, &dy);
    lv_obj_set_pos(s_face, dx, dy);
    char buf[48];
    bool analog = s_view == STANDBY_ANALOG;
    bool valid = tm.tm_year >= 120; /* vor 2020: Uhr noch nicht gestellt (Gerät ohne Zeitabgleich) */
    lv_obj_set_hidden(s_analog, !analog);
    for (int i = 0; i < 5; i++) lv_obj_set_hidden(s_digits[i], analog);
    lv_obj_set_hidden(s_date, analog);
    /* Akku: digital unter dem Datum, analog über der Nabe (gegenüber dem Wochentag) */
    ui_battery_t b;
    bool batt = ui_battery_last(&b) && b.present;
    lv_obj_set_hidden(s_batt, !batt);
    if (batt) {
        if (b.charging) snprintf(buf, sizeof buf, TR("%d %% · lädt"), b.percent);
        else snprintf(buf, sizeof buf, "%d %%", b.percent);
        ui_text(s_batt, buf);
        ui_label_center(s_batt, analog ? UI_R - 104 : UI_R + 94, 42, false);
    }
    if (analog) {
        lv_obj_set_hidden(s_hour, !valid);
        lv_obj_set_hidden(s_hour_in, !valid || !s_eco);
        lv_obj_set_hidden(s_min, !valid);
        lv_obj_set_hidden(s_day, !valid);
        set_hand(s_hour, s_hour_pts, (float)(tm.tm_hour % 12) * 30 + tm.tm_min * 0.5f, 110);
        lv_line_set_points_mutable(s_hour_in, s_hour_pts, 2);
        set_hand(s_min, s_min_pts, (float)tm.tm_min * 6, 168);
        snprintf(buf, sizeof buf, TR("%s %d."), TR(WEEKDAYS[tm.tm_wday]), tm.tm_mday);
        lv_label_set_text(s_day, buf);
        return;
    }
    if (valid) snprintf(buf, sizeof buf, "%02d:%02d", tm.tm_hour, tm.tm_min);
    else snprintf(buf, sizeof buf, "--:--");
    /* feste Zellen: breiteste Ziffer bestimmt die Zellbreite, der Doppelpunkt ist schmaler */
    const lv_font_t *f = ui_font(104, UI_FONT_LIGHT);
    int32_t cell = 0;
    for (char c = '0'; c <= '9'; c++) {
        int32_t w = lv_font_get_glyph_width(f, (uint32_t)c, 0);
        if (w > cell) cell = w;
    }
    int32_t colon = lv_font_get_glyph_width(f, ':', 0) * 8 / 10, total = 4 * cell + colon, x = UI_R - total / 2;
    int32_t h = lv_font_get_line_height(f);
    const bool lead = s_eco && buf[0] == '0'; /* sparsam: „8:14“ statt „08:14“, mittig */
    if (lead) x -= cell / 2;
    lv_obj_set_hidden(s_digits[0], lead);
    for (int i = 0; i < 5; i++) {
        char s[2] = {buf[i], 0};
        int32_t w = i == 2 ? colon : cell;
        lv_label_set_text(s_digits[i], s);
        lv_obj_set_width(s_digits[i], w + 20);
        lv_obj_set_pos(s_digits[i], x - 10, UI_R - 8 - h / 2);
        x += w;
    }
    snprintf(buf, sizeof buf, TR("%s %d. %s"), TR(WEEKDAYS[tm.tm_wday]), tm.tm_mday, TR(MONTHS[tm.tm_mon]));
    lv_label_set_text(s_date, valid ? buf : "");
}

void scr_standby_show(int view, bool fade)
{
    if (view < 0 && fade && !lv_obj_is_hidden(s_root)) { /* Wecken: weich ausblenden */
        s_view = view;
        if (lv_anim_get(s_root, fade_cb)) return;
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, s_root);
        lv_anim_set_exec_cb(&a, fade_cb);
        lv_anim_set_values(&a, LV_OPA_COVER, LV_OPA_TRANSP);
        lv_anim_set_duration(&a, FADE_MS);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
        lv_anim_set_completed_cb(&a, fade_done);
        lv_anim_start(&a);
        return;
    }
    lv_anim_delete(s_root, fade_cb);
    lv_obj_set_style_opa(s_root, LV_OPA_COVER, 0);
    s_view = view;
    if (view < 0 || view == STANDBY_OFF) {
        lv_obj_set_hidden(s_face, true);
        lv_obj_set_hidden(s_root, view < 0);
        return;
    }
    lv_obj_set_hidden(s_root, false);
    lv_obj_set_hidden(s_face, false);
    lv_obj_move_foreground(s_root);
    draw();
}

bool scr_standby_tick(uint32_t now)
{
    (void)now;
    if (s_view != STANDBY_ANALOG && s_view != STANDBY_DIGITAL) return false;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    if (tm.tm_hour * 60 + tm.tm_min == s_last_minute && ui_on_battery() == s_eco) return false;
    draw(); /* einmal pro Minute und beim Wechsel zwischen USB und Akku */
    return true;
}

bool scr_standby_draw_to(lv_draw_buf_t *buf)
{
    return lv_snapshot_take_to_draw_buf(s_root, LV_COLOR_FORMAT_RGB565, buf) == LV_RESULT_OK;
}
