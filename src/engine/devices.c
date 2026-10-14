#include <string.h>

#include "delay.h"
#include "device.h"
#include "gain.h"
#include "osc.h"
#include "pitch.h"
#include "ramp.h"
#include "sampler.h"
#include "shape.h"
#include "svf.h"

#include "model.h"

/* The built-in devices: c-µdsp's blocks behind the device ABI. The
 * tracker ones (utrk.*) do what µOS's utracker does, to the bit: a
 * project imported from a .utrk renders what tracker_core --export
 * renders (tests/utrk_test.c). */

/* --- utrk.voice: utracker's lane source ---------------------------------
 * One voice: an oscillator, or a sample (a sample attached), under a
 * linear 3 ms ramp (144 frames at 48 kHz) that removes the click of a
 * note starting or stopping at full level. Monophonic: a note replaces
 * the one sounding and the ramp goes on from where it is; the
 * oscillator restarts at phase 0 so repeated hits sound alike. */

#define VOICE_RAMP_FRAMES 144

enum { VOICE_WAVE, VOICE_SOURCE, VOICE_ROOT, VOICE_LOOP };

static const DAW_PARAM_INFO VOICE_PARAMS[] = {
    {"wave", "", 0.0f, (float)(UDSP_OSC_WAVES - 1), (float)UDSP_OSC_SINE},
    {"source", "", 0.0f, 1.0f, 0.0f}, /* 0 the oscillator, 1 the sample */
    {"root", "", 0.0f, 127.0f, 60.0f},
    {"loop", "", 0.0f, 1.0f, 0.0f},
};

typedef struct {
  uint32_t rate;
  int use_sample;
  int note; /* sounding, -1 none */
  UDSP_OSC osc;
  UDSP_SAMPLE smp;
  UDSP_SAMPLER_VOICE voice;
  UDSP_RAMP env;
  float mono[DAW_MAX_BLOCK];
} VOICE;

static size_t voice_size(uint32_t rate) {
  (void)rate;
  return sizeof(VOICE);
}

static void voice_init(void *st, uint32_t rate, const void *data) {
  VOICE *v = st;
  const DAW_SAMPLE *s = data;
  v->rate = rate;
  v->note = -1;
  udsp_osc_init(&v->osc, UDSP_OSC_SINE, 0x9e3779b9u);
  udsp_ramp_init(&v->env, VOICE_RAMP_FRAMES);
  if (s) {
    v->smp.frames = s->frames;
    v->smp.frame_count = s->frame_count;
    v->smp.sample_rate = s->rate;
    v->smp.channels = s->channels;
  }
}

static void voice_set(void *st, uint32_t id, float x) {
  VOICE *v = st;
  switch (id) {
  case VOICE_WAVE:
    v->osc.wave = (UDSP_OSC_WAVE)(int)x;
    break;
  case VOICE_SOURCE:
    v->use_sample = x >= 0.5f;
    break;
  case VOICE_ROOT:
    v->smp.root_note = (uint8_t)x;
    break;
  case VOICE_LOOP:
    /* the whole sample, as utracker's `loop=on` */
    v->smp.loop_start = 0;
    v->smp.loop_end = x >= 0.5f ? v->smp.frame_count : 0;
    break;
  }
}

static void voice_note(void *st, const DAW_NOTE_EVENT *ev) {
  VOICE *v = st;
  if (!ev->on) {
    if (ev->pitch == v->note) {
      v->env.target = 0.0f;
      v->note = -1;
    }
    return;
  }
  v->note = ev->pitch;
  if (v->use_sample) {
    udsp_sampler_note_on(&v->voice, &v->smp, ev->pitch, v->rate);
  } else {
    v->osc.inc = udsp_osc_inc_millihz(udsp_note_millihz(ev->pitch), v->rate);
    v->osc.phase = 0;
  }
  v->env.target = ev->velocity;
}

static void voice_process(void *st, float *io, uint32_t frames) {
  VOICE *v = st;
  /* silent and settled: nothing advances, as in utracker (a voice
   * resumed later starts where it stopped) */
  if (udsp_ramp_silent(&v->env)) {
    memset(io, 0, frames * 2 * sizeof(float));
    return;
  }
  if (v->use_sample) {
    /* a sample source without a sample (it didn't load) is silence */
    udsp_sampler_render(&v->voice, io, frames);
  } else {
    udsp_osc_render(&v->osc, v->mono, frames);
    for (uint32_t i = 0; i < frames; i++) {
      /* utone's bank clamps its sum: the polynomial sine's peak is a
       * hair over 1 */
      float x = v->mono[i];
      x = x > 1.0f ? 1.0f : (x < -1.0f ? -1.0f : x);
      io[i * 2] = x;
      io[i * 2 + 1] = x;
    }
  }
  udsp_ramp_stereo(&v->env, io, frames);
}

/* --- utrk.gain: utracker's gain / pan ---------------------------------
 * Its own pan law: equal power over a 3-term polynomial sine (utracker
 * has no libm), so the centre is sin_poly(pi/4) each side, not unity. */

static const DAW_PARAM_INFO GAIN_PARAMS[] = {
    {"level", "", 0.0f, 2.0f, 1.0f},
    {"pan", "", -1.0f, 1.0f, 0.0f},
};

typedef struct {
  float level, pan, gl, gr;
} GAIN;

static float sin_poly(float x) {
  const float x2 = x * x;
  return x * (1.0f - x2 * (1.0f / 6.0f) * (1.0f - x2 * (1.0f / 20.0f)));
}

static size_t gain_size(uint32_t rate) {
  (void)rate;
  return sizeof(GAIN);
}

static void gain_init(void *st, uint32_t rate, const void *data) {
  (void)st;
  (void)rate;
  (void)data;
}

static void gain_set(void *st, uint32_t id, float x) {
  GAIN *g = st;
  if (id == 0) {
    g->level = x;
  } else {
    g->pan = x;
  }
  const float theta = (g->pan + 1.0f) * 0.25f * 3.14159265f;
  g->gl = sin_poly(1.5707963f - theta) * g->level;
  g->gr = sin_poly(theta) * g->level;
}

static void gain_process(void *st, float *io, uint32_t frames) {
  GAIN *g = st;
  udsp_gain_stereo(io, frames, g->gl, g->gr);
}

/* --- udsp.svf ---------------------------------------------------------- */

static const DAW_PARAM_INFO SVF_PARAMS[] = {
    {"cutoff", "Hz", 20.0f, 18000.0f, 1000.0f},
    {"res", "", 0.0f, 0.99f, 0.3f},
    {"mode", "", 0.0f, 2.0f, 0.0f}, /* low, high, band */
};

typedef struct {
  uint32_t rate;
  float cutoff, res;
  int mode;
  UDSP_SVF svf;
} SVF;

static size_t svf_size(uint32_t rate) {
  (void)rate;
  return sizeof(SVF);
}

static void svf_init(void *st, uint32_t rate, const void *data) {
  (void)data;
  SVF *s = st;
  s->rate = rate;
  udsp_svf_reset(&s->svf);
}

static void svf_set(void *st, uint32_t id, float x) {
  SVF *s = st;
  if (id == 0) {
    s->cutoff = x;
  } else if (id == 1) {
    s->res = x;
  } else {
    s->mode = (int)x;
  }
  udsp_svf_set(&s->svf, s->cutoff, s->res, (UDSP_SVF_MODE)s->mode, s->rate);
}

static void svf_process(void *st, float *io, uint32_t frames) {
  udsp_svf_stereo(&((SVF *)st)->svf, io, frames);
}

/* --- udsp.delay -------------------------------------------------------- */

#define DELAY_MAX_MS 2000

static const DAW_PARAM_INFO DELAY_PARAMS[] = {
    {"time", "ms", 1.0f, (float)DELAY_MAX_MS, 250.0f},
    {"feedback", "", 0.0f, 0.95f, 0.4f},
    {"mix", "", 0.0f, 1.0f, 0.35f},
};

typedef struct {
  uint32_t rate, len;
  float feedback, mix;
  UDSP_DELAY d;
  float ring[]; /* DELAY_MAX_MS at the rate */
} DELAY;

static uint32_t delay_cap(uint32_t rate) {
  return (uint32_t)((uint64_t)rate * DELAY_MAX_MS / 1000u);
}

static size_t delay_size(uint32_t rate) {
  return sizeof(DELAY) +
         UDSP_DELAY_RING_FLOATS(delay_cap(rate)) * sizeof(float);
}

static void delay_init(void *st, uint32_t rate, const void *data) {
  (void)data;
  DELAY *d = st;
  d->rate = rate;
  udsp_delay_init(&d->d, d->ring, delay_cap(rate));
}

static void delay_set(void *st, uint32_t id, float x) {
  DELAY *d = st;
  if (id == 0) {
    d->len = (uint32_t)((double)x * d->rate / 1000.0);
  } else if (id == 1) {
    d->feedback = x;
  } else {
    d->mix = x;
  }
}

static void delay_process(void *st, float *io, uint32_t frames) {
  DELAY *d = st;
  udsp_delay_stereo(&d->d, io, frames, d->len, d->feedback, d->mix);
}

/* --- udsp.clip --------------------------------------------------------- */

static const DAW_PARAM_INFO CLIP_PARAMS[] = {
    {"drive", "", 1.0f, 20.0f, 3.0f},
};

static size_t clip_size(uint32_t rate) {
  (void)rate;
  return sizeof(float);
}

static void clip_init(void *st, uint32_t rate, const void *data) {
  (void)st;
  (void)rate;
  (void)data;
}

static void clip_set(void *st, uint32_t id, float x) {
  (void)id;
  *(float *)st = x;
}

static void clip_process(void *st, float *io, uint32_t frames) {
  udsp_softclip(io, (size_t)frames * 2, *(float *)st);
}

/* --- racks ------------------------------------------------------------- */

static const DAW_PARAM_INFO RACK_PARAMS[] = {
    {"selector", "", 0.0f, 127.0f, 0.0f},
};

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

static const DAW_DEVICE_TYPE TYPES[] = {
    {"utrk.voice", "Tracker voice", DAW_ROLE_INSTRUMENT, N(VOICE_PARAMS),
     VOICE_PARAMS, voice_size, voice_init, voice_set, voice_note,
     voice_process},
    {"utrk.gain", "Tracker gain", DAW_ROLE_EFFECT, N(GAIN_PARAMS), GAIN_PARAMS,
     gain_size, gain_init, gain_set, NULL, gain_process},
    {"udsp.svf", "Filter", DAW_ROLE_EFFECT, N(SVF_PARAMS), SVF_PARAMS, svf_size,
     svf_init, svf_set, NULL, svf_process},
    {"udsp.delay", "Delay", DAW_ROLE_EFFECT, N(DELAY_PARAMS), DELAY_PARAMS,
     delay_size, delay_init, delay_set, NULL, delay_process},
    {"udsp.clip", "Saturator", DAW_ROLE_EFFECT, N(CLIP_PARAMS), CLIP_PARAMS,
     clip_size, clip_init, clip_set, NULL, clip_process},
    {DAW_INSTRUMENT_RACK, "Instrument Rack", DAW_ROLE_RACK, N(RACK_PARAMS),
     RACK_PARAMS, NULL, NULL, NULL, NULL, NULL},
    {DAW_EFFECT_RACK, "Audio Effect Rack", DAW_ROLE_RACK, N(RACK_PARAMS),
     RACK_PARAMS, NULL, NULL, NULL, NULL, NULL},
};

const DAW_DEVICE_TYPE *daw_device_type(const char *id) {
  for (uint32_t i = 0; id && i < N(TYPES); i++) {
    if (strcmp(TYPES[i].id, id) == 0) {
      return &TYPES[i];
    }
  }
  return NULL;
}

const DAW_DEVICE_TYPE *daw_device_type_at(size_t i) {
  return i < N(TYPES) ? &TYPES[i] : NULL;
}
