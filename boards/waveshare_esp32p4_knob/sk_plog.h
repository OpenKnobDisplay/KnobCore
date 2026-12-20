/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_plog.h – Ringpuffer und CSV-Zeilen des Akkuprotokolls (ohne Plattform, Host-Tests in
 * test/test_plog.c). Das Sammeln und den Abruf über WLAN übernimmt sk_powerlog.c.
 *
 * Jeder Eintrag bekommt eine fortlaufende Nummer (seq, ab 0). Ist der Puffer voll, fallen die ältesten
 * weg; ein Abruf „ab Nummer N“ liefert dann ab der ältesten noch vorhandenen. So kann der Mac nach
 * einer Pause (WLAN weg) lückenlos nachholen.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Bits in sk_plog_sample_t.flags */
#define SK_PLOG_USB      (1 << 0) /* USB-Strom liegt an */
#define SK_PLOG_CHARGING (1 << 1) /* lädt */
#define SK_PLOG_PLAYING  (1 << 2) /* irgendwo läuft Musik */
#define SK_PLOG_BATTERY  (1 << 3) /* Akku erkannt */

/** Ein Messpunkt (16 Byte). */
typedef struct {
    uint32_t up_s;    /* Sekunden seit dem Start */
    uint32_t unix_s;  /* Uhrzeit (UTC, Sekunden seit 1970), 0 = noch keine Zeit (SNTP) */
    uint16_t vbat_mv; /* Akkuspannung, 0 = nicht gemessen */
    uint8_t percent;  /* Ladestand 0–100 (Schätzung des Power-Chips) */
    uint8_t mode;     /* ui_power_mode_t */
    uint8_t level;    /* angezeigte Helligkeit 0–100 */
    uint8_t flags;    /* SK_PLOG_* */
    int8_t rssi;      /* WLAN-Signal in dBm, 0 = nicht verbunden */
    uint8_t reason;   /* 0 = Takt, 1 = Moduswechsel, 2 = Start */
} sk_plog_sample_t;

typedef struct {
    sk_plog_sample_t *buf;
    uint32_t cap;   /* Plätze im Puffer */
    uint32_t count; /* bisher geschriebene Einträge = nächste Nummer */
} sk_plog_t;

void sk_plog_init(sk_plog_t *p, sk_plog_sample_t *buf, uint32_t cap);
void sk_plog_add(sk_plog_t *p, const sk_plog_sample_t *s);

/** Älteste Nummer, die noch im Puffer liegt. */
uint32_t sk_plog_oldest(const sk_plog_t *p);

/** Kopfzeile der CSV-Tabelle (mit Zeilenende). */
const char *sk_plog_header(void);

/** Eintrag seq als CSV-Zeile (mit Zeilenende). Rückgabe: Länge, -1 = nicht (mehr) im Puffer oder
 *  zu wenig Platz. */
int sk_plog_line(const sk_plog_t *p, uint32_t seq, char *buf, size_t n);

/** Abfrage „…?ab=N“ aus dem Pfad einer Anfrage lesen. Ohne Angabe 0 (alles). */
uint32_t sk_plog_parse_from(const char *path);

/** Name des Modus für Menschen („betrieb“, „gedimmt“, „uhr“, „aus“, „tief“). */
const char *sk_plog_mode_name(int mode);
