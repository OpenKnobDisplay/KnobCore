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
/* Markierung: Jedes Symbol hat einen eigenen Lichtring, der beim Wechsel ein- bzw. ausblendet. Früher wanderte
 * ein Ring über den Kreis; bei 25–30 Bildern/s sah man ihn bei schnellem Drehen an mehreren Stellen zugleich. */
#define HALO_GAP    5    /* Lichtring: Abstand zum gewählten Symbol … */
#define HALO_W      3    /* … Breite … */
#define HALO_GLOW   5    /* … und weicher Schein außen (outline, kostet kaum mehr als der Ring) */
#define HALO_MS     170  /* Ein- und Ausblenden beim Wechsel */
/* Roulette: Schnelles Drehen wechselt trotzdem nur zur nächsten App; dabei läuft eine Kugel in der Rille am
 * Rand. Solange gedreht wird, folgt ihr Tempo dem Drehring; danach rollt sie mit gleichmäßiger Bremsung aus
 * und hält genau auf der nächsten App (bei schnellem Drehen ein paar Runden später). */
#define SPIN_FAST_MS 70   /* Rasten in kürzerem Abstand gelten als schnelles Drehen */
#define BALL_TRACK  (UI_R - 11) /* Bahn der Kugel (Mitte), außerhalb der Symbole */
#define BALL_D      12
#define BALL_PER_DET 45.0f  /* Tempo beim Drehen: so viele Grad je Raste (aus dem Abstand der Rasten) … */
#define BALL_VMIN   700.0f  /* … mindestens … */
#define BALL_VMAX   3600.0f /* … und höchstens so viele °/s */
#define BALL_FOLLOW 14.0f   /* wie schnell die Kugel dem Drehtempo folgt (1/s) */
#define BALL_HOLD_MS 110    /* so lange nach der letzten Raste wird noch „gedreht“, dann rollt sie aus */
#define BALL_DECEL  2600.0f /* Auslauf in °/s² (höchstens; aufs Ziel genau angepasst) */
#define BALL_TAIL_S 0.05f   /* Schweif: Weg der letzten 50 ms (etwa ein Bild) – wirkt wie Bewegungsunschärfe */
#define BALL_TAIL_MAX 110.0f /* längster Schweif in Grad */
#define ZOOM_MS     380  /* Öffnen/Schließen: ins Symbol hinein- bzw. herauszoomen */
#define ZOOM_FADE   0.55f /* ab diesem Anteil blendet die Auswahl zur App über */
#define SPLASH_MS   1700 /* Startbild: Einlaufen und Stehen */
#define SPLASH_FADE 450  /* Startbild: Überblenden in die Auswahl */
#define SPLASH_DIAL 70   /* Radius des Bogens im Startbild */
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
static lv_obj_t *s_pick, *s_pick_bg, *s_icons[UI_APPS_MAX + 1], *s_name;
static bool s_pick_open;
static int s_sel;
static float s_grow[UI_APPS_MAX + 1]; /* 0 = klein, 1 = gewählt (gleitet) */
static lv_obj_t *s_halo[UI_APPS_MAX + 1];
static float s_halo_a[UI_APPS_MAX + 1]; /* Lichtring 0 = aus, 1 = da (gleitet) */
static int s_prev_sel, s_move_dir;      /* letzter Schritt per Drehring (Anfang eines schnellen Drehens) */
static uint32_t s_move_t;
/* Roulette-Kugel; Winkel in Grad, 0 = 12 Uhr, im Uhrzeigersinn, nicht umgebrochen */
static lv_obj_t *s_track, *s_tail[2], *s_ball;
static bool s_spin;
static int s_spin_dir;
static bool s_ball_drive;          /* true: Drehring treibt die Kugel, false: sie rollt zum Ziel aus */
static uint32_t s_drive_t;         /* letzte Raste beim Treiben */
static float s_drive_v;            /* Tempo aus dem Drehring (°/s, geglättet) */
static float s_ball_decel;         /* Bremsung beim Auslaufen, so gewählt, dass sie genau am Ziel hält */
static float s_ball_deg, s_ball_v, s_ball_to, s_ball_show;
static int s_ball_near = -1; /* Symbol, an dem die Kugel gerade vorbeiläuft */
static uint32_t s_ball_tick_t;
static int s_zoom_app = -1;          /* Symbol, in das gezoomt wird (-1: kein Zoom) */
static float s_zoom, s_zoom_to;      /* 0 = Auswahl, 1 = ganz in der App */
static float s_intro = 1;            /* Symbole wachsen nach dem Startbild herein (0 → 1) */

/* Startbild */
static const char *s_brand_thin, *s_brand_bold;
static lv_obj_t *s_splash, *s_sp_dial, *s_sp_dot, *s_sp_mark, *s_sp_ver;
static uint32_t s_splash_t0;

/* eigene Touch-Fläche (Auswahl und Einstellungen) */
static lv_obj_t *s_input;
static struct {
    bool down, moved, done;
    lv_point_t p0, last;
    uint32_t t0;
    int axis; /* 0 noch offen, 1 waagrecht, 2 senkrecht */
} s_touch;

/* ------------------------------------------------------------------ App „Einstellungen“ */

static lv_obj_t *s_set_box, *s_set_bg;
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
    s_set_bg = lv_image_create(parent); /* Glas: weicher Hintergrund unter allem, wie in den Menüs der Apps */
    lv_obj_set_clickable(s_set_bg, false);
    lv_obj_set_hidden(s_set_bg, true);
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
    ui_glass_backdrop_img(s_set_bg);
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

/* Wischen in den Einstellungen: nach rechts zurück (Unterseite → Übersicht → App-Auswahl), senkrecht blättern
 * wie mit dem Drehring (nach oben wischen zeigt die folgenden Einträge) */
static void pick_open(void);
static void set_swipe(int32_t dx, int32_t dy)
{
    if (abs(dx) > abs(dy)) {
        if (dx < SWIPE_MIN) return;
        if (s_set_page >= 0) {
            set_back();
        } else {
            ui_haptic(1);
            pick_open();
        }
        return;
    }
    if (abs(dy) < SWIPE_MIN) return;
    int steps = (abs(dy) + 40) / 90; /* längerer Wisch, mehrere Einträge */
    steps = steps < 1 ? 1 : steps > 4 ? 4 : steps;
    ui_editing = NULL; /* Wischen beendet das Bearbeiten, statt den Wert zu ändern */
    set_detent(dy < 0 ? steps : -steps, 0);
    ui_haptic(0);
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

lv_obj_t *ui_apps_icon_base(lv_obj_t *parent, int32_t size)
{
    /* Scheibe mit leichtem Verlauf (oben heller) und feinem hellem Rand: wirkt wie geschliffenes, dunkles
     * Glas statt einer flachen Fläche. Gezeichnet wird sie nur, wenn sich das Symbol ändert. */
    lv_obj_t *o = ui_plain(parent);
    lv_obj_set_size(o, size, size);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(0x26262C), 0);
    lv_obj_set_style_bg_grad_color(o, lv_color_hex(0x0B0B0E), 0);
    lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(o, UI_COL_WHITE, 0);
    lv_obj_set_style_border_width(o, size >= 80 ? 2 : 1, 0);
    lv_obj_set_style_border_opa(o, 34, 0); /* etwa 13 % */
    lv_obj_set_scrollable(o, false);
    return o;
}

/* Winkel des Symbols i in Grad: 0 = 12 Uhr, dann im Uhrzeigersinn */
static float icon_deg(int i)
{
    return (float)i * 360.0f / (float)s_n;
}

/* Mittelpunkt des Symbols i: gleichmäßig auf dem Ring, i = 0 auf 12 Uhr, dann im Uhrzeigersinn */
static void icon_center(float i, int32_t *x, int32_t *y)
{
    float a = -1.5707963f + i * 6.2831853f / (float)s_n;
    *x = UI_R + (int32_t)lroundf(cosf(a) * RING_R);
    *y = UI_R + (int32_t)lroundf(sinf(a) * RING_R);
}

static int wrap(int i)
{
    return ((i % s_n) + s_n) % s_n;
}

/* Symbol, das dem Winkel deg am nächsten liegt */
static int near_icon(float deg)
{
    return wrap((int)lroundf(deg * (float)s_n / 360.0f));
}

/* Bogen um die Mitte mit Mittellinie im Radius r (für Rille und Schweif der Kugel) */
static lv_obj_t *rim_arc(lv_obj_t *parent, int32_t r, int32_t w)
{
    lv_obj_t *a = lv_arc_create(parent);
    lv_obj_remove_style_all(a);
    int32_t ro = r + w / 2;
    lv_obj_set_size(a, 2 * ro, 2 * ro);
    lv_obj_set_pos(a, UI_R - ro, UI_R - ro);
    lv_obj_set_clickable(a, false);
    lv_obj_set_style_arc_width(a, w, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(a, true, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(a, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_width(a, 0, LV_PART_INDICATOR);
    lv_obj_set_hidden(a, true);
    return a;
}

static void pick_create(lv_obj_t *parent)
{
    s_pick = ui_plain(parent);
    lv_obj_set_size(s_pick, UI_D, UI_D);
    lv_obj_set_style_bg_color(s_pick, UI_COL_BLACK, 0);
    lv_obj_set_style_bg_opa(s_pick, LV_OPA_COVER, 0);
    s_pick_bg = lv_image_create(s_pick); /* Glas: weicher Hintergrund wie in den Menüs der Apps */
    lv_obj_set_clickable(s_pick_bg, false);
    lv_obj_set_hidden(s_pick_bg, true);
    s_track = rim_arc(s_pick, BALL_TRACK, 2); /* Rille der Kugel, nur beim Roulette sichtbar */
    lv_arc_set_bg_angles(s_track, 0, 360);
    for (int i = 0; i < s_n; i++) { /* Lichtringe unter den Symbolen */
        lv_obj_t *h = ui_plain(s_pick);
        lv_obj_set_style_radius(h, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(h, HALO_W, 0);
        lv_obj_set_style_border_opa(h, LV_OPA_COVER, 0);
        lv_obj_set_style_outline_width(h, HALO_GLOW, 0);
        lv_obj_set_style_outline_opa(h, 46, 0); /* etwa 18 % */
        lv_obj_set_hidden(h, true);
        s_halo[i] = h;
    }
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
    for (int k = 0; k < 2; k++) s_tail[k] = rim_arc(s_pick, BALL_TRACK, k ? BALL_D - 2 : BALL_D - 6);
    s_ball = ui_plain(s_pick);
    lv_obj_set_size(s_ball, BALL_D, BALL_D);
    lv_obj_set_style_radius(s_ball, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_ball, UI_COL_WHITE, 0);
    lv_obj_set_style_bg_opa(s_ball, LV_OPA_COVER, 0);
    lv_obj_set_style_outline_width(s_ball, 4, 0); /* Schein in der Akzentfarbe */
    lv_obj_set_style_outline_opa(s_ball, 90, 0);
    lv_obj_set_hidden(s_ball, true);
    s_name = ui_label(s_pick, 22, UI_FONT_SEMIBOLD, UI_COL_WHITE);
    lv_obj_set_hidden(s_pick, true);
}

static float clamp01(float v)
{
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

static void vis_opa(lv_obj_t *o, float a)
{
    bool hide = a < 0.01f;
    if (lv_obj_is_hidden(o) != hide) lv_obj_set_hidden(o, hide);
    if (!hide) ui_opa(o, a);
}

/* Schweif hinter der Kugel: Bogen vom Weg der letzten BALL_TAIL_S bis zur Kugel */
static void tail_place(lv_obj_t *t, float len, float a)
{
    if (len < 2 || a < 0.01f) {
        vis_opa(t, 0);
        return;
    }
    float head = s_ball_deg - 90; /* LVGL: 0° = 3 Uhr */
    float s = s_spin_dir > 0 ? head - len : head, e = s_spin_dir > 0 ? head : head + len;
    s = fmodf(s, 360), e = fmodf(e, 360);
    if (s < 0) s += 360;
    if (e < 0) e += 360;
    lv_arc_set_bg_angles(t, (lv_value_precise_t)lroundf(s), (lv_value_precise_t)lroundf(e));
    vis_opa(t, a);
}

/* Größe, Helligkeit, Lichtringe, Kugel und Zoom aus den gleitenden Werten */
static void pick_layout(void)
{
    float e = ui_ease_in_out(s_zoom);                /* Zoom-Fortschritt */
    float rest = 1 - clamp01(e * 2.2f);               /* alles außer dem gezoomten Symbol blendet weg */
    float in = ui_ease_out(s_intro);
    bool glass = ui_glass_backdrop_img(s_pick_bg);
    lv_opa_t bg_opa = glass ? LV_OPA_TRANSP : LV_OPA_COVER; /* Hintergrund deckt: kein Schwarz darunter füllen */
    if (lv_obj_get_style_bg_opa(s_pick, 0) != bg_opa) lv_obj_set_style_bg_opa(s_pick, bg_opa, 0);
    lv_color_t acc = ui_accent();
    for (int i = 0; i < s_n; i++) {
        float g = s_grow[i];
        float sc = (ICON_DIM + (1 - ICON_DIM) * g) * (0.6f + 0.4f * in);
        float op = (ICON_FADE + (1 - ICON_FADE) * g) * in;
        int32_t x, y;
        icon_center((float)i, &x, &y);
        if (i == s_zoom_app) { /* wandert in die Mitte und wächst über den ganzen Bildschirm */
            float zmax = (float)UI_D / ICON_D * 1.15f;
            sc = sc + (zmax - sc) * e * e;
            x += (int32_t)lroundf((float)(UI_R - x) * e);
            y += (int32_t)lroundf((float)(UI_R - y) * e);
            op = 1;
        } else {
            op *= rest;
        }
        lv_obj_set_pos(s_icons[i], x - ICON_D / 2, y - ICON_D / 2);
        ui_style_num(s_icons[i], LV_STYLE_TRANSFORM_SCALE_X, (int32_t)lroundf(256 * sc), 0);
        ui_style_num(s_icons[i], LV_STYLE_TRANSFORM_SCALE_Y, (int32_t)lroundf(256 * sc), 0);
        ui_opa(s_icons[i], op);
        /* Lichtring: schmiegt sich an das Symbol und wächst beim Einblenden ein Stück nach außen */
        float h = ui_ease_out(s_halo_a[i]);
        float ha = h * rest * in;
        vis_opa(s_halo[i], ha);
        if (ha >= 0.01f) {
            int32_t r = (int32_t)lroundf(ICON_D / 2.0f * sc + HALO_GAP + HALO_W - (1 - h) * 7);
            lv_obj_set_size(s_halo[i], 2 * r, 2 * r);
            lv_obj_set_pos(s_halo[i], x - r, y - r);
            ui_style_color(s_halo[i], LV_STYLE_BORDER_COLOR, acc, 0);
            ui_style_color(s_halo[i], LV_STYLE_OUTLINE_COLOR, acc, 0);
        }
    }
    if (s_zoom_app >= 0) lv_obj_move_foreground(s_icons[s_zoom_app]);
    /* Roulette: Kugel mit Schweif in der Rille am Rand */
    float ba = s_ball_show * rest * in;
    vis_opa(s_track, 0.14f * ba);
    if (ba >= 0.01f) {
        float a = s_ball_deg * 3.14159265f / 180;
        lv_obj_set_pos(s_ball, UI_R + (int32_t)lroundf(sinf(a) * BALL_TRACK) - BALL_D / 2,
                       UI_R - (int32_t)lroundf(cosf(a) * BALL_TRACK) - BALL_D / 2);
        ui_style_color(s_ball, LV_STYLE_OUTLINE_COLOR, acc, 0);
        ui_style_color(s_tail[0], LV_STYLE_ARC_COLOR, acc, LV_PART_MAIN);
        ui_style_color(s_tail[1], LV_STYLE_ARC_COLOR, UI_COL_WHITE, LV_PART_MAIN);
        ui_style_color(s_track, LV_STYLE_ARC_COLOR, UI_COL_WHITE, LV_PART_MAIN);
    }
    vis_opa(s_ball, ba);
    float len = fminf(BALL_TAIL_MAX, s_ball_v * BALL_TAIL_S);
    tail_place(s_tail[0], len, 0.45f * ba);        /* langer, schwacher Schweif in der Akzentfarbe … */
    tail_place(s_tail[1], len * 0.4f, 0.8f * ba);  /* … und ein kurzer, heller direkt hinter der Kugel */
    /* Name: beim Roulette die App, an der die Kugel gerade vorbeiläuft */
    ui_text(s_name, app_name(s_spin ? near_icon(s_ball_deg) : s_sel));
    /* Name nur im freien Innenraum, damit er die Symbole bei 3 und 9 Uhr nicht berührt; zu lang: Lauftext */
    ui_label_center(s_name, UI_R, UI_R - (RING_R - ICON_D / 2 - HALO_GAP - HALO_W - 6), true);
    ui_opa(s_name, rest * in);
    /* Ende des Zooms: Auswahl blendet zur App darunter über */
    ui_opa(s_pick, 1 - clamp01((e - ZOOM_FADE) / (1 - ZOOM_FADE)));
}

/* Zoom am Ziel: Auswahl weg (offen in der App) bzw. App dahinter weg (zurück in der Auswahl) */
static void zoom_done(void)
{
    if (s_zoom_to > 0.5f) {
        lv_obj_set_hidden(s_pick, true);
    } else if (s_front >= 0) {
        lv_obj_set_hidden(s_box[s_front], true); /* spart Zeichnen */
    }
    s_zoom_app = -1;
    s_zoom = 0;
}

/* Tempo aus dem Abstand der Rasten */
static float drive_speed(uint32_t dt_ms)
{
    float v = BALL_PER_DET * 1000.0f / (float)(dt_ms < 12 ? 12 : dt_ms);
    return v < BALL_VMIN ? BALL_VMIN : v > BALL_VMAX ? BALL_VMAX : v;
}

/* Auslaufen beginnen: Ziel ist die gewählte App in Drehrichtung, so weit voraus, dass die Kugel mit höchstens
 * BALL_DECEL bremsen kann; die Bremsung wird dann genau auf diesen Weg angepasst */
static void coast_start(void)
{
    float v = fmaxf(s_ball_v, 1);
    float d = fmodf((icon_deg(s_sel) - s_ball_deg) * (float)s_spin_dir, 360);
    if (d < 0) d += 360;
    float need = v * v / (2 * BALL_DECEL);
    while (d < need || d < 1) d += 360;
    s_ball_to = s_ball_deg + (float)s_spin_dir * d;
    s_ball_decel = v * v / (2 * d);
    s_ball_drive = false;
}

/* Kugel einen Schritt weiter: beim Drehen im Tempo des Drehrings, danach gleichmäßig bremsend bis zum Ziel */
static void ball_step(float dt)
{
    if (s_spin) {
        uint32_t now = lv_tick_get();
        if (s_ball_drive && lv_tick_diff(now, s_drive_t) > BALL_HOLD_MS) coast_start();
        if (s_ball_drive) {
            s_ball_v += (s_drive_v - s_ball_v) * fminf(1, dt * BALL_FOLLOW);
            s_ball_deg += (float)s_spin_dir * s_ball_v * dt;
        } else {
            float rem = (s_ball_to - s_ball_deg) * (float)s_spin_dir;
            float v = sqrtf(2 * s_ball_decel * fmaxf(rem, 0));
            if (rem <= 0.5f || v * dt >= rem) { /* gelandet */
                s_ball_deg = s_ball_to;
                s_ball_v = 0;
                s_spin = false;
                ui_haptic(1);
            } else {
                s_ball_deg += (float)s_spin_dir * v * dt;
                s_ball_v = v;
            }
        }
        if (s_ball_deg > 7200 || s_ball_deg < -7200) { /* Zahlen klein halten, Lage bleibt gleich */
            float sh = 360 * floorf(s_ball_deg / 360);
            s_ball_deg -= sh, s_ball_to -= sh;
        }
        int ni = near_icon(s_ball_deg);
        if (s_spin && ni != s_ball_near && lv_tick_diff(now, s_ball_tick_t) > 60) { /* Klicken an jedem Fach */
            ui_haptic(0);
            s_ball_tick_t = now;
        }
        s_ball_near = ni;
    }
    float f = dt * 1000 / (s_spin ? 110.0f : 280.0f);
    s_ball_show = s_spin ? fminf(1, s_ball_show + f) : fmaxf(0, s_ball_show - f);
    if (!s_spin) s_ball_v = 0;
}

static void pick_tick(float dt)
{
    if (lv_obj_is_hidden(s_pick)) return;
    float k = dt * 12 > 1 ? 1 : dt * 12;
    ball_step(dt);
    int lit = s_spin ? near_icon(s_ball_deg) : s_sel; /* beim Roulette leuchtet das Fach unter der Kugel */
    float hs = dt * 1000 / HALO_MS;
    for (int i = 0; i < s_n; i++) {
        s_grow[i] += ((i == lit ? 1.0f : 0.0f) - s_grow[i]) * k;
        float ht = !s_spin && i == s_sel ? 1.0f : 0.0f;
        s_halo_a[i] = ht > s_halo_a[i] ? fminf(ht, s_halo_a[i] + hs) : fmaxf(ht, s_halo_a[i] - hs);
    }
    if (s_intro < 1) s_intro = clamp01(s_intro + dt * 1000 / SPLASH_FADE);
    if (s_zoom_app >= 0) {
        float step = dt * 1000 / ZOOM_MS;
        s_zoom = s_zoom_to > s_zoom ? fminf(s_zoom_to, s_zoom + step) : fmaxf(s_zoom_to, s_zoom - step);
        pick_layout();
        if (s_zoom == s_zoom_to) zoom_done();
        if (s_zoom_app < 0) pick_layout();
        return;
    }
    pick_layout();
}

static void spin_stop(void)
{
    s_spin = false;
}

/* Auswahl per Finger oder Tippen: Lichtring wechselt sofort, eine laufende Kugel rollt aus */
static void pick_select(int v)
{
    v = wrap(v);
    if (v == s_sel) return;
    spin_stop();
    s_sel = v;
    ui_haptic(0);
}

/* Roulette beginnen: Kugel startet bei der App from im Tempo des Drehrings */
static void spin_start(int from, int dir, uint32_t dt_ms)
{
    if (s_ball_show < 0.01f || dir != s_spin_dir) { /* sonst rollt die auslaufende Kugel weiter */
        s_ball_deg = icon_deg(from);
        s_ball_v = 0;
    }
    s_spin = true;
    s_spin_dir = dir;
    s_drive_v = drive_speed(dt_ms);
    s_ball_v = fmaxf(s_ball_v, 0.6f * s_drive_v); /* gleich mit Schwung los, kein langsames Anlaufen */
    s_ball_drive = true;
    s_drive_t = lv_tick_get();
    s_ball_near = near_icon(s_ball_deg);
}

/* Drehring: langsam wählt jede Raste die nächste App; schnell (Rasten im Abstand unter SPIN_FAST_MS oder
 * gebündelt) startet das Roulette, das bei der nächsten App landet. Weitere Rasten während des Laufs
 * treiben die Kugel in ihrem Tempo weiter (auch aus dem Auslaufen heraus), ändern aber nie das Ziel. */
static void pick_move(int n, uint32_t dt_ms)
{
    if (!n) return;
    int dir = n > 0 ? 1 : -1;
    uint32_t now = lv_tick_get();
    if (s_spin) {
        if (dir != s_spin_dir) return;
        s_drive_v += (drive_speed(dt_ms) - s_drive_v) * 0.5f; /* geglättet: gebündelte Rasten springen nicht */
        s_drive_t = now;
        s_ball_drive = true;
        return;
    }
    bool fast = abs(n) > 1 || dt_ms < SPIN_FAST_MS;
    if (fast && s_n >= 2) {
        /* Gehörte die letzte Raste schon zu diesem Drehen, steht die Auswahl bereits auf der nächsten App */
        bool same = s_move_dir == dir && lv_tick_diff(now, s_move_t) < 4 * SPIN_FAST_MS;
        int from = same ? s_prev_sel : s_sel;
        if (!same) s_sel = wrap(s_sel + dir);
        spin_start(from, dir, dt_ms);
        ui_haptic(0);
        return;
    }
    s_prev_sel = s_sel;
    s_move_dir = dir;
    s_move_t = now;
    s_sel = wrap(s_sel + dir);
    ui_haptic(0);
}

static void update_input(void)
{
    bool mine = s_pick_open || is_settings(s_front);
    lv_obj_set_hidden(s_input, !mine);
}

static void pick_reset(void)
{
    spin_stop();
    s_ball_show = 0;
    s_ball_v = 0;
    for (int i = 0; i < s_n; i++) {
        s_grow[i] = i == s_sel ? 1.0f : 0.0f;
        s_halo_a[i] = i == s_sel ? 1.0f : 0.0f;
    }
}

/* App-Auswahl öffnen; aus einer App heraus zoomt sie aus deren Symbol heraus (animate) */
static void pick_open_ex(bool animate)
{
    if (s_pick_open) return;
    s_pick_open = true;
    if (s_front >= 0) {
        s_sel = s_front;
        if (s_apps[s_front]->show) s_apps[s_front]->show(false);
    }
    pick_reset();
    lv_obj_set_hidden(s_pick, false);
    if (animate && s_front >= 0) {
        s_zoom_app = s_front;
        s_zoom = 1;
        s_zoom_to = 0;
    } else {
        s_zoom_app = -1;
        s_zoom = 0;
        if (s_front >= 0) lv_obj_set_hidden(s_box[s_front], true);
    }
    pick_layout();
    update_input();
}

static void pick_open(void)
{
    pick_open_ex(true);
}

/* App öffnen: ins Symbol hineinzoomen, dann zur App überblenden */
static void app_open(int i)
{
    if (i < 0 || i >= s_n) return;
    if (s_front >= 0 && s_front != i) {
        if (!s_pick_open && s_apps[s_front]->show) s_apps[s_front]->show(false);
        lv_obj_set_hidden(s_box[s_front], true);
    }
    s_front = i;
    s_sel = i;
    s_pick_open = false;
    lv_obj_set_hidden(s_box[i], false);
    if (s_apps[i]->show) s_apps[i]->show(true);
    lv_obj_set_hidden(s_pick, false);
    s_zoom_app = i;
    s_zoom_to = 1;
    update_input();
    ui_haptic(2);
}

/* ------------------------------------------------------------------ Startbild */

/* Wie das Startbild von SoKnob: ein Bogen läuft wie ein Drehregler bis zum Anschlag auf, die Wortmarke
 * gleitet von unten herein, darüber klein die Version. Danach blendet es in die App-Auswahl über, deren
 * Symbole dabei hereinwachsen. */
static void splash_create(lv_obj_t *parent)
{
    if (!s_brand_thin && !s_brand_bold) return;
    s_splash = ui_plain(parent);
    lv_obj_set_size(s_splash, UI_D, UI_D);
    lv_obj_set_style_bg_color(s_splash, UI_COL_BLACK, 0);
    lv_obj_set_style_bg_opa(s_splash, LV_OPA_COVER, 0);
    lv_obj_t *knob = ui_apps_icon_base(s_splash, 2 * (SPLASH_DIAL - 16));
    lv_obj_set_pos(knob, UI_R - SPLASH_DIAL + 16, UI_R - SPLASH_DIAL + 16);
    lv_obj_set_style_bg_color(knob, lv_color_hex(0x2C2C33), 0);
    lv_obj_set_style_bg_grad_color(knob, lv_color_hex(0x0C0C0F), 0);
    lv_obj_set_style_bg_grad_dir(knob, LV_GRAD_DIR_VER, 0);
    s_sp_dial = lv_arc_create(s_splash);
    lv_obj_remove_style_all(s_sp_dial);
    lv_obj_set_size(s_sp_dial, 2 * SPLASH_DIAL, 2 * SPLASH_DIAL);
    lv_obj_set_pos(s_sp_dial, UI_R - SPLASH_DIAL, UI_R - SPLASH_DIAL);
    lv_obj_set_clickable(s_sp_dial, false);
    lv_arc_set_bg_angles(s_sp_dial, 135, 45);
    lv_arc_set_angles(s_sp_dial, 135, 135);
    for (int p = 0; p < 2; p++) {
        lv_style_selector_t part = p ? LV_PART_INDICATOR : LV_PART_MAIN;
        lv_obj_set_style_arc_width(s_sp_dial, 7, part);
        lv_obj_set_style_arc_rounded(s_sp_dial, true, part);
        lv_obj_set_style_arc_opa(s_sp_dial, LV_OPA_COVER, part);
    }
    lv_obj_set_style_arc_color(s_sp_dial, lv_color_hex(0x34343B), LV_PART_MAIN);
    s_sp_dot = ui_plain(s_splash);
    lv_obj_set_size(s_sp_dot, 9, 9);
    lv_obj_set_style_radius(s_sp_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_sp_dot, LV_OPA_COVER, 0);
    /* Wortmarke: dünner und kräftiger Teil (KnobOS: „Knob“ dünn, „OS“ kräftig) */
    s_sp_mark = lv_spangroup_create(s_splash);
    lv_obj_set_width(s_sp_mark, LV_SIZE_CONTENT);
    const char *txt[2] = {s_brand_thin, s_brand_bold};
    for (int k = 0; k < 2; k++) {
        if (!txt[k]) continue;
        lv_span_t *sp = lv_spangroup_add_span(s_sp_mark);
        lv_span_set_text(sp, txt[k]);
        lv_style_set_text_font(lv_span_get_style(sp), ui_font(34, k ? UI_FONT_SEMIBOLD : UI_FONT_LIGHT));
        lv_style_set_text_color(lv_span_get_style(sp), UI_COL_WHITE);
    }
    lv_spangroup_refresh(s_sp_mark);
    s_sp_ver = ui_label(s_splash, 13, UI_FONT_REGULAR, UI_COL_DIM);
    const char *ver = scr_opts_version();
    lv_label_set_text(s_sp_ver, ver ? ver : "");
    lv_obj_update_layout(s_sp_ver);
    lv_obj_set_pos(s_sp_ver, UI_R - lv_obj_get_width(s_sp_ver) / 2, 100);
    lv_obj_set_hidden(s_sp_ver, !ver);
    s_splash_t0 = lv_tick_get();
    s_intro = 0;
}

static void splash_tick(uint32_t now)
{
    if (!s_splash) return;
    uint32_t t = lv_tick_diff(now, s_splash_t0);
    float e = ui_ease_out(clamp01((float)t / 1300)), et = ui_ease_out(clamp01(((float)t - 300) / 900));
    int end = 135 + (int)lroundf(270 * e);
    lv_arc_set_angles(s_sp_dial, 135, (lv_value_precise_t)end);
    lv_color_t acc = ui_accent();
    lv_obj_set_style_arc_color(s_sp_dial, acc, LV_PART_INDICATOR);
    ui_bg(s_sp_dot, acc);
    float a = (float)end * 3.14159265f / 180, rr = SPLASH_DIAL - 16 - 14;
    lv_obj_set_pos(s_sp_dot, UI_R + (int32_t)lroundf(cosf(a) * rr) - 4, UI_R + (int32_t)lroundf(sinf(a) * rr) - 4);
    lv_obj_update_layout(s_sp_mark);
    int32_t w = lv_obj_get_width(s_sp_mark);
    lv_obj_set_pos(s_sp_mark, UI_R - w / 2, UI_R + SPLASH_DIAL + 36 + (int32_t)lroundf((1 - et) * 14));
    ui_opa(s_sp_mark, et);
    if (t < SPLASH_MS) return;
    if (s_intro <= 0) s_intro = 0.001f; /* Symbole der Auswahl wachsen herein */
    float f = clamp01((float)(t - SPLASH_MS) / SPLASH_FADE);
    ui_opa(s_splash, 1 - ui_ease_in_out(f));
    if (f >= 1) {
        lv_obj_delete(s_splash);
        s_splash = NULL;
    }
}

void ui_apps_set_splash(const char *thin, const char *bold)
{
    s_brand_thin = thin;
    s_brand_bold = bold;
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
    if (s_splash) return; /* Startbild läuft */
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
    if (is_settings(s_front)) set_swipe(dx, dy);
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
    splash_create(parent); /* über der Auswahl, blendet nach dem Start in sie über */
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
    splash_tick(now);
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
    if (s_splash) return;
    if (scr_actions_open_now() && !(front_app() && !is_settings(s_front))) {
        scr_actions_turn(n);
    } else if (s_pick_open) {
        pick_move(n, dt_ms);
    } else if (s_front >= 0 && s_apps[s_front]->detent) {
        s_apps[s_front]->detent(n, dt_ms);
    }
}

static void sw_key(int key)
{
    if (s_pick_open) {
        if (!ui_wake()) return;
        if (key == UI_KEY_UP || key == UI_KEY_LEFT) pick_move(-1, 1000);
        else if (key == UI_KEY_DOWN || key == UI_KEY_RIGHT) pick_move(1, 1000);
        else if (key == UI_KEY_ENTER) app_open(s_sel);
        return;
    }
    if (is_settings(s_front)) {
        if (!ui_wake()) return;
        if (key == UI_KEY_BACK || key == UI_KEY_RIGHT) set_swipe(SWIPE_MIN, 0); /* wie nach rechts wischen */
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
    /* Einschlafen: Auswahl schließen, nach dem Wecken ist die zuletzt genutzte App vorn */
    if (silently && s_pick_open && s_front >= 0) {
        lv_obj_set_hidden(s_pick, true);
        s_zoom_app = -1;
        s_zoom = 0;
        s_pick_open = false;
        lv_obj_set_hidden(s_box[s_front], false);
        if (s_apps[s_front]->show) s_apps[s_front]->show(true);
        update_input();
    }
    if (silently && s_zoom_app >= 0) { /* Zoom unterbrochen: gleich ans Ziel */
        s_zoom = s_zoom_to;
        zoom_done();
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

static bool sw_keep_on(void)
{
    return front_app() && s_apps[s_front]->keep_on && s_apps[s_front]->keep_on();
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

/* Gehäusetaste: App → Auswahl, Auswahl → Uhr (Rahmen), Uhr → Auswahl */
static bool sw_button(int ev)
{
    if (ev != UI_BTN_CLICK) return false; /* Halten: Menü des Rahmens */
    if (s_splash) return true;
    if (ui_sleeping()) {
        /* Von der Uhr direkt in die App-Auswahl: Auswahl schon vor dem Wecken zeigen, damit
         * die zuletzt genutzte App nicht kurz aufblitzt */
        pick_open_ex(false);
        ui_wake();
        if (ui_sleeping()) ui_wake(); /* aus „Display aus“ nicht erst zur Uhr */
        ui_haptic(1);
        return true;
    }
    if (s_pick_open) return false; /* Rahmen: Standby mit Uhr */
    ui_haptic(1);
    pick_open();
    return true;
}

/* Symbol des Systems (Menü der Gehäusetaste): Drehknopf wie im Startbild, Bogen und Punkt in der Akzentfarbe */
static void sw_icon(lv_obj_t *parent, int32_t size)
{
    lv_obj_t *base = ui_apps_icon_base(parent, size);
    float r = (float)size / 2;
    int32_t c = size / 2, aw = LV_MAX(2, (int32_t)lroundf(r * 0.10f));
    int32_t ar = (int32_t)lroundf(r * 0.70f), kr = (int32_t)lroundf(r * 0.46f);
    lv_obj_t *arc = lv_arc_create(base);
    lv_obj_remove_style_all(arc);
    lv_obj_set_size(arc, 2 * ar, 2 * ar);
    lv_obj_set_pos(arc, c - ar, c - ar);
    lv_obj_set_clickable(arc, false);
    lv_arc_set_bg_angles(arc, 135, 45);
    lv_arc_set_angles(arc, 135, 300);
    for (int p = 0; p < 2; p++) {
        lv_style_selector_t part = p ? LV_PART_INDICATOR : LV_PART_MAIN;
        lv_obj_set_style_arc_width(arc, aw, part);
        lv_obj_set_style_arc_rounded(arc, true, part);
        lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, part);
    }
    lv_obj_set_style_arc_color(arc, lv_color_hex(0x34343B), LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, ui_accent(), LV_PART_INDICATOR);
    lv_obj_t *knob = disc(base, c, kr, lv_color_hex(0x2C2C33));
    lv_obj_set_style_bg_grad_color(knob, lv_color_hex(0x0C0C0F), 0);
    lv_obj_set_style_bg_grad_dir(knob, LV_GRAD_DIR_VER, 0);
    /* Punkt am Ende des Bogens, auf dem Knopf */
    float a = 300.0f * 3.14159265f / 180;
    float pr = (float)kr - r * 0.16f;
    int32_t dr = LV_MAX(2, (int32_t)lroundf(r * 0.07f));
    lv_obj_t *dot = disc(base, c, dr, ui_accent());
    lv_obj_set_pos(dot, c + (int32_t)lroundf(cosf(a) * pr) - dr, c + (int32_t)lroundf(sinf(a) * pr) - dr);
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
    .keep_on = sw_keep_on,
    .accent_hint = sw_accent_hint,
    .accent_changed = sw_accent_changed,
    .button = sw_button,
    .icon = sw_icon,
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
