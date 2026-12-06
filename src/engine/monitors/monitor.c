#include "monitor.h"

#include <math.h>
#include <string.h>

#include "analysis/r128.h"
#include "analysis/truepeak.h"

/* --- the tap ------------------------------------------------------------- */

typedef struct {
  DAW_MON_RING ring;
} TAP;

static size_t tap_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(TAP);
}

static void tap_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)st;
  (void)s;
  (void)data;
}

static void no_param(void *st, uint32_t index, float value) {
  (void)st;
  (void)index;
  (void)value;
}

static inline uint32_t bits_of(float v) {
  uint32_t b;
  memcpy(&b, &v, sizeof b);
  return b;
}

static inline float float_of(uint32_t b) {
  float v;
  memcpy(&v, &b, sizeof v);
  return v;
}

static void tap_process(void *st, const DAW_PROCESS *p) {
  TAP *t = st;
  DAW_MON_RING *r = &t->ring;
  const uint64_t w = atomic_load_explicit(&r->written, memory_order_relaxed);
  uint32_t at = 2 * (uint32_t)(w % DAW_MON_RING_FRAMES);
  const uint32_t n = 2 * p->frames;
  for (uint32_t i = 0; i < n; i++) {
    atomic_store_explicit(&r->data[at], bits_of(p->io[i]),
                          memory_order_relaxed);
    at = at + 1 == 2 * DAW_MON_RING_FRAMES ? 0 : at + 1;
  }
  atomic_store_explicit(&r->written, w + p->frames, memory_order_release);
}

uint64_t daw_mon_ring_written(const DAW_MON_RING *r) {
  return atomic_load_explicit(&r->written, memory_order_acquire);
}

uint64_t daw_mon_ring_read(const DAW_MON_RING *r, float *out, uint32_t frames) {
  const uint64_t w = daw_mon_ring_written(r);
  const uint32_t have =
      (uint32_t)(w < frames ? w : frames); /* frames <= the ring's */
  const uint32_t none = frames - have;
  memset(out, 0, (size_t)none * 2 * sizeof *out);
  uint32_t at = 2 * (uint32_t)((w - have) % DAW_MON_RING_FRAMES);
  for (uint32_t i = 0; i < 2 * have; i++) {
    out[2 * none + i] =
        float_of(atomic_load_explicit(&r->data[at], memory_order_relaxed));
    at = at + 1 == 2 * DAW_MON_RING_FRAMES ? 0 : at + 1;
  }
  return w;
}

/* --- a device's small tap ------------------------------------------------- */

void daw_mon_tap_write(DAW_MON_TAP *t, const float *io, uint32_t frames) {
  const uint32_t want = atomic_load_explicit(&t->watch, memory_order_relaxed);
  if (!want) {
    return;
  }
  atomic_store_explicit(&t->watch, want > frames ? want - frames : 0,
                        memory_order_relaxed);
  const uint64_t w = atomic_load_explicit(&t->written, memory_order_relaxed);
  uint32_t at = 2 * (uint32_t)(w % DAW_MON_TAP_FRAMES);
  for (uint32_t i = 0; i < 2 * frames; i++) {
    atomic_store_explicit(&t->data[at], bits_of(io[i]), memory_order_relaxed);
    at = at + 1 == 2 * DAW_MON_TAP_FRAMES ? 0 : at + 1;
  }
  atomic_store_explicit(&t->written, w + frames, memory_order_release);
}

void daw_mon_tap_watch(DAW_MON_TAP *t, uint32_t frames) {
  atomic_store_explicit(&t->watch, frames, memory_order_relaxed);
}

uint64_t daw_mon_tap_read(const DAW_MON_TAP *t, float *out, uint32_t frames) {
  frames = frames > DAW_MON_TAP_FRAMES ? DAW_MON_TAP_FRAMES : frames;
  const uint64_t w = atomic_load_explicit((_Atomic uint64_t *)&t->written,
                                          memory_order_acquire);
  const uint32_t have = (uint32_t)(w < frames ? w : frames);
  const uint32_t none = frames - have;
  memset(out, 0, (size_t)none * 2 * sizeof *out);
  uint32_t at = 2 * (uint32_t)((w - have) % DAW_MON_TAP_FRAMES);
  for (uint32_t i = 0; i < 2 * have; i++) {
    out[2 * none + i] = float_of(atomic_load_explicit(
        (_Atomic uint32_t *)&t->data[at], memory_order_relaxed));
    at = at + 1 == 2 * DAW_MON_TAP_FRAMES ? 0 : at + 1;
  }
  return w;
}

/* --- Loudness ------------------------------------------------------------ */

typedef struct {
  UDSP_R128_METER meter;
  UDSP_TRUEPEAK peak;
  float params[LM_PARAMS];
  uint64_t ticks, hops;    /* the meter's when last published */
  float integrated, range; /* the program's, at the last hop */
  float max_m, max_s;
  int was_playing;
  uint32_t resets; /* the requests seen */
  _Atomic uint32_t want_reset;
  _Atomic uint32_t shown[7]; /* DAW_MON_LOUDNESS's floats, in order */
} LOUD;

static size_t loud_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(LOUD);
}

/* M and S every tick (a display frame's), the program's figures every hop */
static void publish(LOUD *l) {
  if (l->meter.r.hops != l->hops) {
    l->hops = l->meter.r.hops;
    l->integrated = (float)udsp_r128_integrated(&l->meter.program);
    l->range = (float)udsp_r128_range(&l->meter.range);
  }
  l->ticks = l->meter.ticks;
  const float m = (float)udsp_r128_meter_momentary(&l->meter);
  const float s = (float)udsp_r128_meter_short(&l->meter);
  l->max_m = m > l->max_m ? m : l->max_m;
  l->max_s = s > l->max_s ? s : l->max_s;
  const float tp =
      l->peak.peak > 0.0f ? 20.0f * log10f(l->peak.peak) : -INFINITY;
  const float v[7] = {m, s, l->integrated, l->range, tp, l->max_m, l->max_s};
  for (int i = 0; i < 7; i++) {
    atomic_store_explicit(&l->shown[i], bits_of(v[i]), memory_order_relaxed);
  }
}

static void loud_forget(LOUD *l) {
  udsp_r128_meter_reset(&l->meter);
  l->peak.peak = 0.0f;
  l->max_m = l->max_s = -INFINITY;
  l->hops = UINT64_MAX; /* the program's figures read again */
}

static void loud_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  LOUD *l = st;
  udsp_r128_meter_init(&l->meter, (int)s->rate, 2);
  udsp_truepeak_init(&l->peak, 2);
  loud_forget(l);
  publish(l);
}

static void loud_param(void *st, uint32_t index, float value) {
  LOUD *l = st;
  if (index < LM_PARAMS) {
    l->params[index] = value;
  }
}

static void loud_process(void *st, const DAW_PROCESS *p) {
  LOUD *l = st;
  for (uint32_t i = 0; i < p->n_params; i++) {
    loud_param(l, p->params[i].index, p->params[i].value);
  }
  const int playing = !p->transport || p->transport->playing;
  const uint32_t want =
      atomic_load_explicit(&l->want_reset, memory_order_relaxed);
  if (want != l->resets ||
      (playing && !l->was_playing && l->params[LM_RESET_PLAY] > 0.5f)) {
    l->resets = want;
    loud_forget(l);
  }
  l->was_playing = playing;
  l->meter.hold = !playing && l->params[LM_RUN] < 0.5f;
  udsp_r128_meter_add(&l->meter, p->io, p->frames);
  if (!l->meter.hold) {
    udsp_truepeak_add(&l->peak, p->io, p->frames);
  }
  if (l->meter.ticks != l->ticks) {
    publish(l);
  }
}

void daw_mon_loudness_read(const void *state, DAW_MON_LOUDNESS *out) {
  const LOUD *l = state;
  float v[7];
  for (int i = 0; i < 7; i++) {
    v[i] = float_of(atomic_load_explicit(&l->shown[i], memory_order_relaxed));
  }
  *out = (DAW_MON_LOUDNESS){v[0], v[1], v[2], v[3], v[4], v[5], v[6]};
}

void daw_mon_loudness_reset(const void *state) {
  /* (the only part of the state that's the UI side's to write) */
  LOUD *l = (LOUD *)state;
  atomic_fetch_add_explicit(&l->want_reset, 1, memory_order_relaxed);
}

/* --- the types ----------------------------------------------------------- */

const DAW_MON_RING *daw_mon_ring(const DAW_DEVICE_TYPE *t, const void *state) {
  return state && t->monitor && t != &daw_mon_loudness_type
             ? &((const TAP *)state)->ring
             : NULL;
}

static const char *const CHANNELS[] = {"L+R", "Left", "Right", "Mid", "Side"};

static const char *const RUNS[] = {"Playing", "Always"};
static const DAW_PARAM_INFO LOUD_PARAMS[LM_PARAMS] = {
    [LM_TARGET] = {1, "target", "LU", -36.0f, -6.0f, -14.0f, DAW_SCALE_LINEAR,
                   NULL, 0, 0, "target"},
    [LM_HISTORY] = {2, "history", "s", 5.0f, 120.0f, 30.0f, DAW_SCALE_LOG, NULL,
                    0, 0, "history"},
    [LM_RUN] = {3, "measure", "", 0.0f, 1.0f, 0.0f, DAW_SCALE_LIST, RUNS, 0, 0,
                "measure"},
    [LM_RESET_PLAY] = {4, "reset on play", "", 0.0f, 1.0f, 1.0f,
                       DAW_SCALE_TOGGLE, NULL, 0, 0, "on play"},
};

static const char *const SPEC_MODES[] = {"Both", "Bars", "Waterfall"};
static const char *const SPEC_SIZES[] = {"Fast", "Normal", "Fine"};
static const DAW_PARAM_INFO SPEC_PARAMS[SP_PARAMS] = {
    [SP_MODE] = {1, "mode", "", 0.0f, 2.0f, 0.0f, DAW_SCALE_LIST, SPEC_MODES, 0,
                 0, "mode"},
    [SP_CHANNEL] = {2, "channel", "", 0.0f, 4.0f, 0.0f, DAW_SCALE_LIST,
                    CHANNELS, 0, 0, "channel"},
    [SP_SIZE] = {3, "resolution", "", 0.0f, 2.0f, 1.0f, DAW_SCALE_LIST,
                 SPEC_SIZES, 0, 0, "res"},
    [SP_FLOOR] = {4, "floor", "dB", -120.0f, -40.0f, -90.0f, DAW_SCALE_LINEAR,
                  NULL, 0, 0, "floor"},
    [SP_TILT] = {5, "tilt", "dB", 0.0f, 6.0f, 3.0f, DAW_SCALE_LINEAR, NULL, 0,
                 0, "tilt"},
    [SP_RELEASE] = {6, "release", "ms", 10.0f, 2000.0f, 250.0f, DAW_SCALE_LOG,
                    NULL, 0, 0, "release"},
    [SP_KEYS] = {7, "keys", "", 0.0f, 1.0f, 1.0f, DAW_SCALE_TOGGLE, NULL, 0, 0,
                 "keys"},
    [SP_FREEZE] = {8, "freeze", "", 0.0f, 1.0f, 0.0f, DAW_SCALE_TOGGLE, NULL, 0,
                   0, "freeze"},
};

static const DAW_PARAM_INFO NOTE_PARAMS[NT_PARAMS] = {
    [NT_FLOOR] = {1, "floor", "dB", -90.0f, -20.0f, -60.0f, DAW_SCALE_LINEAR,
                  NULL, 0, 0, "floor"},
    [NT_KEY_TIME] = {2, "key memory", "s", 1.0f, 120.0f, 20.0f, DAW_SCALE_LOG,
                     NULL, 0, 0, "memory"},
    [NT_CHANNEL] = {3, "channel", "", 0.0f, 4.0f, 0.0f, DAW_SCALE_LIST,
                    CHANNELS, 0, 0, "channel"},
};

static const char *const SCOPE_MODES[] = {"Locked", "Free"};
static const char *const SCOPE_CHANNELS[] = {"L / R", "L+R"};
static const DAW_PARAM_INFO SCOPE_PARAMS[SC_PARAMS] = {
    [SC_MODE] = {1, "mode", "", 0.0f, 1.0f, 0.0f, DAW_SCALE_LIST, SCOPE_MODES,
                 0, 0, "mode"},
    [SC_TIME] = {2, "time", "ms", 1.0f, 500.0f, 20.0f, DAW_SCALE_LOG, NULL, 0,
                 0, "time"},
    [SC_CHANNEL] = {3, "channel", "", 0.0f, 1.0f, 0.0f, DAW_SCALE_LIST,
                    SCOPE_CHANNELS, 0, 0, "channel"},
    [SC_GAIN] = {4, "gain", "dB", -12.0f, 36.0f, 0.0f, DAW_SCALE_LINEAR, NULL,
                 0, 0, "gain"},
    [SC_FREEZE] = {5, "freeze", "", 0.0f, 1.0f, 0.0f, DAW_SCALE_TOGGLE, NULL, 0,
                   0, "freeze"},
};

static const DAW_PARAM_INFO STEREO_PARAMS[VS_PARAMS] = {
    [VS_ZOOM] = {1, "zoom", "dB", -12.0f, 36.0f, 0.0f, DAW_SCALE_LINEAR, NULL,
                 0, 0, "zoom"},
    [VS_DECAY] = {2, "decay", "ms", 20.0f, 2000.0f, 200.0f, DAW_SCALE_LOG, NULL,
                  0, 0, "decay"},
};

static const char *const VIEW_GROUP[] = {"Display"};

#define PICTURE(name, slots)                                                   \
  static const DAW_PICTURE name = {.kind = DAW_PICTURE_MONITOR, .cols = slots}

PICTURE(LOUD_PICTURE, 5);
PICTURE(SPEC_PICTURE, 8);
PICTURE(NOTE_PICTURE, 6);
PICTURE(SCOPE_PICTURE, 6);
PICTURE(STEREO_PICTURE, 4);

#define MONITOR(tid, tname, ptable, n, psize, pinit, pset, pproc, pic)         \
  {.id = tid,                                                                  \
   .name = tname,                                                              \
   .role = DAW_ROLE_EFFECT,                                                    \
   .n_params = n,                                                              \
   .params = ptable,                                                           \
   .size = psize,                                                              \
   .init = pinit,                                                              \
   .set_param = pset,                                                          \
   .process = pproc,                                                           \
   .groups = VIEW_GROUP,                                                       \
   .n_groups = 1,                                                              \
   .pictures = &pic,                                                           \
   .n_pictures = 1,                                                            \
   .monitor = 1}

const DAW_DEVICE_TYPE daw_mon_loudness_type =
    MONITOR("daw.mon.loudness", "Loudness Meter", LOUD_PARAMS, LM_PARAMS,
            loud_size, loud_init, loud_param, loud_process, LOUD_PICTURE);
const DAW_DEVICE_TYPE daw_mon_spectrum_type =
    MONITOR("daw.mon.spectrum", "Spectrum", SPEC_PARAMS, SP_PARAMS, tap_size,
            tap_init, no_param, tap_process, SPEC_PICTURE);
const DAW_DEVICE_TYPE daw_mon_notes_type =
    MONITOR("daw.mon.notes", "Notes & Key", NOTE_PARAMS, NT_PARAMS, tap_size,
            tap_init, no_param, tap_process, NOTE_PICTURE);
const DAW_DEVICE_TYPE daw_mon_scope_type =
    MONITOR("daw.mon.scope", "Oscilloscope", SCOPE_PARAMS, SC_PARAMS, tap_size,
            tap_init, no_param, tap_process, SCOPE_PICTURE);
const DAW_DEVICE_TYPE daw_mon_stereo_type =
    MONITOR("daw.mon.stereo", "Vectorscope", STEREO_PARAMS, VS_PARAMS, tap_size,
            tap_init, no_param, tap_process, STEREO_PICTURE);
