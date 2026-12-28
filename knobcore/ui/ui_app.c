/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_app.c – Rahmen der Oberfläche (Shell; class App in emulator.py ohne die App SoKnob).
 *
 * Ein LVGL-Timer (alle 16 ms) treibt das Modul an, das den Inhalt liefert (ui_module.h, in SoKnob die
 * App SoKnob in sok_app.c). Der Rahmen selbst kümmert sich um das Gerät: Abdunkeln, Schlafmodus mit Uhr,
 * Helligkeit, Akkuanzeige, Hinweise, Gehäusetaste, Sparen und Ausschalten. Alles hier läuft im LVGL-Thread.
 */
#include "lvgl_private.h" /* Display: ausstehende Bereiche */
#include "ui_core.h"
#include "ui_module.h"
#include "ui_script.h"
#include "ui_battery.h"
#include "ui_estimate.h"
#include "ui_start.h"
#include "sk_setup.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

#define TICK_MS      16
/* Der UI-Takt baut die Screens aus dem Zustand neu auf und kostet am Gerät 1–9 ms. Steht noch ein Bild
 * aus, wartet er darauf (Takte dazwischen sieht niemand, sie kosten nur Bildrate), höchstens TICK_IDLE_MS.
 * Ohne ausstehendes Bild läuft er normal alle TICK_MS. Am Gerät (18.12.): im Würfel kamen vorher zwei
 * Takte auf jedes Bild; eine feste 33-ms-Pause nach Takten ohne Bild bremste das Blättern. */
#define TICK_IDLE_MS 33
#define TOAST_MS     2200
#define DIM_LEVEL    0.25f
#define WAKE_OUT_MS  110  /* Wecken: Uhr abdunkeln … */
#define WAKE_DRAW_MS 300  /* … höchstens so lange auf das erste Bild der App warten … */
#define WAKE_IN_MS   260  /* … und die App aufblenden */
#define FADE_OUT_MS  350  /* Standby: erst die Wiedergabe ausblenden, dann die Uhr */
#define ACCENT_SPEED 5.0f /* Akzentfarbe gleitet zur Farbe des Covers (1/s) */
/* Akkuanzeige oben in der Mitte über dem Raumnamen (dort ist der Kreis noch ~120 px breit) */
#define BATT_POLL_MS 1000 /* so oft den Akkustand lesen (I2C, ~0,2 ms); USB an/ab wirkt so binnen 1 s auf die Helligkeit */
#define BATT_W       24   /* Gehäuse ohne Pluspol */
#define BATT_H       12
#define BATT_Y       (UI_D - 34) /* unten in der Mitte: innerhalb der Ringe, in HomeKnob in der Lücke des Rings */
#define BATT_SHOW_MS 4000       /* nach Start und Aufwecken so lange zeigen, dann ausblenden (niedrig: immer) */
#define BATT_FADE    6.0f       /* Ein-/Ausblenden: Anteil je Sekunde */
#define UPD_Y        9          /* Punkt „Update bereit“: oben in der Mitte */
#define UPD_DOT      8    /* Punkt „Update bereit“ */
#define BATT_COL_LOW lv_color_make(255, 90, 80)

static const ui_module_t *s_mod; /* liefert den Inhalt (ui_config_t.module) */
static const char *s_product;    /* Produktname im Menü der Gehäusetaste */
static lv_obj_t *s_toast, *s_dimmer;
static void (*s_set_brightness)(float level); /* Gerät: Panel-Helligkeit; NULL = Fläche (Simulator) */
static void (*s_haptic)(int ms, float strength); /* Gerät: Vibrationsmotor; NULL = keiner */
static int s_brightness_sent = -1;            /* zuletzt ans Panel gesendete Stufe (0–255) */
static ui_glass_t s_toast_glass; /* Glas: Hinweis als Glaspille */
static uint32_t s_last_tick, s_last_input, s_last_detent, s_sleep_t0;
static int32_t s_toast_y;
static bool s_dimmed, s_sleeping;
/* Wecken: Uhr abdunkeln, im Dunkeln zur App wechseln, aufblenden (step_wake) */
static enum { WAKE_NO, WAKE_OUT, WAKE_DRAW, WAKE_IN } s_wake;
static uint32_t s_wake_t; /* Beginn des Abschnitts, 0 = beim nächsten Takt */
static float s_wake_from; /* Helligkeit beim Wecken */
static uint32_t s_refr_n, s_wake_refr; /* fertige Bilder; Stand beim Wechsel zur App */
static int s_sleep_view;  /* 0 auto (nach Zeit), 1 Uhr, 2 aus (per Halten) */
static float s_level = 0; /* angezeigte Helligkeit 0–1 (blendet beim Start weich ein) */
static float s_accent[3]; /* gleitende Akzentfarbe */
static lv_color_t s_accent_set;   /* zuletzt geltende Farbe der Einstellung (UI_COL_ACCENT) */
static lv_color_t s_accent_shown; /* angezeigte Akzentfarbe (an das Modul gemeldet) */
static bool (*s_read_battery)(ui_battery_t *out); /* Gerät: AXP2101; NULL = kein Akku */
static lv_obj_t *s_batt, *s_batt_fill, *s_upd_dot; /* s_upd_dot: Update bereit (oben auf der Wiedergabe) */
static ui_battery_view_t s_batt_view;
static uint32_t s_batt_t;
static bool s_batt_polled, s_batt_armed = true;
static uint32_t s_batt_until, s_batt_last_t; /* sichtbar bis; letzter Takt (Ausblenden) */
static float s_batt_opa;


/* ------------------------------------------------------------------ Hilfen */

int ui_accel(uint32_t dt)
{
    switch (ui_cfg.rotation_mode) {
    case 0: return 1;                             /* Normal */
    case 1: return dt < 35 ? 3 : dt < 90 ? 2 : 1; /* Dynamisch */
    default: return dt < 35 ? 6 : dt < 90 ? 3 : dt < 160 ? 2 : 1; /* Boost */
    }
}

void ui_haptic(int kind)
{
    /* Länge (ms) und Stärke je Art wie HAPTICS im Emulator: tick, bump, confirm, long */
    static const struct {
        int ms;
        float strength;
    } HAPTICS[] = {{6, 0.35f}, {22, 1.0f}, {14, 0.7f}, {28, 0.8f}};
    if (!s_haptic || kind < 0 || kind >= (int)(sizeof HAPTICS / sizeof HAPTICS[0])) return;
    s_haptic(HAPTICS[kind].ms, HAPTICS[kind].strength);
}

void ui_dirty(void)
{
    /* LVGL zeichnet ohnehin nur Geändertes; hier später ggf. den Takt beschleunigen */
}

/* ------------------------------------------------------------------ Hinweis */

static void toast_opa_cb(void *obj, int32_t v)
{
    lv_obj_set_style_opa(obj, (lv_opa_t)v, 0);
    if (!lv_obj_is_hidden(s_toast_glass.img)) lv_obj_set_style_opa(s_toast_glass.img, (lv_opa_t)v, 0);
}

void ui_toast_unsent(void)
{
    ui_toast(TR("Keine Verbindung – nicht gesendet"));
}

void ui_toast_y(int32_t y)
{
    s_toast_y = y ? y : UI_D - 50;
}

void ui_toast(const char *text)
{
    /* einzeilig; passt der Text nicht in die Kreisbreite, läuft er durch */
    int32_t max_w = ui_chord_width(s_toast_y, 34);
    lv_label_set_long_mode(s_toast, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_toast, LV_SIZE_CONTENT);
    lv_label_set_text(s_toast, text);
    lv_obj_update_layout(s_toast);
    if (lv_obj_get_width(s_toast) > max_w) {
        lv_obj_set_width(s_toast, max_w);
        lv_label_set_long_mode(s_toast, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    }
    lv_obj_align(s_toast, LV_ALIGN_TOP_MID, 0, s_toast_y - 15);
    lv_obj_set_hidden(s_toast, false);
    bool glass = ui_glass_on();
    lv_obj_set_style_bg_opa(s_toast, glass ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    if (glass) {
        lv_obj_update_layout(s_toast);
        int32_t w = lv_obj_get_width(s_toast), h = lv_obj_get_height(s_toast);
        ui_glass_style_t st;
        ui_glass_style(&st, UI_GLASS_TOAST_DARK, UI_COL_BLACK, 0);
        ui_glass_place(&s_toast_glass, lv_obj_get_x(s_toast), lv_obj_get_y(s_toast), w, h, h / 2, &st, 0.02f);
        lv_obj_set_style_opa(s_toast_glass.img, 0, 0);
    } else {
        ui_glass_hide(&s_toast_glass);
    }
    lv_anim_delete(s_toast, toast_opa_cb);
    lv_anim_t a; /* einblenden, stehen lassen, ausblenden */
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_toast);
    lv_anim_set_exec_cb(&a, toast_opa_cb);
    lv_anim_set_values(&a, 0, 255);
    lv_anim_set_duration(&a, UI_DUR_SHORT);
    lv_anim_set_reverse_delay(&a, TOAST_MS);
    lv_anim_set_reverse_duration(&a, UI_DUR_SHORT);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

/* ------------------------------------------------------------------ Ausschalten, Neustart */

static void (*s_power_off)(void);
static void (*s_restart)(void);
static void (*s_power_save)(bool on);
static bool s_save_on_usb;
static void update_power_save(void);

/* Akkubetrieb: im Standby ganz ausschalten (Power-Chip), wenn off_after lang niemand bediente. Läuft Musik,
 * zählt die Zeit erst, seit der Funk aus ist. */
static uint32_t s_quiet_t; /* zuletzt Bedienung oder (mit Funk) Musik */

/* Beim Sparen den Funkchip nach dieser Zeit ganz abschalten (~20–50 mA), auch wenn das Modul beschäftigt ist
 * (Musik läuft): Er kostet mehr als alles andere im Standby, und erst ohne ihn darf der Prozessor schlafen.
 * Beim Wecken fragt das Modul seinen Stand neu ab. */
#define UI_RADIO_OFF_MS 5000 /* kurz: Beim Wecken steht die Verbindung nach ~0,5 s wieder */
#define UI_RADIO_LIFT_MS 800 /* nach bloßem Anheben: nur so lange, bis sich die Module abgemeldet haben (Abos) */
/* Nur angehoben (oder angestoßen) und dann nichts bedient: Der Funk startet dabei schon, damit die Verbindung
 * beim ersten Drehen möglichst steht. Kommt keine Bedienung, geht es im Akkubetrieb nach dieser Zeit zurück
 * in den Standby und der Funkchip gleich wieder aus (UI_RADIO_LIFT_MS). */
#define UI_LIFT_ONLY_MS 10000
static bool s_lift_only; /* seit dem Wecken nur Bewegung, keine Bedienung */
static uint32_t s_lift_t; /* wann das Anheben geweckt hat */
/* Wer zum Drücken der Gehäusetaste das Gerät anfasst, weckt es oft schon damit. Der Druck gleich danach soll es
 * nicht wieder schlafen legen, sondern gilt als Wecken. */
#define UI_LIFT_BUTTON_MS 1500
static void (*s_radio_off)(bool off);
static bool s_saving_now;   /* update_power_save: gerade wird gespart */
static uint32_t s_radio_t;  /* zuletzt nicht gespart */
static bool s_radio_is_off;

/* Menü des Knopfs (ui_input_button): 0 = ausschalten, 1 = neu starten */
static void power_action(int arg)
{
    void (*fn)(void) = arg == 0 ? s_power_off : s_restart;
    if (!fn) {
        ui_toast(TR("Nur am Gerät"));
        return;
    }
    ui_save_settings_now();
    fn();
}

void ui_power_menu(void)
{
    static const char *labels[2];
    static const ui_action_fn fns[2] = {power_action, power_action};
    static const int args[2] = {0, 1};
    labels[0] = TR("Ausschalten");
    labels[1] = TR("Neu starten");
    /* Anzahl aus der Liste, nicht von Hand: mit 3 las das Menü über das Ende hinaus (dritter Eintrag mit
     * altem Text oder „Text“, Tippen darauf rief eine ungültige Funktion auf) */
    scr_actions_set_icon(s_mod->icon); /* Symbol der App (unter KnobOS: das des Systems) statt Initialen */
    scr_actions_open(s_product, TR("Gerät"), "", labels, fns, args, (int)(sizeof labels / sizeof labels[0]));
}

/* ------------------------------------------------------------------ Schlafen und Wecken */

bool ui_sleeping(void)
{
    return s_sleeping;
}

/* Akkubetrieb: Die Uhr steht nur eine Weile (ui_cfg.clock_off), dann geht das Display aus. Aus dem Dunkeln führt Tippen
 * erst kurz zur Uhr, noch einmal tippen zur App; Anheben, Drehen und die Taste führen gleich zur App. */
#define UI_PEEK_MS 10000 /* so lange steht die Uhr nach dem Tippen ins Dunkle */
static uint32_t s_clock_t, s_clock_ms; /* Beginn und Dauer der Uhr, 0 = bleibt */
static bool s_clock_gone;              /* Zeit abgelaufen: dunkel */
static bool s_peek;                    /* Uhr nur kurz, nach Tippen ins Dunkle */
static bool s_peek_press;              /* die Berührung, die zur Uhr führte, ist noch nicht zu Ende */
static bool s_turning;                 /* Drehring wird gerade ausgewertet: führt aus dem Dunkeln gleich zur App */
#define PEEK_RELEASE_MS 100

static bool wants_clock(void)
{
    if (s_clock_gone && ui_on_battery()) return false;
    if (s_sleep_view) return s_sleep_view == 1; /* per Halten oder Tippen gewählt */
    return *ui_standby_cfg() != STANDBY_OFF;
}

/* Rest bis zum Ausblenden der Uhr in ms, -1 = bleibt */
static int32_t clock_left(uint32_t now)
{
    if (!s_sleeping || !ui_on_battery() || !s_clock_ms || !wants_clock()) return -1;
    const int32_t left = (int32_t)(s_clock_t + s_clock_ms - now);
    return left > 0 ? left : 0;
}

/* Wischen meldet sich mehrmals (Beginn, Bewegung, Ende): Erst nach dem Loslassen zählt die nächste Berührung */
static void step_peek(uint32_t now)
{
    static uint32_t held;
    static bool was;
    bool down = s_peek_press && !was;
    was = s_peek_press;
    if (!s_peek_press) return;
    for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in)) {
        if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER) down |= lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED;
    }
    if (down) held = now;
    else if (lv_tick_diff(now, held) >= PEEK_RELEASE_MS) s_peek_press = false;
}

static void step_clock_off(uint32_t now)
{
    step_peek(now);
    if (!s_sleeping) return;
    if (!ui_on_battery()) { /* am USB bleibt sie; beim Abziehen beginnt die Zeit */
        s_clock_gone = false;
        s_clock_t = now;
    } else if (clock_left(now) == 0) {
        s_clock_gone = true;
        printf("[ui] Uhr aus, Display dunkel\n");
    }
}

static bool s_home_pending; /* Standby: zur Wiedergabe wechseln, sobald das Bild ausgeblendet ist */

/* Ist das Bild ausgeblendet? Mit Vorzeichen: Beginnt der Standby mitten im Takt (App-Umschalter, langes Halten),
 * liegt s_sleep_t0 nach dem Taktbeginn now. Ohne Vorzeichen galt das als fertig: Die Uhr erschien hell, wurde
 * schwarz und kam dann erst richtig. */
static bool faded_out(uint32_t now)
{
    return (int32_t)(now - s_sleep_t0) >= FADE_OUT_MS;
}

static void enter_sleep(int view, bool fade)
{
    if (!s_sleeping) {
        s_sleeping = true;
        if (s_mod->sleep) s_mod->sleep();
        sk_net_present(false);
        update_power_save();
        /* Nicht sofort: sonst blitzt die Wiedergabe auf, während das Bild noch ausblendet (step_power) */
        s_home_pending = true;
    }
    s_wake = WAKE_NO;
    s_sleep_view = view;
    s_sleep_t0 = lv_tick_get() - (fade ? 0 : FADE_OUT_MS);
    s_clock_t = lv_tick_get();
    s_clock_ms = (uint32_t)ui_cfg.clock_off * 1000;
    s_clock_gone = s_peek = false;
    if (fade) scr_standby_show(-1);
}

/* Sehr langes Halten: Betrieb → Uhr, Uhr → Display aus (hold_standby im Emulator) */
void ui_standby_enter(bool by_hold)
{
    if (!by_hold) {
        enter_sleep(0, true);
        return;
    }
    ui_haptic(3);
    if (!s_sleeping) {
        s_last_input = lv_tick_get();
        enter_sleep(1, true);
    } else if (wants_clock()) {
        enter_sleep(2, true);
    }
}

static void set_calm(bool calm);
static float clock_level(void);

static bool s_motion; /* Lagesensor läuft */

void ui_motion_available(bool on)
{
    s_motion = on;
}

bool ui_motion_present(void)
{
    return s_motion;
}

bool ui_motion_wanted(void)
{
    return s_motion && ui_cfg.lift_wake; /* im Standby wecken, im Betrieb wie eine Bedienung (Dimmen) */
}

bool ui_touch_wanted(void)
{
    return ui_cfg.touch_wake;
}

static bool wake(bool full);

/* Bewegung: im Standby ganz wach, auch aus „Display aus“ per Halten (dort weckt Tippen erst zur Uhr). Im
 * Betrieb zählt sie wie eine Bedienung: gedimmtes Display wird hell, die Zeit bis zum Dimmen beginnt neu. */
void ui_input_motion(void)
{
    if (!ui_motion_wanted()) return;
    const bool lift = s_sleeping || s_lift_only;
    if (s_sleeping) s_lift_t = lv_tick_get();
    wake(true);
    s_lift_only = lift;
}

/* Eine Hand liegt auf (Board: sk_touch.c). Ihr angefangener Tipp soll nichts auslösen: Jede Bedienung per Touch
 * fragt zuerst ui_wake(), und solange der Abbruch läuft, sagt das „weckt nur“. */
static bool s_touch_cancel;
static uint32_t s_touch_cancel_t;
#define TOUCH_CANCEL_MAX_MS 1000 /* Der Chip kann mitten drin verstummen: Dann muss sich das Gerät wecken lassen */

bool ui_palm_wanted(void)
{
    return ui_cfg.palm_sleep;
}

void ui_touch_cancel(bool on)
{
    s_touch_cancel = on;
    s_touch_cancel_t = lv_tick_get();
    if (!on) return;
    for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in)) {
        if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER) lv_indev_wait_release(in);
    }
}

void ui_input_palm(void)
{
    if (s_sleeping || ui_start_showing() || scr_opts_ota_running()) return;
    printf("[ui] Hand aufgelegt: Standby\n");
    ui_haptic(1);
    /* Ohne Ausblenden: Unter der Hand sieht es niemand, und die Uhr soll gleich da sein. Höchstens so hell wie sie,
     * sonst leuchtete die Uhr kurz auf */
    enter_sleep(0, false);
    s_level = fminf(s_level, clock_level());
}

bool ui_touch_cancelled(void)
{
    return s_touch_cancel && lv_tick_diff(lv_tick_get(), s_touch_cancel_t) < TOUCH_CANCEL_MAX_MS;
}

/* full: aus dem Dunkeln gleich zur App statt erst zur Uhr */
static bool wake(bool full)
{
    full |= s_turning;
    if (ui_touch_cancelled() || (s_peek_press && s_sleeping && !full)) return false;
    set_calm(false);
    s_last_input = lv_tick_get();
    s_dimmed = false;
    s_lift_only = false; /* Bedienung; ui_input_motion setzt es danach wieder */
    if (s_sleeping) printf("[ui] Wecken aus Ansicht %d\n", s_sleep_view); /* selten, hilft bei Fehlersuche */
    /* Display aus (Akkubetrieb oder per Halten): erst zur Uhr. Nicht, solange die App noch ausblendet (s_home_pending). */
    if (s_sleeping && !full && !wants_clock() && !s_home_pending && (s_sleep_view == 2 || ui_on_battery())) {
        enter_sleep(1, false);
        s_peek = ui_on_battery();
        if (s_peek) s_clock_ms = UI_PEEK_MS;
        s_peek_press = true;
        return false;
    }
    if (s_sleeping) {
        s_sleeping = false;
        sk_net_present(true);
        update_power_save();
        s_sleep_view = 0;
        s_batt_until = (lv_tick_get() + BATT_SHOW_MS) | 1; /* Akkusymbol kurz zeigen */
        if (scr_standby_shown()) { /* sonst blendete die App gerade erst aus: einfach wieder heller */
            s_wake = WAKE_OUT;
            s_wake_t = 0;
            s_wake_from = s_level;
        }
        if (s_mod->wake) s_mod->wake();
        return false;
    }
    return true;
}

bool ui_wake(void)
{
    return wake(false);
}

bool ui_wake_app(void)
{
    return wake(true);
}

static bool s_preview; /* Einstellungen: Uhr-Vorschau sichtbar */

/* Uhr-Vorschau, solange eine Uhr-Einstellung bearbeitet wird (nicht bei „Display aus“) */
static void step_preview(void)
{
    char line[96];
    bool on = !s_sleeping && *ui_standby_cfg() != STANDBY_OFF && ui_opt_clock_preview(line, sizeof line);
    static int shown_view = -1;
    if (on) {
        if (!s_preview || shown_view != *ui_standby_cfg()) scr_standby_show(*ui_standby_cfg());
        shown_view = *ui_standby_cfg();
        scr_standby_preview(line);
    } else if (s_preview) {
        scr_standby_preview(NULL);
        scr_standby_show(-1);
        shown_view = -1;
    }
    s_preview = on;
}

static float clock_level(void)
{
    return 0.02f + 0.98f * powf(*ui_clock_brightness_cfg() / 100.0f, 1.6f);
}

/* Ziel-Helligkeit; Gammakurve, damit die Stufen 10 … 100 % gleichmäßig wirken */
static float brightness_goal(uint32_t now)
{
    if (s_sleeping) {
        if (!wants_clock() || !faded_out(now)) return 0;
        return clock_level();
    }
    if (s_preview) return clock_level(); /* Vorschau in der Helligkeit der Uhr */
    float b = 0.05f + 0.95f * powf(*ui_brightness_cfg() / 100.0f, 1.6f);
    return b * (s_dimmed ? DIM_LEVEL : 1.0f);
}

static bool s_on_battery; /* letzte Messung der Akkuanzeige: Akku da, kein USB-Strom */

static bool on_battery(void)
{
    return s_on_battery;
}

bool ui_on_battery(void)
{
    return s_on_battery;
}

/* Sparmaßnahmen (Gerät: Funk-Sparmodus) nur im Standby und im Akkubetrieb, mit save_on_usb auch am USB.
 * Aufruf bei Schlafen, Wecken und jeder Akkumessung (USB im Standby ein-/ausgesteckt). */
static void update_power_save(void)
{
    static bool saving;
    bool want = s_sleeping && (s_on_battery || s_save_on_usb);
    s_saving_now = want;
    if (want == saving || !s_power_save) return;
    saving = want;
    s_power_save(want);
}

int *ui_brightness_cfg(void)
{
    return s_on_battery ? &ui_cfg.brightness_battery : &ui_cfg.brightness;
}

int *ui_sleep_cfg(void)
{
    return s_on_battery ? &ui_cfg.sleep_battery : &ui_cfg.sleep_after;
}

int *ui_standby_cfg(void)
{
    return s_on_battery ? &ui_cfg.standby_battery : &ui_cfg.standby;
}

int *ui_clock_brightness_cfg(void)
{
    return s_on_battery ? &ui_cfg.standby_brightness_battery : &ui_cfg.standby_brightness;
}

lv_color_t ui_accent(void)
{
    return s_accent_shown;
}

const ui_module_t *ui_module(void)
{
    return s_mod;
}

/* Modul beschäftigt (SoKnob: Musik läuft): Ausschalten wartet, solange der Funk das noch beobachtet */
static bool mod_busy(void)
{
    return s_mod->busy && s_mod->busy();
}

static void step_radio(uint32_t now)
{
    if (!s_saving_now) s_radio_t = now;
    bool off = s_saving_now && lv_tick_diff(now, s_radio_t) >= (s_lift_only ? UI_RADIO_LIFT_MS : UI_RADIO_OFF_MS);
    if (off == s_radio_is_off || !s_radio_off) return;
    s_radio_is_off = off;
    printf("[ui] Funkchip %s\n", off ? "aus (Standby)" : "an");
    s_radio_off(off);
}

static void step_off(uint32_t now)
{
    step_radio(now);
    /* Ohne Funk weiß das Modul nicht, ob es noch beschäftigt ist (die Musik kann längst aus sein): dann zählt
     * die Zeit. */
    if (!s_sleeping || (mod_busy() && !s_radio_is_off)) s_quiet_t = now;
    /* Aus zieht fast nichts; Einschalten mit der Gehäusetaste startet neu (Einstellungen bleiben) */
    if (s_sleeping && ui_cfg.off_after && on_battery() && s_power_off &&
        lv_tick_diff(now, s_quiet_t) >= (uint32_t)ui_cfg.off_after * 1000) {
        printf("[ui] Ausschalten nach %d min im Standby (Akku)\n", ui_cfg.off_after / 60);
        ui_save_settings_now();
        s_power_off();
        s_quiet_t = now; /* kehrt nur zurück, wenn es nicht klappte: nicht in jedem Takt erneut */
    }
}

void ui_power_state(ui_power_state_t *out)
{
    out->level = (int)(s_level * 100.0f + 0.5f);
    out->playing = mod_busy();
    if (s_sleeping) out->mode = wants_clock() ? UI_PM_CLOCK : UI_PM_DARK;
    else out->mode = s_dimmed ? UI_PM_DIMMED : UI_PM_ACTIVE;
}

/* Modul wartet auf etwas, das man sehen soll: hell lassen, aber nicht endlos (Akku) */
#define UI_KEEP_ON_MAX_MS (10 * 60 * 1000u)
#define UI_SETUP_ON_MS    (2 * 60 * 1000u) /* WLAN-Einrichtung: Zeit, das Handy zu holen und den Code zu scannen */
static bool keep_on(uint32_t now)
{
    static bool was;
    const int32_t idle = (int32_t)(now - s_last_input);
    const bool mod = s_mod->keep_on && s_mod->keep_on();
    /* nur angehoben: nicht. Sonst bliebe es bei jedem Anstoßen minutenlang hell, wenn der Server gerade fehlt */
    const bool want = !s_sleeping && !(s_lift_only && on_battery()) && (mod || scr_wifi_showing());
    const bool on = want && idle < (int32_t)(mod ? UI_KEEP_ON_MAX_MS : UI_SETUP_ON_MS);
    if (was && !want && !s_sleeping) s_last_input = now; /* fertig: das Ergebnis nicht sofort dimmen */
    was = on;
    return on;
}

/* Übergang von der Uhr zur App allein über die Helligkeit: Das kostet keine Rechenzeit. Die Uhr über die App
 * hinweg auszublenden hieß, jedes Bild voll zu mischen; gleich nach dem Prozessorschlaf blieben davon nur ein,
 * zwei Bilder übrig, und die Uhr wurde erst hell und sprang dann um. Gibt die Helligkeit zurück. */
static float step_wake(uint32_t now, float goal)
{
    /* nicht ganz 0: dabei legte sich das Panel schlafen; so wacht es aus „Display aus“ auch schon jetzt auf */
    const float dark = 1.0f / 255;
    if (!s_wake_t) s_wake_t = now | 1;
    const int32_t dt = (int32_t)(now - s_wake_t);
    const float t = dt > 0 ? (float)dt : 0;
    if (s_wake == WAKE_OUT) {
        const float l = s_wake_from * (1 - t / WAKE_OUT_MS);
        if (l > dark) return l;
        scr_standby_show(-1);
        s_wake = WAKE_DRAW;
        s_wake_t = now | 1;
        s_wake_refr = s_refr_n;
        return dark;
    }
    if (s_wake == WAKE_DRAW) {
        /* Erst aufblenden, wenn die App gezeichnet ist. Nicht warten, bis nichts mehr aussteht: Läuft ein langer
         * Titel durch, steht immer ein Bild aus, und das Display bliebe schwarz. */
        if (s_refr_n == s_wake_refr && t < WAKE_DRAW_MS) return dark;
        s_wake = WAKE_IN;
        s_wake_t = now | 1;
        return dark;
    }
    if (t >= WAKE_IN_MS) {
        s_wake = WAKE_NO;
        return goal;
    }
    const float x = t / WAKE_IN_MS;
    return dark + (goal - dark) * x * x * (3 - 2 * x);
}

static void step_power(uint32_t now, float dt)
{
    /* now stammt vom Taktbeginn; eine Eingabe im selben Takt setzt s_last_input danach. lv_tick_diff
     * hielt das für einen Überlauf (~49 Tage Ruhe) und schickte sofort in den Standby – so erschien nach
     * Tippen auf „WLAN“ (Start des Hotspots dauert) die Uhr statt der Einrichtung. */
    /* Ein Update lädt: weder dimmen noch schlafen noch zurückspringen, der Fortschritt bleibt sichtbar */
    if (scr_opts_ota_running()) s_last_input = now;
    const bool keep = keep_on(now);
    int32_t since = (int32_t)(now - s_last_input);
    uint32_t idle = since > 0 ? (uint32_t)since : 0;
    uint32_t sleep_ms = (uint32_t)*ui_sleep_cfg() * 1000, dim_ms = (uint32_t)ui_cfg.dim_after * 1000;
    if (s_lift_only && on_battery() && sleep_ms > UI_LIFT_ONLY_MS) sleep_ms = UI_LIFT_ONLY_MS;
    if (sleep_ms && dim_ms >= sleep_ms) dim_ms = sleep_ms / 2; /* kündigt den Standby an */
    if (!s_sleeping && !keep && sleep_ms && idle >= sleep_ms) {
        enter_sleep(0, true);
    } else if (!s_dimmed && !s_sleeping && !keep && dim_ms && idle >= dim_ms) {
        s_dimmed = true;
    }
    /* Ohne Bedienung zur Startansicht des Moduls (es prüft selbst, ob es passt). Nicht, solange das
     * Mehr-Menü offen ist oder die WLAN-Einrichtung läuft. */
    if (!s_sleeping && idle >= UI_HOME_AFTER_MS && !scr_actions_open_now() && !scr_wifi_showing() && s_mod->home) {
        s_mod->home(false);
    }
    step_clock_off(now);
    /* dunkel, oder die Uhr deckt im selben Bild alles ab (scr_standby_show gleich darunter) */
    if (s_home_pending &&
        (!s_sleeping || s_level < 0.01f || (wants_clock() && faded_out(now)))) {
        if (s_sleeping && s_mod->home) s_mod->home(true); /* im Ausblenden geweckt: bleibt, wo es war */
        s_home_pending = false;
    }
    /* Uhr erscheint, sobald das Bild ausgeblendet ist; per Halten aufgerufen auch bei „Display aus“ */
    if (s_sleeping && wants_clock() && faded_out(now)) {
        scr_standby_show(*ui_standby_cfg() == STANDBY_OFF ? STANDBY_DIGITAL : *ui_standby_cfg());
    } else if (s_sleeping && !wants_clock() && s_level < 0.01f) {
        scr_standby_show(STANDBY_OFF);
    }
    step_off(now);
    step_preview();
    scr_standby_tick(now);
    /* Helligkeit gleitet (Start, Aufwecken, Dimmen, Schlafen) statt zu springen. Auf dem Gerät
     * regelt das die Panel-Helligkeit; im Simulator eine schwarze Fläche über allem. */
    float goal = brightness_goal(now);
    if (s_wake != WAKE_NO) s_level = step_wake(now, goal);
    else if (fabsf(goal - s_level) > 0.004f) s_level += (goal - s_level) * (1 - expf(-dt * 10));
    else s_level = goal;
    if (s_set_brightness) { /* Gerät: Panel regeln, nur bei geänderter Stufe senden */
        int step = (int)(s_level * 255 + 0.5f);
        if (step != s_brightness_sent) {
            s_brightness_sent = step;
            s_set_brightness(s_level);
        }
        return;
    }
    lv_opa_t o = (lv_opa_t)((1 - s_level) * 255);
    lv_obj_set_hidden(s_dimmer, o == 0);
    if (lv_obj_get_style_bg_opa(s_dimmer, 0) != o) lv_obj_set_style_bg_opa(s_dimmer, o, 0);
}

/* ------------------------------------------------------------------ Akkuanzeige */

/* Symbol wie in der Werks-Firmware: Umriss mit Pluspol, Füllung nach Ladestand; nur im Akkubetrieb */
static void battery_create(void)
{
    s_batt = ui_plain(lv_layer_top());
    lv_obj_set_size(s_batt, BATT_W + 3, BATT_H);
    lv_obj_set_pos(s_batt, UI_R - (BATT_W + 3) / 2, BATT_Y);
    lv_obj_t *body = ui_plain(s_batt);
    lv_obj_set_size(body, BATT_W, BATT_H);
    lv_obj_set_style_border_width(body, 2, 0);
    lv_obj_set_style_border_color(body, UI_COL_LIGHT, 0);
    lv_obj_set_style_border_opa(body, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(body, 3, 0);
    lv_obj_t *tip = ui_plain(s_batt);
    lv_obj_set_size(tip, 2, BATT_H / 2);
    lv_obj_set_pos(tip, BATT_W + 1, BATT_H / 4);
    lv_obj_set_style_bg_color(tip, UI_COL_LIGHT, 0);
    lv_obj_set_style_bg_opa(tip, LV_OPA_COVER, 0);
    s_batt_fill = ui_plain(s_batt);
    lv_obj_set_pos(s_batt_fill, 4, 4);
    lv_obj_set_style_bg_opa(s_batt_fill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_batt_fill, 1, 0);
    lv_obj_set_size(s_batt_fill, 1, BATT_H - 8);
    lv_obj_set_hidden(s_batt_fill, true);
    lv_obj_set_hidden(s_batt, true);

    s_upd_dot = ui_plain(lv_layer_top());
    lv_obj_set_size(s_upd_dot, UPD_DOT, UPD_DOT);
    lv_obj_set_style_radius(s_upd_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_upd_dot, LV_OPA_COVER, 0);
    lv_obj_set_hidden(s_upd_dot, true);
}

static int s_batt_percent = 100; /* letzter Ladestand (100 ohne Akku oder ohne Messung) */
static ui_battery_t s_batt_last;  /* letzte Messung für die Einstellung „Akku“ */
static bool s_batt_ok;

bool ui_battery_last(ui_battery_t *out)
{
    *out = s_batt_last;
    return s_read_battery && s_batt_polled && s_batt_ok;
}

/* Genug Strom für ein Update über WLAN? Am USB immer, am Akku erst ab UI_UPDATE_MIN_BATTERY % (bricht der
 * Strom beim Schreiben ab, startet das alte Programm, aber das Update ist verloren) */
bool ui_power_ok_for_update(void)
{
    return !s_on_battery || s_batt_percent >= UI_UPDATE_MIN_BATTERY;
}

static void step_battery(uint32_t now)
{
    if (!s_read_battery) return;
    if (!s_batt_polled || lv_tick_diff(now, s_batt_t) >= BATT_POLL_MS) {
        s_batt_polled = true;
        s_batt_t = now;
        ui_battery_t b = {0};
        bool ok = s_read_battery(&b);
        s_batt_last = b;
        s_batt_ok = ok;
        const bool was = s_on_battery;
        s_on_battery = ok && b.present && !b.usb;
        /* USB abgezogen oder angesteckt: Zeit bis zum Standby neu beginnen. Am Akku ist sie viel kürzer, das
         * Display ginge sonst beim Abziehen sofort aus. */
        if (was != s_on_battery && !s_sleeping) {
            s_last_input = now;
            s_dimmed = false;
        }
        static ui_estimate_use_t use; /* Bedienzeit am Akku, für die Restlaufzeit in den Einstellungen */
        const int use_min = ui_estimate_use(&use, now, s_on_battery, !s_sleeping, ui_cfg.use_min);
        if (use_min >= 0) {
            printf("[ui] Bedienung am Akku: %d min je Tag (vorher %d)\n", use_min, ui_cfg.use_min);
            ui_cfg.use_min = use_min;
            ui_settings_save();
        }
        static ui_estimate_learn_t learn; /* auf den eingebauten Akku einmessen */
        const ui_estimate_cfg_t ec = ui_estimate_cfg();
        const ui_battery_mode_t bm = ui_battery_mode(&b, ok);
        if (ui_estimate_learn(&learn, now, ui_battery_percent(&b),
                              bm == UI_BATT_DISCHARGING ? UI_EST_BATTERY : bm == UI_BATT_CHARGING ? UI_EST_CHARGING : UI_EST_IDLE,
                              !s_sleeping ? UI_EST_AWAKE : wants_clock() ? UI_EST_CLOCK : UI_EST_DARK, &ec, &ui_cfg.batt)) {
            printf("[ui] Akku eingemessen: wach %d %%, Uhr %d %%, dunkel %d %%, Laden %d %%\n", ui_cfg.batt.awake,
                   ui_cfg.batt.clock, ui_cfg.batt.dark, ui_cfg.batt.charge);
            ui_settings_save();
        }
        update_power_save();
        s_batt_percent = ok && b.present ? b.percent : 100;
        /* im Standby sähe sie niemand, und sie kommt nur einmal: beim Wecken melden */
        if (!s_sleeping && ui_battery_warn(&b, ok, &s_batt_armed)) ui_toast(TR("Akku fast leer"));
        ui_battery_view_t v = ui_battery_view(&b, ok);
        if (v.fill != s_batt_view.fill || v.low != s_batt_view.low) {
            int inner = BATT_W - 8;
            int w = inner * v.fill / 100;
            lv_obj_set_size(s_batt_fill, w > 0 ? w : 1, BATT_H - 8);
            lv_obj_set_hidden(s_batt_fill, v.fill == 0);
            lv_obj_set_style_bg_color(s_batt_fill, v.low ? BATT_COL_LOW : UI_COL_LIGHT, 0);
        }
        s_batt_view = v;
    }
    /* Nur kurz nach Start und Aufwecken, bei niedrigem Stand immer; weich ein- und ausblenden.
     * Im Standby aus: steht sonst stundenlang an derselben Stelle (Einbrennen). */
    if (!s_batt_until) s_batt_until = (now + BATT_SHOW_MS) | 1; /* Start */
    bool want = s_batt_view.show && !s_sleeping &&
                (s_batt_view.low || (int32_t)(s_batt_until - now) > 0);
    float dt = s_batt_last_t ? (float)lv_tick_diff(now, s_batt_last_t) / 1000.0f : 0;
    s_batt_last_t = now;
    float goal = want ? 1.0f : 0.0f;
    if (s_batt_opa < goal) s_batt_opa = fminf(goal, s_batt_opa + dt * BATT_FADE);
    else if (s_batt_opa > goal) s_batt_opa = fmaxf(goal, s_batt_opa - dt * BATT_FADE);
    if (s_sleeping || s_wake == WAKE_OUT) s_batt_opa = 0; /* erst mit der App, nicht über der Uhr */
    bool show = s_batt_opa > 0.01f;
    if (lv_obj_is_hidden(s_batt) == show) lv_obj_set_hidden(s_batt, !show);
    if (show) ui_opa(s_batt, s_batt_opa);
}

/* Update bereit: kleiner Punkt in der Akzentfarbe oben mittig auf der Wiedergabe, bis installiert ist.
 * Im Standby aus (Einbrennen). */
static void step_update_dot(void)
{
    bool show = scr_opts_update_ready() && !s_sleeping && (!s_mod->at_home || s_mod->at_home());
    if (show) {
        lv_obj_set_pos(s_upd_dot, UI_R - UPD_DOT / 2, UPD_Y);
        ui_bg(s_upd_dot, s_accent_shown);
    }
    if (lv_obj_is_hidden(s_upd_dot) == show) lv_obj_set_hidden(s_upd_dot, !show);
}

/* ------------------------------------------------------------------ Takt */

lv_color_t ui_accent_target(void)
{
    lv_color_t hint;
    if (ui_cfg.accent == 0 && s_mod && s_mod->accent_hint && s_mod->accent_hint(&hint)) return hint;
    return UI_COL_ACCENT;
}

static void step_accent(float dt)
{
    if (!lv_color_eq(s_accent_set, UI_COL_ACCENT)) {
        s_accent_set = UI_COL_ACCENT;
        ui_spinner_color(s_accent_set);
    }
    lv_color_t target = ui_accent_target();
    float t[3] = {target.red, target.green, target.blue}, k = 1 - expf(-dt * ACCENT_SPEED);
    for (int i = 0; i < 3; i++) {
        if (fabsf(t[i] - s_accent[i]) > 0.5f) s_accent[i] += (t[i] - s_accent[i]) * k;
        else s_accent[i] = t[i];
    }
    lv_color_t c = lv_color_make((uint8_t)lroundf(s_accent[0]), (uint8_t)lroundf(s_accent[1]),
                                 (uint8_t)lroundf(s_accent[2]));
    if (!lv_color_eq(c, s_accent_shown)) {
        s_accent_shown = c;
        if (s_mod->accent_changed) s_mod->accent_changed(c);
    }
}

static void refr_ready_cb(lv_event_t *e)
{
    (void)e;
    s_refr_n++;
}

/* Steht noch ein Bild aus (ungültige Bereiche, die LVGL noch nicht gezeichnet hat)? */
static bool frame_pending(void)
{
    const lv_display_t *d = lv_display_get_default();
    return d && (d->inv_p > 0 || d->rendering_in_progress);
}

/* ------------------------------------------------------------------ Ruhiger Standby */

/* Im Standby ändert sich höchstens einmal pro Minute etwas (Uhr). Dann laufen UI-Takt, Bildaufbau und
 * Touch-Abfrage seltener: der Prozessor schläft öfter (Vorarbeit für Light-Sleep). Jede Eingabe stellt
 * über ui_wake() sofort wieder auf schnell. */
#define CALM_TICK_MS  250 /* UI-Takt und Bildaufbau */
#define CALM_TOUCH_MS 100 /* Touch-Abfrage: Tippen weckt weiterhin ohne spürbare Verzögerung */
static lv_timer_t *s_tick_timer;
static bool s_calm;

static void set_calm(bool calm)
{
    if (calm == s_calm) return;
    s_calm = calm;
    if (s_tick_timer) lv_timer_set_period(s_tick_timer, calm ? CALM_TICK_MS : TICK_MS);
    lv_display_t *d = lv_display_get_default();
    lv_timer_t *refr = d ? lv_display_get_refr_timer(d) : NULL;
    if (refr) lv_timer_set_period(refr, calm ? CALM_TICK_MS : LV_DEF_REFR_PERIOD);
    for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in)) {
        if (lv_indev_get_type(in) != LV_INDEV_TYPE_POINTER) continue;
        lv_timer_t *rt = lv_indev_get_read_timer(in);
        if (rt) lv_timer_set_period(rt, calm ? CALM_TOUCH_MS : LV_DEF_REFR_PERIOD);
    }
    if (!calm && s_tick_timer) lv_timer_ready(s_tick_timer); /* gleich den nächsten Takt */
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    uint32_t now = lv_tick_get();
    if (s_last_tick && frame_pending() && lv_tick_diff(now, s_last_tick) < TICK_IDLE_MS) return;
    uint64_t t0 = ui_frames_clock();
    float dt = s_last_tick ? (float)lv_tick_diff(now, s_last_tick) / 1000.0f : TICK_MS / 1000.0f;
    if (dt > 0.1f) dt = 0.1f;
    s_last_tick = now;

    ui_glass_set_level(ui_cfg.glass_level); /* Glaseffekt (Menüs sofort, Wiedergabe ab dem nächsten Cover) */
    if (s_mod->poll) s_mod->poll(now, dt);
    step_accent(dt);
    if (scr_wifi_tick(now)) ui_wake_app(); /* Einrichtung: nur bei Änderung wecken (Einbrennen) */
    if (s_mod->tick) s_mod->tick(now, dt, !s_sleeping);
    ui_start_tick(now, dt, s_mod->warm);
    step_power(now, dt);
    step_battery(now);
    step_update_dot();
    scr_opts_ota_poll();
    ui_frames_tick(t0);
    /* ruhig, sobald das Bild im Standby steht (Helligkeit angekommen, keine Vorschau, kein Hinweis) */
    /* Uhr nur kurz zu sehen (s_peek): nicht ruhig und damit auch kein Prozessorschlaf. Der wechselt, wer das Bild hält (das
     * flackert), und mit der langsamen Touch-Abfrage ginge ein kurzer zweiter Tipp verloren. */
    set_calm(s_sleeping && s_level == brightness_goal(now) && !s_preview && !s_peek_press && !(s_peek && wants_clock()));
}

/* ------------------------------------------------------------------ Prozessorschlaf */

ui_doze_t ui_doze(void)
{
    /* s_calm: Helligkeit angekommen, keine Vorschau. Ohne ausgeschalteten Funk nicht schlafen: Der Treiber
     * des Funkchips verträgt keine Pausen, also erst schlafen, wenn er aus ist. */
    if (!s_saving_now || !s_radio_is_off || !s_calm || s_home_pending) return UI_DOZE_NO;
    return wants_clock() ? UI_DOZE_CLOCK : UI_DOZE_DARK;
}

bool ui_doze_tick(void)
{
    uint32_t now = lv_tick_get();
    step_battery(now); /* USB eingesteckt: beendet das Sparen und damit den Schlaf */
    step_clock_off(now);
    step_off(now);
    return scr_standby_tick(now);
}

int32_t ui_doze_left(void)
{
    return clock_left(lv_tick_get());
}

bool ui_doze_draw(lv_draw_buf_t *buf)
{
    return scr_standby_draw_to(buf);
}

void ui_doze_touch(void)
{
    for (lv_indev_t *in = lv_indev_get_next(NULL); in; in = lv_indev_get_next(in)) {
        if (lv_indev_get_type(in) == LV_INDEV_TYPE_POINTER) lv_indev_wait_release(in);
    }
    ui_wake();
}

/* ------------------------------------------------------------------ Schnittstelle */

bool ui_init(const ui_config_t *cfg)
{
    s_set_brightness = cfg->set_brightness;
    s_haptic = cfg->haptic;
    s_read_battery = cfg->battery;
    s_power_off = cfg->power_off;
    s_restart = cfg->restart;
    s_power_save = cfg->power_save;
    s_radio_off = cfg->radio_off;
    s_save_on_usb = cfg->save_on_usb;
    scr_opts_rotation_init(cfg->rotation, cfg->set_rotation);
    scr_opts_system_init(cfg->version, cfg->factory_reset, cfg->ota_status, cfg->ota_start);
    bool fonts_ok = true;
    if (cfg->fonts) {
        for (int i = 0; i < UI_FONT_WEIGHT_COUNT; i++) {
            fonts_ok &= ui_fonts_add((ui_font_weight_t)i, cfg->fonts[i].data, cfg->fonts[i].size);
        }
    } else {
        fonts_ok = ui_fonts_init(cfg->font_dir);
    }
    s_mod = cfg->module;
    s_product = cfg->product ? cfg->product : "";
    if (!s_mod) {
        printf("[ui] kein Modul angegeben (ui_config_t.module)\n");
        return false;
    }
    if (s_mod->register_settings) s_mod->register_settings(); /* eigener Abschnitt im Einstellungstext */
    ui_settings_load(cfg);
    if (s_mod->init) s_mod->init();
    s_accent_set = s_accent_shown = UI_COL_ACCENT;
    s_accent[0] = UI_COL_ACCENT.red;
    s_accent[1] = UI_COL_ACCENT.green;
    s_accent[2] = UI_COL_ACCENT.blue;
    s_toast_y = UI_D - 50;
    s_last_input = lv_tick_get();

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, UI_COL_BLACK, 0);
    lv_obj_set_scrollable(scr, false);

    if (s_mod->create) s_mod->create(scr);

    /* Hinweis-Pille unten (D - 50 wie im Emulator), zu lange Texte laufen durch */
    ui_glass_create(&s_toast_glass, scr); /* unter der Schrift */
    s_toast = lv_label_create(scr);
    lv_obj_set_style_text_font(s_toast, ui_font(15, UI_FONT_SEMIBOLD), 0);
    lv_obj_set_style_text_color(s_toast, UI_COL_WHITE, 0);
    lv_obj_set_style_bg_color(s_toast, lv_color_make(36, 36, 40), 0);
    lv_obj_set_style_bg_opa(s_toast, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_toast, 15, 0);
    lv_obj_set_style_pad_hor(s_toast, 14, 0);
    lv_obj_set_style_pad_ver(s_toast, 6, 0);
    lv_obj_set_hidden(s_toast, true);

    if (s_mod->create_top) s_mod->create_top(scr); /* z. B. Startbild über den Hinweisen */
    ui_start_create(scr, s_mod->start);
    scr_standby_create(scr); /* Standby-Uhr darüber */
    scr_wifi_create(scr);    /* WLAN-Einrichtung über allem */

    s_dimmer = ui_plain(lv_layer_top()); /* Helligkeit (nur Simulator), unter der Eingabefläche */
    lv_obj_set_size(s_dimmer, UI_D, UI_D);
    lv_obj_set_style_bg_color(s_dimmer, UI_COL_BLACK, 0);
    lv_obj_set_style_bg_opa(s_dimmer, LV_OPA_COVER, 0);
    lv_obj_move_to_index(s_dimmer, 0);
    if (s_set_brightness) lv_obj_set_hidden(s_dimmer, true);
    battery_create();
    lv_obj_move_to_index(s_batt, 0); /* unter der Abdunkelung (Simulator) */

    lv_display_add_event_cb(lv_display_get_default(), refr_ready_cb, LV_EVENT_REFR_READY, NULL);
    s_tick_timer = lv_timer_create(tick_cb, TICK_MS, NULL);
    ui_debug_init(cfg); /* zuletzt: Anzeige liegt über allem */
    return fonts_ok;
}

/* ------------------------------------------------------------------ Gehäusetaste, Halten */

bool ui_button_wakes(void)
{
    return s_sleeping || (s_lift_only && lv_tick_diff(lv_tick_get(), s_lift_t) < UI_LIFT_BUTTON_MS);
}

void ui_input_button(ui_btn_event_t ev)
{
    if (ui_start_showing() && ev == UI_BTN_CLICK) return; /* Startbild: Halten (Ausschalten) geht weiter */
    /* Mehrere Apps: der Umschalter entscheidet zuerst (App-Auswahl); ein offenes Menü bestätigt immer */
    if (ev != UI_BTN_NONE && !scr_actions_open_now() && s_mod->button && s_mod->button((int)ev)) {
        ui_dirty();
        return;
    }
    switch (ev) {
    case UI_BTN_CLICK: /* wie beim Handy: Bildschirm aus bzw. ganz aufwecken */
        if (scr_actions_open_now()) {
            scr_actions_confirm(); /* Menü offen: Ring wählt, Taste bestätigt */
        } else if (ui_button_wakes()) {
            ui_wake_app(); /* aus „Display aus“ nicht erst zur Uhr */
        } else {
            ui_haptic(1);
            ui_standby_enter(false);
        }
        break;
    case UI_BTN_HOLD:
        if (ui_sleeping()) ui_wake_app();
        ui_haptic(3);
        ui_power_menu();
        break;
    case UI_BTN_NONE: return;
    }
    ui_dirty();
}

void ui_input_key(ui_key_t key)
{
    if (s_mod && s_mod->key && !ui_start_showing()) s_mod->key((int)key);
}

void ui_input_tap(int x, int y)
{
    if (s_mod && s_mod->tap && !ui_start_showing()) s_mod->tap(x, y);
}

void ui_input_long_press(int x, int y)
{
    if (s_mod && s_mod->long_press && !ui_start_showing()) s_mod->long_press(x, y);
}

void ui_input_hold(void)
{
    ui_standby_enter(true);
}

#define WAKE_PAUSE_MS 250 /* so lange muss der Ring ruhen, bis er nach dem Wecken wieder etwas verstellt */

bool ui_wake_turn(void)
{
    static bool waking;
    static uint32_t last;
    const uint32_t now = lv_tick_get(), pause = lv_tick_diff(now, last);
    last = now;
    if (!wake(true)) {
        waking = true;
        return false;
    }
    if (waking && pause < WAKE_PAUSE_MS) return false;
    waking = false;
    return true;
}

void ui_input_detent(int n)
{
    uint32_t now = lv_tick_get(), dt = lv_tick_diff(now, s_last_detent);
    s_last_detent = now;
    /* Das Gerät liefert Rasten gebündelt, wenn die UI gerade zeichnete (z. B. n = 3 nach 100 ms).
     * Beschleunigung (ui_accel) bewertet den Abstand je Raste, nicht je Bündel – sonst wirkte
     * „Dynamisch“ bei langsamen Bildern wie „Normal“. Im Emulator kommt jede Raste einzeln. */
    /* Drehen zählt im Betrieb wie Berühren: gedimmtes Display wird hell, die Zeit bis zum Dimmen beginnt
     * neu. Bisher erledigte das jede App selbst (SoKnob ja, App-Auswahl und Einstellungen nicht). Im
     * Standby entscheidet weiter das Modul (erste Bedienung weckt nur). */
    if (n && !s_sleeping) ui_wake();
    s_turning = true;
    if (n && s_mod->detent && !ui_start_showing()) s_mod->detent(n, dt / (uint32_t)abs(n));
    s_turning = false;
}
