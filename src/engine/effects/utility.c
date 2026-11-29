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

static size_t ut_size(const DAW_SETUP *s) {
  return sizeof(UT) + (size_t)ut_line(s->rate) * sizeof(float);
}

static float ut_oct(float hz) { return udsp_log2f(hz * 0.001f); }

static void ut_tune(UT *u) {
  const float hz = 1000.0f * (float)udsp_exp2(u->oct.value);
  udsp_xover_set(&u->xo, 2, &hz, u->rate);
}

/* the pan's gains at x (-1..1): LFOTool's law, measured (notes/vst-replace.md
 * step 2) -- a parabola through the equal-power law's
 * 0, 1 and sqrt 2 at the far end, the centre and the near one: unity at
 * the centre exactly, +3 dB the side panned to */
static void ut_pan(float x, float *gl, float *gr) {
  const float a = 0.70710678f, b = 0.29289322f; /* 1 / sqrt 2, 1 - it */
  x = x < -1.0f ? -1.0f : (x > 1.0f ? 1.0f : x);
  *gl = 1.0f - a * x - b * x * x;
  *gr = 1.0f + a * x - b * x * x;
}

/* to x unless it's on its way there already (a glide restarted for
 * nothing would keep the fast path off) */
static void ut_glide(UDSP_SMOOTH *s, float x, int live) {
  if (s->target != x || (!live && s->value != x)) {
    daw_fx_glide(s, x, live);
  }
}

/* a crossfade switched on from nothing: its filter starts afresh, not on
 * what it held when it was last on (1: reset it) */
static int ut_switch(UDSP_SMOOTH *s, float x, int live) {
  const int fresh = x > 0.0f && udsp_smooth_settled(s) && s->value == 0.0f;
  ut_glide(s, x, live);
  return fresh;
}

static int ut_on(const UDSP_SMOOTH *s) {
  return !(udsp_smooth_settled(s) && s->value == 0.0f);
}

void daw_utility_stz_taps(float ms, uint32_t rate, UDSP_VELVET *delay,
                          UDSP_VELVET *diffuse) {
  const float frames = ms * (float)rate / 1000.0f;
  delay->n = 1;
  delay->at[0] = (uint32_t)(frames + 0.5f);
  delay->g[0] = 1.0f;
  const uint32_t n = 2 + 2 * (uint32_t)((ms - 1.0f) / 0.95f + 0.5f);
  UDSP_VELVET_SEG seg[4];
  for (int k = 0; k < 4; k++) {
    const uint32_t from = (uint32_t)(STZ_EDGE[k] * frames);
    const uint32_t to = (uint32_t)(STZ_EDGE[k + 1] * frames);
    seg[k] = (UDSP_VELVET_SEG){from, to > from ? to : from + 1,
                               k % 2 ? n / 4 : (n + 3) / 4, STZ_GAIN[k]};
  }
  udsp_velvet_make(diffuse, seg, 4, STZ_SEED);
}

/* stereoize's taps for its time: the delay's one, the diffuser's drawn */
static void ut_taps(UT *u) {
  daw_utility_stz_taps(u->stz_ms, u->rate, &u->vd, &u->vv);
}

/* every stage's targets from the parameters */
static void ut_targets(UT *u) {
  static const float CH[4][4] = {
      [UT_LEFT] = {1, 0, 1, 0},
      [UT_STEREO] = {1, 0, 0, 1},
      [UT_RIGHT] = {0, 1, 0, 1},
      [UT_SWAP] = {0, 1, 1, 0},
  };
  const int ch = (int)u->v[UT_CHANNEL];
  const float pl = u->v[UT_PHASE_L] >= 0.5f ? -1.0f : 1.0f;
  const float pr = u->v[UT_PHASE_R] >= 0.5f ? -1.0f : 1.0f;
  const float a[4] = {CH[ch][0] * pl, CH[ch][1] * pl, CH[ch][2] * pr,
                      CH[ch][3] * pr};
  for (int k = 0; k < 4; k++) {
    ut_glide(&u->a[k], a[k], u->live);
  }
  if (ut_switch(&u->dc, u->v[UT_DC] >= 0.5f ? 1.0f : 0.0f, u->live)) {
    udsp_eq_reset(&u->dc_cut);
  }
  if (ut_switch(&u->bass, u->v[UT_BASS_MONO] >= 0.5f ? 1.0f : 0.0f, u->live)) {
    udsp_xover_reset(&u->xo);
  }
  ut_glide(&u->oct, ut_oct(u->v[UT_BASS_FREQ]), u->live);
  float gm = 1.0f, gs = u->v[UT_WIDTH] * 0.01f;
  if (u->v[UT_WIDTH_MODE] >= 0.5f) {
    const float x = u->v[UT_MID_SIDE] * 0.01f;
    gm = x > 0.0f ? 1.0f - x : 1.0f;
    gs = x < 0.0f ? 1.0f + x : 1.0f;
  }
  if (u->v[UT_MONO] >= 0.5f) {
    gs = 0.0f;
  }
  ut_glide(&u->gm, gm, u->live);
  ut_glide(&u->gs, gs, u->live);
  float bl, br;
  udsp_pan_gains(u->v[UT_BALANCE], UDSP_PAN_BALANCE, &bl, &br);
  const float g = u->v[UT_MUTE] >= 0.5f || u->v[UT_GAIN] <= DAW_UTILITY_FLOOR_DB
                      ? 0.0f
                      : daw_fx_db(u->v[UT_GAIN]);
  ut_glide(&u->gl, g * bl, u->live);
  ut_glide(&u->gr, g * br, u->live);
  ut_glide(&u->lv, u->v[UT_LEVEL] * 0.01f, u->live);
  float ql, qr;
  ut_pan(u->v[UT_PAN] * 0.01f, &ql, &qr);
  ut_glide(&u->pl, ql, u->live);
  ut_glide(&u->pr, qr, u->live);
  /* the mid's line cleared where stereoize comes on from off */
  const int was = ut_on(&u->sd) || ut_on(&u->sv);
  const int mode = (int)u->v[UT_STEREOIZE];
  const int d = ut_switch(&u->sd, mode == UT_STZ_DELAY ? 1.0f : 0.0f, u->live);
  const int v =
      ut_switch(&u->sv, mode == UT_STZ_DIFFUSE ? 1.0f : 0.0f, u->live);
  if ((d || v) && !was) {
    udsp_line_clear(&u->line);
  }
  if (u->v[UT_STZ_TIME] != u->stz_ms) {
    u->stz_ms = u->v[UT_STZ_TIME];
    ut_taps(u);
  }
}

static void ut_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  UT *u = st;
  const uint32_t f = daw_fx_smooth_frames(s->rate);
  u->rate = s->rate;
  UDSP_SMOOTH *all[] = {&u->a[0], &u->a[1], &u->a[2], &u->a[3], &u->dc,
                        &u->bass, &u->oct,  &u->gm,   &u->gs,   &u->gl,
                        &u->gr,   &u->sd,   &u->sv};
  for (uint32_t k = 0; k < N(all); k++) {
    udsp_smooth_init(all[k], 0.0f, f);
  }
  udsp_smooth_init(&u->lv, 0.0f, DAW_MOD_CR);
  udsp_smooth_init(&u->pl, 0.0f, DAW_MOD_CR);
  udsp_smooth_init(&u->pr, 0.0f, DAW_MOD_CR);
  for (uint32_t i = 0; i < UT_PARAMS; i++) {
    u->v[i] = UT_INFO[i].def;
  }
  udsp_eq_reset(&u->dc_cut);
  udsp_eq_set(&u->dc_cut, UDSP_EQ_LOW_CUT_12, 10.0f, 0.7071f, 0.0f, s->rate);
  udsp_xover_reset(&u->xo);
  udsp_line_init(&u->line, u->mem, ut_line(s->rate));
  ut_targets(u);
  ut_tune(u);
}

static void ut_set(void *st, uint32_t i, float x) {
  UT *u = st;
  if (i >= UT_PARAMS) {
    return;
  }
  u->v[i] = x;
  ut_targets(u);
  if (!u->live) {
    ut_tune(u);
  }
}

static int ut_settled(const UT *u) {
  return udsp_smooth_settled(&u->a[0]) && udsp_smooth_settled(&u->a[1]) &&
         udsp_smooth_settled(&u->a[2]) && udsp_smooth_settled(&u->a[3]) &&
         udsp_smooth_settled(&u->dc) && udsp_smooth_settled(&u->bass) &&
         udsp_smooth_settled(&u->oct) && udsp_smooth_settled(&u->gm) &&
         udsp_smooth_settled(&u->gs) && udsp_smooth_settled(&u->gl) &&
         udsp_smooth_settled(&u->gr) && udsp_smooth_settled(&u->lv) &&
         udsp_smooth_settled(&u->pl) && udsp_smooth_settled(&u->pr) &&
         udsp_smooth_settled(&u->sd) && udsp_smooth_settled(&u->sv);
}

/* settled where nothing changes the signal: each stage's identity is
 * exact (l * 1 + r * 0), so skipping it leaves the same bits */
static int ut_identity(const UT *u) {
  return ut_settled(u) && u->a[0].value == 1.0f && u->a[1].value == 0.0f &&
         u->a[2].value == 0.0f && u->a[3].value == 1.0f &&
         u->dc.value == 0.0f && u->bass.value == 0.0f && u->gm.value == 1.0f &&
         u->gs.value == 1.0f && u->gl.value == 1.0f && u->gr.value == 1.0f &&
         u->lv.value == 1.0f && u->pl.value == 1.0f && u->pr.value == 1.0f &&
         u->sd.value == 0.0f && u->sv.value == 0.0f;
}

/* the width's stage with stereoize: the mid through the delay and the
 * diffuser, added to the side as much as the width is past 100 % */
static void ut_stereoize(UT *u, float *io, uint32_t k) {
  for (uint32_t i = 0; i < k; i++) {
    u->mid[i] = (io[2 * i] + io[2 * i + 1]) * 0.5f;
  }
  udsp_line_write(&u->line, u->mid, k);
  if (ut_on(&u->sd)) {
    udsp_velvet_read(&u->vd, &u->line, u->wd, k);
  } else {
    memset(u->wd, 0, k * sizeof(float));
  }
  if (ut_on(&u->sv)) {
    udsp_velvet_read(&u->vv, &u->line, u->wv, k);
  } else {
    memset(u->wv, 0, k * sizeof(float));
  }
  for (uint32_t i = 0; i < k; i++) {
    const float l = io[2 * i], r = io[2 * i + 1];
    const float gm = udsp_smooth_next(&u->gm), gs = udsp_smooth_next(&u->gs);
    const float p = (gm + gs) * 0.5f, q = (gm - gs) * 0.5f;
    const float e = gs > 1.0f ? gs - 1.0f : 0.0f;
    const float w = e * (udsp_smooth_next(&u->sd) * u->wd[i] +
                         udsp_smooth_next(&u->sv) * u->wv[i]);
    const float lv = udsp_smooth_next(&u->lv);
    io[2 * i] = (p * l + q * r + w) * udsp_smooth_next(&u->gl) * lv *
                udsp_smooth_next(&u->pl);
    io[2 * i + 1] = (q * l + p * r - w) * udsp_smooth_next(&u->gr) * lv *
                    udsp_smooth_next(&u->pr);
  }
}

/* k frames, the stages in turn. The width as a matrix too -- left =
 * p l + q r, right = q l + p r, p and q the mid's and side's gains'
 * half sum and difference -- so its identity is exact */
static void ut_run(UT *u, float *io, uint32_t k) {
  if (udsp_smooth_settled(&u->a[0]) && udsp_smooth_settled(&u->a[1]) &&
      udsp_smooth_settled(&u->a[2]) && udsp_smooth_settled(&u->a[3])) {
    /* settled: the held values, the same expressions -- vectors */
    const float a0 = u->a[0].value, a1 = u->a[1].value, a2 = u->a[2].value,
                a3 = u->a[3].value;
    for (uint32_t i = 0; i < k; i++) {
      const float l = io[2 * i], r = io[2 * i + 1];
      io[2 * i] = a0 * l + a1 * r;
      io[2 * i + 1] = a2 * l + a3 * r;
    }
  } else {
    for (uint32_t i = 0; i < k; i++) {
      const float l = io[2 * i], r = io[2 * i + 1];
      const float a0 = udsp_smooth_next(&u->a[0]),
                  a1 = udsp_smooth_next(&u->a[1]),
                  a2 = udsp_smooth_next(&u->a[2]),
                  a3 = udsp_smooth_next(&u->a[3]);
      io[2 * i] = a0 * l + a1 * r;
      io[2 * i + 1] = a2 * l + a3 * r;
    }
  }
  if (ut_on(&u->dc)) {
    memcpy(u->dry, io, 2 * k * sizeof(float));
    udsp_eq_stereo(&u->dc_cut, io, k);
    if (udsp_smooth_settled(&u->dc)) {
      const float m = u->dc.value;
      for (uint32_t i = 0; i < 2 * k; i++) {
        io[i] = u->dry[i] * (1.0f - m) + io[i] * m;
      }
    } else {
      for (uint32_t i = 0; i < k; i++) {
        const float m = udsp_smooth_next(&u->dc);
        io[2 * i] = u->dry[2 * i] * (1.0f - m) + io[2 * i] * m;
        io[2 * i + 1] = u->dry[2 * i + 1] * (1.0f - m) + io[2 * i + 1] * m;
      }
    }
  }
  if (ut_on(&u->bass)) {
    /* the low band's mid on both sides, the high band kept: crossfaded
     * from the dry signal (b 0: the dry exactly) */
    memcpy(u->dry, io, 2 * k * sizeof(float));
    float *const out[2] = {u->low, io};
    udsp_xover_split(&u->xo, u->dry, out, k);
    const int glide = !udsp_smooth_settled(&u->bass);
    const float held = u->bass.value;
    for (uint32_t i = 0; i < k; i++) {
      const float b = glide ? udsp_smooth_next(&u->bass) : held;
      const float m = (u->low[2 * i] + u->low[2 * i + 1]) * 0.5f;
      const float dl = u->dry[2 * i], dr = u->dry[2 * i + 1];
      io[2 * i] = dl + b * (m + io[2 * i] - dl);
      io[2 * i + 1] = dr + b * (m + io[2 * i + 1] - dr);
    }
  }
  if (ut_on(&u->sd) || ut_on(&u->sv)) {
    ut_stereoize(u, io, k);
    return;
  }
  if (udsp_smooth_settled(&u->gm) && udsp_smooth_settled(&u->gs) &&
      udsp_smooth_settled(&u->lv) && udsp_smooth_settled(&u->gl) &&
      udsp_smooth_settled(&u->gr) && udsp_smooth_settled(&u->pl) &&
      udsp_smooth_settled(&u->pr)) {
    const float gm = u->gm.value, gs = u->gs.value;
    const float p = (gm + gs) * 0.5f, q = (gm - gs) * 0.5f;
    const float lv = u->lv.value, gl = u->gl.value, gr = u->gr.value,
                pl = u->pl.value, pr = u->pr.value;
    for (uint32_t i = 0; i < k; i++) {
      const float l = io[2 * i], r = io[2 * i + 1];
      io[2 * i] = (p * l + q * r) * gl * lv * pl;
      io[2 * i + 1] = (q * l + p * r) * gr * lv * pr;
    }
    return;
  }
  for (uint32_t i = 0; i < k; i++) {
    const float l = io[2 * i], r = io[2 * i + 1];
    const float gm = udsp_smooth_next(&u->gm), gs = udsp_smooth_next(&u->gs);
    const float p = (gm + gs) * 0.5f, q = (gm - gs) * 0.5f;
    /* the level after the gain: at 1 the same bits as without it */
    const float lv = udsp_smooth_next(&u->lv);
    io[2 * i] = (p * l + q * r) * udsp_smooth_next(&u->gl) * lv *
                udsp_smooth_next(&u->pl);
    io[2 * i + 1] = (q * l + p * r) * udsp_smooth_next(&u->gr) * lv *
                    udsp_smooth_next(&u->pr);
  }
}

static void ut_render(void *st, float *io, uint32_t frames) {
  UT *u = st;
  float *const from = io;
  const uint32_t all = frames;
  if (u->watched) {
    daw_fx_levels_peak(&u->m, DAW_FX_IN_L, io, frames);
  }
  while (frames) {
    /* the bass mono's frequency retuned a control period at a time, from
     * the instance's start: the same bits at any block size */
    const int gliding = !udsp_smooth_settled(&u->oct);
    if (gliding && u->pos == 0) {
      udsp_smooth_skip(&u->oct, DAW_FX_STEP);
      ut_tune(u);
    }
    const uint32_t k = gliding ? daw_fx_chunk(u->pos, frames) : frames;
    if (!ut_identity(u)) {
      ut_run(u, io, k);
    }
    io += 2 * k;
    frames -= k;
    u->pos = (u->pos + k) % DAW_FX_STEP;
  }
  if (u->watched) {
    daw_fx_levels_peak(&u->m, DAW_FX_OUT_L, from, all);
  }
}

static const DAW_SPLIT UT_SPLIT = {ut_set, NULL, ut_render, NULL};

static void ut_process(void *st, const DAW_PROCESS *p) {
  UT *u = st;
  u->live = 1;
  u->watched = daw_fx_levels_on(&u->m, p->frames);
  daw_process_split(st, p, &UT_SPLIT);
  if (u->watched) {
    daw_fx_levels_publish(&u->m);
  }
}

DAW_FX_LEVELS *daw_utility_levels(const void *st) {
  return &((UT *)(uintptr_t)st)->m; /* (the UI side writes its watch) */
}

static void ut_idle(void *st, uint32_t frames) {
  UT *u = st;
  u->pos = (uint32_t)((u->pos + frames) % DAW_FX_STEP);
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
