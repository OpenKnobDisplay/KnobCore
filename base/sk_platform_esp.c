/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_platform_esp.c – Plattformschicht für ESP-IDF (ESP32-P4).
 *
 * Gegenstück zu sk_platform_posix.c. Wird erst mit dem ESP-IDF-Projekt (firmware/main) gebaut
 * und auf der Hardware geprüft.
 */
#ifdef ESP_PLATFORM

#include "sk_platform.h"

#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

uint32_t sk_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void sk_sleep_ms(uint32_t ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1));
}

int sk_local_ipv4s(char ips[][SK_IP_LEN], int max)
{
    int n = 0;
    /* Alle aktiven Netzwerkschnittstellen (in der Praxis nur WLAN über den Coprozessor) */
    for (esp_netif_t *it = esp_netif_next_unsafe(NULL); it && n < max; it = esp_netif_next_unsafe(it)) {
        esp_netif_ip_info_t info;
        if (!esp_netif_is_netif_up(it) || esp_netif_get_ip_info(it, &info) != ESP_OK || info.ip.addr == 0) {
            continue;
        }
        esp_ip4addr_ntoa(&info.ip, ips[n], SK_IP_LEN);
        n++;
    }
    return n;
}

#endif /* ESP_PLATFORM */
