#include "phaser.h"

#include "fx/dyn.h"
#include "fx/hilbert.h"
#include "fx/line.h"
#include "synth/osc.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST
#define TOGGLE DAW_SCALE_TOGGLE

enum { G_MAIN, G_PHASER, G_FLANGER, G_LFO };
static const char *const GROUPS[] = {"Main", "Phaser", "Flanger", "LFO"};
static const char *const MODES[] = {"phaser", "flanger"};
static const char *const STAGE_KINDS[] = {"first order", "second order"};
static const char *const SHAPES[] = {"sine", "triangle"};
static const char *const SCROLL_MODES[] = {"crossfade", "shift"};

static const DAW_PARAM_INFO INFO[PH_PARAMS] = {
    {1, "mode", "", 0, 1, 0, LIST, MODES, A, G_MAIN, NULL},
    {2, "notches", "", 1, DAW_PHASER_NOTCHES, 4, LIN, NULL, A, G_PHASER, NULL},
    {3, "freq", "Hz", 20, 18000, 800, LOG, NULL, A, G_PHASER, NULL},
    {4, "amount", "%", 0, 100, 50, LIN, NULL, A, G_PHASER, NULL},
    {5, "time", "ms", 0.1f, 20, 2, LOG, NULL, A, G_FLANGER, NULL},
    {6, "depth", "ms", 0, 10, 2, LIN, NULL, A, G_FLANGER, NULL},
    {7, "rate", "Hz", 0.01f, 20, 0.5f, LOG, NULL, A, G_LFO, NULL},
    {8, "phase", "deg", 0, 180, 0, LIN, NULL, A, G_LFO, NULL},
    {9, "feedback", "%", -95, 95, 0, LIN, NULL, A, G_MAIN, "fb"},
    {10, "barberpole", "", 0, 1, 0, TOGGLE, NULL, A, G_FLANGER, "barber"},
    {11, "scroll", "Hz", -2, 2, 0.5f, LIN, NULL, A, G_FLANGER, NULL},
    {12, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, G_MAIN, "mix"},
    {13, "stages", "", 0, 1, 0, LIST, STAGE_KINDS, A, G_PHASER, NULL},
    {14, "shape", "", 0, 1, 0, LIST, SHAPES, A, G_LFO, NULL},
    {15, "scroll mode", "", 0, 1, 0, LIST, SCROLL_MODES, A, G_FLANGER, NULL},
};

/* the longest delay the flanger reads: its time's top and its depth's,
 * frames to spare for the interpolation (every read at least 2 frames
 * back: its four points before the push) */
#define PH_MAX_MS 30
#define PH_RUN 32
#define PH_STAGES (2 * DAW_PHASER_NOTCHES)

typedef struct {
  uint32_t rate;
  int live, mode, notches, barber, second, triangle, shift;
  uint32_t phase, inc;                /* the LFO, a turn in 2^32 */
  uint32_t scroll;                    /* the barberpole's, a turn in 2^32 */
  int32_t scroll_inc;                 /* its pace, either way */
  float offset;                       /* the right side's lead, turns */
  UDSP_SMOOTH freq, amount;           /* Hz, octaves either way */
  UDSP_SMOOTH time, depth;            /* frames */
  UDSP_SMOOTH fb, mix;                /* fractions */
  float ap[2][PH_STAGES][2];          /* each stage's last in and out */
  float bq[2][DAW_PHASER_NOTCHES][2]; /* second order: the SVF's two */
  UDSP_HILBERT hb[2][2];              /* the shift's: [side][input, copy] */
  uint32_t rot;                       /* its turn, a turn in 2^32 */
  int32_t rot_inc;                    /* half the scroll's pace */
  float last[2]; /* the swept copy's last frame, fed back */
  UDSP_LINE line[2];
  float mem[]; /* the lines' */
} PH;

static uint32_t ph_line(uint32_t rate) {
  return udsp_line_size(PH_MAX_MS * rate / 1000 + 4);
}

static size_t ph_size(const DAW_SETUP *setup) {
  return sizeof(PH) + 2 * (size_t)ph_line(setup->rate) * sizeof(float);
}

static void ph_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  PH *phaser = state;
  const uint32_t line_len = ph_line(setup->rate);
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  phaser->rate = setup->rate;
  udsp_line_init(&phaser->line[0], phaser->mem, line_len);
  udsp_line_init(&phaser->line[1], phaser->mem + line_len, line_len);
  udsp_smooth_init(&phaser->freq, 800.0f, frames);
  udsp_smooth_init(&phaser->amount, 0.5f * DAW_PHASER_OCTAVES, frames);
  udsp_smooth_init(&phaser->time, 2.0f * (float)setup->rate / 1000.0f, frames);
  udsp_smooth_init(&phaser->depth, 2.0f * (float)setup->rate / 1000.0f, frames);
  udsp_smooth_init(&phaser->fb, 0.0f, frames);
  udsp_smooth_init(&phaser->mix, 1.0f, frames);
  phaser->notches = 4;
  phaser->inc = udsp_osc_inc_hz(0.5, setup->rate);
  phaser->scroll_inc = (int32_t)udsp_osc_inc_hz(0.5, setup->rate);
}

static void ph_set(void *state, uint32_t i, float x) {
  PH *phaser = state;
  const float ms = (float)phaser->rate / 1000.0f;

  switch (i) {
  case PH_MODE:
    phaser->mode = x >= 0.5f;
    break;
  case PH_NOTCHES:
    phaser->notches = (int)(x + 0.5f);
    phaser->notches = phaser->notches < 1 ? 1
                      : phaser->notches > DAW_PHASER_NOTCHES
                          ? DAW_PHASER_NOTCHES
                          : phaser->notches;
    break;
  case PH_FREQ:
    daw_fx_glide(&phaser->freq, x, phaser->live);
    break;
  case PH_AMOUNT:
    daw_fx_glide(&phaser->amount, x * 0.01f * DAW_PHASER_OCTAVES, phaser->live);
    break;
  case PH_TIME:
    daw_fx_glide(&phaser->time, x * ms, phaser->live);
    break;
  case PH_DEPTH:
    daw_fx_glide(&phaser->depth, x * ms, phaser->live);
    break;
  case PH_RATE:
    phaser->inc = udsp_osc_inc_hz(x, phaser->rate);
    break;
  case PH_PHASE:
    phaser->offset = x / 360.0f;
    break;
  case PH_FEEDBACK:
    daw_fx_glide(&phaser->fb, x * 0.01f, phaser->live);
    break;
  case PH_BARBERPOLE:
    phaser->barber = x >= 0.5f;
    break;
  case PH_STAGE_KIND:
    phaser->second = x >= 0.5f;
    break;
  case PH_SHAPE:
    phaser->triangle = x >= 0.5f;
    break;
  case PH_SCROLL_MODE:
    phaser->shift = x >= 0.5f;
    break;
  case PH_SCROLL: {
    const uint32_t inc = udsp_osc_inc_hz(x < 0 ? -x : x, phaser->rate);
    phaser->scroll_inc = x < 0 ? -(int32_t)inc : (int32_t)inc;
    const uint32_t rot = udsp_osc_inc_hz(0.5f * (x < 0 ? -x : x), phaser->rate);

    phaser->rot_inc = x < 0 ? -(int32_t)rot : (int32_t)rot;
    break;
  }

  default:
    daw_fx_glide(&phaser->mix, x * 0.01f, phaser->live);
    break;
  }
}

/* turns in [0, 1): the fraction */
static float frac(float t) { return t - (float)(int)t; }

/* the LFO's turns for `count` frames, the right side's offset, into turns[2] */
static void lfo(PH *phaser, float turns[2][PH_RUN], uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    const float u =
        (float)(phaser->phase + i * phaser->inc) * (1.0f / 4294967296.0f);
    turns[0][i] = u;
    turns[1][i] = frac(u + phaser->offset);
  }

  phaser->phase += count * phaser->inc;
  if (phaser->triangle) {
    /* from its bottom at turn 0, its top half a turn on */
    for (int ch = 0; ch < 2; ch++) {
      for (uint32_t i = 0; i < count; i++) {
        const float u = frac(turns[ch][i]);
        turns[ch][i] = u < 0.5f ? 4.0f * u - 1.0f : 3.0f - 4.0f * u;
      }
    }

    return;
  }

  udsp_osc_sines(turns[0], turns[0], count);
  udsp_osc_sines(turns[1], turns[1], count);
}

/* a first-order allpass' coefficient at hz: (tan w - 1) / (tan w + 1), w
 * = pi hz / rate -- tan as a sine over a cosine, both c-µdsp's */
static void coefs(const PH *phaser, const float *hz, float *a, uint32_t count) {
  /* zeroed: the sines read all of a run, cppcheck can't see `count`'s bound */
  float samples[PH_RUN] = {0};
  float cosines[PH_RUN] = {0};
  const float nyquist = 0.49f * (float)phaser->rate;

  for (uint32_t i = 0; i < count; i++) {
    const float f = hz[i] < 10.0f ? 10.0f : hz[i] > nyquist ? nyquist : hz[i];
    samples[i] = f / (2.0f * (float)phaser->rate);
    cosines[i] = samples[i] + 0.25f;
  }

  udsp_osc_sines(samples, samples, count);
  udsp_osc_sines(cosines, cosines, count);

  for (uint32_t i = 0; i < count; i++) {
    a[i] = (samples[i] - cosines[i]) / (samples[i] + cosines[i]);
  }
}

/* second order: Simper's state-variable allpass at Q 1 / sqrt 2 (its
 * states keep their precision at 20 Hz, a direct form's poles don't):
 * g = tan(pi hz / rate), as a sine over a cosine, both c-µdsp's; a1 = 1 /
 * (1 + g (g + k)), k = sqrt 2 */
static void coefs2(const PH *phaser, const float *hz, float *g, float *a1,
                   uint32_t count) {
  float samples[PH_RUN] = {0};
  float cosines[PH_RUN] = {0};
  const float nyquist = 0.49f * (float)phaser->rate;

  for (uint32_t i = 0; i < count; i++) {
    /* Kilohearts' sweep stops at 20 Hz */
    const float f = hz[i] < 20.0f ? 20.0f : hz[i] > nyquist ? nyquist : hz[i];
    samples[i] = f / (2.0f * (float)phaser->rate);
    cosines[i] = samples[i] + 0.25f;
  }

  udsp_osc_sines(samples, samples, count);
  udsp_osc_sines(cosines, cosines, count);

  for (uint32_t i = 0; i < count; i++) {
    g[i] = samples[i] / cosines[i];
    a1[i] = 1.0f / (1.0f + g[i] * (g[i] + 1.41421356f));
  }
}

/* the second-order chain: a notch a stage */
static void phaser2_run(PH *phaser, float *io, uint32_t count,
                        const float *feedback, const float *mix,
                        float hz[2][PH_RUN]) {
  float g[2][PH_RUN];
  float a1[2][PH_RUN];

  coefs2(phaser, hz[0], g[0], a1[0], count);
  coefs2(phaser, hz[1], g[1], a1[1], count);

  for (uint32_t i = 0; i < count; i++) {
    for (int ch = 0; ch < 2; ch++) {
      const float x = io[2 * i + ch];
      const float gg = g[ch][i];
      const float k1 = a1[ch][i];
      const float k2 = gg * k1;
      const float k3 = gg * k2;
      float y = x + feedback[i] * phaser->last[ch];

      for (int s = 0; s < phaser->notches; s++) {
        float *silence = phaser->bq[ch][s];
        const float v3 = y - silence[1];
        const float v1 = k1 * silence[0] + k2 * v3;
        const float v2 = silence[1] + k2 * silence[0] + k3 * v3;

        silence[0] = 2.0f * v1 - silence[0];
        silence[1] = 2.0f * v2 - silence[1];
        y -= 2.82842712f * v1;
      }

      phaser->last[ch] = y;
      const float wet = 0.5f * (x + y);

      io[2 * i + ch] = x * (1.0f - mix[i]) + wet * mix[i];
    }
  }
}

static void phaser_run(PH *phaser, float *io, uint32_t count,
                       const float *feedback, const float *mix) {
  float turns[2][PH_RUN];
  float frame[PH_RUN];
  float amt[PH_RUN];
  float a[2][PH_RUN];

  lfo(phaser, turns, count);
  udsp_smooth_render(&phaser->freq, frame, count);
  udsp_smooth_render(&phaser->amount, amt, count);
  float hz[2][PH_RUN] = {{0}};

  for (int ch = 0; ch < 2; ch++) {
    for (uint32_t i = 0; i < count; i++) {
      hz[ch][i] = frame[i] * udsp_exp2f(amt[i] * turns[ch][i]);
    }
  }

  if (phaser->second) {
    phaser2_run(phaser, io, count, feedback, mix, hz);
    return;
  }

  coefs(phaser, hz[0], a[0], count);
  coefs(phaser, hz[1], a[1], count);
  const int stages = 2 * phaser->notches;

  for (uint32_t i = 0; i < count; i++) {
    for (int ch = 0; ch < 2; ch++) {
      const float x = io[2 * i + ch];
      const float coef = a[ch][i];
      float y = x + feedback[i] * phaser->last[ch];

      for (int s = 0; s < stages; s++) {
        float *silence = phaser->ap[ch][s];
        const float out = coef * (y - silence[1]) + silence[0];

        silence[0] = y;
        silence[1] = out;
        y = out;
      }

      phaser->last[ch] = y;
      const float wet = 0.5f * (x + y);

      io[2 * i + ch] = x * (1.0f - mix[i]) + wet * mix[i];
    }
  }
}

/* the barberpole as Kilohearts' (PH_SCROLL_MODE shift): the input up,
 * its copy down, from half a turn; each side a quarter of phase (in
 * turns) round the middle */
static void shift_run(PH *phaser, float *io, uint32_t count,
                      const float *feedback, const float *mix,
                      float delay[2][PH_RUN]) {
  /* zeroed: the sines read all of a run, cppcheck can't see `count`'s bound */
  float cosines[2][2][PH_RUN] = {{{0}}};
  float sn[2][2][PH_RUN] = {{{0}}};
  float gi[PH_RUN] = {0};
  float gc[PH_RUN] = {0};
  /* offset is phase in turns (Kilohearts' spread / 2): a quarter of it a
   * side */
  const float quarter = phaser->offset * 0.25f;

  for (uint32_t i = 0; i < count; i++) {
    const float u =
        (float)(phaser->rot + (uint32_t)((int32_t)i * phaser->rot_inc)) *
        (1.0f / 4294967296.0f);
    for (int ch = 0; ch < 2; ch++) {
      const float side = ch ? quarter : -quarter;
      for (int k = 0; k < 2; k++) {
        const float sg = k ? -1.0f : 1.0f;
        sn[ch][k][i] = frac(sg * (u + 0.5f + side) + 2.0f);
        cosines[ch][k][i] = frac(sn[ch][k][i] + 0.25f);
      }
    }

    gc[i] = mix[i] * 0.125f;
    gi[i] = gc[i] + 0.25f;
  }

  phaser->rot += (uint32_t)((int32_t)count * phaser->rot_inc);
  for (int ch = 0; ch < 2; ch++) {
    for (int k = 0; k < 2; k++) {
      udsp_osc_sines(cosines[ch][k], cosines[ch][k], count);
      udsp_osc_sines(sn[ch][k], sn[ch][k], count);
    }
  }

  udsp_osc_sines(gi, gi, count);
  udsp_osc_sines(gc, gc, count);

  for (uint32_t i = 0; i < count; i++) {
    for (int ch = 0; ch < 2; ch++) {
      const float x = io[2 * i + ch];
      const float got = udsp_line_read(&phaser->line[ch], delay[ch][i]);
      udsp_line_push(&phaser->line[ch], x + feedback[i] * phaser->last[ch]);
      float re;
      float im;
      float y;

      udsp_hilbert_step(&phaser->hb[ch][0], x, &re, &im);
      y = gi[i] * (re * cosines[ch][0][i] + im * sn[ch][0][i]);
      udsp_hilbert_step(&phaser->hb[ch][1], got, &re, &im);
      y += gc[i] * (re * cosines[ch][1][i] + im * sn[ch][1][i]);
      phaser->last[ch] = y;
      io[2 * i + ch] = y;
    }
  }
}

static void flanger_run(PH *phaser, float *io, uint32_t count,
                        const float *feedback, const float *mix) {
  float turns[2][PH_RUN];
  float base[PH_RUN];
  float depth[PH_RUN];

  udsp_smooth_render(&phaser->time, base, count);
  udsp_smooth_render(&phaser->depth, depth, count);
  /* the taps' delays and fades, [tap][side] */
  float delay[2][2][PH_RUN];
  float w[2][2][PH_RUN];

  if (phaser->barber && phaser->shift) {
    /* the time a frame short, swept by the LFO as the flanger is */
    lfo(phaser, turns, count);
    float ds[2][PH_RUN];

    for (int ch = 0; ch < 2; ch++) {
      for (uint32_t i = 0; i < count; i++) {
        const float x =
            base[i] - 1.0f + depth[i] * 0.5f * (1.0f + turns[ch][i]);
        ds[ch][i] = x < 2.0f ? 2.0f : x;
      }
    }

    shift_run(phaser, io, count, feedback, mix, ds);
    return;
  }

  if (phaser->barber) {
    for (uint32_t i = 0; i < count; i++) {
      const float u = (float)(phaser->scroll +
                              (uint32_t)((int32_t)i * phaser->scroll_inc)) *
                      (1.0f / 4294967296.0f);
      const float top = base[i] + depth[i];

      for (int k = 0; k < 2; k++) {
        for (int ch = 0; ch < 2; ch++) {
          const float phase =
              frac(u + 0.5f * (float)k + (ch ? phaser->offset : 0.0f));
          delay[k][ch][i] = top * phase < 2.0f ? 2.0f : top * phase;
          /* sin^2 of half a turn over the tap's sweep: 0 where it wraps */
          w[k][ch][i] = 0.5f * phase;
        }
      }
    }

    phaser->scroll += (uint32_t)((int32_t)count * phaser->scroll_inc);
    for (int k = 0; k < 2; k++) {
      for (int ch = 0; ch < 2; ch++) {
        udsp_osc_sines(w[k][ch], w[k][ch], count);
        for (uint32_t i = 0; i < count; i++) {
          w[k][ch][i] *= w[k][ch][i];
        }
      }
    }
  }

  else {
    lfo(phaser, turns, count);
    for (int ch = 0; ch < 2; ch++) {
      for (uint32_t i = 0; i < count; i++) {
        const float x = base[i] + depth[i] * 0.5f * (1.0f + turns[ch][i]);
        delay[0][ch][i] = x < 2.0f ? 2.0f : x;
      }
    }
  }

  const int taps = phaser->barber ? 2 : 1;
  for (uint32_t i = 0; i < count; i++) {
    for (int ch = 0; ch < 2; ch++) {
      float y = 0.0f;
      for (int k = 0; k < taps; k++) {
        const float r = udsp_line_read(&phaser->line[ch], delay[k][ch][i]);
        y += phaser->barber ? w[k][ch][i] * r : r;
      }

      const float x = io[2 * i + ch];
      udsp_line_push(&phaser->line[ch], x + feedback[i] * y);
      const float wet = 0.5f * (x + y);

      io[2 * i + ch] = x * (1.0f - mix[i]) + wet * mix[i];
    }
  }
}

static void ph_render(void *state, float *io, uint32_t frames) {
  PH *phaser = state;
  while (frames) {
    const uint32_t part = frames < PH_RUN ? frames : PH_RUN;
    float fb[PH_RUN];
    float mix[PH_RUN];

    udsp_smooth_render(&phaser->fb, fb, part);
    udsp_smooth_render(&phaser->mix, mix, part);

    if (phaser->mode) {
      flanger_run(phaser, io, part, fb, mix);
    }

    else {
      phaser_run(phaser, io, part, fb, mix);
    }

    io += 2 * part;
    frames -= part;
  }
}

static const DAW_SPLIT SPLIT = {ph_set, NULL, ph_render, NULL};

static void ph_process(void *state, const DAW_PROCESS *proc) {
  ((PH *)state)->live = 1;
  daw_process_split(state, proc, &SPLIT);
}

/* what rings on: the flanger's repeats to -60 dB (its longest delay a
 * repeat), the phaser's feedback through its allpasses a tenth of a
 * second a turn of it */
static uint32_t ph_tail(const void *state) {
  const PH *phaser = state;
  float feedback =
      phaser->fb.target < 0 ? -phaser->fb.target : phaser->fb.target;
  const float depth = phaser->mode
                          ? 2.0f + phaser->time.target + phaser->depth.target
                          : 0.1f * (float)phaser->rate;

  if (feedback < 0.001f) {
    return (uint32_t)depth;
  }

  feedback = feedback > 0.95f ? 0.95f : feedback;
  /* -60 dB: 3 / -log10(`feedback`) repeats, log10 as log2 over its 3.32 */
  return (uint32_t)((3.0f * 3.321928f / -udsp_log2f(feedback) + 1.0f) * depth);
}

const DAW_DEVICE_TYPE daw_phaser_type = {
    .id = "daw.phaser",
    .name = "Phaser-Flanger",
    .role = DAW_ROLE_EFFECT,
    .n_params = PH_PARAMS,
    .params = INFO,
    .size = ph_size,
    .init = ph_init,
    .set_param = ph_set,
    .process = ph_process,
    .tail = ph_tail,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
};
