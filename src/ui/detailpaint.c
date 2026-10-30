#include "detailpaint.h"

#include "engine/clips.h"

#include <math.h>
#include <string.h>

void daw_detail_clamp(double *from, double *fpp, int64_t n, int w) {
  const double fit = w > 0 ? (double)n / w : 1.0;
  double f = *fpp <= 0.0 || *fpp > fit ? fit : *fpp;
  f = f < DAW_DETAIL_FPP_MIN && fit >= DAW_DETAIL_FPP_MIN ? DAW_DETAIL_FPP_MIN
                                                          : f;
  const double most = (double)n - f * w;
  *fpp = f;
  *from = *from > most ? most : *from;
  *from = *from < 0.0 ? 0.0 : *from;
}

void daw_detail_zoom(double *from, double *fpp, double factor, int x, int64_t n,
                     int w) {
  daw_detail_clamp(from, fpp, n, w);
  const double at = *from + x * *fpp;
  *fpp *= factor;
  daw_detail_clamp(from, fpp, n, w);
  *from = at - x * *fpp;
  daw_detail_clamp(from, fpp, n, w);
}

double daw_detail_source(const DAW_PROJECT *p, const DAW_CLIP *c, double t) {
  const DAW_TEMPO_MAP *m = &p->tempo;
  const int64_t cf = daw_tempo_map_frame(m, c->start);
  const double whole = floor(t);
  const int64_t f = cf + (int64_t)whole;
  const double a = daw_clip_source(c, m, f);
  const double frac = t - whole;
  return frac > 0.0 ? a + frac * (daw_clip_source(c, m, f + 1) - a) : a;
}

int daw_detail_raw_span(const DAW_DETAIL_PAINT *lp, int64_t *base,
                        int64_t *count) {
  const double a = daw_detail_source(lp->p, lp->c, lp->from);
  const double b = daw_detail_source(lp->p, lp->c, lp->from + lp->w * lp->fpp);
  if (b - a >= DAW_DETAIL_RAW_SPP * lp->w || b <= a) {
    return 0;
  }
  *base = (int64_t)floor(a) - 2;
  *base = *base < 0 ? 0 : *base;
  *count = (int64_t)ceil(b) + 3 - *base;
  return 1;
}

int daw_detail_marker_px(const DAW_DETAIL_PAINT *lp, size_t i) {
  const DAW_TEMPO_MAP *m = &lp->p->tempo;
  const int64_t f =
      daw_tempo_map_frame(m, lp->c->start + lp->c->markers[i].tick) -
      daw_tempo_map_frame(m, lp->c->start);
  const double x = ((double)f - lp->from) / lp->fpp;
  return x < -1e6 ? -1000000 : (x > 1e6 ? 1000000 : (int)floor(x));
}

uint64_t daw_detail_key(const DAW_DETAIL_PAINT *lp) {
  const DAW_CLIP *c = lp->c;
  uint64_t h = 0xcbf29ce484222325ULL;
#define HASH(x) (h = daw_lane_hash(h, &(x), sizeof(x)))
  HASH(lp->w);
  HASH(lp->h);
  HASH(lp->from);
  HASH(lp->fpp);
  HASH(lp->n);
  HASH(lp->picked);
  HASH(lp->raw_base);
  HASH(lp->raw_n);
  HASH(lp->bg);
  HASH(lp->marker);
  HASH(lp->p->wave_zoom);
  HASH(lp->p->wave_log);
  HASH(c->start);
  HASH(c->offset);
  HASH(c->gain);
  HASH(c->fade_in);
  HASH(c->fade_out);
  HASH(c->warp);
  HASH(c->bpm_milli);
  const uintptr_t u[2] = {(uintptr_t)c->sample, (uintptr_t)c->sample->peaks};
  HASH(u);
#undef HASH
  return daw_lane_hash(h, c->markers, c->n_markers * sizeof *c->markers);
}

typedef struct {
  unsigned char *rgba;
  int w, h;
} PIC;

static inline void set(const PIC *p, int x, int y, const uint8_t c[3]) {
  if (x >= 0 && x < p->w && y >= 0 && y < p->h) {
    unsigned char *q = p->rgba + ((size_t)y * (size_t)p->w + (size_t)x) * 4;
    q[0] = c[0];
    q[1] = c[1];
    q[2] = c[2];
    q[3] = 255;
  }
}

/* the mono sample at (fractional) frame f, read through a line */
static float raw_at(const DAW_DETAIL_PAINT *lp, double f) {
  const double r = f - (double)lp->raw_base;
  if (r < 0.0 || r >= (double)(lp->raw_n - 1)) {
    return 0.0f;
  }
  const int64_t i = (int64_t)r;
  const float k = (float)(r - (double)i);
  return lp->raw[i] + k * (lp->raw[i + 1] - lp->raw[i]);
}

static int y_of(const DAW_DETAIL_PAINT *lp, float v, float mid) {
  return (int)lroundf(mid - daw_lane_wave_scale(lp->p, v) * mid);
}

/* frames a..b of the sample as one pixel's extent, from the samples */
static void raw_extent(const DAW_DETAIL_PAINT *lp, double a, double b,
                       float *lo, float *hi) {
  int64_t i = (int64_t)floor(a), e = (int64_t)ceil(b);
  i = i < lp->raw_base ? lp->raw_base : i;
  e = e > lp->raw_base + lp->raw_n ? lp->raw_base + lp->raw_n : e;
  e = e <= i ? i + 1 : e;
  *lo = 1.0f;
  *hi = -1.0f;
  for (; i < e && i < lp->raw_base + lp->raw_n; i++) {
    const float v = lp->raw[i - lp->raw_base];
    *lo = v < *lo ? v : *lo;
    *hi = v > *hi ? v : *hi;
  }
  *lo = *hi < *lo ? 0.0f : *lo;
  *hi = *hi < *lo ? 0.0f : *hi;
}

static void wave(const DAW_DETAIL_PAINT *lp, const PIC *p) {
  const DAW_SAMPLE *smp = lp->c->sample;
  const float mid = (float)(lp->h - 1) * 0.5f;
  int prev = -1;
  double src = daw_detail_source(lp->p, lp->c, lp->from);
  for (int x = 0; x < lp->w; x++) {
    const double t0 = lp->from + x * lp->fpp, t1 = t0 + lp->fpp;
    const double next = daw_detail_source(lp->p, lp->c, t1);
    if (t0 >= (double)lp->n) {
      break;
    }
    const double a = src;
    double b = next;
    src = next;
    b = b <= a ? a + 1e-9 : b;
    const double spp = b - a;
    const int64_t f0 = (int64_t)floor(a);
    int64_t f1 = (int64_t)ceil(b);
    f1 = f1 <= f0 ? f0 + 1 : f1;
    DAW_LANE_COLUMN col;
    if (!daw_lane_column(smp, f0, f1, &col)) {
      prev = -1;
      continue;
    }
    const float g = daw_lane_clip_gain(lp->c, (int64_t)t0, lp->n);
    uint8_t outer[3], inner[3];
    daw_lane_column_rgb(&col, outer, inner);
    if (lp->raw && spp < 1.0) { /* a line through the samples */
      const int y = y_of(lp, raw_at(lp, a) * g, mid);
      const int lo = prev < 0 || prev > y ? y : prev;
      const int hi = prev < 0 || prev < y ? y : prev;
      for (int d = lo; d <= hi; d++) {
        set(p, x, d, inner);
      }
      prev = y;
      continue;
    }
    prev = -1;
    float lo = col.lo, hi = col.hi;
    if (lp->raw) { /* the samples' own extent: a bin's is too wide */
      raw_extent(lp, a, b, &lo, &hi);
    }
    const float rms = daw_lane_wave_scale(lp->p, col.rms * g);
    const int ya = y_of(lp, hi * g, mid), yb = y_of(lp, lo * g, mid);
    const int core = rms * mid >= 0.75f && !lp->raw;
    const int ra = core ? (int)lroundf(mid - rms * mid) : 1;
    const int rb = core ? (int)lroundf(mid + rms * mid) : 0;
    for (int y = ya; y <= yb; y++) {
      set(p, x, y, y >= ra && y <= rb ? inner : outer);
    }
  }
}

/* a dot on every sample in view, when they're that far apart */
static void dots(const DAW_DETAIL_PAINT *lp, const PIC *p) {
  const double a = daw_detail_source(lp->p, lp->c, lp->from);
  const double b = daw_detail_source(lp->p, lp->c, lp->from + lp->w * lp->fpp);
  if (!lp->raw || b <= a || (b - a) / lp->w >= DAW_DETAIL_DOT_SPP) {
    return;
  }
  static const uint8_t WHITE[3] = {0xf4, 0xf4, 0xf4};
  const float mid = (float)(lp->h - 1) * 0.5f;
  const double px = lp->w / (b - a);
  for (int64_t f = (int64_t)ceil(a); (double)f < b; f++) {
    if (f < lp->raw_base || f >= lp->raw_base + lp->raw_n) {
      continue;
    }
    const int x = (int)floor(((double)f - a) * px);
    const double t = lp->from + x * lp->fpp;
    const float g = daw_lane_clip_gain(lp->c, (int64_t)t, lp->n);
    const int y = y_of(lp, lp->raw[f - lp->raw_base] * g, mid);
    for (int dy = -1; dy <= 1; dy++) {
      for (int dx = -1; dx <= 1; dx++) {
        set(p, x + dx, y + dy, WHITE);
      }
    }
  }
}

/* the song's beats down the picture, where they're apart enough */
static void beats(const DAW_DETAIL_PAINT *lp, const PIC *p) {
  const DAW_TEMPO_MAP *m = &lp->p->tempo;
  const int64_t cf = daw_tempo_map_frame(m, lp->c->start);
  int64_t was = -1;
  int64_t last = -1;
  for (int x = 0; x < lp->w; x++) {
    const double t = lp->from + x * lp->fpp;
    const int64_t beat =
        daw_tempo_map_tick(m, cf + (int64_t)ceil(t)) / DAW_PPQN;
    if (was >= 0 && beat != was && (last < 0 || x - last >= 6)) {
      last = x;
      for (int y = 0; y < lp->h; y++) {
        unsigned char *q = p->rgba + ((size_t)y * (size_t)p->w + (size_t)x) * 4;
        for (int i = 0; i < 3; i++) {
          q[i] = (unsigned char)((lp->line[i] * lp->line[3] +
                                  q[i] * (255 - lp->line[3])) /
                                 255);
        }
      }
    }
    was = beat;
  }
}

void daw_detail_paint(const DAW_DETAIL_PAINT *lp, unsigned char *rgba) {
  const PIC p = {rgba, lp->w, lp->h};
  for (int y = 0; y < lp->h; y++) {
    for (int x = 0; x < lp->w; x++) {
      set(&p, x, y, lp->bg);
    }
  }
  /* the middle */
  for (int x = 0; x < lp->w; x++) {
    const unsigned char *q =
        rgba + ((size_t)(lp->h / 2) * (size_t)lp->w + (size_t)x) * 4;
    const uint8_t c[3] = {(uint8_t)(q[0] + 24), (uint8_t)(q[1] + 24),
                          (uint8_t)(q[2] + 24)};
    set(&p, x, lp->h / 2, c);
  }
  beats(lp, &p);
  wave(lp, &p);
  dots(lp, &p);
  for (size_t i = 0; lp->c->warp && i < lp->c->n_markers; i++) {
    const int x = daw_detail_marker_px(lp, i);
    const uint8_t *ink = (int)i == lp->picked ? lp->marker_sel : lp->marker;
    for (int y = 0; y < lp->h; y++) {
      set(&p, x, y, ink);
    }
    for (int r = 0; r < 6; r++) { /* its handle */
      for (int dx = -(5 - r); dx <= 5 - r; dx++) {
        set(&p, x + dx, r, ink);
      }
    }
  }
}
