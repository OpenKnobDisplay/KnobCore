/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Messzähler für den Simulator (nur mit -DKNOB_SIM_PROF=ON): LVGL ruft an jedem markierten
 * Funktionsanfang und -ende sim_prof_begin/end auf. Jede Sekunde steht auf stderr, welche
 * Funktionen wie oft liefen und wie viel Zeit sie *selbst* (ohne Unteraufrufe) brauchten –
 * ähnlich wie cProfile in Python.
 */
#ifndef SIM_PROF_H
#define SIM_PROF_H

void sim_prof_begin(const char *name);
void sim_prof_end(const char *name);
void sim_prof_trace_reset(void); /* Ablaufschritt echo: Aufrufer wieder neu ausgeben */
void sim_prof_invalidated(int x1, int y1, int x2, int y2); /* aus dem Ereignis INVALIDATE_AREA */

#define LV_PROFILER_BEGIN          sim_prof_begin(__func__)
#define LV_PROFILER_END            sim_prof_end(__func__)
#define LV_PROFILER_BEGIN_TAG(tag) sim_prof_begin(tag)
#define LV_PROFILER_END_TAG(tag)   sim_prof_end(tag)

#endif
