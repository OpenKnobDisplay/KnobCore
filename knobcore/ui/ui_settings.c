/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_settings.c – Einstellungsspeicher des Rahmens (settings.py im Emulator).
 *
 * Alle Module teilen sich einen Text; jedes meldet seinen Abschnitt an (ui_settings_register): Zahlen als
 * Tabelle, alles andere über eigene Lese- und Schreibfunktionen. Die App SoKnob steht in sok_settings.c.
 *
 * Format: eine Zeile pro Wert, „schlüssel=wert“. Unbekannte Schlüssel werden ignoriert, fehlende
 * behalten ihren Standardwert – so bleiben alte Dateien nach Updates lesbar.
 *
 *   brightness=70
 *   view=RINCON_…\t1                         Titelansicht je Raum
 *   recent=Titel\tUntertitel\tCover\tURI\tID\tArt\tMetadaten
 *
 * Tabulator, Zeilenumbruch und Backslash in Texten werden als \t, \n, \\ geschrieben.
 * Im Simulator liegt die Datei unter ~/.config/soknob/, auf dem Gerät steht derselbe Text im NVS
 * (ui_config_t.settings_read/settings_write, sk_settings.c im Board). Gespeichert wird gebündelt erst
 * SAVE_DELAY_MS nach der letzten Änderung: Drehen an einem Wert schreibt so nicht bei jeder Raste.
 */
#include "ui_core.h"
#include "ui_estimate.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

ui_settings_t ui_cfg = {
    .brightness = 70, /* AMOLED: helle Flächen kosten Strom, 70 % ist gut lesbar */
    .brightness_battery = 50, /* im Akkubetrieb dunkler: hält länger */
    .rotation_mode = 1,
    .dim_after = 30,
    .sleep_after = 300,
    .sleep_battery = 30, /* Akku: wach kostet am meisten, und das Wecken geht schnell */
    .off_after = 0, /* Akku: im Schlaf zieht das Gerät wenig, und ausgeschaltet fehlte die Uhr */
    .standby = STANDBY_DIGITAL,
    .standby_battery = STANDBY_OFF, /* Akku: die Uhr kostet Strom, Display aus hält länger */
    .clock_off = 30, /* Akku: nach der Uhr ganz aus */
    .standby_brightness = 35,
    .standby_brightness_battery = 35,
    .transition = 0,
    .glass_level = 1,
    .design = 1, /* Glas-Design als Vorgabe (Emulator: classic) */
    .accent = 0,
    .lift_wake = 1,
    .palm_sleep = 1,
    .touch_wake = 1,
    .use_min = UI_EST_USE_MIN,
    .batt = {100, 100, 100, 100},
    .debug = 0,
};

static char s_path[256];
static char *(*s_read)(void);
static void (*s_write)(const char *text, size_t len);
static lv_timer_t *s_save_timer;
#define SAVE_DELAY_MS 1500

/* wachsender Text im Speicher (statt FILE*, damit Datei und NVS denselben Weg nehmen) */
struct ui_settings_buf_s {
    char *p;
    size_t n, cap;
};
typedef ui_settings_buf_t buf_t;

static void put(buf_t *b, const char *s, size_t n)
{
    if (!b->p && b->cap) return; /* früher schon kein Speicher */
    if (b->n + n + 1 > b->cap) {
        size_t cap = (b->n + n + 1) * 2 < 4096 ? 4096 : (b->n + n + 1) * 2;
        char *q = realloc(b->p, cap);
        if (!q) {
            free(b->p);
            b->p = NULL;
            b->cap = 1;
            return;
        }
        b->p = q, b->cap = cap;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

static void puts_(buf_t *b, const char *s)
{
    put(b, s, strlen(s));
}

void ui_settings_put(buf_t *b, const char *fmt, ...)
{
    char tmp[300];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n > 0) put(b, tmp, (size_t)n < sizeof tmp ? (size_t)n : sizeof tmp - 1);
}

/* Zahlenwerte des Rahmens; die Reihenfolge bestimmt nur die Reihenfolge in der Datei */
static const ui_settings_int_t FIELDS[] = {
    {"brightness", &ui_cfg.brightness},
    {"brightness_battery", &ui_cfg.brightness_battery},
    {"rotation_mode", &ui_cfg.rotation_mode},
    {"dim_after", &ui_cfg.dim_after},
    {"sleep_after", &ui_cfg.sleep_after},
    {"sleep_battery", &ui_cfg.sleep_battery},
    /* bis KnobCore 0.2.0 „off_after“: Dessen Werte stammten aus der Zeit ohne Prozessorschlaf, daher nicht übernommen */
    {"power_off_after", &ui_cfg.off_after},
    {"standby", &ui_cfg.standby},
    {"standby_battery", &ui_cfg.standby_battery},
    {"clock_off", &ui_cfg.clock_off},
    {"standby_brightness", &ui_cfg.standby_brightness},
    {"standby_brightness_battery", &ui_cfg.standby_brightness_battery},
    {"transition", &ui_cfg.transition},
    {"design", &ui_cfg.design},
    {"glass_level", &ui_cfg.glass_level},
    {"accent", &ui_cfg.accent},
    {"text_size", &ui_cfg.text_size},
    {"lift_wake", &ui_cfg.lift_wake},
    {"palm_sleep", &ui_cfg.palm_sleep},
    {"touch_wake", &ui_cfg.touch_wake},
    {"use_min", &ui_cfg.use_min},
    {"batt_awake", &ui_cfg.batt.awake},
    {"batt_clock", &ui_cfg.batt.clock},
    {"batt_dark", &ui_cfg.batt.dark},
    {"batt_charge", &ui_cfg.batt.charge},
    {"debug", &ui_cfg.debug},
};

static bool shell_parse(const char *key, char *val)
{
    if (strcmp(key, "language")) return false;
    sk_i18n_set_code(val); /* Kürzel der Sprachdatei, z. B. "en" (Nummern ändern sich mit neuen Sprachen) */
    return true;
}

static void shell_build(buf_t *b)
{
    ui_settings_put(b, "language=%s\n", sk_i18n_code());
}

static const ui_settings_section_t SHELL_SECTION = {
    .ints = FIELDS,
    .n_ints = (int)(sizeof FIELDS / sizeof FIELDS[0]),
    .parse = shell_parse,
    .build = shell_build,
};

/* angemeldete Abschnitte: der Rahmen zuerst, dann die Apps */
#define MAX_SECTIONS 8
static const ui_settings_section_t *s_sections[MAX_SECTIONS] = {&SHELL_SECTION};
static int s_n_sections = 1;

void ui_settings_register(const ui_settings_section_t *s)
{
    for (int i = 0; i < s_n_sections; i++) {
        if (s_sections[i] == s) return;
    }
    if (s_n_sections < MAX_SECTIONS) s_sections[s_n_sections++] = s;
}

/* ------------------------------------------------------------------ Texte maskieren */

void ui_settings_put_escaped(buf_t *b, const char *s)
{
    for (; s && *s; s++) {
        if (*s == '\t') puts_(b, "\\t");
        else if (*s == '\n') puts_(b, "\\n");
        else if (*s == '\r') puts_(b, "\\r");
        else if (*s == '\\') puts_(b, "\\\\");
        else put(b, s, 1);
    }
}

/* Nächstes Feld bis Tabulator lesen und dabei entmaskieren; *p rückt hinter den Tabulator */
char *ui_settings_field(char **p)
{
    char *start = *p, *w = *p, *r = *p;
    if (!start) return NULL;
    while (*r && *r != '\t') {
        if (*r == '\\' && r[1]) {
            r++;
            *w++ = *r == 't' ? '\t' : *r == 'n' ? '\n' : *r == 'r' ? '\r' : *r;
            r++;
        } else {
            *w++ = *r++;
        }
    }
    *p = *r ? r + 1 : NULL;
    *w = 0;
    return start;
}

/* ------------------------------------------------------------------ Laden, Speichern */

static void parse_line(char *line)
{
    char *eq = strchr(line, '=');
    if (!eq) return;
    *eq = 0;
    char *key = line, *val = eq + 1;
    for (int s = 0; s < s_n_sections; s++) {
        const ui_settings_section_t *sec = s_sections[s];
        for (int i = 0; i < sec->n_ints; i++) {
            if (!strcmp(key, sec->ints[i].key)) {
                *sec->ints[i].val = atoi(val);
                return;
            }
        }
    }
    for (int s = 0; s < s_n_sections; s++) {
        if (s_sections[s]->parse && s_sections[s]->parse(key, val)) return;
    }
}

/* ganze Datei als Text (Simulator) */
static char *read_file(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return NULL; /* erster Start: Standardwerte */
    buf_t b = {0};
    char chunk[1024];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, f)) > 0) put(&b, chunk, n);
    fclose(f);
    return b.p;
}

void ui_settings_load(const ui_config_t *cfg)
{
    snprintf(s_path, sizeof s_path, "%s", cfg->settings_path ? cfg->settings_path : "");
    s_read = cfg->settings_read;
    s_write = cfg->settings_write;
    char *text = s_read ? s_read() : s_path[0] ? read_file(s_path) : NULL;
    if (!text) return;
    ui_cfg.standby_brightness_battery = 0; /* fehlt in älteren Einstellungen, siehe unten */
    for (char *line = text, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        size_t n = strlen(line);
        while (n && line[n - 1] == '\r') line[--n] = 0;
        parse_line(line);
    }
    free(text);
    /* Bis KnobCore 0.2.0 galt ein Wert für USB und Akku: übernehmen */
    if (ui_cfg.standby_brightness_battery <= 0) ui_cfg.standby_brightness_battery = ui_cfg.standby_brightness;
}

void ui_settings_set_language(int lang)
{
    sk_i18n_set(lang);
    ui_settings_save();
}

/* Text aller Einstellungen bauen (NULL ohne Speicher): je Abschnitt erst die Zahlen, dann der Rest */
static char *build(size_t *len)
{
    buf_t b = {0};
    puts_(&b, "# SoKnob-Einstellungen (wird vom Gerät geschrieben)\n");
    for (int s = 0; s < s_n_sections; s++) {
        const ui_settings_section_t *sec = s_sections[s];
        for (int i = 0; i < sec->n_ints; i++) ui_settings_put(&b, "%s=%d\n", sec->ints[i].key, *sec->ints[i].val);
        if (sec->build) sec->build(&b);
    }
    *len = b.n;
    return b.p;
}

void ui_settings_flush(void)
{
    if (s_save_timer) {
        lv_timer_delete(s_save_timer);
        s_save_timer = NULL;
    }
    if (!s_write && !s_path[0]) return;
    size_t len = 0;
    char *text = build(&len);
    if (!text) return;
    if (s_write) {
        s_write(text, len);
    } else {
        char tmp[272];
        snprintf(tmp, sizeof tmp, "%s.neu", s_path);
        FILE *f = fopen(tmp, "w");
        if (f) {
            bool ok = fwrite(text, 1, len, f) == len;
            ok = fclose(f) == 0 && ok;
            if (ok) rename(tmp, s_path); /* erst vollständig schreiben, dann ersetzen */
        }
    }
    free(text);
}

void ui_save_settings_now(void)
{
    if (s_save_timer) ui_settings_flush();
}

static void save_timer_cb(lv_timer_t *t)
{
    (void)t;
    s_save_timer = NULL; /* einmaliger Timer löscht sich selbst */
    ui_settings_flush();
}

void ui_settings_save(void)
{
    if (!s_write && !s_path[0]) return;
    if (s_save_timer) {
        lv_timer_reset(s_save_timer);
        return;
    }
    s_save_timer = lv_timer_create(save_timer_cb, SAVE_DELAY_MS, NULL);
    lv_timer_set_repeat_count(s_save_timer, 1);
}

/* ------------------------------------------------------------------ Akzentfarbe */

/* Feste Akzentfarben (Einstellung „Akzentfarbe“ ab 1; 0 = aus dem Cover, dann Grün für Bedienelemente).
 * Hell genug für Schrift und Ringe auf Schwarz und auf Glas; die Reihenfolge ist gespeichert, also nur
 * hinten ergänzen. Bezeichnungen in scr_opts.c (ACCENT_L). */
static const lv_color_t ACCENTS[] = {
    LV_COLOR_MAKE(52, 211, 153),  /* Grün */
    LV_COLOR_MAKE(96, 165, 250),  /* Blau */
    LV_COLOR_MAKE(167, 139, 250), /* Violett */
    LV_COLOR_MAKE(244, 114, 182), /* Pink */
    LV_COLOR_MAKE(248, 113, 113), /* Rot */
    LV_COLOR_MAKE(251, 146, 60),  /* Orange */
    LV_COLOR_MAKE(250, 204, 21),  /* Gelb */
};
#define N_ACCENTS ((int)(sizeof ACCENTS / sizeof ACCENTS[0]))

int ui_text_px(int size)
{
    return ui_cfg.text_size ? (size * 115 + 50) / 100 : size;
}

lv_color_t ui_col_accent(void)
{
    int i = ui_cfg.accent - 1;
    return i >= 0 && i < N_ACCENTS ? ACCENTS[i] : ACCENTS[0];
}

lv_color_t ui_col_accent_dark(void)
{
    lv_color_t c = ui_col_accent(); /* gut ein Drittel der Helligkeit, wie das frühere Dunkelgrün */
    return lv_color_make((uint8_t)(c.red * 35 / 100), (uint8_t)(c.green * 35 / 100), (uint8_t)(c.blue * 35 / 100));
}
