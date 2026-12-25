#include "detailpaint.h"

#include "palette.h"

#include "engine/clips.h"
#include "engine/hash.h"
#include "pen.h"

#include <math.h>
#include <string.h>

void daw_detail_clamp(double *from, double *frames_per_px, int64_t count,
                      int w) {
  const double fit = w > 0 ? (double)count / w : 1.0;
  double f =
      *frames_per_px <= 0.0 || *frames_per_px > fit ? fit : *frames_per_px;
  f = f < DAW_DETAIL_FPP_MIN && fit >= DAW_DETAIL_FPP_MIN ? DAW_DETAIL_FPP_MIN
                                                          : f;
  const double most = (double)count - f * w;

  *frames_per_px = f;
  *from = *from > most ? most : *from;
  *from = *from < 0.0 ? 0.0 : *from;
}

void daw_detail_zoom(double *from, double *frames_per_px, double factor, int x,
                     int64_t count, int w) {
  daw_detail_clamp(from, frames_per_px, count, w);
  const double at = *from + x * *frames_per_px;

  *frames_per_px *= factor;
  daw_detail_clamp(from, frames_per_px, count, w);
  *from = at - x * *frames_per_px;
  daw_detail_clamp(from, frames_per_px, count, w);
}

double daw_detail_source(const DAW_PROJECT *project, const DAW_CLIP *clip,
                         double t) {
  const DAW_TEMPO_MAP *tempo_map = &project->tempo;
  const int64_t frame = daw_tempo_map_frame(tempo_map, clip->start);
  const double whole = floor(t);
  const int64_t frame_at = frame + (int64_t)whole;
  const double a = daw_clip_source(clip, tempo_map, frame_at);
  const double frac = t - whole;

  return frac > 0.0
             ? a + frac * (daw_clip_source(clip, tempo_map, frame_at + 1) - a)
             : a;
}

const DAW_SAMPLE *daw_detail_render(const DAW_DETAIL_PAINT *lp) {
  return lp->whole ? NULL : daw_lane_clip_render(lp->c);
}

double daw_detail_frame_src(const DAW_DETAIL_PAINT *lp, double t) {
  return lp->whole || daw_detail_render(lp)
             ? t
             : daw_detail_source(lp->p, lp->c, t);
}

/* the gain frame t of the view is drawn at: the clip's with its fades;
 * the whole sample's its level */
static float view_gain(const DAW_DETAIL_PAINT *lp, double t) {
  return lp->whole ? daw_clip_level(lp->c)
                   : daw_lane_clip_gain(lp->c, (int64_t)t, lp->n);
}

int daw_detail_raw_span(const DAW_DETAIL_PAINT *lp, int64_t *base,
                        int64_t *count) {
  const double a = daw_detail_frame_src(lp, lp->from);
  const double b = daw_detail_frame_src(lp, lp->from + lp->w * lp->fpp);

  if (b - a >= DAW_DETAIL_RAW_SPP * lp->w || b <= a) {
    return 0;
  }

  *base = (int64_t)floor(a) - 2;
  *base = *base < 0 ? 0 : *base;
  *count = (int64_t)ceil(b) + 3 - *base;

  return 1;
}

int daw_detail_frame_px(const DAW_DETAIL_PAINT *lp, double f) {
  const double x = (f - lp->from) / lp->fpp;
  return x < -1e6 ? -1000000 : (x > 1e6 ? 1000000 : (int)floor(x));
}

int daw_detail_marker_px(const DAW_DETAIL_PAINT *lp, size_t i) {
  const DAW_TEMPO_MAP *tempo_map = &lp->p->tempo;
  const int64_t frame =
      daw_tempo_map_frame(tempo_map, lp->c->start + lp->c->markers[i].tick) -
      daw_tempo_map_frame(tempo_map, lp->c->start);
  return daw_detail_frame_px(lp, (double)frame);
}

uint64_t daw_detail_key(const DAW_DETAIL_PAINT *lp) {
  const DAW_CLIP *clip = lp->c;
  uint64_t hash = DAW_FNV_BASIS;
#define HASH(x) (hash = daw_lane_hash(hash, &(x), sizeof(x)))
  HASH(lp->w);
  HASH(lp->h);
  HASH(lp->from);
  HASH(lp->fpp);
  HASH(lp->n);
  HASH(lp->picked);
  HASH(lp->held);
  HASH(lp->whole);
  HASH(lp->first);
  HASH(lp->last);
  HASH(lp->raw_base);
  HASH(lp->raw_n);
  HASH(lp->bg);
  HASH(lp->marker);
  HASH(lp->p->wave_zoom);
  HASH(lp->p->wave_log);
  HASH(clip->start);
  HASH(clip->offset);
  HASH(clip->gain);
  HASH(clip->fade_in);
  HASH(clip->fade_out);
  HASH(clip->curve_in);
  HASH(clip->curve_out);
  HASH(clip->warp);
  HASH(clip->fx);
  HASH(clip->bpm_milli);
  const DAW_SAMPLE *sample = daw_detail_render(lp);
  const uintptr_t uintptr[4] = {
      (uintptr_t)clip->sample, (uintptr_t)clip->sample->peaks,
      (uintptr_t)sample, (uintptr_t)(sample ? sample->peaks : NULL)};

  HASH(uintptr);
#undef HASH
  return daw_lane_hash(hash, clip->markers,
                       clip->n_markers * sizeof *clip->markers);
}

typedef struct {
  unsigned char *rgba;
  int w, h;
} PIC;

static inline void set(const PIC *picture, int x, int y,
                       const uint8_t color[3]) {
  if (x >= 0 && x < picture->w && y >= 0 && y < picture->h) {
    unsigned char *q =
        picture->rgba + ((size_t)y * (size_t)picture->w + (size_t)x) * 4;
    q[0] = color[0];
    q[1] = color[1];
    q[2] = color[2];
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
  const float frac = (float)(r - (double)i);
  return lp->raw[i] + frac * (lp->raw[i + 1] - lp->raw[i]);
}

static int y_of(const DAW_DETAIL_PAINT *lp, float value, float mid) {
  return (int)lroundf(mid - daw_lane_wave_scale(lp->p, value) * mid);
}

/* frames a..b of the sample as one pixel's extent, from the samples */
static void raw_extent(const DAW_DETAIL_PAINT *lp, double a, double b,
                       float *lo, float *hi) {
  int64_t i = (int64_t)floor(a);
  int64_t end = (int64_t)ceil(b);

  i = i < lp->raw_base ? lp->raw_base : i;
  end = end > lp->raw_base + lp->raw_n ? lp->raw_base + lp->raw_n : end;
  end = end <= i ? i + 1 : end;
  *lo = 1.0f;
  *hi = -1.0f;

  for (; i < end && i < lp->raw_base + lp->raw_n; i++) {
    const float raw = lp->raw[i - lp->raw_base];
    *lo = raw < *lo ? raw : *lo;
    *hi = raw > *hi ? raw : *hi;
  }

  *lo = *hi < *lo ? 0.0f : *lo;
  *hi = *hi < *lo ? 0.0f : *hi;
}

static void wave(const DAW_DETAIL_PAINT *lp, const PIC *picture) {
  const float mid = (float)(lp->h - 1) * 0.5f;
  int prev = -1;
  const int random = daw_detail_render(lp) != NULL;
  double src = daw_detail_frame_src(lp, lp->from);

  for (int x = 0; x < lp->w; x++) {
    const double t0 = lp->from + x * lp->fpp;
    const double t1 = t0 + lp->fpp;
    const double next = daw_detail_frame_src(lp, t1);

    if (t0 >= (double)lp->n) {
      break;
    }

    const double a = src;
    double b = next;

    src = next;
    b = b <= a ? a + 1e-9 : b;
    const double spp = b - a;
    const int64_t f0 = (int64_t)floor(a);
    int64_t frame1 = (int64_t)ceil(b);
    frame1 = frame1 <= f0 ? f0 + 1 : frame1;
    DAW_LANE_COLUMN col;

    if (!(random ? daw_lane_render_column(lp->c, f0, frame1, &col)
                 : daw_lane_clip_column(lp->c, f0, frame1, &col))) {
      prev = -1;
      continue;
    }

    const float gain = view_gain(lp, t0);
    uint8_t outer[3];
    uint8_t inner[3];

    daw_lane_column_rgb(&col, outer, inner);
    if (lp->whole && (b <= (double)lp->first || a >= (double)lp->last)) {
      for (int i = 0; i < 3; i++) {
        /* not played: dimmed to a third */
        outer[i] = (uint8_t)((outer[i] + 2 * lp->bg[i]) / 3);
        inner[i] = (uint8_t)((inner[i] + 2 * lp->bg[i]) / 3);
      }
    }

    if (lp->raw && spp < 1.0) {
      /* a line through the samples */
      const int y = y_of(lp, raw_at(lp, a) * gain, mid);
      const int lo = prev < 0 || prev > y ? y : prev;
      const int hi = prev < 0 || prev < y ? y : prev;

      for (int d = lo; d <= hi; d++) {
        set(picture, x, d, inner);
      }

      prev = y;
      continue;
    }

    prev = -1;
    float lo = col.lo;
    float hi = col.hi;

    if (lp->raw) {
      /* the samples' own extent: a bin's is too wide */
      raw_extent(lp, a, b, &lo, &hi);
    }

    const float rms = daw_lane_wave_scale(lp->p, col.rms * gain);
    const int ya = y_of(lp, hi * gain, mid);
    const int yb = y_of(lp, lo * gain, mid);
    const int core = rms * mid >= 0.75f && !lp->raw;
    const int ra = core ? (int)lroundf(mid - rms * mid) : 1;
    const int rb = core ? (int)lroundf(mid + rms * mid) : 0;

    for (int y = ya; y <= yb; y++) {
      set(picture, x, y, y >= ra && y <= rb ? inner : outer);
    }
  }
}

/* a dot on every sample in view, when they're that far apart */
static void dots(const DAW_DETAIL_PAINT *lp, const PIC *picture) {
  const double a = daw_detail_frame_src(lp, lp->from);
  const double b = daw_detail_frame_src(lp, lp->from + lp->w * lp->fpp);

  if (!lp->raw || b <= a || (b - a) / lp->w >= DAW_DETAIL_DOT_SPP) {
    return;
  }

  uint8_t WHITE[3];
  daw_ui_pal((const unsigned char[3]){0xf4, 0xf4, 0xf4}, WHITE);
  const float mid = (float)(lp->h - 1) * 0.5f;
  const double px = lp->w / (b - a);

  for (int64_t frame = (int64_t)ceil(a); (double)frame < b; frame++) {
    if (frame < lp->raw_base || frame >= lp->raw_base + lp->raw_n) {
      continue;
    }

    const int x = (int)floor(((double)frame - a) * px);
    const double t = lp->from + x * lp->fpp;
    const float gain = view_gain(lp, t);
    const int y = y_of(lp, lp->raw[frame - lp->raw_base] * gain, mid);

    for (int dy = -1; dy <= 1; dy++) {
      for (int dx = -1; dx <= 1; dx++) {
        set(picture, x + dx, y + dy, WHITE);
      }
    }
  }
}

/* the song's beats down the picture, where they're apart enough */
static void beats(const DAW_DETAIL_PAINT *lp, const PIC *picture) {
  const DAW_TEMPO_MAP *tempo_map = &lp->p->tempo;
  const int64_t frame = daw_tempo_map_frame(tempo_map, lp->c->start);
  int64_t was = -1;
  int64_t last = -1;

  for (int x = 0; x < lp->w; x++) {
    const double t = lp->from + x * lp->fpp;
    const int64_t beat =
        daw_tempo_map_tick(tempo_map, frame + (int64_t)ceil(t)) / DAW_PPQN;

    if (was >= 0 && beat != was && (last < 0 || x - last >= 6)) {
      last = x;
      for (int y = 0; y < lp->h; y++) {
        unsigned char *q =
            picture->rgba + ((size_t)y * (size_t)picture->w + (size_t)x) * 4;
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

/* the fades as their gain from the bottom (silent) to the top, an
 * anti-aliased line (pen.h), and each one's handle on the top edge where
 * it ends: a square */
static void fades(const DAW_DETAIL_PAINT *lp, const PIC *picture) {
  const DAW_CLIP *clip = lp->c;
  for (int k = 0; k < 2; k++) {
    const int64_t len = k ? clip->fade_out : clip->fade_in;
    const double a = (double)(k ? lp->n - len : 0);
    const double b = (double)(k ? lp->n : len);
    const int held = lp->held == (k ? 3 : 2) || lp->held == (k ? 5 : 4);
    const uint8_t *ink = held ? lp->marker_sel : lp->marker;
    const float kk = daw_clip_fade_k(k ? clip->curve_out : clip->curve_in);
    /* the fade's span in px (fractional), cut to the view and a px past */
    const double xa = (a - lp->from) / lp->fpp;
    const double xb = (b - lp->from) / lp->fpp;
    const double x0 = xa > -1.0 ? xa : -1.0;
    const double x1 = xb < (double)lp->w ? xb : (double)lp->w;

    if (len > 0 && x0 < x1) {
      DAW_UI_PEN pen;
      daw_ui_pen_begin(&pen, picture->rgba, picture->w, picture->h, 1.5, ink);

      for (double x = x0;; x = x + 1.0 < x1 ? floor(x) + 1.0 : x1) {
        const double t = lp->from + x * lp->fpp;
        float u = (float)((k ? b - t : t - a) / (double)len);

        u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
        daw_ui_pen_to(
            &pen, x,
            (double)((1.0f - daw_clip_fade(u, kk)) * (float)(lp->h - 1)));

        if (x >= x1) {
          break;
        }
      }

      daw_ui_pen_lift(&pen);
    }

    const double hx = k ? xa : xb;
    const int hi = hx < -1e6 ? -1000000 : (hx > 1e6 ? 1000000 : (int)floor(hx));

    for (int dy = 0; dy < 7; dy++) {
      for (int dx = -3; dx <= 3; dx++) {
        set(picture, hi + dx, dy, ink);
      }
    }
  }
}

/* the whole sample's: a line down each end of what the clip plays, a
 * handle off its top inward (a bracket's) */
static void span(const DAW_DETAIL_PAINT *lp, const PIC *picture) {
  for (int k = 0; k < 2; k++) {
    const int x = daw_detail_frame_px(lp, (double)(k ? lp->last : lp->first));
    const uint8_t *ink = lp->held == 6 + k ? lp->marker_sel : lp->marker;

    for (int y = 0; y < lp->h; y++) {
      set(picture, x, y, ink);
      set(picture, x + (k ? -1 : 1), y, ink);
    }

    for (int dy = 0; dy < 4; dy++) {
      for (int dx = 0; dx < 9; dx++) {
        set(picture, k ? x - dx : x + dx, dy, ink);
        set(picture, k ? x - dx : x + dx, lp->h - 1 - dy, ink);
      }
    }
  }
}

void daw_detail_paint(const DAW_DETAIL_PAINT *lp, unsigned char *rgba) {
  const PIC picture = {rgba, lp->w, lp->h};
  for (int y = 0; y < lp->h; y++) {
    for (int x = 0; x < lp->w; x++) {
      set(&picture, x, y, lp->bg);
    }
  }

  /* the middle */
  for (int x = 0; x < lp->w; x++) {
    const unsigned char *q =
        rgba + ((size_t)(lp->h / 2) * (size_t)lp->w + (size_t)x) * 4;
    const uint8_t color[3] = {(uint8_t)(q[0] + 24), (uint8_t)(q[1] + 24),
                              (uint8_t)(q[2] + 24)};

    set(&picture, x, lp->h / 2, color);
  }

  if (!lp->whole) {
    beats(lp, &picture);
  }

  wave(lp, &picture);
  dots(lp, &picture);

  if (lp->whole) {
    span(lp, &picture);
    return;
  }

  fades(lp, &picture);
  for (size_t i = 0; lp->c->warp && i < lp->c->n_markers; i++) {
    const int x = daw_detail_marker_px(lp, i);
    const uint8_t *ink = (int)i == lp->picked ? lp->marker_sel : lp->marker;

    for (int y = 0; y < lp->h; y++) {
      set(&picture, x, y, ink);
    }

    for (int r = 0; r < 6; r++) {
      /* its handle */
      for (int dx = -(5 - r); dx <= 5 - r; dx++) {
        set(&picture, x + dx, r, ink);
      }
    }
  }
}
