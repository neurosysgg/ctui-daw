#include "dynamics.h"

#include <string.h>

#include "fx/dyn.h"
#include "fx/eq.h"

#include "fx.h"
#include "maximizer.h"
#include "updown.h"
#include "vintagecomp.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST
#define TOGGLE DAW_SCALE_TOGGLE

static const DAW_BUS_INFO KEYED_INPUTS[] = {
    {"Main", DAW_BUS_MAIN, 2, DAW_BUS_DEFAULT_ACTIVE},
    {"Sidechain", DAW_BUS_AUX, 2, 0},
};

static const char *const AHEAD[] = {"0 ms", "1 ms", "10 ms"};
static const float AHEAD_MS[] = {0.0f, 1.0f, 10.0f};
static const char *const SC_FILTERS[] = {"off", "high pass", "low pass"};

/* the longest lookahead: 10 ms at 192 kHz */
#define AHEAD_MAX 1920

/* --- the key: what a compressor or a gate listens to --------------------
 * The input, or the sidechain when it's routed; through the key's gain
 * and filter. The input itself is delayed by the lookahead, so the
 * detector hears what's coming before it arrives. */

typedef struct {
  uint32_t rate;
  int filter, listen;
  float gain; /* linear */
  float freq;
  UDSP_EQ_BAND f;
  uint32_t ahead, w; /* frames; the ring's write position */
  float ring[2 * AHEAD_MAX];
  /* this process's buffers: render's chunks are offsets into them */
  const float *io_base, *aux_base;
  float key[2 * DAW_MAX_BLOCK], gain_out[DAW_MAX_BLOCK];
  float reduction; /* dB, the last frame's */
  float last;      /* its gain, linear */
  DAW_FX_METER m;  /* the key's peak, the gain: the panel's */
} KEY;

static void key_init(KEY *k, uint32_t rate) {
  k->rate = rate;
  k->gain = 1.0f;
  k->freq = 100.0f;
  k->last = 1.0f;
  udsp_eq_reset(&k->f);
  daw_fx_meter_init(&k->m);
}

static void key_tune(KEY *k) {
  udsp_eq_set(&k->f, k->filter == 1 ? UDSP_EQ_LOW_CUT_12 : UDSP_EQ_HIGH_CUT_12,
              k->freq, 0.7071f, 0.0f, k->rate);
}

static void key_ahead(KEY *k, int choice) {
  uint32_t n = (uint32_t)(AHEAD_MS[choice] * (float)k->rate / 1000.0f);
  n = n > AHEAD_MAX ? AHEAD_MAX : n;
  if (n != k->ahead) {
    /* a latency change: the delayed audio starts over */
    k->ahead = n;
    k->w = 0;
    memset(k->ring, 0, sizeof(k->ring));
  }
}

/* the sidechain parameters, given as offsets from the first (filter,
 * freq, gain, listen) */
static void key_set(KEY *k, uint32_t which, float x) {
  switch (which) {
  case 0:
    k->filter = (int)x;
    if (k->filter) {
      udsp_eq_reset(&k->f);
    }
    key_tune(k);
    break;
  case 1:
    k->freq = x;
    key_tune(k);
    break;
  case 2:
    k->gain = daw_fx_db(x);
    break;
  default:
    k->listen = x >= 0.5f;
    break;
  }
}

static void key_begin(KEY *k, const DAW_PROCESS *p) {
  const DAW_BUS *aux = daw_process_input(p, DAW_SIDECHAIN_BUS);
  k->io_base = p->io;
  k->aux_base = aux ? aux->data : NULL;
}

/* io's chunk's key into k->key */
static void key_fetch(KEY *k, const float *io, uint32_t frames) {
  const float *src = io;
  if (k->aux_base) {
    src = k->aux_base + (io - k->io_base);
  }
  for (uint32_t i = 0; i < 2 * frames; i++) {
    k->key[i] = src[i] * k->gain;
  }
  if (k->filter) {
    udsp_eq_stereo(&k->f, k->key, frames);
  }
  daw_fx_meter_peak(&k->m, k->key, frames);
}

/* io delayed by the lookahead, in place */
static void key_delay(KEY *k, float *io, uint32_t frames) {
  if (!k->ahead) {
    return;
  }
  for (uint32_t i = 0; i < frames; i++) {
    uint32_t r = (k->w + AHEAD_MAX - k->ahead) % AHEAD_MAX;
    const float l = io[2 * i], rr = io[2 * i + 1];
    io[2 * i] = k->ring[2 * r];
    io[2 * i + 1] = k->ring[2 * r + 1];
    k->ring[2 * k->w] = l;
    k->ring[2 * k->w + 1] = rr;
    k->w = (k->w + 1) % AHEAD_MAX;
  }
}

/* --- daw.compressor ---------------------------------------------------- */

enum { G_COMP, G_OUT, G_SC };
static const char *const COMP_GROUPS[] = {"Compressor", "Out", "Sidechain"};
static const char *const DETECTORS[] = {"peak", "rms"};

static const DAW_PARAM_INFO COMP_INFO[COMP_PARAMS] = {
    {1, "threshold", "dB", -60, 0, -18, LIN, NULL, A, G_COMP, "thresh"},
    {2, "ratio", "", 1, 100, 4, LOG, NULL, A, G_COMP, NULL},
    {3, "attack", "ms", 0.01f, 300, 5, LOG, NULL, A, G_COMP, NULL},
    {4, "release", "ms", 1, 3000, 100, LOG, NULL, A, G_COMP, NULL},
    {5, "knee", "dB", 0, 18, 6, LIN, NULL, A, G_COMP, NULL},
    {6, "detector", "", 0, 1, 0, LIST, DETECTORS, A, G_COMP, "detect"},
    {7, "makeup", "dB", -24, 24, 0, LIN, NULL, A, G_OUT, NULL},
    {8, "mix", "%", 0, 100, 100, LIN, NULL, A, G_OUT, NULL},
    {9, "lookahead", "", 0, 2, 0, LIST, AHEAD, 0, G_OUT, "ahead"},
    {10, "sc filter", "", 0, 2, 0, LIST, SC_FILTERS, A, G_SC, "filter"},
    {11, "sc freq", "Hz", 20, 18000, 100, LOG, NULL, A, G_SC, "freq"},
    {12, "sc gain", "dB", -24, 24, 0, LIN, NULL, A, G_SC, "gain"},
    {13, "sc listen", "", 0, 1, 0, TOGGLE, NULL, A, G_SC, "listen"},
};

typedef struct {
  KEY k;
  int live;
  float p[COMP_PARAMS];
  UDSP_COMP c;
  UDSP_SMOOTH makeup, mix; /* a gain, a fraction */
} COMP;

static size_t comp_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(COMP);
}

static void comp_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  COMP *c = st;
  key_init(&c->k, s->rate);
  udsp_comp_reset(&c->c);
  udsp_smooth_init(&c->makeup, 1.0f, daw_fx_smooth_frames(s->rate));
  udsp_smooth_init(&c->mix, 1.0f, daw_fx_smooth_frames(s->rate));
}

static void comp_tune(UDSP_COMP *c, const float *p, uint32_t rate) {
  /* the ratio's top is infinity: a limiter's slope */
  const float ratio = p[COMP_RATIO] >= 100.0f ? 1e9f : p[COMP_RATIO];
  udsp_comp_set(c, p[COMP_THRESHOLD], ratio, p[COMP_KNEE], p[COMP_ATTACK],
                p[COMP_RELEASE], p[COMP_DETECTOR] >= 0.5f, rate);
}

static void comp_set(void *st, uint32_t i, float x) {
  COMP *c = st;
  c->p[i] = x;
  if (i >= COMP_SC_FILTER) {
    key_set(&c->k, i - COMP_SC_FILTER, x);
  } else if (i == COMP_MAKEUP) {
    daw_fx_glide(&c->makeup, daw_fx_db(x), c->live);
  } else if (i == COMP_MIX) {
    daw_fx_glide(&c->mix, x * 0.01f, c->live);
  } else if (i == COMP_LOOKAHEAD) {
    key_ahead(&c->k, (int)x);
  } else {
    comp_tune(&c->c, c->p, c->k.rate);
  }
}

static void comp_render(void *st, float *io, uint32_t frames) {
  COMP *c = st;
  KEY *k = &c->k;
  key_fetch(k, io, frames);
  udsp_comp_gain(&c->c, k->key, k->gain_out, frames);
  key_delay(k, io, frames);
  if (k->listen) {
    memcpy(io, k->key, frames * 2 * sizeof(float));
  } else {
    for (uint32_t i = 0; i < frames; i++) {
      const float m = udsp_smooth_next(&c->mix);
      const float g = k->gain_out[i] * udsp_smooth_next(&c->makeup);
      const float y = (1.0f - m) + m * g;
      io[2 * i] *= y;
      io[2 * i + 1] *= y;
    }
  }
  if (frames) {
    k->last = k->gain_out[frames - 1];
    k->reduction = udsp_db_from_gain(k->last);
  }
}

static const DAW_SPLIT COMP_SPLIT = {comp_set, NULL, comp_render, NULL};

static void comp_process(void *st, const DAW_PROCESS *p) {
  COMP *c = st;
  c->live = 1;
  key_begin(&c->k, p);
  daw_process_split(st, p, &COMP_SPLIT);
  daw_fx_meter_publish(&c->k.m, c->k.last);
}

static uint32_t comp_latency(const void *st) {
  return ((const COMP *)st)->k.ahead;
}

static const uint32_t COMP_HANDLES[] = {COMP_THRESHOLD};
static const DAW_PICTURE COMP_PICTURES[] = {
    {G_COMP, DAW_PICTURE_TRANSFER, 0, 1, COMP_HANDLES, N(COMP_HANDLES), 0, 0}};

const DAW_DEVICE_TYPE daw_compressor_type = {
    .id = "daw.compressor",
    .name = "Compressor",
    .role = DAW_ROLE_EFFECT,
    .n_params = COMP_PARAMS,
    .params = COMP_INFO,
    .size = comp_size,
    .init = comp_init,
    .set_param = comp_set,
    .process = comp_process,
    .latency = comp_latency,
    .groups = COMP_GROUPS,
    .n_groups = N(COMP_GROUPS),
    .pictures = COMP_PICTURES,
    .n_pictures = N(COMP_PICTURES),
    .inputs = KEYED_INPUTS,
    .n_inputs = N(KEYED_INPUTS),
};

/* --- daw.gate ----------------------------------------------------------- */

enum { G_GATE, G_GATE_SC };
static const char *const GATE_GROUPS[] = {"Gate", "Sidechain"};

static const DAW_PARAM_INFO GATE_INFO[GATE_PARAMS] = {
    {1, "threshold", "dB", -80, 0, -40, LIN, NULL, A, G_GATE, "thresh"},
    {2, "return", "dB", 0, 24, 3, LIN, NULL, A, G_GATE, NULL},
    {3, "attack", "ms", 0.02f, 150, 0.1f, LOG, NULL, A, G_GATE, NULL},
    {4, "hold", "ms", 0, 500, 10, LIN, NULL, A, G_GATE, NULL},
    {5, "release", "ms", 1, 3000, 100, LOG, NULL, A, G_GATE, NULL},
    {6, "floor", "dB", -100, 0, -100, LIN, NULL, A, G_GATE, NULL},
    {7, "lookahead", "", 0, 2, 0, LIST, AHEAD, 0, G_GATE, "ahead"},
    {8, "sc filter", "", 0, 2, 0, LIST, SC_FILTERS, A, G_GATE_SC, "filter"},
    {9, "sc freq", "Hz", 20, 18000, 100, LOG, NULL, A, G_GATE_SC, "freq"},
    {10, "sc gain", "dB", -24, 24, 0, LIN, NULL, A, G_GATE_SC, "gain"},
    {11, "sc listen", "", 0, 1, 0, TOGGLE, NULL, A, G_GATE_SC, "listen"},
};

typedef struct {
  KEY k;
  int live;
  float p[GATE_PARAMS];
  UDSP_GATE g;
} GATE;

static size_t gate_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(GATE);
}

static void gate_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  GATE *g = st;
  key_init(&g->k, s->rate);
}

static void gate_set(void *st, uint32_t i, float x) {
  GATE *g = st;
  g->p[i] = x;
  if (i >= GATE_SC_FILTER) {
    key_set(&g->k, i - GATE_SC_FILTER, x);
  } else if (i == GATE_LOOKAHEAD) {
    key_ahead(&g->k, (int)x);
  } else {
    udsp_gate_set(&g->g, g->p[GATE_THRESHOLD], g->p[GATE_RETURN],
                  g->p[GATE_FLOOR], g->p[GATE_ATTACK], g->p[GATE_HOLD],
                  g->p[GATE_RELEASE], g->k.rate);
    /* before it plays: shut, at the floor it has so far */
    if (!g->live) {
      udsp_gate_reset(&g->g);
    }
  }
}

static void gate_render(void *st, float *io, uint32_t frames) {
  GATE *g = st;
  KEY *k = &g->k;
  key_fetch(k, io, frames);
  udsp_gate_gain(&g->g, k->key, k->gain_out, frames);
  key_delay(k, io, frames);
  if (k->listen) {
    memcpy(io, k->key, frames * 2 * sizeof(float));
  } else {
    for (uint32_t i = 0; i < frames; i++) {
      io[2 * i] *= k->gain_out[i];
      io[2 * i + 1] *= k->gain_out[i];
    }
  }
  if (frames) {
    k->last = k->gain_out[frames - 1];
    k->reduction = g->g.db;
  }
}

static const DAW_SPLIT GATE_SPLIT = {gate_set, NULL, gate_render, NULL};

static void gate_process(void *st, const DAW_PROCESS *p) {
  GATE *g = st;
  g->live = 1;
  key_begin(&g->k, p);
  daw_process_split(st, p, &GATE_SPLIT);
  daw_fx_meter_publish(&g->k.m, g->k.last);
}

static uint32_t gate_latency(const void *st) {
  return ((const GATE *)st)->k.ahead;
}

static const uint32_t GATE_HANDLES[] = {GATE_THRESHOLD};
static const DAW_PICTURE GATE_PICTURES[] = {
    {G_GATE, DAW_PICTURE_TRANSFER, 0, 1, GATE_HANDLES, N(GATE_HANDLES), 0, 0}};

const DAW_DEVICE_TYPE daw_gate_type = {
    .id = "daw.gate",
    .name = "Gate",
    .role = DAW_ROLE_EFFECT,
    .n_params = GATE_PARAMS,
    .params = GATE_INFO,
    .size = gate_size,
    .init = gate_init,
    .set_param = gate_set,
    .process = gate_process,
    .latency = gate_latency,
    .groups = GATE_GROUPS,
    .n_groups = N(GATE_GROUPS),
    .pictures = GATE_PICTURES,
    .n_pictures = N(GATE_PICTURES),
    .inputs = KEYED_INPUTS,
    .n_inputs = N(KEYED_INPUTS),
};

/* --- daw.limiter -------------------------------------------------------- */

static const char *const LIM_AHEAD[] = {"1.5 ms", "3 ms", "6 ms", "2 ms"};
static const float LIM_AHEAD_MS[] = {1.5f, 3.0f, 6.0f, 2.0f};
/* the release: gain -- the gain back toward unity (ours); level --
 * Kilohearts' Limiter's (measured, notes/vst-replace.md "The
 * Kilohearts leftovers"): the level over the ceiling let go toward the
 * input's, its distance halved each release (c-µdsp's UDSP_LIMITER_LEVEL;
 * a frame less late) */
static const char *const LIM_LAWS[] = {"gain", "level"};
/* 6 ms at 192 kHz */
#define LIM_CAP 1152

static const char *const LIM_GROUPS[] = {"Limiter"};

static const DAW_PARAM_INFO LIM_INFO[LIM_PARAMS] = {
    {1, "gain", "dB", 0, 24, 0, LIN, NULL, A, 0, NULL},
    {2, "ceiling", "dB", -24, 0, -0.3f, LIN, NULL, A, 0, NULL},
    {3, "release", "ms", 1, 1000, 50, LOG, NULL, A, 0, NULL},
    {4, "lookahead", "", 0, 3, 1, LIST, LIM_AHEAD, 0, 0, "ahead"},
    {5, "release law", "", 0, 1, 0, LIST, LIM_LAWS, 0, 0, "law"},
};

typedef struct {
  uint32_t rate;
  int live;
  float p[LIM_PARAMS];
  UDSP_SMOOTH gain;
  UDSP_LIMITER l;
  float mem[UDSP_LIMITER_FLOATS(LIM_CAP)];
  DAW_FX_METER m; /* the input's peak, the gain: the panel's */
} LIM;

static size_t lim_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(LIM);
}

static void lim_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  LIM *l = st;
  l->rate = s->rate;
  udsp_smooth_init(&l->gain, 1.0f, daw_fx_smooth_frames(s->rate));
  udsp_limiter_init(&l->l, l->mem, LIM_CAP);
  daw_fx_meter_init(&l->m);
}

static void lim_set(void *st, uint32_t i, float x) {
  LIM *l = st;
  l->p[i] = x;
  if (i == LIM_GAIN) {
    daw_fx_glide(&l->gain, daw_fx_db(x), l->live);
    return;
  }
  uint32_t ahead = (uint32_t)(LIM_AHEAD_MS[(int)l->p[LIM_LOOKAHEAD]] *
                              (float)l->rate / 1000.0f);
  udsp_limiter_set_law(&l->l, l->p[LIM_LAW] >= 0.5f ? UDSP_LIMITER_LEVEL
                                                    : UDSP_LIMITER_GAIN);
  udsp_limiter_set(&l->l, ahead, daw_fx_db(l->p[LIM_CEILING]),
                   l->p[LIM_RELEASE], l->rate);
}

static void lim_render(void *st, float *io, uint32_t frames) {
  LIM *l = st;
  daw_fx_meter_peak(&l->m, io, frames);
  uint32_t i = 0;
  for (; i < frames && !udsp_smooth_settled(&l->gain); i++) {
    const float g = udsp_smooth_next(&l->gain);
    io[2 * i] *= g;
    io[2 * i + 1] *= g;
  }
  const float g = l->gain.value;
  if (g != 1.0f) {
    for (uint32_t k = 2 * i; k < 2 * frames; k++) {
      io[k] *= g;
    }
  }
  udsp_limiter_stereo(&l->l, io, frames);
}

static const DAW_SPLIT LIM_SPLIT = {lim_set, NULL, lim_render, NULL};

static void lim_process(void *st, const DAW_PROCESS *p) {
  LIM *l = st;
  l->live = 1;
  daw_process_split(st, p, &LIM_SPLIT);
  daw_fx_meter_publish(&l->m, l->l.reduction);
}

static uint32_t lim_latency(const void *st) {
  return udsp_limiter_latency(&((const LIM *)st)->l);
}

static const uint32_t LIM_HANDLES[] = {LIM_CEILING};
static const DAW_PICTURE LIM_PICTURES[] = {
    {0, DAW_PICTURE_TRANSFER, 0, 1, LIM_HANDLES, N(LIM_HANDLES), 0, 0}};

const DAW_DEVICE_TYPE daw_limiter_type = {
    .id = "daw.limiter",
    .name = "Limiter",
    .role = DAW_ROLE_EFFECT,
    .n_params = LIM_PARAMS,
    .params = LIM_INFO,
    .size = lim_size,
    .init = lim_init,
    .set_param = lim_set,
    .process = lim_process,
    .latency = lim_latency,
    .groups = LIM_GROUPS,
    .n_groups = N(LIM_GROUPS),
    .pictures = LIM_PICTURES,
    .n_pictures = N(LIM_PICTURES),
};

float daw_dynamics_reduction(const DAW_DEVICE_TYPE *t, const void *st) {
  if (t == &daw_compressor_type) {
    return ((const COMP *)st)->k.reduction;
  }
  if (t == &daw_gate_type) {
    return ((const GATE *)st)->k.reduction;
  }
  if (t == &daw_limiter_type) {
    return udsp_db_from_gain(((const LIM *)st)->l.reduction);
  }
  return 0.0f;
}

int daw_dynamics_has(const DAW_DEVICE_TYPE *t) {
  return t == &daw_compressor_type || t == &daw_gate_type ||
         t == &daw_limiter_type || t == &daw_vintagecomp_type ||
         t == &daw_updown_type || t == &daw_maximizer_type;
}

static void reading(const DAW_FX_METER *m, DAW_DYN_READING *out) {
  daw_fx_meter_read(m, &out->level, &out->gain, &out->blocks);
}

int daw_dynamics_read(const DAW_DEVICE_TYPE *t, const void *st,
                      DAW_DYN_READING *out) {
  *out = (DAW_DYN_READING){0.0f, 1.0f, 0};
  if (t == &daw_compressor_type) {
    reading(&((const COMP *)st)->k.m, out);
  } else if (t == &daw_gate_type) {
    reading(&((const GATE *)st)->k.m, out);
  } else if (t == &daw_limiter_type) {
    reading(&((const LIM *)st)->m, out);
  } else if (t == &daw_vintagecomp_type) {
    daw_vintagecomp_read(st, out);
  } else if (t == &daw_updown_type) {
    daw_updown_read(st, out);
  } else if (t == &daw_maximizer_type) {
    daw_maximizer_read(st, out);
  } else {
    return 0;
  }
  return 1;
}

/* the level out for in_db given a gain g (linear) on it, the makeup mk
 * (linear) after it and a dry / wet mix (0..1) */
static float mixed(float in_db, float g, float mk, float mix) {
  return in_db + udsp_db_from_gain((1.0f - mix) + mix * g * mk);
}

float daw_dynamics_curve(const DAW_DEVICE_TYPE *t, const float *p,
                         float in_db) {
  if (t == &daw_compressor_type) {
    UDSP_COMP c;
    udsp_comp_reset(&c);
    comp_tune(&c, p, 48000);
    const float g = udsp_gain_from_db(udsp_comp_curve(&c, in_db) - in_db);
    return mixed(in_db, g, daw_fx_db(p[COMP_MAKEUP]), p[COMP_MIX] * 0.01f);
  }
  if (t == &daw_gate_type) { /* open over the threshold, at the floor under */
    return in_db >= p[GATE_THRESHOLD] ? in_db : in_db + p[GATE_FLOOR];
  }
  if (t == &daw_limiter_type) {
    const float x = in_db + p[LIM_GAIN];
    return x < p[LIM_CEILING] ? x : p[LIM_CEILING];
  }
  if (t == &daw_vintagecomp_type) {
    return daw_vintagecomp_curve(p, in_db);
  }
  if (t == &daw_updown_type) {
    return daw_updown_curve(p, in_db);
  }
  if (t == &daw_maximizer_type) {
    return daw_maximizer_curve(p, in_db);
  }
  return in_db;
}
