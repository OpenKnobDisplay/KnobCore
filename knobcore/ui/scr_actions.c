/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * scr_actions.c – Mehr-Menü nach langem Drücken (screens/actions.py).
 *
 * Über dem abgedunkelten Screen: Cover, Titel und Untertitel des Eintrags oben, darunter die
 * Aktionen. Drehen wählt, Tippen auf die gewählte Aktion führt sie aus, Tippen daneben oder
 * Wischen schließt.
 */
#include "ui_core.h"
#include "ui_script.h"

#include "ui_imgproc.h"

#include <stdio.h>
#include <stdlib.h>

#define MAX_ACTS 4

static lv_obj_t *s_root, *s_title, *s_sub, *s_hint, *s_sel_bg, *s_acts[MAX_ACTS];
static ui_tile_t s_tile;
/* Symbol statt Kachel (z. B. Menü der Gehäusetaste: Symbol der App), gilt nur für das nächste Öffnen */
static void (*s_icon_next)(lv_obj_t *parent, int32_t size);
static lv_obj_t *s_icon_box;
static bool s_icon_shown;
#define TILE_SIZE 76
#define TILE_CY (62 + 38)
/* Glas: Milchglas über dem ganzen Screen, einmal beim Öffnen aus einem Schnappschuss gerechnet */
static lv_obj_t *s_parent, *s_bg;
static lv_image_dsc_t s_bg_dsc;
static uint16_t *s_bg_px;
static uint8_t *s_frost; /* RGB888, Hintergrund der Glasfläche */
static uint32_t s_frost_seq;
static ui_glass_t s_sel_glass;
static char s_art[512], s_name[160]; /* Platz wie Adresse und Titel eines Eintrags */
static ui_action_fn s_fns[MAX_ACTS];
static int s_args[MAX_ACTS], s_n, s_sel;
static bool s_open;

#define ACT_HIT_DY 29 /* halber Zeilenabstand: jede Stelle einer Zeile trifft */

static int32_t act_y(int i)
{
    return 262 + (int32_t)((i - (s_n - 1) / 2.0f) * 58) + 20;
}

static void opa_cb(void *obj, int32_t v)
{
    lv_obj_set_style_opa(obj, (lv_opa_t)v, 0);
}

void scr_actions_set_parent(lv_obj_t *parent)
{
    if (!s_root) {
        scr_actions_create(parent);
        return;
    }
    s_parent = parent;
    lv_obj_set_parent(s_root, parent);
}

void scr_actions_create(lv_obj_t *parent)
{
    s_parent = parent;
    s_root = ui_plain(parent);
    lv_obj_set_size(s_root, UI_D, UI_D);
    s_bg = lv_image_create(s_root);
    lv_obj_set_clickable(s_bg, false);
    lv_obj_set_hidden(s_bg, true);
    lv_obj_set_style_bg_color(s_root, UI_COL_BLACK, 0);
    lv_obj_set_style_bg_opa(s_root, 237, 0); /* 93 % Schwarz über dem Screen */
    ui_tile_create(&s_tile, s_root);
    s_icon_box = ui_plain(s_root);
    lv_obj_set_size(s_icon_box, TILE_SIZE, TILE_SIZE);
    lv_obj_set_pos(s_icon_box, UI_R - TILE_SIZE / 2, TILE_CY - TILE_SIZE / 2);
    lv_obj_set_clickable(s_icon_box, false);
    lv_obj_set_hidden(s_icon_box, true);
    s_title = ui_label(s_root, 20, UI_FONT_SEMIBOLD, UI_COL_WHITE);
    s_sub = ui_label(s_root, 15, UI_FONT_REGULAR, UI_COL_GREY);
    ui_label_center(s_title, 150, 50, false);
    ui_label_center(s_sub, 178, 60, false);
    s_sel_bg = ui_plain(s_root);
    lv_obj_set_size(s_sel_bg, 300, 46);
    lv_obj_set_style_radius(s_sel_bg, 23, 0);
    lv_obj_set_style_bg_color(s_sel_bg, lv_color_make(44, 44, 50), 0);
    lv_obj_set_style_bg_opa(s_sel_bg, LV_OPA_COVER, 0);
    ui_glass_create(&s_sel_glass, s_root);
    for (int i = 0; i < MAX_ACTS; i++) s_acts[i] = ui_label(s_root, 17, UI_FONT_REGULAR, UI_COL_LIGHT);
    /* Hinweis klein und mit wenig Rand: so weit unten ist der Kreis schmal, mit 15 px und 40 px Rand
     * wurde „Tippen wählt · Wischen schließt“ gekürzt */
    s_hint = ui_label(s_root, 13, UI_FONT_REGULAR, UI_COL_DIM);
    ui_label_center(s_hint, UI_D - 66, 14, false);
    lv_obj_set_hidden(s_root, true);
}

static void layout(void)
{
    for (int i = 0; i < MAX_ACTS; i++) {
        lv_obj_set_hidden(s_acts[i], i >= s_n);
        if (i >= s_n) continue;
        bool sel = i == s_sel;
        lv_obj_set_style_text_font(s_acts[i], ui_font(sel ? 19 : 17, sel ? UI_FONT_SEMIBOLD : UI_FONT_REGULAR), 0);
        ui_color(s_acts[i], sel ? UI_COL_WHITE : UI_COL_LIGHT);
        ui_label_center(s_acts[i], act_y(i), 60, false);
    }
    lv_obj_set_pos(s_sel_bg, UI_R - 150, act_y(s_sel) - 23);
    bool glass = !lv_obj_is_hidden(s_bg);
    lv_obj_set_hidden(s_sel_bg, glass);
    if (glass) {
        ui_glass_style_t st;
        ui_glass_style(&st, UI_GLASS_MENU_DARK, ui_accent_target(), UI_GLASS_MENU_TINT);
        ui_glass_place_on(&s_sel_glass, s_frost, s_frost_seq, UI_R - 150, act_y(s_sel) - 24, 300, 48, 24, &st, 1);
    } else {
        ui_glass_hide(&s_sel_glass);
    }
    ui_color(s_hint, ui_dim());
}

/* Glas: Bildschirm abfotografieren, verkleinert weichzeichnen, etwas sättigen (render_actions im Emulator).
 * Auf dem Gerät: Schnappschuss und Skalieren über die PPA, Weichzeichnen auf 1/4 Größe ist billig. */
static bool make_frost(void)
{
    size_t n = (size_t)UI_D * UI_D;
    if (!s_frost) s_frost = malloc(n * 3);
    if (!s_bg_px) s_bg_px = malloc(n * 2);
    if (!s_frost || !s_bg_px) return false;
    lv_draw_buf_t *shot = ui_snapshot(s_parent, LV_COLOR_FORMAT_RGB565);
    if (!shot) return false;
    for (int y = 0; y < UI_D; y++) {
        const uint16_t *row = (const uint16_t *)(shot->data + (size_t)y * shot->header.stride);
        for (int x = 0; x < UI_D; x++) {
            uint16_t v = row[x];
            uint8_t *p = s_frost + ((size_t)y * UI_D + x) * 3;
            p[0] = (uint8_t)((v >> 11) * 255 / 31);
            p[1] = (uint8_t)(((v >> 5) & 63) * 255 / 63);
            p[2] = (uint8_t)((v & 31) * 255 / 31);
        }
    }
    lv_draw_buf_destroy(shot);
    int small = UI_D / 4;
    uint8_t *tmp = malloc((size_t)small * small * 3);
    if (!tmp) return false;
    ui_img_resize(s_frost, UI_D, UI_D, tmp, small, small);
    ui_img_blur(tmp, small, small, 4.0f);
    ui_img_resize(tmp, small, small, s_frost, UI_D, UI_D);
    free(tmp);
    ui_img_color(s_frost, n, 1.2f, 1.0f);
    s_frost_seq++;
    /* sichtbarer Hintergrund: derselbe Frost, abgedunkelt */
    uint8_t *dark = malloc(n * 3);
    if (!dark) return false;
    memcpy(dark, s_frost, n * 3);
    ui_img_color(dark, n, 1.0f, 0.45f);
    ui_img_to_rgb565(dark, UI_D, UI_D, s_bg_px, true);
    free(dark);
    lv_image_cache_drop(&s_bg_dsc);
    memset(&s_bg_dsc, 0, sizeof s_bg_dsc);
    s_bg_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_bg_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_bg_dsc.header.w = UI_D;
    s_bg_dsc.header.h = UI_D;
    s_bg_dsc.header.stride = UI_D * 2;
    s_bg_dsc.data_size = (uint32_t)(n * 2);
    s_bg_dsc.data = (const uint8_t *)s_bg_px;
    lv_image_set_src(s_bg, &s_bg_dsc);
    lv_obj_invalidate(s_bg);
    return true;
}

void scr_actions_open(const char *title, const char *subtitle, const char *art_url, const char *const *labels,
                      const ui_action_fn *fns, const int *args, int n)
{
    lv_label_set_text(s_hint, TR("Tippen wählt · Wischen schließt"));
    s_n = n < MAX_ACTS ? n : MAX_ACTS;
    for (int i = 0; i < s_n; i++) {
        lv_label_set_text(s_acts[i], TR(labels[i]));
        s_fns[i] = fns[i];
        s_args[i] = args[i];
    }
    s_sel = 0;
    snprintf(s_art, sizeof s_art, "%s", art_url ? art_url : "");
    snprintf(s_name, sizeof s_name, "%s", title);
    lv_label_set_text(s_title, title);
    const char *sub = strstr(subtitle, " · "); /* „Titel · “ weglassen */
    lv_label_set_text(s_sub, sub ? sub + strlen(" · ") : subtitle);
    s_icon_shown = s_icon_next != NULL;
    if (s_icon_shown) {
        lv_obj_clean(s_icon_box);
        s_icon_next(s_icon_box, TILE_SIZE);
        s_icon_next = NULL;
    } else {
        ui_tile_set(&s_tile, s_art, s_name);
        ui_tile_place(&s_tile, UI_R, TILE_CY, TILE_SIZE, 1, 1);
    }
    lv_obj_set_hidden(s_tile.box, s_icon_shown);
    lv_obj_set_hidden(s_icon_box, !s_icon_shown);
    bool glass = ui_glass_on() && make_frost(); /* vor dem Einblenden: Menü selbst nicht im Bild */
    lv_obj_set_hidden(s_bg, !glass);
    lv_obj_set_style_bg_opa(s_root, glass ? LV_OPA_TRANSP : 237, 0);
    layout();
    s_open = true;
    lv_obj_set_hidden(s_root, false);
    lv_obj_move_foreground(s_root);
    ui_haptic(3);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_root);
    lv_anim_set_exec_cb(&a, opa_cb);
    lv_anim_set_values(&a, 0, 255);
    lv_anim_set_duration(&a, UI_DUR_SHORT);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

void scr_actions_set_icon(void (*icon)(lv_obj_t *parent, int32_t size))
{
    s_icon_next = icon;
}

bool scr_actions_open_now(void)
{
    return s_open;
}

void scr_actions_close(void)
{
    if (!s_open) return;
    s_open = false;
    lv_anim_delete(s_root, opa_cb);
    lv_obj_set_hidden(s_root, true);
}

void scr_actions_tap(int32_t x, int32_t y)
{
    int hit = -1;
    /* ganze Zeile zählt (vorher drei Kreise mit 28 px: knapp daneben schloss das Menü) */
    for (int i = 0; i < s_n; i++) {
        if (abs(x - UI_R) <= 160 && abs(y - act_y(i)) <= ACT_HIT_DY) hit = i;
    }
    if (hit < 0) { /* daneben getippt: schließen */
        scr_actions_close();
        return;
    }
    ui_haptic(2);
    if (hit != s_sel) {
        s_sel = hit;
        layout();
        return;
    }
    scr_actions_close();
    s_fns[hit](s_args[hit]);
}

/* Gehäusetaste: gewählten Punkt ausführen (Ring wählt, Taste bestätigt) */
void scr_actions_confirm(void)
{
    if (s_sel < 0 || s_sel >= s_n) {
        scr_actions_close();
        return;
    }
    int sel = s_sel;
    ui_haptic(2);
    scr_actions_close();
    s_fns[sel](s_args[sel]);
}

void scr_actions_turn(int n)
{
    int before = s_sel, v = s_sel + n;
    s_sel = v < 0 ? 0 : v > s_n - 1 ? s_n - 1 : v;
    ui_haptic(s_sel != before ? 0 : 1);
    layout();
}

void scr_actions_tick(uint32_t now)
{
    (void)now;
    if (s_open && !s_icon_shown) ui_tile_set(&s_tile, s_art, s_name); /* Cover kann noch nachladen */
}
