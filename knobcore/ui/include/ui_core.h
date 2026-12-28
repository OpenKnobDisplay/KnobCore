/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui_core.h – interne Schnittstellen des Kerns der Oberfläche (künftig KnobCore): Rahmen, Einstellungen,
 * Bausteine, Glas-Design, Wertelisten, Mehr-Menü, Standby, WLAN-Einrichtung.
 *
 * Der Kern kennt keine App: kein Sonos, kein Spotify, keine Cover. Was er vom Inhalt braucht, holt er über
 * das Modul (ui_module.h) oder über Haken, die ein Modul setzt (ui_glass_set_source, ui_tile_set_loader,
 * scr_opts_set_header …). Die App SoKnob hat ihre eigenen Schnittstellen in soknob/ui_priv.h.
 *
 *   ui_app.c       Rahmen: Takt, Helligkeit, Dimmen, Standby, Akku, Hinweise, Gehäusetaste
 *   ui_settings.c  Einstellungsspeicher mit Abschnitten je Modul
 *   ui_lists.c     Trefferkreise, Listen mit Feder, verzögertes Ausblenden
 *   ui_widgets.c   Bausteine: Kopfzeile, Knopf, Kachel, Platzhalter …
 *   ui_glass.c     Glas-Design
 *   scr_opts.c     Wertelisten und Geräte-Einstellungen
 */
#pragma once

#include "sk_i18n.h"
#include "ui.h"
#include "ui_estimate.h"
#include "ui_glassproc.h"
#include "ui_theme.h"

#include <string.h>

#define UI_HIT_NONE 0 /* kein Trefferkreis getroffen (ui_hit_test) */
struct ui_header_s;

/* Setzer, die nur bei Änderung etwas tun: Die Screens bauen sich in jedem Takt neu auf; unveränderte
 * Werte dürfen dabei nichts neu zeichnen lassen (Positionen und hidden prüft LVGL selbst). */
bool ui_label_text_is(lv_obj_t *l, const char *t); /* Vergleich auch bei gekürztem Text („…“) */
static inline void ui_text(lv_obj_t *l, const char *t)
{
    if (!ui_label_text_is(l, t)) lv_label_set_text(l, t);
}
static inline void ui_opa(lv_obj_t *o, float a)
{
    lv_opa_t v = (lv_opa_t)(a <= 0 ? 0 : a >= 1 ? 255 : a * 255);
    if (lv_obj_get_style_opa(o, 0) != v) lv_obj_set_style_opa(o, v, 0);
}
static inline void ui_color(lv_obj_t *l, lv_color_t c)
{
    if (!lv_color_eq(lv_obj_get_style_text_color(l, 0), c)) lv_obj_set_style_text_color(l, c, 0);
}
static inline void ui_bg(lv_obj_t *o, lv_color_t c)
{
    if (!lv_color_eq(lv_obj_get_style_bg_color(o, 0), c)) lv_obj_set_style_bg_color(o, c, 0);
}
/* Beliebige Stil-Eigenschaft nur bei Änderung setzen (Zahl, Zeiger bzw. Farbe), z. B.
 * ui_style_num(o, LV_STYLE_RADIUS, 12, 0) statt lv_obj_set_style_radius(o, 12, 0) */
/* Zentrieren nur, wenn noch nicht zentriert (lv_obj_center setzt sonst jedes Mal Stile neu) */
static inline void ui_center(lv_obj_t *o)
{
    if (lv_obj_get_style_align(o, 0) != LV_ALIGN_CENTER || lv_obj_get_style_x(o, 0) != 0 ||
        lv_obj_get_style_y(o, 0) != 0)
        lv_obj_center(o);
}

/* Verzögertes Ausblenden für Screens, die pro Takt „alles aus, Benötigtes an“ machen: Sonst wird
 * jedes sichtbare Objekt zweimal umgeschaltet und damit in jedem Bild neu gezeichnet.
 * ui_hide_later() merkt das Objekt nur vor; ui_vis(o, false) bzw. ui_show() nimmt es wieder heraus;
 * ui_vis_commit() (nach jedem Takt, ui_nav.c) blendet die übrigen wirklich aus. */
void ui_hide_later(lv_obj_t *o);
void ui_show(lv_obj_t *o);
void ui_vis_commit(void);
static inline void ui_vis(lv_obj_t *o, bool hidden)
{
    if (hidden) ui_hide_later(o);
    else ui_show(o);
}

static inline void ui_style_num(lv_obj_t *o, lv_style_prop_t prop, int32_t num, lv_style_selector_t sel)
{
    lv_style_value_t v;
    if (lv_obj_get_local_style_prop(o, prop, &v, sel) == LV_STYLE_RES_FOUND && v.num == num) return;
    v.num = num;
    lv_obj_set_local_style_prop(o, prop, v, sel);
}
static inline void ui_style_ptr(lv_obj_t *o, lv_style_prop_t prop, const void *ptr, lv_style_selector_t sel)
{
    lv_style_value_t v;
    if (lv_obj_get_local_style_prop(o, prop, &v, sel) == LV_STYLE_RES_FOUND && v.ptr == ptr) return;
    v.ptr = ptr;
    lv_obj_set_local_style_prop(o, prop, v, sel);
}
static inline void ui_style_color(lv_obj_t *o, lv_style_prop_t prop, lv_color_t c, lv_style_selector_t sel)
{
    lv_style_value_t v;
    if (lv_obj_get_local_style_prop(o, prop, &v, sel) == LV_STYLE_RES_FOUND && lv_color_eq(v.color, c)) return;
    v.color = c;
    lv_obj_set_local_style_prop(o, prop, v, sel);
}


/** Trefferkreise: vor jedem Aufbau eines Screens leeren, dann Kreise eintragen. */
void ui_hits_clear(void);
void ui_hit_add(int id, int32_t x, int32_t y, int32_t r);
int ui_hit_test(int32_t x, int32_t y);

/** Liste mit Auswahl und Federposition (sel / list_pos / list_vel im Emulator). */
#define UI_LIST_KEY_LEN 176 /* Schlüssel einer Liste; reicht für Spotify-Ebenen („music:sp:“ + Kennung, sok_*) */
typedef struct {
    char key[UI_LIST_KEY_LEN];
    uint32_t used; /* letzter Zugriff; volle Tabelle: die am längsten unbenutzte Liste weicht */
    int sel;
    float pos, vel;
    uint32_t appear_t; /* Beginn des gestaffelten Einblendens, 0 = fertig, UI_APPEAR_NEXT = beim nächsten Bild */
    bool held;         /* der Finger zieht die Liste: keine Feder, pos folgt dem Finger */
} ui_list_t;
#define UI_APPEAR_NEXT 0xFFFFFFFFu
void ui_lists_appear_again(void);

/** Liste zu einem Schlüssel (legt sie bei Bedarf an; sel wird auf count begrenzt). */
ui_list_t *ui_list(const char *key, int count);
/** Auswahl um n verschieben; am Ende federt die Liste kurz über (Gummiband). */
void ui_list_move(ui_list_t *l, int count, int n);
/** Position sofort auf die Auswahl setzen (ohne Feder), z. B. beim Öffnen. */
void ui_list_jump(ui_list_t *l, int sel);
/** Einblenden: Deckkraft (0–1) und Versatz eines Eintrags im Abstand dist zur Auswahl. */
float ui_list_appear(ui_list_t *l, int dist, float *dy);

/** Feder in Teilschritten (spring_step im Emulator). omega rad/s, zeta Dämpfung. */
void ui_spring_step(float *pos, float *vel, float target, float dt, float omega, float zeta);
#define UI_SPRING_LIST 24.0f, 0.7f
#define UI_SPRING_DIAL 30.0f, 0.78f
#define UI_RUBBER_KICK 5.0f

/** Federn aller Listen einen Schritt weiter (aus dem Takt des Moduls). */
void ui_lists_step(float dt);

float ui_ease_out(float t);    /* 1 - (1 - t)^4 */
float ui_ease_in_out(float t); /* kubisch */

/** Antippen eines Werts in einer Werteliste: Schlüssel des grün markierten Werts (oder NULL). */
extern const char *ui_editing;
/** Ein Screen will in jedem Takt neu aufgebaut werden (Animation, Laden …). */
void ui_dirty(void);

/* ------------------------------------------------------------------ Einstellungen (ui_settings.c) */

typedef enum { STANDBY_OFF = 0, STANDBY_ANALOG, STANDBY_DIGITAL } ui_standby_t;

/* Geräte-Einstellungen (Rahmen: Display, Standby, Energie, Darstellung). Die App SoKnob hat ihre eigenen
 * (sok_cfg); beide stehen im selben Speichertext, jede Seite mit ihren Schlüsseln (ui_settings_register). */
typedef struct {
    int brightness;    /* 10–100 %, am USB (und ohne Akku) */
    int brightness_battery; /* 10–100 %, im Akkubetrieb */
    int rotation_mode; /* Drehring-Beschleunigung: 0 Normal, 1 Dynamisch, 2 Boost */
    int dim_after;     /* Sekunden, 0 = aus */
    int sleep_after;   /* Sekunden, 0 = aus; am USB (und ohne Akku) */
    int sleep_battery; /* wie sleep_after, im Akkubetrieb */
    int off_after;     /* Akkubetrieb: ausschalten nach Sekunden im Standby, 0 = nie */
    int standby;       /* ui_standby_t, am USB (und ohne Akku) */
    int standby_battery; /* ui_standby_t im Akkubetrieb */
    int clock_off;     /* Akkubetrieb: Sekunden, bis die Uhr im Schlafmodus ausgeht (Display aus), 0 = nie */
    int standby_brightness; /* Uhr, 5–60 %, am USB (und ohne Akku) */
    int standby_brightness_battery; /* Uhr im Akkubetrieb */
    int transition;    /* 0 Würfel, 1 Schieben (vertikale Wechsel) */
    int design;        /* 0 Klassisch, 1 Glas */
    int glass_level;   /* Glaseffekt: 0 Dezent, 1 Normal, 2 Kräftig (ui_glass_set_level) */
    int accent;        /* 0 aus Cover, sonst feste Farbe (ui_col_accent: 1 Grün, 2 Blau …) */
    int use_min;       /* Bedienung am Akku in Minuten je Tag, vom Gerät gezählt (ui_estimate.h) */
    ui_estimate_scale_t batt; /* gelernt: Verbrauch und Ladedauer des eingebauten Akkus (ui_estimate.h) */
    int text_size;     /* 0 Normal, 1 Groß (Titel und Listen, ui_text_px) */
    int palm_sleep;    /* aufgelegte Hand schickt in den Standby */
    int lift_wake;     /* Anheben weckt (Lagesensor, nur wenn vorhanden) */
    int touch_wake;    /* Akkubetrieb: Tippen weckt aus „Display aus“; aus = der Touch-Chip schläft dort mit */
    int debug;         /* Fehlersuche: Bildrate/CPU-Anzeige, auf dem Gerät Logs und Messungen */
} ui_settings_t;

extern ui_settings_t ui_cfg;

/* Einstellungsspeicher (ui_settings.c): ein Text „schlüssel=wert“ je Zeile für alle Module. Jedes Modul
 * meldet vor ui_settings_load einen Abschnitt an: Zahlenwerte als Tabelle, alles andere über parse/build. */
typedef struct {
    const char *key;
    int *val;
} ui_settings_int_t;
typedef struct ui_settings_buf_s ui_settings_buf_t; /* wachsender Text beim Speichern */
typedef struct {
    const ui_settings_int_t *ints;
    int n_ints;
    /* weitere Schlüssel lesen: true = erkannt (val darf verändert werden, Tabulatorfelder: ui_settings_field) */
    bool (*parse)(const char *key, char *val);
    /* weitere Zeilen schreiben (ui_settings_put, ui_settings_put_escaped) */
    void (*build)(ui_settings_buf_t *b);
} ui_settings_section_t;
void ui_settings_register(const ui_settings_section_t *s); /* s muss dauerhaft gültig bleiben */
void ui_settings_put(ui_settings_buf_t *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void ui_settings_put_escaped(ui_settings_buf_t *b, const char *s); /* \t, \n, \r, \\ maskiert */
char *ui_settings_field(char **p); /* nächstes Tabulatorfeld lesen und entmaskieren (NULL am Ende) */

void ui_settings_load(const ui_config_t *cfg);
void ui_settings_set_language(int lang); /* umschalten (sofort) und speichern */
void ui_settings_save(void);  /* gebündelt: schreibt kurz nach der letzten Änderung */
void ui_settings_flush(void); /* sofort schreiben (z. B. vor einem Neustart) */

/* Fehlersuche (ui_debug.c): Anzeige von Bildrate und CPU, Schalter an die Plattform */
void ui_debug_init(const ui_config_t *cfg);
void ui_debug_apply(void); /* nach Änderung von ui_cfg.debug */


/* ------------------------------------------------------------------ Wertelisten (scr_opts.c) */

typedef enum {
    OPT_RANGE,
    OPT_BOOL,
    OPT_CHOICE,
    OPT_INFO,   /* nur Anzeige, wie Auswahl ohne Ändern */
    OPT_ACTION, /* Anzeige wie Auswahl, Antippen löst etwas aus (Spotify verbinden) */
} ui_opt_kind_t;

typedef struct ui_opt_s {
    int id; /* Kennung: Geräte-Einstellungen O_…, Module eigene ab 200 */
    const char *label;
    ui_opt_kind_t kind;
    int vmin, vmax, step;
    const int *values; /* OPT_CHOICE: mögliche Werte … */
    const char *const *labels; /* … und ihre Anzeigetexte */
    int n_values;
    const char *unit; /* z. B. " %" hinter Zahlen */
    /* Einträge der Module bringen ihren Wert selbst mit (Geräte-Einstellungen: id): */
    int *val;              /* Zahl lesen; ohne set auch schreiben und speichern (ui_settings_save) */
    int (*get)(void);      /* statt val: Wert berechnen */
    void (*set)(int v);    /* statt val: Wert setzen (selbst speichern bzw. senden) */
    void (*tap)(void);     /* OPT_ACTION: Antippen */
    const char *(*hint)(void); /* Hinweiszeile statt der üblichen („Antippen, dann drehen“, „Nur Anzeige“ …) */
    const char *(*text)(int v); /* Anzeigetext statt der Zahl (z. B. „Verbunden“ bei OPT_INFO); NULL = Zahl */
} ui_opt_t;

/* Kennungen der Geräte-Einstellungen (scr_opts.c); Module ordnen ihre Einträge davor ein */
enum {
    O_BRIGHTNESS = 1, O_ROTATION, O_DIM, O_SLEEP, O_STANDBY, O_STANDBY_BRIGHT, O_OFF, O_TRANSITION, O_DESIGN,
    O_GLASS, O_ACCENT, O_ORIENT, O_LANGUAGE, O_WIFI, O_DEBUG, O_RESET, O_VERSION, O_UPDATE, O_BATTERY, O_TEXT_SIZE,
    O_LIFT, O_PALM, O_CLOCK_OFF, O_TOUCH_WAKE,
};
/** Geräte-Einstellungen in Anzeigereihenfolge (ohne nicht vorhandene wie Akku oder Lagesensor). open: die
 *  Seite ist gerade offen (dann springt „Update“ nicht nach oben). Die Liste bleibt bis zum nächsten Aufruf gültig. */
const ui_opt_t *ui_device_opts(int *n, bool open);
/** Andere Ansichten im selben Behälter, die vor einer Werteliste verschwinden müssen (Modul). */
void scr_opts_set_hide_others(void (*fn)(void));
/** Kopfzeile, in die Wertelisten ihren Titel schreiben (gemeinsame Kopfzeile des Behälters). */
void scr_opts_set_header(struct ui_header_s *h);
/** Wem die Wertelisten gerade gehören (Behälter, andere Ansichten, Kopfzeile). Mit mehreren Apps
 *  (ui_apps.c) leiht sich die App „Einstellungen“ sie aus und gibt sie danach zurück. */
typedef struct {
    lv_obj_t *parent;
    void (*hide_others)(void);
    struct ui_header_s *header;
} scr_opts_owner_t;
void scr_opts_owner_get(scr_opts_owner_t *o);
void scr_opts_owner_set(const scr_opts_owner_t *o); /* hängt die Wertelisten in o->parent um */

/** Angezeigte Akzentfarbe (gleitet zur Farbe des Inhalts, Rahmen). */
lv_color_t ui_accent(void);
/** Farbe, zu der die Akzentfarbe gerade gleitet. Für Glasflächen: Ihr Stil ändert sich so nur einmal statt
 *  in jedem Bild des Übergangs (jede Änderung rechnet die Fläche neu). */
lv_color_t ui_accent_target(void);
/** Das Modul, das den Inhalt liefert (ui_module.h). */
const struct ui_module_s *ui_module(void);

/** Kurzer Hinweis am unteren Rand (wie show_toast im Emulator). y: Mitte, 0 = Standard (D - 50). */
void ui_toast(const char *text);
/** Hinweis: Eingaben nach dem Wecken sind mangels Verbindung verfallen (sk_netwait.h). */
void ui_toast_unsent(void);
void ui_toast_y(int32_t y);

/** Aktivität: setzt die Zeit bis zum Abdunkeln zurück. Liefert false, wenn die Eingabe nur weckt. */
bool ui_wake(void);
/** Wie ui_wake, aber aus „Display aus“ gleich zur App: Taste, Anheben, Ereignisse. (Tippen führt erst zur Uhr.) */
bool ui_wake_app(void);
/** Dasselbe für den Drehring (am Anfang von detent aufrufen): Der ganze Schwung weckt nur. false = Raste
 *  schlucken; erst wenn der Ring kurz geruht hat, verstellt er wieder etwas. */
bool ui_wake_turn(void);
/* Weckt ein kurzer Druck auf die Gehäusetaste? Im Standby, und kurz nachdem das Anheben geweckt hat. */
bool ui_button_wakes(void);
/* Aufgelegte Hand (Board): ob sie in den Standby schickt; angefangene Berührung abbrechen; Hand liegt lange genug */
bool ui_palm_wanted(void);
void ui_touch_cancel(bool on);
/** Beim Loslassen fragen: Die Berührung war eine Hand. Angefangene Gesten (Wischen, Ziehen) zurücknehmen statt
 *  ausführen; Tipps hält schon ui_wake() auf. */
bool ui_touch_cancelled(void);
void ui_input_palm(void);
/** Schlafmodus (Standby): Uhr bzw. Display aus. */
void ui_standby_enter(bool by_hold);
bool ui_sleeping(void);

/** Rückmeldung (Vibrationsmotor; im Simulator nichts). kind: 0 tick, 1 bump, 2 confirm, 3 long */
void ui_haptic(int kind);

/** Drehbeschleunigung nach Abstand zur letzten Raste (accel im Emulator). */
int ui_accel(uint32_t dt_ms);


/* ------------------------------------------------------------------ Bausteine (ui_widgets.c) */

lv_obj_t *ui_plain(lv_obj_t *parent);                                      /* leeres Objekt ohne Stil */
lv_obj_t *ui_label(lv_obj_t *parent, int size, ui_font_weight_t w, lv_color_t c);
void ui_label_center(lv_obj_t *l, int32_t cy, int32_t margin, bool scroll); /* Zeile mittig im Kreis */
void ui_marquee_fade(lv_obj_t *l); /* Lauftext: Ränder weich ausblenden, solange er läuft (jedes Bild aufrufen) */

/** Kopfzeile: Titel (y 38), Unterzeile (y 64), Seitenpunkte (y 72 bzw. 90); alles um dy tiefer (vor
 *  ui_header_create setzen). Mehr als 8 Seiten: Die Punkte zeigen ein Fenster um die aktuelle Seite, am Rand
 *  kleinere Punkte, wenn dahinter noch Seiten liegen. */
typedef struct ui_header_s {
    lv_obj_t *title, *subtitle, *dots[8];
    int32_t dy;
} ui_header_t;
void ui_header_create(ui_header_t *h, lv_obj_t *parent);
void ui_header_set(ui_header_t *h, const char *title, const char *subtitle, int pages, int page);

/** Pillenknopf (grün, schwarze Schrift). */
lv_obj_t *ui_pill_create(lv_obj_t *parent, int size, int32_t h);
void ui_pill_set(lv_obj_t *pill, const char *text, int32_t cx, int32_t cy);

/** Vorschau-Kachel: Cover oder Platzhalter (Farbverlauf mit Initialen), abgerundet. */
typedef struct {
    lv_obj_t *box, *img, *initials;
    const void *src; /* zuletzt gesetztes Bild (Cover oder Platzhalter-Verlauf) */
    bool ph;         /* src ist der Platzhalter-Verlauf, kein Cover */
    char seed[48];
} ui_tile_t;
void ui_tile_create(ui_tile_t *t, lv_obj_t *parent);
/** Woher Kacheln ihre Bilder holen (Modul): image(url) liefert ein fertiges Bild oder NULL (lädt noch),
 *  placeholder(seed) einen Ersatz, solange keines da ist. */
void ui_tile_set_loader(const lv_image_dsc_t *(*image)(const char *url),
                        const lv_image_dsc_t *(*placeholder)(const char *seed));
/** Inhalt setzen: url (Cover) oder, solange keines da ist, Platzhalter aus name. */
void ui_tile_set(ui_tile_t *t, const char *url, const char *name);
/** Lage, Größe, Helligkeit (0–1, Nachbarn dunkler) und Deckkraft (0–1). */
void ui_tile_place(ui_tile_t *t, int32_t cx, int32_t cy, int32_t size, float dim, float opa);

/** Initialen wie im Emulator: zwei Buchstaben aus den ersten Wörtern. */
void ui_initials(const char *name, char out[8]);
/** Platzhalterfarben aus dem Namen (gleich für gleiche Namen). */
void ui_seed_colors(const char *seed, lv_color_t *c1, lv_color_t *c2);

/** Farbe aller Ladeanzeigen (setzt der Rahmen, wenn sich die Einstellung „Akzentfarbe“ ändert). */
void ui_spinner_color(lv_color_t c);
/** Ladeanzeige (drehender Bogen). */
lv_obj_t *ui_spinner_create(lv_obj_t *parent, int32_t cx, int32_t cy, int32_t r);

/** Farbe mit Deckkraft a über bg mischen (mix im Emulator). */
lv_color_t ui_mix(lv_color_t c, lv_color_t bg, float a);

/* ------------------------------------------------------------------ Glas-Design (ui_glass.c) */

/** Glasfläche: fertiges ARGB-Bild, neu gerechnet nur bei anderem Hintergrund, Größe oder Stil. */
typedef struct {
    lv_obj_t *img;
    lv_image_dsc_t dsc;
    uint8_t *px;            /* w × h ARGB8888, gehört zu dsc */
    int32_t x0, y0, w, h, r; /* Lage beim letzten Rechnen (Displaykoordinaten) */
    int32_t ox, oy;         /* Lage des Elternobjekts: das Bild liegt relativ dazu (sonst 0) */
    ui_glass_style_t st;
    uint32_t seq;           /* Nummer des Hintergrunds beim letzten Rechnen */
} ui_glass_t;

/** Woher das Glas seinen Hintergrund nimmt (vom Modul, z. B. das angezeigte Cover). frost: kleines,
 *  weichgezeichnetes Bild (RGB888, UI_GLASS_FROST_SIZE), backdrop: Menühintergrund; NULL = keiner (dann
 *  Verlauf in der Akzentfarbe). */
typedef struct {
    const uint8_t *(*frost)(void);
    const lv_image_dsc_t *(*backdrop)(void);
    /* true: ein Frost-Puffer behält seinen Inhalt. Kommt ein früherer Puffer wieder, gelten Glasflächen, die
     * für ihn gerechnet wurden, weiter (sonst wird bei jedem Wechsel neu gerechnet). */
    bool stable;
} ui_glass_source_t;
void ui_glass_set_source(const ui_glass_source_t *src);

/** Design „Glas“ gewählt? */
bool ui_glass_on(void);
void ui_glass_create(ui_glass_t *g, lv_obj_t *parent);
void ui_glass_hide(ui_glass_t *g);
/** Fläche mit Eckradius zeigen (Displaykoordinaten); opa 0–1. */
void ui_glass_place(ui_glass_t *g, int32_t x0, int32_t y0, int32_t w, int32_t h, int32_t radius,
                    const ui_glass_style_t *st, float opa);
/** Wie ui_glass_place, aber über einem eigenen Hintergrund bg (UI_D × UI_D RGB888); bg_seq ändern, wenn bg sich ändert. */
void ui_glass_place_on(ui_glass_t *g, const uint8_t *bg, uint32_t bg_seq, int32_t x0, int32_t y0, int32_t w,
                       int32_t h, int32_t radius, const ui_glass_style_t *st, float opa);
/** Wie ui_glass_place, aber über einem festen Frost (UI_GLASS_FROST_SIZE², RGB888) statt der Quelle des
 *  Moduls; seq ändern, wenn frost sich ändert. So kann eine App je Farbe eine fertige Fläche halten. */
void ui_glass_place_frost(ui_glass_t *g, const uint8_t *frost, uint32_t seq, int32_t x0, int32_t y0, int32_t w,
                          int32_t h, int32_t radius, const ui_glass_style_t *st, float opa);
void ui_glass_style(ui_glass_style_t *st, float dark, lv_color_t tint, float tint_a);
/** Menühintergrund aus dem angezeigten Cover (NULL, solange keiner da ist). */
const lv_image_dsc_t *ui_glass_backdrop(void);
/** Mittlere Farbe hinter dem Glas, zum Mischen von Textfarben (Klassisch: UI_COL_PANEL). */
lv_color_t ui_glass_tone(void);
/** Vollbild-Hintergrund img: im Glas-Design der Menühintergrund, sonst ausgeblendet. Liefert true, wenn sichtbar. */
bool ui_glass_backdrop_img(lv_obj_t *img);
/** Farbe für Hinweise und Zähler (dim im Emulator): im Glas-Design etwas heller. */
lv_color_t ui_dim(void);

/* ------------------------------------------------------------------ Symbole (ui_icons.c) */

typedef enum { UI_ICON_PLAY, UI_ICON_PAUSE, UI_ICON_PREV, UI_ICON_NEXT } ui_icon_t;

/** Gezeichnetes Symbol (Vektor, keine Schrift) in einem Kasten der Größe size, mittig. */
lv_obj_t *ui_icon_create(lv_obj_t *parent, ui_icon_t icon, int32_t size, lv_color_t color);
void ui_icon_set(lv_obj_t *obj, ui_icon_t icon, lv_color_t color);


/* WLAN-Einrichtung (scr_wifi.c): liegt über allem, solange eingerichtet wird */
void scr_wifi_create(lv_obj_t *parent);
bool scr_wifi_tick(uint32_t now); /* true = Anzeige geändert: Display wecken */
bool scr_wifi_showing(void);
void scr_wifi_tap(int32_t x, int32_t y);


void scr_opts_create(lv_obj_t *parent);
void scr_opts_rotation_init(int degrees, void (*set)(int degrees)); /* Einstellung „Ausrichtung“ */
/* Version, Werkseinstellungen, Update über WLAN */
void scr_opts_system_init(const char *version, void (*factory_reset)(void), void (*ota_status)(ui_ota_t *out),
                          void (*ota_start)(bool install));
void scr_opts_ota_poll(void); /* Update-Zustand abholen (UI-Takt) */
bool scr_opts_ota_running(void); /* Update lädt oder startet gleich neu */
bool ui_motion_present(void); /* Lagesensor läuft (Einstellung „Anheben weckt“ sichtbar) */
bool scr_opts_update_ready(void); /* neuere Version gefunden, noch nicht installiert */
/** Schriftgröße für Titel und Listen nach der Einstellung „Textgröße“ (Groß: +15 %). */
int ui_text_px(int size);
const char *scr_opts_version(void); /* Version der Firmware, NULL = Simulator */
#define UI_HOME_AFTER_MS 30000 /* ohne Bedienung zurück zur Wiedergabe (HOME_AFTER_SEC im Emulator) */
#define UI_UPDATE_MIN_BATTERY 30 /* % Akku, ab denen ohne USB ein Update startet */
bool ui_power_ok_for_update(void);
/** Akkubetrieb (Akku da, kein USB-Strom) laut letzter Messung. */
bool ui_on_battery(void);
/** Die gerade gültige Helligkeit: ui_cfg.brightness_battery im Akkubetrieb, sonst ui_cfg.brightness. */
int *ui_brightness_cfg(void);
/** Zeit bis zum Standby der aktuellen Stromquelle (ui_cfg.sleep_after oder sleep_battery), wie ui_brightness_cfg. */
int *ui_sleep_cfg(void);
/** Einstellungen, die den Verbrauch am Akku bestimmen, für ui_estimate.h */
ui_estimate_cfg_t ui_estimate_cfg(void);
/** Schlafmodus der aktuellen Stromquelle (ui_cfg.standby oder standby_battery), wie ui_brightness_cfg. */
int *ui_standby_cfg(void);
/** Helligkeit der Uhr für die aktuelle Stromquelle, wie ui_brightness_cfg. */
int *ui_clock_brightness_cfg(void);
/** Letzte Akkumessung (alle BATT_POLL_MS); false = kein Akku-Chip oder noch keine gültige Messung. */
bool ui_battery_last(ui_battery_t *out);
void scr_actions_create(lv_obj_t *parent);
/** Menü in einen anderen Behälter hängen (mehrere Apps: über allen Apps); legt es bei Bedarf an. */
void scr_actions_set_parent(lv_obj_t *parent);

void scr_opts_render(const char *title, const char *subtitle, const char *key, const ui_opt_t *opts, int n,
                     int pages, int page, const char *empty, uint32_t now, float dt);
void scr_opts_hide(void);
void scr_opts_tap(const char *key, const ui_opt_t *opts, int n, int32_t y);
void scr_opts_turn(const char *key, const ui_opt_t *opts, int n, int step);
int ui_opt_get(const ui_opt_t *o);
void ui_opt_set(const ui_opt_t *o, int v);

/** Mehr-Menü nach langem Drücken (actions.py). */
typedef void (*ui_action_fn)(int arg);
void scr_actions_open(const char *title, const char *subtitle, const char *art_url, const char *const *labels,
                      const ui_action_fn *fns, const int *args, int n);
bool scr_actions_open_now(void);
/** Symbol statt Kachel, nur für das nächste scr_actions_open (wie ui_module_t.icon); NULL = Kachel. */
void scr_actions_set_icon(void (*icon)(lv_obj_t *parent, int32_t size));
void scr_actions_confirm(void);
/** Menü des Gehäuseknopfs: Ausschalten, Neu starten (ui_app.c). */
void ui_power_menu(void);
void scr_actions_close(void);
void scr_actions_tap(int32_t x, int32_t y);
void scr_actions_turn(int n);
void scr_actions_tick(uint32_t now);

/** Text auf einem Bogen, mittig oben im Objekt. Wie lv_arclabel, aber mit genauen Winkeln: Das rundet jeden Buchstaben
 *  auf ganze Grad (am Rand gut 3 Pixel), die Abstände wurden ungleich. Schrift und Farbe über die Textstile. */
lv_obj_t *ui_arc_text_create(lv_obj_t *parent, int32_t radius);
void ui_arc_text_set(lv_obj_t *o, const char *text);

/** Standby (standby.py): Uhr analog/digital oder Display aus, mit Pixelversatz. */
void scr_standby_create(lv_obj_t *parent);
void scr_standby_show(int view); /* view: ui_standby_t; -1 = ausblenden */
bool scr_standby_shown(void);
bool scr_standby_tick(uint32_t now); /* true = neu gezeichnet */
/** Uhr in einen Bildpuffer zeichnen (Prozessorschlaf). */
bool scr_standby_draw_to(lv_draw_buf_t *buf);
void scr_standby_preview(const char *line); /* Einstellungen: Zeile unter der Uhr-Vorschau, NULL = keine */
bool ui_opt_clock_preview(char *line, size_t n); /* wird gerade eine Uhr-Einstellung bearbeitet? Zeile dazu */
