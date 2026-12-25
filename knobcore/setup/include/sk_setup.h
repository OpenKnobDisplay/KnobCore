/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_setup.h – WLAN-Einrichtung übers Handy, plattformunabhängig.
 *
 * Ablauf für den Nutzer:
 *   1. Ohne gespeichertes WLAN (oder auf Wunsch in den Einstellungen) öffnet das Gerät einen eigenen
 *      Hotspot „SoKnob-XXXX“ mit einem zufälligen Passwort und zeigt dazu einen QR-Code.
 *   2. Das Handy scannt den Code, verbindet sich, und die Einrichtungsseite öffnet sich von selbst
 *      (Captive Portal: unser DNS beantwortet jede Anfrage mit der eigenen Adresse).
 *   3. Auf der Seite das Heimnetz wählen und das Passwort eingeben. Das Gerät probiert die Daten aus,
 *      während der Hotspot offen bleibt, und meldet das Ergebnis auf der Seite und am Display.
 *   4. Passt alles, werden die Daten gespeichert und der Hotspot schließt.
 *
 * Datenschutz: Das Heimnetz-Passwort geht nur über den verschlüsselten Hotspot (WPA2), steht nie im
 * Log, wird nie an die Seite zurückgegeben und nach Gebrauch im RAM überschrieben (sk_wipe).
 *
 * Aufbau (wie überall im Projekt: Logik ohne Netz testbar, Plattform nur über eine Schnittstelle):
 *   - sk_setup_core.c: reine Funktionen (Formular, Prüfen, JSON, QR-Text, DNS, Ablauf) → Host-Tests
 *   - sk_net.c:        Ablauf-Thread; führt die Schritte über einen Treiber aus (sk_net_driver_t)
 *   - sk_setup_srv.c:  kleiner HTTP- und DNS-Server mit Sockets (Gerät über lwIP, PC direkt)
 *   Treiber: Gerät sk_wifi.c im Board (esp_wifi), Simulator sim/sim_net.c (gespielt, mit erfundenen Netzen).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SK_SSID_MAX   32 /* Bytes laut WLAN-Norm */
#define SK_PASS_MAX   64 /* 8–63 Zeichen Passphrase oder 64 Hex-Zeichen (fertiger Schlüssel) */
#define SK_AP_PASS_LEN 10 /* Passwort des Einrichtungs-Hotspots */
#define SK_SCAN_MAX   20

/** Zugangsdaten. Nach Gebrauch mit sk_wipe() löschen. */
typedef struct {
    char ssid[SK_SSID_MAX + 1];
    char pass[SK_PASS_MAX + 1];
} sk_wifi_creds_t;

/** Ein gefundenes Netz. */
typedef struct {
    char ssid[SK_SSID_MAX + 1];
    int8_t rssi;  /* dBm, z. B. -55 */
    bool secure;  /* mit Passwort */
} sk_scan_entry_t;

/* ------------------------------------------------------------------ reine Funktionen (sk_setup_core.c) */

/** Speicher sicher überschreiben (der Compiler darf es nicht wegoptimieren). */
void sk_wipe(void *p, size_t n);

/**
 * Feld name aus einem Formular (application/x-www-form-urlencoded, „a=1&b=%C3%A4“) dekodiert nach out.
 * Liefert die Länge, -1 wenn das Feld fehlt, -2 wenn es nicht in cap (inkl. Nullbyte) passt oder
 * ungültig kodiert ist.
 */
int sk_form_field(const char *body, size_t len, const char *name, char *out, size_t cap);

typedef enum {
    SK_CRED_OK = 0,
    SK_CRED_SSID_EMPTY,
    SK_CRED_SSID_LONG,
    SK_CRED_PASS_SHORT, /* 1–7 Zeichen */
    SK_CRED_PASS_LONG,  /* mehr als 64 */
    SK_CRED_PASS_HEX,   /* 64 Zeichen, aber nicht hexadezimal */
    SK_CRED_PASS_CHARS, /* Steuerzeichen */
} sk_cred_err_t;

/** Zugangsdaten prüfen (leeres Passwort = offenes Netz). */
sk_cred_err_t sk_creds_check(const char *ssid, const char *pass);

/** Kurzer Code für die Seite („pass_short“ …), "" bei SK_CRED_OK. */
const char *sk_cred_code(sk_cred_err_t e);

/**
 * s als JSON-String samt Anführungszeichen nach out. Kürzt sicher (nie mitten in einer Escape-Folge
 * oder einem UTF-8-Zeichen), out ist immer abgeschlossen. Liefert die geschriebene Länge.
 */
size_t sk_json_str(char *out, size_t cap, const char *s);

/** Text für einen WLAN-QR-Code („WIFI:T:WPA;S:…;P:…;;“, Sonderzeichen mit \ geschützt). Länge oder 0. */
size_t sk_wifi_qr(char *out, size_t cap, const char *ssid, const char *pass);

/** Hotspot-Passwort aus n Zufallsbytes: n Zeichen ohne Verwechsler (kein 0/O, 1/l/I). out braucht n+1. */
void sk_setup_password(const uint8_t *rnd, size_t n, char *out);

/**
 * DNS-Antwort fürs Captive Portal: Jede Frage nach einer IPv4-Adresse (Typ A) bekommt ip, andere Typen
 * eine leere Antwort. Liefert die Länge der Antwort in out oder 0 (Anfrage verwerfen).
 */
size_t sk_dns_answer(const uint8_t *q, size_t qlen, const uint8_t ip[4], uint8_t *out, size_t cap);

/** Zerlegte HTTP-Anfrage (zeigt in den Puffer, der dafür verändert wird). */
typedef struct {
    const char *method; /* "GET", "POST" … */
    const char *path;   /* ohne Abfrage (?…) */
    const char *host;   /* Host-Kopfzeile oder "" */
    size_t content_length;
    size_t head_len;    /* Bytes bis einschließlich Leerzeile */
} sk_http_req_t;

/** Kopf einer HTTP-Anfrage zerlegen. 1 = vollständig, 0 = Kopf noch unvollständig, -1 = ungültig. */
int sk_http_parse(char *buf, size_t len, sk_http_req_t *req);

/** Klingt der Pfad nach einer Captive-Portal-Prüfung von iOS, Android oder Windows? */
bool sk_is_captive_probe(const char *path);

/* ------------------------------------------------------------------ Ablauf (rein, sk_setup_core.c) */

typedef enum {
    SK_NET_OFF = 0,     /* noch nicht gestartet */
    SK_NET_CONNECTING,  /* gespeichertes WLAN wird verbunden */
    SK_NET_CONNECTED,
    SK_NET_SETUP,       /* Hotspot offen, wartet aufs Handy */
    SK_NET_TESTING,     /* neue Daten werden ausprobiert, Hotspot bleibt offen */
    SK_NET_DONE,        /* neue Daten passen und sind gespeichert; Hotspot schließt gleich */
    SK_NET_PAUSED,      /* Standby: Funk absichtlich aus, kein Wiederholen, kein Hotspot */
} sk_net_state_t;

typedef enum {
    SK_NET_ERR_NONE = 0,
    SK_NET_ERR_NOT_FOUND, /* Netz nicht gefunden */
    SK_NET_ERR_AUTH,      /* Passwort falsch / abgelehnt */
    SK_NET_ERR_TIMEOUT,   /* keine Antwort */
    SK_NET_ERR_NO_IP,     /* verbunden, aber keine Adresse vom Router */
} sk_net_err_t;

/** Trennungsgrund des Treibers, schon auf unsere Fehler abgebildet. */
typedef enum {
    SK_EV_BOOT,          /* arg: 1 = Zugangsdaten gespeichert */
    SK_EV_ASSOCIATED,    /* mit dem Router verbunden, wartet auf IP */
    SK_EV_GOT_IP,
    SK_EV_DISCONNECTED,  /* arg: sk_net_err_t */
    SK_EV_SUBMIT,        /* neue Daten von der Seite (liegen beim Aufrufer) */
    SK_EV_START_SETUP,   /* Nutzer: „WLAN ändern“ */
    SK_EV_CANCEL_SETUP,  /* Nutzer: Einrichtung abbrechen */
    SK_EV_FORGET,        /* Nutzer: „WLAN vergessen“ */
    SK_EV_PHONE,         /* arg: Anzahl Geräte im Hotspot */
    SK_EV_AP_FAILED,     /* Hotspot ließ sich nicht öffnen: später erneut */
    SK_EV_TICK,          /* regelmäßig, für Zeitgrenzen */
    SK_EV_PAUSE,         /* Standby: Funk aus (nur aus „verbunden“/„verbindet“) */
    SK_EV_RESUME,        /* Wecken: Funk an, gespeichertes WLAN verbinden */
    SK_EV_PRESENT,       /* arg: 1 = Gerät wird benutzt, 0 = Standby (Einrichtung nicht von selbst öffnen) */
} sk_net_ev_kind_t;

typedef struct {
    sk_net_ev_kind_t kind;
    int arg;
    uint32_t now_ms;
} sk_net_ev_t;

/* Aufträge an den Treiber (Bitmaske), in dieser Reihenfolge auszuführen */
#define SK_ACT_STA_STOP      (1u << 0) /* laufenden Verbindungsversuch abbrechen */
#define SK_ACT_ERASE         (1u << 1) /* gespeicherte Daten löschen */
#define SK_ACT_AP_OPEN       (1u << 2)
#define SK_ACT_CONNECT_SAVED (1u << 3) /* mit den gespeicherten Daten verbinden */
#define SK_ACT_CONNECT_NEW   (1u << 4) /* mit den neuen Daten verbinden */
#define SK_ACT_SAVE          (1u << 5) /* neue Daten speichern */
#define SK_ACT_DROP_NEW      (1u << 6) /* neue Daten verwerfen (im RAM überschreiben) */
#define SK_ACT_AP_CLOSE      (1u << 7)
#define SK_ACT_RADIO_OFF     (1u << 8) /* Funk ganz aus (nach STA_STOP) */
#define SK_ACT_RADIO_ON      (1u << 9) /* Funk wieder an (vor dem Verbinden) */

#define SK_NET_TEST_MS       20000 /* so lange darf das Ausprobieren neuer Daten dauern */
#define SK_NET_TEST_TRIES    2     /* Versuche mit neuen Daten, bevor ein Fehler gemeldet wird */
#define SK_NET_DONE_MS       6000  /* Erfolg so lange zeigen, dann Hotspot zu */
#define SK_NET_AUTO_SETUP_MS 90000 /* gespeichertes WLAN so lange erfolglos: Hotspot zusätzlich öffnen */
/* Netz gar nicht zu sehen (anderer Ort, neuer Router): viel früher. Mehrere Suchen, weil eine einzelne einen
 * schwachen Router übersehen kann. */
#define SK_NET_MISSING_TRIES 3
#define SK_NET_MISSING_MS    8000
#define SK_NET_LEAVE_MS      30000 /* Standby: Hotspot so lange nach dem letzten Handy schließen */
#define SK_NET_RETRY_MIN_MS  1000  /* Pausen zwischen Versuchen mit dem gespeicherten WLAN: 1, 2, 4 … 30 s */
#define SK_NET_RETRY_MAX_MS  30000
#define SK_NET_AP_RETRY_MS   5000  /* Hotspot ging nicht auf: so lange bis zum nächsten Versuch */

typedef struct {
    sk_net_state_t state;
    sk_net_err_t error;     /* letzter Fehler beim Ausprobieren (für Seite und Display) */
    bool has_saved;         /* Zugangsdaten gespeichert */
    bool ap_open;
    bool manual;            /* Einrichtung vom Nutzer gestartet (nicht wegen Verbindungsproblemen) */
    bool sta_up;            /* gerade mit einem Router verbunden und mit IP */
    bool associated;        /* beim Ausprobieren: Router hat angenommen (dann fehlt nur noch die IP) */
    bool failing;           /* gespeichertes WLAN scheitert seit fail_since_ms */
    bool retry_pending;     /* nächster Versuch mit dem gespeicherten WLAN zu retry_at_ms */
    bool ap_retry_pending;  /* Hotspot erneut öffnen zu ap_retry_at_ms */
    bool away;              /* Standby: niemand sieht das Display */
    bool dismissed;         /* Nutzer hat abgebrochen: bis zur nächsten Verbindung nicht von selbst öffnen */
    bool pause_wanted;      /* Standby will den Funk aus, die Einrichtung läuft aber noch */
    int missing;            /* so oft hintereinander war das gespeicherte WLAN nicht zu finden */
    int phones;             /* Geräte im Hotspot */
    uint32_t phone_ms;      /* letzte Änderung daran */
    int tries;              /* Versuche mit den neuen Daten */
    uint32_t since_ms;      /* Beginn des aktuellen Zustands */
    uint32_t fail_since_ms;
    uint32_t retry_at_ms;
    uint32_t retry_ms;      /* nächste Pause */
    uint32_t ap_retry_at_ms;
} sk_net_t;

/** Einen Schritt rechnen: Zustand ändern, Aufträge zurückgeben. */
unsigned sk_net_step(sk_net_t *m, const sk_net_ev_t *ev);

/** Kurzname für Log und Seite („setup“, „testing“ …). */
const char *sk_net_state_name(sk_net_state_t s);
const char *sk_net_err_name(sk_net_err_t e);

/* ------------------------------------------------------------------ Ablauf-Thread (sk_net.c) */

#define SK_SCAN_FAIL (-1) /* Suche gerade nicht möglich (Funk verbindet): denselben Teil später erneut */
#define SK_SCAN_END  (-2) /* es gibt keinen weiteren Teil */

/** Plattform: führt die Aufträge aus. Alle Funktionen kehren schnell zurück (außer scan). */
typedef struct {
    bool (*load)(sk_wifi_creds_t *c);            /* gespeicherte Daten lesen; false = keine */
    bool (*save)(const sk_wifi_creds_t *c);
    void (*erase)(void);
    void (*connect)(const sk_wifi_creds_t *c);   /* verbinden; Ergebnis kommt über sk_net_event() */
    void (*sta_stop)(void);
    /* Hotspot öffnen; ip bekommt die eigene Adresse im Hotspot */
    bool (*ap_open)(const char *ssid, const char *pass, uint8_t ip[4]);
    void (*ap_close)(void);
    /* Netze suchen, in Teilen 0, 1, 2 … (bei offenem Hotspot je ein Kanal, damit Handys verbunden bleiben).
     * Hängt Treffer an out[0..n) an und liefert die neue Anzahl, SK_SCAN_FAIL oder SK_SCAN_END. */
    int (*scan)(int part, sk_scan_entry_t *out, int n, int max);
    void (*random)(uint8_t *out, size_t n);      /* Zufall für das Hotspot-Passwort */
    const char *(*device_id)(void);              /* 4 Zeichen für „SoKnob-XXXX“ (z. B. aus der MAC) */
    bool (*link_info)(uint8_t ip[4], int8_t *rssi); /* verbunden: eigene IP, Signal in dBm (optional) */
    void (*radio)(bool on);                      /* Funk ganz aus/an im Standby (optional) */
} sk_net_driver_t;

typedef struct {
    const sk_net_driver_t *drv;
    uint16_t http_port; /* Gerät 80; Simulator z. B. 8080 */
    uint16_t dns_port;  /* Gerät 53; 0 = kein DNS (Simulator) */
    bool local_only;    /* Server nur unter 127.0.0.1 (Simulator), sonst nur auf der Hotspot-Adresse */
    const void *font_regular;  /* Inter für die Seite (optional) */
    size_t font_regular_len;
    const void *font_semibold;
    size_t font_semibold_len;
} sk_net_config_t;

/** Startet den Ablauf-Thread (einmal). */
bool sk_net_start(const sk_net_config_t *cfg);

/** Treiber meldet ein Ereignis (aus beliebigem Thread). */
void sk_net_event(sk_net_ev_kind_t kind, int arg);

/** Nutzer-Aktionen (Einstellungen am Gerät). */
void sk_net_request_setup(void);
void sk_net_cancel_setup(void);
void sk_net_forget(void);
/** Standby: WLAN absichtlich aus (true) bzw. wieder an und verbinden (false). Während der Einrichtung
 *  ohne Wirkung. Die Aktionen laufen im WLAN-Thread (der Neustart des Funkchips dauert einige Sekunden). */
void sk_net_pause(bool pause);

/** Wird das Gerät gerade benutzt? Im Standby geht die Einrichtung nicht von selbst auf, eine von selbst
 *  geöffnete schließt wieder. */
void sk_net_present(bool present);

/** Neue Zugangsdaten von der Seite: werden kopiert und ausprobiert. false = gerade nicht möglich. */
bool sk_net_submit(const sk_wifi_creds_t *c);

/** Bisher gefundene Netze (für die Seite), kehrt sofort zurück. busy: Suche läuft noch, die Liste kann wachsen.
 *  Eine ältere Liste stößt von selbst eine neue Suche an. */
int sk_net_scan(sk_scan_entry_t *out, int max, bool *busy);

/** „Erneut suchen“: neue Suche im Hintergrund (läuft schon eine, passiert nichts). */
void sk_net_rescan(void);

/** Stand für Display und Seite. ap_pass nur fürs Display (QR-Code), nie an die Seite geben. */
typedef struct {
    sk_net_state_t state;
    sk_net_err_t error;
    bool has_saved;
    int phones;
    char ap_ssid[SK_SSID_MAX + 1];
    char ap_pass[SK_AP_PASS_LEN + 1];
    uint8_t ap_ip[4];
    char ssid[SK_SSID_MAX + 1]; /* Netz, das verbunden ist oder gerade ausprobiert wird */
    uint8_t ip[4];              /* verbunden: eigene Adresse im Heimnetz (sonst 0) */
    int8_t rssi;                /* verbunden: Signalstärke in dBm (0 = unbekannt) */
    uint32_t seq;               /* zählt bei jeder Änderung hoch (Display zeichnet nur dann neu) */
} sk_net_status_t;

void sk_net_status(sk_net_status_t *out);

/* ------------------------------------------------------------------ Server (sk_setup_srv.c) */

/** HTTP- und DNS-Server für die Einrichtungsseite starten/stoppen (vom Ablauf-Thread benutzt). */
bool sk_setup_srv_start(const sk_net_config_t *cfg, const uint8_t ip[4]);
void sk_setup_srv_stop(void);

/** Die eingebettete Seite (aus web/setup.html beim Bauen erzeugt). */
extern const unsigned char sk_setup_page[];
extern const size_t sk_setup_page_len;
