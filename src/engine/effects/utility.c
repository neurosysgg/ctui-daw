#include "utility.h"

#include <string.h>

#include "fx/dyn.h"
#include "fx/eq.h"
#include "fx/gain.h"
#include "fx/line.h"
#include "fx/xover.h"
#include "synth/pitch.h"

#include "engine/modulator.h"
#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST
#define TOGGLE DAW_SCALE_TOGGLE

enum { G_INPUT, G_WIDTH, G_OUTPUT };

static const char *const UT_GROUPS[] = {"Input", "Width", "Output"};
static const char *const CHANNELS[] = {"left", "stereo", "right", "swap"};
static const char *const WIDTH_MODES[] = {"width", "mid/side"};
static const char *const STEREOIZE[] = {"off", "delay", "diffuse"};

static const DAW_PARAM_INFO UT_INFO[UT_PARAMS] = {
    {1, "channel", "", 0, 3, UT_STEREO, LIST, CHANNELS, A, G_INPUT, "chan"},
    {2, "phase left", "", 0, 1, 0, TOGGLE, NULL, A, G_INPUT, "Phz-L"},
    {3, "phase right", "", 0, 1, 0, TOGGLE, NULL, A, G_INPUT, "Phz-R"},
    {4, "dc", "", 0, 1, 0, TOGGLE, NULL, A, G_INPUT, "DC"},
    {5, "width mode", "", 0, 1, 0, LIST, WIDTH_MODES, A, G_WIDTH, "mode"},
    {6, "width", "%", 0, 400, 100, LIN, NULL, A, G_WIDTH, NULL},
    {7, "mid/side", "%", -100, 100, 0, LIN, NULL, A, G_WIDTH, "M/S"},
    {8, "mono", "", 0, 1, 0, TOGGLE, NULL, A, G_WIDTH, NULL},
    {9, "bass mono", "", 0, 1, 0, TOGGLE, NULL, A, G_WIDTH, "bass"},
    {10, "bass freq", "Hz", 50, 500, 120, LOG, NULL, A, G_WIDTH, "b freq"},
    {11, "gain", "dB", DAW_UTILITY_FLOOR_DB, 35, 0, LIN, NULL, A, G_OUTPUT,
     NULL},
    {12, "balance", "", -1, 1, 0, LIN, NULL, A, G_OUTPUT, NULL},
    {13, "mute", "", 0, 1, 0, TOGGLE, NULL, A, G_OUTPUT, NULL},
    {14, "level", "%", 0, 100, 100, LIN, NULL, A, G_OUTPUT, NULL},
    {15, "stereoize", "", 0, 2, UT_STZ_OFF, LIST, STEREOIZE, A, G_WIDTH, "stz"},
    {16, "stz time", "ms", 1, 20, 6, LIN, NULL, A, G_WIDTH, "stz ms"},
    {17, "pan", "%", -100, 100, 0, LIN, NULL, A, G_OUTPUT, NULL},
};

/* Ozone Imager 2's Stereoize II, measured (notes/vst-replace.md
 * v6b): 2 + 2 round((ms - 1) / 0.95) taps over the time, a quarter (the
 * odd ones rounded up) in each of four segments ending at these shares of
 * it, at these gains -- the places our own draw: the seed whose draw at
 * 6 ms (the corpus' commonest) comes closest to Ozone's in third-octave
 * levels, of 5000 (2.7 dB rms, the median seed's 6.8) */
#define STZ_MAX_MS 20
#define STZ_SEED 3039u
static const float STZ_EDGE[5] = {0.0f, 0.022f, 0.088f, 0.32f, 1.0f};
static const float STZ_GAIN[4] = {0.2125f, 0.1375f, 0.0875f, 0.05f};

typedef struct {
  uint32_t rate, pos;
  int live;
  float v[UT_PARAMS]; /* the parameters as set */
  /* the input's matrix (out left = a[0] l + a[1] r, out right = a[2] l +
   * a[3] r), the DC filter's and the bass mono's share, the bass mono's
   * frequency (octaves over 1 kHz), the mid's and the side's gains, the
   * output's two */
  UDSP_SMOOTH a[4], dc, bass, oct, gm, gs, gl, gr;
  UDSP_SMOOTH lv;     /* the level: a modulator's tick's glide */
  UDSP_SMOOTH pl, pr; /* the pan's two: a modulator's tick's glide too */
  UDSP_SMOOTH sd, sv; /* stereoize's delay's and diffuser's shares */
  float stz_ms;       /* the time the taps were drawn for */
  UDSP_VELVET vd, vv; /* the delay (one tap), the diffuser */
  UDSP_LINE line;     /* the mid, for both */
  UDSP_EQ_BAND dc_cut;
  UDSP_XOVER xo; /* the bass mono's split */
  float dry[2 * DAW_MAX_BLOCK];
  float low[2 * DAW_MAX_BLOCK]; /* the bass mono's low band */
  float mid[DAW_MAX_BLOCK], wd[DAW_MAX_BLOCK], wv[DAW_MAX_BLOCK];
  DAW_FX_LEVELS m; /* in and out: the panel's, while watched */
  int watched;     /* this block */
  float mem[];     /* the line's */
} UT;

static uint32_t ut_line(uint32_t rate) {
  return udsp_line_size(STZ_MAX_MS * rate / 1000 + DAW_MAX_BLOCK + 2);
}

static size_t ut_size(const DAW_SETUP *setup) {
  return sizeof(UT) + (size_t)ut_line(setup->rate) * sizeof(float);
}

static float ut_oct(float hz) { return udsp_log2f(hz * 0.001f); }

static void ut_tune(UT *utility) {
  const float hz = 1000.0f * (float)udsp_exp2(utility->oct.value);
  udsp_xover_set(&utility->xo, 2, &hz, utility->rate);
}

/* the pan's gains at x (-1..1): LFOTool's law, measured (notes/vst-replace.md
 * step 2) -- a parabola through the equal-power law's
 * 0, 1 and sqrt 2 at the far end, the centre and the near one: unity at
 * the centre exactly, +3 dB the side panned to */
static void ut_pan(float x, float *gain_l, float *gain_r) {
  /* 1 / sqrt 2, 1 - it */
  const float a = 0.70710678f;
  const float b = 0.29289322f;

  x = x < -1.0f ? -1.0f : (x > 1.0f ? 1.0f : x);
  *gain_l = 1.0f - a * x - b * x * x;
  *gain_r = 1.0f + a * x - b * x * x;
}

/* to x unless it's on its way there already (a glide restarted for
 * nothing would keep the fast path off) */
static void ut_glide(UDSP_SMOOTH *smooth, float x, int live) {
  if (smooth->target != x || (!live && smooth->value != x)) {
    daw_fx_glide(smooth, x, live);
  }
}

/* a crossfade switched on from nothing: its filter starts afresh, not on
 * what it held when it was last on (1: reset it) */
static int ut_switch(UDSP_SMOOTH *smooth, float x, int live) {
  const int fresh =
      x > 0.0f && udsp_smooth_settled(smooth) && smooth->value == 0.0f;
  ut_glide(smooth, x, live);
  return fresh;
}

static int ut_on(const UDSP_SMOOTH *smooth) {
  return !(udsp_smooth_settled(smooth) && smooth->value == 0.0f);
}

void daw_utility_stz_taps(float ms, uint32_t rate, UDSP_VELVET *delay,
                          UDSP_VELVET *diffuse) {
  const float frames = ms * (float)rate / 1000.0f;
  delay->n = 1;
  delay->at[0] = (uint32_t)(frames + 0.5f);
  delay->g[0] = 1.0f;
  const uint32_t count = 2 + 2 * (uint32_t)((ms - 1.0f) / 0.95f + 0.5f);
  UDSP_VELVET_SEG seg[4];

  for (int k = 0; k < 4; k++) {
    const uint32_t from = (uint32_t)(STZ_EDGE[k] * frames);
    const uint32_t to = (uint32_t)(STZ_EDGE[k + 1] * frames);

    seg[k] =
        (UDSP_VELVET_SEG){from, to > from ? to : from + 1,
                          k % 2 ? count / 4 : (count + 3) / 4, STZ_GAIN[k]};
  }

  udsp_velvet_make(diffuse, seg, 4, STZ_SEED);
}

/* stereoize's taps for its time: the delay's one, the diffuser's drawn */
static void ut_taps(UT *utility) {
  daw_utility_stz_taps(utility->stz_ms, utility->rate, &utility->vd,
                       &utility->vv);
}

/* every stage's targets from the parameters */
static void ut_targets(UT *utility) {
  static const float CH[4][4] = {
      [UT_LEFT] = {1, 0, 1, 0},
      [UT_STEREO] = {1, 0, 0, 1},
      [UT_RIGHT] = {0, 1, 0, 1},
      [UT_SWAP] = {0, 1, 1, 0},
  };
  const int ch = (int)utility->v[UT_CHANNEL];
  const float peak_l = utility->v[UT_PHASE_L] >= 0.5f ? -1.0f : 1.0f;
  const float peak_r = utility->v[UT_PHASE_R] >= 0.5f ? -1.0f : 1.0f;
  const float a[4] = {CH[ch][0] * peak_l, CH[ch][1] * peak_l,
                      CH[ch][2] * peak_r, CH[ch][3] * peak_r};

  for (int k = 0; k < 4; k++) {
    ut_glide(&utility->a[k], a[k], utility->live);
  }

  if (ut_switch(&utility->dc, utility->v[UT_DC] >= 0.5f ? 1.0f : 0.0f,
                utility->live)) {
    udsp_eq_reset(&utility->dc_cut);
  }

  if (ut_switch(&utility->bass, utility->v[UT_BASS_MONO] >= 0.5f ? 1.0f : 0.0f,
                utility->live)) {
    udsp_xover_reset(&utility->xo);
  }

  ut_glide(&utility->oct, ut_oct(utility->v[UT_BASS_FREQ]), utility->live);
  float gain_m = 1.0f;
  float gain_s = utility->v[UT_WIDTH] * 0.01f;

  if (utility->v[UT_WIDTH_MODE] >= 0.5f) {
    const float x = utility->v[UT_MID_SIDE] * 0.01f;
    gain_m = x > 0.0f ? 1.0f - x : 1.0f;
    gain_s = x < 0.0f ? 1.0f + x : 1.0f;
  }

  if (utility->v[UT_MONO] >= 0.5f) {
    gain_s = 0.0f;
  }

  ut_glide(&utility->gm, gain_m, utility->live);
  ut_glide(&utility->gs, gain_s, utility->live);
  float bl;
  float br;
  udsp_pan_gains(utility->v[UT_BALANCE], UDSP_PAN_BALANCE, &bl, &br);

  const float gain =
      utility->v[UT_MUTE] >= 0.5f || utility->v[UT_GAIN] <= DAW_UTILITY_FLOOR_DB
          ? 0.0f
          : daw_fx_db(utility->v[UT_GAIN]);
  ut_glide(&utility->gl, gain * bl, utility->live);
  ut_glide(&utility->gr, gain * br, utility->live);
  ut_glide(&utility->lv, utility->v[UT_LEVEL] * 0.01f, utility->live);
  float ql;
  float qr;
  ut_pan(utility->v[UT_PAN] * 0.01f, &ql, &qr);
  ut_glide(&utility->pl, ql, utility->live);
  ut_glide(&utility->pr, qr, utility->live);
  /* the mid's line cleared where stereoize comes on from off */
  const int was = ut_on(&utility->sd) || ut_on(&utility->sv);
  const int mode = (int)utility->v[UT_STEREOIZE];
  const int d = ut_switch(&utility->sd, mode == UT_STZ_DELAY ? 1.0f : 0.0f,
                          utility->live);
  const int value = ut_switch(
      &utility->sv, mode == UT_STZ_DIFFUSE ? 1.0f : 0.0f, utility->live);

  if ((d || value) && !was) {
    udsp_line_clear(&utility->line);
  }

  if (utility->v[UT_STZ_TIME] != utility->stz_ms) {
    utility->stz_ms = utility->v[UT_STZ_TIME];
    ut_taps(utility);
  }
}

static void ut_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  UT *utility = state;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);
  utility->rate = setup->rate;
  UDSP_SMOOTH *all[] = {&utility->a[0], &utility->a[1], &utility->a[2],
                        &utility->a[3], &utility->dc,   &utility->bass,
                        &utility->oct,  &utility->gm,   &utility->gs,
                        &utility->gl,   &utility->gr,   &utility->sd,
                        &utility->sv};

  for (uint32_t k = 0; k < N(all); k++) {
    udsp_smooth_init(all[k], 0.0f, frames);
  }

  udsp_smooth_init(&utility->lv, 0.0f, DAW_MOD_CR);
  udsp_smooth_init(&utility->pl, 0.0f, DAW_MOD_CR);
  udsp_smooth_init(&utility->pr, 0.0f, DAW_MOD_CR);

  for (uint32_t i = 0; i < UT_PARAMS; i++) {
    utility->v[i] = UT_INFO[i].def;
  }

  udsp_eq_reset(&utility->dc_cut);
  udsp_eq_set(&utility->dc_cut, UDSP_EQ_LOW_CUT_12, 10.0f, 0.7071f, 0.0f,
              setup->rate);
  udsp_xover_reset(&utility->xo);
  udsp_line_init(&utility->line, utility->mem, ut_line(setup->rate));
  ut_targets(utility);
  ut_tune(utility);
}

static void ut_set(void *state, uint32_t i, float x) {
  UT *utility = state;
  if (i >= UT_PARAMS) {
    return;
  }

  utility->v[i] = x;
  ut_targets(utility);

  if (!utility->live) {
    ut_tune(utility);
  }
}

static int ut_settled(const UT *utility) {
  return udsp_smooth_settled(&utility->a[0]) &&
         udsp_smooth_settled(&utility->a[1]) &&
         udsp_smooth_settled(&utility->a[2]) &&
         udsp_smooth_settled(&utility->a[3]) &&
         udsp_smooth_settled(&utility->dc) &&
         udsp_smooth_settled(&utility->bass) &&
         udsp_smooth_settled(&utility->oct) &&
         udsp_smooth_settled(&utility->gm) &&
         udsp_smooth_settled(&utility->gs) &&
         udsp_smooth_settled(&utility->gl) &&
         udsp_smooth_settled(&utility->gr) &&
         udsp_smooth_settled(&utility->lv) &&
         udsp_smooth_settled(&utility->pl) &&
         udsp_smooth_settled(&utility->pr) &&
         udsp_smooth_settled(&utility->sd) && udsp_smooth_settled(&utility->sv);
}

/* settled where nothing changes the signal: each stage's identity is
 * exact (l * 1 + r * 0), so skipping it leaves the same bits */
static int ut_identity(const UT *utility) {
  return ut_settled(utility) && utility->a[0].value == 1.0f &&
         utility->a[1].value == 0.0f && utility->a[2].value == 0.0f &&
         utility->a[3].value == 1.0f && utility->dc.value == 0.0f &&
         utility->bass.value == 0.0f && utility->gm.value == 1.0f &&
         utility->gs.value == 1.0f && utility->gl.value == 1.0f &&
         utility->gr.value == 1.0f && utility->lv.value == 1.0f &&
         utility->pl.value == 1.0f && utility->pr.value == 1.0f &&
         utility->sd.value == 0.0f && utility->sv.value == 0.0f;
}

/* the width's stage with stereoize: the mid through the delay and the
 * diffuser, added to the side as much as the width is past 100 % */
static void ut_stereoize(UT *utility, float *io, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    utility->mid[i] = (io[2 * i] + io[2 * i + 1]) * 0.5f;
  }

  udsp_line_write(&utility->line, utility->mid, count);
  if (ut_on(&utility->sd)) {
    udsp_velvet_read(&utility->vd, &utility->line, utility->wd, count);
  }

  else {
    memset(utility->wd, 0, count * sizeof(float));
  }

  if (ut_on(&utility->sv)) {
    udsp_velvet_read(&utility->vv, &utility->line, utility->wv, count);
  }

  else {
    memset(utility->wv, 0, count * sizeof(float));
  }

  for (uint32_t i = 0; i < count; i++) {
    const float l = io[2 * i];
    const float r = io[2 * i + 1];
    const float gain_m = udsp_smooth_next(&utility->gm);
    const float gain_s = udsp_smooth_next(&utility->gs);
    const float p = (gain_m + gain_s) * 0.5f;
    const float q = (gain_m - gain_s) * 0.5f;
    const float extra = gain_s > 1.0f ? gain_s - 1.0f : 0.0f;
    const float w = extra * (udsp_smooth_next(&utility->sd) * utility->wd[i] +
                             udsp_smooth_next(&utility->sv) * utility->wv[i]);
    const float level = udsp_smooth_next(&utility->lv);

    io[2 * i] = (p * l + q * r + w) * udsp_smooth_next(&utility->gl) * level *
                udsp_smooth_next(&utility->pl);
    io[2 * i + 1] = (q * l + p * r - w) * udsp_smooth_next(&utility->gr) *
                    level * udsp_smooth_next(&utility->pr);
  }
}

/* `count` frames, the stages in turn. The width as a matrix too -- left =
 * p l + q r, right = q l + p r, p and q the mid's and side's gains'
 * half sum and difference -- so its identity is exact */
static void ut_run(UT *utility, float *io, uint32_t count) {
  if (udsp_smooth_settled(&utility->a[0]) &&
      udsp_smooth_settled(&utility->a[1]) &&
      udsp_smooth_settled(&utility->a[2]) &&
      udsp_smooth_settled(&utility->a[3])) {
    /* settled: the held values, the same expressions -- vectors */
    const float a0 = utility->a[0].value;
    const float a1 = utility->a[1].value;
    const float a2 = utility->a[2].value;
    const float a3 = utility->a[3].value;

    for (uint32_t i = 0; i < count; i++) {
      const float l = io[2 * i];
      const float r = io[2 * i + 1];

      io[2 * i] = a0 * l + a1 * r;
      io[2 * i + 1] = a2 * l + a3 * r;
    }
  }

  else {
    for (uint32_t i = 0; i < count; i++) {
      const float l = io[2 * i];
      const float r = io[2 * i + 1];
      const float a0 = udsp_smooth_next(&utility->a[0]);
      const float a1 = udsp_smooth_next(&utility->a[1]);
      const float a2 = udsp_smooth_next(&utility->a[2]);
      const float a3 = udsp_smooth_next(&utility->a[3]);

      io[2 * i] = a0 * l + a1 * r;
      io[2 * i + 1] = a2 * l + a3 * r;
    }
  }

  if (ut_on(&utility->dc)) {
    memcpy(utility->dry, io, 2 * count * sizeof(float));
    udsp_eq_stereo(&utility->dc_cut, io, count);

    if (udsp_smooth_settled(&utility->dc)) {
      const float mid = utility->dc.value;
      for (uint32_t i = 0; i < 2 * count; i++) {
        io[i] = utility->dry[i] * (1.0f - mid) + io[i] * mid;
      }
    }

    else {
      for (uint32_t i = 0; i < count; i++) {
        const float mid = udsp_smooth_next(&utility->dc);
        io[2 * i] = utility->dry[2 * i] * (1.0f - mid) + io[2 * i] * mid;
        io[2 * i + 1] =
            utility->dry[2 * i + 1] * (1.0f - mid) + io[2 * i + 1] * mid;
      }
    }
  }

  if (ut_on(&utility->bass)) {
    /* the low band's mid on both sides, the high band kept: crossfaded
     * from the dry signal (b 0: the dry exactly) */
    memcpy(utility->dry, io, 2 * count * sizeof(float));
    float *const out[2] = {utility->low, io};
    udsp_xover_split(&utility->xo, utility->dry, out, count);
    const int glide = !udsp_smooth_settled(&utility->bass);
    const float held = utility->bass.value;

    for (uint32_t i = 0; i < count; i++) {
      const float b = glide ? udsp_smooth_next(&utility->bass) : held;
      const float mid = (utility->low[2 * i] + utility->low[2 * i + 1]) * 0.5f;
      const float dry = utility->dry[2 * i];
      const float dr = utility->dry[2 * i + 1];

      io[2 * i] = dry + b * (mid + io[2 * i] - dry);
      io[2 * i + 1] = dr + b * (mid + io[2 * i + 1] - dr);
    }
  }

  if (ut_on(&utility->sd) || ut_on(&utility->sv)) {
    ut_stereoize(utility, io, count);
    return;
  }

  if (udsp_smooth_settled(&utility->gm) && udsp_smooth_settled(&utility->gs) &&
      udsp_smooth_settled(&utility->lv) && udsp_smooth_settled(&utility->gl) &&
      udsp_smooth_settled(&utility->gr) && udsp_smooth_settled(&utility->pl) &&
      udsp_smooth_settled(&utility->pr)) {
    const float gain_m = utility->gm.value;
    const float gain_s = utility->gs.value;
    const float p = (gain_m + gain_s) * 0.5f;
    const float q = (gain_m - gain_s) * 0.5f;
    const float level = utility->lv.value;
    const float gain_l = utility->gl.value;
    const float gain_r = utility->gr.value;
    const float peak_l = utility->pl.value;
    const float peak_r = utility->pr.value;

    for (uint32_t i = 0; i < count; i++) {
      const float l = io[2 * i];
      const float r = io[2 * i + 1];

      io[2 * i] = (p * l + q * r) * gain_l * level * peak_l;
      io[2 * i + 1] = (q * l + p * r) * gain_r * level * peak_r;
    }

    return;
  }

  for (uint32_t i = 0; i < count; i++) {
    const float l = io[2 * i];
    const float r = io[2 * i + 1];
    const float gain_m = udsp_smooth_next(&utility->gm);
    const float gain_s = udsp_smooth_next(&utility->gs);
    const float p = (gain_m + gain_s) * 0.5f;
    const float q = (gain_m - gain_s) * 0.5f;
    /* the level after the gain: at 1 the same bits as without it */
    const float level = udsp_smooth_next(&utility->lv);

    io[2 * i] = (p * l + q * r) * udsp_smooth_next(&utility->gl) * level *
                udsp_smooth_next(&utility->pl);
    io[2 * i + 1] = (q * l + p * r) * udsp_smooth_next(&utility->gr) * level *
                    udsp_smooth_next(&utility->pr);
  }
}

static void ut_render(void *state, float *io, uint32_t frames) {
  UT *utility = state;
  float *const from = io;
  const uint32_t all = frames;

  if (utility->watched) {
    daw_fx_levels_peak(&utility->m, DAW_FX_IN_L, io, frames);
  }

  while (frames) {
    /* the bass mono's frequency retuned a control period at a time, from
     * the instance's start: the same bits at any block size */
    const int gliding = !udsp_smooth_settled(&utility->oct);
    if (gliding && utility->pos == 0) {
      udsp_smooth_skip(&utility->oct, DAW_FX_STEP);
      ut_tune(utility);
    }

    const uint32_t idx = gliding ? daw_fx_chunk(utility->pos, frames) : frames;
    if (!ut_identity(utility)) {
      ut_run(utility, io, idx);
    }

    io += 2 * idx;
    frames -= idx;
    utility->pos = (utility->pos + idx) % DAW_FX_STEP;
  }

  if (utility->watched) {
    daw_fx_levels_peak(&utility->m, DAW_FX_OUT_L, from, all);
  }
}

static const DAW_SPLIT UT_SPLIT = {ut_set, NULL, ut_render, NULL};

static void ut_process(void *state, const DAW_PROCESS *proc) {
  UT *utility = state;
  utility->live = 1;
  utility->watched = daw_fx_levels_on(&utility->m, proc->frames);
  daw_process_split(state, proc, &UT_SPLIT);

  if (utility->watched) {
    daw_fx_levels_publish(&utility->m);
  }
}

DAW_FX_LEVELS *daw_utility_levels(const void *state) {
  return &((UT *)(uintptr_t)state)->m; /* (the UI side writes its watch) */
}

static void ut_idle(void *state, uint32_t frames) {
  UT *utility = state;
  utility->pos = (uint32_t)((utility->pos + frames) % DAW_FX_STEP);
}

static const uint32_t UT_HANDLES[] = {UT_GAIN, UT_BALANCE};
static const DAW_PICTURE UT_PICTURES[] = {
    {G_OUTPUT, DAW_PICTURE_LEVELS, 0, 1, UT_HANDLES, N(UT_HANDLES), 0, 0}};

const DAW_DEVICE_TYPE daw_utility_type = {
    .id = "daw.utility",
    .name = "Gain Tool",
    .role = DAW_ROLE_EFFECT,
    .n_params = UT_PARAMS,
    .params = UT_INFO,
    .size = ut_size,
    .init = ut_init,
    .set_param = ut_set,
    .process = ut_process,
    .idle = ut_idle,
    .groups = UT_GROUPS,
    .n_groups = N(UT_GROUPS),
    .pictures = UT_PICTURES,
    .n_pictures = N(UT_PICTURES),
};
