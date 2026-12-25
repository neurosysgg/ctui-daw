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
  uint32_t count = 1;
  while (count < 2u * DAW_REVERSER_MAX_S * rate + 4) {
    count <<= 1;
  }

  return count;
}

static size_t rv_size(const DAW_SETUP *setup) {
  return sizeof(RV) + 2 * (size_t)rv_ring(setup->rate) * sizeof(float);
}

/* the slice the parameters and the tempo ask for, frames */
static uint32_t rv_slice(const RV *reverser) {
  const double s =
      reverser->p[RVS_SYNC] >= 0.5f
          ? daw_delay_beats((int)reverser->p[RVS_DIV]) * 60.0 / reverser->bpm
          : reverser->p[RVS_TIME] / 1000.0;
  const double top = (double)DAW_REVERSER_MAX_S * reverser->rate;
  const double f = s * reverser->rate;

  return (uint32_t)(f < 16.0 ? 16.0 : f > top ? top : f);
}

static void rv_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  RV *reverser = state;

  reverser->rate = setup->rate;
  reverser->mask = rv_ring(setup->rate) - 1;
  reverser->bpm = 120.0;

  for (uint32_t i = 0; i < RVS_PARAMS; i++) {
    reverser->p[i] = INFO[i].def;
  }

  udsp_smooth_init(&reverser->mix, 1.0f, daw_fx_smooth_frames(setup->rate));
}

static void rv_set(void *state, uint32_t i, float x) {
  RV *reverser = state;
  reverser->p[i] = x;

  if (i == RVS_MIX) {
    daw_fx_glide(&reverser->mix, x * 0.01f, reverser->live);
  }
}

/* smoothstep: 0 at 0, 1 at 1, and s(x) + s(1 - x) = 1 */
static float ease(float x) { return x * x * (3.0f - 2.0f * x); }

static void rv_render(void *state, float *io, uint32_t frames) {
  RV *reverser = state;
  for (uint32_t i = 0; i < frames; i++) {
    if (reverser->pos == 0) {
      /* a new grain: the last one fades out over its start */
      reverser->slice = rv_slice(reverser);
      uint32_t fade =
          (uint32_t)(reverser->p[RVS_FADE] * 0.01f * (float)reverser->slice);
      const uint32_t least = RVS_FADE_MS * reverser->rate / 1000;

      fade = fade < least ? least : fade;
      fade = fade > reverser->slice ? reverser->slice : fade;
      /* a free slot, else the one nearest its end */
      GRAIN *grain = &reverser->g[0];

      for (int k = 1; k < 3; k++) {
        if (reverser->g[k].len - reverser->g[k].n < grain->len - grain->n) {
          grain = &reverser->g[k];
        }
      }

      *grain = (GRAIN){reverser->w, 0, reverser->slice + fade, fade};
    }

    float y[2] = {0.0f, 0.0f};
    for (int k = 0; k < 3; k++) {
      GRAIN *grain = &reverser->g[k];
      if (grain->n >= grain->len) {
        continue;
      }

      const uint32_t at = (grain->start - 1 - grain->n) & reverser->mask;
      float w = 1.0f;

      if (grain->n < grain->fade) {
        w = ease((float)grain->n / (float)grain->fade);
      }

      else if (grain->n >= grain->len - grain->fade) {
        w = 1.0f - ease((float)(grain->n - (grain->len - grain->fade)) /
                        (float)grain->fade);
      }

      y[0] += w * reverser->buf[2 * at];
      y[1] += w * reverser->buf[2 * at + 1];
      grain->n++;
    }

    const float l = io[2 * i];
    const float right = io[2 * i + 1];

    reverser->buf[2 * reverser->w] = l;
    reverser->buf[2 * reverser->w + 1] = right;
    reverser->w = (reverser->w + 1) & reverser->mask;
    reverser->pos =
        reverser->pos + 1 >= reverser->slice ? 0 : reverser->pos + 1;
    const float mix = udsp_smooth_next(&reverser->mix);

    io[2 * i] = l * (1.0f - mix) + y[0] * mix;
    io[2 * i + 1] = right * (1.0f - mix) + y[1] * mix;
  }
}

static const DAW_SPLIT SPLIT = {rv_set, NULL, rv_render, NULL};

static void rv_process(void *state, const DAW_PROCESS *proc) {
  RV *reverser = state;
  reverser->bpm = proc->transport && proc->transport->bpm > 0.0
                      ? proc->transport->bpm
                      : 120.0;
  reverser->live = 1;
  daw_process_split(state, proc, &SPLIT);
}

/* the last grain: a slice and its fade */
static uint32_t rv_tail(const void *state) {
  const RV *reverser = state;
  return 2 * rv_slice(reverser);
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
