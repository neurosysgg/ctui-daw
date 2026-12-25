#ifndef DAW_UI_TEMPOLANE_H
#define DAW_UI_TEMPOLANE_H

#include "engine/edit.h"
#include "engine/model.h"

/* The Arrangement's tempo lane (Bitwig's and Logic's global tempo
 * track): under the ruler, shown or not (DAW_PROJECT.tempo_lane), the
 * tempo map's points as a line in BPM -- a ramp a slope to the next
 * point, a step a jump -- edited by the mouse and the menus. Meters
 * stay the ruler's: a point moved or made here keeps the meter there.
 * No drawing: the screen draws it (screen/tempo_view.c), the suites
 * check it. Every edit is inside a command (daw_edit_begin .. end): the
 * map's array is touched first, so it undoes whole. */

#define DAW_UI_TEMPO_ROWS 3 /* the lane's rows: 12 braille dots high */

/* the BPM the lane shows, thousandths: the points' lowest and highest, a
 * tenth of the span more each way (a span of 20 BPM at least), within
 * DAW_ARR_BPM_MIN .. MAX */
void daw_ui_tempo_range(const DAW_PROJECT *project, uint32_t *lo, uint32_t *hi);
/* the dot row (0 the top of rows * 4) bpm lies on in lo .. hi */
int daw_ui_tempo_dot(uint32_t bpm, uint32_t lo, uint32_t hi, int rows);
/* the BPM y of the way down the lane (0 its top, 1 its bottom) stands
 * for in lo .. hi: whole BPMs, fine ones hundredths */
uint32_t daw_ui_tempo_y_bpm(double y, uint32_t lo, uint32_t hi, int fine);

/* the line's BPM at tick, thousandths: a ramp's exact value between its
 * points (not its step's) */
uint32_t daw_ui_tempo_bpm_at(const DAW_PROJECT *project, int64_t tick);

/* the point in the column of zoom ticks from tick, the nearest its
 * middle; NULL none */
const DAW_TEMPO_SEG *daw_ui_tempo_point_at(const DAW_TEMPO_MAP *tempo_map,
                                           int64_t tick, int64_t zoom);

/* --- edits: inside a command ------------------------------------------- */

/* a point at tick at bpm (the meter there kept): 0 out of memory or
 * bad */
int daw_ui_tempo_add(DAW_HISTORY *history, DAW_PROJECT *project, int64_t tick,
                     uint32_t bpm_milli);
/* the point at tick `from` moved to `to` (between its neighbours: one
 * never passes another; the first stays at 0) at bpm, its meter and
 * ramp with it; where it is now, -1 none there or out of memory */
int64_t daw_ui_tempo_move(DAW_HISTORY *history, DAW_PROJECT *project,
                          int64_t from, int64_t to, uint32_t bpm_milli);
/* the point at tick out (not the first): 0 none */
int daw_ui_tempo_remove(DAW_HISTORY *history, DAW_PROJECT *project,
                        int64_t tick);
/* the point at tick ramps to the next one, or steps: 0 none there, or
 * out of memory */
int daw_ui_tempo_ramp(DAW_HISTORY *history, DAW_PROJECT *project, int64_t tick,
                      int on);

#endif
