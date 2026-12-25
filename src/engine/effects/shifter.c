#include "shifter.h"

#include "fx/eq.h"
#include "fx/hilbert.h"
#include "synth/osc.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LIST DAW_SCALE_LIST
#define TOGGLE DAW_SCALE_TOGGLE

static const char *const GROUPS[] = {"Shift"};
static const char *const MODES[] = {"shift", "ring"};

static const DAW_PARAM_INFO INFO[SH_PARAMS] = {
    {1, "mode", "", 0, 1, 0, LIST, MODES, A, 0, NULL},
    {2, "shift", "Hz", -DAW_SHIFTER_MAX_HZ, DAW_SHIFTER_MAX_HZ, 0, LIN, NULL, A,
     0, NULL},
    {3, "wide", "", 0, 1, 0, TOGGLE, NULL, A, 0, NULL},
    {4, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, 0, "mix"},
};

#define SH_RUN 32
/* what comes out near 0 Hz, shifting down: a 2nd-order Butterworth low
 * cut less a share of what it cut, at 0 dB above it, its corner going
 * with the shift (Kilohearts' Frequency Shifter's, measured: 97.7 Hz at
 * -769, -25 dB under 10 Hz, -4.4 at 80, within 0.53 dB; the same curve
 * over f / shift from -100 to -3000); up, none */
#define SH_CUT_PER_HZ 0.12707f
#define SH_CUT_LEFT 0.0525f

typedef struct {
  uint32_t rate;
  int live, ring, wide;
  uint32_t phase; /* the oscillator, a turn in 2^32 */
  int32_t inc;    /* its pace, either way */
  UDSP_SMOOTH mix;
  UDSP_HILBERT h[2];      /* a side's */
  UDSP_HILBERT out[2][2]; /* a side's, the shifted's real and imaginary */
  UDSP_EQ_BAND cut;
  int down; /* shifting down: the low cut on */
} SH;

static size_t sh_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(SH);
}

static void sh_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  SH *h = state;

  h->rate = setup->rate;
  udsp_smooth_init(&h->mix, 1.0f, daw_fx_smooth_frames(setup->rate));
  udsp_eq_reset(&h->cut);
}

static void sh_set(void *state, uint32_t i, float x) {
  SH *h = state;
  switch (i) {
  case SH_MODE:
    h->ring = x >= 0.5f;
    break;
  case SH_SHIFT: {
    const uint32_t inc = udsp_osc_inc_hz(x < 0 ? -x : x, h->rate);
    h->inc = x < 0 ? -(int32_t)inc : (int32_t)inc;
    h->down = x < 0;
    /* its state kept: the corner moves with the shift, at once */
    udsp_eq_set(&h->cut, UDSP_EQ_LOW_CUT_12, SH_CUT_PER_HZ * (x < 0 ? -x : x),
                0.70710678f, 0.0f, h->rate);
    break;
  }

  case SH_WIDE:
    h->wide = x >= 0.5f;
    break;
  default:
    daw_fx_glide(&h->mix, x * 0.01f, h->live);
    break;
  }
}

static void sh_render(void *state, float *io, uint32_t frames) {
  SH *h = state;
  while (frames) {
    const uint32_t part = frames < SH_RUN ? frames : SH_RUN;
    /* zeroed: the sines read all of a run, cppcheck can't see `part`'s bound */
    float cosines[SH_RUN] = {0};
    float sines[SH_RUN] = {0};
    float mix[SH_RUN];

    for (uint32_t i = 0; i < part; i++) {
      const uint32_t p = h->phase + (uint32_t)((int32_t)i * h->inc);
      sines[i] = (float)p * (1.0f / 4294967296.0f);
      cosines[i] = sines[i] + 0.25f;
      cosines[i] -= (float)(int)cosines[i];
    }

    h->phase += (uint32_t)((int32_t)part * h->inc);
    udsp_osc_sines(sines, sines, part);
    udsp_osc_sines(cosines, cosines, part);
    udsp_smooth_render(&h->mix, mix, part);
    float w[2 * SH_RUN];
    float cut[2 * SH_RUN];

    for (uint32_t i = 0; i < part; i++) {
      for (int ch = 0; ch < 2; ch++) {
        float re;
        float im;
        udsp_hilbert_step(&h->h[ch], io[2 * i + ch], &re, &im);

        /* the second chain leads: re cos + im sin moves up; the right
         * side the other way, wide (its sine's sign turned) */
        const float sn = h->wide && ch ? -sines[i] : sines[i];
        float y = re * cosines[i];

        if (!h->ring) {
          /* the shifted signal (a + ib) through a second pair, only its
           * positive frequencies kept: what a shift down moves below 0
           * Hz goes, not folded back up (Kilohearts' Frequency Shifter's,
           * measured: -55 .. -77 dB) */
          const float a = re * cosines[i] + im * sn;
          const float b = re * sn - im * cosines[i];
          float ar;
          float ai;
          float br;
          float bi;

          udsp_hilbert_step(&h->out[ch][0], a, &ar, &ai);
          udsp_hilbert_step(&h->out[ch][1], b, &br, &bi);
          y = 0.5f * (ar + bi);
        }

        w[2 * i + ch] = cut[2 * i + ch] = y;
      }
    }

    if (!h->ring && h->down) {
      udsp_eq_stereo(&h->cut, cut, part);
      for (uint32_t i = 0; i < 2 * part; i++) {
        w[i] = (cut[i] - SH_CUT_LEFT * w[i]) * (1.0f / (1.0f - SH_CUT_LEFT));
      }
    }

    for (uint32_t i = 0; i < part; i++) {
      for (int ch = 0; ch < 2; ch++) {
        const float x = io[2 * i + ch];
        io[2 * i + ch] = x * (1.0f - mix[i]) + w[2 * i + ch] * mix[i];
      }
    }

    io += 2 * part;
    frames -= part;
  }
}

static const DAW_SPLIT SPLIT = {sh_set, NULL, sh_render, NULL};

static void sh_process(void *state, const DAW_PROCESS *proc) {
  ((SH *)state)->live = 1;
  daw_process_split(state, proc, &SPLIT);
}

const DAW_DEVICE_TYPE daw_shifter_type = {
    .id = "daw.shifter",
    .name = "Shifter",
    .role = DAW_ROLE_EFFECT,
    .n_params = SH_PARAMS,
    .params = INFO,
    .size = sh_size,
    .init = sh_init,
    .set_param = sh_set,
    .process = sh_process,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
};
