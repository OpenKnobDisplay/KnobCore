/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_time.c – Uhrzeit aus dem Internet (siehe sk_time.h).
 *
 * Die Zeitzone ist ein POSIX-TZ-Text, z. B. „CET-1CEST,M3.5.0,M10.5.0/3“ für Mitteleuropa: Normalzeit
 * UTC+1, Sommerzeit vom letzten Sonntag im März bis zum letzten Sonntag im Oktober. Die Umstellung
 * rechnet die C-Bibliothek selbst. SNTP gleicht die Uhr danach regelmäßig (stündlich) nach.
 */
#include "sk_time.h"

#include <stdlib.h>
#include <sys/time.h>
#include <time.h>

#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_sntp.h"

static const char *TAG = "sk_time";
static volatile bool s_valid;

static void synced(struct timeval *tv)
{
    s_valid = true;
    struct tm tm;
    localtime_r(&tv->tv_sec, &tm);
    char buf[32];
    strftime(buf, sizeof buf, "%d.%m.%Y %H:%M:%S", &tm);
    ESP_LOGI(TAG, "Uhr gestellt: %s", buf);
}

esp_err_t sk_time_start(void)
{
    setenv("TZ", CONFIG_SOKNOB_TIMEZONE, 1);
    tzset();
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_SOKNOB_NTP_SERVER);
    cfg.start = true;
    cfg.sync_cb = synced;
    esp_err_t err = esp_netif_sntp_init(&cfg);
    if (err == ESP_OK) ESP_LOGI(TAG, "Zeitabgleich gestartet (%s, Zeitzone %s)", CONFIG_SOKNOB_NTP_SERVER,
                                 CONFIG_SOKNOB_TIMEZONE);
    return err;
}

bool sk_time_valid(void)
{
    return s_valid;
}
