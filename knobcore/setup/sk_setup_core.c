/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_setup_core.c – reine Funktionen der WLAN-Einrichtung (ohne Netz, ohne Threads, getestet).
 * Beschreibung in sk_setup.h.
 */
#include "sk_setup.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ------------------------------------------------------------------ Hilfen */

void sk_wipe(void *p, size_t n)
{
    /* über einen volatile-Zeiger: Der Compiler darf das Schreiben nicht als „unnötig“ weglassen,
     * auch wenn der Speicher danach nicht mehr gelesen wird */
    volatile unsigned char *v = (volatile unsigned char *)p;
    while (n--) *v++ = 0;
}

static int hex_val(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* ------------------------------------------------------------------ Formular */

int sk_form_field(const char *body, size_t len, const char *name, char *out, size_t cap)
{
    if (!body || !name || !out || !cap) return -2;
    size_t nlen = strlen(name), i = 0;
    while (i < len) {
        size_t end = i; /* Ende dieses Paares (vor '&' oder Schluss) */
        while (end < len && body[end] != '&') end++;
        size_t eq = i;
        while (eq < end && body[eq] != '=') eq++;
        if (eq - i == nlen && !memcmp(body + i, name, nlen)) {
            size_t o = 0;
            for (size_t k = eq < end ? eq + 1 : end; k < end; k++) {
                int c = (unsigned char)body[k];
                if (c == '+') {
                    c = ' ';
                } else if (c == '%') {
                    int h = k + 2 < end ? hex_val(body[k + 1]) : -1, l = h >= 0 ? hex_val(body[k + 2]) : -1;
                    if (h < 0 || l < 0) goto bad;
                    c = h * 16 + l;
                    k += 2;
                }
                if (c == 0 || o + 1 >= cap) goto bad; /* kein Nullbyte im Text; Platz fürs Ende lassen */
                out[o++] = (char)c;
            }
            out[o] = 0;
            return (int)o;
bad:
            sk_wipe(out, cap); /* halb dekodierte Passwörter nicht liegen lassen */
            return -2;
        }
        i = end + 1;
    }
    out[0] = 0;
    return -1;
}

sk_cred_err_t sk_creds_check(const char *ssid, const char *pass)
{
    size_t sl = ssid ? strlen(ssid) : 0, pl = pass ? strlen(pass) : 0;
    if (!sl) return SK_CRED_SSID_EMPTY;
    if (sl > SK_SSID_MAX) return SK_CRED_SSID_LONG;
    if (!pl) return SK_CRED_OK; /* offenes Netz */
    if (pl < 8) return SK_CRED_PASS_SHORT;
    if (pl > SK_PASS_MAX) return SK_CRED_PASS_LONG;
    for (size_t i = 0; i < pl; i++) {
        unsigned char c = (unsigned char)pass[i];
        if (c < 0x20 || c == 0x7F) return SK_CRED_PASS_CHARS;
        if (pl == SK_PASS_MAX && hex_val(c) < 0) return SK_CRED_PASS_HEX; /* 64 Zeichen = fertiger Schlüssel */
    }
    return SK_CRED_OK;
}

const char *sk_cred_code(sk_cred_err_t e)
{
    switch (e) {
    case SK_CRED_OK:         return "";
    case SK_CRED_SSID_EMPTY: return "ssid_empty";
    case SK_CRED_SSID_LONG:  return "ssid_long";
    case SK_CRED_PASS_SHORT: return "pass_short";
    case SK_CRED_PASS_LONG:  return "pass_long";
    case SK_CRED_PASS_HEX:   return "pass_hex";
    case SK_CRED_PASS_CHARS: return "pass_chars";
    }
    return "invalid";
}

/* ------------------------------------------------------------------ JSON und QR-Text */

size_t sk_json_str(char *out, size_t cap, const char *s)
{
    static const char HEX[] = "0123456789abcdef";
    if (!out || !cap) return 0;
    if (cap < 3) {
        out[0] = 0;
        return 0;
    }
    size_t o = 0;
    out[o++] = '"';
    const unsigned char *p = (const unsigned char *)(s ? s : "");
    while (*p) {
        char esc[8];
        size_t n, adv = 1;
        unsigned c = *p;
        if (c == '"' || c == '\\') {
            esc[0] = '\\';
            esc[1] = (char)c;
            n = 2;
        } else if (c < 0x20) {
            memcpy(esc, "\\u00", 4);
            esc[4] = HEX[c >> 4];
            esc[5] = HEX[c & 15];
            n = 6;
        } else {
            /* UTF-8-Zeichen nur ganz übernehmen */
            adv = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
            for (size_t k = 1; k < adv; k++) {
                if (!p[k]) {
                    adv = k;
                    break;
                }
            }
            memcpy(esc, p, adv);
            n = adv;
        }
        if (o + n + 2 > cap) break; /* Platz für schließendes " und Nullbyte */
        memcpy(out + o, esc, n);
        o += n;
        p += adv;
    }
    out[o++] = '"';
    out[o] = 0;
    return o;
}

/* Text mit \ vor den Sonderzeichen des WIFI:-Formats anhängen; false = kein Platz */
static bool qr_put(char *out, size_t cap, size_t *o, const char *s, bool escape)
{
    for (; *s; s++) {
        bool special = escape && strchr("\\;,:\"", *s);
        if (*o + (special ? 2 : 1) >= cap) return false;
        if (special) out[(*o)++] = '\\';
        out[(*o)++] = *s;
    }
    out[*o] = 0;
    return true;
}

size_t sk_wifi_qr(char *out, size_t cap, const char *ssid, const char *pass)
{
    if (!out || !cap || !ssid) return 0;
    size_t o = 0;
    out[0] = 0;
    bool open = !pass || !pass[0];
    bool ok = qr_put(out, cap, &o, open ? "WIFI:T:nopass;S:" : "WIFI:T:WPA;S:", false) &&
              qr_put(out, cap, &o, ssid, true) &&
              (open || (qr_put(out, cap, &o, ";P:", false) && qr_put(out, cap, &o, pass, true))) &&
              qr_put(out, cap, &o, ";;", false);
    if (!ok) {
        sk_wipe(out, cap);
        return 0;
    }
    return o;
}

void sk_setup_password(const uint8_t *rnd, size_t n, char *out)
{
    /* 32 Zeichen: Kleinbuchstaben ohne l und o, Ziffern 2–9 → 5 Bit je Zeichen, gleich verteilt */
    static const char ALPHA[] = "abcdefghijkmnpqrstuvwxyz23456789";
    for (size_t i = 0; i < n; i++) out[i] = ALPHA[rnd[i] & 31];
    out[n] = 0;
}

/* ------------------------------------------------------------------ DNS */

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

size_t sk_dns_answer(const uint8_t *q, size_t qlen, const uint8_t ip[4], uint8_t *out, size_t cap)
{
    if (!q || qlen < 12 || !out) return 0;
    if (q[2] & 0x80) return 0;                /* schon eine Antwort */
    if (((q[2] >> 3) & 0x0F) != 0) return 0;  /* nur normale Anfragen (Opcode 0) */
    if (rd16(q + 4) != 1) return 0;           /* genau eine Frage */
    /* Name: Teile mit Längenbyte, Ende 0; keine Verweise (in Fragen nicht üblich) */
    size_t p = 12, name_len = 0;
    for (;;) {
        if (p >= qlen) return 0;
        uint8_t l = q[p++];
        if (!l) break;
        if (l > 63) return 0;
        name_len += (size_t)l + 1;
        if (name_len > 255 || p + l > qlen) return 0;
        p += l;
    }
    if (p + 4 > qlen) return 0;
    uint16_t qtype = rd16(q + p), qclass = rd16(q + p + 2);
    p += 4; /* Ende der Frage */
    bool answer = qtype == 1 && (qclass & 0x7FFF) == 1; /* A, IN */
    size_t total = p + (answer ? 16 : 0);
    if (total > cap) return 0;
    memcpy(out, q, p);
    /* Kopf: Antwort, maßgeblich, Rekursion wie angefragt und „verfügbar“, kein Fehler */
    out[2] = (uint8_t)(0x80 | 0x04 | (q[2] & 0x01));
    out[3] = 0x80;
    out[6] = 0;
    out[7] = answer ? 1 : 0;
    out[8] = out[9] = out[10] = out[11] = 0; /* keine weiteren Abschnitte (EDNS der Frage weglassen) */
    if (answer) {
        uint8_t *a = out + p;
        a[0] = 0xC0;
        a[1] = 0x0C; /* Name: Verweis auf die Frage */
        a[2] = 0;
        a[3] = 1; /* Typ A */
        a[4] = 0;
        a[5] = 1; /* Klasse IN */
        a[6] = a[7] = a[8] = 0;
        a[9] = 10; /* gültig 10 s: nach der Einrichtung schnell wieder normale Namen */
        a[10] = 0;
        a[11] = 4;
        memcpy(a + 12, ip, 4);
    }
    return total;
}

/* ------------------------------------------------------------------ HTTP */

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
    return s;
}

int sk_http_parse(char *buf, size_t len, sk_http_req_t *req)
{
    if (!buf || !req) return -1;
    size_t head = 0;
    for (size_t i = 0; i + 3 < len; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n' && buf[i + 2] == '\r' && buf[i + 3] == '\n') {
            head = i + 4;
            break;
        }
    }
    if (!head) return 0;
    memset(req, 0, sizeof *req);
    req->host = "";
    req->head_len = head;
    buf[head - 2] = 0; /* Kopf als Text abschließen (zweites \r\n) */
    /* Anfragezeile: METHODE PFAD VERSION */
    char *line = buf, *next = strstr(line, "\r\n");
    if (next) *next = 0;
    char *sp1 = strchr(line, ' ');
    if (!sp1) return -1;
    *sp1 = 0;
    char *target = sp1 + 1, *sp2 = strchr(target, ' ');
    if (!sp2 || target[0] != '/') return -1;
    *sp2 = 0;
    char *query = strchr(target, '?');
    if (query) *query = 0;
    req->method = line;
    req->path = target;
    /* Kopfzeilen */
    while (next) {
        line = next + 2;
        next = strstr(line, "\r\n");
        if (next) *next = 0;
        char *colon = strchr(line, ':');
        if (!colon) continue;
        *colon = 0;
        char *value = trim(colon + 1);
        if (!strcasecmp(line, "Content-Length")) {
            char *e;
            unsigned long v = strtoul(value, &e, 10);
            if (e == value || *e) return -1;
            req->content_length = (size_t)v;
        } else if (!strcasecmp(line, "Host")) {
            req->host = value;
        }
    }
    return 1;
}

bool sk_is_captive_probe(const char *path)
{
    static const char *const PROBES[] = {
        "/generate_204", "/gen_204", "/hotspot-detect.html", "/library/test/success.html",
        "/connecttest.txt", "/ncsi.txt", "/redirect", "/canonical.html", "/success.txt",
        "/mobile/status.php", "/kindle-wifi/wifistub.html",
    };
    if (!path) return false;
    for (size_t i = 0; i < sizeof PROBES / sizeof PROBES[0]; i++) {
        if (!strcmp(path, PROBES[i])) return true;
    }
    return false;
}

/* ------------------------------------------------------------------ Ablauf */

const char *sk_net_state_name(sk_net_state_t s)
{
    switch (s) {
    case SK_NET_OFF:        return "off";
    case SK_NET_CONNECTING: return "connecting";
    case SK_NET_CONNECTED:  return "connected";
    case SK_NET_SETUP:      return "setup";
    case SK_NET_TESTING:    return "testing";
    case SK_NET_DONE:       return "done";
    case SK_NET_PAUSED:     return "paused";
    }
    return "?";
}

const char *sk_net_err_name(sk_net_err_t e)
{
    switch (e) {
    case SK_NET_ERR_NONE:      return "";
    case SK_NET_ERR_NOT_FOUND: return "not_found";
    case SK_NET_ERR_AUTH:      return "auth";
    case SK_NET_ERR_TIMEOUT:   return "timeout";
    case SK_NET_ERR_NO_IP:     return "no_ip";
    }
    return "?";
}

static void enter(sk_net_t *m, sk_net_state_t s, uint32_t now)
{
    m->state = s;
    m->since_ms = now;
}

/* Nächsten Versuch mit dem gespeicherten WLAN planen (Pause wächst bis SK_NET_RETRY_MAX_MS) */
static void plan_retry(sk_net_t *m, uint32_t now)
{
    if (!m->has_saved) return;
    if (!m->retry_ms) m->retry_ms = SK_NET_RETRY_MIN_MS;
    m->retry_pending = true;
    m->retry_at_ms = now + m->retry_ms;
    m->retry_ms = m->retry_ms * 2 > SK_NET_RETRY_MAX_MS ? SK_NET_RETRY_MAX_MS : m->retry_ms * 2;
}

/* Hotspot öffnen (falls zu) und in die Einrichtung wechseln */
static unsigned to_setup(sk_net_t *m, uint32_t now)
{
    unsigned a = 0;
    if (!m->ap_open) {
        m->ap_open = true;
        a |= SK_ACT_AP_OPEN;
    }
    enter(m, SK_NET_SETUP, now);
    return a;
}

/* Einrichtung von selbst öffnen? Nur solange jemand das Gerät benutzt und sie nicht gerade abgebrochen hat. */
static bool auto_setup_due(const sk_net_t *m, uint32_t now)
{
    if (m->state != SK_NET_CONNECTING || !m->failing || m->away || m->dismissed) return false;
    const uint32_t t = now - m->fail_since_ms;
    return t >= SK_NET_AUTO_SETUP_MS || (m->missing >= SK_NET_MISSING_TRIES && t >= SK_NET_MISSING_MS);
}

/* Das gespeicherte WLAN wird weiter versucht, aber erst nach einer Weile: Das Handy soll in Ruhe in den Hotspot
 * finden, jeder Versuch wechselt den Funkkanal. */
static unsigned auto_setup(sk_net_t *m, uint32_t now)
{
    m->manual = false;
    m->error = m->missing ? SK_NET_ERR_NOT_FOUND : SK_NET_ERR_NONE; /* Display: warum es aufgeht */
    m->retry_pending = true;
    m->retry_ms = SK_NET_RETRY_MAX_MS;
    m->retry_at_ms = now + m->retry_ms;
    return SK_ACT_STA_STOP | to_setup(m, now); /* ein laufender Versuch verhinderte die Netzsuche */
}

/* Hotspot schließen (falls offen) */
static unsigned close_ap(sk_net_t *m)
{
    m->manual = false;
    m->phones = 0;
    if (!m->ap_open) return 0;
    m->ap_open = false;
    return SK_ACT_AP_CLOSE;
}

/* Hotspot schließen und das gespeicherte WLAN neu verbinden. Am Gerät überlebt die Heimnetz-Verbindung
 * den Hotspot nicht: Sie bleibt angemeldet, aber es kommen keine Pakete mehr an (Coprozessor im
 * Doppelbetrieb). Ein frisches Verbinden dauert nur wenige Sekunden und macht sie wieder nutzbar. */
static unsigned close_ap_reconnect(sk_net_t *m, uint32_t now)
{
    unsigned a = close_ap(m);
    if (!a) return 0;
    m->error = SK_NET_ERR_NONE;
    m->sta_up = false;
    m->retry_pending = false;
    m->retry_ms = SK_NET_RETRY_MIN_MS;
    enter(m, SK_NET_CONNECTING, now);
    return a | SK_ACT_CONNECT_SAVED;
}

/* Funk aus. Eine offene Einrichtung endet; ohne gespeichertes WLAN geht sie beim Wecken wieder auf. */
static unsigned pause_now(sk_net_t *m, uint32_t now)
{
    unsigned a = close_ap(m) | SK_ACT_STA_STOP | SK_ACT_RADIO_OFF;
    m->pause_wanted = false;
    m->sta_up = false;
    m->failing = false;
    m->missing = 0;
    m->retry_pending = false;
    m->ap_retry_pending = false;
    m->error = SK_NET_ERR_NONE;
    enter(m, SK_NET_PAUSED, now);
    return a;
}

/* Ausprobieren gescheitert: zurück in die Einrichtung, gespeichertes WLAN später wieder versuchen */
static unsigned test_failed(sk_net_t *m, sk_net_err_t err, uint32_t now)
{
    m->error = err;
    m->sta_up = false;
    m->retry_ms = SK_NET_RETRY_MIN_MS;
    plan_retry(m, now);
    enter(m, SK_NET_SETUP, now);
    return SK_ACT_DROP_NEW | SK_ACT_STA_STOP;
}

unsigned sk_net_step(sk_net_t *m, const sk_net_ev_t *ev)
{
    unsigned a = 0;
    uint32_t now = ev->now_ms;
    switch (ev->kind) {
    case SK_EV_BOOT:
        if (m->state != SK_NET_OFF) break;
        m->has_saved = ev->arg != 0;
        m->retry_ms = SK_NET_RETRY_MIN_MS;
        if (m->has_saved) {
            enter(m, SK_NET_CONNECTING, now);
            a |= SK_ACT_CONNECT_SAVED;
        } else {
            a |= to_setup(m, now);
        }
        break;

    case SK_EV_ASSOCIATED:
        if (m->state == SK_NET_TESTING) m->associated = true;
        break;

    case SK_EV_GOT_IP:
        m->sta_up = true;
        m->failing = false;
        m->missing = 0;
        m->dismissed = false;
        m->retry_pending = false;
        m->retry_ms = SK_NET_RETRY_MIN_MS;
        if (m->state == SK_NET_TESTING) {
            m->error = SK_NET_ERR_NONE;
            m->has_saved = true;
            enter(m, SK_NET_DONE, now);
            a |= SK_ACT_SAVE | SK_ACT_DROP_NEW;
        } else if (m->state == SK_NET_CONNECTING || (m->state == SK_NET_SETUP && !m->manual && m->has_saved)) {
            /* gespeichertes WLAN wieder da; ein automatisch geöffneter Hotspot ist nicht mehr nötig.
             * War er offen, wurde während des Doppelbetriebs verbunden: neu verbinden. */
            enter(m, SK_NET_CONNECTED, now);
            a |= close_ap_reconnect(m, now);
        }
        break;

    case SK_EV_DISCONNECTED:
        if (m->state == SK_NET_TESTING) {
            /* SK_NET_ERR_NONE = selbst getrennt (Wechsel vom alten aufs neue Netz): kein Fehlschlag */
            if (ev->arg == SK_NET_ERR_NONE) break;
            if (++m->tries < SK_NET_TEST_TRIES) {
                a |= SK_ACT_CONNECT_NEW;
            } else {
                a |= test_failed(m, m->associated ? SK_NET_ERR_NO_IP : (sk_net_err_t)ev->arg, now);
            }
            break;
        }
        m->sta_up = false;
        /* selbst getrennt (neuer Versuch, Abbrechen, Vergessen): kein Fehlschlag, kein Wiederholen –
         * sonst bräche der nächste geplante Versuch den gerade laufenden ab */
        if (ev->arg == SK_NET_ERR_NONE && m->state != SK_NET_CONNECTED) break;
        if (m->state == SK_NET_CONNECTED) {
            m->retry_ms = SK_NET_RETRY_MIN_MS;
            enter(m, SK_NET_CONNECTING, now);
        }
        if (m->state == SK_NET_CONNECTING || m->state == SK_NET_SETUP || m->state == SK_NET_DONE) {
            if (!m->failing) {
                m->failing = true;
                m->fail_since_ms = now;
            }
            m->missing = ev->arg == SK_NET_ERR_NOT_FOUND ? m->missing + 1 : 0;
            plan_retry(m, now);
            if (auto_setup_due(m, now)) a |= auto_setup(m, now);
        }
        break;

    case SK_EV_SUBMIT:
        if (m->state != SK_NET_SETUP) break;
        m->error = SK_NET_ERR_NONE;
        m->tries = 0;
        m->associated = false;
        m->sta_up = false;
        m->retry_pending = false;
        enter(m, SK_NET_TESTING, now);
        a |= SK_ACT_CONNECT_NEW;
        break;

    case SK_EV_START_SETUP:
        if (m->state == SK_NET_CONNECTING || m->state == SK_NET_CONNECTED) {
            m->error = SK_NET_ERR_NONE;
            /* Mitten im Verbinden ist keine Netzsuche möglich: Versuch beenden */
            if (m->state == SK_NET_CONNECTING) a |= SK_ACT_STA_STOP;
            a |= to_setup(m, now);
        }
        if (m->state == SK_NET_SETUP) m->manual = true;
        break;

    case SK_EV_CANCEL_SETUP:
        if ((m->state != SK_NET_SETUP && m->state != SK_NET_TESTING) || !m->has_saved) break;
        if (m->state == SK_NET_TESTING) a |= SK_ACT_DROP_NEW;
        m->error = SK_NET_ERR_NONE;
        m->dismissed = true;
        a |= close_ap_reconnect(m, now);
        if (!(a & SK_ACT_CONNECT_SAVED)) { /* Hotspot war schon zu */
            m->retry_pending = false;
            m->retry_ms = SK_NET_RETRY_MIN_MS;
            enter(m, SK_NET_CONNECTING, now);
            a |= SK_ACT_CONNECT_SAVED;
        }
        break;

    case SK_EV_FORGET:
        if (m->state == SK_NET_OFF) break;
        if (m->state == SK_NET_TESTING) a |= SK_ACT_DROP_NEW;
        a |= SK_ACT_STA_STOP | SK_ACT_ERASE;
        m->has_saved = false;
        m->sta_up = false;
        m->failing = false;
        m->retry_pending = false;
        m->manual = false;
        m->error = SK_NET_ERR_NONE;
        a |= to_setup(m, now);
        break;

    case SK_EV_PHONE:
        m->phones = ev->arg > 0 ? ev->arg : 0;
        m->phone_ms = now;
        break;

    case SK_EV_AP_FAILED:
        m->ap_open = false;
        m->ap_retry_pending = true;
        m->ap_retry_at_ms = now + SK_NET_AP_RETRY_MS;
        break;

    case SK_EV_PAUSE:
        if (m->state == SK_NET_OFF || m->state == SK_NET_PAUSED) break;
        /* Einrichtung mit Handy im Hotspot nicht abbrechen: später (SK_EV_TICK) */
        if (m->state == SK_NET_TESTING || m->state == SK_NET_DONE || (m->state == SK_NET_SETUP && m->phones > 0)) {
            m->pause_wanted = true;
            break;
        }
        a |= pause_now(m, now);
        break;

    case SK_EV_RESUME:
        m->pause_wanted = false;
        if (m->state != SK_NET_PAUSED) break;
        a |= SK_ACT_RADIO_ON;
        m->retry_ms = SK_NET_RETRY_MIN_MS;
        if (m->has_saved) {
            enter(m, SK_NET_CONNECTING, now);
            a |= SK_ACT_CONNECT_SAVED;
        } else {
            a |= to_setup(m, now);
        }
        break;

    case SK_EV_PRESENT:
        m->away = ev->arg == 0;
        /* Von selbst geöffnet und niemand schaut hin: Hotspot zu, nur noch das bekannte WLAN versuchen */
        if (m->away && m->state == SK_NET_SETUP && !m->manual && m->has_saved && m->phones == 0) {
            a |= close_ap_reconnect(m, now);
        }
        break;

    case SK_EV_TICK:
        if (m->state == SK_NET_TESTING && now - m->since_ms >= SK_NET_TEST_MS) {
            a |= test_failed(m, m->associated ? SK_NET_ERR_NO_IP : SK_NET_ERR_TIMEOUT, now);
        } else if (m->state == SK_NET_DONE && now - m->since_ms >= SK_NET_DONE_MS) {
            enter(m, m->sta_up ? SK_NET_CONNECTED : SK_NET_CONNECTING, now);
            a |= close_ap_reconnect(m, now);
        }
        /* Gespeichertes WLAN erneut versuchen. Nicht, solange ein Handy im Hotspot ist: Die Suche
         * nach dem Router wechselt den Funkkanal, und das Handy flöge aus dem Hotspot. */
        if (m->retry_pending && (int32_t)(now - m->retry_at_ms) >= 0 &&
            (m->state == SK_NET_CONNECTING || (m->state == SK_NET_SETUP && m->phones == 0))) {
            m->retry_pending = false;
            a |= SK_ACT_CONNECT_SAVED;
        }
        /* Hotspot ging nicht auf: erneut versuchen, solange eingerichtet werden soll */
        if (m->ap_retry_pending && (int32_t)(now - m->ap_retry_at_ms) >= 0) {
            m->ap_retry_pending = false;
            if (m->state == SK_NET_SETUP && !m->ap_open) {
                m->ap_open = true;
                a |= SK_ACT_AP_OPEN;
            }
        }
        /* Gespeichertes WLAN klappt lange nicht (Router aus, Passwort geändert): Hotspot dazu öffnen */
        if (auto_setup_due(m, now)) {
            a &= ~SK_ACT_CONNECT_SAVED;
            a |= auto_setup(m, now);
        }
        /* Standby wartet darauf, dass die Einrichtung fertig ist oder das Handy eine Weile weg */
        if (m->pause_wanted && (m->state == SK_NET_CONNECTED || m->state == SK_NET_CONNECTING ||
                                (m->state == SK_NET_SETUP && m->phones == 0 && now - m->phone_ms >= SK_NET_LEAVE_MS))) {
            a = (a & ~(SK_ACT_CONNECT_SAVED | SK_ACT_AP_OPEN)) | pause_now(m, now);
        }
        break;
    }
    return a;
}
