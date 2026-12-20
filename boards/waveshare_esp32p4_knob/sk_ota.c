/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_ota.c – Update über WLAN (siehe sk_ota.h).
 *
 * Suchen: <Adresse>/ota.json laden (klein, legt firmware/tools/release.sh in jedes Release) und die Version
 * mit der laufenden vergleichen (sk_update_newer).
 * Installieren: <Adresse>/<file> mit esp_https_ota in den freien App-Bereich schreiben (ota_0/ota_1,
 * partitions.csv), prüfen, umschalten, neu starten. Das neue Programm gilt erst als gut, wenn es sauber
 * hochkommt (mark_app_valid in main.c); sonst kehrt der Bootloader zum alten zurück (Rollback).
 *
 * Sicherheit: Nur HTTPS mit Zertifikatsprüfung (esp_crt_bundle). esp_https_ota prüft Chip, Bildkopf und die
 * angehängte SHA-256-Prüfsumme des Programms; zusätzlich muss der Projektname „soknob“ und die Version mit
 * ota.json übereinstimmen.
 *
 * Der Task hat seinen Stack im internen RAM: Flash schreiben aus Tasks mit PSRAM-Stack führt zum Absturz
 * (siehe sk_flash_call in sk_settings.h). Gelöscht wird Sektor für Sektor beim Schreiben, nicht der ganze
 * Bereich vorab: Das hält die Sperren kurz, in denen der Flash nicht lesbar ist.
 */
#include "sk_ota.h"

#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "sdkconfig.h"
#include "sk_board.h"
#include "sk_update.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "ota";

#define MANIFEST_MAX   1024
#define URL_MAX        256
#define TIMEOUT_MS     15000
/* GitHub leitet Downloads auf eine lange, signierte Adresse um (über 700 Zeichen): Puffer für Kopfzeilen
 * und die Anfragezeile entsprechend groß, sonst „Out of buffer“ */
#define HTTP_BUF_RX    4096
#define HTTP_BUF_TX    2048
#define TASK_STACK     8192
#define TASK_PRIO      3

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static ui_ota_t s_st = {.state = UI_OTA_IDLE};
static char s_user_agent[96]; /* Kennung der Anfragen (sk_ota_set_user_agent) */
static sk_update_info_t s_found; /* zuletzt gefundene Version (UI_OTA_AVAILABLE) */
static bool s_running;           /* ein Task arbeitet */

static void set_state(ui_ota_state_t st, int percent)
{
    pthread_mutex_lock(&s_lock);
    s_st.state = st;
    s_st.percent = percent;
    pthread_mutex_unlock(&s_lock);
}

static bool url_configured(void)
{
    return CONFIG_SOKNOB_OTA_URL[0] != 0;
}

/* Adresse einer Datei neben ota.json; die Basis endet mit „/“ (fehlt es, wird es ergänzt) */
static void file_url(char *out, size_t cap, const char *file)
{
    const char *base = CONFIG_SOKNOB_OTA_URL;
    size_t n = strlen(base);
    snprintf(out, cap, "%s%s%s", base, n && base[n - 1] == '/' ? "" : "/", file);
}

static void http_config(esp_http_client_config_t *cfg, const char *url)
{
    memset(cfg, 0, sizeof *cfg);
    cfg->url = url;
    cfg->timeout_ms = TIMEOUT_MS;
    cfg->crt_bundle_attach = esp_crt_bundle_attach;
    cfg->buffer_size = HTTP_BUF_RX;
    cfg->buffer_size_tx = HTTP_BUF_TX;
    cfg->max_redirection_count = 5;
    cfg->keep_alive_enable = true;
    cfg->user_agent = s_user_agent[0] ? s_user_agent : NULL;
}

/* ------------------------------------------------------------------ Suchen */

static bool fetch_manifest(sk_update_info_t *out)
{
    char url[URL_MAX];
    file_url(url, sizeof url, "ota.json");
    esp_http_client_config_t cfg;
    http_config(&cfg, url);
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return false;
    char *buf = calloc(1, MANIFEST_MAX + 1);
    bool ok = false;
    /* open/fetch_headers folgen Umleitungen nicht von selbst: so lange wiederholen, bis keine mehr kommt */
    for (int hop = 0; buf && hop < 6; hop++) {
        if (esp_http_client_open(c, 0) != ESP_OK) break;
        esp_http_client_fetch_headers(c);
        int status = esp_http_client_get_status_code(c);
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            esp_http_client_set_redirection(c);
            esp_http_client_close(c);
            continue;
        }
        if (status != 200) {
            ESP_LOGW(TAG, "ota.json: HTTP %d", status);
            break;
        }
        int len = 0, r;
        while (len < MANIFEST_MAX && (r = esp_http_client_read(c, buf + len, MANIFEST_MAX - len)) > 0) len += r;
        ok = sk_update_parse(buf, (size_t)len, out);
        if (!ok) ESP_LOGW(TAG, "ota.json unbrauchbar");
        break;
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    free(buf);
    return ok;
}

static void do_check(void)
{
    set_state(UI_OTA_CHECKING, 0);
    sk_update_info_t u;
    if (!fetch_manifest(&u)) {
        set_state(UI_OTA_ERROR, 0);
        return;
    }
    const char *mine = esp_app_get_description()->version;
    bool newer = sk_update_newer(u.version, mine);
    ESP_LOGW(TAG, "Release %s, läuft %s%s", u.version, mine, newer ? " → Update verfügbar" : "");
    pthread_mutex_lock(&s_lock);
    s_found = u;
    snprintf(s_st.version, sizeof s_st.version, "%s", u.version);
    s_st.state = newer ? UI_OTA_AVAILABLE : UI_OTA_CURRENT;
    pthread_mutex_unlock(&s_lock);
}

/* ------------------------------------------------------------------ Installieren */

/* Neustart im LVGL-Task: vorher die Einstellungen sichern */
static void restart_cb(void *arg)
{
    (void)arg;
    ui_save_settings_now();
    esp_restart();
}

static void do_install(void)
{
    /* Vor dem Laden frisch nachsehen: Die Datei kommt immer vom neuesten Release („latest“). Ist seit der
     * Suche eine neuere Version erschienen, wird diese installiert (sonst passte die Version im Kopf der
     * Datei nicht zur gefundenen, und das Update bräche ab). */
    sk_update_info_t u;
    if (fetch_manifest(&u) && sk_update_newer(u.version, esp_app_get_description()->version)) {
        pthread_mutex_lock(&s_lock);
        s_found = u;
        snprintf(s_st.version, sizeof s_st.version, "%s", u.version);
        pthread_mutex_unlock(&s_lock);
    } else {
        pthread_mutex_lock(&s_lock);
        u = s_found; /* Netz kurz weg: mit dem Stand der Suche versuchen */
        pthread_mutex_unlock(&s_lock);
    }
    char url[URL_MAX];
    file_url(url, sizeof url, u.file);
    set_state(UI_OTA_LOADING, 0);
    ESP_LOGW(TAG, "Update auf %s: %s", u.version, url);

    esp_http_client_config_t http;
    http_config(&http, url);
    esp_https_ota_config_t cfg = {.http_config = &http};
    esp_https_ota_handle_t h = NULL;
    esp_err_t err = esp_https_ota_begin(&cfg, &h);
    if (err != ESP_OK) goto fail;

    /* Kopf des neuen Programms prüfen, bevor viel geschrieben wird */
    esp_app_desc_t desc;
    err = esp_https_ota_get_img_desc(h, &desc);
    if (err == ESP_OK && (strcmp(desc.project_name, esp_app_get_description()->project_name) ||
                          strcmp(desc.version, u.version))) {
        ESP_LOGE(TAG, "Falsches Programm: %s %s", desc.project_name, desc.version);
        err = ESP_ERR_INVALID_VERSION;
    }
    if (err != ESP_OK) {
        esp_https_ota_abort(h);
        goto fail;
    }

    int size = esp_https_ota_get_image_size(h);
    while ((err = esp_https_ota_perform(h)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        int done = esp_https_ota_get_image_len_read(h);
        if (size > 0) set_state(UI_OTA_LOADING, (int)((int64_t)done * 100 / size));
    }
    if (err != ESP_OK || !esp_https_ota_is_complete_data_received(h)) {
        esp_https_ota_abort(h);
        if (err == ESP_OK) err = ESP_FAIL;
        goto fail;
    }
    err = esp_https_ota_finish(h); /* prüft die Prüfsumme und schaltet um */
    if (err != ESP_OK) goto fail;

    ESP_LOGW(TAG, "Update geschrieben, Neustart");
    set_state(UI_OTA_RESTART, 100);
    vTaskDelay(pdMS_TO_TICKS(1500)); /* „Neustart …“ kurz zeigen */
    if (sk_board_lock(-1)) {
        lv_async_call(restart_cb, NULL);
        sk_board_unlock();
    } else {
        esp_restart();
    }
    return;
fail:
    ESP_LOGE(TAG, "Update fehlgeschlagen: %s", esp_err_to_name(err));
    set_state(UI_OTA_ERROR, 0);
}

/* ------------------------------------------------------------------ Task */

static void task(void *arg)
{
    bool install = arg != NULL;
    if (install) do_install();
    else do_check();
    pthread_mutex_lock(&s_lock);
    s_running = false;
    pthread_mutex_unlock(&s_lock);
    vTaskDelete(NULL);
}

void sk_ota_start(bool install)
{
    if (!url_configured()) return;
    pthread_mutex_lock(&s_lock);
    bool go = !s_running && (!install || s_st.state == UI_OTA_AVAILABLE);
    if (go) s_running = true;
    pthread_mutex_unlock(&s_lock);
    if (!go) return;
    /* xTaskCreate legt den Stack im internen RAM an (nötig fürs Schreiben in den Flash) */
    if (xTaskCreate(task, "ota", TASK_STACK, install ? (void *)1 : NULL, TASK_PRIO, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Task startet nicht");
        pthread_mutex_lock(&s_lock);
        s_running = false;
        s_st.state = UI_OTA_ERROR;
        pthread_mutex_unlock(&s_lock);
    }
}

void sk_ota_status(ui_ota_t *out)
{
    pthread_mutex_lock(&s_lock);
    *out = s_st;
    pthread_mutex_unlock(&s_lock);
    if (!url_configured()) out->state = UI_OTA_OFF;
}

void sk_ota_set_user_agent(const char *ua)
{
    snprintf(s_user_agent, sizeof s_user_agent, "%s", ua ? ua : "");
}

bool sk_ota_busy(void)
{
    pthread_mutex_lock(&s_lock);
    bool busy = s_running;
    pthread_mutex_unlock(&s_lock);
    return busy;
}
