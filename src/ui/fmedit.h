#ifndef DAW_UI_FMEDIT_H
#define DAW_UI_FMEDIT_H

#include "engine/model.h"

/* daw.fm's own view (d8d, Operator's display; notes/daw.md
 * "d8: the calls" 4): the algorithm drawn, boxes and lines, an operator
 * picked in it; the picked one's envelope drawn and dragged by its
 * corners; its partials (the user wave's 64 harmonics) drawn as bars and
 * painted. The filter's and the pitch envelope are picked the same way
 * (no partials). The panel's pictures (device.h's DAW_PICTURE) are the
 * same drawings, small. No drawing here: the screen draws it, the suites
 * check it. The edits change the device's parameters only; the caller
 * wraps them in a command (daw_edit_touch_params first) and sends the
 * changed ones live. */

/* what's picked: an operator A-D, or one of the voice's envelopes */
enum { DAW_UI_FM_FENV = 4, DAW_UI_FM_PENV, DAW_UI_FM_TARGETS };

int daw_ui_fm_is(const DAW_DEVICE *device);
/* "A" .. "D", "Filter", "Pitch" */
const char *daw_ui_fm_target_name(int target);
/* the target a knob is part of (an operator's, an envelope's), -1 */
int daw_ui_fm_target_of(const DAW_DEVICE *device, uint32_t param);
/* the target a matrix source's view stands for (the two envelopes), -1 */
int daw_ui_fm_source_target(const DAW_DEVICE *device, int value);

/* --- the algorithm ------------------------------------------------------- */

/* its drawing: rows of cells, each a glyph (a box's bracket or letter, a
 * line) and what it is -- an operator's box (0-3) or a line (-1, a blank
 * "" none); carriers at the bottom joined to "out" */
#define DAW_UI_FM_ALGO_W 15
#define DAW_UI_FM_ALGO_H 9

typedef struct {
  char glyph[DAW_UI_FM_ALGO_H][DAW_UI_FM_ALGO_W][4];
  signed char op[DAW_UI_FM_ALGO_H][DAW_UI_FM_ALGO_W];
  int box_row[4], box_col[4]; /* a box's letter */
  int h;                      /* the rows it takes */
} DAW_UI_FM_ALGO;

void daw_ui_fm_algo(int algorithm, DAW_UI_FM_ALGO *algo);
/* the operator whose box is at (row, col), -1 */
int daw_ui_fm_algo_at(const DAW_UI_FM_ALGO *algo, int row, int col);
/* `row` as text (for the suites): its glyphs, blanks a space */
void daw_ui_fm_algo_row(const DAW_UI_FM_ALGO *algo, int row, char *buf,
                        size_t cap);

/* --- an envelope --------------------------------------------------------- */

/* a target's envelope as parameters (indices; end -1: an operator's
 * ends at 0), its levels' range (the pitch's -100..100 %) */
typedef struct {
  int attack, decay, release, initial, peak, sustain, end;
  int a_slope, d_slope, r_slope, loop, loop_time, repeat;
  float lo, hi;
} DAW_UI_FM_ENV;

void daw_ui_fm_env(int target, DAW_UI_FM_ENV *env);

/* its corners: the start (initial), the attack's end (peak), the decay's
 * (sustain), the release's start (sustain held) and end (end) */
enum {
  DAW_UI_FM_START,
  DAW_UI_FM_PEAK,
  DAW_UI_FM_SUSTAIN,
  DAW_UI_FM_HELD,
  DAW_UI_FM_END,
  DAW_UI_FM_CORNERS,
};

/* the drawing across w columns: the attack, decay and release each as
 * wide as its time's place between 0.1 ms and 20 s (a log scale, 1 to
 * seg columns), the sustain held DAW_UI_FM_HOLD of w between (none in
 * trigger mode); a corner's column (0..w-1) and level (0..1 of the
 * range) */
#define DAW_UI_FM_HOLD 0.2
typedef struct {
  int w;
  double seg;                  /* a segment's most columns */
  double x[DAW_UI_FM_CORNERS]; /* columns, fractions between */
  double level[DAW_UI_FM_CORNERS];
} DAW_UI_FM_SHAPE;

void daw_ui_fm_shape(const DAW_DEVICE *device, int target, int w,
                     DAW_UI_FM_SHAPE *shape);
/* its value (0..1 of the range) at column x (fractions between), as the
 * slopes bend it */
double daw_ui_fm_shape_at(const DAW_DEVICE *device, int target,
                          const DAW_UI_FM_SHAPE *shape, double x);
/* the corner nearest column x within `tolerance` columns, -1 */
int daw_ui_fm_corner_near(const DAW_UI_FM_SHAPE *shape, double x,
                          double tolerance);
/* the segment (its slope's parameter) over column x: the attack, decay
 * or release, -1 the sustain or past the end */
int daw_ui_fm_slope_at(int target, const DAW_UI_FM_SHAPE *shape, double x);

/* corner c dragged to column x and level (0..1): the time of the segment
 * ending there from x (the start and the held corner keep theirs), its
 * level (an operator's end stays 0) */
void daw_ui_fm_corner_set(DAW_DEVICE *device, int target,
                          const DAW_UI_FM_SHAPE *shape, int c, double x,
                          double level);
/* the level and the time parameters a corner moves, -1 none */
int daw_ui_fm_corner_level(int target, int c);
int daw_ui_fm_corner_time(int target, int c);

/* --- partials ------------------------------------------------------------ */

#define DAW_UI_FM_PARTIALS 64

/* operator op plays its user wave */
int daw_ui_fm_user(const DAW_DEVICE *device, int op);
/* harmonic h's (1-64) amplitude as heard: the user wave's, else the
 * wave's own recipe (a sine's first alone; the digital waves and noise:
 * their nearest recipe) */
float daw_ui_fm_partial(const DAW_DEVICE *device, int op, int h);
/* the wave the user one, its partials the wave's recipe first when it
 * wasn't: whether that changed anything */
int daw_ui_fm_make_user(DAW_DEVICE *device, int op);
/* harmonic h set (clamped 0..1); from h0 to h1 a line of them (a drag) */
void daw_ui_fm_partial_set(DAW_DEVICE *device, int op, int h, float amp);
void daw_ui_fm_partial_line(DAW_DEVICE *device, int op, int h0, float a0,
                            int h1, float a1);
/* every partial zero but the first (a sine) */
void daw_ui_fm_partials_clear(DAW_DEVICE *device, int op);

/* a cycle of operator op's wave as `count` values across (-1..1, its peak at
 * 1 as its table's is): the panel's picture; noise a fixed scatter */
void daw_ui_fm_wave(const DAW_DEVICE *device, int op, float *out, int count);

#endif
