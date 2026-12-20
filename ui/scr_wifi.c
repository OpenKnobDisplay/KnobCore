/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * scr_wifi.c – WLAN-Einrichtung am Display (Ablauf in knobcore/setup, sk_setup.h).
 *
 * Liegt über allem, solange eingerichtet wird (Hotspot offen, neue Daten werden ausprobiert, Erfolg):
 *   - Hotspot offen, kein Handy: QR-Code zum Verbinden mit dem Hotspot (WIFI:…), darunter Name und
 *     Passwort zum Abtippen
 *   - Handy im Hotspot: QR-Code mit der Adresse der Einrichtungsseite (falls sie nicht von selbst aufgeht)
 *   - Ausprobieren: Kreisel und „Verbinde mit …“; Erfolg: „Verbunden“
 *   - Fehler vom letzten Versuch: rote Zeile oben
 * Gibt es schon gespeicherte Zugangsdaten, bricht Tippen auf „Abbrechen“ (unten) ab.
 *
 * Das Hotspot-Passwort steht nur hier am Display und im QR-Code; beim Ausblenden wird es gelöscht.
 *
 * AMOLED: Das Bild kann lange stehen (Einrichtung wartet). Deshalb weckt nur eine Änderung das
 * Display, sonst dimmt und schläft es wie gewohnt; außerdem wandert alles jede Minute um ein paar Pixel.
 */
#include "sk_setup.h"
#include "ui_core.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define QR_SIZE   168
#define QR_PAD    12
#define QR_CY     (UI_R - 14)
#define TITLE_Y   74
#define LINE1_Y   (QR_CY + QR_SIZE / 2 + QR_PAD + 22)
#define LINE2_Y   (LINE1_Y + 24)
#define CANCEL_Y  (LINE2_Y + 30)
#define COL_ERROR lv_color_make(255, 140, 140)
#define SHIFT_MS  60000 /* Pixelversatz gegen Einbrennen */

static lv_obj_t *s_root, *s_card, *s_qr, *s_spinner, *s_title, *s_big, *s_line1, *s_line2, *s_cancel;
static sk_net_status_t s_st;
static uint32_t s_seq = UINT32_MAX;
static bool s_showing;
static char s_qr_text[96]; /* zuletzt gezeigter QR-Inhalt (enthält das Hotspot-Passwort) */
static uint32_t s_shift_t;
static int s_shift_i;

/* Alle SHIFT_MS um höchstens 4 px versetzen (Kreis um die Mitte, wie die Standby-Uhr) */
static void step_shift(uint32_t now)
{
    static const int8_t DX[] = {0, 4, 3, 0, -3, -4, -3, 0, 3}, DY[] = {0, 0, 3, 4, 3, 0, -3, -4, -3};
    if (lv_tick_diff(now, s_shift_t) < SHIFT_MS) return;
    s_shift_t = now;
    s_shift_i = (s_shift_i + 1) % (int)sizeof DX;
    lv_obj_set_pos(s_root, DX[s_shift_i], DY[s_shift_i]);
    ui_dirty();
}

void scr_wifi_create(lv_obj_t *parent)
{
    s_root = ui_plain(parent);
    lv_obj_set_size(s_root, UI_D, UI_D);
    lv_obj_set_style_bg_color(s_root, UI_COL_BLACK, 0); /* deckt alles darunter ab */
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
    s_card = ui_plain(s_root); /* heller Grund mit Ruhezone, damit Kameras den Code sicher lesen */
    lv_obj_set_size(s_card, QR_SIZE + 2 * QR_PAD, QR_SIZE + 2 * QR_PAD);
    lv_obj_set_pos(s_card, UI_R - QR_SIZE / 2 - QR_PAD, QR_CY - QR_SIZE / 2 - QR_PAD);
    lv_obj_set_style_bg_color(s_card, UI_COL_WHITE, 0);
    lv_obj_set_style_bg_opa(s_card, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_card, 18, 0);
#if LV_USE_QRCODE
    s_qr = lv_qrcode_create(s_card);
    lv_qrcode_set_size(s_qr, QR_SIZE);
    lv_qrcode_set_dark_color(s_qr, lv_color_black());
    lv_qrcode_set_light_color(s_qr, lv_color_white());
    lv_obj_set_pos(s_qr, QR_PAD, QR_PAD);
#endif
    s_spinner = ui_spinner_create(s_root, UI_R, QR_CY, 26);
    s_title = ui_label(s_root, 19, UI_FONT_SEMIBOLD, UI_COL_WHITE);
    ui_label_center(s_title, TITLE_Y, 40, false);
    s_big = ui_label(s_root, 26, UI_FONT_SEMIBOLD, UI_COL_WHITE);
    ui_label_center(s_big, UI_R + 56, 40, false);
    s_line1 = ui_label(s_root, 16, UI_FONT_REGULAR, UI_COL_GREY);
    ui_label_center(s_line1, LINE1_Y, 40, false);
    s_line2 = ui_label(s_root, 15, UI_FONT_SEMIBOLD, UI_COL_WHITE);
    ui_label_center(s_line2, LINE2_Y, 50, false);
    s_cancel = ui_label(s_root, 15, UI_FONT_REGULAR, UI_COL_DIM);
    ui_label_center(s_cancel, CANCEL_Y, 80, false);
    lv_obj_set_hidden(s_root, true);
}

bool scr_wifi_showing(void)
{
    return s_showing;
}

static const char *error_text(sk_net_err_t e)
{
    switch (e) {
    case SK_NET_ERR_NOT_FOUND: return TR("Netz nicht gefunden");
    case SK_NET_ERR_AUTH:      return TR("Passwort falsch?");
    case SK_NET_ERR_TIMEOUT:   return TR("Router antwortet nicht");
    case SK_NET_ERR_NO_IP:     return TR("Keine Adresse vom Router");
    default:                   return "";
    }
}

static void set_qr(const char *text)
{
    if (!strcmp(s_qr_text, text)) return;
    snprintf(s_qr_text, sizeof s_qr_text, "%s", text);
#if LV_USE_QRCODE
    lv_qrcode_update(s_qr, s_qr_text, (uint32_t)strlen(s_qr_text));
#endif
}

static void hide(void)
{
    if (!s_showing) return;
    s_showing = false;
    lv_obj_set_hidden(s_root, true);
    sk_wipe(s_qr_text, sizeof s_qr_text);
    sk_wipe(&s_st, sizeof s_st);
    ui_dirty();
}

/* Je Takt: Stand abholen und nur bei Änderung neu aufbauen. Liefert true, wenn sich die Anzeige
 * geändert hat (erscheint, neuer Schritt, Handy kommt): dann soll das Display aufwachen. */
bool scr_wifi_tick(uint32_t now)
{
    sk_net_status_t st;
    sk_net_status(&st);
    bool show = st.state == SK_NET_SETUP || st.state == SK_NET_TESTING || st.state == SK_NET_DONE;
    if (!show) {
        sk_wipe(&st, sizeof st);
        hide();
        return false;
    }
    if (s_showing && st.seq == s_seq) {
        sk_wipe(&st, sizeof st);
        step_shift(now);
        return false;
    }
    /* nur Adresse oder Signal geändert (wird laufend abgefragt): neu schreiben, aber nicht wecken */
    bool wake = !s_showing || st.state != s_st.state || st.error != s_st.error || st.phones != s_st.phones ||
                strcmp(st.ap_ssid, s_st.ap_ssid) != 0;
    s_seq = st.seq;
    s_st = st;
    sk_wipe(&st, sizeof st);
    if (!s_showing) {
        s_showing = true;
        s_shift_t = now;
        lv_obj_set_hidden(s_root, false);
        lv_obj_move_foreground(s_root);
    }
    char line[96];
    bool qr = false;
    lv_obj_set_hidden(s_big, true);
    if (s_st.state == SK_NET_TESTING) {
        ui_color(s_title, UI_COL_WHITE);
        ui_text(s_title, TR("WLAN einrichten"));
        snprintf(line, sizeof line, TR("Verbinde mit „%s“ …"), s_st.ssid);
        ui_text(s_line1, line);
        ui_text(s_line2, "");
    } else if (s_st.state == SK_NET_DONE) {
        ui_color(s_title, UI_COL_WHITE);
        ui_text(s_title, "");
        ui_text(s_big, TR("Verbunden"));
        lv_obj_set_hidden(s_big, false);
        ui_text(s_line1, s_st.ssid);
        line[0] = 0;
        if (s_st.ip[0]) { /* Adresse im Heimnetz und Signalstärke */
            int n = snprintf(line, sizeof line, "IP %u.%u.%u.%u", s_st.ip[0], s_st.ip[1], s_st.ip[2], s_st.ip[3]);
            if (s_st.rssi && n > 0 && (size_t)n < sizeof line) {
                snprintf(line + n, sizeof line - (size_t)n, " · %d dBm", s_st.rssi);
            }
        }
        ui_text(s_line2, line);
    } else if (!s_st.ap_ssid[0]) { /* Hotspot geht gerade auf (oder ließ sich nicht öffnen) */
        ui_color(s_title, UI_COL_WHITE);
        ui_text(s_title, TR("WLAN einrichten"));
        ui_text(s_line1, TR("Hotspot wird geöffnet …"));
        ui_text(s_line2, "");
    } else {
        bool err = s_st.error != SK_NET_ERR_NONE;
        ui_color(s_title, err ? COL_ERROR : UI_COL_WHITE);
        ui_text(s_title, err ? error_text(s_st.error) : TR("WLAN einrichten"));
        qr = true;
        if (s_st.phones > 0) {
            /* Handy ist im Hotspot: Seite öffnet sich meist von selbst, sonst diesen Code scannen */
            snprintf(line, sizeof line, "http://%u.%u.%u.%u/", s_st.ap_ip[0], s_st.ap_ip[1], s_st.ap_ip[2],
                     s_st.ap_ip[3]);
            set_qr(line);
            ui_text(s_line1, TR("Handy verbunden – Seite öffnet sich"));
            ui_text(s_line2, line);
        } else {
            char wifi[96];
            if (sk_wifi_qr(wifi, sizeof wifi, s_st.ap_ssid, s_st.ap_pass)) set_qr(wifi);
            sk_wipe(wifi, sizeof wifi);
            ui_text(s_line1, TR("Mit dem Handy scannen"));
            snprintf(line, sizeof line, "%s · %s", s_st.ap_ssid, s_st.ap_pass);
            ui_text(s_line2, line);
            sk_wipe(line, sizeof line);
        }
    }
    lv_obj_set_hidden(s_card, !qr);
    lv_obj_set_hidden(s_spinner, s_st.state != SK_NET_TESTING && (qr || s_st.state == SK_NET_DONE));
    bool can_cancel = s_st.has_saved && s_st.state != SK_NET_DONE;
    ui_text(s_cancel, can_cancel ? TR("Abbrechen") : "");
    ui_dirty();
    return wake;
}

void scr_wifi_tap(int32_t x, int32_t y)
{
    (void)x;
    if (!s_showing) return;
    if (y >= CANCEL_Y - 30 && s_st.has_saved && s_st.state != SK_NET_DONE) {
        ui_haptic(2);
        sk_net_cancel_setup();
    }
}
