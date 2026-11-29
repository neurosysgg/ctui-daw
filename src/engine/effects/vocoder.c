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

static size_t voc_size(const DAW_SETUP *s) {
  const uint32_t r = ring_size(s->rate);
  return sizeof(VOC) + ((size_t)2 * r + r / 2 + 4) * sizeof(float);
}

static float ms_frames(const VOC *v, float ms) {
  return ms * (float)v->rate / 1000.0f;
}

static uint32_t xorshift(uint32_t *s) {
  uint32_t x = *s;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  return *s = x;
}

/* -1 .. 1 */
static float white(uint32_t *s) {
  return (float)(int32_t)xorshift(s) * (1.0f / 2147483648.0f);
}

static float level_gain(float db) { return db <= OFF ? 0.0f : daw_fx_db(db); }

/* --- the bands ---------------------------------------------------------- */

/* the three sums at eight points across the bank's middle half (log
 * spaced, between centres too), averaged, inverted */
static void voc_norm(VOC *v) {
  const int n = v->bands;
  double enh = 0, raw = 0, inc = 0;
  for (int p = 0; p < 8; p++) {
    const float at = (float)(n - 1) * (0.25f + 0.5f * (float)p / 7.0f);
    const float hz = v->low_hz * udsp_exp2f(v->spacing * at);
    double er = 0, ei = 0, rr = 0, ri = 0, pw = 0;
    for (int k = 0; k < n; k++) {
      float mr, mi, cr, ci;
      udsp_bank_response(&v->mb[0], (uint32_t)k, hz, v->rate, &mr, &mi);
      udsp_bank_response(&v->cb[0], (uint32_t)k, hz, v->rate, &cr, &ci);
      const double m = hypot(mr, mi), c = hypot(cr, ci);
      if (c > 0) {
        er += m * cr / c;
        ei += m * ci / c;
      }
      rr += m * cr;
      ri += m * ci;
      pw += m * m * v->bgain[k] * v->bgain[k];
    }
    enh += hypot(er, ei);
    raw += hypot(rr, ri);
    inc += sqrt(pw);
  }
  v->norm_enh = (float)(8.0 / enh);
  v->norm_raw = (float)(8.0 / raw);
  v->norm_inc = (float)(8.0 / inc);
}

/* the bank's octaves from its lowest centre (*lo) to its highest */
static float bank_span(float low, float high, float *lo_out) {
  float lo = low, hi = high;
  if (hi < lo) {
    const float t = lo;
    lo = hi;
    hi = t;
  }
  hi = hi < lo * 1.06f ? lo * 1.06f : hi; /* a semitone at least */
  *lo_out = lo;
  return (float)udsp_log2f(hi / lo);
}

static void voc_tune(VOC *v) {
  float hz[LANES] = {0}, q[LANES] = {0}, gain[LANES] = {0};
  const int n = v->bands;
  float lo;
  const float span = bank_span(v->low, v->high, &lo);
  v->spacing = span / (float)(n - 1);
  v->low_hz = lo;
  for (int k = 0; k < n; k++) {
    const float t = (float)k / (float)(n - 1);
    hz[k] = lo * udsp_exp2f(span * t);
    /* -3 dB across bw of the spacing, geometric round the centre */
    const float w = v->spacing * v->bw * 0.01f;
    const float r = udsp_exp2f(0.5f * w);
    q[k] = 1.0f / (r - 1.0f / r);
    gain[k] = 1.0f;
    if (v->retro) {
      q[k] *= 1.0f + 2.0f * t;
      gain[k] = sqrtf(1.0f + 2.0f * t);
    }
    v->bgain[k] = gain[k];
    /* every other carrier band upside down: neighbours meet out of
     * phase half way between them (from order 2: cancelling there, a
     * sum through the bank rippling 4-20 dB), flipped they add -- within
     * a dB at every order */
    gain[k] = k & 1 ? -gain[k] : gain[k];
    /* white noise of variance 1/3 (uniform +-1) through the band: a
     * sine's power, 1/2 */
    const float b = udsp_bank_noise_width(hz[k], q[k], (uint32_t)v->order);
    const float p = (1.0f / 3.0f) * 2.0f * b / (float)v->rate;
    v->comp[k] = sqrtf(0.5f / p);
  }
  /* what was past the last band's envelope stays out of reach */
  memset(v->pad, 0, sizeof v->pad);
  for (int s = 0; s < 2; s++) {
    udsp_bank_set(&v->mb[s], (uint32_t)n, hz, q, NULL, (uint32_t)v->order,
                  v->rate);
    udsp_bank_set(&v->cb[s], (uint32_t)n, hz, q, gain, (uint32_t)v->order,
                  v->rate);
  }
  voc_norm(v);
}

static void voc_follow(VOC *v) {
  const uint32_t lanes = v->mb[0].lanes;
  for (int s = 0; s < 2; s++) {
    udsp_follow_set(&v->mf[s], lanes, ms_frames(v, v->attack),
                    ms_frames(v, v->release), ms_frames(v, v->hold));
    /* enhance's: quick, so the carrier's own envelope comes off */
    udsp_follow_set(&v->cf[s], lanes, ms_frames(v, 1.0f), ms_frames(v, 30.0f),
                    0.0f);
  }
}

/* each voice's shift in bands and its sides' gains: spread evenly from
 * -shift to +shift (and pan), equal power, 1 / sqrt(voices) a voice */
static void voc_voices(VOC *v) {
  const int n = v->voices;
  const float g = 1.0f / sqrtf((float)n);
  for (int i = 0; i < n; i++) {
    const float at = n > 1 ? 2.0f * (float)i / (float)(n - 1) - 1.0f : 0.0f;
    const float st = v->formant + v->ushift * at;
    float d = st / 12.0f / v->spacing;
    d = d > REACH - 2 ? REACH - 2 : d < -(REACH - 2) ? -(REACH - 2) : d;
    v->vshift[i] = d;
    /* pan -1 .. 1 -> a quarter turn's share */
    const float p = v->upan * 0.01f * at;
    const float turn = (p + 1.0f) * 0.125f;
    v->vgain[i][0] = g * udsp_osc_sine(turn + 0.25f) * 1.41421356f;
    v->vgain[i][1] = g * udsp_osc_sine(turn) * 1.41421356f;
  }
}

/* --- parameters --------------------------------------------------------- */

static void voc_eq(VOC *v) {
  udsp_eq_set(&v->mod_hp, UDSP_EQ_LOW_CUT_12, v->mod_hz, 0.7071f, 0, v->rate);
  udsp_eq_set(&v->car_lp, UDSP_EQ_HIGH_CUT_12, v->car_hz, 0.7071f, 0, v->rate);
  udsp_eq_set(&v->noise_hp, UDSP_EQ_LOW_CUT_12, v->noise_hz, 0.7071f, 0,
              v->rate);
}

static void voc_track_inc(VOC *v) {
  const double hz = v->track_hz * udsp_exp2(v->pitch / 12.0);
  const uint32_t inc = udsp_osc_inc_hz(hz, v->rate);
  v->osc[0].inc = v->osc[1].inc = inc;
}

static void voc_set(void *st, uint32_t i, float x) {
  VOC *v = st;
  switch (i) {
  case VOC_CARRIER:
    v->carrier = (int)x;
    break;
  case VOC_SOURCE:
    v->source = (int)x;
    break;
  case VOC_ENHANCE:
    v->enhance = x >= 0.5f;
    break;
  case VOC_UNVOICED:
    daw_fx_glide(&v->unvoiced, level_gain(x), v->live);
    break;
  case VOC_SENS:
    v->sens = x * 0.01f;
    break;
  case VOC_SPEED:
    v->fast = x >= 0.5f;
    break;
  case VOC_RATE:
    v->ninc = x >= 100.0f ? 0xffffffffu : (uint32_t)(x * 0.01 * 4294967295.0);
    break;
  case VOC_DENSITY:
    v->density = x * 0.01f;
    break;
  case VOC_TRACK_LOW:
    v->track_low = x;
    break;
  case VOC_TRACK_HIGH:
    v->track_high = x;
    break;
  case VOC_WAVE:
    v->wave = (int)x;
    break;
  case VOC_PITCH:
    v->pitch = x;
    voc_track_inc(v);
    break;
  case VOC_BANDS:
  case VOC_LOW:
  case VOC_HIGH:
  case VOC_BW:
  case VOC_MODE:
  case VOC_ORDER: {
    const int b = (int)(x + 0.5f);
    if (i == VOC_BANDS) {
      v->bands = b < 4 ? 4 : b > DAW_VOCODER_BANDS ? DAW_VOCODER_BANDS : b;
    } else if (i == VOC_LOW) {
      v->low = x;
    } else if (i == VOC_HIGH) {
      v->high = x;
    } else if (i == VOC_BW) {
      v->bw = x;
    } else if (i == VOC_MODE) {
      v->retro = x >= 0.5f;
    } else {
      v->order = b < 1 ? 1 : b > 4 ? 4 : b;
    }
    voc_tune(v);
    voc_follow(v);
    voc_voices(v);
    break;
  }
  case VOC_GATE:
    v->gate = x <= OFF ? 0.0f : daw_fx_db(x);
    break;
  case VOC_FORMANT:
    v->formant = x;
    voc_voices(v);
    break;
  case VOC_DEPTH:
    v->depth = x * 0.01f;
    break;
  case VOC_ATTACK:
    v->attack = x;
    voc_follow(v);
    break;
  case VOC_RELEASE:
    v->release = x;
    voc_follow(v);
    break;
  case VOC_HOLD:
    v->hold = x;
    voc_follow(v);
    break;
  case VOC_CHANNELS:
    v->channels = (int)x;
    break;
  case VOC_LEVEL:
    daw_fx_glide(&v->level, daw_fx_db(x), v->live);
    break;
  case VOC_MIX:
    daw_fx_glide(&v->mix, x * 0.01f, v->live);
    break;
  case VOC_FREEZE:
    v->freeze = x >= 0.5f;
    break;
  case VOC_VOICES: {
    const int n = (int)(x + 0.5f);
    v->voices = n < 1 ? 1 : n > DAW_VOCODER_VOICES ? DAW_VOCODER_VOICES : n;
    voc_voices(v);
    break;
  }
  case VOC_USHIFT:
    v->ushift = x;
    voc_voices(v);
    break;
  case VOC_UPAN:
    v->upan = x;
    voc_voices(v);
    break;
  case VOC_MOD:
    daw_fx_glide(&v->mod, level_gain(x), v->live);
    break;
  case VOC_CAR:
    daw_fx_glide(&v->car, level_gain(x), v->live);
    break;
  case VOC_NOISE:
    daw_fx_glide(&v->noise, level_gain(x), v->live);
    break;
  case VOC_MOD_HP:
    v->mod_hz = x;
    voc_eq(v);
    break;
  case VOC_CAR_LP:
    v->car_hz = x;
    voc_eq(v);
    break;
  default:
    v->noise_hz = x;
    voc_eq(v);
    break;
  }
}

static float one_pole(float hz, uint32_t rate) {
  return 1.0f - udsp_exp2f(-6.2831853f * hz / (float)rate * 1.44269504f);
}

static void voc_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  VOC *v = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  v->rate = s->rate;
  v->bands = 20;
  v->order = 2;
  v->voices = 1;
  v->low = 80.0f;
  v->high = 12000.0f;
  v->bw = 100.0f;
  v->attack = 5.0f;
  v->release = 150.0f;
  v->mod_hz = v->noise_hz = 20.0f;
  v->car_hz = 20000.0f;
  v->track_hz = 110.0f;
  v->depth = 1.0f;
  v->density = 1.0f;
  v->ninc = 0xffffffffu;
  udsp_smooth_init(&v->level, 1.0f, f);
  udsp_smooth_init(&v->mix, 1.0f, f);
  udsp_smooth_init(&v->mod, 0.0f, f);
  udsp_smooth_init(&v->car, 0.0f, f);
  udsp_smooth_init(&v->noise, 0.0f, f);
  udsp_smooth_init(&v->unvoiced, 0.0f, f);
  v->rng[0] = 0x9e3779b9u;
  v->rng[1] = 0x7f4a7c15u;
  v->rng[2] = 0x85ebca6bu;
  v->rng[3] = 0xc2b2ae35u;
  v->rng[4] = 0x27d4eb2fu;
  udsp_osc_init(&v->osc[0], UDSP_OSC_SAW, 1);
  udsp_osc_init(&v->osc[1], UDSP_OSC_SAW, 1);
  v->ring_n = ring_size(s->rate);
  v->hop = s->rate * TRACK_HOP_MS / 1000;
  /* the high pass's pole, the powers' 10 ms, the switch's 2 / 30 ms */
  v->uv_hp =
      udsp_exp2f(-6.2831853f * UNVOICED_HZ / (float)s->rate * 1.44269504f);
  v->uv_pow = one_pole(1000.0f / (6.2831853f * 10.0f), s->rate);
  v->uv_fast = one_pole(1000.0f / (6.2831853f * 2.0f), s->rate);
  v->uv_slow = one_pole(1000.0f / (6.2831853f * 30.0f), s->rate);
  voc_tune(v);
  voc_follow(v);
  voc_voices(v);
  voc_eq(v);
  voc_track_inc(v);
}

/* --- the carrier -------------------------------------------------------- */

/* the noise carrier: a value held 1 / rate frames, density of them
 * there, as loud whatever density is */
static void noise_carrier(VOC *v, uint32_t n) {
  const float scale = 1.0f / sqrtf(v->density);
  const uint32_t keep =
      v->density >= 1.0f ? 0xffffffffu : (uint32_t)(v->density * 4294967295.0);
  for (uint32_t i = 0; i < n; i++) {
    const uint32_t was = v->nphase;
    v->nphase += v->ninc;
    if (v->nphase <= was || v->ninc == 0xffffffffu) {
      for (int s = 0; s < 2; s++) {
        const float w = white(&v->rng[s]);
        v->held[s] = xorshift(&v->rng[2]) <= keep ? w * scale : 0.0f;
      }
    }
    v->c[0][i] = v->held[0];
    v->c[1][i] = v->held[1];
  }
}

/* the modulator's pitch, every hop: the ring's last window through YIN,
 * kept while it finds nothing clear in range */
static void track(VOC *v) {
  float *ring = v->mem, *win = v->mem + v->ring_n,
        *scratch = v->mem + 2 * v->ring_n;
  float lo = v->track_low, hi = v->track_high;
  hi = hi < lo * 1.5f ? lo * 1.5f : hi;
  uint32_t w = 2 * (uint32_t)((float)v->rate / lo + 2.0f);
  w = w > v->ring_n ? v->ring_n : w;
  for (uint32_t i = 0; i < w; i++) {
    win[i] = ring[(v->ring_w + v->ring_n - w + i) % v->ring_n];
  }
  float aper = 1.0f;
  const float hz = udsp_yin(win, w, v->rate, lo, hi, 0.15f, scratch, &aper);
  if (hz > 0.0f && aper < 0.3f) {
    v->track_hz = hz;
    voc_track_inc(v);
  }
}

static void tracking_carrier(VOC *v, uint32_t n) {
  static const float WIDTH[] = {0.0f, 0.5f, 0.25f, 0.125f};
  float *ring = v->mem;
  for (uint32_t i = 0; i < n; i++) {
    ring[v->ring_w] = v->m[0][i];
    v->ring_w = (v->ring_w + 1) % v->ring_n;
  }
  udsp_osc_render(&v->osc[0], v->c[0], n);
  if (v->wave) {
    float b[RUN];
    v->osc[1].phase = v->osc[0].phase - n * v->osc[0].inc +
                      (uint32_t)(WIDTH[v->wave] * 4294967296.0f);
    udsp_osc_render(&v->osc[1], b, n);
    for (uint32_t i = 0; i < n; i++) {
      v->c[0][i] = 0.5f * (v->c[0][i] - b[i]);
    }
  }
  memcpy(v->c[1], v->c[0], n * sizeof(float));
}

/* noise into the carrier while the modulator's highs outweigh sens */
static void unvoiced(VOC *v, const float *uv, uint32_t n) {
  const float a = v->fast ? v->uv_fast : v->uv_slow;
  for (uint32_t i = 0; i < n; i++) {
    const float x = v->m[0][i];
    const float y = v->uv_hp * (v->uv_y1 + x - v->uv_x1);
    v->uv_x1 = x;
    v->uv_y1 = y;
    v->uv_hi += v->uv_pow * (y * y - v->uv_hi);
    v->uv_all += v->uv_pow * (x * x - v->uv_all);
    const float r = v->uv_all > 1e-9f ? v->uv_hi / v->uv_all : 1.0f;
    const float on = v->sens > 0.0f && r >= 1.0f - v->sens ? 1.0f : 0.0f;
    v->uv_on += a * (on - v->uv_on);
    const float g = uv[i] * v->uv_on;
    v->c[0][i] += g * white(&v->rng[4]);
    v->c[1][i] += g * white(&v->rng[4]);
  }
}

/* --- a run -------------------------------------------------------------- */

/* the envelope frame e's band gains into g: gate, depth, then every
 * voice's share at its shift (carrier band k takes the envelope at k -
 * shift, between bands by a line) */
static void gains(VOC *v, const float *e, int side, uint32_t lanes) {
  float *pad = v->pad[side] + REACH;
  const int n = v->bands;
  const float depth = v->depth;
  for (int k = 0; k < n; k++) {
    float x = e[k] < v->gate ? 0.0f : e[k];
    if (depth != 1.0f) {
      x = depth == 0.0f ? 1.0f
          : x > 1e-12f  ? udsp_exp2f(depth * udsp_log2f(x))
                        : 0.0f;
    }
    pad[k] = x;
  }
  float *g = v->g[side];
  memset(g, 0, lanes * sizeof(float));
  for (int i = 0; i < v->voices; i++) {
    const float at = -v->vshift[i];
    const float fl = floorf(at);
    const int i0 = (int)fl;
    const float fr = at - fl, w = v->vgain[i][side];
    const float w0 = w * (1.0f - fr), w1 = w * fr;
    udsp_mix_add_lerp(g, pad + i0, (size_t)n, w0, w1);
  }
}

static float dot(const float *a, const float *b, uint32_t n) {
  float s = 0.0f;
  for (uint32_t k = 0; k < n; k++) {
    s += a[k] * b[k];
  }
  return s;
}

static void voc_run(VOC *v, float *io, const float *aux, uint32_t n) {
  float level[RUN], mix[RUN], mod[RUN], car[RUN], nz[RUN], uv[RUN];
  udsp_smooth_render(&v->level, level, n);
  udsp_smooth_render(&v->mix, mix, n);
  udsp_smooth_render(&v->mod, mod, n);
  udsp_smooth_render(&v->car, car, n);
  udsp_smooth_render(&v->noise, nz, n);
  udsp_smooth_render(&v->unvoiced, uv, n);
  const int lr = v->channels == DAW_VOCODER_LR;
  const int mono = v->channels == DAW_VOCODER_MONO;
  for (uint32_t i = 0; i < n; i++) {
    const float l = io[2 * i], r = io[2 * i + 1];
    v->m[0][i] = lr ? l : 0.5f * (l + r);
    v->m[1][i] = r;
  }
  /* the carrier */
  switch (v->carrier) {
  case DAW_VOCODER_NOISE:
    noise_carrier(v, n);
    break;
  case DAW_VOCODER_EXTERNAL:
    for (uint32_t i = 0; i < n; i++) {
      v->c[0][i] = aux ? aux[2 * i] : 0.0f;
      v->c[1][i] = aux ? aux[2 * i + 1] : 0.0f;
    }
    break;
  case DAW_VOCODER_MODULATOR:
    for (uint32_t i = 0; i < n; i++) {
      v->c[0][i] = io[2 * i];
      v->c[1][i] = io[2 * i + 1];
    }
    break;
  default:
    tracking_carrier(v, n);
    break;
  }
  const int added = !udsp_smooth_settled(&v->noise) || v->noise.value != 0.0f ||
                    !udsp_smooth_settled(&v->unvoiced) ||
                    v->unvoiced.value != 0.0f;
  if (added) {
    float w[2 * RUN];
    for (uint32_t i = 0; i < n; i++) {
      w[2 * i] = nz[i] * white(&v->rng[3]);
      w[2 * i + 1] = nz[i] * white(&v->rng[3]);
    }
    udsp_eq_stereo(&v->noise_hp, w, n);
    for (uint32_t i = 0; i < n; i++) {
      v->c[0][i] += w[2 * i];
      v->c[1][i] += w[2 * i + 1];
    }
    unvoiced(v, uv, n);
  }
  /* mono: the sides' average -- the noise carrier's left alone, its
   * sides being independent (half the power) */
  if (mono && v->carrier != DAW_VOCODER_NOISE) {
    for (uint32_t i = 0; i < n; i++) {
      v->c[0][i] = 0.5f * (v->c[0][i] + v->c[1][i]);
    }
  }
  /* the passes, before the bands overwrite nothing of theirs */
  float pass[2 * RUN];
  for (uint32_t i = 0; i < n; i++) {
    pass[2 * i] = v->c[0][i];
    pass[2 * i + 1] = v->c[mono ? 0 : 1][i];
  }
  udsp_eq_stereo(&v->car_lp, pass, n);
  float mp[2 * RUN];
  memcpy(mp, io, 2 * n * sizeof(float));
  udsp_eq_stereo(&v->mod_hp, mp, n);
  for (uint32_t i = 0; i < 2 * n; i++) {
    pass[i] = pass[i] * car[i / 2] + mp[i] * mod[i / 2];
  }
  /* the bands: the carrier's a side each (one in mono); the
   * modulator's its own, or the carrier's when the carrier is it */
  const int csides = mono ? 1 : 2, msides = lr ? 2 : 1;
  const uint32_t lanes = v->cb[0].lanes;
  for (int s = 0; s < csides; s++) {
    udsp_bank_run(&v->cb[s], v->c[s], 1, v->cband[s], n);
  }
  const int same = v->carrier == DAW_VOCODER_MODULATOR && !added && !v->retro;
  for (int s = 0; s < msides; s++) {
    if (same && (lr || mono)) {
      memcpy(v->mband[s], v->cband[s], n * lanes * sizeof(float));
    } else if (same) {
      for (uint32_t j = 0; j < n * lanes; j++) {
        v->mband[s][j] = 0.5f * (v->cband[0][j] + v->cband[1][j]);
      }
    } else {
      udsp_bank_run(&v->mb[s], v->m[s], 1, v->mband[s], n);
    }
    if (v->freeze) {
      for (uint32_t i = 0; i < n; i++) {
        memcpy(v->mband[s] + i * lanes, v->mf[s].env, lanes * sizeof(float));
      }
    } else {
      udsp_follow_run(&v->mf[s], v->mband[s], n);
    }
  }
  if (v->enhance) {
    for (int s = 0; s < csides; s++) {
      memcpy(v->cenv, v->cband[s], n * lanes * sizeof(float));
      udsp_follow_run(&v->cf[s], v->cenv, n);
      for (uint32_t j = 0; j < n * lanes; j++) {
        v->cband[s][j] /= v->cenv[j] + ENHANCE_FLOOR;
      }
    }
  }
  const float *comp =
      v->carrier == DAW_VOCODER_NOISE && !v->enhance ? v->comp : NULL;
  const float norm = v->carrier != DAW_VOCODER_MODULATOR ? v->norm_inc
                     : v->enhance                        ? v->norm_enh
                                                         : v->norm_raw;
  for (uint32_t i = 0; i < n; i++) {
    for (int side = 0; side < 2; side++) {
      gains(v, v->mband[lr ? side : 0] + i * lanes, side, lanes);
      if (comp) {
        for (int k = 0; k < v->bands; k++) {
          v->g[side][k] *= comp[k];
        }
      }
    }
    for (int ch = 0; ch < 2; ch++) {
      const float *cb = v->cband[mono ? 0 : ch] + i * lanes;
      const float wet =
          norm * level[i] * dot(cb, v->g[ch], lanes) + pass[2 * i + ch];
      io[2 * i + ch] = io[2 * i + ch] * (1.0f - mix[i]) + wet * mix[i];
    }
  }
}

static void voc_render_aux(VOC *v, float *io, const float *aux,
                           uint32_t frames) {
  while (frames) {
    uint32_t n = frames < RUN ? frames : RUN;
    if (v->carrier == DAW_VOCODER_TRACKING) {
      /* a run ends on the hop, so the estimates fall on the same frames
       * at any block size */
      const uint32_t left = v->hop - v->since;
      n = n < left ? n : left;
    }
    if (v->source == DAW_VOCODER_FROM_SIDECHAIN) {
      /* the inputs swapped: the sidechain modulates, the input carries */
      float in[2 * RUN];
      memcpy(in, io, 2 * n * sizeof(float));
      if (aux) {
        memcpy(io, aux, 2 * n * sizeof(float));
      } else {
        memset(io, 0, 2 * n * sizeof(float));
      }
      voc_run(v, io, in, n);
    } else {
      voc_run(v, io, aux, n);
    }
    if (v->carrier == DAW_VOCODER_TRACKING && (v->since += n) == v->hop) {
      v->since = 0;
      track(v);
    }
    io += 2 * n;
    aux = aux ? aux + 2 * n : NULL;
    frames -= n;
  }
}

/* the split's render gets io alone: the block's aux found by io's
 * offset into it */
typedef struct {
  VOC *v;
  const float *io_base, *aux_base;
} SPLIT_CTX;

static void split_set(void *st, uint32_t i, float x) {
  voc_set(((SPLIT_CTX *)st)->v, i, x);
}

static void split_render(void *st, float *io, uint32_t frames) {
  SPLIT_CTX *c = st;
  const float *aux = c->aux_base ? c->aux_base + (io - c->io_base) : NULL;
  voc_render_aux(c->v, io, aux, frames);
}

static const DAW_SPLIT VOC_SPLIT = {split_set, NULL, split_render, NULL};

static void voc_process(void *st, const DAW_PROCESS *p) {
  VOC *v = st;
  v->live = 1;
  const DAW_BUS *aux = daw_process_input(p, DAW_SIDECHAIN_BUS);
  SPLIT_CTX c = {v, p->io, aux ? aux->data : NULL};
  daw_process_split(&c, p, &VOC_SPLIT);
  for (int k = 0; k < v->bands; k++) {
    const float a = v->mf[0].env[k], b = v->mf[1].env[k];
    daw_fx_publish(&v->shown[k], a > b ? a : b);
  }
  atomic_fetch_add_explicit(&v->blocks, 1, memory_order_relaxed);
}

/* the envelopes' fall, seven times their release past the hold, and
 * the narrowest band's ring */
static uint32_t voc_tail(const void *st) {
  const VOC *v = st;
  return (uint32_t)(ms_frames(v, 7.0f * v->release + v->hold + 100.0f));
}

static const DAW_BUS_INFO INPUTS[] = {
    {"Main", DAW_BUS_MAIN, 2, DAW_BUS_DEFAULT_ACTIVE},
    {"Sidechain", DAW_BUS_AUX, 2, 0},
};

/* the carriers' own groups: Noise's but for noise, Tracking's but for
 * pitch tracking */
static uint32_t voc_unused(const float *p) {
  const int c = (int)p[VOC_CARRIER];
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

int daw_vocoder_band_hz(const float *p, float *hz) {
  int n = (int)p[VOC_BANDS];
  n = n < 2 ? 2 : (n > DAW_VOCODER_BANDS ? DAW_VOCODER_BANDS : n);
  float lo;
  const float span = bank_span(p[VOC_LOW], p[VOC_HIGH], &lo);
  for (int k = 0; k < n; k++) {
    hz[k] = lo * udsp_exp2f(span * (float)k / (float)(n - 1));
  }
  return n;
}

void daw_vocoder_read(const void *st, DAW_VOC_READING *out) {
  const VOC *v = st;
  out->n = v->bands;
  for (int k = 0; k < v->bands && k < DAW_VOCODER_BANDS; k++) {
    out->level[k] = daw_fx_reading(&v->shown[k]);
  }
  out->blocks = atomic_load_explicit((_Atomic uint32_t *)&v->blocks,
                                     memory_order_relaxed);
}
