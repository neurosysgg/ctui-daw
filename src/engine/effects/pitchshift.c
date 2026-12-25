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

static size_t ps_size(const DAW_SETUP *setup) {
  return sizeof(PS) + 2 * (size_t)ps_line(setup->rate) * sizeof(float);
}

static void ps_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  PS *shifter = state;
  const uint32_t line_len = ps_line(setup->rate);

  shifter->rate = setup->rate;
  udsp_line_init(&shifter->line[0], shifter->mem, line_len);
  udsp_line_init(&shifter->line[1], shifter->mem + line_len, line_len);
  shifter->grain = 0.05f * (float)setup->rate;
  shifter->g[0] = shifter->g[1] = shifter->grain;
  shifter->seed = 0x9e3779b9u;
  shifter->ratio = 1.0;
  udsp_smooth_init(&shifter->mix, 1.0f, daw_fx_smooth_frames(setup->rate));
}

static void ps_set(void *state, uint32_t i, float x) {
  PS *shifter = state;
  switch (i) {
  case PS_PITCH:
    shifter->ratio = udsp_exp2(x / 12.0);
    break;
  case PS_GRAIN:
    shifter->grain = x * (float)shifter->rate / 1000.0f;
    if (!shifter->live) {
      shifter->g[0] = shifter->g[1] = shifter->grain;
    }

    break;
  case PS_JITTER:
    shifter->jitter = x * 0.01f;
    break;
  default:
    daw_fx_glide(&shifter->mix, x * 0.01f, shifter->live);
    break;
  }

  /* the delay moves 1 - ratio frames a frame: a grain's share */
  shifter->inc = (1.0 - shifter->ratio) / shifter->grain;
}

static float rnd(PS *shifter) {
  shifter->seed ^= shifter->seed << 13;
  shifter->seed ^= shifter->seed >> 17;
  shifter->seed ^= shifter->seed << 5;

  return (float)(shifter->seed >> 8) * (1.0f / 16777216.0f);
}

static void ps_render(void *state, float *io, uint32_t frames) {
  PS *shifter = state;
  while (frames) {
    const uint32_t part = frames < PS_RUN ? frames : PS_RUN;
    float w[2][PS_RUN];
    float delay[2][PS_RUN];
    float mix[PS_RUN];
    float dry[PS_RUN] = {0};

    udsp_smooth_render(&shifter->mix, mix, part);
    /* the plugin's dry / wet holds the power: cos and sin of a quarter
     * turn's share (measured) */
    for (uint32_t i = 0; i < part; i++) {
      dry[i] = 0.25f * (1.0f - mix[i]);
      mix[i] *= 0.25f;
    }

    udsp_osc_sines(dry, dry, part);
    udsp_osc_sines(mix, mix, part);

    for (uint32_t i = 0; i < part; i++) {
      double ph[2];
      for (int k = 0; k < 2; k++) {
        ph[k] = shifter->phase + 0.5 * k;
        ph[k] -= ph[k] >= 1.0 ? 1.0 : 0.0;
        delay[k][i] = PS_MIN + shifter->off[k] + (float)ph[k] * shifter->g[k];
        w[k][i] = 0.5f * (float)ph[k]; /* sin^2 of half a turn: 0 at the jump */
      }

      shifter->phase += shifter->inc;
      shifter->phase += shifter->phase < 0.0    ? 1.0
                        : shifter->phase >= 1.0 ? -1.0
                                                : 0.0;

      /* a tap starting over (its phase through the turn, either way): its
       * grain and its jitter anew */
      for (int k = 0; k < 2; k++) {
        double now = shifter->phase + 0.5 * k;
        now -= now >= 1.0 ? 1.0 : 0.0;

        if (now - ph[k] > 0.5 || ph[k] - now > 0.5) {
          shifter->g[k] = shifter->grain;
          shifter->off[k] = shifter->jitter * shifter->grain * rnd(shifter);
        }
      }
    }

    for (int k = 0; k < 2; k++) {
      udsp_osc_sines(w[k], w[k], part);
      for (uint32_t i = 0; i < part; i++) {
        w[k][i] *= w[k][i];
      }
    }

    for (uint32_t i = 0; i < part; i++) {
      for (int ch = 0; ch < 2; ch++) {
        const float y =
            w[0][i] * udsp_line_read(&shifter->line[ch], delay[0][i]) +
            w[1][i] * udsp_line_read(&shifter->line[ch], delay[1][i]);
        const float x = io[2 * i + ch];

        udsp_line_push(&shifter->line[ch], x);
        io[2 * i + ch] = x * dry[i] + y * mix[i];
      }
    }

    io += 2 * part;
    frames -= part;
  }
}

static const DAW_SPLIT SPLIT = {ps_set, NULL, ps_render, NULL};

static void ps_process(void *state, const DAW_PROCESS *proc) {
  ((PS *)state)->live = 1;
  daw_process_split(state, proc, &SPLIT);
}

/* what's in the line: a grain and its jitter */
static uint32_t ps_tail(const void *state) {
  const PS *shifter = state;
  return (uint32_t)(2.0f * shifter->grain + PS_MIN + 4.0f);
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
