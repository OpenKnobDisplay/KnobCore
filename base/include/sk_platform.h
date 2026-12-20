/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_platform.h – das Wenige, das sich zwischen PC und ESP32-P4 unterscheidet.
 *
 * Sockets (socket/connect/select) und Threads (pthread) gibt es auf beiden Plattformen gleich:
 * macOS/Linux direkt, ESP-IDF über lwIP und seine pthread-Komponente. Nur Zeit und die Liste der
 * eigenen Netzwerkadressen werden hier gekapselt.
 */
#pragma once

#include <pthread.h>
#include <stdint.h>
#include <time.h>

#define SK_IP_LEN 16 /* "255.255.255.255" + Nullbyte */

/** Monotone Zeit in Millisekunden (springt nicht bei Uhrzeitänderungen). */
uint32_t sk_now_ms(void);

/** Wartet ms Millisekunden. */
void sk_sleep_ms(uint32_t ms);

/** Wartet höchstens ms auf cond (mutex muss gesperrt sein, wie pthread_cond_wait). Für Schleifen, die
 *  sonst in kurzen Schritten nachsehen würden: Ein Signal weckt sofort, ohne Signal ruht der Thread. */
static inline void sk_cond_wait_ms(pthread_cond_t *cond, pthread_mutex_t *mutex, uint32_t ms)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts); /* pthread_cond_timedwait rechnet mit der Uhrzeit */
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000L;
    }
    pthread_cond_timedwait(cond, mutex, &ts);
}

/** Eigene IPv4-Adressen (ohne 127.0.0.1); liefert die Anzahl. Für die SSDP-Suche auf allen Netzen. */
int sk_local_ipv4s(char ips[][SK_IP_LEN], int max);
