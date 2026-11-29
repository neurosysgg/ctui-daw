#include "reverb.h"

#include <math.h>
#include <stdlib.h>

#include "fx/eq.h"
#include "fx/fdn.h"
#include "synth/osc.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST

#define REV_SHELF_SPAN 1.93f /* sqrt(2190 / 588) */
#define REV_SHELF_LOW 0.464f

static const char *const LAWS[] = {"linear", "equal power"};
static const char *const DAMP_MODES[] = {"low pass", "shelf"};

/* --- daw.reverb --------------------------------------------------------- */

enum { G_INPUT, G_TAIL, G_REV_OUT };
static const char *const REV_GROUPS[] = {"Input", "Tail", "Output"};

static const DAW_PARAM_INFO REV_INFO[REV_PARAMS] = {
    {1, "predelay", "ms", 0, 250, 10, LIN, NULL, A, G_INPUT, "pre"},
    {2, "size", "%", 20, 200, 100, LOG, NULL, A, G_TAIL, NULL},
    {3, "decay", "s", 0.2f, 60, 2.5f, LOG, NULL, A, G_TAIL, NULL},
    {4, "damping", "Hz", 500, 20000, 6000, LOG, NULL, A, G_TAIL, "damp"},
    {5, "diffusion", "%", 0, 100, 60, LIN, NULL, A, G_INPUT, "diffuse"},
    {6, "modulation", "%", 0, 100, 30, LIN, NULL, A, G_TAIL, "mod"},
    {7, "width", "%", 0, 150, 100, LIN, NULL, A, G_REV_OUT, NULL},
    {8, "low cut", "Hz", 20, 2000, 100, LOG, NULL, A, G_REV_OUT, "lo cut"},
    {9, "high cut", "Hz", 1000, 20000, 12000, LOG, NULL, A, G_REV_OUT,
     "hi cut"},
    {10, "dry/wet", "%", 0, 100, 30, LIN, NULL, A, G_REV_OUT, "mix"},
    {11, "mix law", "", 0, 1, 0, LIST, LAWS, A, G_REV_OUT, "law"},
    {12, "damp mode", "", 0, 1, 0, LIST, DAMP_MODES, A, G_TAIL, NULL},
    {13, "shelf", "dB/s", 0, 120, 30, LIN, NULL, A, G_TAIL, NULL},
    {14, "diffuse", "dB", -24, 24, 0, LIN, NULL, A, G_REV_OUT, NULL},
    {15, "early", "%", 0, 100, 0, LIN, NULL, A, G_INPUT, NULL},
};

/* Kilohearts' Reverb's early reflections at its size 1 (ours KHS_SIZE),
 * measured: two taps from each input to each output */
#define KHS_SIZE 1.561f
static const UDSP_FDN_TAP EARLY[] = {
    {17.771f, 0, 0, -0.45f}, {41.729f, 0, 0, 0.35f},   {29.646f, 0, 1, 0.40f},
    {62.479f, 0, 1, -0.25f}, {31.729f, 1, 0, -0.50f},  {83.354f, 1, 0, 0.20f},
    {36.396f, 1, 1, 0.30f},  {100.646f, 1, 1, -0.15f},
};
/* with them all in, the input's share of the tail and theirs */
#define EARLY_KEEP 0.65f
#define EARLY_FEED 0.95f

typedef struct {
  uint32_t rate, pos;
  int live;
  float p[REV_PARAMS];
  int law;
  UDSP_SMOOTH size, decay, mix; /* a factor, seconds, a fraction */
  UDSP_EQ_BAND lo, hi;          /* on the wet */
  UDSP_FDN f;
  float wet[2 * DAW_MAX_BLOCK];
  float mem[]; /* the FDN's */
} REV;

static size_t rev_size(const DAW_SETUP *s) {
  return sizeof(REV) + udsp_fdn_floats(s->rate) * sizeof(float);
}

static void rev_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  REV *r = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  r->rate = s->rate;
  udsp_fdn_init(&r->f, r->mem, s->rate);
  udsp_smooth_init(&r->size, 1.0f, f);
  udsp_smooth_init(&r->decay, 2.5f, f);
  udsp_smooth_init(&r->mix, 0.3f, f);
  udsp_eq_reset(&r->lo);
  udsp_eq_reset(&r->hi);
}

static void rev_tune(REV *r) {
  /* the shelf: two first-order ones an octave and a bit either side of
   * the damping's frequency, shelf's loss shared out as Kilohearts'
   * Reverb's is (measured: 46 % at 588 Hz, 54 % at 2190, a total of 0.8
   * dB a second per % of its damping) */
  const float e = r->p[REV_EARLY] * 0.01f;
  UDSP_FDN_TAP taps[N(EARLY)];
  for (uint32_t k = 0; k < N(EARLY); k++) {
    taps[k] = EARLY[k];
    taps[k].ms /= KHS_SIZE;
  }
  udsp_fdn_set_early(&r->f, taps, e > 0.0f ? (int)N(EARLY) : 0, e, EARLY_KEEP,
                     EARLY_FEED);
  udsp_fdn_set_diffuse(&r->f, daw_fx_db(r->p[REV_DIFFUSE]));
  const int shelf = r->p[REV_DAMP_MODE] >= 0.5f;
  const float hz = r->p[REV_DAMPING];
  udsp_fdn_set_shelf(&r->f, shelf, REV_SHELF_LOW * r->p[REV_SHELF],
                     hz * REV_SHELF_SPAN,
                     (1.0f - REV_SHELF_LOW) * r->p[REV_SHELF]);
  udsp_fdn_set(&r->f, r->size.value, r->decay.value,
               shelf ? hz / REV_SHELF_SPAN : hz, r->p[REV_DIFFUSION] * 0.01f,
               r->p[REV_MODULATION] * 0.01f, r->p[REV_PREDELAY],
               r->p[REV_WIDTH] * 0.01f);
}

static void rev_set(void *st, uint32_t i, float x) {
  REV *r = st;
  r->p[i] = x;
  switch (i) {
  case REV_SIZE:
    daw_fx_glide(&r->size, x * 0.01f, r->live);
    break;
  case REV_DECAY:
    daw_fx_glide(&r->decay, x, r->live);
    break;
  case REV_MIX:
    daw_fx_glide(&r->mix, x * 0.01f, r->live);
    return;
  case REV_LAW:
    r->law = x >= 0.5f;
    return;

  case REV_LOW_CUT:
    udsp_eq_set(&r->lo, UDSP_EQ_LOW_CUT_12, x, 0.7071f, 0.0f, r->rate);
    return;
  case REV_HIGH_CUT:
    udsp_eq_set(&r->hi, UDSP_EQ_HIGH_CUT_12, x, 0.7071f, 0.0f, r->rate);
    return;
  default:
    break;
  }
  rev_tune(r);
}

static void rev_render(void *st, float *io, uint32_t frames) {
  REV *r = st;
  while (frames) {
    if (r->pos == 0 &&
        !(udsp_smooth_settled(&r->size) && udsp_smooth_settled(&r->decay))) {
      udsp_smooth_skip(&r->size, DAW_FX_STEP);
      udsp_smooth_skip(&r->decay, DAW_FX_STEP);
      rev_tune(r);
    }
    /* settled, the rest at once: the same bits as a period at a time */
    const uint32_t k =
        udsp_smooth_settled(&r->size) && udsp_smooth_settled(&r->decay)
            ? frames
            : daw_fx_chunk(r->pos, frames);
    udsp_fdn_stereo(&r->f, io, r->wet, k);
    UDSP_EQ_BAND *const cuts[2] = {&r->lo, &r->hi};
    udsp_eq_chain(cuts, 2, r->wet, k);
    for (uint32_t i = 0; i < k; i++) {
      const float m = udsp_smooth_next(&r->mix);
      float dry = 1.0f - m, wet = m;
      if (r->law) {
        /* a quarter turn's share: cos and sin, c-µdsp's */
        dry = udsp_osc_sine(0.25f * m + 0.25f);
        wet = udsp_osc_sine(0.25f * m);
      }
      io[2 * i] = io[2 * i] * dry + r->wet[2 * i] * wet;
      io[2 * i + 1] = io[2 * i + 1] * dry + r->wet[2 * i + 1] * wet;
    }
    io += 2 * k;
    frames -= k;
    r->pos = (uint32_t)((r->pos + k) % DAW_FX_STEP);
  }
}

static const DAW_SPLIT REV_SPLIT = {rev_set, NULL, rev_render, NULL};

static void rev_process(void *st, const DAW_PROCESS *p) {
  ((REV *)st)->live = 1;
  daw_process_split(st, p, &REV_SPLIT);
}

/* 60 dB down after the decay, the predelay before it */
static uint32_t rev_tail(const void *st) {
  const REV *r = st;
  return (uint32_t)((r->decay.target + r->p[REV_PREDELAY] * 0.001f) *
                    (float)r->rate);
}

static void rev_idle(void *st, uint32_t frames) {
  REV *r = st;
  udsp_fdn_idle(&r->f, frames);
  r->pos = (uint32_t)((r->pos + frames) % DAW_FX_STEP);
}

int daw_reverb_response(const float *params, uint32_t rate, int n, float lo_ms,
                        float hi_ms, float *whole_db, float *highs_db,
                        float *worked) {
  const DAW_SETUP setup = {.rate = rate, .max_block = DAW_MAX_BLOCK};
  REV *r = calloc(1, rev_size(&setup));
  if (!r || n < 1 || !(lo_ms > 0.0f) || hi_ms <= lo_ms) {
    free(r);
    return 0;
  }
  rev_init(r, &setup, NULL);
  for (uint32_t i = 0; i < REV_PARAMS; i++) {
    rev_set(r, i, params[i]);
  }
  rev_set(r, REV_MIX, 100.0f);
  rev_set(r, REV_LAW, 0.0f);
  float end = params[REV_PREDELAY] + 1200.0f * params[REV_DECAY];
  end = end > DAW_REVERB_SHOWN_MS ? DAW_REVERB_SHOWN_MS : end;
  end = end > hi_ms ? hi_ms : end;
  *worked = end;
  const uint32_t frames = (uint32_t)((double)end * rate / 1000.0);
  double *e = calloc(2 * (size_t)n, sizeof *e);
  uint32_t *cnt = calloc((size_t)n, sizeof *cnt);
  if (!e || !cnt) {
    free(e);
    free(cnt);
    free(r);
    return 0;
  }
  /* the highs: a one-pole's high pass at 4 kHz */
  const float a =
      (float)udsp_exp2(-1.4426950408889634 * 2.0 * 3.14159265 * 4000.0 / rate);
  float lp[2] = {0.0f, 0.0f};
  const double span = log((double)hi_ms / lo_ms);
  float io[2 * DAW_MAX_BLOCK];
  for (uint32_t f0 = 0; f0 < frames; f0 += DAW_MAX_BLOCK) {
    const uint32_t c =
        frames - f0 < DAW_MAX_BLOCK ? frames - f0 : DAW_MAX_BLOCK;
    memset(io, 0, sizeof io);
    if (f0 == 0) {
      io[0] = io[1] = 1.0f;
    }
    rev_render(r, io, c);
    for (uint32_t i = 0; i < c; i++) {
      const double ms = (f0 + i + 0.5) * 1000.0 / rate;
      if (ms < lo_ms) {
        continue;
      }
      int k = (int)(log(ms / lo_ms) / span * n);
      k = k >= n ? n - 1 : k;
      double w = 0.0, h = 0.0;
      for (int ch = 0; ch < 2; ch++) {
        const float x = io[2 * i + ch];
        lp[ch] = x + a * (lp[ch] - x);
        w += (double)x * x;
        h += (double)(x - lp[ch]) * (x - lp[ch]);
      }
      e[2 * k] += w;
      e[2 * k + 1] += h;
      cnt[k]++;
    }
  }
  double top = 0.0;
  for (int k = 0; k < n; k++) {
    if (cnt[k]) {
      e[2 * k] /= cnt[k];
      e[2 * k + 1] /= cnt[k];
      top = e[2 * k] > top ? e[2 * k] : top;
    }
  }
  for (int k = 0; k < n; k++) {
    const double ms = lo_ms * exp(span * (k + 1.0) / n);
    const int have = cnt[k] && ms <= end * 1.0001 && top > 0.0;
    whole_db[k] = have && e[2 * k] > 0.0 ? (float)(10.0 * log10(e[2 * k] / top))
                                         : -INFINITY;
    highs_db[k] = have && e[2 * k + 1] > 0.0
                      ? (float)(10.0 * log10(e[2 * k + 1] / top))
                      : -INFINITY;
  }
  free(e);
  free(cnt);
  free(r);
  return 1;
}

static const uint32_t REV_HANDLES[] = {REV_PREDELAY, REV_DECAY};
static const DAW_PICTURE REV_PICTURES[] = {
    {G_TAIL, DAW_PICTURE_DECAY, 0, 2, REV_HANDLES, N(REV_HANDLES), 0, 0}};

const DAW_DEVICE_TYPE daw_reverb_type = {
    .id = "daw.reverb",
    .name = "Reverb",
    .role = DAW_ROLE_EFFECT,
    .n_params = REV_PARAMS,
    .params = REV_INFO,
    .size = rev_size,
    .init = rev_init,
    .set_param = rev_set,
    .process = rev_process,
    .tail = rev_tail,
    .idle = rev_idle,
    .groups = REV_GROUPS,
    .n_groups = N(REV_GROUPS),
    .pictures = REV_PICTURES,
    .n_pictures = N(REV_PICTURES),
};
