/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sim_net.c – gespielter WLAN-Treiber für den Simulator (zum Ausprobieren der Einrichtung).
 *
 * Der Simulator nutzt das Netz des Rechners; WLAN wird hier nur gespielt, damit Ablauf, Display und
 * Einrichtungsseite am PC zu sehen sind. Sonos selbst wird nie gespielt (Projektregel).
 *   - Ohne --setup gilt ein erfundenes Netz als gespeichert und „verbindet“ sofort.
 *   - Mit --setup startet der Simulator ohne Zugangsdaten: Hotspot (gespielt) und Einrichtungsseite
 *     unter http://127.0.0.1:8080/ (nur auf diesem Rechner erreichbar).
 *   - Erfundene Netze: „Testnetz“ (Passwort „geheim123“ klappt, andere scheitern), „Nachbar-WLAN“
 *     (scheitert immer am Passwort), ein offenes Gastnetz und ein Name mit HTML darin (prüft, dass
 *     die Seite Namen nur als Text zeigt). Nicht aufgeführte Namen werden „nicht gefunden“.
 *   - 8 s nach dem Öffnen „verbindet“ sich ein Handy mit dem Hotspot (zweite Ansicht am Display).
 * Zugangsdaten bleiben nur im Speicher, nichts wird auf die Platte geschrieben.
 */
#include "sim_net.h"

#include "sk_platform.h"
#include "sk_setup.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static bool s_setup_mode;
static sk_wifi_creds_t s_store; /* „gespeichert“, nur im RAM */
static bool s_has_store;
static bool s_ap_on;
static volatile unsigned s_gen; /* jede neue Aktion macht ältere Rückmeldungen ungültig */
static void *s_font[2];
static size_t s_font_len[2];

static const sk_scan_entry_t NETS[] = {
    {"Testnetz", -48, true},
    {"Nachbar-WLAN", -71, true},
    {"Café Gast", -79, false},
    {"<b>Kein</b> HTML", -86, true},
};

/* ------------------------------------------------------------------ verzögerte Rückmeldungen */

typedef struct {
    unsigned gen;
    uint32_t delay_ms;
    sk_net_ev_kind_t kind;
    int arg;
    bool then_ip; /* nach ASSOCIATED auch GOT_IP */
    bool always;  /* unabhängig von späteren Aktionen melden (Handy im Hotspot) */
} later_t;

static void *later_main(void *arg)
{
    later_t l = *(later_t *)arg;
    free(arg);
    sk_sleep_ms(l.delay_ms);
    if (!l.always && l.gen != s_gen) return NULL; /* inzwischen abgebrochen oder neu verbunden */
    sk_net_event(l.kind, l.arg);
    if (l.then_ip) {
        sk_sleep_ms(400);
        if (l.gen == s_gen) sk_net_event(SK_EV_GOT_IP, 0);
    }
    return NULL;
}

static void later(uint32_t delay_ms, sk_net_ev_kind_t kind, int arg, bool then_ip, bool always)
{
    later_t *l = malloc(sizeof *l);
    if (!l) return;
    *l = (later_t){.gen = always ? s_gen : ++s_gen, .delay_ms = delay_ms, .kind = kind, .arg = arg,
                   .then_ip = then_ip, .always = always};
    pthread_t t;
    if (pthread_create(&t, NULL, later_main, l) == 0) pthread_detach(t);
    else free(l);
}

/* ------------------------------------------------------------------ Treiber */

static bool drv_load(sk_wifi_creds_t *c)
{
    memset(c, 0, sizeof *c);
    if (s_has_store) {
        *c = s_store;
        return true;
    }
    if (s_setup_mode) return false;
    snprintf(c->ssid, sizeof c->ssid, "Simuliertes WLAN");
    return true;
}

static bool drv_save(const sk_wifi_creds_t *c)
{
    s_store = *c;
    s_has_store = true;
    printf("[sim-wlan] Zugangsdaten „gespeichert“ (nur im Speicher)\n");
    return true;
}

static void drv_erase(void)
{
    sk_wipe(&s_store, sizeof s_store);
    s_has_store = false;
    s_setup_mode = true;
}

static void drv_connect(const sk_wifi_creds_t *c)
{
    if (!strcmp(c->ssid, "Simuliertes WLAN") && !s_setup_mode) {
        later(300, SK_EV_ASSOCIATED, 0, true, false);
        return;
    }
    if (s_has_store && !strcmp(c->ssid, s_store.ssid) && !strcmp(c->pass, s_store.pass)) {
        later(800, SK_EV_ASSOCIATED, 0, true, false); /* früher erfolgreich eingerichtet */
        return;
    }
    const sk_scan_entry_t *net = NULL;
    for (size_t i = 0; i < sizeof NETS / sizeof NETS[0]; i++) {
        if (!strcmp(c->ssid, NETS[i].ssid)) net = &NETS[i];
    }
    if (!net) {
        later(2500, SK_EV_DISCONNECTED, SK_NET_ERR_NOT_FOUND, false, false);
    } else if (!net->secure || !strcmp(c->pass, "geheim123")) {
        later(1500, SK_EV_ASSOCIATED, 0, true, false);
    } else {
        later(2000, SK_EV_DISCONNECTED, SK_NET_ERR_AUTH, false, false);
    }
}

static void drv_sta_stop(void)
{
    s_gen++;
}

static bool drv_ap_open(const char *ssid, const char *pass, uint8_t ip[4])
{
    (void)pass; /* nie ausgeben */
    ip[0] = 127, ip[1] = 0, ip[2] = 0, ip[3] = 1;
    printf("[sim-wlan] Hotspot „%s“ (gespielt); Seite: http://127.0.0.1:%d/\n", ssid, SIM_NET_HTTP_PORT);
    later(8000, SK_EV_PHONE, 1, false, true); /* ein Handy kommt dazu */
    s_ap_on = true;
    return true;
}

static void drv_ap_close(void)
{
    s_ap_on = false;
    printf("[sim-wlan] Hotspot geschlossen\n");
}

static int drv_scan(int part, sk_scan_entry_t *out, int n, int max)
{
    if (!s_ap_on) { /* Hotspot noch zu: alles am Stück */
        if (part > 0) return SK_SCAN_END;
        sk_sleep_ms(1200);
        for (size_t i = 0; i < sizeof NETS / sizeof NETS[0] && n < max; i++) out[n++] = NETS[i];
        return n;
    }
    if (part >= 13) return SK_SCAN_END;
    sk_sleep_ms(100); /* wie am Gerät: ein Kanal je Teil, die Netze liegen verstreut */
    if (part % 3 == 0 && (size_t)part / 3 < sizeof NETS / sizeof NETS[0] && n < max) out[n++] = NETS[part / 3];
    return n;
}

static void drv_random(uint8_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) out[i] = (uint8_t)(rand() >> 7); /* nur Simulator */
}

static const char *drv_device_id(void)
{
    return "SIM1";
}

static bool drv_link_info(uint8_t ip[4], int8_t *rssi)
{
    ip[0] = 192, ip[1] = 0, ip[2] = 2, ip[3] = 10; /* Dokumentationsadresse, wie in den Tests */
    *rssi = (int8_t)(-46 - rand() % 5);            /* schwankt etwas, wie echt */
    return true;
}

static const sk_net_driver_t DRIVER = {
    .load = drv_load,
    .save = drv_save,
    .erase = drv_erase,
    .connect = drv_connect,
    .sta_stop = drv_sta_stop,
    .ap_open = drv_ap_open,
    .ap_close = drv_ap_close,
    .scan = drv_scan,
    .random = drv_random,
    .device_id = drv_device_id,
    .link_info = drv_link_info,
};

/* Schrift für die Einrichtungsseite einlesen (wie am Gerät eingebettet) */
static void *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    void *p = n > 0 ? malloc((size_t)n) : NULL;
    if (p && fread(p, 1, (size_t)n, f) != (size_t)n) {
        free(p);
        p = NULL;
    }
    fclose(f);
    *len = p ? (size_t)n : 0;
    return p;
}

bool sim_net_start(const char *font_dir, bool setup_mode)
{
    s_setup_mode = setup_mode;
    srand((unsigned)time(NULL));
    char path[1024];
    snprintf(path, sizeof path, "%s/Inter-Regular.ttf", font_dir);
    s_font[0] = read_file(path, &s_font_len[0]);
    snprintf(path, sizeof path, "%s/Inter-SemiBold.ttf", font_dir);
    s_font[1] = read_file(path, &s_font_len[1]);
    const sk_net_config_t cfg = {
        .drv = &DRIVER,
        .http_port = SIM_NET_HTTP_PORT,
        .dns_port = 0, /* Port 53 bräuchte Administratorrechte; am PC nicht nötig */
        .local_only = true,
        .font_regular = s_font[0],
        .font_regular_len = s_font_len[0],
        .font_semibold = s_font[1],
        .font_semibold_len = s_font_len[1],
    };
    return sk_net_start(&cfg);
}
