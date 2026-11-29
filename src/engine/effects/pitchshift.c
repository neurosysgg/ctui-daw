#include "pitchshift.h"

#include "fx/line.h"
#include "synth/osc.h"
#include "synth/pitch.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG

static const char *const GROUPS[] = {"Pitch", "Out"};

static const DAW_PARAM_INFO INFO[PS_PARAMS] = {
    {1, "pitch", "st", -24, 24, 0, LIN, NULL, A, 0, NULL},
    {2, "grain", "ms", 5, DAW_PITCHSHIFT_MAX_MS, 50, LOG, NULL, A, 0, NULL},
    {3, "jitter", "%", 0, 100, 0, LIN, NULL, A, 0, NULL},
    {4, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, 1, "mix"},
};

#define PS_RUN 32
/* a tap's shortest delay, frames: the line's interpolation reads 2 back */
#define PS_MIN 2.0f

typedef struct {
  uint32_t rate;
  int live;
  double phase, inc;  /* the sweep, a grain's share a frame; tap 0's */
  double ratio;       /* the pitch's */
  float grain;        /* frames, from the next start */
  float g[2], off[2]; /* each tap's grain and its jitter's offset, frames */
  float jitter;       /* a share of a grain */
  uint32_t seed;
  UDSP_SMOOTH mix;
  UDSP_LINE line[2];
  float mem[]; /* the lines' */
} PS;

static uint32_t ps_line(uint32_t rate) {
  /* a grain, its jitter's grain more, the interpolation's frames */
  return udsp_line_size(2 * DAW_PITCHSHIFT_MAX_MS * rate / 1000 + 8);
}

static size_t ps_size(const DAW_SETUP *s) {
  return sizeof(PS) + 2 * (size_t)ps_line(s->rate) * sizeof(float);
}

static void ps_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  PS *p = st;
  const uint32_t n = ps_line(s->rate);
  p->rate = s->rate;
  udsp_line_init(&p->line[0], p->mem, n);
  udsp_line_init(&p->line[1], p->mem + n, n);
  p->grain = 0.05f * (float)s->rate;
  p->g[0] = p->g[1] = p->grain;
  p->seed = 0x9e3779b9u;
  p->ratio = 1.0;
  udsp_smooth_init(&p->mix, 1.0f, daw_fx_smooth_frames(s->rate));
}

static void ps_set(void *st, uint32_t i, float x) {
  PS *p = st;
  switch (i) {
  case PS_PITCH:
    p->ratio = udsp_exp2(x / 12.0);
    break;
  case PS_GRAIN:
    p->grain = x * (float)p->rate / 1000.0f;
    if (!p->live) {
      p->g[0] = p->g[1] = p->grain;
    }
    break;
  case PS_JITTER:
    p->jitter = x * 0.01f;
    break;
  default:
    daw_fx_glide(&p->mix, x * 0.01f, p->live);
    break;
  }
  /* the delay moves 1 - ratio frames a frame: a grain's share */
  p->inc = (1.0 - p->ratio) / p->grain;
}

static float rnd(PS *p) {
  p->seed ^= p->seed << 13;
  p->seed ^= p->seed >> 17;
  p->seed ^= p->seed << 5;
  return (float)(p->seed >> 8) * (1.0f / 16777216.0f);
}

static void ps_render(void *st, float *io, uint32_t frames) {
  PS *p = st;
  while (frames) {
    const uint32_t n = frames < PS_RUN ? frames : PS_RUN;
    float w[2][PS_RUN], d[2][PS_RUN], mix[PS_RUN], dry[PS_RUN] = {0};
    udsp_smooth_render(&p->mix, mix, n);
    /* the plugin's dry / wet holds the power: cos and sin of a quarter
     * turn's share (measured) */
    for (uint32_t i = 0; i < n; i++) {
      dry[i] = 0.25f * (1.0f - mix[i]);
      mix[i] *= 0.25f;
    }
    udsp_osc_sines(dry, dry, n);
    udsp_osc_sines(mix, mix, n);
    for (uint32_t i = 0; i < n; i++) {
      double ph[2];
      for (int k = 0; k < 2; k++) {
        ph[k] = p->phase + 0.5 * k;
        ph[k] -= ph[k] >= 1.0 ? 1.0 : 0.0;
        d[k][i] = PS_MIN + p->off[k] + (float)ph[k] * p->g[k];
        w[k][i] = 0.5f * (float)ph[k]; /* sin^2 of half a turn: 0 at the jump */
      }
      p->phase += p->inc;
      p->phase += p->phase < 0.0 ? 1.0 : p->phase >= 1.0 ? -1.0 : 0.0;
      /* a tap starting over (its phase through the turn, either way): its
       * grain and its jitter anew */
      for (int k = 0; k < 2; k++) {
        double now = p->phase + 0.5 * k;
        now -= now >= 1.0 ? 1.0 : 0.0;
        if (now - ph[k] > 0.5 || ph[k] - now > 0.5) {
          p->g[k] = p->grain;
          p->off[k] = p->jitter * p->grain * rnd(p);
        }
      }
    }
    for (int k = 0; k < 2; k++) {
      udsp_osc_sines(w[k], w[k], n);
      for (uint32_t i = 0; i < n; i++) {
        w[k][i] *= w[k][i];
      }
    }
    for (uint32_t i = 0; i < n; i++) {
      for (int ch = 0; ch < 2; ch++) {
        const float y = w[0][i] * udsp_line_read(&p->line[ch], d[0][i]) +
                        w[1][i] * udsp_line_read(&p->line[ch], d[1][i]);
        const float x = io[2 * i + ch];
        udsp_line_push(&p->line[ch], x);
        io[2 * i + ch] = x * dry[i] + y * mix[i];
      }
    }
    io += 2 * n;
    frames -= n;
  }
}

static const DAW_SPLIT SPLIT = {ps_set, NULL, ps_render, NULL};

static void ps_process(void *st, const DAW_PROCESS *p) {
  ((PS *)st)->live = 1;
  daw_process_split(st, p, &SPLIT);
}

/* what's in the line: a grain and its jitter */
static uint32_t ps_tail(const void *st) {
  const PS *p = st;
  return (uint32_t)(2.0f * p->grain + PS_MIN + 4.0f);
}

const DAW_DEVICE_TYPE daw_pitchshift_type = {
    .id = "daw.pitchshift",
    .name = "Pitch Shifter",
    .role = DAW_ROLE_EFFECT,
    .n_params = PS_PARAMS,
    .params = INFO,
    .size = ps_size,
    .init = ps_init,
    .set_param = ps_set,
    .process = ps_process,
    .tail = ps_tail,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
};
