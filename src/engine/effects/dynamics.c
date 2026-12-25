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

static void key_init(KEY *key, uint32_t rate) {
  key->rate = rate;
  key->gain = 1.0f;
  key->freq = 100.0f;
  key->last = 1.0f;
  udsp_eq_reset(&key->f);
  daw_fx_meter_init(&key->m);
}

static void key_tune(KEY *key) {
  udsp_eq_set(&key->f,
              key->filter == 1 ? UDSP_EQ_LOW_CUT_12 : UDSP_EQ_HIGH_CUT_12,
              key->freq, 0.7071f, 0.0f, key->rate);
}

static void key_ahead(KEY *key, int choice) {
  uint32_t count = (uint32_t)(AHEAD_MS[choice] * (float)key->rate / 1000.0f);
  count = count > AHEAD_MAX ? AHEAD_MAX : count;

  if (count != key->ahead) {
    /* a latency change: the delayed audio starts over */
    key->ahead = count;
    key->w = 0;
    memset(key->ring, 0, sizeof(key->ring));
  }
}

/* the sidechain parameters, given as offsets from the first (filter,
 * freq, gain, listen) */
static void key_set(KEY *key, uint32_t which, float x) {
  switch (which) {
  case 0:
    key->filter = (int)x;
    if (key->filter) {
      udsp_eq_reset(&key->f);
    }

    key_tune(key);
    break;
  case 1:
    key->freq = x;
    key_tune(key);
    break;
  case 2:
    key->gain = daw_fx_db(x);
    break;
  default:
    key->listen = x >= 0.5f;
    break;
  }
}

static void key_begin(KEY *key, const DAW_PROCESS *proc) {
  const DAW_BUS *aux = daw_process_input(proc, DAW_SIDECHAIN_BUS);
  key->io_base = proc->io;
  key->aux_base = aux ? aux->data : NULL;
}

/* io's chunk's key into key->key */
static void key_fetch(KEY *key, const float *io, uint32_t frames) {
  const float *src = io;
  if (key->aux_base) {
    src = key->aux_base + (io - key->io_base);
  }

  for (uint32_t i = 0; i < 2 * frames; i++) {
    key->key[i] = src[i] * key->gain;
  }

  if (key->filter) {
    udsp_eq_stereo(&key->f, key->key, frames);
  }

  daw_fx_meter_peak(&key->m, key->key, frames);
}

/* io delayed by the lookahead, in place */
static void key_delay(KEY *key, float *io, uint32_t frames) {
  if (!key->ahead) {
    return;
  }

  for (uint32_t i = 0; i < frames; i++) {
    uint32_t rest = (key->w + AHEAD_MAX - key->ahead) % AHEAD_MAX;
    const float l = io[2 * i];
    const float right = io[2 * i + 1];

    io[2 * i] = key->ring[2 * rest];
    io[2 * i + 1] = key->ring[2 * rest + 1];
    key->ring[2 * key->w] = l;
    key->ring[2 * key->w + 1] = right;
    key->w = (key->w + 1) % AHEAD_MAX;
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

static size_t comp_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(COMP);
}

static void comp_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  COMP *comp = state;

  key_init(&comp->k, setup->rate);
  udsp_comp_reset(&comp->c);
  udsp_smooth_init(&comp->makeup, 1.0f, daw_fx_smooth_frames(setup->rate));
  udsp_smooth_init(&comp->mix, 1.0f, daw_fx_smooth_frames(setup->rate));
}

static void comp_tune(UDSP_COMP *comp, const float *params, uint32_t rate) {
  /* the ratio's top is infinity: a limiter's slope */
  const float ratio = params[COMP_RATIO] >= 100.0f ? 1e9f : params[COMP_RATIO];
  udsp_comp_set(comp, params[COMP_THRESHOLD], ratio, params[COMP_KNEE],
                params[COMP_ATTACK], params[COMP_RELEASE],
                params[COMP_DETECTOR] >= 0.5f, rate);
}

static void comp_set(void *state, uint32_t i, float x) {
  COMP *comp = state;
  comp->p[i] = x;

  if (i >= COMP_SC_FILTER) {
    key_set(&comp->k, i - COMP_SC_FILTER, x);
  }

  else if (i == COMP_MAKEUP) {
    daw_fx_glide(&comp->makeup, daw_fx_db(x), comp->live);
  }

  else if (i == COMP_MIX) {
    daw_fx_glide(&comp->mix, x * 0.01f, comp->live);
  }

  else if (i == COMP_LOOKAHEAD) {
    key_ahead(&comp->k, (int)x);
  }

  else {
    comp_tune(&comp->c, comp->p, comp->k.rate);
  }
}

static void comp_render(void *state, float *io, uint32_t frames) {
  COMP *comp = state;
  KEY *key = &comp->k;

  key_fetch(key, io, frames);
  udsp_comp_gain(&comp->c, key->key, key->gain_out, frames);
  key_delay(key, io, frames);

  if (key->listen) {
    memcpy(io, key->key, frames * 2 * sizeof(float));
  }

  else {
    for (uint32_t i = 0; i < frames; i++) {
      const float mix = udsp_smooth_next(&comp->mix);
      const float gain = key->gain_out[i] * udsp_smooth_next(&comp->makeup);
      const float y = (1.0f - mix) + mix * gain;

      io[2 * i] *= y;
      io[2 * i + 1] *= y;
    }
  }

  if (frames) {
    key->last = key->gain_out[frames - 1];
    key->reduction = udsp_db_from_gain(key->last);
  }
}

static const DAW_SPLIT COMP_SPLIT = {comp_set, NULL, comp_render, NULL};

static void comp_process(void *state, const DAW_PROCESS *proc) {
  COMP *comp = state;
  comp->live = 1;
  key_begin(&comp->k, proc);
  daw_process_split(state, proc, &COMP_SPLIT);
  daw_fx_meter_publish(&comp->k.m, comp->k.last);
}

static uint32_t comp_latency(const void *state) {
  return ((const COMP *)state)->k.ahead;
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

static size_t gate_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(GATE);
}

static void gate_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  GATE *gate = state;

  key_init(&gate->k, setup->rate);
}

static void gate_set(void *state, uint32_t i, float x) {
  GATE *gate = state;
  gate->p[i] = x;

  if (i >= GATE_SC_FILTER) {
    key_set(&gate->k, i - GATE_SC_FILTER, x);
  }

  else if (i == GATE_LOOKAHEAD) {
    key_ahead(&gate->k, (int)x);
  }

  else {
    udsp_gate_set(&gate->g, gate->p[GATE_THRESHOLD], gate->p[GATE_RETURN],
                  gate->p[GATE_FLOOR], gate->p[GATE_ATTACK], gate->p[GATE_HOLD],
                  gate->p[GATE_RELEASE], gate->k.rate);
    /* before it plays: shut, at the floor it has so far */
    if (!gate->live) {
      udsp_gate_reset(&gate->g);
    }
  }
}

static void gate_render(void *state, float *io, uint32_t frames) {
  GATE *gate = state;
  KEY *key = &gate->k;

  key_fetch(key, io, frames);
  udsp_gate_gain(&gate->g, key->key, key->gain_out, frames);
  key_delay(key, io, frames);

  if (key->listen) {
    memcpy(io, key->key, frames * 2 * sizeof(float));
  }

  else {
    for (uint32_t i = 0; i < frames; i++) {
      io[2 * i] *= key->gain_out[i];
      io[2 * i + 1] *= key->gain_out[i];
    }
  }

  if (frames) {
    key->last = key->gain_out[frames - 1];
    key->reduction = gate->g.db;
  }
}

static const DAW_SPLIT GATE_SPLIT = {gate_set, NULL, gate_render, NULL};

static void gate_process(void *state, const DAW_PROCESS *proc) {
  GATE *gate = state;
  gate->live = 1;
  key_begin(&gate->k, proc);
  daw_process_split(state, proc, &GATE_SPLIT);
  daw_fx_meter_publish(&gate->k.m, gate->k.last);
}

static uint32_t gate_latency(const void *state) {
  return ((const GATE *)state)->k.ahead;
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

static size_t lim_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(LIM);
}

static void lim_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  LIM *limiter = state;

  limiter->rate = setup->rate;
  udsp_smooth_init(&limiter->gain, 1.0f, daw_fx_smooth_frames(setup->rate));
  udsp_limiter_init(&limiter->l, limiter->mem, LIM_CAP);
  daw_fx_meter_init(&limiter->m);
}

static void lim_set(void *state, uint32_t i, float x) {
  LIM *limiter = state;
  limiter->p[i] = x;

  if (i == LIM_GAIN) {
    daw_fx_glide(&limiter->gain, daw_fx_db(x), limiter->live);
    return;
  }

  uint32_t ahead = (uint32_t)(LIM_AHEAD_MS[(int)limiter->p[LIM_LOOKAHEAD]] *
                              (float)limiter->rate / 1000.0f);
  udsp_limiter_set_law(&limiter->l, limiter->p[LIM_LAW] >= 0.5f
                                        ? UDSP_LIMITER_LEVEL
                                        : UDSP_LIMITER_GAIN);
  udsp_limiter_set(&limiter->l, ahead, daw_fx_db(limiter->p[LIM_CEILING]),
                   limiter->p[LIM_RELEASE], limiter->rate);
}

static void lim_render(void *state, float *io, uint32_t frames) {
  LIM *limiter = state;
  daw_fx_meter_peak(&limiter->m, io, frames);
  uint32_t i = 0;

  for (; i < frames && !udsp_smooth_settled(&limiter->gain); i++) {
    const float gain = udsp_smooth_next(&limiter->gain);
    io[2 * i] *= gain;
    io[2 * i + 1] *= gain;
  }

  const float gain = limiter->gain.value;
  if (gain != 1.0f) {
    for (uint32_t k = 2 * i; k < 2 * frames; k++) {
      io[k] *= gain;
    }
  }

  udsp_limiter_stereo(&limiter->l, io, frames);
}

static const DAW_SPLIT LIM_SPLIT = {lim_set, NULL, lim_render, NULL};

static void lim_process(void *state, const DAW_PROCESS *proc) {
  LIM *limiter = state;
  limiter->live = 1;
  daw_process_split(state, proc, &LIM_SPLIT);
  daw_fx_meter_publish(&limiter->m, limiter->l.reduction);
}

static uint32_t lim_latency(const void *state) {
  return udsp_limiter_latency(&((const LIM *)state)->l);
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

float daw_dynamics_reduction(const DAW_DEVICE_TYPE *type, const void *state) {
  if (type == &daw_compressor_type) {
    return ((const COMP *)state)->k.reduction;
  }

  if (type == &daw_gate_type) {
    return ((const GATE *)state)->k.reduction;
  }

  if (type == &daw_limiter_type) {
    return udsp_db_from_gain(((const LIM *)state)->l.reduction);
  }

  return 0.0f;
}

int daw_dynamics_has(const DAW_DEVICE_TYPE *type) {
  return type == &daw_compressor_type || type == &daw_gate_type ||
         type == &daw_limiter_type || type == &daw_vintagecomp_type ||
         type == &daw_updown_type || type == &daw_maximizer_type;
}

static void reading(const DAW_FX_METER *meter, DAW_DYN_READING *out) {
  daw_fx_meter_read(meter, &out->level, &out->gain, &out->blocks);
}

int daw_dynamics_read(const DAW_DEVICE_TYPE *type, const void *state,
                      DAW_DYN_READING *out) {
  *out = (DAW_DYN_READING){0.0f, 1.0f, 0};
  if (type == &daw_compressor_type) {
    reading(&((const COMP *)state)->k.m, out);
  }

  else if (type == &daw_gate_type) {
    reading(&((const GATE *)state)->k.m, out);
  }

  else if (type == &daw_limiter_type) {
    reading(&((const LIM *)state)->m, out);
  }

  else if (type == &daw_vintagecomp_type) {
    daw_vintagecomp_read(state, out);
  }

  else if (type == &daw_updown_type) {
    daw_updown_read(state, out);
  }

  else if (type == &daw_maximizer_type) {
    daw_maximizer_read(state, out);
  }

  else {
    return 0;
  }

  return 1;
}

/* the level out for in_db given a `gain` (linear) on it, the makeup mk
 * (linear) after it and a dry / wet mix (0..1) */
static float mixed(float in_db, float gain, float mk, float mix) {
  return in_db + udsp_db_from_gain((1.0f - mix) + mix * gain * mk);
}

float daw_dynamics_curve(const DAW_DEVICE_TYPE *type, const float *params,
                         float in_db) {
  if (type == &daw_compressor_type) {
    UDSP_COMP comp;
    udsp_comp_reset(&comp);
    comp_tune(&comp, params, 48000);
    const float gain = udsp_gain_from_db(udsp_comp_curve(&comp, in_db) - in_db);

    return mixed(in_db, gain, daw_fx_db(params[COMP_MAKEUP]),
                 params[COMP_MIX] * 0.01f);
  }

  if (type == &daw_gate_type) {
    /* open over the threshold, at the floor under */
    return in_db >= params[GATE_THRESHOLD] ? in_db : in_db + params[GATE_FLOOR];
  }

  if (type == &daw_limiter_type) {
    const float x = in_db + params[LIM_GAIN];
    return x < params[LIM_CEILING] ? x : params[LIM_CEILING];
  }

  if (type == &daw_vintagecomp_type) {
    return daw_vintagecomp_curve(params, in_db);
  }

  if (type == &daw_updown_type) {
    return daw_updown_curve(params, in_db);
  }

  if (type == &daw_maximizer_type) {
    return daw_maximizer_curve(params, in_db);
  }

  return in_db;
}
