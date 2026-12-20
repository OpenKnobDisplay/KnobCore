/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_settings.c – Einstellungen der Oberfläche im NVS (eigene Partition „sk_cfg“, partitions.csv).
 *
 * Die Oberfläche liefert alle Einstellungen als einen Text (`key=value`, ui_settings.c, wie die Datei
 * im Simulator); hier wird er als ein Blob gespeichert. Die Oberfläche schreibt gebündelt erst kurz
 * nach der letzten Änderung, also selten. NVS verteilt die Schreibzugriffe selbst über den Bereich
 * (Verschleiß) und schreibt einen neuen Wert vollständig, bevor es den alten verwirft – ein
 * Stromausfall mittendrin lässt den alten Stand stehen.
 *
 * Im selben Bereich, Namensraum „smapi“, liegen die Spotify-Anmeldungen (smapi_tokens.json im
 * Emulator): je Dienst und Haushalt Token und privater Schlüssel. NVS-Schlüssel sind höchstens 15
 * Zeichen lang, deshalb steht statt des langen Namens („9#Sonos_…“) eine Prüfsumme darüber.
 */
#include "sk_settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_memory_utils.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "sk_settings";

#define PART "sk_cfg"
#define NS   "ui"
#define KEY  "settings"

static bool s_ready;

/* ------------------------------------------------------------------ Flash-Schreiben sicher aufrufen */

/* Beim Schreiben in den Flash ist der Cache aus; der Stack des aufrufenden Tasks darf dann nicht im PSRAM
 * liegen (sonst assert in spi_flash_disable_interrupts_caches_and_other_cpu). Sonos-, Cover- und
 * Wächter-Thread haben PSRAM-Stacks (main.c). Von dort läuft der Aufruf in einem kurzen Hilfstask mit
 * Stack im internen RAM; der Aufrufer wartet, bis er fertig ist. */
typedef struct {
    void (*fn)(void *);
    void *arg;
    SemaphoreHandle_t done;
} flash_job_t;

static void flash_task(void *p)
{
    flash_job_t *j = p;
    j->fn(j->arg);
    xSemaphoreGive(j->done);
    vTaskDelete(NULL);
}

void sk_flash_call(void (*fn)(void *), void *arg)
{
    if (esp_task_stack_is_sane_cache_disabled()) {
        fn(arg);
        return;
    }
    flash_job_t j = {fn, arg, xSemaphoreCreateBinary()};
    /* xTaskCreate legt den Stack im internen RAM an */
    if (j.done && xTaskCreate(flash_task, "sk_flash", 4096, &j, uxTaskPriorityGet(NULL), NULL) == pdPASS) {
        xSemaphoreTake(j.done, portMAX_DELAY);
    } else {
        ESP_LOGE(TAG, "Flash-Hilfstask startet nicht – nicht geschrieben");
    }
    if (j.done) vSemaphoreDelete(j.done);
}

static bool start(void)
{
    if (s_ready) return true;
    esp_err_t err = nvs_flash_init_partition(PART);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "Einstellungsbereich unbrauchbar, wird neu angelegt");
        if (nvs_flash_erase_partition(PART) == ESP_OK) err = nvs_flash_init_partition(PART);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Einstellungsbereich nicht verfügbar (%s)", esp_err_to_name(err));
        return false;
    }
    s_ready = true;
    return true;
}

char *sk_settings_read(void)
{
    nvs_handle_t h;
    if (!start() || nvs_open_from_partition(PART, NS, NVS_READONLY, &h) != ESP_OK) return NULL;
    size_t len = 0;
    char *text = NULL;
    if (nvs_get_blob(h, KEY, NULL, &len) == ESP_OK && (text = malloc(len + 1)) != NULL) {
        if (nvs_get_blob(h, KEY, text, &len) == ESP_OK) {
            text[len] = 0;
            ESP_LOGI(TAG, "Einstellungen geladen (%u Bytes)", (unsigned)len);
        } else {
            free(text);
            text = NULL;
        }
    }
    nvs_close(h);
    return text;
}

typedef struct {
    const char *text;
    size_t len;
} write_args_t;

static void settings_write(void *p);

void sk_settings_write(const char *text, size_t len)
{
    write_args_t a = {text, len};
    sk_flash_call(settings_write, &a);
}

static void settings_write(void *p)
{
    const char *text = ((write_args_t *)p)->text;
    size_t len = ((write_args_t *)p)->len;
    nvs_handle_t h;
    if (!start() || nvs_open_from_partition(PART, NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "Einstellungen nicht gespeichert");
        return;
    }
    esp_err_t err = nvs_set_blob(h, KEY, text, len);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) ESP_LOGE(TAG, "Einstellungen nicht gespeichert (%s)", esp_err_to_name(err));
    else ESP_LOGI(TAG, "Einstellungen gespeichert (%u Bytes)", (unsigned)len);
}

/* ------------------------------------------------------------------ Spotify-Anmeldung */

#define NS_TOK "smapi"

/* NVS-Schlüssel aus dem langen Namen: Buchstabe + FNV-1a-Prüfsumme (9 Zeichen) */
static void tok_keys(const char *key, char tk[12], char pk[12])
{
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)key; *p; p++) h = (h ^ *p) * 16777619u;
    snprintf(tk, 12, "t%08lx", (unsigned long)h);
    snprintf(pk, 12, "p%08lx", (unsigned long)h);
}

bool sk_tokens_load(const char *key, char *token, size_t token_len, char *pkey, size_t pkey_len)
{
    nvs_handle_t h;
    if (!start() || nvs_open_from_partition(PART, NS_TOK, NVS_READONLY, &h) != ESP_OK) return false;
    char tk[12], pk[12];
    tok_keys(key, tk, pk);
    size_t tl = token_len, pl = pkey_len;
    bool ok = nvs_get_str(h, tk, token, &tl) == ESP_OK && token[0];
    if (ok && nvs_get_str(h, pk, pkey, &pl) != ESP_OK) pkey[0] = 0;
    nvs_close(h);
    if (ok) ESP_LOGI(TAG, "Spotify-Anmeldung geladen");
    return ok;
}

typedef struct {
    const char *key, *token, *pkey;
} token_args_t;

static void tokens_save(void *p);

void sk_tokens_save(const char *key, const char *token, const char *pkey)
{
    token_args_t a = {key, token, pkey};
    sk_flash_call(tokens_save, &a); /* auch aus dem Sonos-Task (PSRAM-Stack), wenn Spotify erneuert */
}

static void tokens_save(void *p)
{
    const char *key = ((token_args_t *)p)->key, *token = ((token_args_t *)p)->token, *pkey = ((token_args_t *)p)->pkey;
    nvs_handle_t h;
    if (!start() || nvs_open_from_partition(PART, NS_TOK, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "Spotify-Anmeldung nicht gespeichert");
        return;
    }
    char tk[12], pk[12];
    tok_keys(key, tk, pk);
    esp_err_t err;
    if (token && token[0]) {
        err = nvs_set_str(h, tk, token);
        if (err == ESP_OK) err = nvs_set_str(h, pk, pkey ? pkey : "");
    } else { /* abgemeldet: Einträge entfernen */
        err = nvs_erase_key(h, tk);
        if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        if (err == ESP_OK && nvs_erase_key(h, pk) == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
    }
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) ESP_LOGE(TAG, "Spotify-Anmeldung nicht gespeichert (%s)", esp_err_to_name(err));
    else ESP_LOGI(TAG, "Spotify-Anmeldung gespeichert");
}

/* ------------------------------------------------------------------ Hinweise für den schnellen Start */

#define NS_HINT "hint"

bool sk_hint_ap_load(uint8_t ap[7])
{
    nvs_handle_t h;
    if (!start() || nvs_open_from_partition(PART, NS_HINT, NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = 7;
    bool ok = nvs_get_blob(h, "ap", ap, &len) == ESP_OK && len == 7;
    nvs_close(h);
    return ok;
}

bool sk_hint_speaker_load(char *ip, size_t len)
{
    nvs_handle_t h;
    if (!start() || nvs_open_from_partition(PART, NS_HINT, NVS_READONLY, &h) != ESP_OK) return false;
    size_t l = len;
    bool ok = nvs_get_str(h, "spk", ip, &l) == ESP_OK && ip[0];
    nvs_close(h);
    return ok;
}

typedef struct {
    const char *key;
    const void *data;
    size_t len; /* 0 = Text */
} hint_args_t;

static void hint_save(void *p)
{
    const hint_args_t *a = p;
    nvs_handle_t h;
    if (!start() || nvs_open_from_partition(PART, NS_HINT, NVS_READWRITE, &h) != ESP_OK) return;
    esp_err_t err = a->len ? nvs_set_blob(h, a->key, a->data, a->len) : nvs_set_str(h, a->key, a->data);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    if (err != ESP_OK) ESP_LOGW(TAG, "Starthinweis %s nicht gespeichert (%s)", a->key, esp_err_to_name(err));
}

void sk_hint_ap_save(const uint8_t ap[7])
{
    uint8_t old[7];
    if (sk_hint_ap_load(old) && !memcmp(old, ap, 7)) return;
    hint_args_t a = {"ap", ap, 7};
    sk_flash_call(hint_save, &a);
}

void sk_hint_speaker_save(const char *ip)
{
    char old[16];
    if (!ip || !ip[0] || (sk_hint_speaker_load(old, sizeof old) && !strcmp(old, ip))) return;
    hint_args_t a = {"spk", ip, 0};
    sk_flash_call(hint_save, &a);
}

/* ------------------------------------------------------------------ Werkseinstellungen */

static void erase_all(void *p);

void sk_settings_erase_all(void)
{
    sk_flash_call(erase_all, NULL);
}

static void erase_all(void *p)
{
    (void)p;
    /* Auf Flash-Ebene; gleich danach folgt der Neustart (main.c) */
    esp_err_t err = nvs_flash_erase_partition(PART);
    if (err != ESP_OK) ESP_LOGE(TAG, "Einstellungen nicht gelöscht (%s)", esp_err_to_name(err));
}
