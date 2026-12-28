/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_board.h – Hardware des Waveshare ESP32-P4 Knob für SoKnob.
 *
 * Kapselt den Board Manager: Display (CO5300, 466×466) und Touch (CST9217) einrichten und an LVGL
 * hängen. LVGL läuft danach in einem eigenen Task des esp_lvgl_adapter; wer von einem anderen Task
 * aus LVGL-Funktionen aufruft, muss vorher sk_board_lock() nehmen (wie ein threading.Lock in Python).
 */
#pragma once

#include <stdbool.h>

#include "driver/i2c_master.h"
#include "esp_err.h"
#include "esp_lcd_types.h"
#include "lvgl.h"

#define SK_BOARD_LCD_RES 466

/** Board-Tabellen vorbereiten (ohne schon Geräte zu starten). */
esp_err_t sk_board_init(void);

/** Display und Touch einrichten und den LVGL-Task starten. NULL bei Fehler. */
lv_display_t *sk_board_display_start(void);

/** LVGL-Sperre: timeout_ms < 0 wartet unbegrenzt. */
bool sk_board_lock(int timeout_ms);
void sk_board_unlock(void);

/** Helligkeit des AMOLED in Prozent (0–100). */
esp_err_t sk_board_brightness(int percent);

/** Helligkeit als Stufe 0.0–1.0 (Rückruf für ui_config_t.set_brightness). Bleibt sie 2 s auf 0, schläft
 *  das Panel (Strom sparen); die nächste Stufe über 0 weckt es (~0,12 s). */
void sk_board_set_level(float level);

/** Füllwert bei Unterlauf der DSI-Brücke: rot (Fehlersuche, jeder Unterlauf sichtbar) oder schwarz. */
void sk_board_underrun_red(bool on);

/** Bild-Drehung in Grad (0, 90, 180, 270), wie beim Start eingestellt (NVS, sonst menuconfig). */
int sk_board_rotation(void);
/** Neue Drehung speichern und das Gerät neu starten (kehrt nicht zurück). */
void sk_board_set_rotation_and_restart(int degrees);

/** Fehlerregister der DSI-Strecke lesen und Auffälliges loggen (Suche nach dem türkisen Aufblitzen).
 *  Einmal pro Sekunde aufrufen; die Register werden dabei zurückgesetzt. */
void sk_board_check_display(void);

/** Touch-Chip schlafen legen (true) bzw. wecken. Nur, während die Oberfläche steht (Prozessorschlaf). Liefert, ob
 *  er jetzt schläft. */
bool sk_board_touch_sleep(bool on);

/** Prozessorschlaf (sk_sleep.c): Bilder sind SK_BOARD_LCD_RES² Punkte RGB565, schon so gedreht, wie das Panel
 *  sie zeigt.
 *  link_down: LVGL anhalten, Bilddatenstrom und Verbindung abbauen. false = nichts geändert.
 *  hold_image: Bild in den Speicher des Displays schreiben, danach Verbindung wieder aus; das Display zeigt es
 *  allein weiter. old = bisheriges Bild (nur Unterschiede senden) oder NULL (alles).
 *  link_up: Verbindung neu, Bilddatenstrom mit img beginnen (NULL = schwarz), LVGL läuft weiter.
 *  panel_asleep: Das Panel ist dunkel und schläft (Display aus). */
bool sk_board_link_down(void);
bool sk_board_hold_image(const uint16_t *img, const uint16_t *old);
bool sk_board_link_up(const uint16_t *img);
bool sk_board_panel_asleep(void);

/** Startbefehle des Panels (sk_panel_init.c): dunkel einschalten. */
esp_err_t sk_panel_init(esp_lcd_panel_io_handle_t io);

/** Gemeinsamer I2C-Bus der Platine (Touch, AXP2101, Codecs, Lagesensor), wie ihn der Board-Manager unter
 *  „i2c_master“ eingerichtet hat. NULL, solange er nicht läuft (Touch startet ihn). */
i2c_master_bus_handle_t sk_board_i2c_bus(void);

/** WLAN-Treiber gestartet: LVGL darf ab jetzt mehr vom internen RAM belegen (sk_lv_mem.c). */
void sk_lv_mem_wifi_started(void);
