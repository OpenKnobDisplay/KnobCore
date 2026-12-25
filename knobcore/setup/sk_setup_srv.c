/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_setup_srv.c – HTTP- und DNS-Server der Einrichtungsseite (nur solange der Hotspot offen ist).
 *
 * Ein Thread bedient beide Sockets nacheinander (select, wie sk_events.c): Mehr braucht ein einzelnes
 * Handy nicht. Adressen:
 *   GET  /                 die Seite (web/setup.html, eingebettet)
 *   GET  /inter-*.ttf      Schrift wie am Gerät (falls übergeben)
 *   GET  /api/status       Zustand als JSON (ohne Passwörter)
 *   GET  /api/scan         bisher gefundene Netze als JSON, „busy“: Suche läuft noch
 *   POST /api/rescan       neue Suche anstoßen
 *   POST /api/connect      Formular ssid=…&pass=… → ausprobieren
 *   alles andere           Umleitung auf die Seite (so erkennen Handys das Captive Portal)
 * DNS: jede Frage nach einem Namen bekommt die eigene Adresse (sk_dns_answer).
 *
 * Datenschutz: Anfragen werden nicht geloggt; Puffer, die ein Passwort enthalten können, werden nach
 * Gebrauch überschrieben.
 */
#include "sk_setup.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define HEAD_MAX 2048
#define BODY_MAX 1024 /* Formular: SSID und Passwort, auch ganz prozentkodiert */
#define HEAD_MS  1000 /* Kopf: kurz, Browser öffnen leere Vorrat-Verbindungen, die sonst alles aufhalten */
#define IO_MS    4000 /* Inhalt und Senden */

static volatile bool s_running;
static pthread_t s_thread;
static int s_http = -1, s_dns = -1;
static sk_net_config_t s_cfg;
static uint8_t s_ip[4];

/* ------------------------------------------------------------------ Antworten */

static void send_all(int fd, const void *data, size_t len)
{
#ifdef MSG_NOSIGNAL
    const int fl = MSG_NOSIGNAL; /* Browser bricht ab: sonst beendet SIGPIPE das Programm (PC) */
#else
    const int fl = 0;
#endif
    const char *p = data;
    while (len) {
        ssize_t n = send(fd, p, len, fl);
        if (n <= 0) return;
        p += n;
        len -= (size_t)n;
    }
}

static void reply(int fd, const char *status, const char *type, const char *extra, const void *body, size_t len)
{
    char head[320];
    int n = snprintf(head, sizeof head,
                     "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n%sConnection: close\r\n\r\n", status,
                     type, (unsigned)len, extra ? extra : "Cache-Control: no-store\r\n");
    if (n <= 0 || n >= (int)sizeof head) return;
    send_all(fd, head, (size_t)n);
    if (len) send_all(fd, body, len);
}

static void reply_json(int fd, const char *status, const char *json)
{
    reply(fd, status, "application/json; charset=utf-8", NULL, json, strlen(json));
}

static void redirect(int fd)
{
    char extra[96];
    if (s_cfg.http_port == 80) {
        snprintf(extra, sizeof extra, "Location: http://%u.%u.%u.%u/\r\nCache-Control: no-store\r\n", s_ip[0],
                 s_ip[1], s_ip[2], s_ip[3]);
    } else {
        snprintf(extra, sizeof extra, "Location: /\r\nCache-Control: no-store\r\n");
    }
    reply(fd, "302 Found", "text/plain", extra, NULL, 0);
}

/* ------------------------------------------------------------------ Adressen */

static void api_status(int fd)
{
    sk_net_status_t st;
    sk_net_status(&st);
    char ssid[3 * SK_SSID_MAX + 8], dev[3 * SK_SSID_MAX + 8], extra[64] = "", json[460];
    sk_json_str(ssid, sizeof ssid, st.ssid);
    sk_json_str(dev, sizeof dev, st.ap_ssid);
    if (st.ip[0]) { /* verbunden: Adresse im Heimnetz und Signalstärke für die Erfolgsanzeige */
        snprintf(extra, sizeof extra, ",\"ip\":\"%u.%u.%u.%u\",\"rssi\":%d", st.ip[0], st.ip[1], st.ip[2], st.ip[3],
                 st.rssi);
    }
    snprintf(json, sizeof json, "{\"state\":\"%s\",\"error\":\"%s\",\"ssid\":%s,\"saved\":%s,\"device\":%s%s}",
             sk_net_state_name(st.state), sk_net_err_name(st.error), ssid, st.has_saved ? "true" : "false", dev,
             extra);
    sk_wipe(&st, sizeof st); /* enthält das Hotspot-Passwort */
    reply_json(fd, "200 OK", json);
}

static void api_scan(int fd)
{
    sk_scan_entry_t *e = calloc(SK_SCAN_MAX, sizeof *e);
    const size_t cap = SK_SCAN_MAX * (3 * SK_SSID_MAX + 48) + 32;
    char *json = malloc(cap);
    if (!e || !json) {
        free(e);
        free(json);
        reply_json(fd, "503 Service Unavailable", "{\"busy\":true,\"nets\":[]}");
        return;
    }
    bool busy;
    int n = sk_net_scan(e, SK_SCAN_MAX, &busy);
    /* gleiche Namen (mehrere Router eines Netzes) nur einmal, mit dem stärksten Signal */
    for (int i = 0; i < n; i++) {
        for (int k = i + 1; k < n; k++) {
            if (e[i].ssid[0] && !strcmp(e[i].ssid, e[k].ssid)) {
                if (e[k].rssi > e[i].rssi) e[i] = e[k];
                e[k].ssid[0] = 0;
            }
        }
    }
    /* nach Signalstärke sortieren (wenige Einträge: einfaches Einfügen) */
    for (int i = 1; i < n; i++) {
        sk_scan_entry_t t = e[i];
        int k = i - 1;
        while (k >= 0 && e[k].rssi < t.rssi) {
            e[k + 1] = e[k];
            k--;
        }
        e[k + 1] = t;
    }
    size_t o = (size_t)snprintf(json, cap, "{\"busy\":%s,\"nets\":[", busy ? "true" : "false");
    const size_t first = o;
    for (int i = 0; i < n; i++) {
        if (!e[i].ssid[0]) continue; /* versteckte Netze: „Anderes Netzwerk“ auf der Seite */
        char name[3 * SK_SSID_MAX + 8];
        sk_json_str(name, sizeof name, e[i].ssid);
        o += (size_t)snprintf(json + o, cap - o - 3, "%s{\"ssid\":%s,\"rssi\":%d,\"lock\":%s}", o > first ? "," : "",
                              name, e[i].rssi, e[i].secure ? "true" : "false");
    }
    json[o++] = ']';
    json[o++] = '}';
    json[o] = 0;
    reply_json(fd, "200 OK", json);
    free(e);
    free(json);
}

static void api_connect(int fd, const char *body, size_t len)
{
    sk_wifi_creds_t c;
    memset(&c, 0, sizeof c);
    int sl = sk_form_field(body, len, "ssid", c.ssid, sizeof c.ssid);
    int pl = sk_form_field(body, len, "pass", c.pass, sizeof c.pass);
    char json[64];
    sk_cred_err_t err = sl == -2 ? SK_CRED_SSID_LONG : pl == -2 ? SK_CRED_PASS_LONG : sk_creds_check(c.ssid, c.pass);
    if (err != SK_CRED_OK) {
        snprintf(json, sizeof json, "{\"ok\":false,\"error\":\"%s\"}", sk_cred_code(err));
        reply_json(fd, "400 Bad Request", json);
    } else if (!sk_net_submit(&c)) {
        reply_json(fd, "409 Conflict", "{\"ok\":false,\"error\":\"busy\"}");
    } else {
        reply_json(fd, "202 Accepted", "{\"ok\":true}");
    }
    sk_wipe(&c, sizeof c);
}

/* ------------------------------------------------------------------ Verbindungen */

static void serve(int fd)
{
    struct timeval tv = {.tv_sec = IO_MS / 1000, .tv_usec = (IO_MS % 1000) * 1000};
    struct timeval th = {.tv_sec = HEAD_MS / 1000, .tv_usec = (HEAD_MS % 1000) * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &th, sizeof th);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#ifdef SO_NOSIGPIPE
    int one = 1; /* macOS kennt MSG_NOSIGNAL nicht */
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    const size_t cap = HEAD_MAX + BODY_MAX;
    char *buf = malloc(cap + 1);
    if (!buf) return;
    size_t len = 0;
    sk_http_req_t req;
    int r = 0;
    while (len < HEAD_MAX) {
        ssize_t n = recv(fd, buf + len, HEAD_MAX - len, 0);
        if (n <= 0) break;
        len += (size_t)n;
        buf[len] = 0;
        if ((r = sk_http_parse(buf, len, &req)) != 0) break;
    }
    if (r != 1) {
        if (len) reply(fd, "400 Bad Request", "text/plain", NULL, NULL, 0);
        goto done;
    }
    if (!strcmp(req.method, "POST") && !strcmp(req.path, "/api/connect")) {
        if (req.content_length > BODY_MAX) {
            reply_json(fd, "413 Payload Too Large", "{\"ok\":false,\"error\":\"too_long\"}");
            goto done;
        }
        /* Inhalt vollständig lesen: Teile kamen evtl. schon mit dem Kopf */
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        while (len < req.head_len + req.content_length) {
            ssize_t n = recv(fd, buf + len, req.head_len + req.content_length - len, 0);
            if (n <= 0) break;
            len += (size_t)n;
        }
        size_t body_len = len - req.head_len;
        if (body_len > req.content_length) body_len = req.content_length;
        api_connect(fd, buf + req.head_len, body_len);
    } else if (!strcmp(req.method, "POST") && !strcmp(req.path, "/api/rescan")) {
        sk_net_rescan();
        reply_json(fd, "202 Accepted", "{\"ok\":true}");
    } else if (strcmp(req.method, "GET") != 0) {
        reply(fd, "405 Method Not Allowed", "text/plain", NULL, NULL, 0);
    } else if (!strcmp(req.path, "/") || !strcmp(req.path, "/index.html")) {
        reply(fd, "200 OK", "text/html; charset=utf-8", NULL, sk_setup_page, sk_setup_page_len);
    } else if (!strcmp(req.path, "/api/status")) {
        api_status(fd);
    } else if (!strcmp(req.path, "/api/scan")) {
        api_scan(fd);
    } else if (!strcmp(req.path, "/inter-regular.ttf") && s_cfg.font_regular) {
        reply(fd, "200 OK", "font/ttf", "Cache-Control: max-age=86400\r\n", s_cfg.font_regular,
              s_cfg.font_regular_len);
    } else if (!strcmp(req.path, "/inter-semibold.ttf") && s_cfg.font_semibold) {
        reply(fd, "200 OK", "font/ttf", "Cache-Control: max-age=86400\r\n", s_cfg.font_semibold,
              s_cfg.font_semibold_len);
    } else {
        redirect(fd); /* Captive-Portal-Prüfungen (sk_is_captive_probe) und alle anderen Adressen */
    }
done:
    sk_wipe(buf, len); /* kann ein Passwort enthalten */
    free(buf);
}

/* Auf dem Gerät lauscht der Server auf allen Adressen: Direkt nach dem Öffnen des Hotspots ist dessen
 * Adresse in lwIP oft noch nicht nutzbar, bind() darauf schlug fehl. Damit niemand aus dem Heimnetz das
 * WLAN umstellt, wird jede Verbindung geprüft: angenommen nur, was an die Hotspot-Adresse ging (HTTP)
 * bzw. aus dem Hotspot-Netz kommt (DNS, /24). */
static bool to_hotspot(int fd)
{
    if (s_cfg.local_only) return true;
    struct sockaddr_in me;
    socklen_t ml = sizeof me;
    return getsockname(fd, (struct sockaddr *)&me, &ml) == 0 && memcmp(&me.sin_addr.s_addr, s_ip, 4) == 0;
}

static bool from_hotspot(const struct sockaddr_in *from)
{
    if (s_cfg.local_only) return true;
    return memcmp(&from->sin_addr.s_addr, s_ip, 3) == 0;
}

static void dns_once(void)
{
    uint8_t q[512], a[600];
    struct sockaddr_in from;
    socklen_t fl = sizeof from;
    ssize_t n = recvfrom(s_dns, q, sizeof q, 0, (struct sockaddr *)&from, &fl);
    if (n <= 0 || !from_hotspot(&from)) return;
    size_t al = sk_dns_answer(q, (size_t)n, s_ip, a, sizeof a);
    if (al) sendto(s_dns, a, al, 0, (struct sockaddr *)&from, fl);
}

static void *server_main(void *arg)
{
    (void)arg;
    while (s_running) {
        fd_set rd;
        FD_ZERO(&rd);
        FD_SET(s_http, &rd);
        int maxfd = s_http;
        if (s_dns >= 0) {
            FD_SET(s_dns, &rd);
            if (s_dns > maxfd) maxfd = s_dns;
        }
        struct timeval tv = {.tv_sec = 0, .tv_usec = 200 * 1000};
        if (select(maxfd + 1, &rd, NULL, NULL, &tv) <= 0) continue;
        if (s_dns >= 0 && FD_ISSET(s_dns, &rd)) dns_once();
        if (FD_ISSET(s_http, &rd)) {
            int fd = accept(s_http, NULL, NULL);
            if (fd >= 0) {
                if (to_hotspot(fd)) serve(fd);
                close(fd);
            }
        }
    }
    return NULL;
}

/* Im Simulator nur auf dem eigenen Rechner lauschen, auf dem Gerät auf allen Adressen (Prüfung je
 * Verbindung, siehe to_hotspot). Bei Fehlern meldet es den Schritt samt errno. */
static int open_socket(int type, uint16_t port)
{
    int fd = socket(AF_INET, type, 0);
    if (fd < 0) {
        printf("[wlan] Port %u: socket() fehlgeschlagen (errno %d)\n", port, errno);
        return -1;
    }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
    a.sin_addr.s_addr = htonl(s_cfg.local_only ? INADDR_LOOPBACK : INADDR_ANY);
    const char *step = NULL;
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0) step = "bind";
    else if (type == SOCK_STREAM && listen(fd, 4) != 0) step = "listen";
    if (step) {
        printf("[wlan] Port %u: %s() fehlgeschlagen (errno %d)\n", port, step, errno);
        close(fd);
        return -1;
    }
    return fd;
}

bool sk_setup_srv_start(const sk_net_config_t *cfg, const uint8_t ip[4])
{
    if (s_running) return true;
    s_cfg = *cfg;
    memcpy(s_ip, ip, 4);
    s_http = open_socket(SOCK_STREAM, cfg->http_port);
    if (s_http < 0) {
        printf("[wlan] Einrichtungsseite: Port %u nicht verfügbar\n", cfg->http_port);
        return false;
    }
    s_dns = cfg->dns_port ? open_socket(SOCK_DGRAM, cfg->dns_port) : -1;
    if (cfg->dns_port && s_dns < 0) printf("[wlan] DNS: Port %u nicht verfügbar\n", cfg->dns_port);
    s_running = true;
    if (pthread_create(&s_thread, NULL, server_main, NULL) != 0) {
        s_running = false;
        close(s_http);
        if (s_dns >= 0) close(s_dns);
        s_http = s_dns = -1;
        return false;
    }
    printf("[wlan] Einrichtungsseite auf Port %u%s\n", cfg->http_port, s_dns >= 0 ? " (mit DNS)" : "");
    return true;
}

void sk_setup_srv_stop(void)
{
    if (!s_running) return;
    s_running = false;
    pthread_join(s_thread, NULL);
    close(s_http);
    if (s_dns >= 0) close(s_dns);
    s_http = s_dns = -1;
}
