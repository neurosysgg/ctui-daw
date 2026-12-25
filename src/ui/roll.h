#ifndef DAW_UI_ROLL_H
#define DAW_UI_ROLL_H

#include <stddef.h>
#include <stdint.h>

#include "engine/edit.h"
#include "engine/model.h"
#include "engine/scale.h"
#include "ui/arrange/arrange.h"

/* The piano roll (d3c; Ableton's MIDI note editor): a clip's notes,
 * pitches down a row each (the highest at the top), time across in the
 * clip's own view. No drawing: screen/roll_view.c draws it, the suites
 * check this -- the view, what a cell hits, the selection, and the
 * notes' edits as commands.
 *
 * Every edit touches the clip's notes array once (a data step: undo and
 * redo whole) and keeps Ableton's rule for a pitch: notes moved, made or
 * grown onto others of the same pitch shorten the one they start inside
 * and take out those they cover the start of. Times are ticks from the
 * clip's start; a note before it or past its end is kept, drawn dim and
 * not played (arrange.h's window). */

#define DAW_ROLL_KEYS_W 5 /* the keyboard's columns, left of the grid */

typedef struct {
  DAW_ARR_VIEW time; /* zoom and left (ticks from the clip's start) */
  int top;           /* the pitch at the first row */
} DAW_ROLL_VIEW;

/* the whole clip across cols columns (the zoom a power of two of the
 * arrangement's steps), its notes' pitches centred in rows (C3's octave
 * for an empty clip) */
void daw_roll_view_init(DAW_ROLL_VIEW *view, const DAW_CLIP *clip, int rows,
                        int cols);
int daw_roll_row_pitch(const DAW_ROLL_VIEW *view, int row);
int daw_roll_pitch_row(const DAW_ROLL_VIEW *view, int pitch);
/* scrolled so (pitch, tick) is in view, a row / 2 columns from the edges
 * when there's room; the top kept in 0..127 */
void daw_roll_reveal(DAW_ROLL_VIEW *view, int pitch, int64_t tick, int rows,
                     int cols);
/* pitch's name ("C3", "F#4": C3 is 60, Ableton's) and whether it's a
 * black key */
void daw_roll_name(int pitch, char *buf, size_t len);
int daw_roll_black(int pitch);

/* --- the selection ------------------------------------------------------- */

/* a flag a note, by index (as many as the clip has: daw_roll_sel_fit
 * after an edit; edits keep it in step with the notes they move) */
typedef struct {
  uint8_t *on;
  size_t n, cap;
} DAW_ROLL_SEL;

/* `count` flags, the new ones off; 0 out of memory */
int daw_roll_sel_fit(DAW_ROLL_SEL *sel, size_t count);
void daw_roll_sel_clear(DAW_ROLL_SEL *sel);
void daw_roll_sel_free(DAW_ROLL_SEL *sel);
size_t daw_roll_sel_count(const DAW_ROLL_SEL *sel);

/* --- hits ---------------------------------------------------------------- */

/* the note of pitch covering tick (start <= tick < end), -1 none; the
 * latest starting when they overlap */
int daw_roll_note_at(const DAW_CLIP *clip, int pitch, int64_t tick);

typedef enum {
  DAW_ROLL_HIT_NONE,
  DAW_ROLL_HIT_EMPTY,      /* a cell with no note */
  DAW_ROLL_HIT_NOTE,       /* a note's body: moves it */
  DAW_ROLL_HIT_NOTE_START, /* its first column (3+ wide): trims it */
  DAW_ROLL_HIT_NOTE_END,   /* its last (2+ wide): resizes it */
} DAW_ROLL_HIT_KIND;

typedef struct {
  DAW_ROLL_HIT_KIND kind;
  int note, pitch;
  int64_t tick; /* the column's left edge, from the clip's start */
} DAW_ROLL_HIT;

/* what's at (row, col) of the grid (the keyboard's columns not counted) */
DAW_ROLL_HIT daw_roll_hit(const DAW_CLIP *clip, const DAW_ROLL_VIEW *view,
                          int row, int col);

/* --- edits: inside a command ------------------------------------------- */

/* a note (length >= 1, pitch 0..127, velocity 0..1): its index, -1 out of
 * memory; the selection then the new note alone (select), or none */
int daw_roll_add(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                 int64_t start, int64_t length, int pitch, float velocity,
                 int select);
/* the notes in a rubber band -- starting before t1, ending after t0, of
 * pitches p0 .. p1 (either way round) -- selected over what's on in base
 * (NULL: nothing); the number selected */
size_t daw_roll_band(const DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                     const DAW_ROLL_SEL *base, int64_t t0, int64_t t1, int p0,
                     int p1);
/* the notes selected copied into a clip of their own, in order, their
 * curves with them, starts from the first's (daw_clip_free()d by the
 * caller); NULL with none or out of memory */
DAW_CLIP *daw_roll_copy(const DAW_CLIP *clip, const DAW_ROLL_SEL *sel);
/* copies of board's notes (daw_roll_copy's) and their curves from tick at
 * of `clip`, selected instead */
int daw_roll_paste(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                   const DAW_CLIP *board, int64_t at);
/* the notes selected taken out */
int daw_roll_remove(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel);
/* the notes selected dt ticks along and `pitch_delta` semitones up (both
 * clamped as a block: none past 0..127, none moved before the clip's start --
 * a note already before it goes no further); 0 if nothing moved */
int daw_roll_move(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                  int64_t dt, int pitch_delta);
/* the same in a key (engine/scale.h's, a locked roll's): each selected
 * note steps degrees of root's scale up (> 0) or down -- one out of key
 * takes its first step to the next pitch in key -- none past 0..127 (the
 * block's steps are then none); 0 if nothing moved */
int daw_roll_move_key(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                      int64_t dt, int steps, int root, int scale);
/* the notes selected out of key onto the nearest pitch in it (Ableton's
 * Fit to Scale; below on a tie): how many moved */
int daw_roll_fit_key(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                     int root, int scale);
/* their ends moved by `delta` (each at least min long), their starts by `delta`
 * (their ends where they were) */
int daw_roll_resize(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                    int64_t delta, int64_t min);
int daw_roll_trim(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                  int64_t delta, int64_t min);
/* their velocities set to `value`, or moved by `value` when relative (0..1
 * kept) */
int daw_roll_velocity(DAW_HISTORY *history, DAW_CLIP *clip,
                      const DAW_ROLL_SEL *sel, float value, int relative);
/* copies of the notes selected right after them (the span they cover:
 * first start to last end), the copies selected instead */
int daw_roll_duplicate(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel);
/* their starts onto the grid's nearest lines (ticks a step, from the
 * clip's start; a 16th Ableton's ctrl+U) */
int daw_roll_quantize(DAW_HISTORY *history, DAW_CLIP *clip, DAW_ROLL_SEL *sel,
                      int64_t step);

/* --- a clip's controller lanes (the MIDI update's m2; model.h's
 * DAW_CLIP_CTL), rollctl.c ------------------------------------------------
 * The panel under the notes shows the velocities or one lane; a lane is
 * edited as an envelope (ui/envelope.h's edits, with no history of their
 * own) and stored back into the clip, its points touched once. */

typedef struct {
  uint8_t kind;    /* DAW_EV_* */
  uint16_t number; /* a CC's, an RPN's or NRPN's number */
} DAW_ROLL_LANE;

/* the lanes `clip` has, in its order, into out (at most max): how many */
int daw_roll_lanes(const DAW_CLIP *clip, DAW_ROLL_LANE *out, int max);
/* "Bend", "Pressure", "Program", "CC 74 Cutoff", "CC 20", "CC14 1 Mod
 * wheel"; short: what fits the keyboard's 4 columns ("Bend", "Prs",
 * "Prg", "CC74"); an RPN "RPN 0 Bend range" ("R0"), an NRPN "NRPN 1234
 * (9:82)" -- its number's MSB:LSB -- ("N1234") */
void daw_roll_lane_name(DAW_ROLL_LANE lane, int brief, char *buf, size_t len);
/* a value (0..1) as the lane sends it: "64", "-8192" .. "+8191", "9"; an
 * RPN's or NRPN's its data entry, the MSB ("12") with the LSB after it
 * where that's not 0 ("64:5") */
void daw_roll_lane_text(DAW_ROLL_LANE lane, double value, char *buf,
                        size_t len);
/* a lane as typed: a CC's number ("74", "cc 74"), "cc14 1", "rpn 0",
 * "nrpn 1234" or "nrpn 9:82" (its number's MSB:LSB); 0 none of those */
int daw_roll_lane_parse(const char *text, DAW_ROLL_LANE *out);
/* the new-lane menu's lanes, in order: bend, pressure, program, then the
 * common CCs (mod wheel 1 ... cutoff 74 ...); `count` of them */
const DAW_ROLL_LANE *daw_roll_lane_menu(int *count);
/* the lane's points as an envelope's (`env` zeroed first; its points the
 * caller's to free): 0 out of memory */
int daw_roll_lane_env(const DAW_CLIP *clip, DAW_ROLL_LANE lane,
                      DAW_ENVELOPE *env);
/* e's points as the lane (c's points touched first: one undo step);
 * 0 out of memory, the lane as it was */
int daw_roll_lane_store(DAW_HISTORY *history, DAW_CLIP *clip,
                        DAW_ROLL_LANE lane, const DAW_ENVELOPE *env);
/* a new lane's value: a bend's rest, else 0 */
float daw_roll_lane_rest(DAW_ROLL_LANE lane);

/* --- the SysEx lane (m5c; model.h's DAW_CLIP_SYSEX), rollctl.c -----------
 * DAW_ROLL_LANE {DAW_EV_SYSEX, 0}: listed after the controllers' when the
 * clip has any, in the new-lane menu after the program; its messages are
 * markers, put in from a .syx, moved and deleted, never edited byte by
 * byte. */

/* message i as its marker says it: its maker and length, "41 12B" */
void daw_roll_sysex_label(const DAW_CLIP *clip, size_t i, char *buf,
                          size_t len);
/* ... and as the status line does: "SysEx 41, 12 bytes: F0 41 10 .. F7"
 * (its first bytes) */
void daw_roll_sysex_text(const DAW_CLIP *clip, size_t i, char *buf, size_t len);
/* `count` messages (bytes + at[k], len[k] each: a .syx's) into `clip` from
 * tick on, one command's: the first at tick, each next once the one before
 * has gone at DIN's rate (3125 bytes a second) and gap_ms after it, on the
 * tempo map (`clip`'s start on it); how many, -1 out of memory (`clip`'s
 * touched first) */
int daw_roll_sysex_put(DAW_HISTORY *history, DAW_CLIP *clip, int64_t tick,
                       const uint8_t *bytes, const size_t *at,
                       const size_t *len, size_t count,
                       const DAW_TEMPO_MAP *tempo_map, uint32_t rate,
                       double gap_ms);
/* message i to tick (not before the clip's start): its index now */
size_t daw_roll_sysex_move(DAW_HISTORY *history, DAW_CLIP *clip, size_t i,
                           int64_t tick);
void daw_roll_sysex_remove(DAW_HISTORY *history, DAW_CLIP *clip, size_t i);

/* --- a note's expressions (m7 e4; model.h's DAW_NOTE_EXPR), rollctl.c ---
 * DAW_ROLL_LANE {DAW_EV_EXPR, dim}: one note's curve of a dimension, the
 * note the one selected alone, else the one at the cursor. Listed after
 * the SysEx when any note has a curve of it, in the new-lane menu after
 * the SysEx. Edited as an envelope like a controller's: its ticks the
 * clip's (kept to the note's span when stored), its values 0..1 -- a
 * pressure's or timbre's as they are, a pitch's +-12 semitones across
 * (+-DAW_EXPR_PITCH_MAX when a point is past 12). */

/* the note the lane shows: the one selected alone, else the one at
 * (pitch, tick); -1 none */
int daw_roll_expr_note(const DAW_CLIP *clip, const DAW_ROLL_SEL *sel, int pitch,
                       int64_t tick);
/* the curve's value at tick (the clip's) as the lane's 0..1, its rest's
 * when it has no points */
double daw_roll_expr_at(const DAW_CLIP *clip, size_t note, uint8_t dim,
                        int64_t tick);
/* ... and as the status line says it: "+2.5" semitones, "40%" */
void daw_roll_expr_text(const DAW_CLIP *clip, size_t note, uint8_t dim,
                        int64_t tick, char *buf, size_t len);
/* a step of the lane's keys (0..1): a semitone (fine an eighth) of a
 * pitch, 8 of 127 (fine 1) of the others */
float daw_roll_expr_step(const DAW_CLIP *clip, size_t note, uint8_t dim,
                         int fine);
/* the curve as an envelope (`env` zeroed first; its points the caller's to
 * free): 0 out of memory */
int daw_roll_expr_env(const DAW_CLIP *clip, size_t note, uint8_t dim,
                      DAW_ENVELOPE *env);
/* e's points as the curve (the clip's notes and curves touched first: one
 * undo step), their ticks kept to the note's span; 0 out of memory, the
 * curve as it was */
int daw_roll_expr_store(DAW_HISTORY *history, DAW_CLIP *clip, size_t note,
                        uint8_t dim, const DAW_ENVELOPE *env);

#endif
