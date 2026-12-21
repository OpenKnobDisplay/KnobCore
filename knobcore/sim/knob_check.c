/* SPDX-FileCopyrightText: 2026 SoKnob contributors
 * SPDX-License-Identifier: Apache-2.0
 */
/**
 * knob_check.c – prüft beim Bauen, dass KnobCore ohne App auskommt.
 *
 * Das Programm bindet alle Bibliotheken des Kerns vollständig (WHOLE_ARCHIVE in sim/CMakeLists.txt), aber
 * keine App und keinen Sonos-Kern. Ruft der Kern irgendwo eine Funktion der App auf, fehlt beim Binden
 * ein Symbol und der Bau bricht ab. Ausgeführt wird es nicht.
 */
#include "ui.h"

int main(void)
{
    return ui_init(NULL) ? 0 : 1;
}
