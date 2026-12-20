/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * sk_irqwatch.h – Interruptsperren messen (Fehlersuche, siehe sk_irqwatch.c).
 */
#pragma once

#include <stdbool.h>

/** Messung ein/aus: je Kern ein 100-µs-Timer, der Lücken zwischen seinen Interrupts misst
 *  (beim ersten Einschalten angelegt, kostet eingeschaltet etwa 1–2 % Rechenzeit). */
void sk_irqwatch_enable(bool on);

/** Lücken über der Grenze seit dem letzten Aufruf ins Log schreiben (z. B. jede Sekunde). */
void sk_irqwatch_report(void);

/** Hänger suchen: mögliche Rücksprungadressen auf dem Stack eines wartenden Tasks ausgeben
 *  (für addr2line, wie bei langen Sperren). Funktioniert ohne „Debug“. */
void sk_irqwatch_task_stack(const char *task_name);
