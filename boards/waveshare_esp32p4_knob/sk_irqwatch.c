/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_irqwatch.c – Interruptsperren messen (Fehlersuche, Einstellung „Debug“).
 *
 * Hintergrund: Der Display-DMA muss nach jedem Bild per Interrupt neu starten; dafür bleiben nur
 * ~1,1–1,4 ms. Sperrt irgendetwas die Interrupts länger (kritischer Abschnitt, Heap-Durchlauf,
 * Flash-Zugriff mit abgeschaltetem Cache), blitzt das Display auf – ohne dass ein Treiber etwas meldet.
 *
 * Messung: Ein Hardware-Timer je Kern löst alle 100 µs einen Interrupt aus. Der Interrupt merkt sich
 * den Abstand zum vorigen. Ist er größer als SK_IRQWATCH_LIMIT_US, waren die Interrupts auf diesem Kern
 * so lange gesperrt (oder ein anderer Interrupt lief so lange). Die Timer-Interrupts haben dieselben
 * Bedingungen wie der des Display-DMA (Stufe niedrig/mittel, nicht „cache-sicher“), sehen also genau,
 * was ihn aufhalten würde. Kosten: ~20 000 kurze Interrupts je Sekunde, etwa 1–2 % Rechenzeit.
 */
#include "sk_irqwatch.h"

#include <string.h>

#include "driver/gptimer.h"
#include "esp_cpu.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_private/periph_ctrl.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "hal/assist_debug_ll.h"
#include "freertos/task.h"

#define SK_IRQWATCH_PERIOD_US 100
#define SK_IRQWATCH_LIMIT_US  800 /* darüber gilt eine Lücke als Gefahr fürs Display */
#define SK_IRQWATCH_EVENTS    16  /* gemerkte Lücken je Kern bis zur nächsten Ausgabe */
#define SK_IRQWATCH_SAMPLE_US 400 /* so lange still: der andere Kern schaut nach, wo dieser steht */
#define SK_IRQWATCH_PCS       12  /* gemerkte Programmstellen je Kern bis zur nächsten Ausgabe */
#define SK_IRQWATCH_DEEP_US   900  /* so lange still: zusätzlich den Stack nach Rücksprungadressen absuchen */
#define SK_IRQWATCH_STACK     96   /* so viele Wörter ab dem Stackzeiger */
#define SK_IRQWATCH_CALLERS   12   /* gemerkte mögliche Aufrufer */

/* Codebereiche aus dem Linkerskript: Programm im PSRAM und IRAM */
extern char _stext[], _etext[], _iram_text_start[], _iram_text_end[];

static const char *TAG = "sk_irqwatch";

typedef struct {
    uint32_t last_cycles;  /* Zyklenzähler beim letzten Aufruf (0 = noch keiner) */
    uint32_t max_us;       /* größte Lücke seit der letzten Ausgabe */
    uint32_t over;         /* Lücken über der Grenze seit der letzten Ausgabe */
    uint32_t n;            /* gemerkte Lücken (höchstens SK_IRQWATCH_EVENTS) */
    uint32_t gap_us[SK_IRQWATCH_EVENTS];
    int64_t at_us[SK_IRQWATCH_EVENTS]; /* Zeitpunkt (esp_timer) am Ende der Lücke */
    int64_t last_us;       /* esp_timer beim letzten Aufruf (für den anderen Kern) */
    uint32_t npc;          /* gemerkte Programmstellen, während dieser Kern still stand */
    uint32_t pc[SK_IRQWATCH_PCS];
    uint32_t ncall;        /* Rücksprungadressen vom Stack bei einer langen Sperre (einmal je Ausgabe) */
    uint32_t call[SK_IRQWATCH_CALLERS];
} watch_t;

static inline bool IRAM_ATTR is_code(uint32_t a)
{
    return (a >= (uint32_t)_stext && a < (uint32_t)_etext) ||
           (a >= (uint32_t)_iram_text_start && a < (uint32_t)_iram_text_end);
}

static inline bool IRAM_ATTR is_ram(uint32_t a)
{
    return (a >= 0x4ff00000 && a < 0x4ffc0000) || (a >= 0x48000000 && a < 0x4c000000);
}

static watch_t s_watch[portNUM_PROCESSORS];
static gptimer_handle_t s_timer[portNUM_PROCESSORS]; /* angelegt beim ersten Einschalten */
static volatile bool s_on;
static uint32_t s_ticks_per_us;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED; /* Interrupt und Ausgabe auf verschiedenen Kernen */

static bool IRAM_ATTR on_alarm(gptimer_handle_t timer, const gptimer_alarm_event_data_t *edata, void *arg)
{
    (void)timer;
    (void)edata;
    watch_t *w = arg;
    uint32_t now = (uint32_t)esp_cpu_get_cycle_count();
    portENTER_CRITICAL_ISR(&s_mux);
    if (w->last_cycles) {
        uint32_t gap = (now - w->last_cycles) / s_ticks_per_us;
        if (gap > w->max_us) w->max_us = gap;
        if (gap > SK_IRQWATCH_LIMIT_US) {
            w->over++;
            if (w->n < SK_IRQWATCH_EVENTS) {
                w->gap_us[w->n] = gap;
                w->at_us[w->n] = esp_timer_get_time();
                w->n++;
            }
        }
    }
    w->last_cycles = now;
    /* Steht der andere Kern still, liest die Debug-Hilfe des Chips seine aktuelle Programmstelle. Sie
     * liegt in der Funktion, die gerade die Interrupts sperrt (oder in einem lange laufenden Interrupt). */
    int64_t t = esp_timer_get_time();
    w->last_us = t;
    for (int other = 0; other < portNUM_PROCESSORS; other++) {
        watch_t *o = &s_watch[other];
        if (o == w || !o->last_us || t - o->last_us < SK_IRQWATCH_SAMPLE_US || o->npc >= SK_IRQWATCH_PCS) continue;
        uint32_t pc = REG_READ(other ? ASSIST_DEBUG_CORE_1_RCD_PDEBUGPC_REG : ASSIST_DEBUG_CORE_0_RCD_PDEBUGPC_REG);
        if (!o->npc || o->pc[o->npc - 1] != pc) o->pc[o->npc++] = pc;
        /* Sehr lange Sperre: Die Programmstelle allein (z. B. memcpy) verrät den Aufrufer nicht. Auf dem
         * Stack liegen die gesicherten Rücksprungadressen der aufrufenden Funktionen – grob gefiltert nach
         * Werten, die in einen Codebereich zeigen (einzelne Fehltreffer möglich). */
        if (!o->ncall && t - o->last_us >= SK_IRQWATCH_DEEP_US) {
            uint32_t sp = REG_READ(other ? ASSIST_DEBUG_CORE_1_RCD_PDEBUGSP_REG : ASSIST_DEBUG_CORE_0_RCD_PDEBUGSP_REG);
            if (is_ram(sp) && is_ram(sp + SK_IRQWATCH_STACK * 4) && !(sp & 3)) {
                const volatile uint32_t *stack = (const volatile uint32_t *)sp;
                for (int i = 0; i < SK_IRQWATCH_STACK && o->ncall < SK_IRQWATCH_CALLERS; i++) {
                    uint32_t v = stack[i];
                    if (is_code(v) && !(v & 1)) o->call[o->ncall++] = v;
                }
                if (!o->ncall) o->ncall = 1, o->call[0] = 0; /* nichts gefunden, nicht erneut suchen */
            }
        }
    }
    portEXIT_CRITICAL_ISR(&s_mux);
    return false;
}

/* Läuft einmal je Kern: Der Interrupt eines Timers wird auf dem Kern angelegt, der ihn einrichtet. */
static void start_task(void *arg)
{
    int core = (int)(intptr_t)arg;
    gptimer_handle_t t = NULL;
    const gptimer_config_t cfg = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000,
    };
    const gptimer_alarm_config_t alarm = {
        .alarm_count = SK_IRQWATCH_PERIOD_US,
        .reload_count = 0,
        .flags.auto_reload_on_alarm = true,
    };
    const gptimer_event_callbacks_t cbs = {.on_alarm = on_alarm};
    if (gptimer_new_timer(&cfg, &t) != ESP_OK || gptimer_set_alarm_action(t, &alarm) != ESP_OK ||
        gptimer_register_event_callbacks(t, &cbs, &s_watch[core]) != ESP_OK || gptimer_enable(t) != ESP_OK ||
        gptimer_start(t) != ESP_OK) {
        ESP_LOGW(TAG, "Kern %d: Timer startet nicht", core);
    } else {
        s_timer[core] = t;
    }
    vTaskDelete(NULL);
}

void sk_irqwatch_enable(bool on)
{
    static bool created;
    if (on == s_on) return;
    s_on = on;
    if (!created) {
        if (!on) return;
        created = true;
        s_ticks_per_us = esp_rom_get_cpu_ticks_per_us();
        PERIPH_RCC_ATOMIC() {
            assist_debug_ll_enable_bus_clock(0, true);
        }
        for (int core = 0; core < portNUM_PROCESSORS; core++) assist_debug_ll_enable_pc_recording(core, true);
        for (int core = 0; core < portNUM_PROCESSORS; core++) {
            xTaskCreatePinnedToCore(start_task, "irqwatch", 3072, (void *)(intptr_t)core, 10, NULL, core);
        }
    } else {
        if (on) { /* erst alle alten Zeitstempel vergessen, sonst gälte die Pause als Lücke */
            portENTER_CRITICAL(&s_mux);
            memset(s_watch, 0, sizeof s_watch);
            portEXIT_CRITICAL(&s_mux);
        }
        for (int core = 0; core < portNUM_PROCESSORS; core++) {
            if (!s_timer[core]) continue;
            if (on) gptimer_start(s_timer[core]);
            else gptimer_stop(s_timer[core]);
        }
    }
    if (on) ESP_LOGW(TAG, "Interruptsperren werden gemessen (Grenze %d µs)", SK_IRQWATCH_LIMIT_US);
    else ESP_LOGW(TAG, "Interruptmessung aus");
}

void sk_irqwatch_report(void)
{
    if (!s_on) return;
    int64_t now = esp_timer_get_time();
    for (int core = 0; core < portNUM_PROCESSORS; core++) {
        watch_t copy;
        portENTER_CRITICAL(&s_mux); /* kurz: nur kopieren und zurücksetzen */
        copy = s_watch[core];
        s_watch[core].max_us = 0;
        s_watch[core].over = 0;
        s_watch[core].n = 0;
        s_watch[core].npc = 0;
        s_watch[core].ncall = 0;
        portEXIT_CRITICAL(&s_mux);
        if (copy.ncall) {
            char calls[SK_IRQWATCH_CALLERS * 11 + 1];
            int k = 0;
            for (uint32_t i = 0; i < copy.ncall; i++) k += snprintf(calls + k, sizeof calls - (size_t)k, " %08lx", (unsigned long)copy.call[i]);
            ESP_LOGW(TAG, "Kern %d lange still, Stack (addr2line):%s", core, calls);
        }
        if (copy.npc) {
            char pcs[SK_IRQWATCH_PCS * 11 + 1];
            int k = 0;
            for (uint32_t i = 0; i < copy.npc; i++) k += snprintf(pcs + k, sizeof pcs - (size_t)k, " %08lx", (unsigned long)copy.pc[i]);
            ESP_LOGW(TAG, "Kern %d stand still bei (addr2line):%s", core, pcs);
        }
        if (!copy.over) continue;
        char line[160];
        int len = 0;
        for (uint32_t i = 0; i < copy.n && len < (int)sizeof line - 24; i++) {
            len += snprintf(line + len, sizeof line - (size_t)len, " %lu µs (vor %lld ms)", (unsigned long)copy.gap_us[i],
                            (now - copy.at_us[i]) / 1000);
        }
        ESP_LOGW(TAG, "Kern %d: %lu× Interrupts > %d µs gesperrt, max. %lu µs:%s", core, (unsigned long)copy.over,
                 SK_IRQWATCH_LIMIT_US, (unsigned long)copy.max_us, line);
    }
}

/* Ein blockierter Task hat seine Register auf dem eigenen Stack gesichert; das erste Feld seines
 * Steuerblocks (TCB) zeigt dorthin (pxTopOfStack). Von dort aufwärts liegen die Rahmen der Aufrufer –
 * ohne Rahmenzeiger lässt sich die Kette nicht sicher abgehen, also wie oben alles ausgeben, was
 * nach Code-Adresse aussieht (die ersten Treffer sind die innersten Aufrufe). */
void sk_irqwatch_task_stack(const char *task_name)
{
    TaskHandle_t t = xTaskGetHandle(task_name);
    if (!t) {
        ESP_LOGW(TAG, "Task %s nicht gefunden", task_name);
        return;
    }
    const uint32_t *sp = *(const uint32_t *const *)t; /* pxTopOfStack */
    char line[24 * 9 + 1];
    int n = 0, len = 0;
    for (int i = 0; i < 256 && n < 24; i++) {
        uint32_t v = sp[i];
        if (is_code(v) && !(v & 1)) {
            len += snprintf(line + len, sizeof line - (size_t)len, " %08lx", (unsigned long)v);
            n++;
        }
    }
    line[len] = 0;
    ESP_LOGW(TAG, "Task %s hängt (Zustand %d), Stack (addr2line):%s", task_name, (int)eTaskGetState(t), line);
}
