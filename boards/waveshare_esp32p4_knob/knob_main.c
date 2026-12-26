/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * knob_main.c – allgemeiner Start einer App auf dem ESP32-P4 (knob_start, siehe knob_main.h).
 *
 * Ablauf: Hardware (Display, Touch) starten, dann die Oberfläche mit dem Modul der App aufbauen – dieselbe
 * wie im PC-Simulator –, Drehring, Taste und Lagesensor, WLAN und Uhrzeit, danach den Start der App
 * (z. B. Sonos-Task), zuletzt Messungen und den Wächter (Speicher, Hänger, Rollback nach Updates).
 */
#include "esp_app_desc.h"
#include "esp_debug_helpers.h"
#include "esp_heap_caps.h"
#include "esp_heap_task_info.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_pthread.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "knob_main.h"
#include "sk_settings.h"
#include "sk_sleep.h"
#include "sk_board.h"
#include "sk_irqwatch.h"
#include "sk_knob.h"
#include "sk_ota.h"
#include "sk_button.h"
#include "sk_power.h"
#include "sk_imu.h"
#include "sk_periph.h"
#include "sk_pm.h"
#include "sk_powerlog.h"
#include "sk_profile.h"
#include "sk_setup.h"
#include "sk_time.h"
#include "ui_script.h"
#include "sk_wifi.h"
#include "ui.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char *TAG = "knob";

#ifdef CONFIG_SOKNOB_HAPTIC /* menuconfig „Vibrationsmotor“; vorerst aus (Absturz bei vielen Impulsen) */
#define HAPTIC_ON 1
#else
#define HAPTIC_ON 0
#endif

#ifdef CONFIG_SOKNOB_SAVE_ON_USB /* menuconfig: Sparmaßnahmen im Standby auch am USB (Entwicklung, Messen) */
#define SAVE_ON_USB true
#else
#define SAVE_ON_USB false
#endif

/* Bis die Oberfläche steht: dunkel. Danach regelt die UI die Helligkeit (Einstellung, Dimmen,
 * Standby) über sk_board_set_level und blendet dabei weich auf. */
#define START_BRIGHTNESS 0

/* Eingebettete Schriften (EMBED_FILES in CMakeLists.txt des Boards): Anfang und Ende im Flash */
#define EMBEDDED(name)                                                                             \
    extern const uint8_t _binary_##name##_start[];                                                 \
    extern const uint8_t _binary_##name##_end[];
EMBEDDED(Inter_Light_ttf)
EMBEDDED(Inter_Regular_ttf)
EMBEDDED(Inter_SemiBold_ttf)
EMBEDDED(Inter_Bold_ttf)
#define BLOB(name) (ui_font_blob_t){_binary_##name##_start, (size_t)(_binary_##name##_end - _binary_##name##_start)}

/* Reihenfolge wie ui_font_weight_t: Light, Regular, SemiBold, Bold. Die Größen stehen erst beim
 * Linken fest, deshalb wird die Tabelle zur Laufzeit gefüllt. */
static ui_font_blob_t s_fonts[4];

static void fonts_fill(void)
{
    s_fonts[0] = BLOB(Inter_Light_ttf);
    s_fonts[1] = BLOB(Inter_Regular_ttf);
    s_fonts[2] = BLOB(Inter_SemiBold_ttf);
    s_fonts[3] = BLOB(Inter_Bold_ttf);
}

static void log_memory(const char *when)
{
    /* frei jetzt / seit dem Start mindestens. Beides sind gespeicherte Zähler (~2 µs).
     * Bewusst NICHT der größte freie Block (heap_caps_get_largest_free_block): Dafür läuft ESP-IDF über
     * alle Speicherblöcke, bei gesperrten Interrupts. Am Gerät gemessen (19.12.): 1,1–3,2 ms für PSRAM +
     * intern, wachsend mit der Zahl der Blöcke (Cover, Laufzeit). Das ist länger als das Fenster, in dem
     * der Display-DMA per Interrupt neu starten muss – der Speicherwächter selbst ließ das Display rot
     * aufblitzen (alle 10 s und beim Start). */
    ESP_LOGI(TAG, "%s: intern frei %u KB (min. %u), PSRAM frei %u KB (min. %u)", when,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM) / 1024));
}

/* Threads von UI und App (pthread_create): Stack im PSRAM statt im knappen internen RAM.
 * Gilt für alle Threads, die dieser Task und deren Threads danach anlegen (inherit_cfg).
 * Diese Threads schreiben nie in den Flash; nur dann wäre ein Stack im PSRAM ein Problem. */
void knob_threads_in_psram(const char *name, int prio)
{
    esp_pthread_cfg_t cfg = esp_pthread_get_default_config();
    cfg.stack_size = 32 * 1024;
    cfg.stack_alloc_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    cfg.inherit_cfg = true;
    cfg.thread_name = name; /* Name in der CPU-Statistik */
    cfg.prio = prio;
    ESP_ERROR_CHECK(esp_pthread_set_cfg(&cfg));
}

#if CONFIG_SOKNOB_TASK_LOG
/* Einmal nach dem Start: wie viel Stack jeder Task höchstens noch frei hatte (Phase D: Größen anpassen) */
static void log_stacks(void *arg)
{
    (void)arg;
    UBaseType_t n = uxTaskGetNumberOfTasks();
    TaskStatus_t *tasks = heap_caps_malloc(n * sizeof *tasks, MALLOC_CAP_SPIRAM);
    if (!tasks) return;
    n = uxTaskGetSystemState(tasks, n, NULL);
    for (UBaseType_t i = 0; i < n; i++) {
        ESP_LOGI(TAG, "Stack %-16s min. frei %5u Bytes", tasks[i].pcTaskName,
                 (unsigned)tasks[i].usStackHighWaterMark);
    }
    heap_caps_free(tasks);
}
#endif

#if CONFIG_LV_OS_IDLE_PERCENT_CUSTOM
/* Leerlauf in Prozent seit dem letzten Aufruf, für die LVGL-Leistungsanzeige (sysmon, „CPU“).
 * LVGLs eigene Messung braucht Hooks in jedem FreeRTOS-Taskwechsel, die ESP-IDF nicht einhängt –
 * sie lieferte immer 0 % Leerlauf, die Anzeige stand fest auf 100 % CPU. Hier stattdessen die
 * Laufzeitstatistik von FreeRTOS: Zeit der Leerlauf-Tasks beider Kerne (IDLE0, IDLE1). */
uint32_t lv_os_get_idle_percent(void)
{
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    static uint32_t last_idle;
    static int64_t last_us;
    uint32_t idle = 0; /* Zähler in µs (esp_timer), 32 Bit: Differenzen überstehen den Überlauf */
    for (int core = 0; core < portNUM_PROCESSORS; core++) idle += ulTaskGetIdleRunTimeCounterForCore(core);
    int64_t now = esp_timer_get_time();
    uint32_t d_idle = idle - last_idle;
    int64_t d_all = (now - last_us) * portNUM_PROCESSORS;
    bool first = last_us == 0;
    last_idle = idle;
    last_us = now;
    if (first || d_all <= 0) return 0;
    uint32_t pct = (uint32_t)((int64_t)d_idle * 100 / d_all);
    return pct > 100 ? 100 : pct;
#else
    return 0; /* ohne Laufzeitstatistik (menuconfig) nicht messbar */
#endif
}
#endif

/* Uhr für die Bildzeit-Messung (ui_frames_attach) */
static uint64_t now_us(void)
{
    return (uint64_t)esp_timer_get_time();
}

/* Messablauf: Grundgeschwindigkeit des PSRAM für ein ganzes Bild (466 × 466 × 2 Bytes) messen */
static void bench_memory(void)
{
    const size_t n = 466 * 466 * 2;
    uint8_t *a = heap_caps_malloc(n, MALLOC_CAP_SPIRAM), *b = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    if (a && b) {
        memset(a, 1, n);
        memset(b, 2, n);
        int64_t t0 = esp_timer_get_time();
        for (int i = 0; i < 5; i++) memcpy(b, a, n);
        int64_t t1 = esp_timer_get_time();
        for (int i = 0; i < 5; i++) memset(b, i, n);
        int64_t t2 = esp_timer_get_time();
        volatile uint32_t sum = 0;
        for (int i = 0; i < 5; i++) {
            const uint32_t *p = (const uint32_t *)a;
            for (size_t k = 0; k < n / 4; k++) sum += p[k];
        }
        int64_t t3 = esp_timer_get_time();
        ESP_LOGI(TAG, "PSRAM je Bild (434 KB): kopieren %.2f ms, füllen %.2f ms, lesen %.2f ms",
                 (t1 - t0) / 5000.0, (t2 - t1) / 5000.0, (t3 - t2) / 5000.0);
    }
    heap_caps_free(a);
    heap_caps_free(b);
}

/* Messablauf (menuconfig SOKNOB_BENCH): virtueller Finger für press/move/release */
static lv_point_t s_finger;
static bool s_finger_down;

static void finger_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    data->point = s_finger;
    data->state = s_finger_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void script_finger(int x, int y, bool down)
{
    if (down) s_finger.x = x, s_finger.y = y;
    s_finger_down = down;
}

#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
/* CPU-Zeit je Task seit dem letzten Aufruf (Fehlersuche, nur mit Laufzeitstatistik): die fünf
 * größten Verbraucher in Prozent beider Kerne. IDLE0/IDLE1 = Leerlauf je Kern. */
#define CPU_MAX_TASKS 40
#if CONFIG_SOKNOB_TASK_LOG
/* Achtung: uxTaskGetSystemState hält die Kernel-Sperre über alle Tasks – gemessen 2,3–2,9 ms je Aufruf
 * mit gesperrten Interrupts auf beiden Kernen. Das lässt das Display aufblitzen (siehe sk_irqwatch.c),
 * deshalb nur mit menuconfig SOKNOB_TASK_LOG. */
static void log_cpu(void)
{
    static struct {
        TaskHandle_t h;
        uint32_t t;
    } last[CPU_MAX_TASKS];
    static int n_last;
    static uint32_t last_total;
    TaskStatus_t *tasks = heap_caps_malloc(CPU_MAX_TASKS * sizeof *tasks, MALLOC_CAP_SPIRAM);
    if (!tasks) return;
    configRUN_TIME_COUNTER_TYPE total = 0;
    int n = (int)uxTaskGetSystemState(tasks, CPU_MAX_TASKS, &total);
    uint32_t dt = (uint32_t)total - last_total;
    if (last_total && dt) {
        char line[200];
        int len = 0;
        for (int pick = 0; pick < 6; pick++) {
            int best = -1;
            uint32_t best_d = 0;
            for (int i = 0; i < n; i++) {
                uint32_t prev = 0;
                for (int k = 0; k < n_last; k++) {
                    if (last[k].h == tasks[i].xHandle) prev = last[k].t;
                }
                uint32_t d = (uint32_t)tasks[i].ulRunTimeCounter - prev;
                if (tasks[i].eCurrentState != eDeleted && d > best_d) best_d = d, best = i;
            }
            if (best < 0) break;
            len += snprintf(line + len, sizeof line - (size_t)len, " %s %u%%", tasks[best].pcTaskName,
                            (unsigned)(best_d * 100ULL / (dt * (uint64_t)portNUM_PROCESSORS)));
            tasks[best].ulRunTimeCounter = 0; /* nicht noch einmal wählen */
            for (int k = 0; k < n_last; k++) {
                if (last[k].h == tasks[best].xHandle) last[k].t = 0;
            }
            if (len >= (int)sizeof line - 30) break;
        }
        ESP_LOGI(TAG, "CPU:%s", line);
    }
    n = (int)uxTaskGetSystemState(tasks, CPU_MAX_TASKS, &total); /* frisch, die Schleife hat überschrieben */
    for (int i = 0; i < n; i++) last[i].h = tasks[i].xHandle, last[i].t = (uint32_t)tasks[i].ulRunTimeCounter;
    n_last = n;
    last_total = (uint32_t)total;
    heap_caps_free(tasks);
}
#else
/* Auslastung je Kern seit dem letzten Aufruf, aus den Zählern der Leerlauf-Tasks (ohne Sperre) */
static void log_cpu(void)
{
    static uint32_t last_idle[portNUM_PROCESSORS];
    static int64_t last_us;
    int64_t now = esp_timer_get_time();
    char line[64];
    int len = 0;
    for (int core = 0; core < portNUM_PROCESSORS; core++) {
        uint32_t idle = ulTaskGetIdleRunTimeCounterForCore(core);
        int64_t dt = now - last_us;
        if (last_us && dt > 0) {
            int64_t busy = 100 - (int64_t)(idle - last_idle[core]) * 100 / dt;
            len += snprintf(line + len, sizeof line - (size_t)len, " Kern %d %d %%", core,
                            (int)(busy < 0 ? 0 : busy > 100 ? 100 : busy));
        }
        last_idle[core] = idle;
    }
    last_us = now;
    if (len) ESP_LOGI(TAG, "CPU:%s", line);
}
#endif
#endif

/* Einstellung „Debug“ (ui_config_t.set_debug, LVGL-Task): Logs alle 5/10 s, roter Unterlauf,
 * Interruptmessung. Aus: nur Warnungen (Speicher knapp, DSI-Fehler). */
static volatile bool s_debug;

static void set_debug(bool on)
{
    s_debug = on;
    sk_board_underrun_red(on);
    sk_irqwatch_enable(on);
    /* Release loggt nur Warnungen (CONFIG_LOG_DEFAULT_LEVEL); „Debug“ hebt auf Info */
    esp_log_level_set("*", on ? ESP_LOG_INFO : (esp_log_level_t)CONFIG_LOG_DEFAULT_LEVEL);
    ESP_LOGI(TAG, "Debug %s", on ? "an" : "aus");
}

/* Werkseinstellungen (Einstellungsseite, LVGL-Task): Einstellungen, Spotify und WLAN löschen, neu starten.
 * Danach startet das Gerät wie neu mit der WLAN-Einrichtung. Das Programm selbst bleibt. */
static void erase_wifi(void *arg)
{
    (void)arg;
    sk_wifi_erase_creds();
}

static void factory_reset(void)
{
    ESP_LOGW(TAG, "Werkseinstellungen");
    sk_board_set_level(0); /* dunkel, bis der Neustart das Bild neu aufbaut */
    sk_flash_call(erase_wifi, NULL);
    sk_settings_erase_all();
    esp_restart();
}

/* Ausschalten (LVGL-Task, Einstellungen sind gespeichert): Menü der Gehäusetaste oder automatisch im
 * Akkubetrieb. Nicht, während ein Update lädt oder schreibt; die Oberfläche versucht es später erneut. */
static void power_off(void)
{
    if (sk_ota_busy()) {
        ESP_LOGW(TAG, "Ausschalten verschoben: Update läuft");
        return;
    }
    sk_board_set_level(0);
    sk_power_off();
}

/* Auslastung beider Kerne in % seit dem letzten Aufruf (Debug-Anzeige) */
static int cpu_load(void)
{
#if CONFIG_LV_OS_IDLE_PERCENT_CUSTOM
    return 100 - (int)lv_os_get_idle_percent();
#else
    return 0;
#endif
}

/* Rollback: dieses Programm als gut markieren (nur nach einem Update nötig, schreibt dann otadata) */
static void mark_app_valid(void *arg)
{
    (void)arg;
    esp_ota_img_states_t st;
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY &&
        esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
        ESP_LOGW(TAG, "Update bestätigt");
    }
}

/* Speicherwächter (Fehlersuche): prüft jede Sekunde den internen RAM, meldet mit „Debug“ alle 10 s den Stand
 * und zeigt einmalig je Schwelle, welcher Task wie viel belegt (CONFIG_HEAP_TASK_TRACKING). */
static void *memory_watch(void *arg)
{
    (void)arg;
    bool shown_low = false, shown_empty = false;
    for (unsigned sec = 1;; sec++) {
        sleep(1);
        size_t free_int = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        bool low = !shown_low && free_int < 60 * 1024, empty = !shown_empty && free_int < 16 * 1024;
        if ((s_debug && sec % 10 == 0) || low || empty) log_memory("Speicher");
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
        if (s_debug && sec % 5 == 0) log_cpu();
#endif
        /* Rollback (spätere Updates): 20 s ohne Absturz und Hänger → dieses Programm gilt als gut. Nach
         * einem Update startet der Bootloader sonst beim nächsten Mal wieder das alte. Ohne Update
         * (per USB geflasht) ändert der Aufruf nichts. */
        if (sec == 20) sk_flash_call(mark_app_valid, NULL); /* schreibt otadata: nicht vom PSRAM-Stack */
        sk_board_check_display(); /* Fehler der Display-Strecke (türkises Aufblitzen) */
        sk_irqwatch_report(); /* zu lange Interruptsperren (nur mit „Debug“) */
        /* Bildzeiten alle 5 s, außer ein Messablauf gibt die Abschnitte vor */
        if (s_debug && sec % 5 == 0 && !CONFIG_SOKNOB_BENCH[0] && sk_board_lock(100)) {
            ui_frames_section("5 s");
            sk_board_unlock();
        }
        /* Hängererkennung (immer an): Bekommt dieser Task die LVGL-Sperre zweimal hintereinander 3 s lang
         * nicht, steht der LVGL-Task. Dann einmal zeigen, worauf er wartet (19.12.: Stillstand nach
         * Einführung der Drehung, Ursache noch offen). */
        if (sec % 5 == 2) {
            static int stuck;
            if (sk_board_lock(3000)) {
                sk_board_unlock();
                stuck = 0;
            } else if (++stuck == 2) {
                sk_irqwatch_task_stack("lvgl");
            }
        }
#if CONFIG_HEAP_TASK_TRACKING
        if (low || empty) {
            ESP_LOGW(TAG, "Interner RAM knapp – Belegung je Task:");
            heap_caps_print_all_task_stat_overview(stdout);
        }
#endif
        shown_low |= low;
        shown_empty |= empty;
    }
    return NULL;
}

/* Scheitert eine Anforderung, Größe, Art und Aufrufer zeigen (nur die ersten paar) */
static void alloc_failed(size_t size, uint32_t caps, const char *function_name)
{
    static int count;
    if (count++ >= 4) return;
    esp_rom_printf("Speicher fehlt: %u Bytes, caps 0x%x, in %s\n", (unsigned)size, (unsigned)caps,
                   function_name ? function_name : "?");
    esp_backtrace_print(12);
}

/* UI: Sparen im Standby an/aus (nur Akkubetrieb, mit SOKNOB_SAVE_ON_USB auch am USB) */
static void power_save(bool on)
{
    sk_wifi_power_save(on);
    sk_pm_set_saving(on); /* Takt sinkt erst, wenn auch das Panel schläft */
    sk_sleep_allow(on);   /* schläft erst, wenn auch der Funk aus ist und das Bild steht */
}

void knob_start(const knob_app_t *app)
{
    /* auch im Release-Log; die Prüfsumme des Programms ordnet einen Entwicklungsstand eindeutig zu */
    char elf[17];
    esp_app_get_elf_sha256(elf, sizeof elf);
    ESP_LOGW(TAG, "%s %s (%s) startet", app->product, esp_app_get_description()->version, elf);
    heap_caps_register_failed_alloc_callback(alloc_failed);
    sk_pm_init(); /* Takt fest auf voll, bis der Standby ihn senkt */
    ESP_ERROR_CHECK(sk_board_init());
    lv_display_t *disp = sk_board_display_start();
    if (!disp) {
        ESP_LOGE(TAG, "Display/Touch fehlgeschlagen");
        return;
    }
    if (sk_board_lock(-1)) { /* Bildzeiten messen (Log alle 5 s bzw. je Abschnitt des Messablaufs) */
        ui_frames_attach(disp, now_us);
        sk_board_unlock();
    }
    ESP_ERROR_CHECK(sk_board_brightness(START_BRIGHTNESS));
    log_memory("Display bereit");

    /* LVGL läuft schon in seinem eigenen Task: vor jedem Zugriff die Sperre nehmen */
    if (HAPTIC_ON && sk_haptic_init() != ESP_OK) ESP_LOGW(TAG, "Vibrationsmotor nicht verfügbar");
    bool has_power = sk_power_init() == ESP_OK; /* Akku (AXP2101) am I2C-Bus des Touch */
    if (has_power) sk_power_log_rails();
    sk_periph_quiet(); /* Verstärker und Audio-Chips aus (noch spielt keine App Ton) */
    /* Netzwerkstapel vor der Oberfläche: Sie startet schnell genug, dass eine App (Cover aus dem Speicher) schon vor
     * sk_wifi_start etwas laden will; ohne den Stapel stürzt das ab, mit ihm scheitert nur die Anfrage. */
    ESP_ERROR_CHECK(esp_netif_init());
    if (app->before_ui) app->before_ui(); /* z. B. Threads, die ui_init startet (Cover) */
    fonts_fill();
    const ui_config_t cfg = {
        .fonts = s_fonts,
        .set_brightness = sk_board_set_level,
        .haptic = HAPTIC_ON ? sk_haptic_pulse : NULL,
        .battery = has_power ? sk_power_read : NULL,
        .settings_read = sk_settings_read, /* Einstellungen im NVS (sk_settings.c) */
        .settings_write = sk_settings_write,
        .set_debug = set_debug,
        .cpu_load = cpu_load,
        .rotation = sk_board_rotation(),
        .set_rotation = sk_board_set_rotation_and_restart,
        .version = esp_app_get_description()->version, /* aus git describe beim Bauen */
        .module = app->module, /* Inhalt: das Modul der App */
        .product = app->product,
        .factory_reset = factory_reset,
        .power_save = power_save,
        .radio_off = sk_net_pause, /* Funkchip im Standby ganz aus (sk_wifi.c drv_radio) */
        .save_on_usb = SAVE_ON_USB,
        .power_off = power_off,
        .restart = esp_restart,
        .ota_status = sk_ota_status, /* Update über WLAN (sk_ota.c) */
        .ota_start = sk_ota_start,
    };
    if (sk_board_lock(-1)) {
        if (!ui_init(&cfg)) {
            ESP_LOGW(TAG, "Schriften fehlen");
        }
        sk_board_unlock();
    }
    log_memory("Oberfläche bereit");
    if (sk_knob_start() != ESP_OK) ESP_LOGE(TAG, "Drehring startet nicht");
    if (sk_button_start() != ESP_OK) ESP_LOGE(TAG, "Knopf startet nicht"); /* nach dem Drehring (ISR-Dienst) */
    if (sk_imu_start() && sk_board_lock(-1)) { /* Lagesensor: Anheben weckt im Standby */
        ui_motion_available(true);
        sk_board_unlock();
    }
    sk_sleep_start(); /* Prozessorschlaf im Standby */
    sk_profile_start(); /* nur mit CONFIG_LV_USE_PROFILER_BUILTIN, sonst leer */

    /* WLAN: gespeichertes Netz verbinden oder Einrichtung übers Handy anbieten (Hotspot + Seite).
     * Schriften der Seite wie am Display: s_fonts[1] Regular, s_fonts[2] SemiBold */
    const sk_wifi_web_t web = {
        .font_regular = s_fonts[1].data,
        .font_regular_len = s_fonts[1].size,
        .font_semibold = s_fonts[2].data,
        .font_semibold_len = s_fonts[2].size,
        .hostname = app->hostname,     /* <hostname>-<MAC> im Router */
        .online = app->net_online,     /* z. B. ohne IP wartet die Lautsprechersuche */
        .roam_grace = app->roam_grace, /* Wechsel des Access Points: kurz keine Fehlermeldung */
    };
    if (sk_wifi_start(&web) != ESP_OK) {
        ESP_LOGE(TAG, "WLAN startet nicht"); /* Oberfläche und App laufen trotzdem */
    }
    log_memory("WLAN-Treiber gestartet");
    sk_lv_mem_wifi_started(); /* der Treiber hat seine Puffer: LVGL darf wieder mehr intern belegen */
    if (sk_time_start() != ESP_OK) ESP_LOGW(TAG, "Zeitabgleich startet nicht");
    if (sk_wifi_wait_connected(30000)) {
        log_memory("WLAN verbunden");
    } else {
        ESP_LOGW(TAG, "Nach 30 s noch kein WLAN – versucht es im Hintergrund weiter");
    }

    /* Start der App (z. B. Sonos-Task). Ohne WLAN sucht sie einfach weiter. */
    if (app->start) app->start();
    log_memory("App gestartet");
    if (CONFIG_SOKNOB_BENCH[0]) bench_memory();
    if (CONFIG_SOKNOB_BENCH[0] && sk_board_lock(-1)) { /* Messablauf wie im Simulator (--do) */
        lv_indev_t *finger = lv_indev_create();
        lv_indev_set_type(finger, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(finger, finger_read_cb);
        const ui_script_hooks_t hooks = {.finger = script_finger};
        ui_script_start(CONFIG_SOKNOB_BENCH, &hooks);
        sk_board_unlock();
        ESP_LOGI(TAG, "Messablauf gestartet");
    }

#if CONFIG_SOKNOB_TASK_LOG /* sperrt kurz beide Kerne (uxTaskGetSystemState), siehe log_cpu */
    const esp_timer_create_args_t sargs = {.callback = log_stacks, .name = "log_stacks"};
    esp_timer_handle_t t;
    if (esp_timer_create(&sargs, &t) == ESP_OK) {
        esp_timer_start_once(t, 60ULL * 1000 * 1000);
    }
#endif
#if CONFIG_SOKNOB_POWERLOG /* Akkuprotokoll für die Laufzeitmessung (Entwicklung) */
    if (has_power) {
        knob_threads_in_psram("powerlog", 1);
        sk_powerlog_start();
    }
#endif
    knob_threads_in_psram("watch", 1);
    pthread_t watch;
    if (pthread_create(&watch, NULL, memory_watch, NULL) == 0) pthread_detach(watch);
}
