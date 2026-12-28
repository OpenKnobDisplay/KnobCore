/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_script.c – Testabläufe und Bildzeit-Messung (siehe ui_script.h).
 *
 * Bildzeiten: LVGL meldet am Display Ereignisse um jedes Bild. „Zeichnen“ ist die reine Rechenzeit
 * (RENDER_START bis RENDER_READY ohne das Warten auf das Display und ohne den Flush, also die Übergabe).
 * Warten und Flush hängen von der Plattform ab (Gerät: Bildwechsel im 60-Hz-Takt des Panels,
 * Simulator: Kopie ins SDL-Fenster) und stehen deshalb getrennt da.
 */
#include "ui_core.h"
#include "ui_script.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui.h"

/* ------------------------------------------------------------------ Bildzeiten */

static struct {
    uint64_t (*now)(void);
    uint64_t t_section, t_render, t_wait, t_flush, t_last;
    uint32_t frames, gaps, extras, snaps, ticks;
    uint64_t render, wait, flush, render_max, gap, extra, snap, tick; /* Summen in µs */
    char name[40];
} s_fr;

/* Arbeitszeit eines Hintergrund-Threads des Moduls (SoKnob: Cover-Thread), ui_frames_set_worker */
static const char *s_worker_name = "Hintergrund";
static uint32_t (*s_worker_ms)(void);

void ui_frames_set_worker(const char *name, uint32_t (*ms)(void))
{
    s_worker_name = name;
    s_worker_ms = ms;
}

static void frame_event(lv_event_t *e)
{
    uint64_t now = s_fr.now();
    switch (lv_event_get_code(e)) {
    case LV_EVENT_RENDER_START:
        s_fr.t_render = now;
        /* Takt: Abstand zum vorigen Bild, solange Bilder dicht folgen (Animation statt Einzelbild) */
        if (s_fr.t_last && now - s_fr.t_last < 150000) s_fr.gap += now - s_fr.t_last, s_fr.gaps++;
        s_fr.t_last = now;
        break;
    case LV_EVENT_FLUSH_WAIT_START:
        s_fr.t_wait = now;
        break;
    case LV_EVENT_FLUSH_WAIT_FINISH:
        s_fr.wait += now - s_fr.t_wait;
        break;
    case LV_EVENT_FLUSH_START:
        s_fr.t_flush = now;
        break;
    case LV_EVENT_FLUSH_FINISH:
        s_fr.flush += now - s_fr.t_flush;
        break;
    case LV_EVENT_RENDER_READY: {
        uint64_t d = now - s_fr.t_render;
        s_fr.frames++;
        s_fr.render += d;
        if (d > s_fr.render_max) s_fr.render_max = d;
        break;
    }
    default:
        break;
    }
}

void ui_frames_attach(lv_display_t *disp, uint64_t (*now_us)(void))
{
    static const lv_event_code_t CODES[] = {LV_EVENT_RENDER_START, LV_EVENT_RENDER_READY,
                                            LV_EVENT_FLUSH_WAIT_START, LV_EVENT_FLUSH_WAIT_FINISH,
                                            LV_EVENT_FLUSH_START, LV_EVENT_FLUSH_FINISH};
    s_fr.now = now_us;
    for (size_t i = 0; i < sizeof CODES / sizeof CODES[0]; i++) lv_display_add_event_cb(disp, frame_event, CODES[i], NULL);
    s_fr.t_section = now_us();
    snprintf(s_fr.name, sizeof s_fr.name, "start");
}

void ui_frames_section(const char *name)
{
    if (!s_fr.now) return;
    uint64_t now = s_fr.now();
    double sec = (double)(now - s_fr.t_section) / 1e6;
    uint32_t n = s_fr.frames;
    if (n && sec > 0) {
        /* reine Zeichenzeit = gesamt − Warten − Flush (beide liegen zwischen RENDER_START und _READY) */
        uint64_t busy = s_fr.render - (s_fr.wait + s_fr.flush < s_fr.render ? s_fr.wait + s_fr.flush : s_fr.render);
        printf("[bilder] %s: %lu Bilder in %.1f s, Takt Ø %.1f ms (%.0f/s), Zeichnen Ø %.2f ms (max %.1f), "
               "Warten Ø %.2f, Flush Ø %.2f, Schnappschüsse %.1f ms (%lu×), Würfelbild %.1f ms (%lu×), "
               "UI-Takt Ø %.2f ms (%lu×), %s %lu ms\n",
               s_fr.name, (unsigned long)n, sec, s_fr.gaps ? s_fr.gap / 1000.0 / s_fr.gaps : 0,
               s_fr.gaps && s_fr.gap ? 1e6 * s_fr.gaps / s_fr.gap : 0, busy / 1000.0 / n, s_fr.render_max / 1000.0,
               s_fr.wait / 1000.0 / n, s_fr.flush / 1000.0 / n, s_fr.snap / 1000.0, (unsigned long)s_fr.snaps,
               s_fr.extra / 1000.0, (unsigned long)s_fr.extras, s_fr.ticks ? s_fr.tick / 1000.0 / s_fr.ticks : 0,
               (unsigned long)s_fr.ticks, s_worker_name, (unsigned long)(s_worker_ms ? s_worker_ms() : 0));
    } else {
        printf("[bilder] %s: keine Bilder in %.1f s, %s %lu ms\n", s_fr.name, sec, s_worker_name,
               (unsigned long)(s_worker_ms ? s_worker_ms() : 0));
    }
    fflush(stdout);
    s_fr.frames = 0;
    s_fr.render = s_fr.wait = s_fr.flush = s_fr.render_max = s_fr.gap = s_fr.extra = s_fr.snap = s_fr.tick = 0;
    s_fr.gaps = s_fr.extras = s_fr.snaps = s_fr.ticks = 0;
    s_fr.t_section = now;
    snprintf(s_fr.name, sizeof s_fr.name, "%s", name ? name : "");
}

uint64_t ui_frames_clock(void)
{
    return s_fr.now ? s_fr.now() : 0;
}

void ui_frames_extra(uint64_t t0)
{
    if (!s_fr.now) return;
    s_fr.extra += s_fr.now() - t0;
    s_fr.extras++;
}

void ui_frames_tick(uint64_t t0)
{
    if (!s_fr.now) return;
    s_fr.tick += s_fr.now() - t0;
    s_fr.ticks++;
}

lv_draw_buf_t *ui_snapshot(lv_obj_t *obj, lv_color_format_t cf)
{
    uint64_t t0 = ui_frames_clock();
    lv_draw_buf_t *b = lv_snapshot_take(obj, cf);
    if (s_fr.now) s_fr.snap += s_fr.now() - t0, s_fr.snaps++;
    return b;
}

/* ------------------------------------------------------------------ Abläufe */

static char *s_buf, *s_rest;
static ui_script_hooks_t s_hooks;

static void step_cb(lv_timer_t *t)
{
    while (s_rest && *s_rest) {
        char *step = s_rest, *end = strchr(step, ';');
        if (end) *end = 0;
        s_rest = end ? end + 1 : NULL;
        while (*step == ' ') step++;
        char word[16] = "", arg[256] = "";
        int a = 0, b = 0;
        sscanf(step, "%15s %255[^\n]", word, arg);
        if (!strcmp(word, "wait")) {
            lv_timer_set_period(t, (uint32_t)atoi(arg));
            lv_timer_reset(t);
            return; /* nach der Pause geht es weiter */
        } else if (!strcmp(word, "tap") && sscanf(arg, "%d %d", &a, &b) == 2) {
            ui_input_tap(a, b);
        } else if (!strcmp(word, "long") && sscanf(arg, "%d %d", &a, &b) == 2) {
            ui_input_long_press(a, b);
        } else if ((!strcmp(word, "press") || !strcmp(word, "move")) && sscanf(arg, "%d %d", &a, &b) == 2) {
            if (s_hooks.finger) s_hooks.finger(a, b, true);
        } else if (!strcmp(word, "release")) {
            if (s_hooks.finger) s_hooks.finger(0, 0, false);
        } else if (!strcmp(word, "palm")) { /* angefangene Berührung als Hand abbrechen; „palm off“ hebt es auf */
            ui_touch_cancel(strcmp(arg, "off") != 0);
        } else if (!strcmp(word, "hold")) {
            ui_input_hold();
        } else if (!strcmp(word, "button")) { /* Gehäusetaste: „button“ kurz, „button hold“ gehalten */
            ui_input_button(!strcmp(arg, "hold") ? UI_BTN_HOLD : UI_BTN_CLICK);
        } else if (!strcmp(word, "lift")) { /* Gerät angehoben */
            ui_motion_available(true);
            ui_input_motion();
        } else if (!strcmp(word, "state")) { /* Zustand ins Log: für Abläufe rund um den Schlafmodus */
            static const char *const M[] = {[UI_PM_ACTIVE] = "App", [UI_PM_DIMMED] = "App gedimmt", [UI_PM_CLOCK] = "Uhr",
                                            [UI_PM_DARK] = "dunkel"};
            ui_power_state_t ps;
            ui_power_state(&ps);
            printf("[zustand] %s: %s, Helligkeit %d %%\n", arg, M[ps.mode], ps.level);
        } else if (!strcmp(word, "turn")) {
            int n = atoi(arg), dir = n < 0 ? -1 : 1;
            for (int i = 0; i < n * dir; i++) ui_input_detent(dir);
        } else if (!strcmp(word, "key")) {
            static const char *const NAMES[] = {"up", "down", "left", "right", "enter", "back",
                                                "play", "mute", "view", "rotation"};
            for (int i = 0; i < (int)(sizeof NAMES / sizeof NAMES[0]); i++) {
                if (!strcmp(arg, NAMES[i])) ui_input_key((ui_key_t)i);
            }
        } else if (!strcmp(word, "shot")) {
            if (s_hooks.shot) {
                bool ok = s_hooks.shot(arg);
                printf("Bildschirmfoto %s: %s\n", ok ? "gespeichert" : "fehlgeschlagen", arg);
            }
        } else if (!strcmp(word, "echo")) {
            ui_frames_section(arg);
            printf("== %s\n", arg); /* Markierung im Protokoll */
            fflush(stdout);
            if (s_hooks.echo) s_hooks.echo(arg);
        } else if (!strcmp(word, "quit")) {
            ui_frames_section(NULL);
            if (s_hooks.quit) s_hooks.quit();
        } else if (word[0]) {
            printf("Unbekannter Schritt: %s\n", step);
        }
    }
    lv_timer_delete(t);
    free(s_buf);
    s_buf = s_rest = NULL;
}

void ui_script_start(const char *script, const ui_script_hooks_t *hooks)
{
    if (!script || !*script || s_buf) return;
    s_buf = s_rest = strdup(script);
    if (!s_buf) return;
    if (hooks) s_hooks = *hooks;
    lv_timer_create(step_cb, 0, NULL);
}
