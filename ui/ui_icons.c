/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_icons.c – Transport-Symbole als Vektorformen (icon_play/icon_pause/icon_skip in ui_kit.py).
 *
 * Gezeichnet im LV_EVENT_DRAW_MAIN des Objekts mit Dreiecken und abgerundeten Rechtecken. Das ist
 * schärfer als ein Schriftsymbol, skaliert beliebig und kostet auf dem Gerät nur wenige Füllungen.
 */
#include "ui_core.h"

typedef struct {
    ui_icon_t icon;
    lv_color_t color;
} icon_data_t;

static void tri(lv_layer_t *layer, lv_color_t c, float x0, float y0, float x1, float y1, float x2, float y2)
{
    lv_draw_triangle_dsc_t d;
    lv_draw_triangle_dsc_init(&d);
    d.color = c;
    d.opa = LV_OPA_COVER;
    d.p[0].x = (lv_value_precise_t)x0;
    d.p[0].y = (lv_value_precise_t)y0;
    d.p[1].x = (lv_value_precise_t)x1;
    d.p[1].y = (lv_value_precise_t)y1;
    d.p[2].x = (lv_value_precise_t)x2;
    d.p[2].y = (lv_value_precise_t)y2;
    lv_draw_triangle(layer, &d);
}

static void rect(lv_layer_t *layer, lv_color_t c, float x0, float y0, float x1, float y1, int32_t radius)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = c;
    d.bg_opa = LV_OPA_COVER;
    d.radius = radius;
    lv_area_t a = {(int32_t)x0, (int32_t)y0, (int32_t)x1, (int32_t)y1};
    lv_draw_rect(layer, &d, &a);
}

static void draw_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target_obj(e);
    icon_data_t *d = lv_obj_get_user_data(obj);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t co;
    lv_obj_get_coords(obj, &co);
    float s = (float)lv_area_get_width(&co);
    float cx = co.x1 + s / 2, cy = co.y1 + (float)lv_area_get_height(&co) / 2;
    switch (d->icon) {
    case UI_ICON_PLAY: /* Dreieck, optisch leicht nach rechts versetzt */
        tri(layer, d->color, cx - s * 0.34f, cy - s * 0.5f, cx - s * 0.34f, cy + s * 0.5f, cx + s * 0.52f, cy);
        break;
    case UI_ICON_PAUSE: {
        float bw = s * 0.27f, gap = s * 0.13f;
        rect(layer, d->color, cx - gap - bw, cy - s / 2, cx - gap, cy + s / 2, 3);
        rect(layer, d->color, cx + gap, cy - s / 2, cx + gap + bw, cy + s / 2, 3);
        break;
    }
    case UI_ICON_PREV:
    case UI_ICON_NEXT: { /* Dreieck plus Balken */
        float k = d->icon == UI_ICON_NEXT ? 1.0f : -1.0f;
        tri(layer, d->color, cx - k * s * 0.45f, cy - s / 2, cx - k * s * 0.45f, cy + s / 2, cx + k * s * 0.25f, cy);
        float bx = cx + k * s * 0.3f, bx2 = bx + k * s * 0.16f;
        rect(layer, d->color, bx < bx2 ? bx : bx2, cy - s / 2, bx < bx2 ? bx2 : bx, cy + s / 2, 0);
        break;
    }
    }
}

static void delete_cb(lv_event_t *e)
{
    lv_free(lv_obj_get_user_data(lv_event_get_target_obj(e)));
}

lv_obj_t *ui_icon_create(lv_obj_t *parent, ui_icon_t icon, int32_t size, lv_color_t color)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_size(obj, size, size);
    lv_obj_set_clickable(obj, false);
    icon_data_t *d = lv_malloc(sizeof *d);
    d->icon = icon;
    d->color = color;
    lv_obj_set_user_data(obj, d);
    lv_obj_add_event_cb(obj, draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(obj, delete_cb, LV_EVENT_DELETE, NULL);
    return obj;
}

void ui_icon_set(lv_obj_t *obj, ui_icon_t icon, lv_color_t color)
{
    icon_data_t *d = lv_obj_get_user_data(obj);
    if (d->icon == icon && lv_color_eq(d->color, color)) return;
    d->icon = icon;
    d->color = color;
    lv_obj_invalidate(obj);
}
