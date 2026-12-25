#include "updown.h"

#include <string.h>

#include "fx/dyn.h"

#include "fx.h"

_Static_assert(UD_POWER == UDSP_UDCOMP_POWER, "the detectors' numbers");

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST

#define UD_UP_MAX 30.0f
#define UD_FLOOR (-80.0f)

enum { G_DYN, G_OUT };
static const char *const GROUPS[] = {"Dynamics", "Out"};
static const char *const DETECTORS[] = {"peak", "rms", "power"};

/* the power detector: Kilohearts' Dynamics', measured
 * (notes/vst-replace.md) -- its window, fitted to its renders (drums at
 * the corpus' setups and level steps); its level 0.16 dB over the mean
 * square's; held at -68.2 dB (a boost from below stays what it is there);
 * no cap on a boost of its own */
#define UD_POWER_MS 3.5f
#define UD_POWER_CAL 0.16f
#define UD_POWER_FLOOR (-68.2f)
#define UD_POWER_UP_MAX 120.0f

/* the longest lookahead: 10 ms at 192 kHz */
#define UD_AHEAD_MAX 1920

static const DAW_PARAM_INFO INFO[UD_PARAMS] = {
    {1, "in gain", "dB", -24, 24, 0, LIN, NULL, A, G_DYN, "in"},
    {2, "low threshold", "dB", -80, 0, -40, LIN, NULL, A, G_DYN, "low"},
    {3, "low ratio", "", 0.01f, DAW_UPDOWN_RATIO_MAX, 1, LOG, NULL, A, G_DYN,
     "ratio"},
    {4, "high threshold", "dB", -80, 0, -20, LIN, NULL, A, G_DYN, "high"},
    {5, "high ratio", "", 0.5f, DAW_UPDOWN_RATIO_MAX, 1, LOG, NULL, A, G_DYN,
     "ratio"},
    {6, "knee", "dB", 0, 25, 2.5f, LIN, NULL, A, G_DYN, NULL},
    {7, "attack", "ms", 0.1f, 1000, 1, LOG, NULL, A, G_DYN, NULL},
    {8, "release", "ms", 0.1f, 3000, 1, LOG, NULL, A, G_DYN, NULL},
    {9, "detector", "", 0, 2, 1, LIST, DETECTORS, A, G_DYN, "detect"},
    {10, "out gain", "dB", -24, 24, 0, LIN, NULL, A, G_OUT, "out"},
    {11, "mix", "%", 0, 100, 100, LIN, NULL, A, G_OUT, NULL},
    {12, "lookahead", "ms", 0, 10, 0, LIN, NULL, 0, G_DYN, "ahead"},
};

typedef struct {
  uint32_t rate;
  int live;
  float p[UD_PARAMS];
  UDSP_UDCOMP c;
  UDSP_SMOOTH in, out, mix; /* gains, a fraction */
  float key[2 * DAW_MAX_BLOCK], in_g[DAW_MAX_BLOCK], gain[DAW_MAX_BLOCK];
  uint32_t ahead, w; /* the lookahead (frames), its ring's write position */
  float ring[2 * UD_AHEAD_MAX];
  float last;     /* the gain at the block's end */
  DAW_FX_METER m; /* the input's peak, the gain: the panel's */
} UD;

static size_t ud_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(UD);
}

/* a ratio as its slope beyond the threshold: 1 / r, the top's 0 */
static float slope(float r) {
  return r >= DAW_UPDOWN_RATIO_MAX ? 0.0f : 1.0f / r;
}

/* the curve, its detector and times */
static void ud_slopes(UDSP_UDCOMP *udcomp, const float *params, uint32_t rate) {
  const int det = (int)(params[UD_DETECTOR] + 0.5f);
  const int power = det == UD_POWER;
  /* power: Kilohearts' level, UD_POWER_CAL hotter than ours (the
   * thresholds that much lower), held at its floor, no cap on a boost */
  const float cal = power ? UD_POWER_CAL : 0.0f;

  udsp_udcomp_set_slopes(udcomp, params[UD_HIGH] - cal,
                         slope(params[UD_HIGH_RATIO]), params[UD_LOW] - cal,
                         slope(params[UD_LOW_RATIO]), params[UD_KNEE],
                         power ? UD_POWER_UP_MAX : UD_UP_MAX,
                         power ? UD_POWER_FLOOR - cal : UD_FLOOR,
                         params[UD_ATTACK], params[UD_RELEASE], det, rate);
  if (power) {
    udsp_udcomp_set_window(udcomp, UD_POWER_MS, rate);
  }
}

static void ud_tune(UD *updown) {
  const float *params = updown->p;
  ud_slopes(&updown->c, params, updown->rate);
  float count = params[UD_LOOKAHEAD] * (float)updown->rate / 1000.0f + 0.5f;

  count = count > UD_AHEAD_MAX ? UD_AHEAD_MAX : count < 0.0f ? 0.0f : count;
  if ((uint32_t)count != updown->ahead) {
    /* a latency change: the delayed audio starts over */
    updown->ahead = (uint32_t)count;
    updown->w = 0;
    memset(updown->ring, 0, sizeof(updown->ring));
  }
}

/* io the lookahead late, in place */
static void ud_delay(UD *updown, float *io, uint32_t frames) {
  for (uint32_t i = 0; updown->ahead && i < frames; i++) {
    const uint32_t rest =
        (updown->w + UD_AHEAD_MAX - updown->ahead) % UD_AHEAD_MAX;
    const float l = io[2 * i];
    const float right = io[2 * i + 1];

    io[2 * i] = updown->ring[2 * rest];
    io[2 * i + 1] = updown->ring[2 * rest + 1];
    updown->ring[2 * updown->w] = l;
    updown->ring[2 * updown->w + 1] = right;
    updown->w = (updown->w + 1) % UD_AHEAD_MAX;
  }
}

static void ud_set(void *state, uint32_t i, float value) {
  UD *updown = state;
  updown->p[i] = value;

  if (i == UD_IN) {
    daw_fx_glide(&updown->in, daw_fx_db(value), updown->live);
  }

  else if (i == UD_OUT) {
    daw_fx_glide(&updown->out, daw_fx_db(value), updown->live);
  }

  else if (i == UD_MIX) {
    daw_fx_glide(&updown->mix, value * 0.01f, updown->live);
  }

  else {
    ud_tune(updown);
  }
}

static void ud_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  UD *updown = state;
  const uint32_t frames = daw_fx_smooth_frames(setup->rate);

  updown->rate = setup->rate;
  udsp_udcomp_reset(&updown->c);
  udsp_smooth_init(&updown->in, 1.0f, frames);
  udsp_smooth_init(&updown->out, 1.0f, frames);
  udsp_smooth_init(&updown->mix, 1.0f, frames);
  updown->last = 1.0f;
  daw_fx_meter_init(&updown->m);
}

/* the detector hears the input at its gain; the dry is the input as it
 * came (both the lookahead late) */
static void ud_render(void *state, float *io, uint32_t frames) {
  UD *updown = state;
  daw_fx_meter_peak(&updown->m, io, frames);

  for (uint32_t i = 0; i < frames; i++) {
    const float gain = udsp_smooth_next(&updown->in);
    updown->in_g[i] = gain;
    updown->key[2 * i] = io[2 * i] * gain;
    updown->key[2 * i + 1] = io[2 * i + 1] * gain;
  }

  udsp_udcomp_gain(&updown->c, updown->key, updown->gain, frames);
  updown->last = frames ? updown->gain[frames - 1] : updown->last;
  ud_delay(updown, io, frames);

  for (uint32_t i = 0; i < frames; i++) {
    const float mix = udsp_smooth_next(&updown->mix);
    const float gain =
        updown->in_g[i] * updown->gain[i] * udsp_smooth_next(&updown->out);
    const float y = (1.0f - mix) + mix * gain;

    io[2 * i] *= y;
    io[2 * i + 1] *= y;
  }
}

static uint32_t ud_latency(const void *state) {
  return ((const UD *)state)->ahead;
}

static const DAW_SPLIT SPLIT = {ud_set, NULL, ud_render, NULL};

static void ud_process(void *state, const DAW_PROCESS *proc) {
  UD *updown = state;
  updown->live = 1;
  daw_process_split(state, proc, &SPLIT);
  daw_fx_meter_publish(&updown->m, updown->last);
}

static const uint32_t HANDLES[] = {UD_LOW, UD_HIGH};
static const DAW_PICTURE PICTURES[] = {
    {G_DYN, DAW_PICTURE_TRANSFER, 0, 1, HANDLES, N(HANDLES), 0, 0}};

const DAW_DEVICE_TYPE daw_updown_type = {
    .id = "daw.dynamics",
    .name = "Dynamics",
    .role = DAW_ROLE_EFFECT,
    .n_params = UD_PARAMS,
    .params = INFO,
    .size = ud_size,
    .init = ud_init,
    .set_param = ud_set,
    .process = ud_process,
    .latency = ud_latency,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
};

void daw_updown_read(const void *state, DAW_DYN_READING *out) {
  daw_fx_meter_read(&((const UD *)state)->m, &out->level, &out->gain,
                    &out->blocks);
}

float daw_updown_curve(const float *params, float in_db) {
  UDSP_UDCOMP udcomp;
  udsp_udcomp_reset(&udcomp);
  ud_slopes(&udcomp, params, 48000);
  const float x = in_db + params[UD_IN];
  const float gain = udsp_gain_from_db(udsp_udcomp_curve(&udcomp, x) - x);
  const float mix = params[UD_MIX] * 0.01f;
  const float y = (1.0f - mix) + mix * daw_fx_db(params[UD_IN]) * gain *
                                     daw_fx_db(params[UD_OUT]);

  return in_db + udsp_db_from_gain(y);
}
