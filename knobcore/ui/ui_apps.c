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
#include "ui_script.h"
#include "ui_spin.h"
#include "ui_start.h"
#include "ui_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* App-Auswahl: Karussell. Die gewählte App steht groß in der Mitte, die Nachbarn klein links und rechts; Drehen
 * und Wischen schieben die Symbole weiter, nach der letzten App kommt die erste. */
#define ICON_D      140   /* Durchmesser des gewählten Symbols (Nachbarn verkleinert: nie hochskaliert) */
#define ICON_CY     (UI_R - 18) /* Mitte der Symbole */
#define ICON_STEP   142   /* Abstand der Symbolmitten */
#define ICON_NEAR   0.62f /* Größe der Nachbarn */
#define ICON_FADE   0.80f /* Deckkraft der Nachbarn */
#define EDGE        1.5f  /* so weit von der Mitte (in Symbolen) ist ein Symbol ganz ausgeblendet */
#define GLIDE       13.0f /* wie schnell die Symbole zum Ziel gleiten (1/s) */
#define SPIN_CLICK_MS 60  /* Schwung: Klicks der Haptik nicht dichter */
#define AHEAD       2     /* so viele Apps darf schnelles Drehen den Symbolen höchstens vorauslaufen */
#define NAME_CY     332   /* Name unter dem Symbol … */
#define DOTS_CY     372   /* … und Punkte: wo in der Reihe */
#define DOT_D       7
#define DOT_STEP    15
#define HALO_GAP    5     /* Lichtring: Abstand zum gewählten Symbol … */
#define HALO_W      3     /* … Breite … */
#define HALO_GLOW   5     /* … und weicher Schein außen (outline, kostet kaum mehr als der Ring) */
#define ZOOM_MS     380  /* Öffnen/Schließen: ins Symbol hinein- bzw. herauszoomen */
#define ZOOM_FADE   0.55f /* ab diesem Anteil blendet die Auswahl zur App über */
#define SPLASH_FADE 450  /* Symbole wachsen nach dem Startbild herein */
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
static lv_obj_t *s_halo, *s_dots[UI_APPS_MAX + 1];
/* Lage des Karussells in Symbolen: s_pos gleitet zu s_to. Beide zählen über die Enden hinaus weiter (−1 ist die
 * letzte App), in Ruhe liegen sie wieder in 0 … s_n−1. */
static float s_pos;
static int s_to;
static ui_spin_t s_spin;  /* schnell gedreht: das Karussell läuft mit Schwung aus */
static bool s_held;       /* der Finger zieht */
static float s_held_pos;  /* s_pos beim Aufsetzen */
static int s_zoom_app = -1;          /* Symbol, in das gezoomt wird (-1: kein Zoom) */
static float s_zoom, s_zoom_to;      /* 0 = Auswahl, 1 = ganz in der App */
static float s_intro = 1;            /* Symbole wachsen nach dem Startbild herein (0 → 1) */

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

static bool s_on_glass; /* icon() zeichnet gerade auf eine Glasscheibe */

bool ui_apps_icon_on_glass(void)
{
    return s_on_glass;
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
    lv_color_t col = s_on_glass ? UI_COL_WHITE : lv_color_hex(0xC9C9CF);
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
    disc(base, c, (int32_t)lroundf(r * 0.19f), s_on_glass ? lv_color_hex(0x55555E) : lv_color_hex(0x121215));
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
    lv_obj_set_scrollable(o, false);
    if (s_on_glass) return o; /* die Glasscheibe liegt darunter */
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(0x26262C), 0);
    lv_obj_set_style_bg_grad_color(o, lv_color_hex(0x0B0B0E), 0);
    lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(o, UI_COL_WHITE, 0);
    lv_obj_set_style_border_width(o, size >= 80 ? 2 : 1, 0);
    lv_obj_set_style_border_opa(o, 34, 0); /* etwa 13 % */
    return o;
}

static int wrap(int i)
{
    return ((i % s_n) + s_n) % s_n;
}

/* Zwei Symbole lassen sich nicht im Kreis zeigen (der Nachbar stünde links und rechts): dort gibt es Enden */
static bool endless(void)
{
    return s_n > 2;
}

/* Abstand des Symbols i von der Mitte in Symbolen, auf dem kürzeren Weg */
static float icon_off(int i)
{
    float d = (float)i - s_pos;
    if (endless()) d -= (float)s_n * floorf(d / (float)s_n + 0.5f);
    return d;
}

/* Lage und Größe bei Abstand d */
static int32_t icon_x(float d)
{
    return UI_R + (int32_t)lroundf(d * ICON_STEP);
}

static float icon_scale(float d)
{
    float a = fminf(fabsf(d), EDGE);
    return 1 - (1 - ICON_NEAR) * a; /* gleichmäßig: beim Wechsel berühren sich die Symbole nicht */
}

/* Symbole im Glas-Design: je App eine einmal gerechnete Glasscheibe in ihrer Farbe (wie die Kacheln der
 * Übersicht in HomeKnob), darauf das Symbol in Weiß. Gerechnet wird nur bei anderem Design oder Glaseffekt. */
#define ICON_TINT 0.5f
#define ICON_DARK 0.16f
static ui_glass_t s_glass[UI_APPS_MAX + 1];
static int s_icons_for = -2; /* Glaseffekt, für den die Symbole gebaut sind; -1 = klassisch */

static lv_color_t app_color(int i)
{
    return lv_color_hex(is_settings(i) ? 0x8E8E9A : s_apps[i]->color ? s_apps[i]->color : 0x6C7BD9);
}

static bool icon_glass(int i)
{
    const int fs = UI_GLASS_FROST_SIZE(UI_D), p0 = UI_R - ICON_D / 2;
    const lv_color_t c = app_color(i);
    const uint8_t col[3] = {c.red, c.green, c.blue};
    uint8_t *frost = malloc((size_t)fs * fs * 3); /* nur zum Rechnen */
    if (!frost) return false;
    ui_glass_make_gradient(col, fs, frost);
    ui_glass_style_t st;
    ui_glass_style(&st, ICON_DARK, c, ICON_TINT);
    ui_glass_t *g = &s_glass[i];
    g->ox = g->oy = p0;
    ui_glass_place_frost(g, frost, (uint32_t)s_icons_for + 1, p0, p0, ICON_D, ICON_D, ICON_D / 2, &st, 1);
    free(frost);
    if (!g->px) ui_glass_hide(g);
    return g->px != NULL;
}

static void icons_build(void)
{
    const int want = ui_glass_on() ? ui_glass_level() : -1;
    if (want == s_icons_for) return;
    s_icons_for = want;
    for (int i = 0; i < s_n; i++) {
        lv_obj_t *b = s_icons[i];
        while (lv_obj_get_child_count(b) > 1) lv_obj_delete(lv_obj_get_child(b, 1)); /* 0 = Glasscheibe */
        s_on_glass = want >= 0 && icon_glass(i);
        if (!s_on_glass) ui_glass_hide(&s_glass[i]);
        if (s_apps[i]->icon) {
            s_apps[i]->icon(b, ICON_D);
        } else { /* Initialen auf der Scheibe, in der Farbe der App */
            lv_obj_t *base = ui_apps_icon_base(b, ICON_D);
            lv_color_t c1, c2;
            ui_seed_colors(s_apps[i]->name, &c1, &c2);
            char ini[8];
            ui_initials(s_apps[i]->name, ini);
            lv_obj_t *l = ui_label(base, 40, UI_FONT_SEMIBOLD,
                                   s_on_glass ? UI_COL_WHITE : s_apps[i]->color ? lv_color_hex(s_apps[i]->color) : c1);
            lv_label_set_text(l, ini);
            lv_obj_center(l);
        }
        s_on_glass = false;
    }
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
    s_halo = ui_plain(s_pick); /* Lichtring um das gewählte Symbol, fest in der Mitte */
    const int32_t hr = ICON_D / 2 + HALO_GAP + HALO_W;
    lv_obj_set_size(s_halo, 2 * hr, 2 * hr);
    lv_obj_set_pos(s_halo, UI_R - hr, ICON_CY - hr);
    lv_obj_set_style_radius(s_halo, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_halo, HALO_W, 0);
    lv_obj_set_style_border_opa(s_halo, LV_OPA_COVER, 0);
    lv_obj_set_style_outline_width(s_halo, HALO_GLOW, 0);
    lv_obj_set_style_outline_opa(s_halo, 46, 0); /* etwa 18 % */
    for (int i = 0; i < s_n; i++) {
        lv_obj_t *b = ui_plain(s_pick);
        lv_obj_set_size(b, ICON_D, ICON_D);
        lv_obj_set_scrollable(b, false);
        ui_glass_create(&s_glass[i], b);
        lv_obj_set_style_transform_pivot_x(b, ICON_D / 2, 0);
        lv_obj_set_style_transform_pivot_y(b, ICON_D / 2, 0);
        lv_obj_set_pos(b, UI_R - ICON_D / 2, ICON_CY - ICON_D / 2);
        s_icons[i] = b;
    }
    for (int i = 0; i < s_n; i++) {
        lv_obj_t *d = ui_plain(s_pick);
        lv_obj_set_size(d, DOT_D, DOT_D);
        lv_obj_set_pos(d, UI_R + (2 * i - s_n + 1) * DOT_STEP / 2 - DOT_D / 2, DOTS_CY - DOT_D / 2);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(d, UI_COL_WHITE, 0);
        s_dots[i] = d;
    }
    s_name = ui_label(s_pick, 26, UI_FONT_SEMIBOLD, UI_COL_WHITE);
    lv_obj_set_hidden(s_pick, true);
    icons_build();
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

/* Größe, Helligkeit und Zoom aus den gleitenden Werten */
static void pick_layout(void)
{
    float e = ui_ease_in_out(s_zoom);  /* Zoom-Fortschritt */
    float rest = 1 - clamp01(e * 2.2f); /* alles außer dem gezoomten Symbol blendet weg */
    float in = ui_ease_out(s_intro);
    bool glass = ui_glass_backdrop_img(s_pick_bg);
    lv_opa_t bg_opa = glass ? LV_OPA_TRANSP : LV_OPA_COVER; /* Hintergrund deckt: kein Schwarz darunter füllen */
    if (lv_obj_get_style_bg_opa(s_pick, 0) != bg_opa) lv_obj_set_style_bg_opa(s_pick, bg_opa, 0);
    for (int i = 0; i < s_n; i++) {
        const float d = icon_off(i), a = fabsf(d);
        float sc = icon_scale(d) * (0.6f + 0.4f * in);
        float op = (a <= 1 ? 1 - (1 - ICON_FADE) * a : ICON_FADE * clamp01((EDGE - a) / (EDGE - 1))) * in;
        int32_t x = icon_x(d), y = ICON_CY;
        if (i == s_zoom_app) { /* wandert in die Mitte und wächst über den ganzen Bildschirm */
            float zmax = (float)UI_D / ICON_D * 1.15f;
            sc = sc + (zmax - sc) * e * e;
            x += (int32_t)lroundf((float)(UI_R - x) * e);
            y += (int32_t)lroundf((float)(UI_R - y) * e);
            op = 1;
        } else {
            op *= rest;
        }
        vis_opa(s_icons[i], op);
        if (op < 0.01f) continue;
        lv_obj_set_pos(s_icons[i], x - ICON_D / 2, y - ICON_D / 2);
        ui_style_num(s_icons[i], LV_STYLE_TRANSFORM_SCALE_X, (int32_t)lroundf(256 * sc), 0);
        ui_style_num(s_icons[i], LV_STYLE_TRANSFORM_SCALE_Y, (int32_t)lroundf(256 * sc), 0);
    }
    if (s_zoom_app >= 0) lv_obj_move_foreground(s_icons[s_zoom_app]);
    /* Lichtring und Name gehören zum Symbol in der Mitte: weg, solange es unterwegs ist */
    const int near = (int)lroundf(s_pos);
    const float off = fabsf(s_pos - (float)near);
    vis_opa(s_halo, (1 - clamp01(off * 5)) * rest * in * in);
    const lv_color_t col = app_color(wrap(near));
    ui_style_color(s_halo, LV_STYLE_BORDER_COLOR, col, 0);
    ui_style_color(s_halo, LV_STYLE_OUTLINE_COLOR, col, 0);
    ui_text(s_name, app_name(wrap(near)));
    ui_label_center(s_name, NAME_CY, 60, true);
    ui_opa(s_name, (1 - clamp01(off * 2.4f)) * rest * in);
    for (int i = 0; i < s_n; i++) ui_opa(s_dots[i], (i == wrap(near) ? 0.95f : 0.3f) * rest * in);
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

static void pick_tick(float dt)
{
    if (lv_obj_is_hidden(s_pick)) return;
    if (s_spin.on) {
        const uint32_t now = lv_tick_get();
        s_pos = ui_spin_step(&s_spin, s_pos, dt, s_n, now);
        s_to = (int)lroundf(s_pos);
        if (wrap(s_to) != s_sel) { /* klickt an jedem Symbol, das durch die Mitte läuft */
            static uint32_t click_t;
            s_sel = wrap(s_to);
            if (lv_tick_diff(now, click_t) >= SPIN_CLICK_MS) ui_haptic(0), click_t = now;
        }
        if (!s_spin.on) ui_haptic(1); /* steht */
    } else if (!s_held && s_pos != (float)s_to) {
        s_pos += ((float)s_to - s_pos) * (1 - expf(-dt * GLIDE));
        if (fabsf((float)s_to - s_pos) < 0.004f) { /* angekommen: Zahlen klein halten, Lage bleibt gleich */
            s_to = wrap(s_to);
            s_pos = (float)s_to;
        }
    }
    if (s_intro < 1 && (!ui_start_showing() || ui_start_fading())) s_intro = clamp01(s_intro + dt * 1000 / SPLASH_FADE);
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

/* Karussell anhalten, es rastet auf dem nächsten Symbol ein */
static void spin_stop(void)
{
    if (!s_spin.on) return;
    s_spin = (ui_spin_t){0};
    s_to = (int)lroundf(s_pos);
    s_sel = wrap(s_to);
}

/* Drehring: langsam je Raste eine App, schnell mit Schwung (ui_spin.h) */
static void pick_move(int n);
static void pick_turn(int n, uint32_t dt_ms)
{
    if (!endless() || s_zoom_app >= 0 || s_held) {
        spin_stop();
        pick_move(n);
        return;
    }
    const bool was = s_spin.on;
    if (!ui_spin_detent(&s_spin, n, dt_ms, s_to, lv_tick_get())) pick_move(n);
    else if (was && !s_spin.on) s_to = (int)lroundf(s_pos), s_sel = wrap(s_to); /* gegengedreht */
}

/* n Apps weiter (Drehring, Tasten, Wischen) */
static void pick_move(int n)
{
    if (!n) return;
    spin_stop(); /* Tasten mitten im Schwung */
    int to = s_to + n;
    if (!endless()) {
        to = to < 0 ? 0 : to >= s_n ? s_n - 1 : to;
        if (to == s_to) {
            ui_haptic(1); /* Ende */
            return;
        }
    } else { /* schnell gedreht: die Symbole sollen folgen können */
        const int near = (int)lroundf(s_pos);
        to = to > near + AHEAD ? near + AHEAD : to < near - AHEAD ? near - AHEAD : to;
        if (to == s_to) return;
    }
    s_to = to;
    s_sel = wrap(to);
    ui_haptic(0);
}

static void update_input(void)
{
    bool mine = s_pick_open || is_settings(s_front);
    lv_obj_set_hidden(s_input, !mine);
}

static void pick_reset(void)
{
    s_to = s_sel;
    s_pos = (float)s_sel;
    s_held = false;
    s_spin = (ui_spin_t){0};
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
    icons_build(); /* Design oder Glaseffekt geändert */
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
    s_spin = (ui_spin_t){0};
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

/* ------------------------------------------------------------------ Startbild (ui_start.c) */

static ui_start_t s_brand;
static ui_module_t s_switcher; /* SWITCHER, dazu das Startbild (ui_apps_set_splash) */

void ui_apps_set_splash(const char *thin, const char *bold)
{
    s_brand = (ui_start_t){.a = thin, .b = bold, .b_bold = true};
    s_switcher.start = &s_brand;
}

/* Einstellungen einmal unsichtbar zeichnen: Schriften und Glaskarte liegen dann bereit */
static void set_warm(void)
{
    if (s_set_shown) return;
    const bool hidden = lv_obj_is_hidden(s_set_box);
    set_show(true);
    lv_obj_set_hidden(s_set_box, false);
    set_tick(lv_tick_get(), 0, true);
    ui_vis_commit();
    lv_obj_update_layout(s_set_box);
    lv_draw_buf_t *b = ui_snapshot(s_set_box, LV_COLOR_FORMAT_ARGB8888);
    if (b) lv_draw_buf_destroy(b);
    lv_obj_set_hidden(s_set_box, hidden);
    set_show(false);
}

/* Vorab rechnen: eine App nach der anderen, je Takt ein Schritt */
static float sw_warm(void)
{
    static int i;
    static float p;
    if (i < s_n) {
        if (is_settings(i)) set_warm(), p = 1;
        else p = s_apps[i]->warm ? s_apps[i]->warm() : 1;
        if (p >= 1) i++, p = 0;
    }
    return ((float)i + p) / (float)s_n;
}

/* Tippen auf ein Symbol öffnet diese App; auf Name und Umgebung der Mitte die gewählte */
static void pick_tap(int x, int y)
{
    for (int i = 0; i < s_n; i++) {
        const float d = icon_off(i);
        if (fabsf(d) > 1.2f) continue;
        const float ex = (float)(x - icon_x(d)), ey = (float)(y - ICON_CY), rr = ICON_D / 2 * icon_scale(d) + 14;
        if (ex * ex + ey * ey <= rr * rr) {
            app_open(i);
            return;
        }
    }
    if (abs(x - UI_R) < 100 && abs(y - UI_R) < 160) app_open(s_sel);
}

/* Finger zieht waagrecht: Symbole folgen, beim Loslassen rastet die nächste App ein */
static void pick_drag(int32_t dx)
{
    if (s_zoom_app >= 0) return;
    if (!s_held) {
        s_held = true;
        s_held_pos = s_pos;
    }
    s_pos = s_held_pos - (float)dx / ICON_STEP;
    if (!endless()) s_pos = fmaxf(-0.3f, fminf((float)s_n - 0.7f, s_pos));
    const int near = (int)lroundf(s_pos);
    if (wrap(near) != s_sel && (endless() || (near >= 0 && near < s_n))) {
        s_sel = wrap(near);
        ui_haptic(0);
    }
}

static void pick_drop(int32_t dx)
{
    if (!s_held) return;
    s_held = false;
    int to = (int)lroundf(s_pos);
    const int from = (int)lroundf(s_held_pos);
    if (to == from && abs(dx) >= SWIPE_MIN) to += dx < 0 ? 1 : -1; /* kurzer Wisch: eine App weiter */
    if (!endless()) to = to < 0 ? 0 : to >= s_n ? s_n - 1 : to;
    if (wrap(to) != s_sel) ui_haptic(0);
    s_to = to;
    s_sel = wrap(to);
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
    if (s_held) { /* auch wenn das Display beim Ziehen eingeschlafen ist */
        pick_drop(dx);
        return;
    }
    if (!ui_wake() || s_pick_open) return;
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
        if (s_pick_open) spin_stop();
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
        if (s_touch.moved && s_touch.axis == 1 && s_pick_open && !ui_sleeping() && !scr_wifi_showing()) {
            ui_wake(); /* Bedienung: gedimmtes Display wird hell */
            pick_drag(dx);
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
    if (s_switcher.start) s_intro = 0; /* Symbole wachsen herein, sobald das Startbild ausblendet */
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

#define DOUBLE_MS 400 /* von Loslassen zu Loslassen */
static uint32_t s_click_t;
static bool s_clicked;   /* ein Druck kam, der nächste könnte der zweite sein */
static bool s_clock_due; /* einzelner Druck: zur Uhr, sobald kein zweiter mehr kommen kann */

static void sw_tick(uint32_t now, float dt, bool awake)
{
    bool own = s_pick_open || is_settings(s_front);
    for (int i = 0; i < s_n; i++) {
        if (s_apps[i]->tick) s_apps[i]->tick(now, dt, awake && !s_pick_open && i == s_front);
    }
    if (!awake) {
        s_clock_due = false;
        return;
    }
    if (s_clock_due && lv_tick_diff(now, s_click_t) >= DOUBLE_MS) {
        s_clock_due = s_clicked = false;
        ui_standby_enter(false);
        return;
    }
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
    if (!front_app() || is_settings(s_front)) { /* eigene Ansichten; Apps wecken selbst */
        if (!ui_wake_turn()) return;
    }
    if (scr_actions_open_now() && !(front_app() && !is_settings(s_front))) {
        scr_actions_turn(n);
    } else if (s_pick_open) {
        pick_turn(n, dt_ms);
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

/* Gehäusetaste: Uhr → zuletzt genutzte App, sonst → Uhr; zweimal kurz: App-Auswahl und zurück. Wecken wirkt sofort (kommt
 * ein zweiter Druck, folgt die Auswahl). Zur Uhr geht es erst, wenn kein zweiter Druck kam: Sonst schliefen die
 * Apps kurz ein und bauten ihre Verbindungen neu auf. */
static bool sw_button(int ev)
{
    const uint32_t now = lv_tick_get();
    if (ev != UI_BTN_CLICK) { /* Halten: Menü des Rahmens */
        s_clock_due = s_clicked = false;
        return false;
    }
    const bool second = s_clicked && lv_tick_diff(now, s_click_t) < DOUBLE_MS;
    s_clicked = !second;
    s_click_t = now;
    ui_haptic(1);
    if (ui_button_wakes()) {
        ui_wake();
        if (ui_sleeping()) ui_wake(); /* aus „Display aus“ nicht erst zur Uhr */
    } else if (!second) {
        s_clock_due = true;
    }
    if (second) {
        s_clock_due = false;
        if (!s_pick_open) pick_open();
        else if (s_front >= 0) app_open(s_front); /* zurück zur zuletzt genutzten App */
    }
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
    .warm = sw_warm,
};

const ui_module_t *ui_apps_module(const ui_module_t *const *apps, int n)
{
    s_n = 0;
    for (int i = 0; i < n && s_n < UI_APPS_MAX; i++) s_apps[s_n++] = apps[i];
    s_apps[s_n++] = &SETTINGS_APP;
    s_running = true;
    const ui_start_t *start = s_switcher.start; /* ui_apps_set_splash kann vorher oder nachher kommen */
    s_switcher = SWITCHER;
    s_switcher.start = start;
    return &s_switcher;
}

bool ui_apps_running(void)
{
    return s_running;
}
