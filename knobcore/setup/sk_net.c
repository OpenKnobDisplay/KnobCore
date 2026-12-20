/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_net.c – Ablauf-Thread der WLAN-Verbindung und -Einrichtung.
 *
 * Ereignisse (vom Treiber, von der Seite, vom Display) landen in einer kleinen Warteschlange. Der
 * Thread holt sie ab, rechnet mit sk_net_step() den nächsten Zustand und führt die Aufträge über den
 * Treiber aus. Treiber-Aufrufe laufen ohne gehaltene Sperre, weil der Treiber selbst wieder
 * sk_net_event() aufrufen darf (wie Tkinter: Rückrufe nie im gesperrten Abschnitt).
 *
 * Zugangsdaten liegen nur hier im RAM: die gespeicherten (für Wiederverbindungen) und kurzzeitig
 * neue von der Seite. Neue werden nach dem Speichern oder Scheitern überschrieben (sk_wipe).
 * Im Log stehen nur Zustände, keine Netznamen und nie Passwörter.
 */
#include "sk_platform.h"
#include "sk_setup.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define QUEUE_LEN 16
#define TICK_MS   250
#define LOOP_MS   50   /* Takt, solange Zeitgrenzen laufen (Verbinden, Einrichtung) */
#define CALM_MS   1000 /* verbunden oder pausiert: nur auf Ereignisse warten (die wecken sofort) */
#define LINK_MS   10000 /* so oft IP und Signalstärke abfragen, solange verbunden (fragt den Funkchip) */

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t s_scan_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_t s_thread;
static bool s_started;
static sk_net_config_t s_cfg;
static sk_net_t s_m;
static sk_wifi_creds_t s_saved, s_new;
static sk_net_ev_t s_queue[QUEUE_LEN];
static int s_qhead, s_qlen;
static sk_net_status_t s_st; /* Hotspot-Name, -Passwort, -Adresse; Rest wird beim Abfragen ergänzt */
static uint32_t s_seq;

/* ------------------------------------------------------------------ Warteschlange */

static pthread_cond_t s_ev_cond = PTHREAD_COND_INITIALIZER; /* neues Ereignis in der Warteschlange */

static void push_locked(sk_net_ev_kind_t kind, int arg)
{
    pthread_cond_signal(&s_ev_cond);
    if (s_qlen == QUEUE_LEN) { /* voll (sollte nie passieren): ältestes Ereignis verwerfen */
        s_qhead = (s_qhead + 1) % QUEUE_LEN;
        s_qlen--;
    }
    s_queue[(s_qhead + s_qlen) % QUEUE_LEN] = (sk_net_ev_t){.kind = kind, .arg = arg};
    s_qlen++;
}

void sk_net_event(sk_net_ev_kind_t kind, int arg)
{
    pthread_mutex_lock(&s_lock);
    push_locked(kind, arg);
    pthread_mutex_unlock(&s_lock);
}

void sk_net_request_setup(void)
{
    sk_net_event(SK_EV_START_SETUP, 0);
}

void sk_net_cancel_setup(void)
{
    sk_net_event(SK_EV_CANCEL_SETUP, 0);
}

void sk_net_forget(void)
{
    sk_net_event(SK_EV_FORGET, 0);
}

void sk_net_pause(bool pause)
{
    sk_net_event(pause ? SK_EV_PAUSE : SK_EV_RESUME, 0);
}

bool sk_net_submit(const sk_wifi_creds_t *c)
{
    pthread_mutex_lock(&s_lock);
    bool ok = s_started && s_m.state == SK_NET_SETUP;
    if (ok) {
        s_new = *c;
        push_locked(SK_EV_SUBMIT, 0);
    }
    pthread_mutex_unlock(&s_lock);
    return ok;
}

/* Eine Netzsuche wechselt den Funkkanal; ist der Hotspot offen, verlieren Handys dabei die Verbindung
 * (sie flogen nach dem Öffnen der Seite aus dem Hotspot). Deshalb wird kurz vor dem Öffnen gesucht und
 * die Seite bekommt diese Liste; erst „Erneut suchen“ nach SCAN_FRESH_S sucht wieder wirklich. */
#define SCAN_FRESH_S 30
static sk_scan_entry_t s_scan_cache[SK_SCAN_MAX];
static int s_scan_n = -1;
static time_t s_scan_t;

static int scan_now(void)
{
    int n = s_cfg.drv->scan(s_scan_cache, SK_SCAN_MAX);
    s_scan_n = n < 0 ? 0 : n > SK_SCAN_MAX ? SK_SCAN_MAX : n;
    s_scan_t = time(NULL);
    return s_scan_n;
}

int sk_net_scan(sk_scan_entry_t *out, int max)
{
    if (!s_started || !s_cfg.drv->scan) return 0;
    pthread_mutex_lock(&s_scan_lock); /* nie zwei Suchen gleichzeitig */
    if (s_scan_n < 0 || time(NULL) - s_scan_t >= SCAN_FRESH_S) scan_now();
    int n = s_scan_n < max ? s_scan_n : max;
    memcpy(out, s_scan_cache, (size_t)n * sizeof *out);
    pthread_mutex_unlock(&s_scan_lock);
    return n;
}

void sk_net_status(sk_net_status_t *out)
{
    pthread_mutex_lock(&s_lock);
    *out = s_st;
    out->state = s_m.state;
    out->error = s_m.error;
    out->has_saved = s_m.has_saved;
    out->phones = s_m.phones;
    const char *ssid = s_m.state == SK_NET_TESTING ? s_new.ssid : s_m.has_saved ? s_saved.ssid : "";
    snprintf(out->ssid, sizeof out->ssid, "%s", ssid);
    out->seq = s_seq;
    pthread_mutex_unlock(&s_lock);
}

/* ------------------------------------------------------------------ Aufträge */

static void open_ap(void)
{
    const sk_net_driver_t *d = s_cfg.drv;
    uint8_t rnd[SK_AP_PASS_LEN], ip[4] = {0};
    char ssid[SK_SSID_MAX + 1], pass[SK_AP_PASS_LEN + 1];
    d->random(rnd, sizeof rnd);
    sk_setup_password(rnd, sizeof rnd, pass);
    sk_wipe(rnd, sizeof rnd);
    const char *id = d->device_id ? d->device_id() : NULL;
    snprintf(ssid, sizeof ssid, "SoKnob-%.4s", id && id[0] ? id : "0000");
    if (d->scan) { /* vor dem Öffnen suchen, siehe sk_net_scan */
        pthread_mutex_lock(&s_scan_lock);
        scan_now();
        pthread_mutex_unlock(&s_scan_lock);
    }
    if (d->ap_open(ssid, pass, ip)) {
        pthread_mutex_lock(&s_lock);
        snprintf(s_st.ap_ssid, sizeof s_st.ap_ssid, "%s", ssid);
        memcpy(s_st.ap_pass, pass, sizeof s_st.ap_pass);
        memcpy(s_st.ap_ip, ip, 4);
        s_seq++; /* Display: QR-Code neu zeichnen */
        pthread_mutex_unlock(&s_lock);
        if (!sk_setup_srv_start(&s_cfg, ip)) printf("[wlan] Einrichtungsseite startet nicht\n");
        printf("[wlan] Hotspot offen\n");
    } else {
        printf("[wlan] Hotspot lässt sich nicht öffnen – neuer Versuch gleich\n");
        sk_net_event(SK_EV_AP_FAILED, 0);
    }
    sk_wipe(pass, sizeof pass);
}

static void close_ap(void)
{
    sk_setup_srv_stop();
    s_cfg.drv->ap_close();
    pthread_mutex_lock(&s_lock);
    sk_wipe(s_st.ap_pass, sizeof s_st.ap_pass);
    s_st.ap_ssid[0] = 0;
    memset(s_st.ap_ip, 0, 4);
    s_seq++;
    pthread_mutex_unlock(&s_lock);
    printf("[wlan] Hotspot geschlossen\n");
}

static void run(unsigned a)
{
    const sk_net_driver_t *d = s_cfg.drv;
    sk_wifi_creds_t c;
    if (a & SK_ACT_STA_STOP) d->sta_stop();
    if ((a & SK_ACT_RADIO_OFF) && d->radio) {
        d->radio(false);
        printf("[wlan] Funk aus (Standby)\n");
    }
    if ((a & SK_ACT_RADIO_ON) && d->radio) {
        d->radio(true);
        printf("[wlan] Funk an\n");
    }
    if (a & SK_ACT_ERASE) {
        d->erase();
        pthread_mutex_lock(&s_lock);
        sk_wipe(&s_saved, sizeof s_saved);
        pthread_mutex_unlock(&s_lock);
        printf("[wlan] Zugangsdaten gelöscht\n");
    }
    if (a & SK_ACT_AP_OPEN) open_ap();
    /* Hotspot zuerst schließen, dann verbinden: Eine Verbindung, die noch im Doppelbetrieb (Hotspot +
     * Heimnetz) entsteht, bekommt am Gerät keine Pakete (nicht einmal eine Adresse vom Router). */
    if (a & SK_ACT_AP_CLOSE) close_ap();
    if (a & (SK_ACT_CONNECT_SAVED | SK_ACT_CONNECT_NEW)) {
        pthread_mutex_lock(&s_lock);
        c = (a & SK_ACT_CONNECT_NEW) ? s_new : s_saved;
        pthread_mutex_unlock(&s_lock);
        d->connect(&c);
        sk_wipe(&c, sizeof c);
    }
    if (a & SK_ACT_SAVE) {
        pthread_mutex_lock(&s_lock);
        c = s_new;
        s_saved = s_new;
        pthread_mutex_unlock(&s_lock);
        if (!d->save(&c)) printf("[wlan] Speichern fehlgeschlagen – gilt nur bis zum Neustart\n");
        sk_wipe(&c, sizeof c);
    }
    if (a & SK_ACT_DROP_NEW) {
        pthread_mutex_lock(&s_lock);
        sk_wipe(&s_new, sizeof s_new);
        pthread_mutex_unlock(&s_lock);
    }
}

/* Verbunden: eigene IP und Signalstärke für die Anzeige holen; sonst leeren. */
static void poll_link(void)
{
    pthread_mutex_lock(&s_lock);
    bool up = s_m.sta_up;
    pthread_mutex_unlock(&s_lock);
    uint8_t ip[4] = {0};
    int8_t rssi = 0;
    if (up && s_cfg.drv->link_info && !s_cfg.drv->link_info(ip, &rssi)) {
        memset(ip, 0, 4);
        rssi = 0;
    }
    pthread_mutex_lock(&s_lock);
    if (!s_m.sta_up) { /* inzwischen getrennt */
        memset(ip, 0, 4);
        rssi = 0;
    }
    if (memcmp(s_st.ip, ip, 4) || s_st.rssi != rssi) {
        memcpy(s_st.ip, ip, 4);
        s_st.rssi = rssi;
        s_seq++;
    }
    pthread_mutex_unlock(&s_lock);
}

/* ------------------------------------------------------------------ Thread */

static void *net_main(void *arg)
{
    (void)arg;
    sk_wifi_creds_t c; /* erst lokal laden: das Display liest s_saved schon (sk_net_status) */
    bool has = s_cfg.drv->load(&c);
    pthread_mutex_lock(&s_lock);
    s_saved = c;
    pthread_mutex_unlock(&s_lock);
    sk_wipe(&c, sizeof c);
    sk_net_event(SK_EV_BOOT, has);
    uint32_t last_tick = sk_now_ms(), last_link = last_tick;
    for (;;) {
        uint32_t now = sk_now_ms();
        bool tick = now - last_tick >= TICK_MS;
        if (tick) last_tick = now;
        bool want_link = now - last_link >= LINK_MS;
        for (;;) {
            sk_net_ev_t ev;
            pthread_mutex_lock(&s_lock);
            if (s_qlen) {
                ev = s_queue[s_qhead];
                s_qhead = (s_qhead + 1) % QUEUE_LEN;
                s_qlen--;
            } else if (tick) {
                ev = (sk_net_ev_t){.kind = SK_EV_TICK};
                tick = false;
            } else {
                pthread_mutex_unlock(&s_lock);
                break;
            }
            ev.now_ms = now;
            sk_net_state_t before = s_m.state;
            sk_net_err_t err_before = s_m.error;
            int phones_before = s_m.phones;
            unsigned a = sk_net_step(&s_m, &ev);
            /* eingereichte Daten, die nicht ausprobiert werden (Zustand passte nicht mehr): weg damit */
            if (ev.kind == SK_EV_SUBMIT && s_m.state != SK_NET_TESTING) sk_wipe(&s_new, sizeof s_new);
            bool changed = before != s_m.state || err_before != s_m.error || phones_before != s_m.phones;
            if (ev.kind == SK_EV_GOT_IP || ev.kind == SK_EV_DISCONNECTED) want_link = true; /* sofort nachsehen */
            if (changed) s_seq++;
            sk_net_state_t after = s_m.state;
            sk_net_err_t err = s_m.error;
            pthread_mutex_unlock(&s_lock);
            if (before != after) {
                printf("[wlan] %s → %s%s%s\n", sk_net_state_name(before), sk_net_state_name(after),
                       err ? ", Fehler " : "", sk_net_err_name(err));
            }
            if (a) run(a);
        }
        if (want_link) {
            last_link = now;
            poll_link();
        }
        pthread_mutex_lock(&s_lock);
        bool calm = (s_m.state == SK_NET_CONNECTED || s_m.state == SK_NET_PAUSED) && !s_m.ap_open;
        if (s_qlen == 0) sk_cond_wait_ms(&s_ev_cond, &s_lock, calm ? CALM_MS : LOOP_MS);
        pthread_mutex_unlock(&s_lock);
    }
    return NULL;
}

bool sk_net_start(const sk_net_config_t *cfg)
{
    if (s_started || !cfg || !cfg->drv) return s_started;
    s_cfg = *cfg;
    s_started = true;
    if (pthread_create(&s_thread, NULL, net_main, NULL) != 0) {
        s_started = false;
        return false;
    }
    pthread_detach(s_thread);
    return true;
}
