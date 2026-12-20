/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_platform_posix.c – Plattformschicht für macOS und Linux (Simulator).
 * Auf dem ESP32-P4 kommt eine sk_platform_esp.c dazu (esp_timer, vTaskDelay, esp_netif).
 */
#ifndef ESP_PLATFORM

#include "sk_platform.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

uint32_t sk_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

void sk_sleep_ms(uint32_t ms)
{
    usleep(ms * 1000u);
}

int sk_local_ipv4s(char ips[][SK_IP_LEN], int max)
{
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) {
        return 0;
    }
    int n = 0;
    for (struct ifaddrs *it = list; it && n < max; it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET) continue;
        if (!(it->ifa_flags & IFF_UP) || (it->ifa_flags & IFF_LOOPBACK)) continue;
        const struct sockaddr_in *sa = (const struct sockaddr_in *)it->ifa_addr;
        inet_ntop(AF_INET, &sa->sin_addr, ips[n], SK_IP_LEN);
        n++;
    }
    freeifaddrs(list);
    return n;
}

#endif /* !ESP_PLATFORM */
