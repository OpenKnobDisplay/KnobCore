/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_powerlog.c – Akkuprotokoll für die Laufzeitmessung (menuconfig SOKNOB_POWERLOG, Entwicklung).
 *
 * Misst alle SK_POWERLOG_EVERY_S Sekunden und sofort bei jedem Wechsel des Betriebsmodus: Ladestand,
 * Akkuspannung, USB, Modus, Helligkeit, WLAN-Signal. Die Werte liegen im PSRAM (Ringpuffer, sk_plog.c)
 * und sammeln sich weiter, wenn das WLAN weg ist. Abruf über WLAN:
 *
 *   GET http://<Gerät>:<Port>/akku.csv          alles, was im Puffer liegt
 *   GET http://<Gerät>:<Port>/akku.csv?ab=N     ab Eintrag N (zum Nachholen)
 *
 * Auswertung am Mac: firmware/tools/akkulog.py. Die Seite enthält keine privaten Daten (keine Raum-
 * oder Netznamen). Ein Thread erledigt Messung und Server (select mit 1 s Takt, wie sk_events.c).
 */
#include "sk_powerlog.h"

#include "sk_plog.h"
#include "sk_power.h"
#include "sk_setup.h"
#include "ui.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#if CONFIG_SOKNOB_POWERLOG

static const char *TAG = "sk_powerlog";

#define SK_POWERLOG_EVERY_S 30
#define SK_POWERLOG_CAP     8192 /* 16 Byte je Eintrag = 128 KB, bei 30 s mindestens ~68 h */
#define REQ_MAX             512
#define IO_MS               3000

static sk_plog_t s_log;
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static int s_listen = -1;

static uint32_t uptime_s(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000);
}

static void take(uint8_t reason, const ui_power_state_t *ps)
{
    sk_power_meas_t m = {0};
    bool ok = sk_power_measure(&m);
    sk_net_status_t ns;
    sk_net_status(&ns);
    time_t now = time(NULL);
    sk_plog_sample_t s = {
        .up_s = uptime_s(),
        .unix_s = now > 1700000000 ? (uint32_t)now : 0, /* vor SNTP steht die Uhr auf 1970 */
        .vbat_mv = ok ? (uint16_t)m.vbat_mv : 0,
        .percent = ok ? (uint8_t)m.bat.percent : 0,
        .mode = (uint8_t)ps->mode,
        .level = (uint8_t)ps->level,
        .flags = (ok && m.bat.present ? SK_PLOG_BATTERY : 0) | (ok && m.bat.usb ? SK_PLOG_USB : 0) |
                 (ok && m.bat.charging ? SK_PLOG_CHARGING : 0) | (ps->playing ? SK_PLOG_PLAYING : 0),
        .rssi = ns.state == SK_NET_CONNECTED ? ns.rssi : 0,
        .reason = reason,
    };
    pthread_mutex_lock(&s_lock);
    sk_plog_add(&s_log, &s);
    pthread_mutex_unlock(&s_lock);
}

static bool send_all(int fd, const char *p, size_t n)
{
    while (n) {
        ssize_t w = send(fd, p, n, 0);
        if (w <= 0) return false;
        p += w;
        n -= (size_t)w;
    }
    return true;
}

static void serve(int fd)
{
    struct timeval tv = {.tv_sec = IO_MS / 1000, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    char req[REQ_MAX];
    size_t have = 0;
    while (have < sizeof req - 1 && !memchr(req, '\n', have)) { /* erste Zeile reicht */
        ssize_t n = recv(fd, req + have, sizeof req - 1 - have, 0);
        if (n <= 0) return;
        have += (size_t)n;
    }
    req[have] = 0;
    char path[128] = "";
    if (sscanf(req, "GET %127s", path) != 1 || strncmp(path, "/akku.csv", 9) != 0) {
        static const char nf[] = "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_all(fd, nf, sizeof nf - 1);
        return;
    }
    static const char head[] =
        "HTTP/1.1 200 OK\r\nContent-Type: text/csv; charset=utf-8\r\nCache-Control: no-store\r\n"
        "Connection: close\r\n\r\n";
    if (!send_all(fd, head, sizeof head - 1)) return;
    char buf[1024];
    pthread_mutex_lock(&s_lock);
    uint32_t count = s_log.count;
    pthread_mutex_unlock(&s_lock);
    /* count: Einträge seit dem Start; kleiner als beim letzten Abruf = Gerät neu gestartet */
    int len = snprintf(buf, sizeof buf, "# soknob-akku v1 takt_s=%d count=%lu\n%s", SK_POWERLOG_EVERY_S,
                       (unsigned long)count, sk_plog_header());
    if (!send_all(fd, buf, (size_t)len)) return;
    uint32_t seq = sk_plog_parse_from(path);
    for (;;) { /* in Blöcken: die Sperre nur kurz halten */
        size_t used = 0;
        pthread_mutex_lock(&s_lock);
        if (seq < sk_plog_oldest(&s_log)) seq = sk_plog_oldest(&s_log);
        while (seq < s_log.count) {
            int n = sk_plog_line(&s_log, seq, buf + used, sizeof buf - used);
            if (n < 0) break;
            used += (size_t)n;
            seq++;
        }
        bool more = seq < s_log.count;
        pthread_mutex_unlock(&s_lock);
        if (used && !send_all(fd, buf, used)) return;
        if (!more) return;
    }
}

static bool listen_start(void)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET,
                            .sin_addr.s_addr = htonl(INADDR_ANY),
                            .sin_port = htons(CONFIG_SOKNOB_POWERLOG_PORT)};
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0 || listen(fd, 2) != 0) {
        close(fd);
        return false;
    }
    s_listen = fd;
    return true;
}

static void *powerlog_main(void *arg)
{
    (void)arg;
    ui_power_state_t ps;
    ui_power_state(&ps);
    take(2, &ps);
    ui_power_mode_t last_mode = ps.mode;
    uint32_t next = uptime_s() + SK_POWERLOG_EVERY_S;
    bool url_logged = false;
    for (;;) {
        /* Server: Socket erst öffnen, wenn das Netz steht (lwIP muss laufen) */
        sk_net_status_t ns;
        sk_net_status(&ns);
        if (s_listen < 0 && ns.state == SK_NET_CONNECTED && !listen_start()) {
            ESP_LOGW(TAG, "Port %d nicht verfügbar", CONFIG_SOKNOB_POWERLOG_PORT);
        }
        if (s_listen >= 0 && ns.state == SK_NET_CONNECTED && !url_logged) {
            ESP_LOGW(TAG, "Akkuprotokoll: http://%d.%d.%d.%d:%d/akku.csv", ns.ip[0], ns.ip[1], ns.ip[2],
                     ns.ip[3], CONFIG_SOKNOB_POWERLOG_PORT);
            url_logged = true;
        }
        if (ns.state != SK_NET_CONNECTED) url_logged = false; /* neue Adresse nach dem Wecken melden */
        if (s_listen >= 0) {
            fd_set rd;
            FD_ZERO(&rd);
            FD_SET(s_listen, &rd);
            struct timeval tv = {.tv_sec = 1, .tv_usec = 0};
            if (select(s_listen + 1, &rd, NULL, NULL, &tv) > 0) {
                int fd = accept(s_listen, NULL, NULL);
                if (fd >= 0) {
                    serve(fd);
                    close(fd);
                }
            }
        } else {
            sleep(1);
        }
        /* Messung: im Takt und bei jedem Moduswechsel */
        ui_power_state(&ps);
        uint32_t now = uptime_s();
        if (ps.mode != last_mode) {
            take(1, &ps);
            last_mode = ps.mode;
            next = now + SK_POWERLOG_EVERY_S;
        } else if ((int32_t)(now - next) >= 0) {
            take(0, &ps);
            next += SK_POWERLOG_EVERY_S;
            if ((int32_t)(now - next) >= 0) next = now + SK_POWERLOG_EVERY_S; /* nach langer Anfrage */
        }
    }
    return NULL;
}

void sk_powerlog_start(void)
{
    sk_plog_sample_t *buf = heap_caps_malloc(SK_POWERLOG_CAP * sizeof *buf, MALLOC_CAP_SPIRAM);
    if (!buf) {
        ESP_LOGE(TAG, "kein Speicher für das Akkuprotokoll");
        return;
    }
    sk_plog_init(&s_log, buf, SK_POWERLOG_CAP);
    pthread_t t;
    if (pthread_create(&t, NULL, powerlog_main, NULL) != 0) {
        ESP_LOGE(TAG, "Thread startet nicht");
        return;
    }
    pthread_detach(t);
    ESP_LOGW(TAG, "Akkuprotokoll an (alle %d s, Port %d)", SK_POWERLOG_EVERY_S, CONFIG_SOKNOB_POWERLOG_PORT);
}

#else

void sk_powerlog_start(void)
{
}

#endif
