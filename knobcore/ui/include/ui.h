/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * ui.h – Schnittstelle der SoKnob-Oberfläche.
 *
 * Die Oberfläche kennt keine Hardware. Simulator und Firmware rufen nur diese Funktionen auf:
 * ui_init() einmal beim Start, danach liefern sie die Eingaben des Drehrings (ui_input_detent).
 * Touch läuft direkt über LVGL (Maus im Simulator, CST9217 auf dem Gerät).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "ui_button.h"

/** Eine eingebettete TTF-Datei (Gerät). */
typedef struct {
    const void *data;
    size_t size;
} ui_font_blob_t;

/** Akkustand (Gerät: AXP2101). */
typedef struct {
    bool present;  /* Akku erkannt */
    bool usb;      /* USB-Strom liegt an */
    bool charging; /* lädt gerade */
    int percent;   /* Ladestand 0–100 (Schätzung des Chips) */
    bool full;     /* Laden beendet, Akku voll (meldet der Laderegler) */
} ui_battery_t;

/** Update über WLAN (OTA), Zustand für die Einstellung „Update“. */
typedef enum {
    UI_OTA_OFF = 0,   /* keine Update-Adresse eingestellt (menuconfig SOKNOB_OTA_URL) */
    UI_OTA_IDLE,      /* noch nicht gesucht */
    UI_OTA_CHECKING,  /* lädt ota.json */
    UI_OTA_CURRENT,   /* neueste Version läuft schon */
    UI_OTA_AVAILABLE, /* neuere Version gefunden (version) */
    UI_OTA_LOADING,   /* schreibt das Update (percent) */
    UI_OTA_RESTART,   /* fertig, startet gleich neu */
    UI_OTA_ERROR,     /* Netz- oder Prüffehler; erneut tippen versucht es noch einmal */
} ui_ota_state_t;

typedef struct {
    ui_ota_state_t state;
    int percent;      /* UI_OTA_LOADING: 0–100 */
    char version[32]; /* UI_OTA_AVAILABLE/LOADING: angebotene Version */
} ui_ota_t;

typedef struct {
    const char *font_dir;      /* Ordner mit den Inter-TTF-Dateien (Simulator) */
    const ui_font_blob_t *fonts; /* stattdessen eingebettet: Light, Regular, SemiBold, Bold (Gerät) */
    /* Gerät: Panel-Helligkeit 0.0–1.0 setzen (nur bei Änderung aufgerufen, im LVGL-Task).
     * NULL = Simulator: eine schwarze Fläche über allem dunkelt ab. */
    void (*set_brightness)(float level);
    /* Gerät: Vibrationsmotor, ms Millisekunden mit Stärke 0.0–1.0 (kehrt sofort zurück). NULL = keiner. */
    void (*haptic)(int ms, float strength);
    /* Akkustand lesen (im LVGL-Task, alle paar Sekunden; kurz halten). false = Messung fehlgeschlagen.
     * NULL = kein Akku (Simulator ohne --battery). */
    bool (*battery)(ui_battery_t *out);
    const char *settings_path; /* Datei für die Einstellungen (NULL = nicht speichern) */
    /* stattdessen eigener Speicher (Gerät: NVS): read liefert den ganzen Text (malloc, NUL-terminiert)
     * oder NULL beim ersten Start; write speichert ihn (im LVGL-Task, höchstens alle UI_SAVE_DELAY_MS) */
    char *(*settings_read)(void);
    void (*settings_write)(const char *text, size_t len);
    /* Gerät: Fehlersuche ein/aus (Einstellung „Debug“): Logs, roter Unterlauf, Interruptmessung.
     * Aufruf im LVGL-Task, beim Start und bei jeder Änderung. NULL = nichts zu schalten (Simulator). */
    void (*set_debug)(bool on);
    /* Gerät: Auslastung beider Kerne in % seit dem letzten Aufruf (Debug-Anzeige). NULL = unbekannt. */
    int (*cpu_load)(void);
    /* Bild drehen (0, 90, 180, 270): aktueller Winkel und Speichern mit Neustart (Gerät). NULL = nicht
     * möglich (Simulator); die Einstellung meldet das dann nur. */
    int rotation;
    void (*set_rotation)(int degrees);
    /* Programmversion für die Einstellungen (Gerät: git describe beim Bauen). NULL = „Simulator“. */
    const char *version;
    /* Werkseinstellungen: alles Gespeicherte löschen und neu starten (Gerät). NULL = nicht möglich. */
    void (*factory_reset)(void);
    /* Sparen an (true) bzw. aus (false): im Standby im Akkubetrieb, mit save_on_usb auch am USB. Wechselt
     * auch, wenn im Standby USB ein- oder ausgesteckt wird. Im LVGL-Task, kurz halten. Gerät:
     * Funk-Sparmodus. NULL = nichts zu tun. */
    void (*power_save)(bool on);
    /* Funkchip ganz aus (true) bzw. wieder an (false): beim Sparen, sobald im Raum UI_RADIO_OFF_MS lang
     * keine Musik lief; Wecken schaltet ihn an. Im LVGL-Task, kurz halten (Gerät: sk_net_pause, das
     * eigentliche Schalten läuft im WLAN-Thread). NULL = nichts zu tun. */
    void (*radio_off)(bool off);
    bool save_on_usb; /* Entwicklung: Sparen auch am USB (zum Messen); sonst nur im Akkubetrieb */
    /* Knopf halten → Menü: Gerät ausschalten bzw. neu starten (Einstellungen sind vorher gespeichert).
     * NULL = nicht möglich (Simulator). */
    void (*power_off)(void);
    void (*restart)(void);
    /* Update über WLAN: Zustand lesen (im LVGL-Task, kurz) und Schritt starten (kehrt sofort zurück, die
     * Arbeit läuft im Hintergrund): install = false sucht, true installiert die gefundene Version.
     * NULL = nicht möglich (Simulator). */
    void (*ota_status)(ui_ota_t *out);
    void (*ota_start)(bool install);
    /* Inhalt des Displays (ui_module.h), Pflicht: in SoKnob sok_module(), ein Rahmenprogramm mit mehreren Apps
     * gibt hier sein eigenes Modul an (z. B. einen App-Umschalter). */
    const struct ui_module_s *module;
    const char *product; /* Produktname, z. B. im Menü der Gehäusetaste („SoKnob“) */
} ui_config_t;

/** Baut die Oberfläche auf. Vorher müssen lv_init() und das Display eingerichtet sein. */
bool ui_init(const ui_config_t *cfg);

/** Noch nicht geschriebene Einstellungen sofort speichern (vor dem Beenden; im LVGL-Kontext). */
void ui_save_settings_now(void);

/** Drehring: n Rasten (positiv = im Uhrzeigersinn). Entspricht detent(n) im Emulator. */
void ui_input_detent(int n);

/** Tasten (nur Simulator: Tastatur ersetzt Wischen und Kurzbefehle wie im Emulator). */
typedef enum {
    UI_KEY_UP,     /* wie Wischen nach oben */
    UI_KEY_DOWN,
    UI_KEY_LEFT,
    UI_KEY_RIGHT,
    UI_KEY_ENTER,  /* Tippen in die Mitte */
    UI_KEY_BACK,   /* Esc: Menü schließen bzw. zur Wiedergabe */
    UI_KEY_PLAY,   /* Leertaste: Wiedergabe/Pause */
    UI_KEY_MUTE,   /* M */
    UI_KEY_VIEW,   /* V: Cover/Titel */
    UI_KEY_ROTATION, /* R: Drehmodus wechseln */
} ui_key_t;
void ui_input_key(ui_key_t key); /* an das Modul (ui_module_t.key) */

/** Testhilfen (Skripte im Simulator): Gesten ohne Maus auslösen (an das Modul). */
void ui_input_tap(int x, int y);
void ui_input_long_press(int x, int y);
void ui_input_hold(void); /* 3 s halten: Standby */

/** Knopf am Gehäuse (Erkennung: ui_button.h). Kurz = Display aus/an (Standby), halten = Menü
 *  Ausschalten/Neu starten. */
void ui_input_button(ui_btn_event_t ev);

/** Lagesensor („Anheben weckt“, Gerät): ui_motion_available(true), sobald er läuft; dann erscheint die
 *  Einstellung. ui_motion_wanted: jetzt abfragen (Standby und Einstellung an). ui_input_motion: Bewegung
 *  erkannt, ganz wecken. Alle drei im LVGL-Kontext (Sperre). */
void ui_motion_available(bool on);
bool ui_motion_wanted(void);
void ui_input_motion(void);
/** Darf der Touch aus „Display aus“ wecken (Einstellung „Tippen weckt“)? Sonst legt das Board den Touch-Chip schlafen. */
bool ui_touch_wanted(void);

/** Prozessorschlaf im Standby (das Board schläft, die Oberfläche sagt, wann es darf). Alles unter der
 *  LVGL-Sperre aufrufen.
 *  ui_doze: UI_DOZE_NO = wach bleiben; DARK = Display aus; CLOCK = die Uhr steht, das Display hält sie allein.
 *  ui_doze_left: ms, bis die Uhr ausgeht (dann ui_doze_tick aufrufen), -1 = sie bleibt.
 *  ui_doze_tick: nach jedem Aufwachen durch den Zeitgeber (etwa jede Minute): Akku, Ausschalten, Uhr. true =
 *  die Uhr hat sich geändert.
 *  ui_doze_draw: Uhr in den Bildpuffer zeichnen (UI_D × UI_D, RGB565), ohne den LVGL-Task.
 *  ui_doze_touch: Berührung hat geweckt; der Finger, der noch aufliegt, löst nichts weiter aus. */
typedef enum { UI_DOZE_NO, UI_DOZE_DARK, UI_DOZE_CLOCK } ui_doze_t;
ui_doze_t ui_doze(void);
int32_t ui_doze_left(void);
bool ui_doze_tick(void);
struct _lv_draw_buf_t; /* LVGL; diese Datei kommt ohne lvgl.h aus */
bool ui_doze_draw(struct _lv_draw_buf_t *buf);
void ui_doze_touch(void);

/** Betriebsmodus für das Akkuprotokoll (Gerät, sk_powerlog.c). */
typedef enum {
    UI_PM_ACTIVE = 0, /* Bedienung, volle Helligkeit */
    UI_PM_DIMMED,     /* gedimmt nach Ruhe */
    UI_PM_CLOCK,      /* Standby mit Uhr */
    UI_PM_DARK,       /* Standby, Display aus (WLAN an) */
} ui_power_mode_t;

typedef struct {
    ui_power_mode_t mode;
    int level;    /* angezeigte Helligkeit 0–100 */
    bool playing; /* im eigenen Raum läuft Musik */
} ui_power_state_t;

/** Zustand lesen. Darf aus einem anderen Task kommen: liest nur einzelne Werte ohne Sperre (für die
 *  Messung reicht das; ein Wechsel kann um einen Takt verspätet erscheinen). */
void ui_power_state(ui_power_state_t *out);
