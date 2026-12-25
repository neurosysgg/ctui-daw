#include "vintagecomp.h"

#include "fx/dyn.h"
#include "fx/eq.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST
#define TOGGLE DAW_SCALE_TOGGLE

enum { G_COMP, G_KEY, G_OUT };
static const char *const GROUPS[] = {"Compressor", "Sidechain", "Out"};
static const char *const MODES[] = {"sharp", "balanced", "smooth"};

static const DAW_PARAM_INFO INFO[VC_PARAMS] = {
    {1, "threshold", "dB", -60, 0, -12, LIN, NULL, A, G_COMP, "thresh"},
    {2, "ratio", "", 1, 20, 2, LOG, NULL, A, G_COMP, NULL},
    {3, "attack", "ms", 0.1f, 100, 20, LOG, NULL, A, G_COMP, NULL},
    {4, "release", "ms", 30, 150, 80, LIN, NULL, A, G_COMP, NULL},
    {5, "mode", "", 0, 2, VC_BALANCED, LIST, MODES, A, G_COMP, NULL},
    {6, "sc high pass", "Hz", 20, 400, 20, LOG, NULL, A, G_KEY, "hp"},
    {7, "sc bell freq", "Hz", 800, 9000, 2000, LOG, NULL, A, G_KEY, "bell"},
    {8, "sc bell gain", "dB", -8, 8, 0, LIN, NULL, A, G_KEY, "bell dB"},
    {9, "sc bell q", "", 0.1f, 4, 0.3f, LOG, NULL, A, G_KEY, "bell q"},
    {10, "sc shelf freq", "Hz", 4000, 12000, 6000, LOG, NULL, A, G_KEY,
     "shelf"},
    {11, "sc shelf gain", "dB", -8, 8, 0, LIN, NULL, A, G_KEY, "shelf dB"},
    {12, "auto gain", "", 0, 1, 1, TOGGLE, NULL, A, G_OUT, "auto"},
    {13, "output", "dB", -24, 24, 0, LIN, NULL, A, G_OUT, "out"},
};

/* the laws, fitted through the plugin on the drum / chord material */
#define ATTACK_K 0.45f
#define LEAK_MS(release) (10.0f + 0.53f * (release))
#define BALANCED_KNEE 2.5f
#define SMOOTH_UP 7.3f
#define SMOOTH_SLOPE 0.71f
#define SMOOTH_KNEE 8.0f
#define BELL_Q_K 0.84f
#define SHELF_Q 0.5f
#define AUTO_MS 500.0f

typedef struct {
  uint32_t rate;
  int live;
  float p[VC_PARAMS];
  UDSP_VCOMP c;
  UDSP_EQ_BAND key[3]; /* the high pass, the bell, the shelf */
  UDSP_SMOOTH out;
  DAW_FX_METER m; /* the input's peak, the gain: the panel's */
} VC;

static size_t vc_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(VC);
}

static void vc_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  VC *vintage = state;

  vintage->rate = setup->rate;
  udsp_vcomp_reset(&vintage->c);

  for (int k = 0; k < 3; k++) {
    udsp_eq_reset(&vintage->key[k]);
  }

  udsp_smooth_init(&vintage->out, 1.0f, daw_fx_smooth_frames(setup->rate));
  daw_fx_meter_init(&vintage->m);
}

/* the compressor's curve as the mode has it */
static void vc_curve(UDSP_VCOMP *vcomp, const float *params, uint32_t rate) {
  float thr = params[VC_THRESHOLD];
  float ratio = params[VC_RATIO];
  float knee = 0.0f;

  if (params[VC_MODE] >= 1.5f) {
    thr += SMOOTH_UP;
    ratio = 1.0f + SMOOTH_SLOPE * (ratio - 1.0f);
    knee = SMOOTH_KNEE;
  }

  else if (params[VC_MODE] >= 0.5f) {
    knee = BALANCED_KNEE;
  }

  udsp_vcomp_set(vcomp, thr, ratio, knee, ATTACK_K * params[VC_ATTACK],
                 LEAK_MS(params[VC_RELEASE]), rate);
}

static void vc_tune(VC *vintage) {
  const float *params = vintage->p;
  vc_curve(&vintage->c, params, vintage->rate);
  udsp_vcomp_set_auto(&vintage->c,
                      params[VC_AUTO_GAIN] >= 0.5f ? AUTO_MS : 0.0f,
                      vintage->rate);
}

static void vc_key(VC *vintage) {
  const float *params = vintage->p;
  udsp_eq_set(&vintage->key[0], UDSP_EQ_LOW_CUT_6, params[VC_SC_HP], 0.7071f,
              0.0f, vintage->rate);
  udsp_eq_set(&vintage->key[1], UDSP_EQ_BELL, params[VC_SC_BELL_FREQ],
              BELL_Q_K * params[VC_SC_BELL_Q], 0.5f * params[VC_SC_BELL_GAIN],
              vintage->rate);
  udsp_eq_set(&vintage->key[2], UDSP_EQ_HIGH_SHELF, params[VC_SC_SHELF_FREQ],
              SHELF_Q, 2.0f * params[VC_SC_SHELF_GAIN], vintage->rate);
}

static void vc_set(void *state, uint32_t i, float x) {
  VC *vintage = state;
  vintage->p[i] = x;

  if (i == VC_OUTPUT) {
    daw_fx_glide(&vintage->out, daw_fx_db(x), vintage->live);
  }

  else if (i >= VC_SC_HP && i <= VC_SC_SHELF_GAIN) {
    vc_key(vintage);
  }

  else {
    vc_tune(vintage);
  }
}

static void vc_render(void *state, float *io, uint32_t frames) {
  VC *vintage = state;
  UDSP_EQ_BAND *const key[] = {&vintage->key[0], &vintage->key[1],
                               &vintage->key[2]};

  daw_fx_meter_peak(&vintage->m, io, frames);
  udsp_vcomp_stereo(&vintage->c, key, 3, io, frames);

  for (uint32_t i = 0; i < frames; i++) {
    const float out = udsp_smooth_next(&vintage->out);
    io[2 * i] *= out;
    io[2 * i + 1] *= out;
  }
}

static const DAW_SPLIT SPLIT = {vc_set, NULL, vc_render, NULL};

static void vc_process(void *state, const DAW_PROCESS *proc) {
  VC *vintage = state;
  vintage->live = 1;
  daw_process_split(state, proc, &SPLIT);
  daw_fx_meter_publish(&vintage->m, udsp_gain_from_db(-vintage->c.reduction));
}

static void vc_idle(void *state, uint32_t frames) {
  udsp_vcomp_idle(&((VC *)state)->c, frames);
}

static const uint32_t HANDLES[] = {VC_THRESHOLD};
static const DAW_PICTURE PICTURES[] = {
    {G_COMP, DAW_PICTURE_TRANSFER, 0, 1, HANDLES, N(HANDLES), 0, 0}};

const DAW_DEVICE_TYPE daw_vintagecomp_type = {
    .id = "daw.vintagecomp",
    .name = "Feedback Compressor",
    .role = DAW_ROLE_EFFECT,
    .n_params = VC_PARAMS,
    .params = INFO,
    .size = vc_size,
    .init = vc_init,
    .set_param = vc_set,
    .process = vc_process,
    .idle = vc_idle,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
};

void daw_vintagecomp_read(const void *state, DAW_DYN_READING *out) {
  daw_fx_meter_read(&((const VC *)state)->m, &out->level, &out->gain,
                    &out->blocks);
}

/* the detector reads the output, and a steady level short of itself (it
 * charges while under it and leaks always: e = v c L / (1 - L + c L)):
 * out = in - reduction(out + short), found by halving (the reduction grows
 * with out slower than out does) */
float daw_vintagecomp_curve(const float *params, float in_db) {
  UDSP_VCOMP vcomp;
  udsp_vcomp_reset(&vcomp);
  vc_curve(&vcomp, params, 48000);
  const float cl = vcomp.charge * vcomp.leak;
  const float short_db = udsp_db_from_gain(cl / (1.0f - vcomp.leak + cl));
  float lo = in_db - 120.0f;
  float hi = in_db;

  for (int k = 0; k < 40; k++) {
    const float mid = 0.5f * (lo + hi);
    if (mid + udsp_vcomp_curve(&vcomp, mid + short_db) > in_db) {
      hi = mid;
    }

    else {
      lo = mid;
    }
  }

  return 0.5f * (lo + hi) + params[VC_OUTPUT];
}
