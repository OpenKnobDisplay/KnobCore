/* SPDX-FileCopyrightText: 2026 KnobCore contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_start.c – Startbild mit Fortschritt (siehe ui_start.h).
 *
 * Ein Bogen läuft wie ein Drehregler auf, die Wortmarke gleitet von unten herein, darüber klein die Version. Je Takt
 * gibt es einen Rechenschritt des Moduls, dazwischen zeichnet LVGL: So bleibt das Bild in Bewegung.
 *
 * Dahinter leuchten drei weiche Lichtflecken in der Farbe des Bogens und zwei Nachbartönen. Sie kreisen langsam und
 * wachsen mit dem Fortschritt vom Schein um den Regler bis fast an den Rand. Gerechnet wird in einem eigenen Thread
 * (am Gerät ~27 ms je Bild, auf dem anderen Kern): Im UI-Takt verlängerte es den Start um gut 1,5 s.
 */
#include "ui_start.h"

#include "ui_apps.h"
#include "ui_core.h"
#include "ui_imgproc.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

#define DIAL 70      /* Radius des Bogens */
#define INTRO_MS 1300 /* schneller läuft der Bogen nie auf, sonst blitzt das Bild nur auf */
#define FADE_MS 450

static lv_obj_t *s_root, *s_dial, *s_dot, *s_mark, *s_shield;
static uint32_t s_t0, s_fade_t0, s_color;
static float s_shown, s_done; /* gezeigter und echter Fortschritt */
static bool s_fading;

/* Leuchten: grob gerechnet (GN × GN Stützpunkte alle GS Pixel), dann dazwischen linear vergrößert. Der Zuschlag aus
 * DITHER verteilt die Rundung auf 565-Farben: sonst stünden im Dunkeln sichtbare Stufen. */
#define GS 8
#define GN (UI_D / GS + 2)
#define GLOW_MS 50 /* nicht öfter neu rechnen: Jedes Mal wird das ganze Bild gezeichnet, und es wandert nur langsam */
#define WARM_MS 30 /* so lange je Bild vorab rechnen (der letzte Schritt darf überziehen) */
#define GLOW_F 5   /* Nachkommabits der Stützpunkte */
static lv_obj_t *s_glow;
static lv_draw_buf_t *s_glow_buf[2]; /* gezeigtes und nächstes Bild */
static int s_glow_shown;
static uint16_t (*s_grid)[GN][3];
static uint32_t s_glow_t;
/* Auftrag an den Thread; unter der Sperre */
static struct {
    pthread_t thread;
    pthread_mutex_t lock;
    pthread_cond_t wake;
    bool want, done, quit; /* rechnen; fertig, noch nicht gezeigt; Ende */
    lv_color_t c;
    float p, t, bloom;
    lv_draw_buf_t *buf;
} s_job = {.lock = PTHREAD_MUTEX_INITIALIZER, .wake = PTHREAD_COND_INITIALIZER};
static bool s_job_on;
static const uint8_t DITHER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

/* p = Fortschritt, t = ms seit dem Start, bloom = 0…1 beim Ausblenden */
static void glow_grid(lv_color_t c, float p, float t, float bloom)
{
    const lv_color_hsv_t h = lv_color_to_hsv(c);
    /* Nachbartöne: warme Farben Richtung Rot und Gold, alle anderen Richtung Blau (reines Grün wirkte grell) */
    static const int WARM[3] = {0, -44, 10}, COOL[3] = {0, 50, 24};
    const int *hue = h.h < 75 || h.h > 330 ? WARM : COOL;
    static const float SPEED[3] = {0.00062f, -0.00047f, 0.00039f}, PHASE[3] = {2.4f, 5.2f, 0.6f};
    const float grow = p * p * (3 - 2 * p), breath = 1 + 0.07f * sinf(t * 0.0031f);
    const float power = (0.16f + 0.84f * grow) * breath * (1 + 0.35f * bloom);
    float x[3], y[3], inv[3], col[3][3];
    for (int k = 0; k < 3; k++) {
        const float a = PHASE[k] + t * SPEED[k], way = 26 + 74 * grow + 10 * sinf(t * 0.0013f + PHASE[k]);
        const float sigma = (64 + 72 * grow + 40 * bloom) * (k ? 0.92f : 1);
        x[k] = UI_R + cosf(a) * way, y[k] = UI_R + sinf(a) * way;
        inv[k] = 1 / (sigma * sigma);
        const int sat = h.s ? (h.s > 90 ? h.s : 90) : 0; /* leuchtet erst satt; graue Akzente bleiben grau */
        const lv_color_t q = lv_color_hsv_to_rgb((uint16_t)((h.h + hue[k] + 360) % 360), (uint8_t)sat, 100);
        const float w = power * (k ? 0.50f : 0.62f) * (float)(1 << GLOW_F);
        col[k][0] = q.red * w, col[k][1] = q.green * w, col[k][2] = q.blue * w;
    }
    const float top = 250.0f * (1 << GLOW_F);
    for (int j = 0; j < GN; j++) {
        for (int i = 0; i < GN; i++) {
            const float px = (float)(i * GS), py = (float)(j * GS), cx = px - UI_R, cy = py - UI_R;
            float edge = 1 - (cx * cx + cy * cy) / (float)(UI_R * UI_R); /* zum Rand hin ins Schwarze */
            edge = edge <= 0 ? 0 : edge * (2 - edge);
            float v[3] = {0};
            for (int k = 0; k < 3; k++) {
                const float dx = px - x[k], dy = py - y[k];
                float f = 1 / (1 + (dx * dx + dy * dy) * inv[k]);
                f *= f * edge;
                for (int n = 0; n < 3; n++) v[n] += col[k][n] * f;
            }
            for (int n = 0; n < 3; n++) s_grid[j][i][n] = (uint16_t)(v[n] > top ? top : v[n]);
        }
    }
}

static void glow_paint(lv_draw_buf_t *buf)
{
    for (int y = 0; y < UI_D; y++) {
        uint16_t *out = (uint16_t *)(buf->data + (size_t)y * buf->header.stride);
        /* nur im runden Display; der Rest bleibt schwarz */
        const int half = (int)ui_chord_width(y, 1) / 2 + 1, from = UI_R - half > 0 ? (UI_R - half) / GS : 0;
        const int until = UI_R + half < UI_D ? UI_R + half : UI_D;
        const int j = y / GS, fy = y % GS;
        const uint8_t *dith = DITHER[y & 3];
        int a[3], b[3];
        for (int n = 0; n < 3; n++) a[n] = s_grid[j][from][n] * (GS - fy) + s_grid[j + 1][from][n] * fy;
        for (int i = from, x = from * GS; x < until; i++) {
            int v[3], d[3];
            for (int n = 0; n < 3; n++) {
                b[n] = s_grid[j][i + 1][n] * (GS - fy) + s_grid[j + 1][i + 1][n] * fy;
                v[n] = a[n] * GS;
                d[n] = b[n] - a[n];
                a[n] = b[n];
            }
            /* v: 8 Bit Farbe mit GLOW_F + 6 Nachkommabits */
            for (int k = 0; k < GS && x < UI_D; k++, x++) {
                const int t = dith[x & 3];
                const int r = (v[0] + (t << (GLOW_F + 5))) >> (GLOW_F + 9); /* 5 Bit: Stufe 8, Zuschlag 0…7,5 */
                const int g = (v[1] + (t << (GLOW_F + 4))) >> (GLOW_F + 8); /* 6 Bit: Stufe 4 */
                const int l = (v[2] + (t << (GLOW_F + 5))) >> (GLOW_F + 9);
                out[x] = (uint16_t)(r << 11 | g << 5 | l);
                v[0] += d[0], v[1] += d[1], v[2] += d[2];
            }
        }
    }
}

static void *glow_main(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&s_job.lock);
    for (;;) {
        while (!s_job.want && !s_job.quit) pthread_cond_wait(&s_job.wake, &s_job.lock);
        if (s_job.quit) break;
        s_job.want = false;
        const lv_color_t c = s_job.c;
        const float p = s_job.p, t = s_job.t, bloom = s_job.bloom;
        lv_draw_buf_t *buf = s_job.buf;
        pthread_mutex_unlock(&s_job.lock);
        glow_grid(c, p, t, bloom);
        glow_paint(buf);
        pthread_mutex_lock(&s_job.lock);
        s_job.done = true;
    }
    pthread_mutex_unlock(&s_job.lock);
    return NULL;
}

static void glow_free(void)
{
    if (s_job_on) {
        pthread_mutex_lock(&s_job.lock);
        s_job.quit = true;
        pthread_cond_signal(&s_job.wake);
        pthread_mutex_unlock(&s_job.lock);
        pthread_join(s_job.thread, NULL);
        s_job_on = false;
    }
    for (int i = 0; i < 2; i++) {
        if (s_glow_buf[i]) lv_draw_buf_destroy(s_glow_buf[i]);
        s_glow_buf[i] = NULL;
    }
    free(s_grid);
    s_grid = NULL;
    s_glow = NULL;
}

static void glow_create(lv_obj_t *parent)
{
    s_grid = malloc(sizeof *s_grid * GN);
    for (int i = 0; i < 2; i++) {
        s_glow_buf[i] = lv_draw_buf_create(UI_D, UI_D, LV_COLOR_FORMAT_RGB565, 0);
        if (s_glow_buf[i]) lv_draw_buf_clear(s_glow_buf[i], NULL);
    }
    s_job.want = s_job.done = s_job.quit = false;
    if (s_grid && s_glow_buf[0] && s_glow_buf[1]) s_job_on = pthread_create(&s_job.thread, NULL, glow_main, NULL) == 0;
    if (!s_job_on) { /* ohne Leuchten geht es auch */
        glow_free();
        return;
    }
    s_glow_shown = 0;
    s_glow = lv_image_create(parent);
    lv_image_set_src(s_glow, s_glow_buf[0]);
    lv_obj_set_clickable(s_glow, false);
    s_glow_t = lv_tick_get() - GLOW_MS;
    s_job.done = true; /* gleich den ersten Auftrag geben */
}

/* Fertiges Bild zeigen und das nächste in Auftrag geben; wartet nie auf den Thread */
static void glow_tick(uint32_t now, lv_color_t c, float bloom)
{
    if (!s_glow || lv_tick_diff(now, s_glow_t) < GLOW_MS) return;
    pthread_mutex_lock(&s_job.lock);
    const bool done = s_job.done;
    if (done) {
        s_glow_shown = !s_glow_shown;
        s_job.done = false;
        s_job.want = true;
        s_job.c = c;
        s_job.p = s_shown;
        s_job.t = (float)lv_tick_diff(now, s_t0);
        s_job.bloom = bloom;
        s_job.buf = s_glow_buf[!s_glow_shown];
        pthread_cond_signal(&s_job.wake);
    }
    pthread_mutex_unlock(&s_job.lock);
    if (!done) return;
    s_glow_t = now;
    lv_draw_buf_flush_cache(s_glow_buf[s_glow_shown], NULL);
    lv_image_set_src(s_glow, s_glow_buf[s_glow_shown]);
    lv_obj_invalidate(s_glow);
}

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
    glow_create(s_root);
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
        /* mehrere kurze Schritte je Bild: Jedes Bild kostet am Gerät selbst Zeit, bei einem Schritt je Bild ginge der
         * größte Teil des Starts fürs Zeichnen drauf */
        const uint32_t w0 = lv_tick_get();
        do s_done = warm ? clamp01(warm()) : 1;
        while (s_done < 1 && lv_tick_elaps(w0) < WARM_MS);
        if (s_done >= 1) printf("[ui] Startbild: vorab gerechnet nach %u ms\n", (unsigned)lv_tick_elaps(s_t0));
    }
    s_shown = fminf(s_done, s_shown + dt * 1000.0f / INTRO_MS);
    const int end = 135 + (int)lroundf(270 * ui_ease_out(s_shown));
    const lv_color_t c = s_color ? lv_color_hex(s_color) : ui_accent();
    glow_tick(now, c, s_fading ? clamp01((float)lv_tick_diff(now, s_fade_t0) / FADE_MS) : 0);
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
    glow_free();
    s_root = s_shield = NULL;
}
