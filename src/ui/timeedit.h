#ifndef DAW_UI_TIMEEDIT_H
#define DAW_UI_TIMEEDIT_H

#include <stddef.h>
#include <stdint.h>

#include "engine/automation.h"
#include "engine/edit.h"
#include "engine/model.h"

/* A time selection's edits past the clips' (ui/arrange/arrange.h's
 * daw_arr_range_*): the automation and the tempo copied and pasted with
 * a range, the automation cleared with it, and time itself taken out of
 * the song or put in (Ableton's Delete Time and Insert Silence) -- the
 * clips, the automation, the tempo, the markers and the song's length
 * after it moving. No drawing: the screen's range_view.c calls these,
 * the suites check them. Every edit is inside a command, so it undoes
 * whole.
 *
 * The lines outside what's edited are kept: a lane gets a point at each
 * edge holding its old value there (a jump where the new one differs),
 * the tempo a point after a pasted stretch going on as before. A curved
 * segment cut by an edge keeps its curve over what's left of it, so it
 * bends a little differently; a ramp into a stretch ends at the
 * stretch's tempo. Meters stay the ruler's: a pasted stretch takes only
 * the tempo, the points there carrying a meter change kept. A tempo
 * point restarts its bars (tempo.h), so an edge off a bar line makes a
 * short bar. */

/* --- the clipboard's automation ---------------------------------------- */

/* one lane's stretch: its parameter, its points from the range's start
 * (the first at 0, the last at the range's length: the line at its
 * edges) */
typedef struct {
  uint8_t kind; /* DAW_AUTO_KIND */
  uint32_t device, param;
  DAW_AUTO_POINT *points;
  size_t n;
  uint8_t by_id; /* the lane's (automation.h): a placeholder's, by id */
} DAW_TIME_ENV;

/* the stretches of t's lanes with points over [a, b): *out (NULL for
 * none) and *count, freed with daw_time_env_free; 0 out of memory (nothing
 * kept) */
int daw_time_env_copy(const DAW_TRACK *track, int64_t a, int64_t b,
                      DAW_TIME_ENV **out, size_t *count);
void daw_time_env_free(DAW_TIME_ENV *env, size_t count);
/* the stretches onto `track`'s lanes over [at, at + length] (made where
 * `track` has none: its mixer's always, a device's only when the device is
 * `track`'s), inside a command; 0 out of memory */
int daw_time_env_paste(DAW_HISTORY *history, const DAW_PROJECT *project,
                       DAW_TRACK *track, const DAW_TIME_ENV *env, size_t count,
                       int64_t length, int64_t at);
/* t's lanes with points in [a, b] cleared there: a straight line from
 * the value at a to the one at b, inside a command; 0 out of memory */
int daw_time_env_clear(DAW_HISTORY *history, DAW_TRACK *track, int64_t a,
                       int64_t b);

/* --- the clipboard's tempo --------------------------------------------- */

/* the tempo's points over [a, b) from a: the first the tempo at a (a
 * ramp's value there, ramping on), freed with daw_time_tempo_free; 0
 * out of memory */
typedef struct {
  DAW_TEMPO_SEG *points; /* .tick from the range's start; no steps */
  size_t n;
} DAW_TIME_TEMPO;

int daw_time_tempo_copy(const DAW_PROJECT *project, int64_t a, int64_t b,
                        DAW_TIME_TEMPO *out);
void daw_time_tempo_free(DAW_TIME_TEMPO *tempo);
/* the tempo over [at, at + length) the copied one, inside a command:
 * the tempo after it as before (a point at its end), the meters there
 * kept; 0 out of memory */
int daw_time_tempo_paste(DAW_HISTORY *history, DAW_PROJECT *project,
                         const DAW_TIME_TEMPO *tempo, int64_t length,
                         int64_t at);

/* --- time ---------------------------------------------------------------- */

/* the curve whose bend over a segment is curve's over [u0, u1] of it
 * (0..1): what a cut leaves of a segment -- curve itself where that's
 * exact (from a bend up's start, to a bend down's end), else the one
 * through the piece's ends and middle */
float daw_time_sub_curve(float curve, double u0, double u1);

/* [a, b) taken out of the song, on every track: what starts after it
 * moves back to a -- clips (a take lane's too), the automation, the
 * tempo, the markers, the loop brace -- what was in it gone (a marker
 * there to a, a loop inside it off), the song shorter by it.
 * Inside a command; 0 out of memory. */
int daw_time_delete(DAW_HISTORY *history, DAW_PROJECT *project, int64_t a,
                    int64_t b);
/* length ticks of silence put in at at, on every track: a clip over at
 * split there, what starts from at on moved later (the loop brace's ends
 * too), the automation and
 * the tempo held at their values at at across it. Inside a command; 0
 * out of memory. */
int daw_time_insert(DAW_HISTORY *history, DAW_PROJECT *project, int64_t at,
                    int64_t length);

#endif
