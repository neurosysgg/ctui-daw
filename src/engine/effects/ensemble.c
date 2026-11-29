#include "ensemble.h"

#include <math.h>

#include "fx/line.h"
#include "synth/lfo.h"
#include "synth/osc.h"

#include "fx.h"

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LIST DAW_SCALE_LIST

static const char *const MOTIONS[] = {"symmetric", "random"};

static const DAW_PARAM_INFO INFO[ENS_PARAMS] = {
    {1, "voices", "", 1, DAW_ENSEMBLE_VOICES, 6, LIN, NULL, A, 0, NULL},
    {2, "detune", "%", 0, 100, 25, LIN, NULL, A, 0, NULL},
    {3, "spread", "%", 0, 100, 50, LIN, NULL, A, 0, NULL},
    {4, "motion", "", 0, 1, 0, LIST, MOTIONS, A, 0, NULL},
    {5, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, 0, "mix"},
};

#define ENS_RUN 32

typedef struct {
  uint32_t rate;
  int live, voices, random;
  uint32_t centre; /* frames: the latency, the dry's delay */
  float span;      /* frames either way */
  UDSP_SMOOTH spread, mix;
  UDSP_LFO path[DAW_ENSEMBLE_VOICES]; /* symmetric: the pairs' the first 8 */
  UDSP_LINE line[2];
  float mem[]; /* the lines' */
} ENS;

static uint32_t ens_line(uint32_t rate) {
  const float most = DAW_ENSEMBLE_CENTRE_MS + DAW_ENSEMBLE_SPAN_MS;
  return udsp_line_size((uint32_t)(most * (float)rate / 1000.0f) + 4);
}

static size_t ens_size(const DAW_SETUP *s) {
  return sizeof(ENS) + 2 * (size_t)ens_line(s->rate) * sizeof(float);
}

static void ens_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  ENS *e = st;
  const uint32_t n = ens_line(s->rate), f = daw_fx_smooth_frames(s->rate);
  e->rate = s->rate;
  e->centre =
      (uint32_t)(DAW_ENSEMBLE_CENTRE_MS * (float)s->rate / 1000.0f + 0.5f);
  e->span = DAW_ENSEMBLE_SPAN_MS * (float)s->rate / 1000.0f;
  udsp_line_init(&e->line[0], e->mem, n);
  udsp_line_init(&e->line[1], e->mem + n, n);
  udsp_smooth_init(&e->spread, 0.5f, f);
  udsp_smooth_init(&e->mix, 1.0f, f);
  e->voices = 6;
  /* every path its own seed, and somewhere else along its turn: the
   * voices start on the move, apart */
  for (uint32_t k = 0; k < DAW_ENSEMBLE_VOICES; k++) {
    udsp_lfo_init(&e->path[k], UDSP_LFO_SMOOTH, 0x9e3779b9u * (k + 1));
    e->path[k].phase = 0x61c88647u * k;
  }
}

static void ens_set(void *st, uint32_t i, float x) {
  ENS *e = st;
  switch (i) {
  case ENS_VOICES: {
    const int v = (int)(x + 0.5f);
    e->voices = v < 2 ? 2 : v > DAW_ENSEMBLE_VOICES ? DAW_ENSEMBLE_VOICES : v;
    break;
  }
  case ENS_DETUNE: {
    const float d = x * 0.01f;
    const uint32_t inc =
        udsp_osc_inc_hz((1.0f + 20.0f * d * d) / DAW_ENSEMBLE_TURN_S, e->rate);
    for (int k = 0; k < DAW_ENSEMBLE_VOICES; k++) {
      e->path[k].inc = inc;
    }
    break;
  }
  case ENS_SPREAD:
    daw_fx_glide(&e->spread, x * 0.01f, e->live);
    break;
  case ENS_MOTION:
    e->random = x >= 0.5f;
    break;
  default:
    daw_fx_glide(&e->mix, x * 0.01f, e->live);
    break;
  }
}

/* a path's n values, a frame on each */
static void path_run(UDSP_LFO *l, float *out, uint32_t n) {
  for (uint32_t i = 0; i < n; i++) {
    udsp_lfo_advance(l, 1);
    out[i] = udsp_lfo_value(l);
  }
}

/* n frames (up to ENS_RUN): every read reaches back before the run (the
 * centre less the span: 4.3 ms), so the run's reads first, its pushes
 * after */
static void ens_run(ENS *e, float *io, uint32_t n) {
  const int voices = e->voices, paths = e->random ? voices : (voices + 1) / 2;
  /* zeroed: the sines and paths fill all of a run, the analyzers can't
   * see n's bound */
  float sp[ENS_RUN], mix[ENS_RUN], near[ENS_RUN] = {0}, far[ENS_RUN] = {0};
  float val[DAW_ENSEMBLE_VOICES][ENS_RUN] = {{0}};
  udsp_smooth_render(&e->spread, sp, n);
  udsp_smooth_render(&e->mix, mix, n);
  /* the equal-power law: a side's gain cos (pi / 4 (1 -+ spread)) */
  for (uint32_t i = 0; i < n; i++) {
    far[i] = (1.0f - sp[i]) * 0.125f;
    near[i] = far[i] + 0.25f;
  }
  udsp_osc_sines(near, near, n);
  udsp_osc_sines(far, far, n);
  const float g = sqrtf(2.0f / (float)voices);
  const float mid = sqrtf(1.0f / (float)voices);
  for (int k = 0; k < paths; k++) {
    path_run(&e->path[k], val[k], n);
  }
  float wet[2][ENS_RUN] = {{0}}, d[ENS_RUN], tap[ENS_RUN];
  for (int v = 0; v < voices; v++) {
    const int pair = v / 2, odd = v & 1;
    const float *p = val[e->random ? v : pair];
    const float span = e->random || !odd ? e->span : -e->span;
    const float sign = pair & 1 ? -g : g;
    for (uint32_t i = 0; i < n; i++) {
      d[i] = (float)e->centre + span * p[i];
    }
    for (int ch = 0; ch < 2; ch++) {
      udsp_line_reads(&e->line[ch], d, tap, n);
      /* even voices lean right, odd ones left; an odd count's first in
       * the middle */
      const float *side = (ch == 0) == (odd != 0) ? near : far;
      if (voices & 1 && v == 0) {
        for (uint32_t i = 0; i < n; i++) {
          wet[ch][i] += mid * tap[i];
        }
      } else {
        for (uint32_t i = 0; i < n; i++) {
          wet[ch][i] += sign * side[i] * tap[i];
        }
      }
    }
  }
  for (uint32_t i = 0; i < n; i++) {
    d[i] = (float)e->centre;
  }
  for (int ch = 0; ch < 2; ch++) {
    float x[ENS_RUN] = {0};
    udsp_line_reads(&e->line[ch], d, tap, n);
    for (uint32_t i = 0; i < n; i++) {
      x[i] = io[2 * i + ch];
      io[2 * i + ch] = tap[i] * (1.0f - mix[i]) + wet[ch][i] * mix[i];
    }
    udsp_line_write(&e->line[ch], x, n);
  }
}

static void ens_render(void *st, float *io, uint32_t frames) {
  while (frames) {
    const uint32_t n = frames < ENS_RUN ? frames : ENS_RUN;
    ens_run(st, io, n);
    io += 2 * n;
    frames -= n;
  }
}

static const DAW_SPLIT ENS_SPLIT = {ens_set, NULL, ens_render, NULL};

static void ens_process(void *st, const DAW_PROCESS *p) {
  ((ENS *)st)->live = 1;
  daw_process_split(st, p, &ENS_SPLIT);
}

static uint32_t ens_latency(const void *st) {
  return ((const ENS *)st)->centre;
}

/* the latest voice's last echo */
static uint32_t ens_tail(const void *st) {
  const ENS *e = st;
  return e->centre + (uint32_t)e->span + 4;
}

const DAW_DEVICE_TYPE daw_ensemble_type = {
    .id = "daw.ensemble",
    .name = "Ensemble",
    .role = DAW_ROLE_EFFECT,
    .n_params = ENS_PARAMS,
    .params = INFO,
    .size = ens_size,
    .init = ens_init,
    .set_param = ens_set,
    .process = ens_process,
    .latency = ens_latency,
    .tail = ens_tail,
};
