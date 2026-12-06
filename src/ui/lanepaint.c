#include "lanepaint.h"

#include "palette.h"

#include "engine/clips.h"
#include "engine/hash.h"
#include "envelope.h"
#include "pen.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* the part of the lane being painted */
typedef struct {
  unsigned char *rgba;
  int w, y0, h;
} TARGET;

static inline void put(const TARGET *t, int x, int y, const uint8_t c[3]) {
  y -= t->y0;
  if (x < 0 || x >= t->w || y < 0 || y >= t->h) {
    return;
  }
  unsigned char *q = t->rgba + ((size_t)y * (size_t)t->w + (size_t)x) * 4;
  q[0] = c[0];
  q[1] = c[1];
  q[2] = c[2];
  q[3] = 255;
}

/* c over the pixel at c[3] of 255 */
static inline void blend(const TARGET *t, int x, int y, const uint8_t c[4]) {
  y -= t->y0;
  if (x < 0 || x >= t->w || y < 0 || y >= t->h) {
    return;
  }
  unsigned char *q = t->rgba + ((size_t)y * (size_t)t->w + (size_t)x) * 4;
  const unsigned a = c[3], ia = 255 - a, da = q[3];
  const unsigned oa = a + da * ia / 255;
  if (!oa) {
    return;
  }
  for (int i = 0; i < 3; i++) {
    q[i] = (unsigned char)((c[i] * a + q[i] * da * ia / 255) / oa);
  }
  q[3] = (unsigned char)oa;
}

static void rect(const TARGET *t, int x0, int x1, int y0, int y1,
                 const uint8_t c[3]) {
  x0 = x0 < 0 ? 0 : x0;
  x1 = x1 > t->w ? t->w : x1;
  for (int y = y0; y < y1; y++) {
    for (int x = x0; x < x1; x++) {
      put(t, x, y, c);
    }
  }
}

int daw_lane_value_y(double value, int h) {
  const int y = (int)lround((1.0 - value) * (h - 1));
  return y < 0 ? 0 : (y >= h ? h - 1 : y);
}

double daw_lane_y_value(int y, int h) {
  const double v = h > 1 ? 1.0 - (double)y / (h - 1) : 0.5;
  return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

int daw_lane_point_at(const DAW_ENVELOPE *e, const DAW_ARR_VIEW *v, int cw,
                      int h, int x, int y, int radius) {
  int best = -1;
  int64_t best_d = (int64_t)radius * radius + 1;
  for (size_t i = 0; i < e->n_points; i++) {
    const int64_t dx = daw_lane_tick_px(v, cw, e->points[i].tick) - x;
    const int64_t dy = daw_lane_value_y(e->points[i].value, h) - y;
    const int64_t d = dx * dx + dy * dy;
    if (d < best_d) {
      best_d = d;
      best = (int)i;
    }
  }
  return best;
}

int daw_lane_handle_px(const DAW_ENVELOPE *e, size_t at, const DAW_ARR_VIEW *v,
                       int cw, int h, int *x, int *y) {
  double along, value;
  if (!daw_ui_env_handle(e, at, &along, &value)) {
    return 0;
  }
  const int x0 = daw_lane_tick_px(v, cw, e->points[at].tick);
  const int x1 = daw_lane_tick_px(v, cw, e->points[at + 1].tick);
  if (x1 - x0 < DAW_LANE_HANDLE_PX) {
    return 0;
  }
  const int64_t len = e->points[at + 1].tick - e->points[at].tick;
  *x = daw_lane_tick_px(
      v, cw, e->points[at].tick + (int64_t)llround((double)len * along));
  *y = daw_lane_value_y(value, h);
  return 1;
}

int daw_lane_handle_at(const DAW_ENVELOPE *e, const DAW_ARR_VIEW *v, int cw,
                       int h, int x, int y, int radius) {
  int best = -1;
  int64_t best_d = (int64_t)radius * radius + 1;
  for (size_t i = 0; i + 1 < e->n_points; i++) {
    int hx, hy;
    if (!daw_lane_handle_px(e, i, v, cw, h, &hx, &hy)) {
      continue;
    }
    const int64_t dx = hx - x, dy = hy - y, d = dx * dx + dy * dy;
    if (d < best_d) {
      best_d = d;
      best = (int)i;
    }
  }
  return best;
}

#define CLIP_EDGE_PX 6

int daw_lane_clip_at(const DAW_TRACK *t, const DAW_ARR_VIEW *v, int cw, int x,
                     int *kind) {
  int best = -1;
  for (size_t i = 0; i < t->n_clips; i++) {
    const DAW_CLIP *c = t->clips[i];
    const int x0 = daw_lane_tick_px(v, cw, c->start);
    int x1 = daw_lane_tick_px(v, cw, daw_clip_end(c));
    x1 = x1 <= x0 ? x0 + 1 : x1;
    if (x < x0 || x >= x1 || (best >= 0 && c->start < t->clips[best]->start)) {
      continue;
    }
    const int w = x1 - x0;
    const int edge =
        w >= 3 * CLIP_EDGE_PX ? CLIP_EDGE_PX : (w >= 4 ? w / 3 : 0);
    best = (int)i;
    *kind = x < x0 + edge    ? DAW_ARR_HIT_CLIP_START
            : x >= x1 - edge ? DAW_ARR_HIT_CLIP_END
                             : DAW_ARR_HIT_CLIP;
  }
  return best;
}

/* the clip's frames on the timeline: its first, how many sound (to its
 * end or its sample's, where the engine's fade out ends: clips.c) */
static int64_t clip_n(const DAW_PROJECT *p, const DAW_CLIP *c, int64_t *cf) {
  const DAW_TEMPO_MAP *m = &p->tempo;
  *cf = daw_tempo_map_frame(m, c->start);
  const int64_t n = daw_tempo_map_frame(m, daw_clip_end(c)) - *cf;
  const int64_t left = daw_clip_sample_end(c, m);
  return left != INT64_MAX && left - *cf < n ? left - *cf : n;
}

/* the fade's line's y at u (0 silent .. 1) across the body */
static double fade_y(float g, int head, int h) {
  const int y0 = head + 1, y1 = h - 1;
  return (double)y0 + (1.0f - g) * (float)(y1 - y0 - 1);
}

#define FADE_SQ 3    /* the square's half side */
#define FADE_REACH 6 /* px a press finds a handle within */

int daw_lane_fade(const DAW_PROJECT *p, const DAW_ARR_VIEW *v, int cw,
                  const DAW_CLIP *c, int k, int head, int h, DAW_LANE_FADE *f) {
  const DAW_TEMPO_MAP *m = &p->tempo;
  int64_t cf;
  const int64_t n = clip_n(p, c, &cf);
  const int x0 = daw_lane_tick_px(v, cw, c->start);
  const int x1 = daw_lane_tick_px(v, cw, daw_clip_end(c)) - 1;
  if (n <= 0 || x1 - x0 < 4 * (FADE_SQ + CLIP_EDGE_PX) || h - head < 12) {
    return 0;
  }
  int64_t len = k ? c->fade_out : c->fade_in;
  len = len > n ? n : (len < 0 ? 0 : len);
  const int64_t end = k ? n - len : len; /* where it ends, from the start */
  int x = daw_lane_tick_px(v, cw, daw_tempo_map_tick(m, cf + end));
  /* clear of the edges' trims */
  const int lo = x0 + CLIP_EDGE_PX + FADE_SQ, hi = x1 - CLIP_EDGE_PX - FADE_SQ;
  f->len_x = x < lo ? lo : (x > hi ? hi : x);
  f->len_y = head + 1 + FADE_SQ;
  const int64_t a = k ? n - len : 0;
  const int xa = daw_lane_tick_px(v, cw, daw_tempo_map_tick(m, cf + a));
  const int xb = daw_lane_tick_px(v, cw, daw_tempo_map_tick(m, cf + a + len));
  f->has_curve = len > 0 && xb - xa >= DAW_LANE_FADE_PX;
  f->curve_x = daw_lane_tick_px(v, cw, daw_tempo_map_tick(m, cf + a + len / 2));
  const float kk = daw_clip_fade_k(k ? c->curve_out : c->curve_in);
  f->curve_y = (int)lround(fade_y(daw_clip_fade(0.5f, kk), head, h));
  return 1;
}

int daw_lane_fade_at(const DAW_PROJECT *p, const DAW_ARR_VIEW *v, int cw,
                     const DAW_CLIP *c, int head, int h, int x, int y) {
  int best = -1, bd = FADE_REACH * FADE_REACH + 1;
  for (int k = 0; k < 2; k++) {
    DAW_LANE_FADE f;
    if (!daw_lane_fade(p, v, cw, c, k, head, h, &f)) {
      continue;
    }
    const int dx = x - f.len_x, dy = y - f.len_y;
    if (abs(dx) <= FADE_REACH && abs(dy) <= FADE_REACH &&
        dx * dx + dy * dy < bd) {
      bd = dx * dx + dy * dy;
      best = k ? DAW_LANE_FADE_OUT : DAW_LANE_FADE_IN;
    }
    const int ex = x - f.curve_x, ey = y - f.curve_y;
    if (f.has_curve && ex * ex + ey * ey < bd) {
      bd = ex * ex + ey * ey;
      best = k ? DAW_LANE_CURVE_OUT : DAW_LANE_CURVE_IN;
    }
  }
  return best;
}

int64_t daw_lane_clip_frame_px(const DAW_PROJECT *p, const DAW_ARR_VIEW *v,
                               int cw, const DAW_CLIP *c, int x) {
  int64_t cf;
  const int64_t n = clip_n(p, c, &cf);
  const int64_t f =
      daw_tempo_map_frame(&p->tempo, daw_lane_px_tick(v, cw, x)) - cf;
  return f < 0 ? 0 : (f > n ? n : f);
}

static int peak_level(const DAW_PEAKS *pk, int64_t frames) {
  int k = 0;
  while (k + 1 < DAW_PEAK_LEVELS &&
         ((int64_t)DAW_PEAK_BASE << (DAW_PEAK_STEP * (k + 1))) <= frames &&
         pk->n[k + 1]) {
    k++;
  }
  return k;
}

int daw_lane_peak_range(const DAW_SAMPLE *smp, int64_t f0, int64_t f1,
                        float *lo, float *hi) {
  const DAW_PEAKS *pk = smp->peaks;
  if (!pk || f0 < 0 || (uint64_t)f0 >= smp->total || f1 <= f0) {
    return 0;
  }
  const int k = peak_level(pk, f1 - f0);
  const int64_t bin = (int64_t)DAW_PEAK_BASE << (DAW_PEAK_STEP * k);
  const int64_t last = (int64_t)pk->n[k] - 1;
  int64_t b1 = (f1 - 1) / bin;
  b1 = b1 > last ? last : b1;
  *lo = 1.0f;
  *hi = -1.0f;
  for (int64_t b = f0 / bin; b <= b1; b++) {
    *lo = pk->v[k][2 * b] < *lo ? pk->v[k][2 * b] : *lo;
    *hi = pk->v[k][2 * b + 1] > *hi ? pk->v[k][2 * b + 1] : *hi;
  }
  return *hi >= *lo;
}

int daw_lane_column(const DAW_SAMPLE *smp, int64_t f0, int64_t f1,
                    DAW_LANE_COLUMN *out) {
  const DAW_PEAKS *pk = smp->peaks;
  if (!pk || f0 < 0 || (uint64_t)f0 >= smp->total || f1 <= f0) {
    return 0;
  }
  const int k = peak_level(pk, f1 - f0);
  const int64_t bin = (int64_t)DAW_PEAK_BASE << (DAW_PEAK_STEP * k);
  const int64_t last = (int64_t)pk->n[k] - 1;
  int64_t b1 = (f1 - 1) / bin;
  b1 = b1 > last ? last : b1;
  float lo = 1.0f, hi = -1.0f;
  double e[DAW_PEAK_BANDS] = {0};
  int64_t bins = 0;
  for (int64_t b = f0 / bin; b <= b1; b++, bins++) {
    lo = pk->v[k][2 * b] < lo ? pk->v[k][2 * b] : lo;
    hi = pk->v[k][2 * b + 1] > hi ? pk->v[k][2 * b + 1] : hi;
    for (int i = 0; i < DAW_PEAK_BANDS; i++) {
      e[i] += pk->e[k][DAW_PEAK_BANDS * b + i];
    }
  }
  if (hi < lo || !bins) {
    return 0;
  }
  const double sum = e[0] + e[1] + e[2];
  out->lo = lo;
  out->hi = hi;
  out->rms = (float)sqrt(sum / (double)(bins * bin));
  for (int i = 0; i < DAW_PEAK_BANDS; i++) {
    out->band[i] = sum > 0.0 ? (float)(e[i] / sum) : 0.0f;
  }
  return 1;
}

/* the file's frames under c's [f0, f1) */
static void clip_span(const DAW_CLIP *c, int64_t *f0, int64_t *f1) {
  if (c->fx & DAW_CLIP_REVERSE) {
    const int64_t total = (int64_t)c->sample->total;
    const int64_t a = total - *f1, b = total - *f0;
    *f0 = a < 0 ? 0 : a;
    *f1 = b;
  }
}

static void clip_sign(const DAW_CLIP *c, float *lo, float *hi) {
  if (c->fx & DAW_CLIP_INVERT) {
    const float l = *lo;
    *lo = -*hi;
    *hi = -l;
  }
}

int daw_lane_clip_range(const DAW_CLIP *c, int64_t f0, int64_t f1, float *lo,
                        float *hi) {
  clip_span(c, &f0, &f1);
  if (!daw_lane_peak_range(c->sample, f0, f1, lo, hi)) {
    return 0;
  }
  clip_sign(c, lo, hi);
  return 1;
}

int daw_lane_clip_column(const DAW_CLIP *c, int64_t f0, int64_t f1,
                         DAW_LANE_COLUMN *out) {
  clip_span(c, &f0, &f1);
  if (!daw_lane_column(c->sample, f0, f1, out)) {
    return 0;
  }
  clip_sign(c, &out->lo, &out->hi);
  return 1;
}

const DAW_SAMPLE *daw_lane_clip_render(const DAW_CLIP *c) {
  return c->render && c->render->peaks ? c->render : NULL;
}

int daw_lane_render_range(const DAW_CLIP *c, int64_t f0, int64_t f1, float *lo,
                          float *hi) {
  const DAW_SAMPLE *r = daw_lane_clip_render(c);
  if (!r || !daw_lane_peak_range(r, f0, f1, lo, hi)) {
    return 0;
  }
  clip_sign(c, lo, hi);
  return 1;
}

int daw_lane_render_column(const DAW_CLIP *c, int64_t f0, int64_t f1,
                           DAW_LANE_COLUMN *out) {
  const DAW_SAMPLE *r = daw_lane_clip_render(c);
  if (!r || !daw_lane_column(r, f0, f1, out)) {
    return 0;
  }
  clip_sign(c, &out->lo, &out->hi);
  return 1;
}

/* the frames under ticks [t0, t1) of c: its render's (the clip's own
 * frames from its start) when it's drawn from one, else its sample's along
 * its map; 1 the render */
static int clip_frames(const DAW_CLIP *c, const DAW_TEMPO_MAP *m, int64_t t0,
                       int64_t t1, int64_t *f0, int64_t *f1) {
  const int r = daw_lane_clip_render(c) != NULL;
  if (r) {
    const int64_t cf = daw_tempo_map_frame(m, c->start);
    *f0 = daw_tempo_map_frame(m, t0) - cf;
    *f1 = daw_tempo_map_frame(m, t1) - cf;
  } else {
    *f0 = daw_clip_offset_at(c, m, t0);
    *f1 = daw_clip_offset_at(c, m, t1);
  }
  *f1 = *f1 <= *f0 ? *f0 + 1 : *f1;
  return r;
}

int daw_lane_clip_range_at(const DAW_CLIP *c, const DAW_TEMPO_MAP *m,
                           int64_t t0, int64_t t1, float *lo, float *hi) {
  int64_t f0, f1;
  return clip_frames(c, m, t0, t1, &f0, &f1)
             ? daw_lane_render_range(c, f0, f1, lo, hi)
             : daw_lane_clip_range(c, f0, f1, lo, hi);
}

int daw_lane_clip_column_at(const DAW_CLIP *c, const DAW_TEMPO_MAP *m,
                            int64_t t0, int64_t t1, DAW_LANE_COLUMN *out) {
  int64_t f0, f1;
  return clip_frames(c, m, t0, t1, &f0, &f1)
             ? daw_lane_render_column(c, f0, f1, out)
             : daw_lane_clip_column(c, f0, f1, out);
}

void daw_lane_column_rgb(const DAW_LANE_COLUMN *c, uint8_t outer[3],
                         uint8_t inner[3]) {
  for (int k = 0; k < 3; k++) {
    outer[k] = (uint8_t)(80.0f + 175.0f * sqrtf(c->band[2 - k]));
    inner[k] = (uint8_t)((outer[k] + 255) / 2);
  }
}

#define LOG_FLOOR_DB 60.0f

float daw_lane_wave_scale(const DAW_PROJECT *p, float v) {
  const float z = p->wave_zoom > 1.0f ? p->wave_zoom : 1.0f;
  float a = fabsf(v) * z;
  if (p->wave_log) {
    a = a > 0.0f ? 1.0f + 20.0f * log10f(a) / LOG_FLOOR_DB : 0.0f;
    a = a < 0.0f ? 0.0f : a;
  }
  a = a > 1.0f ? 1.0f : a;
  return v < 0.0f ? -a : a;
}

float daw_lane_clip_gain(const DAW_CLIP *c, int64_t t, int64_t n) {
  float v = daw_clip_level(c);
  if (t < c->fade_in) {
    v *= daw_clip_fade((float)t / (float)c->fade_in,
                       daw_clip_fade_k(c->curve_in));
  }
  if (n - t < c->fade_out) {
    v *= daw_clip_fade((float)(n - t) / (float)c->fade_out,
                       daw_clip_fade_k(c->curve_out));
  }
  return v;
}

void daw_lane_grid_px(const DAW_PROJECT *p, const DAW_ARR_VIEW *v,
                      DAW_ARR_GRID g, const uint8_t *lines_col, int cols,
                      int cw, int w, uint8_t *out) {
  const DAW_ARR_GRID bar = {daw_arr_bar_ticks(p, v->left), 1};
  memset(out, 0, (size_t)w);
  for (int c = 0; c < cols; c++) {
    if (!lines_col[c]) {
      continue;
    }
    const int64_t a = daw_arr_col_tick(v, c), b = a + v->zoom;
    int64_t t = daw_arr_snap(p, lines_col[c] == 2 ? bar : g, a, 1);
    t = t >= b ? a : t; /* a ruler's own line */
    const int x = daw_lane_tick_px(v, cw, t);
    if (x >= 0 && x < w && out[x] < lines_col[c]) {
      out[x] = lines_col[c];
    }
  }
}

uint64_t daw_lane_hash(uint64_t h, const void *v, size_t n) {
  return daw_fnv(h, v, n);
}

#define HASH(h, x) ((h) = daw_lane_hash((h), &(x), sizeof(x)))

static uint64_t hash_ptr(uint64_t h, const void *q) {
  const uintptr_t u = (uintptr_t)q;
  return daw_lane_hash(h, &u, sizeof u);
}

static uint64_t hash_clip(uint64_t h, const DAW_CLIP *c) {
  HASH(h, c->start);
  HASH(h, c->length);
  HASH(h, c->offset);
  HASH(h, c->gain);
  HASH(h, c->fade_in);
  HASH(h, c->fade_out);
  HASH(h, c->curve_in);
  HASH(h, c->curve_out);
  HASH(h, c->muted);
  HASH(h, c->color);
  HASH(h, c->warp);
  HASH(h, c->fx);
  HASH(h, c->bpm_milli);
  HASH(h, c->tonal);
  HASH(h, c->transpose);
  HASH(h, c->formants);
  h = hash_ptr(h, c->render);
  if (c->render) { /* drawn once it has its waveform */
    h = hash_ptr(h, c->render->peaks);
  }
  h = hash_ptr(h, c->sample);
  HASH(h, c->n_notes);
  if (c->sample) {
    h = hash_ptr(h, c->sample->peaks);
    HASH(h, c->sample->total);
  }
  h = daw_lane_hash(h, c->markers, c->n_markers * sizeof *c->markers);
  for (size_t i = 0; i < c->n_notes; i++) {
    HASH(h, c->notes[i].start);
    HASH(h, c->notes[i].length);
    HASH(h, c->notes[i].pitch);
  }
  return h;
}

uint64_t daw_lane_key(const DAW_LANE_PAINT *lp, uint64_t h) {
  const DAW_ARR_LANE *L = lp->lane;
  const DAW_TRACK *t = daw_arr_lane_track(lp->p, L);
  HASH(h, lp->w);
  HASH(h, lp->h);
  HASH(h, lp->y0);
  HASH(h, lp->vis_h);
  HASH(h, L->take);
  HASH(h, L->slim);
  HASH(h, L->depth);
  HASH(h, lp->ink);
  HASH(h, lp->ink_sel);
  HASH(h, lp->ink_muted);
  HASH(h, lp->tint);
  HASH(h, lp->fade_held);
  if (t) {
    HASH(h, t->kind);
    HASH(h, t->n_clips);
    for (size_t i = 0; i < t->n_clips; i++) {
      h = hash_clip(h, t->clips[i]);
      const uint8_t lit = t->clips[i] == lp->selected;
      HASH(h, lit);
    }
    if (t->kind == DAW_TRACK_GROUP) {
      const int end = daw_arr_subtree_end(lp->p, L->track);
      for (int k = L->track + 1; k <= end; k++) {
        const DAW_TRACK *in = lp->p->tracks[k];
        for (size_t i = 0; i < in->n_clips; i++) {
          HASH(h, in->clips[i]->start);
          HASH(h, in->clips[i]->length);
          HASH(h, in->clips[i]->muted);
        }
      }
    }
    if (L->take >= 0) { /* what the track plays dims the take */
      const DAW_TRACK *owner = lp->p->tracks[L->track];
      for (size_t i = 0; i < owner->n_clips; i++) {
        HASH(h, owner->clips[i]->start);
        HASH(h, owner->clips[i]->length);
      }
    }
  }
  if (lp->env) {
    const DAW_ENVELOPE *e = lp->env;
    h = hash_ptr(h, e);
    HASH(h, e->off);
    HASH(h, lp->env_ink);
    h = daw_lane_hash(h, e->points, e->n_points * sizeof *e->points);
  }
  return h;
}

/* --- the parts ------------------------------------------------------------ */

static void grid(const DAW_LANE_PAINT *lp, const TARGET *t) {
  for (int x = 0; x < lp->w; x++) {
    const uint8_t *c = lp->lines[x] == 2   ? lp->line_bar
                       : lp->lines[x] == 1 ? lp->line_fine
                                           : NULL;
    if (c) {
      for (int y = t->y0; y < t->y0 + t->h; y++) {
        blend(t, x, y, c);
      }
    }
  }
}

/* c's notes in [y0, y1): a pitch a row, spread over them */
static void notes(const DAW_LANE_PAINT *lp, const TARGET *t, const DAW_CLIP *c,
                  int y0, int y1, const uint8_t ink[3]) {
  int lo = 0, hi = 0;
  if (!daw_arr_pitches(c, &lo, &hi) || y1 <= y0) {
    return;
  }
  const DAW_ARR_VIEW *v = lp->view;
  const int span = hi - lo + 1, room = y1 - y0;
  int nh = room / span;
  nh = nh < 1 ? 1 : (nh > 6 ? 6 : nh);
  const int used = nh * span < room ? nh * span : room;
  const int top = y0 + (room - used) / 2;
  for (size_t i = 0; i < c->n_notes; i++) {
    const DAW_NOTE *n = &c->notes[i];
    if (n->start < 0 || n->start >= c->length) {
      continue;
    }
    const int y =
        top + (hi - n->pitch) * (used - nh) / (span > 1 ? span - 1 : 1);
    const int64_t on = c->start + n->start;
    const int64_t len =
        n->length < c->length - n->start ? n->length : c->length - n->start;
    const int x0 = daw_lane_tick_px(v, lp->cw, on);
    int x1 = daw_lane_tick_px(v, lp->cw, on + len);
    x1 = x1 <= x0 ? x0 + 1 : x1;
    rect(t, x0, x1 - (x1 - x0 > 2), y, y + nh, ink);
  }
}

/* c's waveform in [y0, y1): each px the lowest and highest sample under it
 * (its render's once made), times its gain and fades, a bar through the
 * middle */
static void wave(const DAW_LANE_PAINT *lp, const TARGET *t, const DAW_CLIP *c,
                 int y0, int y1, int dim) {
  const DAW_SAMPLE *smp = c->sample;
  if (!smp->peaks || y1 <= y0) {
    return;
  }
  const DAW_ARR_VIEW *v = lp->view;
  const DAW_TEMPO_MAP *m = &lp->p->tempo;
  const int64_t end = daw_clip_end(c);
  int64_t cf;
  const int64_t n = clip_n(lp->p, c, &cf);
  int x0 = daw_lane_tick_px(v, lp->cw, c->start);
  int x1 = daw_lane_tick_px(v, lp->cw, end) - 1; /* the clip's edge left */
  x0 = x0 < 0 ? 0 : x0;
  x1 = x1 > lp->w ? lp->w : x1;
  const float mid = (float)(y1 - y0 - 1) * 0.5f;
  for (int x = x0; x < x1; x++) {
    int64_t t0 = daw_lane_px_tick(v, lp->cw, x);
    int64_t t1 = daw_lane_px_tick(v, lp->cw, x + 1);
    t0 = t0 < c->start ? c->start : t0;
    t1 = t1 > end ? end : t1;
    if (t1 <= t0) {
      continue;
    }
    DAW_LANE_COLUMN col;
    if (!daw_lane_clip_column_at(c, m, t0, t1, &col)) {
      continue;
    }
    const float g = daw_lane_clip_gain(c, daw_tempo_map_frame(m, t0) - cf, n);
    const float lo = daw_lane_wave_scale(lp->p, col.lo * g);
    const float hi = daw_lane_wave_scale(lp->p, col.hi * g);
    const float rms = daw_lane_wave_scale(lp->p, col.rms * g);
    uint8_t outer[3], inner[3];
    daw_lane_column_rgb(&col, outer, inner);
    if (dim) { /* muted, or under an automation line */
      for (int i = 0; i < 3; i++) {
        outer[i] = (uint8_t)(outer[i] * 2 / 5);
        inner[i] = (uint8_t)(inner[i] * 2 / 5);
      }
    }
    const int a = (int)lroundf(mid - hi * mid),
              b = (int)lroundf(mid - lo * mid);
    /* the core only where it has a height: a quiet tail stays its colour */
    const int core = rms * mid >= 0.75f;
    const int ra = core ? (int)lroundf(mid - rms * mid) : 1;
    const int rb = core ? (int)lroundf(mid + rms * mid) : 0;
    for (int y = a; y <= b; y++) {
      put(t, x, y0 + y, y >= ra && y <= rb ? inner : outer);
    }
  }
}

/* c's fades over its body [y0, y1): each one's gain from the bottom (silent)
 * to the top, an anti-aliased line as the clip view's (detailpaint.c); a
 * fade under a few px (a cut's declick) left out */
static void fades(const DAW_LANE_PAINT *lp, const TARGET *t, const DAW_CLIP *c,
                  int y0, int y1, const uint8_t ink[3]) {
  const DAW_ARR_VIEW *v = lp->view;
  const DAW_TEMPO_MAP *m = &lp->p->tempo;
  int64_t cf;
  const int64_t n = clip_n(lp->p, c, &cf);
  if (y1 - y0 < 3 || n <= 0) {
    return;
  }
  for (int k = 0; k < 2; k++) {
    int64_t len = k ? c->fade_out : c->fade_in;
    len = len > n ? n : len;
    if (len <= 0) {
      continue;
    }
    const int64_t a = k ? n - len : 0;
    int xa = daw_lane_tick_px(v, lp->cw, daw_tempo_map_tick(m, cf + a));
    int xb = daw_lane_tick_px(v, lp->cw, daw_tempo_map_tick(m, cf + a + len));
    if (xb - xa < 3 || xb < -1 || xa > lp->w) {
      continue;
    }
    xa = xa < -1 ? -1 : xa; /* a px past either edge, as automation's */
    xb = xb > lp->w ? lp->w : xb;
    const float kk = daw_clip_fade_k(k ? c->curve_out : c->curve_in);
    DAW_UI_PEN pen; /* (the target's rows from y0) */
    daw_ui_pen_begin(&pen, t->rgba, t->w, t->h, 1.25, ink);
    for (int x = xa; x <= xb; x++) {
      const int64_t f =
          daw_tempo_map_frame(m, daw_lane_px_tick(v, lp->cw, x)) - cf;
      float u = (float)(k ? n - f : f) / (float)len;
      u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
      const float g = 1.0f - daw_clip_fade(u, kk);
      daw_ui_pen_to(&pen, x, (double)y0 + g * (float)(y1 - y0 - 1) - t->y0);
    }
    daw_ui_pen_lift(&pen);
  }
}

/* the selected clip's fade handles (daw_lane_fade): its length's square,
 * its curve's ring (hollow, as automation's), the one dragged lit */
static void fade_handles(const DAW_LANE_PAINT *lp, const TARGET *t,
                         const DAW_CLIP *c, int head, const uint8_t ink[3]) {
  uint8_t HALO[3];
  daw_ui_pal((const unsigned char[3]){0x10, 0x10, 0x14}, HALO);
  uint8_t LIT[3];
  daw_ui_pal((const unsigned char[3]){0xf4, 0xf4, 0xf4}, LIT);
  for (int k = 0; k < 2; k++) {
    DAW_LANE_FADE f;
    if (!daw_lane_fade(lp->p, lp->view, lp->cw, c, k, head, lp->h, &f)) {
      continue;
    }
    const uint8_t *sq = lp->fade_held == 1 + k ? LIT : ink;
    for (int dy = -FADE_SQ - 1; dy <= FADE_SQ + 1; dy++) {
      for (int dx = -FADE_SQ - 1; dx <= FADE_SQ + 1; dx++) {
        const int edge = abs(dx) > FADE_SQ || abs(dy) > FADE_SQ;
        put(t, f.len_x + dx, f.len_y + dy, edge ? HALO : sq);
      }
    }
    if (!f.has_curve) {
      continue;
    }
    const uint8_t *ring = lp->fade_held == 3 + k ? LIT : ink;
    for (int dy = -4; dy <= 4; dy++) {
      for (int dx = -4; dx <= 4; dx++) {
        const int r2 = dx * dx + dy * dy;
        if (r2 >= 5 && r2 <= 10) {
          put(t, f.curve_x + dx, f.curve_y + dy, ring);
        } else if (r2 > 10 && r2 <= 17) {
          put(t, f.curve_x + dx, f.curve_y + dy, HALO);
        }
      }
    }
  }
}

static void shade(const TARGET *t, int x0, int x1, const uint8_t c[4]) {
  x0 = x0 < 0 ? 0 : x0;
  x1 = x1 > t->w ? t->w : x1;
  for (int y = t->y0; y < t->y0 + t->h; y++) {
    for (int x = x0; x < x1; x++) {
      blend(t, x, y, c);
    }
  }
}

/* where a take isn't what the track plays (d4d: the comp shows on its
 * takes) */
static void take_dim(const DAW_LANE_PAINT *lp, const TARGET *t,
                     const DAW_CLIP *c, int x0, int x1) {
  static const uint8_t DIM[4] = {0, 0, 0, 150};
  const DAW_ARR_VIEW *v = lp->view;
  const DAW_TRACK *owner = lp->p->tracks[lp->lane->track];
  for (int x = x0; x < x1;) {
    int e = x + lp->cw;
    e = e > x1 ? x1 : e;
    int64_t at = daw_lane_px_tick(v, lp->cw, x);
    at = at < c->start ? c->start : at;
    if (!daw_arr_take_used(lp->p, owner, c, at)) {
      shade(t, x, e, DIM);
    }
    x = e;
  }
}

static void clip(const DAW_LANE_PAINT *lp, const TARGET *t, const DAW_CLIP *c) {
  const DAW_ARR_VIEW *v = lp->view;
  int x0 = daw_lane_tick_px(v, lp->cw, c->start);
  int x1 = daw_lane_tick_px(v, lp->cw, daw_clip_end(c));
  x1 = x1 <= x0 ? x0 + 1 : x1;
  if (x1 <= 0 || x0 >= lp->w) {
    return;
  }
  const DAW_LANE_INK *ink = c == lp->selected ? &lp->ink_sel
                            : c->muted        ? &lp->ink_muted
                                              : &lp->ink;
  DAW_LANE_INK own;
  if (c->color && !c->muted && lp->clip_ink) {
    lp->clip_ink(lp->ink_user, c, c == lp->selected, &own);
    ink = &own;
  }
  const int head = daw_lane_head_px(lp->h, lp->ch);
  rect(t, x0, x1, 0, head, ink->head);
  rect(t, x0, x1, head, lp->h, ink->body);
  /* the clip's edge, so neighbours part */
  uint8_t EDGE[3];
  daw_ui_pal((const unsigned char[3]){0x10, 0x10, 0x14}, EDGE);
  rect(t, x1 - 1, x1, 0, lp->h, EDGE);
  uint8_t wash[3];
  for (int i = 0; i < 3; i++) { /* the line alone reads over a dim clip */
    wash[i] = (uint8_t)((ink->ink[i] * 2 + ink->body[i] * 3) / 5);
  }
  const uint8_t *fg = lp->env ? wash : ink->ink;
  if (c->sample) {
    wave(lp, t, c, head + 1, lp->h - 1, lp->env != NULL || c->muted);
    if (!lp->env) {
      fades(lp, t, c, head + 1, lp->h - 1, ink->ink);
      if (c == lp->selected && lp->lane->take < 0) {
        fade_handles(lp, t, c, head, ink->ink);
      }
    }
  } else {
    notes(lp, t, c, head + 1, lp->h - 1, fg);
  }
  if (!head) { /* no header to part it from the lane below: its edge */
    rect(t, x0, x1, lp->h - 1, lp->h, EDGE);
  }
  if (lp->lane->take >= 0 && c != lp->selected) {
    take_dim(lp, t, c, x0 < 0 ? 0 : x0, x1 > lp->w ? lp->w : x1);
  }
}

/* a clip as a bar along a row's middle: a folded group's, a group's */
static void bar(const DAW_LANE_PAINT *lp, const TARGET *t, const DAW_CLIP *c,
                const uint8_t ink[3], int y0, int y1) {
  const DAW_ARR_VIEW *v = lp->view;
  rect(t, daw_lane_tick_px(v, lp->cw, c->start),
       daw_lane_tick_px(v, lp->cw, daw_clip_end(c)), y0, y1, ink);
}

/* a value's y, unrounded (daw_lane_value_y's before its rounding) */
static double value_fy(double value, int h) {
  const double y = (1.0 - value) * (h - 1);
  return y < 0.0 ? 0.0 : (y > h - 1 ? h - 1 : y);
}

/* the line, anti-aliased: each px's value at its start, then every point
 * in it where it falls across the px, so nothing narrower than a pixel is
 * lost */
static void automation(const DAW_LANE_PAINT *lp, const TARGET *tg) {
  const DAW_ENVELOPE *e = lp->env;
  const DAW_ARR_VIEW *v = lp->view;
  const int h = lp->h;
  size_t next = 0;
  DAW_UI_PEN pen; /* (the target's rows from y0) */
  daw_ui_pen_begin(&pen, tg->rgba, tg->w, tg->h, 1.5, lp->env_ink);
  /* a pixel past either edge: the segments crossing them drawn (a tile's
   * neighbour draws the rest of them) */
  for (int x = -1; x <= lp->w; x++) {
    const int64_t t0 = daw_lane_px_tick(v, lp->cw, x);
    const int64_t t1 = daw_lane_px_tick(v, lp->cw, x + 1);
    daw_ui_pen_to(&pen, x,
                  value_fy(daw_ui_env_value(lp->p, lp->env_track, e, t0), h) -
                      tg->y0);
    while (next < e->n_points && e->points[next].tick < t0) {
      next++;
    }
    for (size_t i = next; i < e->n_points && e->points[i].tick < t1; i++) {
      daw_ui_pen_to(&pen,
                    x + (double)(e->points[i].tick - t0) / (double)(t1 - t0),
                    value_fy(e->points[i].value, h) - tg->y0);
    }
  }
  daw_ui_pen_lift(&pen);
  uint8_t HALO[3];
  daw_ui_pal((const unsigned char[3]){0x10, 0x10, 0x14}, HALO);
  /* the segments' tension handles: a small ring, hollow (the line seen
   * through it); crisp, as the points' diamonds (anti-aliased at this size
   * it fills in) */
  for (size_t i = 0; i + 1 < e->n_points; i++) {
    int cx, cy;
    if (!daw_lane_handle_px(e, i, v, lp->cw, h, &cx, &cy)) {
      continue;
    }
    for (int dy = -4; dy <= 4; dy++) {
      for (int dx = -4; dx <= 4; dx++) {
        const int r2 = dx * dx + dy * dy;
        if (r2 >= 5 && r2 <= 10) {
          put(tg, cx + dx, cy + dy, lp->env_ink);
        } else if (r2 > 10 && r2 <= 17) {
          put(tg, cx + dx, cy + dy, HALO);
        }
      }
    }
  }
  /* its points: a small diamond, dark around it to read over a wave */
  for (size_t i = 0; i < e->n_points; i++) {
    const int cx = daw_lane_tick_px(v, lp->cw, e->points[i].tick);
    const int cy = daw_lane_value_y(e->points[i].value, h);
    for (int dy = -4; dy <= 4; dy++) {
      const int r = 4 - (dy < 0 ? -dy : dy);
      for (int dx = -r; dx <= r; dx++) {
        const int inner = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy) <= 3;
        put(tg, cx + dx, cy + dy, inner ? lp->env_ink : HALO);
      }
    }
  }
}

void daw_lane_paint(const DAW_LANE_PAINT *lp, unsigned char *rgba) {
  const TARGET t = {rgba, lp->w, lp->y0, lp->vis_h};
  memset(rgba, 0, (size_t)lp->w * (size_t)lp->vis_h * 4);
  const DAW_ARR_LANE *L = lp->lane;
  const DAW_TRACK *tr = daw_arr_lane_track(lp->p, L);
  if (tr && L->slim) {
    const int m = lp->h / 2;
    for (size_t i = 0; tr->kind != DAW_TRACK_GROUP && i < tr->n_clips; i++) {
      bar(lp, &t, tr->clips[i],
          tr->clips[i]->muted ? lp->ink_muted.head : lp->ink.head, m - 1,
          m + 2);
    }
  } else if (tr && tr->kind == DAW_TRACK_GROUP) {
    const int end = daw_arr_subtree_end(lp->p, L->track);
    for (int k = L->track + 1; k <= end; k++) {
      const DAW_TRACK *in = lp->p->tracks[k];
      for (size_t i = 0; i < in->n_clips; i++) {
        bar(lp, &t, in->clips[i],
            in->clips[i]->muted ? lp->ink_muted.head : lp->ink.head, lp->ch / 3,
            lp->ch * 2 / 3);
      }
    }
  } else if (tr) {
    for (size_t i = 0; i < tr->n_clips; i++) {
      clip(lp, &t, tr->clips[i]);
    }
  }
  grid(lp, &t); /* over the clips too: a hit lines up with the beat */
  if (lp->env) {
    automation(lp, &t);
  }
  for (int i = 0; i < DAW_LANE_TINTS; i++) {
    const DAW_LANE_TINT *k = &lp->tint[i];
    if (k->rgba[3] && k->b > k->a) {
      shade(&t, daw_lane_tick_px(lp->view, lp->cw, k->a),
            daw_lane_tick_px(lp->view, lp->cw, k->b), k->rgba);
    }
  }
}
