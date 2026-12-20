/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_debug.c – Einstellung „Debug“: kleine Anzeige unten mit Bildrate und CPU-Last, dazu schaltet
 * die Plattform ihre Hilfen zur Fehlersuche (Gerät: Logs, roter Unterlauf, Interruptmessung).
 *
 * Bildrate = wirklich gezeichnete Bilder je Sekunde (LV_EVENT_RENDER_READY). Die Leistungsanzeige von
 * LVGL (sysmon) zählte stattdessen die Prüfungen des Bild-Timers und zeigte in Ruhe 60. Die Anzeige
 * zeichnet sich nur neu, wenn sich ihr Text ändert; in Ruhe steht deshalb 0 oder 1.
 */
#include "ui_core.h"

#include <stdio.h>
#include <string.h>

#define DEBUG_PERIOD_MS 1000

static lv_obj_t *s_label;
static lv_timer_t *s_timer;
static void (*s_set_debug)(bool on);
static int (*s_cpu_load)(void);
static uint32_t s_frames; /* seit der letzten Anzeige gezeichnete Bilder */
static uint32_t s_t0;
static char s_text[48];

static void rendered_cb(lv_event_t *e)
{
    (void)e;
    s_frames++;
}

static void update_cb(lv_timer_t *t)
{
    (void)t;
    uint32_t now = lv_tick_get(), dt = lv_tick_diff(now, s_t0);
    if (!dt) return;
    unsigned fps = (unsigned)((s_frames * 1000u + dt / 2) / dt);
    s_frames = 0;
    s_t0 = now;
    char text[sizeof s_text];
    if (s_cpu_load) {
        snprintf(text, sizeof text, "%u %s · CPU %d %%", fps, TR("Bilder/s"), s_cpu_load());
    } else {
        snprintf(text, sizeof text, "%u %s", fps, TR("Bilder/s"));
    }
    if (strcmp(text, s_text) != 0) { /* gleicher Text: nicht neu zeichnen */
        snprintf(s_text, sizeof s_text, "%s", text);
        lv_label_set_text(s_label, s_text);
    }
}

void ui_debug_init(const ui_config_t *cfg)
{
    s_set_debug = cfg->set_debug;
    s_cpu_load = cfg->cpu_load;
    /* auf der Systemebene: über allen Screens, Übergängen und dem Standby */
    s_label = lv_label_create(lv_layer_sys());
    lv_obj_set_style_text_font(s_label, ui_font(12, UI_FONT_SEMIBOLD), 0);
    lv_obj_set_style_text_color(s_label, UI_COL_WHITE, 0);
    lv_obj_set_style_bg_color(s_label, UI_COL_BLACK, 0);
    lv_obj_set_style_bg_opa(s_label, LV_OPA_70, 0);
    lv_obj_set_style_radius(s_label, 8, 0);
    lv_obj_set_style_pad_hor(s_label, 8, 0);
    lv_obj_set_style_pad_ver(s_label, 2, 0);
    lv_obj_align(s_label, LV_ALIGN_BOTTOM_MID, 0, -14); /* unten in der Mitte: passt in den Kreis */
    lv_obj_set_clickable(s_label, false);
    lv_label_set_text(s_label, "");
    lv_display_add_event_cb(lv_display_get_default(), rendered_cb, LV_EVENT_RENDER_READY, NULL);
    s_timer = lv_timer_create(update_cb, DEBUG_PERIOD_MS, NULL);
    ui_debug_apply();
}

void ui_debug_apply(void)
{
    bool on = ui_cfg.debug != 0;
    if (!s_label) return;
    lv_obj_set_hidden(s_label, !on);
    if (on) {
        s_frames = 0;
        s_t0 = lv_tick_get();
        s_text[0] = '\0';
        if (s_cpu_load) s_cpu_load(); /* Messfenster neu beginnen */
        lv_timer_resume(s_timer);
    } else {
        lv_timer_pause(s_timer);
    }
    if (s_set_debug) s_set_debug(on);
}
