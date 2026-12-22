/* SPDX-FileCopyrightText: 2026 KnobCore contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_start.c – Startbild mit Fortschritt (siehe ui_start.h).
 *
 * Ein Bogen läuft wie ein Drehregler auf, die Wortmarke gleitet von unten herein, darüber klein die Version. Je Takt
 * gibt es einen Rechenschritt des Moduls, dazwischen zeichnet LVGL: So bleibt das Bild in Bewegung.
 */
#include "ui_start.h"

#include "ui_apps.h"
#include "ui_core.h"
#include "ui_imgproc.h"

#include <math.h>
#include <stdio.h>

#define DIAL 70      /* Radius des Bogens */
#define INTRO_MS 1300 /* schneller läuft der Bogen nie auf, sonst blitzt das Bild nur auf */
#define FADE_MS 450

static lv_obj_t *s_root, *s_dial, *s_dot, *s_mark, *s_shield;
static uint32_t s_t0, s_fade_t0, s_color;
static float s_shown, s_done; /* gezeigter und echter Fortschritt */
static bool s_fading;

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

bool ui_start_showing(void) { return s_root != NULL; }
bool ui_start_fading(void) { return s_root && s_fading; }

void ui_start_create(lv_obj_t *parent, const ui_start_t *cfg)
{
    if (s_root || !cfg || (!cfg->a && !cfg->b)) return;
    s_color = cfg->color;
    s_root = ui_plain(parent);
    lv_obj_set_size(s_root, UI_D, UI_D);
    lv_obj_set_style_bg_color(s_root, UI_COL_BLACK, 0);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
    lv_obj_t *knob = ui_apps_icon_base(s_root, 2 * (DIAL - 16));
    lv_obj_set_pos(knob, UI_R - DIAL + 16, UI_R - DIAL + 16);
    lv_obj_set_style_bg_color(knob, lv_color_hex(0x2C2C33), 0);
    lv_obj_set_style_bg_grad_color(knob, lv_color_hex(0x0C0C0F), 0);
    lv_obj_set_style_bg_grad_dir(knob, LV_GRAD_DIR_VER, 0);
    s_dial = lv_arc_create(s_root);
    lv_obj_remove_style_all(s_dial);
    lv_obj_set_size(s_dial, 2 * DIAL, 2 * DIAL);
    lv_obj_set_pos(s_dial, UI_R - DIAL, UI_R - DIAL);
    lv_obj_set_clickable(s_dial, false);
    lv_arc_set_bg_angles(s_dial, 135, 45);
    lv_arc_set_angles(s_dial, 135, 135);
    for (int p = 0; p < 2; p++) {
        lv_style_selector_t part = p ? LV_PART_INDICATOR : LV_PART_MAIN;
        lv_obj_set_style_arc_width(s_dial, 7, part);
        lv_obj_set_style_arc_rounded(s_dial, true, part);
        lv_obj_set_style_arc_opa(s_dial, LV_OPA_COVER, part);
    }
    lv_obj_set_style_arc_color(s_dial, lv_color_hex(0x34343B), LV_PART_MAIN);
    s_dot = ui_plain(s_root);
    lv_obj_set_size(s_dot, 9, 9);
    lv_obj_set_style_radius(s_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_dot, LV_OPA_COVER, 0);
    s_mark = lv_spangroup_create(s_root);
    lv_obj_set_width(s_mark, LV_SIZE_CONTENT);
    for (int k = 0; k < 2; k++) {
        const char *txt = k ? cfg->b : cfg->a;
        if (!txt) continue;
        lv_span_t *sp = lv_spangroup_add_span(s_mark);
        lv_span_set_text(sp, txt);
        lv_style_set_text_font(lv_span_get_style(sp),
                               ui_font(34, (k ? cfg->b_bold : cfg->a_bold) ? UI_FONT_SEMIBOLD : UI_FONT_LIGHT));
        lv_style_set_text_color(lv_span_get_style(sp), UI_COL_WHITE);
    }
    lv_spangroup_refresh(s_mark);
    const char *ver = scr_opts_version();
    lv_obj_t *v = ui_label(s_root, 13, UI_FONT_REGULAR, UI_COL_DIM);
    lv_label_set_text(v, ver ? ver : "");
    lv_obj_update_layout(v);
    lv_obj_set_pos(v, UI_R - lv_obj_get_width(v) / 2, 100);
    lv_obj_set_hidden(v, !ver);
    /* Die Module legen ihre Touch-Flächen auf lv_layer_top: Diese liegt darüber und schluckt alles */
    s_shield = ui_plain(lv_layer_top());
    lv_obj_set_size(s_shield, UI_D, UI_D);
    lv_obj_set_clickable(s_shield, true);
    s_t0 = lv_tick_get();
    s_shown = s_done = 0;
    s_fading = false;
}

void ui_start_tick(uint32_t now, float dt, float (*warm)(void))
{
    if (!s_root) return;
    ui_dirty();
    const uint32_t t = lv_tick_diff(now, s_t0);
    if (s_done < 1) {
        s_done = warm ? clamp01(warm()) : 1;
        if (s_done >= 1) printf("[ui] Startbild: vorab gerechnet nach %u ms\n", (unsigned)lv_tick_elaps(s_t0));
    }
    s_shown = fminf(s_done, s_shown + dt * 1000.0f / INTRO_MS);
    const int end = 135 + (int)lroundf(270 * ui_ease_out(s_shown));
    const lv_color_t c = s_color ? lv_color_hex(s_color) : ui_accent();
    lv_arc_set_angles(s_dial, 135, (lv_value_precise_t)end);
    lv_obj_set_style_arc_color(s_dial, c, LV_PART_INDICATOR);
    ui_bg(s_dot, c);
    const float a = (float)end * 3.14159265f / 180, rr = DIAL - 16 - 14;
    lv_obj_set_pos(s_dot, UI_R + (int32_t)lroundf(cosf(a) * rr) - 4, UI_R + (int32_t)lroundf(sinf(a) * rr) - 4);
    const float et = ui_ease_out(clamp01(((float)t - 300) / 900));
    lv_obj_update_layout(s_mark);
    lv_obj_set_pos(s_mark, UI_R - lv_obj_get_width(s_mark) / 2, UI_R + DIAL + 36 + (int32_t)lroundf((1 - et) * 14));
    ui_opa(s_mark, et);
    if (!s_fading) {
        if (s_shown < 1) return;
        s_fading = true;
        s_fade_t0 = now;
    }
    const float f = clamp01((float)lv_tick_diff(now, s_fade_t0) / FADE_MS);
    ui_opa(s_root, 1 - ui_ease_in_out(f));
    if (f < 1) return;
    lv_obj_delete(s_root);
    lv_obj_delete(s_shield);
    s_root = s_shield = NULL;
}
