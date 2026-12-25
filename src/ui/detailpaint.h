#ifndef DAW_UI_DETAILPAINT_H
#define DAW_UI_DETAILPAINT_H

#include "lanepaint.h"

/* An audio clip's waveform in its detail view as pixels, zoomed anywhere
 * from the whole clip to single samples. The Arrangement's zoom is whole
 * ticks a column; this one is frames of the clip per pixel, a double, and
 * stays here (decided). Three levels by what a pixel covers:
 * the peaks (their bins, band colours); under a bin the samples' min and
 * max; under a sample a line through them, dots on them. */

#define DAW_DETAIL_FPP_MIN (1.0 / 32.0)
/* frames of the sample a pixel: under this it wants the samples (raw) */
#define DAW_DETAIL_RAW_SPP ((double)DAW_PEAK_BASE)
/* under this the samples show as dots */
#define DAW_DETAIL_DOT_SPP 0.2

typedef struct {
  const DAW_PROJECT *p;
  const DAW_CLIP *c;
  int w, h;
  double from, fpp; /* the frame of the clip at px 0, frames a px */
  int64_t n;        /* the frames it plays */
  /* the frames [raw_base, raw_base + raw_n) of what it draws (the sample
   * or its render: daw_detail_frame_src's), mono; NULL none */
  const float *raw;
  int64_t raw_base, raw_n;
  int picked; /* the warp marker picked, -1 none */
  /* a fade being dragged: 2 / 3 its length, in / out, 4 / 5 its curve
   * (clip_view.c's DRAG_*): its line and handle marker_sel's colour */
  int held;
  /* the whole sample (the start / end editor): from, fpp and n in the
   * sample's frames (its mirror's when reversed), what the clip plays
   * [first, last) lit, the rest dimmed, a handle at each end (held 6 / 7:
   * the start's, the end's dragged); no fades, markers or beats */
  int whole;
  int64_t first, last;
  uint8_t bg[3], line[4], marker[3], marker_sel[3];
} DAW_DETAIL_PAINT;

/* `frames_per_px` and from kept to what fits: the whole clip at most, nothing
 * past its ends */
void daw_detail_clamp(double *from, double *frames_per_px, int64_t count,
                      int w);
/* `frames_per_px` scaled by factor about pixel x */
void daw_detail_zoom(double *from, double *frames_per_px, double factor, int x,
                     int64_t count, int w);
/* the render the view draws (a Tonal or transposed clip's, once made:
 * lanepaint.h's daw_lane_clip_render), NULL the sample (and in the whole
 * sample's view) */
const DAW_SAMPLE *daw_detail_render(const DAW_DETAIL_PAINT *lp);
/* the frames (fractional) of what it draws under frame t of the clip: the
 * sample's, the render's (t itself), the whole sample's view's (t) */
double daw_detail_frame_src(const DAW_DETAIL_PAINT *lp, double t);
/* the sample's frames (fractional) under frame t of the clip */
double daw_detail_source(const DAW_PROJECT *project, const DAW_CLIP *clip,
                         double t);
/* the sample's frames lp's view needs: [*base, *base + *count); 0 when a
 * pixel covers too many for raw frames to matter */
int daw_detail_raw_span(const DAW_DETAIL_PAINT *lp, int64_t *base,
                        int64_t *count);
/* the pixel of frame f of the clip (off the view too) */
int daw_detail_frame_px(const DAW_DETAIL_PAINT *lp, double f);
/* the pixel of warp marker i (off the view too) */
int daw_detail_marker_px(const DAW_DETAIL_PAINT *lp, size_t i);

uint64_t daw_detail_key(const DAW_DETAIL_PAINT *lp);
/* w x h px of RGBA, every pixel written */
void daw_detail_paint(const DAW_DETAIL_PAINT *lp, unsigned char *rgba);

#endif
