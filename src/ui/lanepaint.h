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
  void (*clip_ink)(void *user, const DAW_CLIP *clip, int selected,
                   DAW_LANE_INK *out);
  void *ink_user;
  uint8_t line_bar[4], line_fine[4];
  DAW_LANE_TINT tint[DAW_LANE_TINTS];
  /* automation: the lane to draw (NULL none), its colour; the clips
   * dimmed under it */
  const DAW_ENVELOPE *env;
  const DAW_TRACK *env_track;
  uint8_t env_ink[3];
  /* the selected clip's fade handle being dragged (daw_lane_fade_at's
   * + 1), lit; 0 none */
  int fade_held;
} DAW_LANE_PAINT;

/* px columns of a timeline: the first tick of pixel x, the pixel of a tick
 * (rounded up and down, so a tick lands back on the pixel it came from) */
static inline int64_t daw_lane_px_tick(const DAW_ARR_VIEW *view, int cell_w,
                                       int x) {
  const int64_t delta = (int64_t)x * view->zoom;
  return view->left +
         (delta >= 0 ? (delta + cell_w - 1) / cell_w : delta / cell_w);
}
static inline int daw_lane_tick_px(const DAW_ARR_VIEW *view, int cell_w,
                                   int64_t tick) {
  const int64_t delta = (tick - view->left) * cell_w;
  int64_t q = delta / view->zoom;

  if (delta % view->zoom && delta < 0) {
    q--;
  }

  return q < -(1 << 24) ? -(1 << 24) : (q > (1 << 24) ? 1 << 24 : (int)q);
}

/* the value's pixel row in a lane h px high and back: 1 the top */
int daw_lane_value_y(double value, int h);
double daw_lane_y_value(int y, int h);

/* the point nearest pixel (x, y) of a lane within radius px, -1 none */
int daw_lane_point_at(const DAW_ENVELOPE *env, const DAW_ARR_VIEW *view,
                      int cell_w, int h, int x, int y, int radius);

/* segment at's tension handle's pixel (FL's pseudo-point: envelope.h's
 * daw_ui_env_handle): 0 none -- no segment, or one under DAW_LANE_HANDLE_PX
 * wide (its points' diamonds would cover it) */
#define DAW_LANE_HANDLE_PX 30
int daw_lane_handle_px(const DAW_ENVELOPE *env, size_t at,
                       const DAW_ARR_VIEW *view, int cell_w, int h, int *x,
                       int *y);
/* the handle nearest pixel (x, y) within radius px: its segment's first
 * point, -1 none */
int daw_lane_handle_at(const DAW_ENVELOPE *env, const DAW_ARR_VIEW *view,
                       int cell_w, int h, int x, int y, int radius);

/* the clip of `track` at pixel x, its index, -1 none; *kind DAW_ARR_HIT_CLIP
 * or, within a few pixels of an edge, its _START or _END (a thin clip's edges
 * a third of it each, one under 4 px none: it can still be moved). The later
 * clip where two share the pixel, as daw_arr_hit's. */
int daw_lane_clip_at(const DAW_TRACK *track, const DAW_ARR_VIEW *view,
                     int cell_w, int x, int *kind);

/* An audio clip's fades by the mouse (the selected clip's, in pixels): a
 * square on its body's top row where each fade ends (its length; a fade of
 * none just inside the clip's corner), and once a fade is DAW_LANE_FADE_PX
 * wide a ring on its line halfway along (its curve, dragged up or down).
 * head: the clip's header's px (the body below it to h - 1). */
#define DAW_LANE_FADE_PX 16
enum {
  DAW_LANE_FADE_IN,
  DAW_LANE_FADE_OUT,
  DAW_LANE_CURVE_IN,
  DAW_LANE_CURVE_OUT
};
typedef struct {
  int len_x, len_y;     /* the length's square */
  int curve_x, curve_y; /* the curve's ring */
  int has_curve;
} DAW_LANE_FADE;
/* fade k's (0 in, 1 out) handles; 0 when the clip is too narrow for them */
int daw_lane_fade(const DAW_PROJECT *project, const DAW_ARR_VIEW *view,
                  int cell_w, const DAW_CLIP *clip, int idx, int head, int h,
                  DAW_LANE_FADE *lane_fade);
/* the handle at pixel (x, y) of the lane: a DAW_LANE_FADE_* (the nearer
 * where two reach), -1 none */
int daw_lane_fade_at(const DAW_PROJECT *project, const DAW_ARR_VIEW *view,
                     int cell_w, const DAW_CLIP *clip, int head, int h, int x,
                     int y);
/* the frame of the clip (0 .. its frames) under pixel x: where a fade's
 * length handle is dragged to */
int64_t daw_lane_clip_frame_px(const DAW_PROJECT *project,
                               const DAW_ARR_VIEW *view, int cell_w,
                               const DAW_CLIP *clip, int x);
/* a clip's header's px in a lane h px high, cells ch px (clip()'s) */
static inline int daw_lane_head_px(int h, int ch) {
  return h >= 2 * ch ? ch : 0;
}

/* the lowest and highest sample of [f0, `frame1`) by the peaks' level that
 * fits; 0 where there are none */
int daw_lane_peak_range(const DAW_SAMPLE *sample, int64_t f0, int64_t frame1,
                        float *lo, float *hi);

/* the same over a clip's frames, as it sounds: reversed, inverted */
int daw_lane_clip_range(const DAW_CLIP *clip, int64_t f0, int64_t frame1,
                        float *lo, float *hi);

/* a waveform's column: its extent, RMS and the bands' shares of it */
typedef struct {
  float lo, hi, rms;
  float band[DAW_PEAK_BANDS]; /* energy, 0..1 of the column's */
} DAW_LANE_COLUMN;
/* the same range as a column; 0 where there are no peaks */
int daw_lane_column(const DAW_SAMPLE *sample, int64_t f0, int64_t frame1,
                    DAW_LANE_COLUMN *out);
int daw_lane_clip_column(const DAW_CLIP *clip, int64_t f0, int64_t frame1,
                         DAW_LANE_COLUMN *out);
/* the render `clip` is drawn from: its offline render (engine/tonal.h) once
 * made with its peaks, NULL none (its sample's drawn) */
const DAW_SAMPLE *daw_lane_clip_render(const DAW_CLIP *clip);
/* the same over frames [f0, `frame1`) of that render (the clip's own from its
 * start, forwards), its sign flipped when inverted; 0 without one */
int daw_lane_render_range(const DAW_CLIP *clip, int64_t f0, int64_t frame1,
                          float *lo, float *hi);
int daw_lane_render_column(const DAW_CLIP *clip, int64_t f0, int64_t frame1,
                           DAW_LANE_COLUMN *out);
/* the same under ticks [t0, t1) of the timeline on map `tempo_map`: a Tonal or
 * transposed clip's render (engine/tonal.h) once made with its peaks,
 * else its sample's frames along its map */
int daw_lane_clip_range_at(const DAW_CLIP *clip, const DAW_TEMPO_MAP *tempo_map,
                           int64_t t0, int64_t t1, float *lo, float *hi);
int daw_lane_clip_column_at(const DAW_CLIP *clip,
                            const DAW_TEMPO_MAP *tempo_map, int64_t t0,
                            int64_t t1, DAW_LANE_COLUMN *out);
/* its colours: the extent's by the bands (red the highs, green the mids,
 * blue the lows), the RMS span's a brighter one */
void daw_lane_column_rgb(const DAW_LANE_COLUMN *lane_column, uint8_t outer[3],
                         uint8_t inner[3]);

/* a sample's height as drawn, -1..1: the project's vertical zoom, or its
 * log scale */
float daw_lane_wave_scale(const DAW_PROJECT *project, float value);

/* a clip's gain and fades at `frame` of its `count` */
float daw_lane_clip_gain(const DAW_CLIP *clip, int64_t frame, int64_t count);

/* the lines of a timeline w px wide from its columns' (lines_col: cols of
 * daw_screen_grid_lines'), at their exact pixels; out w bytes */
void daw_lane_grid_px(const DAW_PROJECT *project, const DAW_ARR_VIEW *view,
                      DAW_ARR_GRID grid, const uint8_t *lines_col, int cols,
                      int cell_w, int w, uint8_t *out);

/* what the lane's picture depends on, from `hash` (the view's, the grid's
 * and the tempo's): the same key, the same pixels */
uint64_t daw_lane_key(const DAW_LANE_PAINT *paint, uint64_t hash);
/* FNV-1a over `len` bytes, on from `hash` */
uint64_t daw_lane_hash(uint64_t hash, const void *data, size_t len);

/* paint->w x paint->vis_h px of RGBA, every pixel written */
void daw_lane_paint(const DAW_LANE_PAINT *paint, unsigned char *rgba);

#endif
