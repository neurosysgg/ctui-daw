#include "monitor.h"

#include <math.h>
#include <string.h>

#include "analysis/r128.h"
#include "analysis/truepeak.h"

/* --- the tap ------------------------------------------------------------- */

typedef struct {
  DAW_MON_RING ring;
} TAP;

static size_t tap_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(TAP);
}

static void tap_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)state;
  (void)setup;
  (void)data;
}

static void no_param(void *state, uint32_t index, float value) {
  (void)state;
  (void)index;
  (void)value;
}

static inline uint32_t bits_of(float value) {
  uint32_t b;
  memcpy(&b, &value, sizeof b);
  return b;
}

static inline float float_of(uint32_t b) {
  float value;
  memcpy(&value, &b, sizeof value);
  return value;
}

static void tap_process(void *state, const DAW_PROCESS *proc) {
  TAP *tap = state;
  DAW_MON_RING *ring = &tap->ring;
  const uint64_t w = atomic_load_explicit(&ring->written, memory_order_relaxed);
  uint32_t at = 2 * (uint32_t)(w % DAW_MON_RING_FRAMES);
  const uint32_t samples = 2 * proc->frames;

  for (uint32_t i = 0; i < samples; i++) {
    atomic_store_explicit(&ring->data[at], bits_of(proc->io[i]),
                          memory_order_relaxed);
    at = at + 1 == 2 * DAW_MON_RING_FRAMES ? 0 : at + 1;
  }

  atomic_store_explicit(&ring->written, w + proc->frames, memory_order_release);
}

uint64_t daw_mon_ring_written(const DAW_MON_RING *ring) {
  return atomic_load_explicit(&ring->written, memory_order_acquire);
}

uint64_t daw_mon_ring_read(const DAW_MON_RING *ring, float *out,
                           uint32_t frames) {
  const uint64_t w = daw_mon_ring_written(ring);
  const uint32_t have =
      (uint32_t)(w < frames ? w : frames); /* frames <= the ring's */
  const uint32_t none = frames - have;
  memset(out, 0, (size_t)none * 2 * sizeof *out);
  uint32_t at = 2 * (uint32_t)((w - have) % DAW_MON_RING_FRAMES);

  for (uint32_t i = 0; i < 2 * have; i++) {
    out[2 * none + i] =
        float_of(atomic_load_explicit(&ring->data[at], memory_order_relaxed));
    at = at + 1 == 2 * DAW_MON_RING_FRAMES ? 0 : at + 1;
  }

  return w;
}

/* --- a device's small tap ------------------------------------------------- */

void daw_mon_tap_write(DAW_MON_TAP *tap, const float *io, uint32_t frames) {
  const uint32_t want = atomic_load_explicit(&tap->watch, memory_order_relaxed);
  if (!want) {
    return;
  }

  atomic_store_explicit(&tap->watch, want > frames ? want - frames : 0,
                        memory_order_relaxed);
  const uint64_t w = atomic_load_explicit(&tap->written, memory_order_relaxed);
  uint32_t at = 2 * (uint32_t)(w % DAW_MON_TAP_FRAMES);

  for (uint32_t i = 0; i < 2 * frames; i++) {
    atomic_store_explicit(&tap->data[at], bits_of(io[i]), memory_order_relaxed);
    at = at + 1 == 2 * DAW_MON_TAP_FRAMES ? 0 : at + 1;
  }

  atomic_store_explicit(&tap->written, w + frames, memory_order_release);
}

void daw_mon_tap_watch(DAW_MON_TAP *tap, uint32_t frames) {
  atomic_store_explicit(&tap->watch, frames, memory_order_relaxed);
}

uint64_t daw_mon_tap_read(const DAW_MON_TAP *tap, float *out, uint32_t frames) {
  frames = frames > DAW_MON_TAP_FRAMES ? DAW_MON_TAP_FRAMES : frames;
  const uint64_t w = atomic_load_explicit((_Atomic uint64_t *)&tap->written,
                                          memory_order_acquire);
  const uint32_t have = (uint32_t)(w < frames ? w : frames);
  const uint32_t none = frames - have;
  memset(out, 0, (size_t)none * 2 * sizeof *out);
  uint32_t at = 2 * (uint32_t)((w - have) % DAW_MON_TAP_FRAMES);

  for (uint32_t i = 0; i < 2 * have; i++) {
    out[2 * none + i] = float_of(atomic_load_explicit(
        (_Atomic uint32_t *)&tap->data[at], memory_order_relaxed));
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

static size_t loud_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(LOUD);
}

/* M and S every tick (a display frame's), the program's figures every hop */
static void publish(LOUD *loud) {
  if (loud->meter.r.hops != loud->hops) {
    loud->hops = loud->meter.r.hops;
    loud->integrated = (float)udsp_r128_integrated(&loud->meter.program);
    loud->range = (float)udsp_r128_range(&loud->meter.range);
  }

  loud->ticks = loud->meter.ticks;
  const float momentary = (float)udsp_r128_meter_momentary(&loud->meter);
  const float s = (float)udsp_r128_meter_short(&loud->meter);

  loud->max_m = momentary > loud->max_m ? momentary : loud->max_m;
  loud->max_s = s > loud->max_s ? s : loud->max_s;
  const float tp =
      loud->peak.peak > 0.0f ? 20.0f * log10f(loud->peak.peak) : -INFINITY;
  const float values[7] = {momentary,   s,  loud->integrated,
                           loud->range, tp, loud->max_m,
                           loud->max_s};

  for (int i = 0; i < 7; i++) {
    atomic_store_explicit(&loud->shown[i], bits_of(values[i]),
                          memory_order_relaxed);
  }
}

static void loud_forget(LOUD *loud) {
  udsp_r128_meter_reset(&loud->meter);
  loud->peak.peak = 0.0f;
  loud->max_m = loud->max_s = -INFINITY;
  loud->hops = UINT64_MAX; /* the program's figures read again */
}

static void loud_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  LOUD *loud = state;

  udsp_r128_meter_init(&loud->meter, (int)setup->rate, 2);
  udsp_truepeak_init(&loud->peak, 2);
  loud_forget(loud);
  publish(loud);
}

static void loud_param(void *state, uint32_t index, float value) {
  LOUD *loud = state;
  if (index < LM_PARAMS) {
    loud->params[index] = value;
  }
}

static void loud_process(void *state, const DAW_PROCESS *proc) {
  LOUD *loud = state;
  for (uint32_t i = 0; i < proc->n_params; i++) {
    loud_param(loud, proc->params[i].index, proc->params[i].value);
  }

  const int playing = !proc->transport || proc->transport->playing;
  const uint32_t want =
      atomic_load_explicit(&loud->want_reset, memory_order_relaxed);

  if (want != loud->resets ||
      (playing && !loud->was_playing && loud->params[LM_RESET_PLAY] > 0.5f)) {
    loud->resets = want;
    loud_forget(loud);
  }

  loud->was_playing = playing;
  loud->meter.hold = !playing && loud->params[LM_RUN] < 0.5f;
  udsp_r128_meter_add(&loud->meter, proc->io, proc->frames);

  if (!loud->meter.hold) {
    udsp_truepeak_add(&loud->peak, proc->io, proc->frames);
  }

  if (loud->meter.ticks != loud->ticks) {
    publish(loud);
  }
}

void daw_mon_loudness_read(const void *state, DAW_MON_LOUDNESS *out) {
  const LOUD *loud = state;
  float values[7];

  for (int i = 0; i < 7; i++) {
    values[i] =
        float_of(atomic_load_explicit(&loud->shown[i], memory_order_relaxed));
  }

  *out = (DAW_MON_LOUDNESS){values[0], values[1], values[2], values[3],
                            values[4], values[5], values[6]};
}

void daw_mon_loudness_reset(const void *state) {
  /* (the only part of the state that's the UI side's to write) */
  LOUD *loud = (LOUD *)state;
  atomic_fetch_add_explicit(&loud->want_reset, 1, memory_order_relaxed);
}

/* --- the types ----------------------------------------------------------- */

const DAW_MON_RING *daw_mon_ring(const DAW_DEVICE_TYPE *type,
                                 const void *state) {
  return state && type->monitor && type != &daw_mon_loudness_type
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
