#include "reverser.h"

#include "effects.h"
#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST
#define TOGGLE DAW_SCALE_TOGGLE

static const char *const GROUPS[] = {"Slice", "Out"};

static const DAW_PARAM_INFO INFO[RVS_PARAMS] = {
    {1, "sync", "", 0, 1, 1, TOGGLE, NULL, A, 0, NULL},
    {2, "division", "", 0, DAW_DELAY_DIVS - 1, 5, LIST, daw_delay_divs, A, 0,
     "div"},
    {3, "time", "ms", 10, 1000 * DAW_REVERSER_MAX_S, 250, LOG, NULL, A, 0,
     NULL},
    {4, "crossfade", "%", 0, 100, 30, LIN, NULL, A, 0, "fade"},
    {5, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, 1, "mix"},
};

/* the shortest fade, ms: a switch at the slice's turn would click */
#define RVS_FADE_MS 2

typedef struct {
  uint32_t start; /* the write position it began at */
  uint32_t n, len, fade;
} GRAIN;

typedef struct {
  uint32_t rate, mask, w; /* the ring's size - 1, its write position */
  int live;
  float p[RVS_PARAMS];
  double bpm;
  uint32_t pos, slice; /* frames into the slice, its length */
  GRAIN g[3];          /* the one fading in, the one fading out (and one more
                          while a shorter slice outruns a fade) */
  UDSP_SMOOTH mix;
  float buf[]; /* the ring, interleaved stereo */
} RV;

static uint32_t rv_ring(uint32_t rate) {
  /* a slice and its fade back, at most two slices: a power of two */
  uint32_t n = 1;
  while (n < 2u * DAW_REVERSER_MAX_S * rate + 4) {
    n <<= 1;
  }
  return n;
}

static size_t rv_size(const DAW_SETUP *s) {
  return sizeof(RV) + 2 * (size_t)rv_ring(s->rate) * sizeof(float);
}

/* the slice the parameters and the tempo ask for, frames */
static uint32_t rv_slice(const RV *r) {
  const double s = r->p[RVS_SYNC] >= 0.5f
                       ? daw_delay_beats((int)r->p[RVS_DIV]) * 60.0 / r->bpm
                       : r->p[RVS_TIME] / 1000.0;
  const double top = (double)DAW_REVERSER_MAX_S * r->rate;
  const double f = s * r->rate;
  return (uint32_t)(f < 16.0 ? 16.0 : f > top ? top : f);
}

static void rv_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  RV *r = st;
  r->rate = s->rate;
  r->mask = rv_ring(s->rate) - 1;
  r->bpm = 120.0;
  for (uint32_t i = 0; i < RVS_PARAMS; i++) {
    r->p[i] = INFO[i].def;
  }
  udsp_smooth_init(&r->mix, 1.0f, daw_fx_smooth_frames(s->rate));
}

static void rv_set(void *st, uint32_t i, float x) {
  RV *r = st;
  r->p[i] = x;
  if (i == RVS_MIX) {
    daw_fx_glide(&r->mix, x * 0.01f, r->live);
  }
}

/* smoothstep: 0 at 0, 1 at 1, and s(x) + s(1 - x) = 1 */
static float ease(float x) { return x * x * (3.0f - 2.0f * x); }

static void rv_render(void *st, float *io, uint32_t frames) {
  RV *r = st;
  for (uint32_t i = 0; i < frames; i++) {
    if (r->pos == 0) {
      /* a new grain: the last one fades out over its start */
      r->slice = rv_slice(r);
      uint32_t fade = (uint32_t)(r->p[RVS_FADE] * 0.01f * (float)r->slice);
      const uint32_t least = RVS_FADE_MS * r->rate / 1000;
      fade = fade < least ? least : fade;
      fade = fade > r->slice ? r->slice : fade;
      /* a free slot, else the one nearest its end */
      GRAIN *g = &r->g[0];
      for (int k = 1; k < 3; k++) {
        if (r->g[k].len - r->g[k].n < g->len - g->n) {
          g = &r->g[k];
        }
      }
      *g = (GRAIN){r->w, 0, r->slice + fade, fade};
    }
    float y[2] = {0.0f, 0.0f};
    for (int k = 0; k < 3; k++) {
      GRAIN *g = &r->g[k];
      if (g->n >= g->len) {
        continue;
      }
      const uint32_t at = (g->start - 1 - g->n) & r->mask;
      float w = 1.0f;
      if (g->n < g->fade) {
        w = ease((float)g->n / (float)g->fade);
      } else if (g->n >= g->len - g->fade) {
        w = 1.0f - ease((float)(g->n - (g->len - g->fade)) / (float)g->fade);
      }
      y[0] += w * r->buf[2 * at];
      y[1] += w * r->buf[2 * at + 1];
      g->n++;
    }
    const float l = io[2 * i], rr = io[2 * i + 1];
    r->buf[2 * r->w] = l;
    r->buf[2 * r->w + 1] = rr;
    r->w = (r->w + 1) & r->mask;
    r->pos = r->pos + 1 >= r->slice ? 0 : r->pos + 1;
    const float m = udsp_smooth_next(&r->mix);
    io[2 * i] = l * (1.0f - m) + y[0] * m;
    io[2 * i + 1] = rr * (1.0f - m) + y[1] * m;
  }
}

static const DAW_SPLIT SPLIT = {rv_set, NULL, rv_render, NULL};

static void rv_process(void *st, const DAW_PROCESS *p) {
  RV *r = st;
  r->bpm = p->transport && p->transport->bpm > 0.0 ? p->transport->bpm : 120.0;
  r->live = 1;
  daw_process_split(st, p, &SPLIT);
}

/* the last grain: a slice and its fade */
static uint32_t rv_tail(const void *st) {
  const RV *r = st;
  return 2 * rv_slice(r);
}

const DAW_DEVICE_TYPE daw_reverser_type = {
    .id = "daw.reverser",
    .name = "Reverser",
    .role = DAW_ROLE_EFFECT,
    .n_params = RVS_PARAMS,
    .params = INFO,
    .size = rv_size,
    .init = rv_init,
    .set_param = rv_set,
    .process = rv_process,
    .tail = rv_tail,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
};
