/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_lists.c – Bausteine für Eingaben und Listen, die jede App braucht: Trefferkreise fürs Tippen, Listen
 * mit Auswahl und Federposition, Feder und Easing, verzögertes Ausblenden. (Bisher Teil von ui_nav.c.)
 */
#include "ui_core.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ Trefferkreise */

#define MAX_HITS 48
typedef struct {
    int id;
    int32_t x, y, r;
} hit_t;
static hit_t s_hits[MAX_HITS];
static int s_n_hits;

void ui_hits_clear(void)
{
    s_n_hits = 0;
}

void ui_hit_add(int id, int32_t x, int32_t y, int32_t r)
{
    if (s_n_hits < MAX_HITS) s_hits[s_n_hits++] = (hit_t){id, x, y, r};
}

int ui_hit_test(int32_t x, int32_t y)
{
    /* Nächster Trefferkreis, mit Fingertoleranz: knapp daneben zählt noch, bei Überlappung gewinnt
     * der Kreis, dessen Rand am nächsten liegt */
    int best = UI_HIT_NONE;
    float best_d = (float)UI_TOUCH_SLACK;
    for (int i = 0; i < s_n_hits; i++) {
        float d = hypotf((float)(x - s_hits[i].x), (float)(y - s_hits[i].y)) - (float)s_hits[i].r;
        if (d <= best_d) {
            best_d = d;
            best = s_hits[i].id;
        }
    }
    return best;
}

/* ------------------------------------------------------------------ Listen und Feder */

#define MAX_LISTS 24
static ui_list_t s_lists[MAX_LISTS];
static int s_n_lists;

ui_list_t *ui_list(const char *key, int count)
{
    ui_list_t *l = NULL;
    for (int i = 0; i < s_n_lists; i++) {
        if (!strcmp(s_lists[i].key, key)) l = &s_lists[i];
    }
    if (!l && s_n_lists < MAX_LISTS) l = &s_lists[s_n_lists++];
    else if (!l) { /* voll: die am längsten unbenutzte Liste ersetzen (nicht immer dieselbe) */
        l = &s_lists[0];
        for (int i = 1; i < MAX_LISTS; i++) {
            if ((int32_t)(s_lists[i].used - l->used) < 0) l = &s_lists[i];
        }
    }
    if (strcmp(l->key, key) != 0) {
        memset(l, 0, sizeof *l);
        snprintf(l->key, sizeof l->key, "%s", key);
    }
    l->used = lv_tick_get();
    if (count > 0 && l->sel > count - 1) l->sel = count - 1;
    if (l->sel < 0) l->sel = 0;
    return l;
}

void ui_list_move(ui_list_t *l, int count, int n)
{
    int before = l->sel, v = l->sel + n;
    l->sel = v < 0 ? 0 : v > count - 1 ? count - 1 : v;
    if (l->sel != before) {
        ui_haptic(0);
    } else {
        l->vel += UI_RUBBER_KICK * (n > 0 ? 1 : -1);
        ui_haptic(1);
    }
}

void ui_list_jump(ui_list_t *l, int sel)
{
    l->sel = sel < 0 ? 0 : sel;
    l->pos = (float)l->sel;
    l->vel = 0;
}

/* Gestaffeltes Einblenden nach dem Laden (motion.appear): Mitte zuerst, Nachbarn je STAGGER später */
#define APPEAR_STAGGER_MS 35
#define APPEAR_MS         UI_DUR_MEDIUM
float ui_list_appear(ui_list_t *l, int dist, float *dy)
{
    *dy = 0;
    if (!l->appear_t) return 1;
    if (l->appear_t == UI_APPEAR_NEXT) l->appear_t = lv_tick_get() | 1; /* beginnt mit diesem Bild */
    int32_t el = (int32_t)lv_tick_elaps(l->appear_t);
    float k = ui_ease_out((float)(el - dist * APPEAR_STAGGER_MS) / APPEAR_MS);
    *dy = (1 - k) * 14;
    if (el > APPEAR_MS + 4 * APPEAR_STAGGER_MS) l->appear_t = 0;
    return k;
}

void ui_lists_appear_again(void)
{
    for (int i = 0; i < s_n_lists; i++) s_lists[i].appear_t = UI_APPEAR_NEXT;
}

void ui_spring_step(float *pos, float *vel, float target, float dt, float omega, float zeta)
{
    int n = (int)ceilf(dt * 120);
    if (n < 1) n = 1;
    float h = dt / (float)n;
    for (int i = 0; i < n; i++) {
        *vel += (omega * omega * (target - *pos) - 2 * zeta * omega * *vel) * h;
        *pos += *vel * h;
    }
}

float ui_ease_out(float t)
{
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    float u = 1 - t;
    return 1 - u * u * u * u;
}

float ui_ease_in_out(float t)
{
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2;
}

/* Federn aller Listen einen Schritt weiter (aus dem Takt des Moduls) */
void ui_lists_step(float dt)
{
    for (int i = 0; i < s_n_lists; i++) {
        ui_list_t *l = &s_lists[i];
        if (l->held) continue; /* folgt dem Finger */
        float target = (float)l->sel;
        if (fabsf(target - l->pos) > 0.002f || fabsf(l->vel) > 0.01f) {
            ui_spring_step(&l->pos, &l->vel, target, dt, UI_SPRING_LIST);
        } else {
            l->pos = target;
            l->vel = 0;
        }
    }
}

/* ------------------------------------------------------------------ verzögertes Ausblenden */

#define HIDE_MAX 128
static lv_obj_t *s_hide[HIDE_MAX];
static int s_n_hide;

void ui_hide_later(lv_obj_t *o)
{
    if (lv_obj_is_hidden(o)) return; /* schon aus: nichts zu tun */
    for (int i = 0; i < s_n_hide; i++) {
        if (s_hide[i] == o) return;
    }
    if (s_n_hide < HIDE_MAX) s_hide[s_n_hide++] = o;
    else lv_obj_set_hidden(o, true); /* Liste voll: sofort */
}

void ui_show(lv_obj_t *o)
{
    for (int i = 0; i < s_n_hide; i++) {
        if (s_hide[i] == o) {
            s_hide[i] = s_hide[--s_n_hide];
            break;
        }
    }
    lv_obj_set_hidden(o, false);
}

void ui_vis_commit(void)
{
    for (int i = 0; i < s_n_hide; i++) lv_obj_set_hidden(s_hide[i], true);
    s_n_hide = 0;
}
