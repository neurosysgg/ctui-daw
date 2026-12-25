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

/* the envelope `track` shows -- when none is, the first with points
 * (shown from then on), else its mixer's volume (made); NULL out of
 * memory */
DAW_ENVELOPE *daw_ui_env_shown(DAW_TRACK *track);
/* `env` the one `track` shows (the others not) */
void daw_ui_env_show(DAW_TRACK *track, DAW_ENVELOPE *env);
/* the next / previous of t's envelopes with points (dir 1 / -1), after
 * its mixer's volume and pan, shown; the one shown */
DAW_ENVELOPE *daw_ui_env_cycle(const DAW_PROJECT *project, DAW_TRACK *track,
                               int dir);

/* a lane track t can show (the lane menu's, Ableton's chooser under the
 * track's name): its mixer's parameter or one of its devices', the
 * envelope there now (NULL: none yet) */
typedef struct {
  uint8_t kind;    /* DAW_AUTO_KIND */
  uint32_t device; /* its id; 0 the mixer's */
  uint32_t param;
  uint32_t group; /* 0 the mixer, 1 + the device's place among t's */
  DAW_ENVELOPE *env;
} DAW_UI_ENV_TARGET;
/* t's lanes into out (cap of them): the mixer's volume, pan and a send
 * per return track, then each device's automatable parameters in the
 * chain's order (a rack's insides after it; the hidden ones only with
 * points); how many there are (more than cap: the rest left out) */
size_t daw_ui_env_targets(const DAW_PROJECT *project, DAW_TRACK *track,
                          DAW_UI_ENV_TARGET *out, size_t cap);
/* g's lane the one `track` shows (made, empty, when it has none); NULL out of
 * memory */
DAW_ENVELOPE *daw_ui_env_pick(DAW_TRACK *track,
                              const DAW_UI_ENV_TARGET *target);

/* how many of t's envelopes have points; *at e's place among them
 * (from 1, 0 when it has none) -- the header's "2/3" */
int daw_ui_env_moving(const DAW_TRACK *track, const DAW_ENVELOPE *env, int *at);
/* a plugin's parameters with points on t's lanes put among its knobs
 * (its panel), as Ableton shows what's automated -- not a small plugin's
 * still showing all of them; how many were added */
int daw_ui_env_knobs(const DAW_PROJECT *project, DAW_TRACK *track);

/* "Mixer: volume", "Mixer: send B", "Synth: cutoff" ("?" for a device
 * gone) */
void daw_ui_env_label(const DAW_PROJECT *project, const DAW_TRACK *track,
                      const DAW_ENVELOPE *env, char *buf, size_t cap);
/* its value (0..1) at tick: the lane's, or (no points) the knob's */
double daw_ui_env_value(const DAW_PROJECT *project, const DAW_TRACK *track,
                        const DAW_ENVELOPE *env, int64_t tick);
/* a value (0..1) as the parameter's text ("2.40 kHz", "-6.0 dB") */
void daw_ui_env_text(const DAW_PROJECT *project, const DAW_TRACK *track,
                     const DAW_ENVELOPE *env, double value, char *buf,
                     size_t cap);

/* a lane of h rows drawn in quarter rows (braille's 4 dots a cell): the
 * dot row (0 the top) value lies on, and the value of dot row y */
int daw_ui_env_dot(double value, int h);
double daw_ui_env_dot_value(int y, int h);

/* the point at a column of zoom ticks from tick (its first), -1 none:
 * the nearest of those in the column */
int daw_ui_env_point_at(const DAW_ENVELOPE *env, int64_t tick, int64_t zoom);

/* --- edits: inside a command ------------------------------------------- */

/* a point at tick (value 0..1): its index, -1 out of memory */
int daw_ui_env_add(DAW_HISTORY *history, DAW_ENVELOPE *env, int64_t tick,
                   float value);
/* the point at tick out if there's one there, else one in at the lane's
 * value there (value: the knob's when the lane is empty); 1 added, 0
 * taken out, -1 out of memory */
int daw_ui_env_toggle(DAW_HISTORY *history, DAW_ENVELOPE *env, int64_t tick,
                      float value);
void daw_ui_env_remove(DAW_HISTORY *history, DAW_ENVELOPE *env, size_t at);
/* point at moved to tick and value (clamped between its neighbours: a
 * point never passes another); its index */
int daw_ui_env_move(DAW_HISTORY *history, DAW_ENVELOPE *env, size_t at,
                    int64_t tick, float value);
/* the segment after point at bent to curve (-1..1) */
void daw_ui_env_curve(DAW_HISTORY *history, DAW_ENVELOPE *env, size_t at,
                      float curve);
/* the segment after point at made shape (DAW_AUTO_SHAPE), its tension
 * kept */
void daw_ui_env_set_shape(DAW_HISTORY *history, DAW_ENVELOPE *env, size_t at,
                          uint8_t shape);

/* a segment's tension handle (FL's): where along it (0..1) and at what
 * value (0..1) it sits -- on the line where the tension bends it (a
 * curve's middle, a double curve's first quarter), else halfway between
 * its ends' values (a count's: steps, cycles); 0 when point at has no
 * segment after it */
int daw_ui_env_handle(const DAW_ENVELOPE *env, size_t at, double *along,
                      double *value);
/* which way more tension moves that handle: 1 up, -1 down, 0 neither (a
 * hold; a flat curve) -- so a drag can follow the pointer */
int daw_ui_env_handle_dir(const DAW_ENVELOPE *env, size_t at);
/* the segment the tick lies in: its first point, -1 none (before the
 * first point, at or after the last) */
int daw_ui_env_segment(const DAW_ENVELOPE *env, int64_t tick);

/* the points in [from, to) out */
void daw_ui_env_clear(DAW_HISTORY *history, DAW_ENVELOPE *env, int64_t from,
                      int64_t to);
/* --- a stretch of a lane (a time selection): what's outside [a, b) stays
 * to the tick, a jump at either end where the inside doesn't meet it --
 * one tick holds two points. 0 out of memory; t the lane's track, for its
 * knob's value on an empty lane. */

typedef enum {
  DAW_UI_SHAPE_RAMP_UP,
  DAW_UI_SHAPE_RAMP_DOWN,
  DAW_UI_SHAPE_TRIANGLE,
  DAW_UI_SHAPE_SINE,
  DAW_UI_SHAPE_SAW,
  DAW_UI_SHAPE_SQUARE,
  DAW_UI_SHAPES
} DAW_UI_SHAPE;
/* its menu's name */
const char *daw_ui_shape_name(DAW_UI_SHAPE shape);

/* the points of [a, b) gone, the line held at either end */
int daw_ui_env_cut(DAW_HISTORY *history, const DAW_PROJECT *project,
                   const DAW_TRACK *track, DAW_ENVELOPE *env, int64_t a,
                   int64_t b);
/* [a, b) one cycle of a shape over the lane's whole travel (Ableton's) */
int daw_ui_env_shape(DAW_HISTORY *history, const DAW_PROJECT *project,
                     const DAW_TRACK *track, DAW_ENVELOPE *env, int64_t a,
                     int64_t b, DAW_UI_SHAPE shape);
/* [a, b) moved by delta of the travel (REAPER's razor trim) */
int daw_ui_env_trim(DAW_HISTORY *history, const DAW_PROJECT *project,
                    const DAW_TRACK *track, DAW_ENVELOPE *env, int64_t a,
                    int64_t b, float delta);

/* a stretch copied out: its points from 0, its length */
typedef struct {
  DAW_AUTO_POINT *points;
  size_t n;
  int64_t length;
} DAW_UI_ENV_BOARD;
void daw_ui_env_board_free(DAW_UI_ENV_BOARD *board);
int daw_ui_env_copy(const DAW_PROJECT *project, const DAW_TRACK *track,
                    const DAW_ENVELOPE *env, int64_t a, int64_t b,
                    DAW_UI_ENV_BOARD *out);
/* the board over [at, at + its length) */
int daw_ui_env_paste(DAW_HISTORY *history, const DAW_PROJECT *project,
                     const DAW_TRACK *track, DAW_ENVELOPE *env,
                     const DAW_UI_ENV_BOARD *board, int64_t at);

/* thinned (daw_env_thin, a 1 % tolerance): how many went */
size_t daw_ui_env_thin(DAW_HISTORY *history, DAW_ENVELOPE *env);

/* --- recording a move (d5c3) ------------------------------------------ *
 *
 * A parameter moved while recording with the automation armed writes a
 * stretch into its lane at the playhead: what was there from the first
 * write to the last replaced; the lane played as the hand moves it
 * meanwhile (off), then on again, going back to its old line after the
 * stretch (a point there) when it had one, the stretch thinned. */

typedef struct {
  DAW_ENVELOPE *e; /* NULL: none being written */
  int had, was_off;
  int64_t from, last;
  DAW_AUTO_POINT *old; /* the lane as it was: its line to go back to */
  size_t n_old;
} DAW_UI_ENV_REC;

/* value (0..1) at tick into `env` -- a new stretch when `rec` has another lane
 * or the playhead went back -- the point back to the old line after it,
 * the stretch thinned as it goes; inside a command. 0 out of memory */
int daw_ui_env_rec_write(DAW_HISTORY *history, DAW_UI_ENV_REC *rec,
                         DAW_ENVELOPE *env, int64_t tick, float value);
/* the stretch ended: the lane on as it was (not a model edit) */
void daw_ui_env_rec_end(DAW_UI_ENV_REC *rec);

#endif
