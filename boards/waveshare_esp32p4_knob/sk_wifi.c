/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_wifi.c – WLAN über den Funk-Coprozessor: Treiber für die Einrichtung (knobcore/setup).
 *
 * Den Ablauf (verbinden, wiederholen, Hotspot für die Einrichtung) steuert sk_net.c plattformunabhängig.
 * Hier steht nur, was ESP-IDF-spezifisch ist (ESP-IDF arbeitet mit Ereignissen, ähnlich Callbacks in Tkinter):
 *   1. NVS (Flash-Speicher), Netzwerkstapel und Ereignisschleife starten.
 *   2. Den Coprozessor über das Board-Gerät „wireless“ hochfahren (esp_extconn_init). Scheitert das
 *      („bootup failed“), startet das Gerät selbst neu (höchstens SK_BOOT_RETRIES-mal hintereinander).
 *   3. esp_wifi wie bei jedem ESP32 einrichten und starten.
 *   4. Treiberfunktionen für sk_net: Zugangsdaten im NVS, verbinden, Hotspot, Netzsuche.
 *   5. Ereignisse des WLAN-Treibers an sk_net weitergeben (verbunden, getrennt mit Grund, IP, Handy im Hotspot).
 *
 * Datenschutz: Passwörter stehen nie im Log. Netznamen auch nicht (nur Zustände). Das Hotspot-Passwort
 * ist zufällig und gilt nur für eine Einrichtung. Die Zugangsdaten liegen im NVS (unverschlüsselt, wie
 * bei den meisten Geräten dieser Art; Verschlüsselung siehe README „WLAN-Einrichtung“).
 */
#include "sk_wifi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dev_custom.h"
#include "esp_attr.h"
#include "esp_board_manager.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_extconn.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_netif_net_stack.h"
#include "esp_pthread.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/dhcp.h"
#include "lwip/dns.h"
#include "lwip/prot/dhcp.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sk_platform.h"
#include "sk_settings.h"
#include "sk_setup.h"

static const char *TAG = "sk_wifi";

#define DEV_WIRELESS    "wireless" /* Gerätename in der Board-Beschreibung von Waveshare */
#define BIT_CONNECTED   BIT0
#define BIT_STA_STARTED BIT1
#define NVS_NS          "sk_wifi"
#define SCAN_RECORDS    32  /* Treffer je Einzelsuche */
#define SCAN_CHANNELS   13  /* bei offenem Hotspot einzeln, siehe drv_scan */
static sk_wifi_web_t s_web; /* Schriften und Haken der App (sk_wifi_start) */
#define SK_BOOT_RETRIES 2          /* Neustarts, wenn der Coprozessor nicht hochkommt */
#define SK_BOOT_MAGIC   0x534B5746u /* „SKWF“: Zähler unten ist gültig */
#define AP_CHANNEL      6          /* Kanal des Hotspots, solange kein Router verbunden ist */
#define AP_MAX_PHONES   2
/* Mehrere Access Points mit demselben Netznamen (UniFi, Mesh): stärksten wählen und im Betrieb wechseln */
#define ROAM_CHECK_MS   60000  /* so oft das Signal prüfen */
#define ROAM_RSSI       (-75)  /* darunter gilt das Signal als schwach (zweimal hintereinander) */
#define ROAM_GAIN       8      /* so viel dB muss ein anderer Access Point besser sein */
#define ROAM_BACKOFF_MS 300000 /* nichts Besseres gefunden: so lange bis zur nächsten Suche */
#define ROAM_GRACE_MS   15000  /* Sonos: so lange gelten Netzfehler als Wechsel, nicht als Ausfall */

static EventGroupHandle_t s_events;
static esp_netif_t *s_ap_netif;
static char s_id[5];               /* „AB12“ aus der MAC: Name des Hotspots */
static volatile bool s_own_leave;  /* wir trennen selbst: nächstes „Verlassen“ ist kein Fehler */
static volatile bool s_sta_busy;   /* Station verbindet gerade oder ist verbunden */
/* Nach eigenem Trennen und Verbinden meldet der Treiber oft zusätzlich „Station verlässt das Netz“ (Grund 36), auch
 * ohne Verbindung und bis zu zweimal. Als Fehlschlag gezählt, verlängerte das die Pausen, und „Netz nicht gefunden“
 * kam nie mehrmals hintereinander. Kurz nach einem eigenen Aufruf zählt diese Meldung deshalb nicht; das Ergebnis des
 * Versuchs kommt danach noch. */
static volatile uint32_t s_own_call_t;
#define OWN_LEAVE_MS 3000
static esp_netif_t *s_sta_netif;
static volatile bool s_ap_on;
static int s_phones;               /* Handys im Hotspot */

/* Überlebt einen Software-Neustart (nicht das Ausschalten): Zähler für die Neustarts beim Hochfahren */
static __NOINIT_ATTR uint32_t s_boot_magic, s_boot_fails;

/* ------------------------------------------------------------------ Board-Gerät „wireless“
 * Die Board-Beschreibung nennt den Coprozessor ein „custom“-Gerät; den Treiber liefert die
 * Anwendung. Der Board Manager findet ihn über dieses Makro (Eintrag in einem Linker-Abschnitt). */

static uint8_t s_wireless_handle;

static int wireless_init(void *config, int config_size, void **handle)
{
    (void)config;
    (void)config_size;
    if (!handle) return ESP_ERR_INVALID_ARG;
    esp_extconn_config_t cfg = ESP_EXTCONN_CONFIG_DEFAULT();
    esp_err_t err = esp_extconn_init(&cfg);
    if (err != ESP_OK) return err;
    *handle = &s_wireless_handle;
    return ESP_OK;
}

static int wireless_deinit(void *handle)
{
    (void)handle;
    return ESP_ERR_NOT_SUPPORTED; /* esp-extconn kann den Coprozessor nicht wieder abschalten */
}

CUSTOM_DEVICE_IMPLEMENT(wireless, wireless_init, wireless_deinit);

/* ------------------------------------------------------------------ Zugangsdaten (NVS) */

/* Feld lesen; false, wenn es fehlt oder nicht passt */
static bool nvs_str(nvs_handle_t h, const char *key, char *out, size_t cap)
{
    size_t len = cap;
    return nvs_get_str(h, key, out, &len) == ESP_OK;
}

static bool drv_load(sk_wifi_creds_t *c)
{
    memset(c, 0, sizeof *c);
    nvs_handle_t h;
    uint8_t no_cfg = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        bool ok = nvs_str(h, "ssid", c->ssid, sizeof c->ssid) && c->ssid[0];
        if (ok && !nvs_str(h, "pass", c->pass, sizeof c->pass)) c->pass[0] = 0;
        nvs_get_u8(h, "nocfg", &no_cfg);
        nvs_close(h);
        if (ok) {
            ESP_LOGI(TAG, "Zugangsdaten aus dem Speicher");
            return true;
        }
    }
    /* Entwicklung: WLAN aus menuconfig, solange nichts gespeichert und nicht „vergessen“ wurde */
    if (!no_cfg && CONFIG_SOKNOB_WIFI_SSID[0]) {
        snprintf(c->ssid, sizeof c->ssid, "%s", CONFIG_SOKNOB_WIFI_SSID);
        snprintf(c->pass, sizeof c->pass, "%s", CONFIG_SOKNOB_WIFI_PASSWORD);
        ESP_LOGI(TAG, "Zugangsdaten aus menuconfig");
        return true;
    }
    ESP_LOGI(TAG, "Keine Zugangsdaten – Einrichtung");
    return false;
}

/* Zugangsdaten neu oder gelöscht: gemerkten Schlüssel und Adresse verwerfen */
static void creds_changed(void);

static bool drv_save(const sk_wifi_creds_t *c)
{
    creds_changed();
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    bool ok = nvs_set_str(h, "ssid", c->ssid) == ESP_OK && nvs_set_str(h, "pass", c->pass) == ESP_OK &&
              nvs_set_u8(h, "nocfg", 1) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    ESP_LOGI(TAG, "%s", ok ? "Zugangsdaten gespeichert" : "Zugangsdaten nicht gespeichert");
    return ok;
}

static void drv_erase(void)
{
    creds_changed();
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_erase_key(h, "ssid");
    nvs_erase_key(h, "pass");
    nvs_set_u8(h, "nocfg", 1); /* auch die menuconfig-Daten nicht mehr nehmen */
    nvs_commit(h);
    nvs_close(h);
    /* Was der WLAN-Treiber selbst gespeichert hat (letzte Verbindung) */
    if (nvs_open("nvs.net80211", NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
}

void sk_wifi_erase_creds(void)
{
    drv_erase();
}

/* ------------------------------------------------------------------ Verbinden, Hotspot, Suche */

/* Alle Access Points mit diesem Namen suchen (alle Kanäle, blockiert ~1–2 s); den stärksten liefern.
 * false, wenn keiner gefunden wurde. Der Treiber sollte das mit „sort_method“ selbst tun, landete am
 * Gerät aber trotzdem bei −88 dBm, obwohl ein besserer Access Point da war (UniFi, 19.12.). */
static bool find_best_ap(const char *ssid, uint8_t bssid[6], int8_t *rssi, uint8_t *channel, int *count)
{
    wifi_scan_config_t cfg = {.ssid = (uint8_t *)ssid, .show_hidden = false};
    cfg.scan_time.active.min = 30;
    cfg.scan_time.active.max = 120;
    esp_err_t err = esp_wifi_scan_start(&cfg, true);
    if (err == ESP_ERR_WIFI_STATE) { /* gerade mitten im Verbinden/Trennen: kurz warten, einmal wiederholen */
        vTaskDelay(pdMS_TO_TICKS(500));
        err = esp_wifi_scan_start(&cfg, true);
    }
    if (err != ESP_OK) return false;
    uint16_t cnt = SCAN_RECORDS;
    wifi_ap_record_t *rec = calloc(cnt, sizeof *rec);
    if (!rec) {
        esp_wifi_clear_ap_list();
        return false;
    }
    if (esp_wifi_scan_get_ap_records(&cnt, rec) != ESP_OK) cnt = 0;
    int best = -1;
    *count = 0;
    for (int i = 0; i < cnt; i++) {
        if (strncmp((const char *)rec[i].ssid, ssid, sizeof rec[i].ssid) != 0) continue;
        (*count)++;
        if (best < 0 || rec[i].rssi > rec[best].rssi) best = i;
    }
    if (best >= 0) {
        memcpy(bssid, rec[best].bssid, 6);
        *rssi = rec[best].rssi;
        *channel = rec[best].primary;
    }
    free(rec);
    return best >= 0;
}

/* Zuletzt verbundener Access Point: Nach dem Wecken (Funkchip war aus) und beim Start (im Flash gemerkt,
 * sk_hint_ap_*) direkt dorthin, ohne Suche über alle Kanäle (~1,6 s). Klappt das nicht, sucht der nächste
 * Versuch wieder; die Suche nach einem stärkeren Access Point (Roaming) läuft wie gewohnt. */
static uint8_t s_last_bssid[6], s_last_ch;
static bool s_have_last, s_quick;

/* Abgeleiteter Schlüssel (PMK) des letzten WPA2-Netzes. Ihn aus dem Passwort zu berechnen, sind 4096 Runden
 * SHA-1; beim direkten Verbinden bekommt der Treiber deshalb gleich das Ergebnis (64 Hex-Zeichen).
 * Sicherheit: nur im RAM, nie in NVS oder Log; er gilt nur für genau diesen Namen und dieses Passwort und wird
 * bei „WLAN vergessen“ und neuen Zugangsdaten überschrieben. Nur für reine WPA2-Netze: WPA3 (SAE) handelt je
 * Verbindung einen neuen Schlüssel aus und braucht dafür das Passwort. Passt er nicht, nimmt der nächste
 * Versuch wieder das Passwort. */
static struct {
    bool ok;
    sk_wifi_creds_t cred;
    uint8_t key[32];
} s_pmk;
static bool s_last_wpa2; /* letzter Access Point konnte nur WPA2 */

/* Dieselbe Funktion, die der WPA-Teil von ESP-IDF nutzt (nicht in einer öffentlichen Kopfdatei) */
extern int pbkdf2_sha1(const char *passphrase, const uint8_t *ssid, size_t ssid_len, int iterations, uint8_t *buf,
                       size_t buflen);

static void pmk_forget(void) { sk_wipe(&s_pmk, sizeof s_pmk); }

static void pmk_use(const sk_wifi_creds_t *c, wifi_config_t *cfg)
{
    size_t n = strlen(c->pass);
    if (!s_last_wpa2 || n < 8 || n > 63) return;
    if (!s_pmk.ok || strcmp(s_pmk.cred.ssid, c->ssid) || strcmp(s_pmk.cred.pass, c->pass)) {
        pmk_forget();
        if (pbkdf2_sha1(c->pass, (const uint8_t *)c->ssid, strlen(c->ssid), 4096, s_pmk.key, sizeof s_pmk.key) != 0) {
            pmk_forget();
            return;
        }
        s_pmk.cred = *c;
        s_pmk.ok = true;
    }
    static const char HEX[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) { /* genau 64 Zeichen, ohne Ende-Zeichen (so erlaubt) */
        cfg->sta.password[2 * i] = (uint8_t)HEX[s_pmk.key[i] >> 4];
        cfg->sta.password[2 * i + 1] = (uint8_t)HEX[s_pmk.key[i] & 15];
    }
}

/* Letzte Adresse sofort wieder benutzen: Beim direkten Verbinden mit demselben Access Point gilt sie schon,
 * während der Router sie noch bestätigt. Der DHCP-Client läuft dabei ganz normal: Bestätigt der Router die
 * Adresse, ändert sich nichts; vergibt er eine andere, setzt lwIP sie sofort (kein Warten auf einen Fehlschlag),
 * und die Apps verbinden sich neu. Nur innerhalb der Leihfrist – so lange gibt der Router die Adresse niemand
 * anderem –, nur im RAM, also nicht nach dem Einschalten. */
#define LEASE_MARGIN_S 120
static struct {
    ip4_addr_t ip, mask, gw;
    ip_addr_t dns;
    int64_t until_us; /* Ende der Leihfrist (esp_timer), 0 = keine */
} s_lease;
static bool s_lease_try;  /* dieses Verbinden darf sie nutzen */
static uint32_t s_ip_now; /* den Apps gemeldete Adresse */

/* Vor dem Ausschalten des Funkchips: bestätigte Adresse und Restzeit merken (lwIP-Task) */
static esp_err_t lease_note(void *arg)
{
    (void)arg;
    struct netif *nif = esp_netif_get_netif_impl(s_sta_netif);
    struct dhcp *d = nif ? netif_dhcp_data(nif) : NULL;
    if (!d || (d->state != DHCP_STATE_BOUND && d->state != DHCP_STATE_RENEWING && d->state != DHCP_STATE_REBINDING))
        return ESP_OK; /* nicht bestätigt: die alte Frist gilt weiter */
    int64_t left = ((int64_t)d->t0_timeout - d->lease_used) * DHCP_COARSE_TIMER_SECS - LEASE_MARGIN_S;
    ip4_addr_copy(s_lease.ip, *netif_ip4_addr(nif));
    ip4_addr_copy(s_lease.mask, *netif_ip4_netmask(nif));
    ip4_addr_copy(s_lease.gw, *netif_ip4_gw(nif));
    s_lease.dns = *dns_getserver(0);
    s_lease.until_us = left > 0 ? esp_timer_get_time() + left * 1000000 : 0;
    return ESP_OK;
}

/* Verbunden, der DHCP-Client fragt schon: Adresse vorläufig setzen (lwIP-Task). esp_netif meldet daraufhin
 * GOT_IP wie bei einer Antwort des Routers. */
static esp_err_t lease_apply(void *arg)
{
    (void)arg;
    struct netif *nif = esp_netif_get_netif_impl(s_sta_netif);
    struct dhcp *d = nif ? netif_dhcp_data(nif) : NULL;
    if (!d || d->state == DHCP_STATE_OFF || !netif_is_up(nif) || !ip4_addr_isany(netif_ip4_addr(nif))) return ESP_FAIL;
    dns_setserver(0, &s_lease.dns);
    netif_set_addr(nif, &s_lease.ip, &s_lease.mask, &s_lease.gw);
    return ESP_OK;
}

static void creds_changed(void)
{
    pmk_forget();
    memset(&s_lease, 0, sizeof s_lease);
}

/* Muss nach dem Standard-Handler von ESP-IDF laufen (der startet DHCP), deshalb eigens für dieses Ereignis
 * angemeldet: Handler für alle Ereignisse (on_event) kommen vor denen für ein bestimmtes. */
static void on_sta_connected(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg, (void)base, (void)id, (void)data;
    bool use = s_lease_try && s_lease.until_us > esp_timer_get_time();
    s_lease_try = false;
    if (use && esp_netif_tcpip_exec(lease_apply, NULL) == ESP_OK) ESP_LOGI(TAG, "Adresse wie zuletzt, Router bestätigt noch");
}

/* Selbst trennen: Die Meldung danach ist kein Fehler. Ohne laufende Verbindung kommt meist keine. */
static void leave(void)
{
    s_own_leave = s_sta_busy;
    s_own_call_t = sk_now_ms();
    esp_wifi_disconnect();
}

static void drv_connect(const sk_wifi_creds_t *c)
{
    wifi_config_t cfg = {0};
    memcpy(cfg.sta.ssid, c->ssid, strnlen(c->ssid, sizeof cfg.sta.ssid));
    memcpy(cfg.sta.password, c->pass, strnlen(c->pass, sizeof cfg.sta.password));
    cfg.sta.threshold.authmode = c->pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    cfg.sta.pmf_cfg.capable = true;
    /* Mehrere Access Points mit demselben Namen (Mesh, Repeater): alle Kanäle absuchen und den stärksten
     * nehmen. Vorgabe wäre der erste gefundene – am Gerät war das einer mit −89 dBm, jede Anfrage an
     * Sonos brauchte dann bis zu 2 s (19.12.). */
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    leave();
    /* Stärksten Access Point selbst wählen und fest vorgeben. Nicht bei offenem Hotspot: Die Suche über
     * alle Kanäle ließe das Handy herausfallen (dann wie bisher der Treiber). */
    uint8_t bssid[6];
    int8_t rssi;
    uint8_t ch;
    int n = 0;
    bool quick = s_quick && s_have_last && !s_ap_on;
    s_quick = false;
    s_lease_try = quick;
    if (quick) {
        pmk_use(c, &cfg);
        memcpy(cfg.sta.bssid, s_last_bssid, 6);
        cfg.sta.bssid_set = true;
        cfg.sta.channel = s_last_ch;
        cfg.sta.scan_method = WIFI_FAST_SCAN; /* nur dieser Kanal */
        ESP_LOGI(TAG, "Access Point wie zuletzt, Kanal %u", s_last_ch);
    } else if (!s_ap_on && find_best_ap(c->ssid, bssid, &rssi, &ch, &n)) {
        memcpy(cfg.sta.bssid, bssid, 6);
        cfg.sta.bssid_set = true;
        cfg.sta.channel = ch;
        cfg.sta.scan_method = WIFI_FAST_SCAN; /* Access Point steht fest: nicht noch einmal alle Kanäle */
        ESP_LOGI(TAG, "Access Point gewählt: %d dBm, Kanal %u (%d mit diesem Namen)", rssi, ch, n);
    }
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    sk_wipe(&cfg, sizeof cfg); /* Kopie des Passworts auf dem Stack löschen */
    s_own_call_t = sk_now_ms();
    if (err == ESP_OK) err = esp_wifi_connect();
    if (err == ESP_OK) s_sta_busy = true;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Verbinden nicht möglich: %s", esp_err_to_name(err));
        sk_net_event(SK_EV_DISCONNECTED, SK_NET_ERR_TIMEOUT);
    }
}

static void drv_sta_stop(void)
{
    leave();
}

/* Für die Anzeige nach dem Verbinden: eigene Adresse und Signalstärke */
static bool drv_link_info(uint8_t ip[4], int8_t *rssi)
{
    esp_netif_ip_info_t info;
    wifi_ap_record_t ap;
    if (!s_sta_netif || esp_netif_get_ip_info(s_sta_netif, &info) != ESP_OK || !info.ip.addr) return false;
    memcpy(ip, &info.ip.addr, 4);
    *rssi = esp_wifi_sta_get_ap_info(&ap) == ESP_OK ? ap.rssi : 0;
    return true;
}

/* Heimnetz neben dem Hotspot erhalten: Beim Öffnen des Hotspots erreichte das Gerät im Heimnetz nichts
 * mehr (Lautsprecher, DNS), auch nach dem Schließen nicht. Deshalb vorher den DNS-Server des Heimnetzes
 * merken und danach Standardweg und DNS wieder aufs Heimnetz setzen. Die Logzeile hilft beim Prüfen. */
static esp_netif_dns_info_t s_home_dns;
static bool s_home_dns_ok;

static void save_home_route(void)
{
    s_home_dns_ok = s_sta_netif && esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &s_home_dns) == ESP_OK &&
                    s_home_dns.ip.u_addr.ip4.addr != 0;
}

static void restore_home_route(const char *when)
{
    if (!s_sta_netif) return;
    esp_netif_set_default_netif(s_sta_netif);
    if (s_home_dns_ok) esp_netif_set_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &s_home_dns);
    esp_netif_t *def = esp_netif_get_default_netif();
    esp_netif_dns_info_t dns = {0};
    esp_netif_get_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &dns);
    ESP_LOGI(TAG, "%s: Standardweg %s, DNS %s", when, def == s_sta_netif ? "Heimnetz" : def ? "Hotspot!" : "keiner!",
             dns.ip.u_addr.ip4.addr ? (s_home_dns_ok && dns.ip.u_addr.ip4.addr == s_home_dns.ip.u_addr.ip4.addr
                                           ? "wie vorher"
                                           : "geändert!")
                                    : "keiner!");
}

static bool drv_ap_open(const char *ssid, const char *pass, uint8_t ip[4])
{
    save_home_route();
    if (!s_ap_netif) s_ap_netif = esp_netif_create_default_wifi_ap();
    if (!s_ap_netif) return false;
    wifi_config_t cfg = {0};
    size_t sl = strnlen(ssid, sizeof cfg.ap.ssid);
    memcpy(cfg.ap.ssid, ssid, sl);
    cfg.ap.ssid_len = (uint8_t)sl;
    snprintf((char *)cfg.ap.password, sizeof cfg.ap.password, "%s", pass);
    cfg.ap.authmode = WIFI_AUTH_WPA2_PSK; /* verschlüsselt: das Heimnetz-Passwort geht nie offen durch die Luft */
    cfg.ap.channel = AP_CHANNEL;           /* mit verbundenem Router übernimmt der Hotspot dessen Kanal */
    cfg.ap.max_connection = AP_MAX_PHONES;
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &cfg);
    memset(&cfg, 0, sizeof cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Hotspot: %s", esp_err_to_name(err));
        esp_wifi_set_mode(WIFI_MODE_STA);
        return false;
    }
    esp_netif_ip_info_t info;
    if (esp_netif_get_ip_info(s_ap_netif, &info) != ESP_OK) return false;
    memcpy(ip, &info.ip.addr, 4); /* in Netz-Reihenfolge */
    /* DHCP-Option 114 (RFC 8910): Handys erfahren die Einrichtungsseite direkt. Den DNS-Server
     * (eigene Adresse) bietet der DHCP-Server von selbst an; unser DNS beantwortet dann alles. */
    static char uri[32];
    snprintf(uri, sizeof uri, "http://%u.%u.%u.%u/", ip[0], ip[1], ip[2], ip[3]);
    esp_netif_dhcps_stop(s_ap_netif);
    if (esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI, uri, strlen(uri)) != ESP_OK) {
        ESP_LOGW(TAG, "DHCP-Option 114 nicht gesetzt (Captive Portal klappt trotzdem über DNS)");
    }
    esp_netif_dhcps_start(s_ap_netif);
    restore_home_route("Hotspot offen");
    s_phones = 0;
    s_ap_on = true;
    return true;
}

static void drv_ap_close(void)
{
    s_ap_on = false;
    esp_wifi_set_mode(WIFI_MODE_STA);
    restore_home_route("Hotspot zu");
}

/* Eine Suche (blockierend) mit cfg; Treffer an out[0..n) anhängen, gleiche Namen nur einmal (stärkstes
 * Signal). Gibt die neue Anzahl zurück oder SK_SCAN_FAIL. */
static int scan_into(const wifi_scan_config_t *cfg, sk_scan_entry_t *out, int n, int max)
{
    esp_err_t err = esp_wifi_scan_start(cfg, true);
    if (err != ESP_OK) { /* ESP_ERR_WIFI_STATE: gerade mitten im Verbinden, sk_net versucht es gleich wieder */
        ESP_LOGW(TAG, "Netzsuche: %s", esp_err_to_name(err));
        return SK_SCAN_FAIL;
    }
    uint16_t cnt = SCAN_RECORDS;
    wifi_ap_record_t *rec = calloc(cnt, sizeof *rec);
    if (!rec) {
        esp_wifi_clear_ap_list();
        return n;
    }
    if (esp_wifi_scan_get_ap_records(&cnt, rec) != ESP_OK) cnt = 0;
    for (int i = 0; i < cnt; i++) {
        char ssid[SK_SSID_MAX + 1];
        snprintf(ssid, sizeof ssid, "%.*s", SK_SSID_MAX, (const char *)rec[i].ssid);
        int k = 0;
        while (k < n && (!ssid[0] || strcmp(out[k].ssid, ssid))) k++;
        if (k < n) { /* Name schon da (weiterer Router desselben Netzes) */
            if (rec[i].rssi > out[k].rssi) out[k].rssi = rec[i].rssi;
            continue;
        }
        if (n >= max) continue;
        snprintf(out[n].ssid, sizeof out[n].ssid, "%s", ssid);
        out[n].rssi = rec[i].rssi;
        out[n].secure = rec[i].authmode != WIFI_AUTH_OPEN;
        n++;
    }
    free(rec);
    return n;
}

/* Hotspot zu: alle Kanäle am Stück. Hotspot offen: je Teil ein Kanal, sonst bliebe er sekundenlang ohne Beacons
 * und das Handy flöge heraus (wie die Einrichtung von ESP-IDF, „group_channels“). Die Pausen macht sk_net. */
static int drv_scan(int part, sk_scan_entry_t *out, int n, int max)
{
    wifi_scan_config_t cfg = {.show_hidden = false};
    if (part >= (s_ap_on ? SCAN_CHANNELS : 1)) return SK_SCAN_END;
    if (s_ap_on) {
        cfg.scan_time.active.min = 30;
        cfg.scan_time.active.max = 80;
        cfg.channel = (uint8_t)(part + 1);
    }
    return scan_into(&cfg, out, n, max);
}

static void drv_random(uint8_t *out, size_t n)
{
    esp_fill_random(out, n);
}

static const char *drv_device_id(void)
{
    return s_id;
}

/* ------------------------------------------------------------------ Wechsel im Betrieb */

/* Jede Minute das Signal prüfen. Zweimal hintereinander schwach: nach einem deutlich stärkeren Access
 * Point desselben Netzes suchen und, wenn es einen gibt, neu verbinden (sk_net verbindet nach dem
 * Trennen von selbst neu, drv_connect wählt dann den stärksten). Kostet 2–5 s ohne Netz. */
static void roam_task(void *arg)
{
    (void)arg;
    int weak = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(ROAM_CHECK_MS));
        wifi_ap_record_t ap;
        if (s_ap_on || !(xEventGroupGetBits(s_events) & BIT_CONNECTED) || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
            weak = 0;
            continue;
        }
        weak = ap.rssi < ROAM_RSSI ? weak + 1 : 0;
        if (weak < 2) continue;
        weak = 0;
        char ssid[sizeof ap.ssid + 1];
        snprintf(ssid, sizeof ssid, "%.*s", (int)sizeof ap.ssid, (const char *)ap.ssid);
        uint8_t bssid[6];
        int8_t rssi;
        uint8_t ch;
        int n = 0;
        bool found = find_best_ap(ssid, bssid, &rssi, &ch, &n);
        if (!found || memcmp(bssid, ap.bssid, 6) == 0 || rssi < ap.rssi + ROAM_GAIN) {
            ESP_LOGI(TAG, "Signal schwach (%d dBm), kein besserer Access Point (%d gefunden)", ap.rssi, n);
            vTaskDelay(pdMS_TO_TICKS(ROAM_BACKOFF_MS));
            continue;
        }
        ESP_LOGW(TAG, "Wechsle Access Point: %d → %d dBm (Kanal %u)", ap.rssi, rssi, ch);
        if (s_web.roam_grace) s_web.roam_grace(ROAM_GRACE_MS);
        esp_wifi_disconnect(); /* sk_net meldet „getrennt“ und verbindet nach 1 s neu (stärkster AP) */
    }
}

/* Standby (sk_net_pause, WLAN-Thread): Funkchip ganz aus, über seinen Enable-Pin im Reset (stromlos;
 * gemessen ~20–50 mA weniger am USB). Wieder an: Chip neu starten und Firmware laden (~1,5 s), danach
 * verbindet sk_net. esp-extconn kann das erst in der eigenen Kopie (components/esp-extconn). */
static bool s_radio_off;

/* Funkchip aus/an und Funk-Sparmodus: Beides geht über den Bus zum Chip. Die Oberfläche (LVGL-Task) darf
 * nie warten, solange der Chip aus ist oder neu startet – ihr Befehl hinge, und er käme dem Startbefehl in
 * die Quere (der scheiterte dann mit SDIO-Timeout). Deshalb diese Sperre: wer sie nicht sofort bekommt
 * oder den Chip aus findet, merkt sich nur den Wunsch; drv_radio setzt ihn nach dem Start. */
static SemaphoreHandle_t s_radio_lock;
static volatile bool s_ps_want, s_ps_set;

static void apply_ps(void)
{
#if CONFIG_SOKNOB_WIFI_PS_STANDBY
    bool on = s_ps_want;
    /* MIN_MODEM: Der Funk schläft zwischen den Beacons des Routers (DTIM) und wacht zu jedem auf; die
     * Verbindung bleibt, Pakete kommen bis ~100–300 ms später an. Im Standby egal. */
    esp_err_t err = esp_wifi_set_ps(on ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
    if (err != ESP_OK) ESP_LOGW(TAG, "Funk-Sparmodus %s: %s", on ? "an" : "aus", esp_err_to_name(err));
    else ESP_LOGW(TAG, "Funk-Sparmodus %s", on ? "an" : "aus");
    s_ps_set = on;
#endif
}

static void drv_radio(bool on)
{
    xSemaphoreTake(s_radio_lock, portMAX_DELAY);
    if (!on) {
        if (!s_radio_off) {
            s_sta_busy = false;
            esp_netif_tcpip_exec(lease_note, NULL);
            esp_wifi_stop();
            esp_extconn_power_off();
            s_radio_off = true;
            s_ip_now = 0;
            if (s_web.online) s_web.online(false); /* nicht auf die Meldung des Treibers verlassen */
            ESP_LOGW(TAG, "Funkchip aus (Standby)");
        }
        xSemaphoreGive(s_radio_lock);
        return;
    }
    if (!s_radio_off) {
        xSemaphoreGive(s_radio_lock);
        return;
    }
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = ESP_FAIL;
    for (int i = 0; i < 3 && err != ESP_OK; i++) {
        if (i > 0) { /* ganz aus und kurz warten: sonst meldet sich der Chip am Bus nicht wieder */
            esp_extconn_power_off();
            vTaskDelay(pdMS_TO_TICKS(300));
        }
        err = esp_extconn_restart();
        if (err != ESP_OK) ESP_LOGW(TAG, "Funkchip startet nicht (Versuch %d)", i + 1);
    }
    if (err != ESP_OK) {
        /* Rückfall: ohne Funk wäre das Gerät nutzlos; ein Neustart bringt ihn sicher hoch */
        ESP_LOGE(TAG, "Funkchip startet nicht – Neustart");
        vTaskDelay(pdMS_TO_TICKS(200));
        esp_restart();
    }
    s_radio_off = false;
    s_quick = true; /* das folgende Verbinden ohne Suche */
    err = esp_wifi_start();
    ESP_LOGW(TAG, "Funkchip an nach %lld ms (%s)", (esp_timer_get_time() - t0) / 1000, esp_err_to_name(err));
    /* Immer setzen: Der frisch gestartete Treiber beginnt im Sparmodus, und der Wunsch kann aus der Zeit
     * stammen, als der Chip aus war. */
#if CONFIG_SOKNOB_WIFI_PS_STANDBY
    apply_ps();
#else
    esp_wifi_set_ps(WIFI_PS_NONE);
#endif
    xSemaphoreGive(s_radio_lock);
}

bool sk_wifi_radio_off(void)
{
    return s_radio_off;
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
    .radio = drv_radio,
};

/* ------------------------------------------------------------------ Ereignisse */

/* Trennungsgrund des Treibers → Fehler für Seite und Display */
static sk_net_err_t map_reason(uint8_t reason)
{
    switch (reason) {
    case WIFI_REASON_ASSOC_LEAVE:
        return SK_NET_ERR_NONE; /* nur bei eigenem Trennen, siehe on_event */
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        return SK_NET_ERR_NOT_FOUND;
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_MIC_FAILURE:
        return SK_NET_ERR_AUTH;
    default:
        return SK_NET_ERR_TIMEOUT; /* u. a. AUTH_EXPIRE, BEACON_TIMEOUT, CONNECTION_FAIL */
    }
}

/* Handys im Hotspot mitzählen (Ereignisse kommen nacheinander aus der Ereignisschleife) */
static void count_phones(int delta)
{
    s_phones = s_ap_on ? s_phones + delta : 0;
    if (s_phones < 0) s_phones = 0;
    sk_net_event(SK_EV_PHONE, s_phones);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        xEventGroupSetBits(s_events, BIT_STA_STARTED);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        sk_net_event(SK_EV_ASSOCIATED, 0);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        if (d->reason == WIFI_REASON_STA_LEAVING && !s_own_leave && !(xEventGroupGetBits(s_events) & BIT_CONNECTED) &&
            sk_now_ms() - s_own_call_t < OWN_LEAVE_MS) {
            return; /* siehe s_own_call_t */
        }
        xEventGroupClearBits(s_events, BIT_CONNECTED);
        s_sta_busy = false;
        sk_net_err_t err = map_reason(d->reason);
        if ((d->reason == WIFI_REASON_ASSOC_LEAVE || d->reason == WIFI_REASON_STA_LEAVING) && s_own_leave) {
            s_own_leave = false;
            err = SK_NET_ERR_NONE;
        } else if (err == SK_NET_ERR_NONE) {
            err = SK_NET_ERR_TIMEOUT; /* „verlassen“, ohne dass wir es wollten */
        }
        ESP_LOGW(TAG, "Getrennt, Grund %u (%s)", d->reason, err ? sk_net_err_name(err) : "selbst getrennt");
        s_ip_now = 0;
        if (s_web.online) s_web.online(false);
        sk_net_event(SK_EV_DISCONNECTED, err);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        /* Eigene IP nur in die Konsole (USB), nie in eingecheckte Dateien */
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            memcpy(s_last_bssid, ap.bssid, 6);
            s_last_ch = ap.primary;
            s_have_last = true;
            s_last_wpa2 = ap.authmode == WIFI_AUTH_WPA2_PSK || ap.authmode == WIFI_AUTH_WPA_WPA2_PSK;
            uint8_t hint[7];
            memcpy(hint, ap.bssid, 6);
            hint[6] = ap.primary;
            sk_hint_ap_save(hint); /* nur bei Änderung */
            ESP_LOGI(TAG, "Verbunden, IP " IPSTR ", Signal %d dBm, Kanal %d", IP2STR(&e->ip_info.ip), ap.rssi,
                     ap.primary);
        } else {
            ESP_LOGI(TAG, "Verbunden, IP " IPSTR, IP2STR(&e->ip_info.ip));
        }
        s_own_leave = false;
        xEventGroupSetBits(s_events, BIT_CONNECTED);
        if (s_web.online) {
            /* Router hat statt der vorläufigen eine andere Adresse vergeben: Verbindungen neu aufbauen */
            if (s_ip_now && s_ip_now != e->ip_info.ip.addr) s_web.online(false);
            s_web.online(true);
        }
        s_ip_now = e->ip_info.ip.addr;
        sk_net_event(SK_EV_GOT_IP, 0);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        count_phones(+1);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
        count_phones(-1);
    }
}

/* ------------------------------------------------------------------ Start */

static esp_err_t nvs_start(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        /* NVS-Bereich unbrauchbar (z. B. nach Änderung der Partitionstabelle): neu anlegen */
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "NVS löschen fehlgeschlagen");
        err = nvs_flash_init();
    }
    return err;
}

/* Coprozessor hochfahren. esp-extconn 0.4.0 kommt manchmal nicht hoch („bootup failed“ nach 10 s):
 * esp_sip_bootup() schickt den Startbefehl, bevor es sich auf die Antwort einstellt; antwortet der
 * Coprozessor schneller, geht sie verloren. Ein zweiter Versuch im selben Lauf ist mit esp-extconn
 * nicht möglich (kein deinit), ein Neustart des ganzen Geräts hilft. Deshalb hier automatisch. */
static esp_err_t coprocessor_start(void)
{
    if (s_boot_magic != SK_BOOT_MAGIC || esp_reset_reason() == ESP_RST_POWERON) {
        s_boot_magic = SK_BOOT_MAGIC; /* nach dem Einschalten steht Zufall im Speicher */
        s_boot_fails = 0;
    }
    esp_err_t err = esp_board_manager_init_device_by_name(DEV_WIRELESS);
    if (err == ESP_OK) {
        if (s_boot_fails) ESP_LOGI(TAG, "Coprozessor nach %u Neustart(s) bereit", (unsigned)s_boot_fails);
        s_boot_fails = 0;
        return ESP_OK;
    }
    if (s_boot_fails < SK_BOOT_RETRIES) {
        s_boot_fails++;
        ESP_LOGW(TAG, "Coprozessor startet nicht (%s) – Neustart %u von %d", esp_err_to_name(err),
                 (unsigned)s_boot_fails, SK_BOOT_RETRIES);
        vTaskDelay(pdMS_TO_TICKS(200)); /* Log noch ausgeben */
        esp_restart();
    }
    ESP_LOGE(TAG, "Coprozessor startet auch nach %d Neustarts nicht", SK_BOOT_RETRIES);
    s_boot_fails = 0; /* ein späterer Reset von Hand versucht es wieder */
    return err;
}

esp_err_t sk_wifi_start(const sk_wifi_web_t *web)
{
    s_events = xEventGroupCreate();
    ESP_RETURN_ON_FALSE(s_events, ESP_ERR_NO_MEM, TAG, "Event-Group");
    s_web = *web;
    if (!s_web.hostname) s_web.hostname = "knob";
    if (s_web.online) s_web.online(false); /* bis zur ersten IP: z. B. Lautsprechersuche wartet */
    uint8_t hint[7];
    if (sk_hint_ap_load(hint) && hint[6] >= 1 && hint[6] <= 14) { /* erstes Verbinden ohne Suchlauf */
        memcpy(s_last_bssid, hint, 6);
        s_last_ch = hint[6];
        s_have_last = s_quick = true;
    }

    ESP_RETURN_ON_ERROR(nvs_start(), TAG, "NVS");
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "Netzwerkstapel");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "Ereignisschleife");
    esp_netif_t *netif = esp_netif_create_default_wifi_sta();
    ESP_RETURN_ON_FALSE(netif, ESP_FAIL, TAG, "WLAN-Schnittstelle");
    s_sta_netif = netif;

    ESP_RETURN_ON_ERROR(coprocessor_start(), TAG, "Coprozessor startet nicht");
    /* Hostname „<hostname>-<MAC>“, z. B. soknob-… (Kleinbuchstaben, ohne Doppelpunkte): so heißt das Gerät
     * im Router und lässt sich von anderen unterscheiden. Muss vor dem Start (DHCP) gesetzt sein. */
    const uint8_t *mac = esp_extconn_get_mac();
    if (mac) {
        char host[32];
        snprintf(host, sizeof host, "%.12s-%02x%02x%02x%02x%02x%02x", s_web.hostname, mac[0], mac[1], mac[2],
                 mac[3], mac[4], mac[5]);
        ESP_RETURN_ON_ERROR(esp_netif_set_hostname(netif, host), TAG, "Hostname");
        snprintf(s_id, sizeof s_id, "%02X%02X", mac[4], mac[5]);
        ESP_LOGI(TAG, "Coprozessor bereit, Hostname %s-…%02x%02x", s_web.hostname, mac[4], mac[5]);
    } else {
        uint8_t r[2];
        esp_fill_random(r, sizeof r);
        snprintf(s_id, sizeof s_id, "%02X%02X", r[0], r[1]);
        ESP_LOGW(TAG, "Coprozessor meldet keine MAC – Hostname bleibt Standard");
    }

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init), TAG, "esp_wifi_init");
    /* Zugangsdaten nicht zusätzlich im Flash des Treibers ablegen: Sie liegen in unserem NVS-Bereich
     * und kommen bei jedem Verbinden von dort (sk_net). */
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "Speicherort");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL), TAG, "Ereignisse");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED, on_sta_connected, NULL), TAG,
                        "Ereignisse");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL), TAG, "Ereignisse");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "Modus");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Start");
    /* Im Betrieb kein Funk-Sparmodus: Sonos-Events (eingehende HTTP-Meldungen) kämen sonst verzögert an.
     * Im Standby schaltet sk_wifi_power_save ihn ein. */
    esp_wifi_set_ps(WIFI_PS_NONE);
    s_radio_lock = xSemaphoreCreateMutex();
    /* Erst verbinden, wenn der Treiber läuft (STA_START) */
    xEventGroupWaitBits(s_events, BIT_STA_STARTED, pdFALSE, pdTRUE, pdMS_TO_TICKS(3000));

    const sk_net_config_t cfg = {
        .drv = &DRIVER,
        .http_port = 80,
        .dns_port = 53,
        .font_regular = web ? web->font_regular : NULL,
        .font_regular_len = web ? web->font_regular_len : 0,
        .font_semibold = web ? web->font_semibold : NULL,
        .font_semibold_len = web ? web->font_semibold_len : 0,
    };
    /* Ablauf-Thread und Server (erbt): Stack im internen RAM statt der PSRAM-Vorgabe aus main.c.
     * Der Ablauf schreibt ins NVS (Flash); währenddessen ist der Cache aus und ein Stack im PSRAM
     * nicht erreichbar – das Gerät stürzte ab. */
    esp_pthread_cfg_t prev;
    bool had_prev = esp_pthread_get_cfg(&prev) == ESP_OK;
    esp_pthread_cfg_t pc = esp_pthread_get_default_config();
    pc.stack_size = 8 * 1024;
    pc.stack_alloc_caps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    pc.prio = 5;
    pc.thread_name = "wlan";
    pc.inherit_cfg = true;
    esp_pthread_set_cfg(&pc);
    bool started = sk_net_start(&cfg);
    if (had_prev) esp_pthread_set_cfg(&prev);
    ESP_RETURN_ON_FALSE(started, ESP_FAIL, TAG, "Ablauf-Thread");
    xTaskCreate(roam_task, "wlan_roam", 4096, NULL, 3, NULL); /* interner Stack (ruft den WLAN-Treiber) */
    return ESP_OK;
}

void sk_wifi_power_save(bool on)
{
    s_ps_want = on;
    /* Chip aus oder startet gerade (drv_radio hält die Sperre): nicht warten, drv_radio setzt es danach */
    if (!s_radio_lock || xSemaphoreTake(s_radio_lock, 0) != pdTRUE) return;
    if (!s_radio_off && s_ps_want != s_ps_set) apply_ps();
    xSemaphoreGive(s_radio_lock);
}

bool sk_wifi_wait_connected(uint32_t timeout_ms)
{
    if (!s_events) return false;
    EventBits_t bits = xEventGroupWaitBits(s_events, BIT_CONNECTED, pdFALSE, pdTRUE, pdMS_TO_TICKS(timeout_ms));
    return (bits & BIT_CONNECTED) != 0;
}
