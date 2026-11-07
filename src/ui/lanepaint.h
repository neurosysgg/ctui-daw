#ifndef DAW_UI_LANEPAINT_H
#define DAW_UI_LANEPAINT_H

#include "arrange/arrange.h"

#include <stdint.h>

/* An Arrangement lane as pixels, 1:1 with the screen's: the grid, the
 * clips (a header in the track's colour, the body under it), their
 * waveforms and notes, the automation line and its points. No ctui: the
 * screen sends the result as an image (screen/lane_view.c). What isn't
 * painted stays transparent, so a group's well shows through. */

typedef struct {
  uint8_t head[3], body[3], ink[3];
} DAW_LANE_INK;

/* [a, b) of the timeline tinted: a time selection, a clip landing, a take
 * being recorded (alpha 0..255) */
typedef struct {
  int64_t a, b;
  uint8_t rgba[4];
} DAW_LANE_TINT;

#define DAW_LANE_TINTS 3

typedef struct {
  const DAW_PROJECT *p;
  const DAW_ARR_VIEW *view;
  const DAW_ARR_LANE *lane;
  const DAW_CLIP *selected;
  int w, h;             /* the whole lane's px */
  int cw, ch;           /* a cell's px */
  int y0, vis_h;        /* the rows painted: [y0, y0 + vis_h) of the lane */
  const uint8_t *lines; /* per px: 0 none, 1 the grid's, 2 a bar's */
  DAW_LANE_INK ink, ink_sel, ink_muted;
  /* a clip with a colour of its own: its ink (selected: lit), NULL none */
  void (*clip_ink)(void *user, const DAW_CLIP *c, int selected,
                   DAW_LANE_INK *out);
  void *ink_user;
  uint8_t line_bar[4], line_fine[4];
  DAW_LANE_TINT tint[DAW_LANE_TINTS];
  /* automation: the lane to draw (NULL none), its colour; the clips
   * dimmed under it */
  const DAW_ENVELOPE *env;
  const DAW_TRACK *env_track;
  uint8_t env_ink[3];
} DAW_LANE_PAINT;

/* px columns of a timeline: the first tick of pixel x, the pixel of a tick
 * (rounded up and down, so a tick lands back on the pixel it came from) */
static inline int64_t daw_lane_px_tick(const DAW_ARR_VIEW *v, int cw, int x) {
  const int64_t d = (int64_t)x * v->zoom;
  return v->left + (d >= 0 ? (d + cw - 1) / cw : d / cw);
}
static inline int daw_lane_tick_px(const DAW_ARR_VIEW *v, int cw, int64_t t) {
  const int64_t d = (t - v->left) * cw;
  int64_t q = d / v->zoom;
  if (d % v->zoom && d < 0) {
    q--;
  }
  return q < -(1 << 24) ? -(1 << 24) : (q > (1 << 24) ? 1 << 24 : (int)q);
}

/* the value's pixel row in a lane h px high and back: 1 the top */
int daw_lane_value_y(double value, int h);
double daw_lane_y_value(int y, int h);

/* the point nearest pixel (x, y) of a lane within radius px, -1 none */
int daw_lane_point_at(const DAW_ENVELOPE *e, const DAW_ARR_VIEW *v, int cw,
                      int h, int x, int y, int radius);

/* segment at's tension handle's pixel (FL's pseudo-point: envelope.h's
 * daw_ui_env_handle): 0 none -- no segment, or one under DAW_LANE_HANDLE_PX
 * wide (its points' diamonds would cover it) */
#define DAW_LANE_HANDLE_PX 30
int daw_lane_handle_px(const DAW_ENVELOPE *e, size_t at, const DAW_ARR_VIEW *v,
                       int cw, int h, int *x, int *y);
/* the handle nearest pixel (x, y) within radius px: its segment's first
 * point, -1 none */
int daw_lane_handle_at(const DAW_ENVELOPE *e, const DAW_ARR_VIEW *v, int cw,
                       int h, int x, int y, int radius);

/* the clip of t at pixel x, its index, -1 none; *kind DAW_ARR_HIT_CLIP or,
 * within a few pixels of an edge, its _START or _END (a thin clip's edges
 * a third of it each, one under 4 px none: it can still be moved). The
 * later clip where two share the pixel, as daw_arr_hit's. */
int daw_lane_clip_at(const DAW_TRACK *t, const DAW_ARR_VIEW *v, int cw, int x,
                     int *kind);

/* the lowest and highest sample of [f0, f1) by the peaks' level that fits;
 * 0 where there are none */
int daw_lane_peak_range(const DAW_SAMPLE *smp, int64_t f0, int64_t f1,
                        float *lo, float *hi);

/* the same over a clip's frames, as it sounds: reversed, inverted */
int daw_lane_clip_range(const DAW_CLIP *c, int64_t f0, int64_t f1, float *lo,
                        float *hi);

/* a waveform's column: its extent, RMS and the bands' shares of it */
typedef struct {
  float lo, hi, rms;
  float band[DAW_PEAK_BANDS]; /* energy, 0..1 of the column's */
} DAW_LANE_COLUMN;
/* the same range as a column; 0 where there are no peaks */
int daw_lane_column(const DAW_SAMPLE *smp, int64_t f0, int64_t f1,
                    DAW_LANE_COLUMN *out);
int daw_lane_clip_column(const DAW_CLIP *c, int64_t f0, int64_t f1,
                         DAW_LANE_COLUMN *out);
/* its colours: the extent's by the bands (red the highs, green the mids,
 * blue the lows), the RMS span's a brighter one */
void daw_lane_column_rgb(const DAW_LANE_COLUMN *c, uint8_t outer[3],
                         uint8_t inner[3]);

/* a sample's height as drawn, -1..1: the project's vertical zoom, or its
 * log scale */
float daw_lane_wave_scale(const DAW_PROJECT *p, float v);

/* a clip's gain and fades at frame t of its n */
float daw_lane_clip_gain(const DAW_CLIP *c, int64_t t, int64_t n);

/* the lines of a timeline w px wide from its columns' (lines_col: cols of
 * daw_screen_grid_lines'), at their exact pixels; out w bytes */
void daw_lane_grid_px(const DAW_PROJECT *p, const DAW_ARR_VIEW *v,
                      DAW_ARR_GRID g, const uint8_t *lines_col, int cols,
                      int cw, int w, uint8_t *out);

/* what the lane's picture depends on, from `seed` (the view's, the grid's
 * and the tempo's): the same key, the same pixels */
uint64_t daw_lane_key(const DAW_LANE_PAINT *lp, uint64_t seed);
/* FNV-1a over n bytes, on from h */
uint64_t daw_lane_hash(uint64_t h, const void *v, size_t n);

/* lp->w x lp->vis_h px of RGBA, every pixel written */
void daw_lane_paint(const DAW_LANE_PAINT *lp, unsigned char *rgba);

#endif
