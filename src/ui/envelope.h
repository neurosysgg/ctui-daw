#ifndef DAW_UI_ENVELOPE_H
#define DAW_UI_ENVELOPE_H

#include "engine/automation.h"
#include "engine/edit.h"
#include "engine/model.h"

/* The Arrangement's automation (d5c, Ableton's automation mode): each
 * track's lane shows one of its envelopes over its clips -- the one
 * shown (DAW_ENVELOPE.shown), its mixer's volume by default -- and the
 * keys and the mouse edit its points there. No drawing: the screen
 * draws it, the suites check it. Every edit is inside a command
 * (daw_edit_begin .. end): the points are touched first, so it undoes
 * whole. */

/* the envelope track t shows (made, its mixer's volume, when none is);
 * NULL out of memory */
DAW_ENVELOPE *daw_ui_env_shown(DAW_TRACK *t);
/* e the one t shows (the others not) */
void daw_ui_env_show(DAW_TRACK *t, DAW_ENVELOPE *e);
/* the next / previous of t's envelopes with points (dir 1 / -1), after
 * its mixer's volume and pan, shown; the one shown */
DAW_ENVELOPE *daw_ui_env_cycle(const DAW_PROJECT *p, DAW_TRACK *t, int dir);

/* "Mixer: volume", "Mixer: send B", "Synth: cutoff" ("?" for a device
 * gone) */
void daw_ui_env_label(const DAW_PROJECT *p, const DAW_TRACK *t,
                      const DAW_ENVELOPE *e, char *buf, size_t cap);
/* its value (0..1) at tick: the lane's, or (no points) the knob's */
double daw_ui_env_value(const DAW_PROJECT *p, const DAW_TRACK *t,
                        const DAW_ENVELOPE *e, int64_t tick);
/* a value (0..1) as the parameter's text ("2.40 kHz", "-6.0 dB") */
void daw_ui_env_text(const DAW_PROJECT *p, const DAW_TRACK *t,
                     const DAW_ENVELOPE *e, double value, char *buf,
                     size_t cap);

/* a lane of h rows drawn in quarter rows (braille's 4 dots a cell): the
 * dot row (0 the top) value lies on, and the value of dot row y */
int daw_ui_env_dot(double value, int h);
double daw_ui_env_dot_value(int y, int h);

/* the point at a column of zoom ticks from tick (its first), -1 none:
 * the nearest of those in the column */
int daw_ui_env_point_at(const DAW_ENVELOPE *e, int64_t tick, int64_t zoom);

/* --- edits: inside a command ------------------------------------------- */

/* a point at tick (value 0..1): its index, -1 out of memory */
int daw_ui_env_add(DAW_HISTORY *h, DAW_ENVELOPE *e, int64_t tick, float value);
/* the point at tick out if there's one there, else one in at the lane's
 * value there (value: the knob's when the lane is empty); 1 added, 0
 * taken out, -1 out of memory */
int daw_ui_env_toggle(DAW_HISTORY *h, DAW_ENVELOPE *e, int64_t tick,
                      float value);
void daw_ui_env_remove(DAW_HISTORY *h, DAW_ENVELOPE *e, size_t at);
/* point at moved to tick and value (clamped between its neighbours: a
 * point never passes another); its index */
int daw_ui_env_move(DAW_HISTORY *h, DAW_ENVELOPE *e, size_t at, int64_t tick,
                    float value);
/* the segment after point at bent to curve (-1..1) */
void daw_ui_env_curve(DAW_HISTORY *h, DAW_ENVELOPE *e, size_t at, float curve);
/* the points in [from, to) out */
void daw_ui_env_clear(DAW_HISTORY *h, DAW_ENVELOPE *e, int64_t from,
                      int64_t to);
/* thinned (daw_env_thin, a 1 % tolerance): how many went */
size_t daw_ui_env_thin(DAW_HISTORY *h, DAW_ENVELOPE *e);

#endif
