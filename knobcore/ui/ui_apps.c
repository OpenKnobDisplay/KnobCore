/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_apps.c – mehrere Apps auf einem Gerät (ui_apps.h), bedient wie eine Smartwatch.
 *
 * Der Umschalter ist selbst ein Modul (ui_module.h): Der Rahmen (ui_app.c) treibt ihn an wie eine einzelne
 * App, er reicht Takt und Eingaben an die App vorn weiter. Jede App hat einen eigenen Behälter über die
 * ganze Fläche; nur der vordere ist sichtbar. Darüber liegen die App-Auswahl und das Menü der Gehäusetaste.
 *
 * Eigene Ansichten (App-Auswahl, App „Einstellungen“) bekommen die Berührungen über eine eigene
 * Touch-Fläche auf lv_layer_top. Apps mit eigener Touch-Fläche (SoKnob: ui_nav.c) blenden ihre beim
 * Zurücktreten aus (ui_module_t.show).
 */
#include "ui_apps.h"
#include "ui_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* App-Auswahl: Symbole gleichmäßig auf einem Ring, die erste auf 12 Uhr (zwei Apps: 12 und 6 Uhr) */
#define ICON_D      108  /* Durchmesser der Symbole */
#define RING_R      (UI_R - 20 - ICON_D / 2) /* Abstand der Symbolmitten vom Mittelpunkt */
#define ICON_DIM    0.82f /* nicht gewählte Symbole: kleiner … */
#define ICON_FADE   0.55f /* … und blasser */
#define MARK_W      4    /* Ring um das gewählte Symbol */
#define FADE_MS     UI_DUR_MEDIUM
#define TAP_MAX     16   /* wie ui_nav.c: bis hierhin zählt die Bewegung als Tippen */
#define SWIPE_MIN   50
#define HOLD_MS     3000 /* langes Halten: Standby (wie in den Apps) */
#define SETTINGS_ID 900  /* Kennungen der App-Einträge in den Einstellungen: SETTINGS_ID + Index */

static const ui_module_t *s_apps[UI_APPS_MAX + 1]; /* + App „Einstellungen“ */
static int s_n;
static lv_obj_t *s_box[UI_APPS_MAX + 1]; /* Behälter je App */
static int s_front = -1;                 /* App vorn (-1: noch keine geöffnet) */
static bool s_running;

/* App-Auswahl */
static lv_obj_t *s_pick, *s_icons[UI_APPS_MAX + 1], *s_name, *s_mark;
static bool s_pick_open;
static int s_sel;
static float s_grow[UI_APPS_MAX + 1]; /* 0 = klein, 1 = gewählt (gleitet) */
static float s_mark_a, s_mark_v;     /* Winkel der Markierung in Schritten (Index, gleitet zu s_sel) */

/* eigene Touch-Fläche (Auswahl und Einstellungen) */
static lv_obj_t *s_input;
static struct {
    bool down, moved, done;
    lv_point_t p0, last;
    uint32_t t0;
    int axis; /* 0 noch offen, 1 waagrecht, 2 senkrecht */
} s_touch;

/* ------------------------------------------------------------------ App „Einstellungen“ */

static lv_obj_t *s_set_box;
static ui_header_t s_set_header;
static scr_opts_owner_t s_set_prev; /* Besitzer der Wertelisten vor dem Öffnen (eine App) */
static int s_set_page = -1;         /* -1 Übersicht, sonst Index der App */
static bool s_set_shown;

#define MAX_SHOWN 48
static const char *const OPEN_L[] = {N_("Öffnen")};
static const int OPEN_V[] = {0};
static void open_app_settings(int i);
static const char *hint_open(void)
{
    return TR("Tippen öffnet");
}
#define TAP_FN(i) \
    static void tap_app_##i(void) { open_app_settings(i); }
TAP_FN(0)
TAP_FN(1)
TAP_FN(2)
TAP_FN(3)
TAP_FN(4)
TAP_FN(5)
TAP_FN(6)
TAP_FN(7)
static void (*const TAP_APP[UI_APPS_MAX])(void) = {tap_app_0, tap_app_1, tap_app_2, tap_app_3,
                                                    tap_app_4, tap_app_5, tap_app_6, tap_app_7};

/* Übersicht: zuerst je App mit eigenen Einstellungen ein Eintrag, dann die Geräte-Einstellungen */
static const ui_opt_t *set_root(int *n)
{
    static ui_opt_t shown[MAX_SHOWN];
    int k = 0;
    for (int i = 0; i < s_n && k < MAX_SHOWN; i++) {
        if (!s_apps[i]->settings || i >= UI_APPS_MAX) continue;
        shown[k++] = (ui_opt_t){.id = SETTINGS_ID + i, .label = s_apps[i]->name, .kind = OPT_ACTION, .step = 1,
                                .values = OPEN_V, .labels = OPEN_L, .n_values = 1, .tap = TAP_APP[i],
                                .hint = hint_open};
    }
    int n_dev;
    const ui_opt_t *dev = ui_device_opts(&n_dev, true);
    for (int i = 0; i < n_dev && k < MAX_SHOWN; i++) shown[k++] = dev[i];
    *n = k;
    return shown;
}

static const ui_opt_t *set_page(int *n, const char **title, const char **sub, char *key, size_t key_n)
{
    if (s_set_page >= 0) {
        *title = s_apps[s_set_page]->name;
        *sub = TR("‹ Einstellungen");
        snprintf(key, key_n, "apps:set:%s", s_apps[s_set_page]->name);
        return s_apps[s_set_page]->settings(n);
    }
    *title = TR("Einstellungen");
    *sub = NULL;
    snprintf(key, key_n, "apps:set");
    return set_root(n);
}

static void open_app_settings(int i)
{
    s_set_page = i;
    ui_haptic(2);
}

static void set_back(void)
{
    if (s_set_page < 0) return;
    s_set_page = -1;
    ui_editing = NULL;
    ui_haptic(1);
}

static void set_create(lv_obj_t *parent)
{
    s_set_box = parent;
    ui_header_create(&s_set_header, parent);
}

static void set_show(bool on)
{
    if (on == s_set_shown) return;
    s_set_shown = on;
    if (on) {
        scr_opts_owner_get(&s_set_prev);
        if (!s_set_prev.parent) scr_opts_create(s_set_box); /* keine App hat Wertelisten angelegt */
        scr_opts_owner_t mine = {.parent = s_set_box, .hide_others = NULL, .header = &s_set_header};
        scr_opts_owner_set(&mine);
        s_set_page = -1;
    } else {
        ui_editing = NULL;
        scr_opts_hide();
        if (s_set_prev.parent) scr_opts_owner_set(&s_set_prev);
    }
}

static void set_tick(uint32_t now, float dt, bool awake)
{
    if (!awake || !s_set_shown) return;
    int n;
    const char *title, *sub;
    char key[64];
    const ui_opt_t *opts = set_page(&n, &title, &sub, key, sizeof key);
    scr_opts_render(title, sub, key, opts, n, 0, 0, TR("Keine Einstellungen"), now, dt);
}

static void set_tap(int x, int y)
{
    (void)x;
    if (s_set_page >= 0 && y < 90) { /* Kopfzeile „‹ Einstellungen“ */
        set_back();
        return;
    }
    int n;
    const char *title, *sub;
    char key[64];
    const ui_opt_t *opts = set_page(&n, &title, &sub, key, sizeof key);
    scr_opts_tap(key, opts, n, y);
}

static void set_detent(int n_det, uint32_t dt_ms)
{
    (void)dt_ms;
    int n;
    const char *title, *sub;
    char key[64];
    const ui_opt_t *opts = set_page(&n, &title, &sub, key, sizeof key);
    scr_opts_turn(key, opts, n, n_det);
}

static void free_points(lv_event_t *e)
{
    lv_free(lv_event_get_user_data(e));
}

static lv_obj_t *disc(lv_obj_t *parent, int32_t c, int32_t r, lv_color_t col)
{
    lv_obj_t *o = ui_plain(parent);
    lv_obj_set_size(o, 2 * r, 2 * r);
    lv_obj_set_pos(o, c - r, c - r);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, col, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    return o;
}

/* Zahnrad im Stil der App-Symbole: helles Rad mit acht Zähnen und Nabe auf der dunklen Scheibe */
static void set_icon(lv_obj_t *parent, int32_t size)
{
    lv_obj_t *base = ui_apps_icon_base(parent, size);
    int32_t c = size / 2;
    float r = (float)size / 2;
    lv_color_t col = lv_color_hex(0xC9C9CF);
    lv_point_precise_t *pts = lv_malloc(sizeof(lv_point_precise_t) * 16);
    for (int i = 0; i < 8; i++) {
        float a = (float)i * 3.14159265f / 4 + 3.14159265f / 8;
        pts[2 * i] = (lv_point_precise_t){c + cosf(a) * r * 0.36f, c + sinf(a) * r * 0.36f};
        pts[2 * i + 1] = (lv_point_precise_t){c + cosf(a) * r * 0.60f, c + sinf(a) * r * 0.60f};
        lv_obj_t *t = lv_line_create(base);
        lv_line_set_points(t, &pts[2 * i], 2);
        lv_obj_set_style_line_width(t, (int32_t)lroundf(r * 0.20f), 0);
        lv_obj_set_style_line_color(t, col, 0);
        lv_obj_set_style_line_rounded(t, false, 0);
        if (i == 0) lv_obj_add_event_cb(t, free_points, LV_EVENT_DELETE, pts);
    }
    disc(base, c, (int32_t)lroundf(r * 0.46f), col);
    disc(base, c, (int32_t)lroundf(r * 0.19f), lv_color_hex(0x121215));
}

static const ui_module_t SETTINGS_APP = {
    .name = "Einstellungen", /* übersetzt in app_name() */
    .create = set_create,
    .tick = set_tick,
    .detent = set_detent,
    .tap = set_tap,
    .show = set_show,
    .icon = set_icon,
};

static bool is_settings(int i)
{
    return i >= 0 && s_apps[i] == &SETTINGS_APP;
}

static const char *app_name(int i)
{
    return is_settings(i) ? TR("Einstellungen") : s_apps[i]->name;
}

/* ------------------------------------------------------------------ App-Auswahl */

static lv_color_t hex(uint32_t c)
{
    return lv_color_make((uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c);
}

lv_obj_t *ui_apps_icon_base(lv_obj_t *parent, int32_t size)
{
    lv_obj_t *o = ui_plain(parent);
    lv_obj_set_size(o, size, size);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(0x121215), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(0x2A2A30), 0);
    lv_obj_set_style_border_width(o, size >= 80 ? 2 : 1, 0);
    lv_obj_set_style_border_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(o, false);
    return o;
}

/* Mittelpunkt des Symbols i: gleichmäßig auf dem Ring, i = 0 auf 12 Uhr, dann im Uhrzeigersinn */
static void icon_center(float i, int32_t *x, int32_t *y)
{
    float a = -1.5707963f + i * 6.2831853f / (float)s_n;
    *x = UI_R + (int32_t)lroundf(cosf(a) * RING_R);
    *y = UI_R + (int32_t)lroundf(sinf(a) * RING_R);
}

static void pick_create(lv_obj_t *parent)
{
    s_pick = ui_plain(parent);
    lv_obj_set_size(s_pick, UI_D, UI_D);
    lv_obj_set_style_bg_color(s_pick, UI_COL_BLACK, 0);
    lv_obj_set_style_bg_opa(s_pick, LV_OPA_COVER, 0);
    s_mark = ui_plain(s_pick); /* Ring um die gewählte App */
    lv_obj_set_size(s_mark, ICON_D + 4 * MARK_W, ICON_D + 4 * MARK_W);
    lv_obj_set_style_radius(s_mark, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_mark, MARK_W, 0);
    lv_obj_set_style_border_opa(s_mark, LV_OPA_COVER, 0);
    for (int i = 0; i < s_n; i++) {
        lv_obj_t *b = ui_plain(s_pick);
        lv_obj_set_size(b, ICON_D, ICON_D);
        lv_obj_set_scrollable(b, false);
        if (s_apps[i]->icon) {
            s_apps[i]->icon(b, ICON_D);
        } else { /* Initialen auf der dunklen Scheibe, in der Farbe der App */
            lv_obj_t *base = ui_apps_icon_base(b, ICON_D);
            lv_color_t c1, c2;
            ui_seed_colors(s_apps[i]->name, &c1, &c2);
            char ini[8];
            ui_initials(s_apps[i]->name, ini);
            lv_obj_t *l = ui_label(base, 40, UI_FONT_SEMIBOLD, s_apps[i]->color ? lv_color_hex(s_apps[i]->color) : c1);
            lv_label_set_text(l, ini);
            lv_obj_center(l);
        }
        lv_obj_set_style_transform_pivot_x(b, ICON_D / 2, 0);
        lv_obj_set_style_transform_pivot_y(b, ICON_D / 2, 0);
        int32_t x, y;
        icon_center((float)i, &x, &y);
        lv_obj_set_pos(b, x - ICON_D / 2, y - ICON_D / 2);
        s_icons[i] = b;
    }
    s_name = ui_label(s_pick, 22, UI_FONT_SEMIBOLD, UI_COL_WHITE);
    lv_obj_set_hidden(s_pick, true);
}

/* Größe, Helligkeit und Markierung aus den gleitenden Werten */
static void pick_layout(void)
{
    for (int i = 0; i < s_n; i++) {
        float g = s_grow[i];
        ui_style_num(s_icons[i], LV_STYLE_TRANSFORM_SCALE_X, (int32_t)lroundf(256 * (ICON_DIM + (1 - ICON_DIM) * g)), 0);
        ui_style_num(s_icons[i], LV_STYLE_TRANSFORM_SCALE_Y, (int32_t)lroundf(256 * (ICON_DIM + (1 - ICON_DIM) * g)), 0);
        ui_opa(s_icons[i], ICON_FADE + (1 - ICON_FADE) * g);
    }
    int32_t x, y;
    icon_center(s_mark_a, &x, &y);
    lv_obj_set_pos(s_mark, x - ICON_D / 2 - 2 * MARK_W, y - ICON_D / 2 - 2 * MARK_W);
    lv_color_t acc = ui_accent();
    if (!lv_color_eq(lv_obj_get_style_border_color(s_mark, 0), acc)) lv_obj_set_style_border_color(s_mark, acc, 0);
    ui_text(s_name, app_name(s_sel));
    /* Name nur im freien Innenraum, damit er die Symbole bei 3 und 9 Uhr nicht berührt; zu lang: Lauftext */
    ui_label_center(s_name, UI_R, UI_R - (RING_R - ICON_D / 2 - 2 * MARK_W - 6), true);
}

static void pick_tick(float dt)
{
    if (!s_pick_open && lv_obj_is_hidden(s_pick)) return;
    float k = dt * 12 > 1 ? 1 : dt * 12;
    for (int i = 0; i < s_n; i++) s_grow[i] += ((i == s_sel ? 1.0f : 0.0f) - s_grow[i]) * k;
    ui_spring_step(&s_mark_a, &s_mark_v, (float)s_sel, dt, 22.0f, 0.9f);
    pick_layout();
}

/* Auswahl wechseln; die Markierung nimmt den kürzeren Weg um den Ring */
static void pick_select(int v)
{
    v = ((v % s_n) + s_n) % s_n;
    if (v == s_sel) return;
    float d = (float)v - s_mark_a;
    while (d > s_n / 2.0f) d -= (float)s_n, s_mark_a += (float)s_n;
    while (d < -s_n / 2.0f) d += (float)s_n, s_mark_a -= (float)s_n;
    s_sel = v;
    ui_haptic(0);
}

static void pick_move(int n)
{
    pick_select(s_sel + n);
}

static void fade_cb(void *obj, int32_t v)
{
    lv_obj_set_style_opa(obj, (lv_opa_t)v, 0);
}

static void fade_done_cb(lv_anim_t *a)
{
    if (lv_obj_get_style_opa(a->var, 0) == 0) lv_obj_set_hidden(a->var, true);
    /* Auswahl ganz offen: die App dahinter ausblenden (spart Zeichnen) */
    if (s_pick_open && s_front >= 0) lv_obj_set_hidden(s_box[s_front], true);
}

static void fade(lv_obj_t *o, bool in)
{
    lv_anim_delete(o, fade_cb);
    if (in) lv_obj_set_hidden(o, false);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, o);
    lv_anim_set_exec_cb(&a, fade_cb);
    lv_anim_set_values(&a, lv_obj_get_style_opa(o, 0), in ? 255 : 0);
    lv_anim_set_duration(&a, FADE_MS);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_completed_cb(&a, fade_done_cb);
    lv_anim_start(&a);
}

static void update_input(void)
{
    bool mine = s_pick_open || is_settings(s_front);
    lv_obj_set_hidden(s_input, !mine);
}

static void pick_open(void)
{
    if (s_pick_open) return;
    s_pick_open = true;
    if (s_front >= 0) {
        s_sel = s_front;
        if (s_apps[s_front]->show) s_apps[s_front]->show(false);
    }
    s_mark_a = (float)s_sel;
    s_mark_v = 0;
    for (int i = 0; i < s_n; i++) s_grow[i] = i == s_sel ? 1.0f : 0.0f;
    pick_layout();
    if (s_front < 0) { /* beim Start: sofort, ohne Überblenden */
        lv_obj_set_style_opa(s_pick, 255, 0);
        lv_obj_set_hidden(s_pick, false);
    } else {
        fade(s_pick, true);
    }
    update_input();
}

static void app_open(int i)
{
    if (i < 0 || i >= s_n) return;
    if (s_front >= 0 && s_front != i) {
        if (!s_pick_open && s_apps[s_front]->show) s_apps[s_front]->show(false);
        lv_obj_set_hidden(s_box[s_front], true);
    }
    s_front = i;
    s_pick_open = false;
    lv_obj_set_hidden(s_box[i], false);
    if (s_apps[i]->show) s_apps[i]->show(true);
    fade(s_pick, false);
    update_input();
    ui_haptic(2);
}

/* Symbol unter dem Finger (oder -1); mit near: das Symbol, dessen Richtung dem Finger am nächsten ist */
static int pick_hit(int x, int y, bool near)
{
    float dx = (float)(x - UI_R), dy = (float)(y - UI_R);
    if (near) {
        if (dx * dx + dy * dy < 70.0f * 70.0f) return -1; /* zu nah an der Mitte: keine Richtung */
        float a = atan2f(dx, -dy); /* 0 auf 12 Uhr, im Uhrzeigersinn */
        if (a < 0) a += 6.2831853f;
        return (int)lroundf(a * (float)s_n / 6.2831853f) % s_n;
    }
    for (int i = 0; i < s_n; i++) {
        int32_t cx, cy;
        icon_center((float)i, &cx, &cy);
        float ex = (float)(x - cx), ey = (float)(y - cy), r = ICON_D / 2 + 12;
        if (ex * ex + ey * ey <= r * r) return i;
    }
    return -1;
}

/* Tippen auf ein Symbol öffnet diese App, auf die Mitte die gewählte */
static void pick_tap(int x, int y)
{
    int i = pick_hit(x, y, false);
    if (i >= 0) {
        s_sel = i;
        app_open(i);
        return;
    }
    float dx = (float)(x - UI_R), dy = (float)(y - UI_R), r = RING_R - ICON_D / 2;
    if (dx * dx + dy * dy <= r * r) app_open(s_sel);
}

/* ------------------------------------------------------------------ Touch der eigenen Ansichten */

static void own_tap(int x, int y)
{
    if (!ui_wake()) return; /* erste Berührung weckt nur */
    if (scr_wifi_showing()) {
        scr_wifi_tap(x, y);
        return;
    }
    if (scr_actions_open_now()) {
        scr_actions_tap(x, y);
        return;
    }
    if (s_pick_open) pick_tap(x, y);
    else if (is_settings(s_front)) set_tap(x, y);
}

static void on_release(void)
{
    if (!s_touch.down) return;
    s_touch.down = false;
    if (s_touch.done) return;
    int32_t dx = s_touch.last.x - s_touch.p0.x, dy = s_touch.last.y - s_touch.p0.y;
    if (!s_touch.moved) {
        own_tap(s_touch.p0.x, s_touch.p0.y);
        return;
    }
    if (!ui_wake()) return;
    if (s_pick_open) return; /* Finger am Ring entlang: Auswahl ist schon gesetzt */
    if (s_touch.axis == 1 && dx >= SWIPE_MIN && is_settings(s_front) && !s_pick_open) set_back(); /* nach rechts: zurück */
    (void)dy;
}

static void input_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    lv_point_t p = {0, 0};
    if (indev) lv_indev_get_point(indev, &p);
    if (code == LV_EVENT_PRESSED) {
        memset(&s_touch, 0, sizeof s_touch);
        s_touch.down = true;
        s_touch.p0 = s_touch.last = p;
        s_touch.t0 = lv_tick_get();
    } else if (code == LV_EVENT_PRESSING && s_touch.down && !s_touch.done) {
        s_touch.last = p;
        int32_t dx = p.x - s_touch.p0.x, dy = p.y - s_touch.p0.y;
        if (!s_touch.moved && dx * dx + dy * dy > TAP_MAX * TAP_MAX) {
            s_touch.moved = true;
            s_touch.axis = abs(dx) > abs(dy) ? 1 : 2;
            if (scr_actions_open_now()) { /* Wischen schließt nur das Menü */
                scr_actions_close();
                s_touch.done = true;
                return;
            }
            if (ui_sleeping()) return;
        }
        if (s_touch.moved && s_pick_open && !ui_sleeping()) { /* Finger am Ring entlang wählt */
            int v = pick_hit(p.x, p.y, true);
            if (v >= 0) pick_select(v);
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        on_release();
    }
}

/* Halten ohne Bewegung: Standby (aus dem Takt geprüft) */
static void check_hold(uint32_t now)
{
    if (!s_touch.down || s_touch.moved || s_touch.done) return;
    if (lv_tick_diff(now, s_touch.t0) >= HOLD_MS) {
        s_touch.done = true;
        ui_standby_enter(true);
    }
}

/* ------------------------------------------------------------------ Modul */

static void sw_register_settings(void)
{
    for (int i = 0; i < s_n; i++)
        if (s_apps[i]->register_settings) s_apps[i]->register_settings();
}

static void sw_init(void)
{
    for (int i = 0; i < s_n; i++)
        if (s_apps[i]->init) s_apps[i]->init();
}

static void sw_create(lv_obj_t *parent)
{
    for (int i = 0; i < s_n; i++) {
        s_box[i] = ui_plain(parent);
        lv_obj_set_size(s_box[i], UI_D, UI_D);
        lv_obj_set_scrollable(s_box[i], false);
        if (s_apps[i]->create) s_apps[i]->create(s_box[i]);
        lv_obj_set_hidden(s_box[i], true);
    }
    pick_create(parent);
    scr_actions_set_parent(parent); /* Menü der Gehäusetaste über allen Apps */
    s_input = ui_plain(lv_layer_top());
    lv_obj_set_size(s_input, UI_D, UI_D);
    lv_obj_set_clickable(s_input, true);
    lv_obj_add_event_cb(s_input, input_cb, LV_EVENT_ALL, NULL);
}

static void sw_create_top(lv_obj_t *parent)
{
    (void)parent;
    for (int i = 0; i < s_n; i++) {
        if (s_apps[i]->create_top) s_apps[i]->create_top(s_box[i]); /* bleibt im Behälter der App */
        if (s_apps[i]->show) s_apps[i]->show(false); /* alle zurück, vorn ist die Auswahl */
    }
    pick_open();
}

static void sw_poll(uint32_t now, float dt)
{
    for (int i = 0; i < s_n; i++)
        if (s_apps[i]->poll) s_apps[i]->poll(now, dt);
}

static void sw_tick(uint32_t now, float dt, bool awake)
{
    bool own = s_pick_open || is_settings(s_front);
    for (int i = 0; i < s_n; i++) {
        if (s_apps[i]->tick) s_apps[i]->tick(now, dt, awake && !s_pick_open && i == s_front);
    }
    if (!awake) return;
    pick_tick(dt);
    check_hold(now);
    scr_actions_tick(now);
    if (own) { /* sonst macht das die App vorn (ui_nav.c) */
        ui_lists_step(dt);
        ui_vis_commit();
    }
}

static bool front_app(void)
{
    return !s_pick_open && s_front >= 0;
}

static void sw_detent(int n, uint32_t dt_ms)
{
    if (scr_actions_open_now() && !(front_app() && !is_settings(s_front))) {
        scr_actions_turn(n);
    } else if (s_pick_open) {
        pick_move(n);
    } else if (s_front >= 0 && s_apps[s_front]->detent) {
        s_apps[s_front]->detent(n, dt_ms);
    }
}

static void sw_key(int key)
{
    if (s_pick_open) {
        if (!ui_wake()) return;
        if (key == UI_KEY_UP || key == UI_KEY_LEFT) pick_move(-1);
        else if (key == UI_KEY_DOWN || key == UI_KEY_RIGHT) pick_move(1);
        else if (key == UI_KEY_ENTER) app_open(s_sel);
        return;
    }
    if (is_settings(s_front)) {
        if (!ui_wake()) return;
        if (key == UI_KEY_BACK || key == UI_KEY_RIGHT) set_back();
        else if (key == UI_KEY_ENTER) set_tap(UI_R, UI_R);
        return;
    }
    if (s_front >= 0 && s_apps[s_front]->key) s_apps[s_front]->key(key);
}

static void sw_tap(int x, int y)
{
    if (s_pick_open || is_settings(s_front)) own_tap(x, y);
    else if (s_front >= 0 && s_apps[s_front]->tap) s_apps[s_front]->tap(x, y);
}

static void sw_long_press(int x, int y)
{
    if (front_app() && s_apps[s_front]->long_press) s_apps[s_front]->long_press(x, y);
}

static void sw_sleep(void)
{
    for (int i = 0; i < s_n; i++)
        if (s_apps[i]->sleep) s_apps[i]->sleep();
}

static void sw_wake(void)
{
    for (int i = 0; i < s_n; i++)
        if (s_apps[i]->wake) s_apps[i]->wake();
}

static void sw_home(bool silently)
{
    /* Einschlafen: Auswahl schließen, nach dem Wecken ist die zuletzt genutzte App vorn (wie watchOS) */
    if (silently && s_pick_open && s_front >= 0) {
        lv_anim_delete(s_pick, fade_cb);
        lv_obj_set_hidden(s_pick, true);
        lv_obj_set_style_opa(s_pick, 0, 0);
        s_pick_open = false;
        lv_obj_set_hidden(s_box[s_front], false);
        if (s_apps[s_front]->show) s_apps[s_front]->show(true);
        update_input();
    }
    if (front_app()) {
        if (is_settings(s_front)) {
            if (!ui_editing) s_set_page = -1;
        } else if (s_apps[s_front]->home) {
            s_apps[s_front]->home(silently);
        }
    }
}

static bool sw_at_home(void)
{
    if (!front_app()) return true;
    return !s_apps[s_front]->at_home || s_apps[s_front]->at_home();
}

static bool sw_online(void)
{
    for (int i = 0; i < s_n; i++)
        if (s_apps[i]->online && s_apps[i]->online()) return true;
    return false;
}

static bool sw_busy(void)
{
    for (int i = 0; i < s_n; i++)
        if (s_apps[i]->busy && s_apps[i]->busy()) return true;
    return false;
}

static bool sw_accent_hint(lv_color_t *out)
{
    int i = s_front >= 0 ? s_front : 0;
    return s_n && s_apps[i]->accent_hint && s_apps[i]->accent_hint(out);
}

static void sw_accent_changed(lv_color_t c)
{
    for (int i = 0; i < s_n; i++)
        if (s_apps[i]->accent_changed) s_apps[i]->accent_changed(c);
}

/* Gehäusetaste wie bei watchOS: App → Auswahl, Auswahl → Uhr (Rahmen), Uhr → Auswahl */
static bool sw_button(int ev)
{
    if (ev != UI_BTN_CLICK) return false; /* Halten: Menü des Rahmens */
    if (ui_sleeping()) {
        ui_wake();
        if (ui_sleeping()) ui_wake(); /* aus „Display aus“ nicht erst zur Uhr */
        ui_haptic(1);
        pick_open();
        return true;
    }
    if (s_pick_open) return false; /* Rahmen: Standby mit Uhr */
    ui_haptic(1);
    pick_open();
    return true;
}

static const ui_module_t SWITCHER = {
    .name = "Apps",
    .register_settings = sw_register_settings,
    .init = sw_init,
    .create = sw_create,
    .create_top = sw_create_top,
    .poll = sw_poll,
    .tick = sw_tick,
    .detent = sw_detent,
    .key = sw_key,
    .tap = sw_tap,
    .long_press = sw_long_press,
    .sleep = sw_sleep,
    .wake = sw_wake,
    .home = sw_home,
    .at_home = sw_at_home,
    .online = sw_online,
    .busy = sw_busy,
    .accent_hint = sw_accent_hint,
    .accent_changed = sw_accent_changed,
    .button = sw_button,
};

const ui_module_t *ui_apps_module(const ui_module_t *const *apps, int n)
{
    s_n = 0;
    for (int i = 0; i < n && s_n < UI_APPS_MAX; i++) s_apps[s_n++] = apps[i];
    s_apps[s_n++] = &SETTINGS_APP;
    s_running = true;
    return &SWITCHER;
}

bool ui_apps_running(void)
{
    return s_running;
}
