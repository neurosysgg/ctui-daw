#include "vocoder.h"

#include <math.h>
#include <string.h>

#include "analysis/yin.h"
#include "fx/bank.h"
#include "fx/dyn.h"
#include "fx/eq.h"
#include "fx/gain.h"
#include "synth/osc.h"

#include "dynamics.h"
#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define INT DAW_SCALE_INT
#define LIST DAW_SCALE_LIST
#define TOGGLE DAW_SCALE_TOGGLE

/* (Noise and Tracking: the carriers' own, appended -- a group's index is
 * what a folded group is saved by) */
enum { G_CARRIER, G_BANK, G_ENV, G_OUT, G_UNISON, G_PASS, G_NOISE, G_TRACK };
static const char *const GROUPS[] = {"Carrier", "Filterbank", "Envelope",
                                     "Out",     "Unison",     "Levels",
                                     "Noise",   "Tracking"};
static const char *const CARRIERS[] = {"noise", "external", "modulator",
                                       "pitch tracking"};
static const char *const SPEEDS[] = {"slow", "fast"};
static const char *const WAVES[] = {"saw", "pulse 1/2", "pulse 1/4",
                                    "pulse 1/8"};
static const char *const MODES[] = {"precise", "retro"};
static const char *const CHANNELS[] = {"mono", "stereo", "L/R"};
static const char *const SOURCES[] = {"input", "sidechain"};

#define OFF DAW_VOCODER_OFF_DB

static const DAW_PARAM_INFO INFO[VOC_PARAMS] = {
    {1, "carrier", "", 0, 3, 0, LIST, CARRIERS, A, G_CARRIER, NULL},
    {2, "enhance", "", 0, 1, 0, TOGGLE, NULL, A, G_CARRIER, NULL},
    {3, "unvoiced", "dB", OFF, 12, OFF, LIN, NULL, A, G_CARRIER, "unvoic"},
    {4, "sens", "%", 0, 100, 50, LIN, NULL, A, G_CARRIER, NULL},
    {5, "speed", "", 0, 1, 0, LIST, SPEEDS, A, G_CARRIER, NULL},
    {6, "noise rate", "%", 1, 100, 100, LOG, NULL, A, G_NOISE, "rate"},
    {7, "density", "%", 1, 100, 100, LOG, NULL, A, G_NOISE, NULL},
    {8, "track low", "Hz", 20, 2000, 50, LOG, NULL, A, G_TRACK, "low"},
    {9, "track high", "Hz", 40, 5000, 1000, LOG, NULL, A, G_TRACK, "high"},
    {10, "wave", "", 0, 3, 0, LIST, WAVES, A, G_TRACK, NULL},
    {11, "pitch", "st", -36, 36, 0, LIN, NULL, A, G_TRACK, NULL},
    {12, "bands", "", 4, DAW_VOCODER_BANDS, 20, INT, NULL, 0, G_BANK, NULL},
    {13, "low", "Hz", 20, 18000, 80, LOG, NULL, A, G_BANK, NULL},
    {14, "high", "Hz", 20, 18000, 12000, LOG, NULL, A, G_BANK, NULL},
    {15, "bw", "%", 10, 400, 100, LOG, NULL, A, G_BANK, NULL},
    {16, "mode", "", 0, 1, 0, LIST, MODES, A, G_BANK, NULL},
    {17, "gate", "dB", OFF, 0, OFF, LIN, NULL, A, G_BANK, NULL},
    {18, "formant", "st", -24, 24, 0, LIN, NULL, A, G_BANK, NULL},
    {19, "depth", "%", 0, 200, 100, LIN, NULL, A, G_ENV, NULL},
    {20, "attack", "ms", 0.1f, 300, 5, LOG, NULL, A, G_ENV, NULL},
    {21, "release", "ms", 1, 3000, 150, LOG, NULL, A, G_ENV, NULL},
    {22, "channels", "", 0, 2, 0, LIST, CHANNELS, A, G_OUT, "chans"},
    {23, "level", "dB", -36, 36, 0, LIN, NULL, A, G_OUT, NULL},
    {24, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, G_OUT, "mix"},
    {25, "order", "", 1, 4, 2, INT, NULL, 0, G_BANK, NULL},
    {26, "hold", "ms", 0, 500, 0, LIN, NULL, A, G_ENV, NULL},
    {27, "freeze", "", 0, 1, 0, TOGGLE, NULL, A, G_ENV, NULL},
    {28, "voices", "", 1, DAW_VOCODER_VOICES, 1, INT, NULL, A, G_UNISON, NULL},
    {29, "unison shift", "st", 0, 12, 0, LIN, NULL, A, G_UNISON, "shift"},
    {30, "unison pan", "%", -100, 100, 0, LIN, NULL, A, G_UNISON, "pan"},
    {31, "mod pass", "dB", OFF, 12, OFF, LIN, NULL, A, G_PASS, "mod"},
    {32, "mod high pass", "Hz", 20, 20000, 20, LOG, NULL, A, G_PASS, "mod hp"},
    {33, "car pass", "dB", OFF, 12, OFF, LIN, NULL, A, G_PASS, "car"},
    {34, "car low pass", "Hz", 20, 20000, 20000, LOG, NULL, A, G_PASS,
     "car lp"},
    {35, "noise", "dB", OFF, 12, OFF, LIN, NULL, A, G_PASS, NULL},
    {36, "noise high pass", "Hz", 20, 20000, 20, LOG, NULL, A, G_PASS,
     "noise hp"},
    {37, "modulator", "", 0, 1, 0, LIST, SOURCES, A, G_CARRIER, "mod from"},
};

#define RUN 32
#define LANES UDSP_BANK_MAX
/* how far a band takes its envelope from, either way: formant and
 * unison together (36 st) over the narrowest spacing kept */
#define REACH 112
#define TRACK_MIN_HZ 20  /* track low's bottom: the window's size */
#define TRACK_HOP_MS 20  /* between pitch estimates */
#define UNVOICED_HZ 4000 /* the highs unvoiced listens to */
#define ENHANCE_FLOOR 1e-3f

typedef struct {
  uint32_t rate;
  int live, carrier, source, enhance, fast, wave, retro, channels, order,
      freeze;
  int bands, voices;
  float low, high, bw, formant, ushift, upan, sens, depth, gate;
  float attack, release, hold; /* ms */
  float spacing;               /* octaves between bands */
  float low_hz, bgain[LANES];  /* the lowest band's centre; their gains */
  float pitch, track_low, track_high;
  float noise_rate, density;
  UDSP_SMOOTH level, mix, mod, car, noise, unvoiced; /* linear */
  float mod_hz, car_hz, noise_hz;
  UDSP_EQ_BAND mod_hp, car_lp, noise_hp;
  /* the banks: the modulator's and the carrier's, a side each */
  UDSP_BANK mb[2], cb[2];
  UDSP_FOLLOW mf[2], cf[2];
  float comp[LANES]; /* the noise carrier's bands to a sine's level */
  /* the output's scale: the bands overlap, so a sine reaches several --
   * added in phase when the carrier is the modulator (with enhance its
   * bands' phases, without its responses too), by power otherwise */
  float norm_enh, norm_raw, norm_inc;
  /* a voice's shift (bands, + takes from below) and its sides' gains */
  float vshift[DAW_VOCODER_VOICES], vgain[DAW_VOCODER_VOICES][2];
  /* unvoiced: the modulator's high pass, its power and the whole's, the
   * switch */
  float uv_x1, uv_y1, uv_hi, uv_all, uv_on;
  float uv_hp, uv_pow, uv_fast, uv_slow; /* coefficients */
  /* noise, a stream each: the carrier L, R and its gaps, Vocodex's,
   * unvoiced's -- drawn in the same order at any run length */
  uint32_t rng[5];
  float held[2]; /* the noise carrier's values */
  uint32_t nphase, ninc;
  UDSP_OSC osc[2]; /* tracking: a saw, a second for the pulses */
  float track_hz;
  uint32_t ring_n, ring_w, win_n, hop, since;
  /* this run's */
  float m[2][RUN], c[2][RUN];
  float mband[2][RUN * LANES], cband[2][RUN * LANES], cenv[RUN * LANES];
  float pad[2][LANES + 2 * REACH + 2]; /* an envelope frame, zeros round */
  float g[2][LANES];                   /* a frame's band gains, a side each */
  /* the panel's: each band's modulator envelope at a block's end, the
   * blocks published */
  _Atomic uint32_t shown[DAW_VOCODER_BANDS], blocks;
  float mem[]; /* tracking: the ring, the window, YIN's scratch */
} VOC;

static uint32_t ring_size(uint32_t rate) {
  return 2 * (rate / TRACK_MIN_HZ + 4);
}

static size_t voc_size(const DAW_SETUP *setup) {
  const uint32_t size = ring_size(setup->rate);
  return sizeof(VOC) + ((size_t)2 * size + size / 2 + 4) * sizeof(float);
}

static float ms_frames(const VOC *voc, float ms) {
  return ms * (float)voc->rate / 1000.0f;
}

static uint32_t xorshift(uint32_t *state) {
  uint32_t x = *state;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;

  return *state = x;
}

/* -1 .. 1 */
static float white(uint32_t *state) {
  return (float)(int32_t)xorshift(state) * (1.0f / 2147483648.0f);
}

static float level_gain(float db) { return db <= OFF ? 0.0f : daw_fx_db(db); }

/* --- the bands ---------------------------------------------------------- */

/* the three sums at eight points across the bank's middle half (log
 * spaced, between centres too), averaged, inverted */
static void voc_norm(VOC *voc) {
  const int bands = voc->bands;
  double enh = 0;
  double raw = 0;
  double inc = 0;

  for (int p = 0; p < 8; p++) {
    const float at = (float)(bands - 1) * (0.25f + 0.5f * (float)p / 7.0f);
    const float hz = voc->low_hz * udsp_exp2f(voc->spacing * at);
    double er = 0;
    double ei = 0;
    double right = 0;
    double ri = 0;
    double pw = 0;

    for (int k = 0; k < bands; k++) {
      float mr;
      float mi;
      float cr;
      float ci;

      udsp_bank_response(&voc->mb[0], (uint32_t)k, hz, voc->rate, &mr, &mi);
      udsp_bank_response(&voc->cb[0], (uint32_t)k, hz, voc->rate, &cr, &ci);
      const double m = hypot(mr, mi);
      const double c = hypot(cr, ci);

      if (c > 0) {
        er += m * cr / c;
        ei += m * ci / c;
      }

      right += m * cr;
      ri += m * ci;
      pw += m * m * voc->bgain[k] * voc->bgain[k];
    }

    enh += hypot(er, ei);
    raw += hypot(right, ri);
    inc += sqrt(pw);
  }

  voc->norm_enh = (float)(8.0 / enh);
  voc->norm_raw = (float)(8.0 / raw);
  voc->norm_inc = (float)(8.0 / inc);
}

/* the bank's octaves from its lowest centre (*lo) to its highest */
static float bank_span(float low, float high, float *lo_out) {
  float lo = low;
  float hi = high;

  if (hi < lo) {
    const float t = lo;
    lo = hi;
    hi = t;
  }

  hi = hi < lo * 1.06f ? lo * 1.06f : hi; /* a semitone at least */
  *lo_out = lo;
  return (float)udsp_log2f(hi / lo);
}

static void voc_tune(VOC *voc) {
  float hz[LANES] = {0};
  float q[LANES] = {0};
  float gain[LANES] = {0};
  const int bands = voc->bands;
  float lo;
  const float span = bank_span(voc->low, voc->high, &lo);

  voc->spacing = span / (float)(bands - 1);
  voc->low_hz = lo;

  for (int k = 0; k < bands; k++) {
    const float t = (float)k / (float)(bands - 1);
    hz[k] = lo * udsp_exp2f(span * t);
    /* -3 dB across bw of the spacing, geometric round the centre */
    const float w = voc->spacing * voc->bw * 0.01f;
    const float r = udsp_exp2f(0.5f * w);

    q[k] = 1.0f / (r - 1.0f / r);
    gain[k] = 1.0f;

    if (voc->retro) {
      q[k] *= 1.0f + 2.0f * t;
      gain[k] = sqrtf(1.0f + 2.0f * t);
    }

    voc->bgain[k] = gain[k];
    /* every other carrier band upside down: neighbours meet out of
     * phase half way between them (from order 2: cancelling there, a
     * sum through the bank rippling 4-20 dB), flipped they add -- within
     * a dB at every order */
    gain[k] = k & 1 ? -gain[k] : gain[k];
    /* white noise of variance 1/3 (uniform +-1) through the band: a
     * sine's power, 1/2 */
    const float width =
        udsp_bank_noise_width(hz[k], q[k], (uint32_t)voc->order);
    const float p = (1.0f / 3.0f) * 2.0f * width / (float)voc->rate;

    voc->comp[k] = sqrtf(0.5f / p);
  }

  /* what was past the last band's envelope stays out of reach */
  memset(voc->pad, 0, sizeof voc->pad);
  for (int s = 0; s < 2; s++) {
    udsp_bank_set(&voc->mb[s], (uint32_t)bands, hz, q, NULL,
                  (uint32_t)voc->order, voc->rate);
    udsp_bank_set(&voc->cb[s], (uint32_t)bands, hz, q, gain,
                  (uint32_t)voc->order, voc->rate);
  }

  voc_norm(voc);
}

static void voc_follow(VOC *voc) {
  const uint32_t lanes = voc->mb[0].lanes;
  for (int s = 0; s < 2; s++) {
    udsp_follow_set(&voc->mf[s], lanes, ms_frames(voc, voc->attack),
                    ms_frames(voc, voc->release), ms_frames(voc, voc->hold));
    /* enhance's: quick, so the carrier's own envelope comes off */
    udsp_follow_set(&voc->cf[s], lanes, ms_frames(voc, 1.0f),
                    ms_frames(voc, 30.0f), 0.0f);
  }
}

/* each voice's shift in bands and its sides' gains: spread evenly from
 * -shift to +shift (and pan), equal power, 1 / sqrt(voices) a voice */
static void voc_voices(VOC *voc) {
  const int voices = voc->voices;
  const float gain = 1.0f / sqrtf((float)voices);

  for (int i = 0; i < voices; i++) {
    const float at =
        voices > 1 ? 2.0f * (float)i / (float)(voices - 1) - 1.0f : 0.0f;
    const float st = voc->formant + voc->ushift * at;
    float offset = st / 12.0f / voc->spacing;

    offset = offset > REACH - 2      ? REACH - 2
             : offset < -(REACH - 2) ? -(REACH - 2)
                                     : offset;
    voc->vshift[i] = offset;
    /* pan -1 .. 1 -> a quarter turn's share */
    const float p = voc->upan * 0.01f * at;
    const float turn = (p + 1.0f) * 0.125f;

    voc->vgain[i][0] = gain * udsp_osc_sine(turn + 0.25f) * 1.41421356f;
    voc->vgain[i][1] = gain * udsp_osc_sine(turn) * 1.41421356f;
  }
}

/* --- parameters --------------------------------------------------------- */

static void voc_eq(VOC *voc) {
  udsp_eq_set(&voc->mod_hp, UDSP_EQ_LOW_CUT_12, voc->mod_hz, 0.7071f, 0,
              voc->rate);
  udsp_eq_set(&voc->car_lp, UDSP_EQ_HIGH_CUT_12, voc->car_hz, 0.7071f, 0,
              voc->rate);
  udsp_eq_set(&voc->noise_hp, UDSP_EQ_LOW_CUT_12, voc->noise_hz, 0.7071f, 0,
              voc->rate);
}

static void voc_track_inc(VOC *voc) {
  const double hz = voc->track_hz * udsp_exp2(voc->pitch / 12.0);
  const uint32_t inc = udsp_osc_inc_hz(hz, voc->rate);

  voc->osc[0].inc = voc->osc[1].inc = inc;
}

static void voc_set(void *state, uint32_t i, float x) {
  VOC *voc = state;
  switch (i) {
  case VOC_CARRIER:
    voc->carrier = (int)x;
    break;
  case VOC_SOURCE:
    voc->source = (int)x;
    break;
  case VOC_ENHANCE:
    voc->enhance = x >= 0.5f;
    break;
  case VOC_UNVOICED:
    daw_fx_glide(&voc->unvoiced, level_gain(x), voc->live);
    break;
  case VOC_SENS:
    voc->sens = x * 0.01f;
    break;
  case VOC_SPEED:
    voc->fast = x >= 0.5f;
    break;
  case VOC_RATE:
    voc->ninc = x >= 100.0f ? 0xffffffffu : (uint32_t)(x * 0.01 * 4294967295.0);
    break;
  case VOC_DENSITY:
    voc->density = x * 0.01f;
    break;
  case VOC_TRACK_LOW:
    voc->track_low = x;
    break;
  case VOC_TRACK_HIGH:
    voc->track_high = x;
    break;
  case VOC_WAVE:
    voc->wave = (int)x;
    break;
  case VOC_PITCH:
    voc->pitch = x;
    voc_track_inc(voc);
    break;
  case VOC_BANDS:
  case VOC_LOW:
  case VOC_HIGH:
  case VOC_BW:
  case VOC_MODE:
  case VOC_ORDER: {
    const int band = (int)(x + 0.5f);
    if (i == VOC_BANDS) {
      voc->bands = band < 4                   ? 4
                   : band > DAW_VOCODER_BANDS ? DAW_VOCODER_BANDS
                                              : band;
    }

    else if (i == VOC_LOW) {
      voc->low = x;
    }

    else if (i == VOC_HIGH) {
      voc->high = x;
    }

    else if (i == VOC_BW) {
      voc->bw = x;
    }

    else if (i == VOC_MODE) {
      voc->retro = x >= 0.5f;
    }

    else {
      voc->order = band < 1 ? 1 : band > 4 ? 4 : band;
    }

    voc_tune(voc);
    voc_follow(voc);
    voc_voices(voc);
    break;
  }

  case VOC_GATE:
    voc->gate = x <= OFF ? 0.0f : daw_fx_db(x);
    break;
  case VOC_FORMANT:
    voc->formant = x;
    voc_voices(voc);
    break;
  case VOC_DEPTH:
    voc->depth = x * 0.01f;
    break;
  case VOC_ATTACK:
    voc->attack = x;
    voc_follow(voc);
    break;
  case VOC_RELEASE:
    voc->release = x;
    voc_follow(voc);
    break;
  case VOC_HOLD:
    voc->hold = x;
    voc_follow(voc);
    break;
  case VOC_CHANNELS:
    voc->channels = (int)x;
    break;
  case VOC_LEVEL:
    daw_fx_glide(&voc->level, daw_fx_db(x), voc->live);
    break;
  case VOC_MIX:
    daw_fx_glide(&voc->mix, x * 0.01f, voc->live);
    break;
  case VOC_FREEZE:
    voc->freeze = x >= 0.5f;
    break;
  case VOC_VOICES: {
    const int count = (int)(x + 0.5f);
    voc->voices = count < 1                    ? 1
                  : count > DAW_VOCODER_VOICES ? DAW_VOCODER_VOICES
                                               : count;
    voc_voices(voc);
    break;
  }

  case VOC_USHIFT:
    voc->ushift = x;
    voc_voices(voc);
    break;
  case VOC_UPAN:
    voc->upan = x;
    voc_voices(voc);
    break;
  case VOC_MOD:
    daw_fx_glide(&voc->mod, level_gain(x), voc->live);
    break;
  case VOC_CAR:
    daw_fx_glide(&voc->car, level_gain(x), voc->live);
    break;
  case VOC_NOISE:
    daw_fx_glide(&voc->noise, level_gain(x), voc->live);
    break;
  case VOC_MOD_HP:
    voc->mod_hz = x;
    voc_eq(voc);
    break;
  case VOC_CAR_LP:
    voc->car_hz = x;
    voc_eq(voc);
    break;
  default:
    voc->noise_hz = x;
    voc_eq(voc);
    break;
  }
}

static float one_pole(float hz, uint32_t rate) {
  return 1.0f - udsp_exp2f(-6.2831853f * hz / (float)rate * 1.44269504f);
}

static void voc_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  VOC *voc = state;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  voc->rate = setup->rate;
  voc->bands = 20;
  voc->order = 2;
  voc->voices = 1;
  voc->low = 80.0f;
  voc->high = 12000.0f;
  voc->bw = 100.0f;
  voc->attack = 5.0f;
  voc->release = 150.0f;
  voc->mod_hz = voc->noise_hz = 20.0f;
  voc->car_hz = 20000.0f;
  voc->track_hz = 110.0f;
  voc->depth = 1.0f;
  voc->density = 1.0f;
  voc->ninc = 0xffffffffu;
  udsp_smooth_init(&voc->level, 1.0f, frames);
  udsp_smooth_init(&voc->mix, 1.0f, frames);
  udsp_smooth_init(&voc->mod, 0.0f, frames);
  udsp_smooth_init(&voc->car, 0.0f, frames);
  udsp_smooth_init(&voc->noise, 0.0f, frames);
  udsp_smooth_init(&voc->unvoiced, 0.0f, frames);
  voc->rng[0] = 0x9e3779b9u;
  voc->rng[1] = 0x7f4a7c15u;
  voc->rng[2] = 0x85ebca6bu;
  voc->rng[3] = 0xc2b2ae35u;
  voc->rng[4] = 0x27d4eb2fu;
  udsp_osc_init(&voc->osc[0], UDSP_OSC_SAW, 1);
  udsp_osc_init(&voc->osc[1], UDSP_OSC_SAW, 1);
  voc->ring_n = ring_size(setup->rate);
  voc->hop = setup->rate * TRACK_HOP_MS / 1000;
  /* the high pass's pole, the powers' 10 ms, the switch's 2 / 30 ms */
  voc->uv_hp =
      udsp_exp2f(-6.2831853f * UNVOICED_HZ / (float)setup->rate * 1.44269504f);
  voc->uv_pow = one_pole(1000.0f / (6.2831853f * 10.0f), setup->rate);
  voc->uv_fast = one_pole(1000.0f / (6.2831853f * 2.0f), setup->rate);
  voc->uv_slow = one_pole(1000.0f / (6.2831853f * 30.0f), setup->rate);
  voc_tune(voc);
  voc_follow(voc);
  voc_voices(voc);
  voc_eq(voc);
  voc_track_inc(voc);
}

/* --- the carrier -------------------------------------------------------- */

/* the noise carrier: a value held 1 / rate frames, density of them
 * there, as loud whatever density is */
static void noise_carrier(VOC *voc, uint32_t count) {
  const float scale = 1.0f / sqrtf(voc->density);
  const uint32_t keep = voc->density >= 1.0f
                            ? 0xffffffffu
                            : (uint32_t)(voc->density * 4294967295.0);

  for (uint32_t i = 0; i < count; i++) {
    const uint32_t was = voc->nphase;
    voc->nphase += voc->ninc;

    if (voc->nphase <= was || voc->ninc == 0xffffffffu) {
      for (int s = 0; s < 2; s++) {
        const float w = white(&voc->rng[s]);
        voc->held[s] = xorshift(&voc->rng[2]) <= keep ? w * scale : 0.0f;
      }
    }

    voc->c[0][i] = voc->held[0];
    voc->c[1][i] = voc->held[1];
  }
}

/* the modulator's pitch, every hop: the ring's last window through YIN,
 * kept while it finds nothing clear in range */
static void track(VOC *voc) {
  float *ring = voc->mem;
  float *win = voc->mem + voc->ring_n;
  float *scratch = voc->mem + 2 * voc->ring_n;
  float lo = voc->track_low;
  float hi = voc->track_high;
  hi = hi < lo * 1.5f ? lo * 1.5f : hi;
  uint32_t w = 2 * (uint32_t)((float)voc->rate / lo + 2.0f);

  w = w > voc->ring_n ? voc->ring_n : w;
  for (uint32_t i = 0; i < w; i++) {
    win[i] = ring[(voc->ring_w + voc->ring_n - w + i) % voc->ring_n];
  }

  float aper = 1.0f;
  const float hz = udsp_yin(win, w, voc->rate, lo, hi, 0.15f, scratch, &aper);

  if (hz > 0.0f && aper < 0.3f) {
    voc->track_hz = hz;
    voc_track_inc(voc);
  }
}

static void tracking_carrier(VOC *voc, uint32_t count) {
  static const float WIDTH[] = {0.0f, 0.5f, 0.25f, 0.125f};
  float *ring = voc->mem;

  for (uint32_t i = 0; i < count; i++) {
    ring[voc->ring_w] = voc->m[0][i];
    voc->ring_w = (voc->ring_w + 1) % voc->ring_n;
  }

  udsp_osc_render(&voc->osc[0], voc->c[0], count);
  if (voc->wave) {
    float second[RUN];
    voc->osc[1].phase = voc->osc[0].phase - count * voc->osc[0].inc +
                        (uint32_t)(WIDTH[voc->wave] * 4294967296.0f);
    udsp_osc_render(&voc->osc[1], second, count);

    for (uint32_t i = 0; i < count; i++) {
      voc->c[0][i] = 0.5f * (voc->c[0][i] - second[i]);
    }
  }

  memcpy(voc->c[1], voc->c[0], count * sizeof(float));
}

/* noise into the carrier while the modulator's highs outweigh sens */
static void unvoiced(VOC *voc, const float *uv, uint32_t count) {
  const float uv_fast = voc->fast ? voc->uv_fast : voc->uv_slow;
  for (uint32_t i = 0; i < count; i++) {
    const float x = voc->m[0][i];
    const float y = voc->uv_hp * (voc->uv_y1 + x - voc->uv_x1);

    voc->uv_x1 = x;
    voc->uv_y1 = y;
    voc->uv_hi += voc->uv_pow * (y * y - voc->uv_hi);
    voc->uv_all += voc->uv_pow * (x * x - voc->uv_all);
    const float r = voc->uv_all > 1e-9f ? voc->uv_hi / voc->uv_all : 1.0f;
    const float on = voc->sens > 0.0f && r >= 1.0f - voc->sens ? 1.0f : 0.0f;
    voc->uv_on += uv_fast * (on - voc->uv_on);
    const float gain = uv[i] * voc->uv_on;

    voc->c[0][i] += gain * white(&voc->rng[4]);
    voc->c[1][i] += gain * white(&voc->rng[4]);
  }
}

/* --- a run -------------------------------------------------------------- */

/* the envelope frame `env`'s band gains into `gains`: gate, depth, then every
 * voice's share at its shift (carrier band k takes the envelope at k -
 * shift, between bands by a line) */
static void gains(VOC *voc, const float *env, int side, uint32_t lanes) {
  float *pad = voc->pad[side] + REACH;
  const int bands = voc->bands;
  const float depth = voc->depth;

  for (int k = 0; k < bands; k++) {
    float x = env[k] < voc->gate ? 0.0f : env[k];
    if (depth != 1.0f) {
      x = depth == 0.0f ? 1.0f
          : x > 1e-12f  ? udsp_exp2f(depth * udsp_log2f(x))
                        : 0.0f;
    }

    pad[k] = x;
  }

  float *gains = voc->g[side];
  memset(gains, 0, lanes * sizeof(float));

  for (int i = 0; i < voc->voices; i++) {
    const float at = -voc->vshift[i];
    const float fl = floorf(at);
    const int i0 = (int)fl;
    const float fr = at - fl;
    const float w = voc->vgain[i][side];
    const float w0 = w * (1.0f - fr);
    const float w1 = w * fr;

    udsp_mix_add_lerp(gains, pad + i0, (size_t)bands, w0, w1);
  }
}

static float dot(const float *a, const float *band, uint32_t count) {
  float s = 0.0f;
  for (uint32_t k = 0; k < count; k++) {
    s += a[k] * band[k];
  }

  return s;
}

static void voc_run(VOC *voc, float *io, const float *aux, uint32_t count) {
  float level[RUN];
  float mix[RUN];
  float mod[RUN];
  float car[RUN];
  float noise[RUN];
  float uv[RUN];

  udsp_smooth_render(&voc->level, level, count);
  udsp_smooth_render(&voc->mix, mix, count);
  udsp_smooth_render(&voc->mod, mod, count);
  udsp_smooth_render(&voc->car, car, count);
  udsp_smooth_render(&voc->noise, noise, count);
  udsp_smooth_render(&voc->unvoiced, uv, count);
  const int lr = voc->channels == DAW_VOCODER_LR;
  const int mono = voc->channels == DAW_VOCODER_MONO;

  for (uint32_t i = 0; i < count; i++) {
    const float l = io[2 * i];
    const float r = io[2 * i + 1];

    voc->m[0][i] = lr ? l : 0.5f * (l + r);
    voc->m[1][i] = r;
  }

  /* the carrier */
  switch (voc->carrier) {
  case DAW_VOCODER_NOISE:
    noise_carrier(voc, count);
    break;
  case DAW_VOCODER_EXTERNAL:
    for (uint32_t i = 0; i < count; i++) {
      voc->c[0][i] = aux ? aux[2 * i] : 0.0f;
      voc->c[1][i] = aux ? aux[2 * i + 1] : 0.0f;
    }

    break;
  case DAW_VOCODER_MODULATOR:
    for (uint32_t i = 0; i < count; i++) {
      voc->c[0][i] = io[2 * i];
      voc->c[1][i] = io[2 * i + 1];
    }

    break;
  default:
    tracking_carrier(voc, count);
    break;
  }

  const int added =
      !udsp_smooth_settled(&voc->noise) || voc->noise.value != 0.0f ||
      !udsp_smooth_settled(&voc->unvoiced) || voc->unvoiced.value != 0.0f;
  if (added) {
    float w[2 * RUN];
    for (uint32_t i = 0; i < count; i++) {
      w[2 * i] = noise[i] * white(&voc->rng[3]);
      w[2 * i + 1] = noise[i] * white(&voc->rng[3]);
    }

    udsp_eq_stereo(&voc->noise_hp, w, count);
    for (uint32_t i = 0; i < count; i++) {
      voc->c[0][i] += w[2 * i];
      voc->c[1][i] += w[2 * i + 1];
    }

    unvoiced(voc, uv, count);
  }

  /* mono: the sides' average -- the noise carrier's left alone, its
   * sides being independent (half the power) */
  if (mono && voc->carrier != DAW_VOCODER_NOISE) {
    for (uint32_t i = 0; i < count; i++) {
      voc->c[0][i] = 0.5f * (voc->c[0][i] + voc->c[1][i]);
    }
  }

  /* the passes, before the bands overwrite nothing of theirs */
  float pass[2 * RUN];
  for (uint32_t i = 0; i < count; i++) {
    pass[2 * i] = voc->c[0][i];
    pass[2 * i + 1] = voc->c[mono ? 0 : 1][i];
  }

  udsp_eq_stereo(&voc->car_lp, pass, count);
  float mp[2 * RUN];

  memcpy(mp, io, 2 * count * sizeof(float));
  udsp_eq_stereo(&voc->mod_hp, mp, count);

  for (uint32_t i = 0; i < 2 * count; i++) {
    pass[i] = pass[i] * car[i / 2] + mp[i] * mod[i / 2];
  }

  /* the bands: the carrier's a side each (one in mono); the
   * modulator's its own, or the carrier's when the carrier is it */
  const int csides = mono ? 1 : 2;
  const int msides = lr ? 2 : 1;
  const uint32_t lanes = voc->cb[0].lanes;

  for (int s = 0; s < csides; s++) {
    udsp_bank_run(&voc->cb[s], voc->c[s], 1, voc->cband[s], count);
  }

  const int same =
      voc->carrier == DAW_VOCODER_MODULATOR && !added && !voc->retro;
  for (int s = 0; s < msides; s++) {
    if (same && (lr || mono)) {
      memcpy(voc->mband[s], voc->cband[s], count * lanes * sizeof(float));
    }

    else if (same) {
      for (uint32_t j = 0; j < count * lanes; j++) {
        voc->mband[s][j] = 0.5f * (voc->cband[0][j] + voc->cband[1][j]);
      }
    }

    else {
      udsp_bank_run(&voc->mb[s], voc->m[s], 1, voc->mband[s], count);
    }

    if (voc->freeze) {
      for (uint32_t i = 0; i < count; i++) {
        memcpy(voc->mband[s] + i * lanes, voc->mf[s].env,
               lanes * sizeof(float));
      }
    }

    else {
      udsp_follow_run(&voc->mf[s], voc->mband[s], count);
    }
  }

  if (voc->enhance) {
    for (int s = 0; s < csides; s++) {
      memcpy(voc->cenv, voc->cband[s], count * lanes * sizeof(float));
      udsp_follow_run(&voc->cf[s], voc->cenv, count);

      for (uint32_t j = 0; j < count * lanes; j++) {
        voc->cband[s][j] /= voc->cenv[j] + ENHANCE_FLOOR;
      }
    }
  }

  const float *comp =
      voc->carrier == DAW_VOCODER_NOISE && !voc->enhance ? voc->comp : NULL;
  const float norm = voc->carrier != DAW_VOCODER_MODULATOR ? voc->norm_inc
                     : voc->enhance                        ? voc->norm_enh
                                                           : voc->norm_raw;

  for (uint32_t i = 0; i < count; i++) {
    for (int side = 0; side < 2; side++) {
      gains(voc, voc->mband[lr ? side : 0] + i * lanes, side, lanes);
      if (comp) {
        for (int k = 0; k < voc->bands; k++) {
          voc->g[side][k] *= comp[k];
        }
      }
    }

    for (int ch = 0; ch < 2; ch++) {
      const float *cb = voc->cband[mono ? 0 : ch] + i * lanes;
      const float wet =
          norm * level[i] * dot(cb, voc->g[ch], lanes) + pass[2 * i + ch];

      io[2 * i + ch] = io[2 * i + ch] * (1.0f - mix[i]) + wet * mix[i];
    }
  }
}

static void voc_render_aux(VOC *voc, float *io, const float *aux,
                           uint32_t frames) {
  while (frames) {
    uint32_t part = frames < RUN ? frames : RUN;
    if (voc->carrier == DAW_VOCODER_TRACKING) {
      /* a run ends on the hop, so the estimates fall on the same frames
       * at any block size */
      const uint32_t left = voc->hop - voc->since;
      part = part < left ? part : left;
    }

    if (voc->source == DAW_VOCODER_FROM_SIDECHAIN) {
      /* the inputs swapped: the sidechain modulates, the input carries */
      float in[2 * RUN];
      memcpy(in, io, 2 * part * sizeof(float));

      if (aux) {
        memcpy(io, aux, 2 * part * sizeof(float));
      }

      else {
        memset(io, 0, 2 * part * sizeof(float));
      }

      voc_run(voc, io, in, part);
    }

    else {
      voc_run(voc, io, aux, part);
    }

    if (voc->carrier == DAW_VOCODER_TRACKING &&
        (voc->since += part) == voc->hop) {
      voc->since = 0;
      track(voc);
    }

    io += 2 * part;
    aux = aux ? aux + 2 * part : NULL;
    frames -= part;
  }
}

/* the split's render gets io alone: the block's aux found by io's
 * offset into it */
typedef struct {
  VOC *v;
  const float *io_base, *aux_base;
} SPLIT_CTX;

static void split_set(void *state, uint32_t i, float x) {
  voc_set(((SPLIT_CTX *)state)->v, i, x);
}

static void split_render(void *state, float *io, uint32_t frames) {
  SPLIT_CTX *split = state;
  const float *aux =
      split->aux_base ? split->aux_base + (io - split->io_base) : NULL;

  voc_render_aux(split->v, io, aux, frames);
}

static const DAW_SPLIT VOC_SPLIT = {split_set, NULL, split_render, NULL};

static void voc_process(void *state, const DAW_PROCESS *proc) {
  VOC *voc = state;
  voc->live = 1;
  const DAW_BUS *aux = daw_process_input(proc, DAW_SIDECHAIN_BUS);
  SPLIT_CTX split = {voc, proc->io, aux ? aux->data : NULL};

  daw_process_split(&split, proc, &VOC_SPLIT);
  for (int k = 0; k < voc->bands; k++) {
    const float a = voc->mf[0].env[k];
    const float b = voc->mf[1].env[k];

    daw_fx_publish(&voc->shown[k], a > b ? a : b);
  }

  atomic_fetch_add_explicit(&voc->blocks, 1, memory_order_relaxed);
}

/* the envelopes' fall, seven times their release past the hold, and
 * the narrowest band's ring */
static uint32_t voc_tail(const void *state) {
  const VOC *voc = state;
  return (uint32_t)(ms_frames(voc, 7.0f * voc->release + voc->hold + 100.0f));
}

static const DAW_BUS_INFO INPUTS[] = {
    {"Main", DAW_BUS_MAIN, 2, DAW_BUS_DEFAULT_ACTIVE},
    {"Sidechain", DAW_BUS_AUX, 2, 0},
};

/* the carriers' own groups: Noise's but for noise, Tracking's but for
 * pitch tracking */
static uint32_t voc_unused(const float *params) {
  const int c = (int)params[VOC_CARRIER];
  return (c != DAW_VOCODER_NOISE ? 1u << G_NOISE : 0u) |
         (c != DAW_VOCODER_TRACKING ? 1u << G_TRACK : 0u);
}

static const uint32_t HANDLES[] = {VOC_LOW, VOC_HIGH, VOC_GATE};
static const DAW_PICTURE PICTURES[] = {
    {G_BANK, DAW_PICTURE_FILTERBANK, 0, 2, HANDLES, N(HANDLES), 0, 0}};

const DAW_DEVICE_TYPE daw_vocoder_type = {
    .id = "daw.vocoder",
    .name = "Vocoder",
    .role = DAW_ROLE_EFFECT,
    .n_params = VOC_PARAMS,
    .params = INFO,
    .size = voc_size,
    .init = voc_init,
    .set_param = voc_set,
    .process = voc_process,
    .tail = voc_tail,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .unused = voc_unused,
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
    .inputs = INPUTS,
    .n_inputs = N(INPUTS),
};

int daw_vocoder_band_hz(const float *params, float *hz) {
  int count = (int)params[VOC_BANDS];
  count =
      count < 2 ? 2 : (count > DAW_VOCODER_BANDS ? DAW_VOCODER_BANDS : count);
  float lo;
  const float span = bank_span(params[VOC_LOW], params[VOC_HIGH], &lo);

  for (int k = 0; k < count; k++) {
    hz[k] = lo * udsp_exp2f(span * (float)k / (float)(count - 1));
  }

  return count;
}

void daw_vocoder_read(const void *state, DAW_VOC_READING *out) {
  const VOC *voc = state;
  out->n = voc->bands;

  for (int k = 0; k < voc->bands && k < DAW_VOCODER_BANDS; k++) {
    out->level[k] = daw_fx_reading(&voc->shown[k]);
  }

  out->blocks = atomic_load_explicit((_Atomic uint32_t *)&voc->blocks,
                                     memory_order_relaxed);
}
