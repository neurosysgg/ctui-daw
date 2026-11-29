#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "device.h"
#include "fx/delay.h"
#include "fx/gain.h"
#include "fx/shape.h"
#include "fx/svf.h"
#include "synth/osc.h"
#include "synth/pitch.h"
#include "synth/ramp.h"
#include "synth/sampler.h"
#include "synth/smooth.h"

#include "engine/effects/bitcrush.h"
#include "engine/effects/convolver.h"
#include "engine/effects/duck.h"
#include "engine/effects/dynamics.h"
#include "engine/effects/effects.h"
#include "engine/effects/ensemble.h"
#include "engine/effects/eq3.h"
#include "engine/effects/eq8.h"
#include "engine/effects/graphiceq.h"
#include "engine/effects/imager.h"
#include "engine/effects/maximizer.h"
#include "engine/effects/mbdynamics.h"
#include "engine/effects/multiband.h"
#include "engine/effects/multifx.h"
#include "engine/effects/phaser.h"
#include "engine/effects/pitchshift.h"
#include "engine/effects/receive.h"
#include "engine/effects/reverser.h"
#include "engine/effects/shifter.h"
#include "engine/effects/transient.h"
#include "engine/effects/updown.h"
#include "engine/effects/utility.h"
#include "engine/effects/vintagecomp.h"
#include "engine/effects/vocoder.h"
#include "engine/instruments/external.h"
#include "engine/instruments/fm.h"
#include "engine/instruments/granular.h"
#include "engine/instruments/sampler_device.h"
#include "engine/instruments/synth.h"
#include "engine/midifx/midifx.h"
#include "engine/monitors/monitor.h"
#include "missing.h"
#include "model.h"
#include "modulator.h"

/* The built-in devices: c-µdsp's blocks behind the device ABI. The
 * tracker ones (utrk.*) do what utracker does, to the bit: a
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

static const char *const WAVES[] = {"sine", "square", "saw", "triangle",
                                    "noise"};
static const char *const SOURCES[] = {"oscillator", "sample"};

static const DAW_PARAM_INFO VOICE_PARAMS[] = {
    {1, "wave", "", 0.0f, (float)(UDSP_OSC_WAVES - 1), (float)UDSP_OSC_SINE,
     DAW_SCALE_LIST, WAVES, DAW_PARAM_AUTOMATE, 0, NULL},
    {2, "source", "", 0.0f, 1.0f, 0.0f, DAW_SCALE_LIST, SOURCES, 0, 0, NULL},
    {3, "root", "", 0.0f, 127.0f, 60.0f, DAW_SCALE_INT, NULL, 0, 0, NULL},
    {4, "loop", "", 0.0f, 1.0f, 0.0f, DAW_SCALE_TOGGLE, NULL, 0, 0, NULL},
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

static size_t voice_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(VOICE);
}

static void voice_init(void *st, const DAW_SETUP *setup, const void *data) {
  VOICE *v = st;
  const DAW_SAMPLE *s = data;
  v->rate = setup->rate;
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
  if (ev->on == DAW_NOTE_CHOKE) {
    v->env.target = 0.0f;
    v->note = -1;
    return;
  }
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

static void voice_render(void *st, float *io, uint32_t frames) {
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

static const DAW_SPLIT VOICE_SPLIT = {voice_set, voice_note, voice_render,
                                      NULL};

static void voice_process(void *st, const DAW_PROCESS *p) {
  daw_process_split(st, p, &VOICE_SPLIT);
}

/* its release: the ramp down after the note off */
static uint32_t voice_tail(const void *st) {
  (void)st;
  return VOICE_RAMP_FRAMES;
}

/* the parameters that glide: their smoothers' length, and the frames an
 * effect renders between coefficient updates while one is gliding */
#define SMOOTH_MS 20
#define SMOOTH_STEP 32

static uint32_t smooth_frames(uint32_t rate) { return rate * SMOOTH_MS / 1000; }

/* --- utrk.gain: utracker's gain / pan ---------------------------------
 * Its own pan law: equal power over a 3-term polynomial sine (utracker
 * has no libm), so the centre is sin_poly(pi/4) each side, not unity. */

static const DAW_PARAM_INFO GAIN_PARAMS[] = {
    {1, "level", "", 0.0f, 2.0f, 1.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE, 0, NULL},
    {2, "pan", "", -1.0f, 1.0f, 0.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE, 0, NULL},
};

/* the two channel gains glide (per sample) when level or pan moves */
typedef struct {
  float level, pan;
  UDSP_SMOOTH gl, gr;
  int live; /* playing: a change glides */
} GAIN;

static float sin_poly(float x) {
  const float x2 = x * x;
  return x * (1.0f - x2 * (1.0f / 6.0f) * (1.0f - x2 * (1.0f / 20.0f)));
}

static size_t gain_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(GAIN);
}

static void gain_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  GAIN *g = st;
  udsp_smooth_init(&g->gl, 0.0f, smooth_frames(s->rate));
  udsp_smooth_init(&g->gr, 0.0f, smooth_frames(s->rate));
}

static void gain_set(void *st, uint32_t id, float x) {
  GAIN *g = st;
  if (id == 0) {
    g->level = x;
  } else {
    g->pan = x;
  }
  const float theta = (g->pan + 1.0f) * 0.25f * 3.14159265f;
  const float gl = sin_poly(1.5707963f - theta) * g->level;
  const float gr = sin_poly(theta) * g->level;
  if (g->live) {
    udsp_smooth_to(&g->gl, gl);
    udsp_smooth_to(&g->gr, gr);
  } else {
    udsp_smooth_init(&g->gl, gl, g->gl.frames);
    udsp_smooth_init(&g->gr, gr, g->gr.frames);
  }
}

static void gain_render(void *st, float *io, uint32_t frames) {
  GAIN *g = st;
  uint32_t i = 0;
  for (; i < frames &&
         !(udsp_smooth_settled(&g->gl) && udsp_smooth_settled(&g->gr));
       i++) {
    io[2 * i] *= udsp_smooth_next(&g->gl);
    io[2 * i + 1] *= udsp_smooth_next(&g->gr);
  }
  udsp_gain_stereo(io + 2 * i, frames - i, g->gl.value, g->gr.value);
}

static const DAW_SPLIT GAIN_SPLIT = {gain_set, NULL, gain_render, NULL};

static void gain_process(void *st, const DAW_PROCESS *p) {
  ((GAIN *)st)->live = 1;
  daw_process_split(st, p, &GAIN_SPLIT);
}

/* --- udsp.svf ---------------------------------------------------------- */

static const char *const SVF_MODES[] = {"low", "high", "band"};

static const DAW_PARAM_INFO SVF_PARAMS[] = {
    {1, "cutoff", "Hz", 20.0f, 18000.0f, 1000.0f, DAW_SCALE_LOG, NULL,
     DAW_PARAM_AUTOMATE, 0, NULL},
    {2, "res", "", 0.0f, 0.99f, 0.3f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE, 0, NULL},
    {3, "mode", "", 0.0f, 2.0f, 0.0f, DAW_SCALE_LIST, SVF_MODES, 0, 0, NULL},
};

/* cutoff and resonance glide, the coefficients retuned every
 * SMOOTH_STEP frames while they do */
typedef struct {
  uint32_t rate;
  int mode, live;
  UDSP_SMOOTH cutoff, res;
  UDSP_SVF svf;
} SVF;

static size_t svf_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(SVF);
}

static void svf_init(void *st, const DAW_SETUP *setup, const void *data) {
  (void)data;
  SVF *s = st;
  s->rate = setup->rate;
  udsp_smooth_init(&s->cutoff, 1000.0f, smooth_frames(s->rate));
  udsp_smooth_init(&s->res, 0.3f, smooth_frames(s->rate));
  udsp_svf_reset(&s->svf);
}

static void svf_tune(SVF *s) {
  udsp_svf_set(&s->svf, s->cutoff.value, s->res.value, (UDSP_SVF_MODE)s->mode,
               s->rate);
}

static void svf_set(void *st, uint32_t id, float x) {
  SVF *s = st;
  UDSP_SMOOTH *sm = id == 0 ? &s->cutoff : (id == 1 ? &s->res : NULL);
  if (!sm) {
    s->mode = (int)x;
  } else if (s->live) {
    udsp_smooth_to(sm, x);
  } else {
    udsp_smooth_init(sm, x, sm->frames);
  }
  svf_tune(s);
}

static void svf_render(void *st, float *io, uint32_t frames) {
  SVF *s = st;
  while (frames &&
         !(udsp_smooth_settled(&s->cutoff) && udsp_smooth_settled(&s->res))) {
    uint32_t k = frames < SMOOTH_STEP ? frames : SMOOTH_STEP;
    udsp_smooth_skip(&s->cutoff, k);
    udsp_smooth_skip(&s->res, k);
    svf_tune(s);
    udsp_svf_stereo(&s->svf, io, k);
    io += 2 * k;
    frames -= k;
  }
  udsp_svf_stereo(&s->svf, io, frames);
}

static const DAW_SPLIT SVF_SPLIT = {svf_set, NULL, svf_render, NULL};

static void svf_process(void *st, const DAW_PROCESS *p) {
  ((SVF *)st)->live = 1;
  daw_process_split(st, p, &SVF_SPLIT);
}

/* --- udsp.delay -------------------------------------------------------- */

#define DELAY_MAX_MS 2000

static const DAW_PARAM_INFO DELAY_PARAMS[] = {
    {1, "time", "ms", 1.0f, (float)DELAY_MAX_MS, 250.0f, DAW_SCALE_LOG, NULL,
     DAW_PARAM_AUTOMATE, 0, NULL},
    {2, "feedback", "", 0.0f, 0.95f, 0.4f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE, 0, NULL},
    {3, "mix", "", 0.0f, 1.0f, 0.35f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE, 0, NULL},
};

/* feedback and mix glide; the time jumps (a gliding delay time is a
 * pitch bend, a choice of its own) */
typedef struct {
  uint32_t rate, len;
  int live;
  UDSP_SMOOTH feedback, mix;
  UDSP_DELAY d;
  float ring[]; /* DELAY_MAX_MS at the rate */
} DELAY;

static uint32_t delay_cap(uint32_t rate) {
  return (uint32_t)((uint64_t)rate * DELAY_MAX_MS / 1000u);
}

static size_t delay_size(const DAW_SETUP *s) {
  return sizeof(DELAY) +
         UDSP_DELAY_RING_FLOATS(delay_cap(s->rate)) * sizeof(float);
}

static void delay_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  DELAY *d = st;
  d->rate = s->rate;
  udsp_smooth_init(&d->feedback, 0.4f, smooth_frames(s->rate));
  udsp_smooth_init(&d->mix, 0.35f, smooth_frames(s->rate));
  udsp_delay_init(&d->d, d->ring, delay_cap(s->rate));
}

static void delay_set(void *st, uint32_t id, float x) {
  DELAY *d = st;
  UDSP_SMOOTH *sm = id == 1 ? &d->feedback : (id == 2 ? &d->mix : NULL);
  if (!sm) {
    d->len = (uint32_t)((double)x * d->rate / 1000.0);
  } else if (d->live) {
    udsp_smooth_to(sm, x);
  } else {
    udsp_smooth_init(sm, x, sm->frames);
  }
}

static void delay_render(void *st, float *io, uint32_t frames) {
  DELAY *d = st;
  while (frames &&
         !(udsp_smooth_settled(&d->feedback) && udsp_smooth_settled(&d->mix))) {
    uint32_t k = frames < SMOOTH_STEP ? frames : SMOOTH_STEP;
    udsp_smooth_skip(&d->feedback, k);
    udsp_smooth_skip(&d->mix, k);
    udsp_delay_stereo(&d->d, io, k, d->len, d->feedback.value, d->mix.value);
    io += 2 * k;
    frames -= k;
  }
  udsp_delay_stereo(&d->d, io, frames, d->len, d->feedback.value, d->mix.value);
}

static const DAW_SPLIT DELAY_SPLIT = {delay_set, NULL, delay_render, NULL};

static void delay_process(void *st, const DAW_PROCESS *p) {
  ((DELAY *)st)->live = 1;
  daw_process_split(st, p, &DELAY_SPLIT);
}

/* the repeats, until feedback 0.95 has taken them 60 dB down */
static uint32_t delay_tail(const void *st) {
  const DELAY *d = st;
  const float fb = d->feedback.target;
  if (fb <= 0.0f || d->len == 0) {
    return d->len;
  }
  double repeats = -3.0 / log10(fb);
  return (uint32_t)((repeats + 1.0) * d->len);
}

/* --- udsp.clip --------------------------------------------------------- */

static const DAW_PARAM_INFO CLIP_PARAMS[] = {
    {1, "drive", "", 1.0f, 20.0f, 3.0f, DAW_SCALE_LOG, NULL, DAW_PARAM_AUTOMATE,
     0, NULL},
};

typedef struct {
  int live;
  UDSP_SMOOTH drive;
} CLIP;

static size_t clip_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(CLIP);
}

static void clip_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  udsp_smooth_init(&((CLIP *)st)->drive, 3.0f, smooth_frames(s->rate));
}

static void clip_set(void *st, uint32_t id, float x) {
  (void)id;
  CLIP *c = st;
  if (c->live) {
    udsp_smooth_to(&c->drive, x);
  } else {
    udsp_smooth_init(&c->drive, x, c->drive.frames);
  }
}

static void clip_render(void *st, float *io, uint32_t frames) {
  CLIP *c = st;
  while (frames && !udsp_smooth_settled(&c->drive)) {
    uint32_t k = frames < SMOOTH_STEP ? frames : SMOOTH_STEP;
    udsp_smooth_skip(&c->drive, k);
    udsp_softclip(io, (size_t)k * 2, c->drive.value);
    io += 2 * k;
    frames -= k;
  }
  udsp_softclip(io, (size_t)frames * 2, c->drive.value);
}

static const DAW_SPLIT CLIP_SPLIT = {clip_set, NULL, clip_render, NULL};

static void clip_process(void *st, const DAW_PROCESS *p) {
  ((CLIP *)st)->live = 1;
  daw_process_split(st, p, &CLIP_SPLIT);
}

/* --- racks ------------------------------------------------------------- */

/* the selector, then the macros (model.h's DAW_RACK_MACRO): 0..127
 * like Ableton's, continuous (a 14-bit controller's steps get through) */
#define MACRO(k)                                                               \
  {                                                                            \
      1 + (k),                                                                 \
      "macro " #k,                                                             \
      "",                                                                      \
      0.0f,                                                                    \
      127.0f,                                                                  \
      0.0f,                                                                    \
      DAW_SCALE_LINEAR,                                                        \
      NULL,                                                                    \
      DAW_PARAM_AUTOMATE,                                                      \
      0,                                                                       \
      "Macro " #k}
#define RACK_COMMON                                                            \
  {1,    "selector",         "", 0.0f, 127.0f, 0.0f, DAW_SCALE_INT,            \
   NULL, DAW_PARAM_AUTOMATE, 0,  NULL},                                        \
      MACRO(1), MACRO(2), MACRO(3), MACRO(4), MACRO(5), MACRO(6), MACRO(7),    \
      MACRO(8)
/* an effect rack's split points after them (d10d: model.h's
 * DAW_RACK_SPLIT), shown only while it splits into bands; the other
 * racks hold them hidden (the modulators' indices the same in all) */
#define SPLIT(k, hz)                                                           \
  {                                                                            \
      10 + (k),           "split " #k, "Hz",          20.0f,                   \
      20000.0f,           hz,          DAW_SCALE_LOG, NULL,                    \
      DAW_PARAM_AUTOMATE, 0,           "Split " #k}
#define NO_SPLIT(k)                                                            \
  {10 + (k), "split " #k,      "Hz", 20.0f, 20000.0f, 1000.0f, DAW_SCALE_LOG,  \
   NULL,     DAW_PARAM_HIDDEN, 0,    NULL}
/* the modulators after them (d13: model.h's DAW_RACK_MOD), ids 100 + 16
 * per modulator (the envelope's slopes took the last of that room: more
 * fields want ids of their own past 228), a group each after the
 * macros' (the rack's strip: layout.c shows a modulator in use); its kind
 * isn't automated (a slot in use or not) */
#define MA (DAW_PARAM_AUTOMATE | DAW_PARAM_EDITOR)
/* an LFO's drawn shape's points (model.h's DAW_MOD_POINTS): ids 1000 +
 * 100 per modulator, the count's first, then x, y, curve each */
#define MOD_POINT(k, i)                                                        \
  {1000 + 100 * (k) + 3 * (i) - 2,                                             \
   "mod " #k " p" #i " x",                                                     \
   "",                                                                         \
   0.0f,                                                                       \
   1.0f,                                                                       \
   0.0f,                                                                       \
   DAW_SCALE_LINEAR,                                                           \
   NULL,                                                                       \
   DAW_PARAM_EDITOR,                                                           \
   k,                                                                          \
   NULL},                                                                      \
      {1000 + 100 * (k) + 3 * (i) - 1,                                         \
       "mod " #k " p" #i " y",                                                 \
       "",                                                                     \
       -1.0f,                                                                  \
       1.0f,                                                                   \
       0.0f,                                                                   \
       DAW_SCALE_LINEAR,                                                       \
       NULL,                                                                   \
       DAW_PARAM_EDITOR,                                                       \
       k,                                                                      \
       NULL},                                                                  \
  {                                                                            \
    1000 + 100 * (k) + 3 * (i), "mod " #k " p" #i " curve", "", -1.0f, 1.0f,   \
        0.0f, DAW_SCALE_LINEAR, NULL, DAW_PARAM_EDITOR, k, NULL                \
  }
#define MOD_POINTS(k)                                                          \
  {1000 + 100 * (k),                                                           \
   "mod " #k " points",                                                        \
   "",                                                                         \
   0.0f,                                                                       \
   DAW_MOD_MAX_POINTS,                                                         \
   0.0f,                                                                       \
   DAW_SCALE_INT,                                                              \
   NULL,                                                                       \
   DAW_PARAM_EDITOR,                                                           \
   k,                                                                          \
   NULL},                                                                      \
      MOD_POINT(k, 1), MOD_POINT(k, 2), MOD_POINT(k, 3), MOD_POINT(k, 4),      \
      MOD_POINT(k, 5), MOD_POINT(k, 6), MOD_POINT(k, 7), MOD_POINT(k, 8),      \
      MOD_POINT(k, 9), MOD_POINT(k, 10), MOD_POINT(k, 11), MOD_POINT(k, 12),   \
      MOD_POINT(k, 13), MOD_POINT(k, 14), MOD_POINT(k, 15), MOD_POINT(k, 16),  \
      MOD_POINT(k, 17), MOD_POINT(k, 18), MOD_POINT(k, 19), MOD_POINT(k, 20),  \
      MOD_POINT(k, 21), MOD_POINT(k, 22), MOD_POINT(k, 23), MOD_POINT(k, 24),  \
      MOD_POINT(k, 25), MOD_POINT(k, 26), MOD_POINT(k, 27), MOD_POINT(k, 28),  \
      MOD_POINT(k, 29), MOD_POINT(k, 30), MOD_POINT(k, 31), MOD_POINT(k, 32)
#define MODULATOR(k)                                                           \
  {84 + 16 * (k),                                                              \
   "mod " #k " kind",                                                          \
   "",                                                                         \
   0.0f,                                                                       \
   DAW_MOD_KINDS_N - 1,                                                        \
   0.0f,                                                                       \
   DAW_SCALE_LIST,                                                             \
   DAW_MOD_KIND_LABELS,                                                        \
   DAW_PARAM_EDITOR,                                                           \
   k,                                                                          \
   "Kind"},                                                                    \
      {85 + 16 * (k),                                                          \
       "mod " #k " shape",                                                     \
       "",                                                                     \
       0.0f,                                                                   \
       DAW_MOD_SHAPES_N - 1,                                                   \
       0.0f,                                                                   \
       DAW_SCALE_LIST,                                                         \
       DAW_MOD_SHAPE_LABELS,                                                   \
       MA,                                                                     \
       k,                                                                      \
       "Shape"},                                                               \
      {86 + 16 * (k), "mod " #k " rate", "Hz", 0.01f, 40.0f,                   \
       1.0f,          DAW_SCALE_LOG,     NULL, MA,    k,                       \
       "Rate"},                                                                \
      {87 + 16 * (k), "mod " #k " sync", "",   0.0f, 1.0f,                     \
       0.0f,          DAW_SCALE_TOGGLE,  NULL, MA,   k,                        \
       "Sync"},                                                                \
      {88 + 16 * (k),                                                          \
       "mod " #k " div",                                                       \
       "",                                                                     \
       0.0f,                                                                   \
       DAW_MOD_DIVS_N - 1,                                                     \
       3.0f,                                                                   \
       DAW_SCALE_LIST,                                                         \
       DAW_MOD_DIV_LABELS,                                                     \
       MA,                                                                     \
       k,                                                                      \
       "Div"},                                                                 \
      {89 + 16 * (k), "mod " #k " phase", "\xc2\xb0", 0.0f, 360.0f,            \
       0.0f,          DAW_SCALE_LINEAR,   NULL,       MA,   k,                 \
       "Phase"},                                                               \
      {90 + 16 * (k), "mod " #k " smooth", "%",  0.0f, 100.0f,                 \
       0.0f,          DAW_SCALE_LINEAR,    NULL, MA,   k,                      \
       "Smooth"},                                                              \
      {91 + 16 * (k), "mod " #k " unipolar", "",   0.0f, 1.0f,                 \
       0.0f,          DAW_SCALE_TOGGLE,      NULL, MA,   k,                    \
       "Unipol"},                                                              \
      {92 + 16 * (k), "mod " #k " attack", "ms", 0.1f, 10000.0f,               \
       10.0f,         DAW_SCALE_LOG,       NULL, MA,   k,                      \
       "Attack"},                                                              \
      {97 + 16 * (k), "mod " #k " attack slope", "",   -1.0f, 1.0f,            \
       0.0f,          DAW_SCALE_LINEAR,          NULL, MA,    k,               \
       "A slope"},                                                             \
      {93 + 16 * (k), "mod " #k " decay", "ms", 1.0f, 10000.0f,                \
       300.0f,        DAW_SCALE_LOG,      NULL, MA,   k,                       \
       "Decay"},                                                               \
      {98 + 16 * (k), "mod " #k " decay slope", "",   -1.0f, 1.0f,             \
       0.0f,          DAW_SCALE_LINEAR,         NULL, MA,    k,                \
       "D slope"},                                                             \
      {94 + 16 * (k), "mod " #k " sustain", "%",  0.0f, 100.0f,                \
       50.0f,         DAW_SCALE_LINEAR,     NULL, MA,   k,                     \
       "Sustain"},                                                             \
      {95 + 16 * (k), "mod " #k " release", "ms", 1.0f, 20000.0f,              \
       500.0f,        DAW_SCALE_LOG,        NULL, MA,   k,                     \
       "Release"},                                                             \
      {99 + 16 * (k), "mod " #k " release slope", "",   -1.0f, 1.0f,           \
       0.0f,          DAW_SCALE_LINEAR,           NULL, MA,    k,              \
       "R slope"},                                                             \
      {96 + 16 * (k),  "mod " #k " retrig",   "", 0.0f, 2.0f,    0.0f,         \
       DAW_SCALE_LIST, DAW_MOD_RETRIG_LABELS, MA, k,    "Retrig"},             \
      MOD_POINTS(k)
#define MODULATORS                                                             \
  MODULATOR(1), MODULATOR(2), MODULATOR(3), MODULATOR(4), MODULATOR(5),        \
      MODULATOR(6), MODULATOR(7), MODULATOR(8)
static const char *const RACK_GROUPS[] = {"Macros", "Mod 1", "Mod 2",
                                          "Mod 3",  "Mod 4", "Mod 5",
                                          "Mod 6",  "Mod 7", "Mod 8"};
static const DAW_PARAM_INFO RACK_PARAMS[] = {RACK_COMMON, NO_SPLIT(1),
                                             NO_SPLIT(2), NO_SPLIT(3),
                                             NO_SPLIT(4), MODULATORS};
/* an effect rack's dry / wet and gain after the modulators (v4b:
 * model.h's DAW_RACK_MIX, DAW_RACK_GAIN), in a group of their own */
static const char *const EFFECT_RACK_GROUPS[] = {
    "Macros", "Mod 1", "Mod 2", "Mod 3", "Mod 4",
    "Mod 5",  "Mod 6", "Mod 7", "Mod 8", "Mix"};
static const DAW_PARAM_INFO EFFECT_RACK_PARAMS[] = {
    RACK_COMMON,
    SPLIT(1, 120.0f),
    SPLIT(2, 2500.0f),
    SPLIT(3, 6000.0f),
    SPLIT(4, 12000.0f),
    MODULATORS,
    {2000, "dry/wet", "%", 0.0f, 100.0f, 100.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE, 9, "Dry/Wet"},
    {2001, "gain", "dB", -70.0f, 24.0f, 0.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE, 9, "Gain"},
};
_Static_assert(sizeof RACK_PARAMS / sizeof *RACK_PARAMS == DAW_RACK_ALL,
               "a rack's parameters: model.h's layout");
_Static_assert(sizeof EFFECT_RACK_PARAMS / sizeof *EFFECT_RACK_PARAMS ==
                   DAW_RACK_ALL_FX,
               "an effect rack's parameters: model.h's layout");

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

/* designated: the fields after a type's own (latency, groups, MIDI)
 * are NULL unless named */
#define TYPE(id_, name_, role_, params_, pre)                                  \
  .id = id_, .name = name_, .role = role_, .n_params = N(params_),             \
  .params = params_, .size = pre##_size, .init = pre##_init,                   \
  .set_param = pre##_set, .process = pre##_process

static const DAW_DEVICE_TYPE VOICE_TYPE = {TYPE("utrk.voice", "Tracker voice",
                                                DAW_ROLE_INSTRUMENT,
                                                VOICE_PARAMS, voice),
                                           .tail = voice_tail};
static const DAW_DEVICE_TYPE GAIN_TYPE = {
    TYPE("utrk.gain", "Tracker gain", DAW_ROLE_EFFECT, GAIN_PARAMS, gain)};
static const DAW_DEVICE_TYPE SVF_TYPE = {
    TYPE("udsp.svf", "Filter", DAW_ROLE_EFFECT, SVF_PARAMS, svf)};
static const DAW_DEVICE_TYPE DELAY_TYPE = {
    TYPE("udsp.delay", "Simple Delay", DAW_ROLE_EFFECT, DELAY_PARAMS, delay),
    .tail = delay_tail};
static const DAW_DEVICE_TYPE CLIP_TYPE = {
    TYPE("udsp.clip", "Soft Clip", DAW_ROLE_EFFECT, CLIP_PARAMS, clip)};
static const DAW_DEVICE_TYPE INSTRUMENT_RACK = {.id = DAW_INSTRUMENT_RACK,
                                                .name = "Layer Rack",
                                                .role = DAW_ROLE_RACK,
                                                .n_params = N(RACK_PARAMS),
                                                .params = RACK_PARAMS,
                                                .groups = RACK_GROUPS,
                                                .n_groups = N(RACK_GROUPS)};
static const DAW_DEVICE_TYPE DRUM_RACK = {.id = DAW_DRUM_RACK,
                                          .name = "Pad Rack",
                                          .role = DAW_ROLE_RACK,
                                          .n_params = N(RACK_PARAMS),
                                          .params = RACK_PARAMS,
                                          .groups = RACK_GROUPS,
                                          .n_groups = N(RACK_GROUPS)};
static const DAW_DEVICE_TYPE EFFECT_RACK = {.id = DAW_EFFECT_RACK,
                                            .name = "FX Rack",
                                            .role = DAW_ROLE_RACK,
                                            .n_params = N(EFFECT_RACK_PARAMS),
                                            .params = EFFECT_RACK_PARAMS,
                                            .groups = EFFECT_RACK_GROUPS,
                                            .n_groups = N(EFFECT_RACK_GROUPS)};

static const DAW_DEVICE_TYPE MIDI_RACK = {.id = DAW_MIDI_RACK,
                                          .name = "Note FX Rack",
                                          .role = DAW_ROLE_RACK,
                                          .n_params = N(RACK_PARAMS),
                                          .params = RACK_PARAMS,
                                          .groups = RACK_GROUPS,
                                          .n_groups = N(RACK_GROUPS)};

static const DAW_DEVICE_TYPE *const TYPES[] = {
    &VOICE_TYPE,
    &GAIN_TYPE,
    &SVF_TYPE,
    &DELAY_TYPE,
    &CLIP_TYPE,
    &daw_synth_type,
    &daw_fm_type,
    &daw_sampler_type,
    &daw_granular_type,
    &daw_eq8_type,
    &daw_eq3_type,
    &daw_graphiceq_type,
    &daw_compressor_type,
    &daw_gate_type,
    &daw_limiter_type,
    &daw_transient_type,
    &daw_updown_type,
    &daw_delay_type,
    &daw_chorus_type,
    &daw_ensemble_type,
    &daw_phaser_type,
    &daw_reverser_type,
    &daw_shifter_type,
    &daw_pitchshift_type,
    &daw_saturator_type,
    &daw_bitcrush_type,
    &daw_reverb_type,
    &daw_convolver_type,
    &daw_disperser_type,
    &daw_vocoder_type,
    &daw_multiband_type,
    &daw_utility_type,
    &daw_receive_type,
    &daw_duck_type,
    &daw_imager_type,
    &daw_mbdynamics_type,
    &daw_vintagecomp_type,
    &daw_maximizer_type,
    &daw_multifx_type,
    &daw_mon_loudness_type,
    &daw_mon_spectrum_type,
    &daw_mon_notes_type,
    &daw_mon_scope_type,
    &daw_mon_stereo_type,
    &daw_arp_type,
    &daw_chord_type,
    &daw_note_length_type,
    &daw_pitch_type,
    &daw_random_type,
    &daw_scale_fx_type,
    &daw_velocity_type,
    &daw_midi_out_type,
    &daw_external_type,
    &INSTRUMENT_RACK,
    &DRUM_RACK,
    &EFFECT_RACK,
    &MIDI_RACK,
    &daw_missing_type,
    &daw_missing_instrument_type,
};

/* the run-time types, the UI side's */
static const DAW_DEVICE_TYPE **runtime;
static size_t n_runtime, cap_runtime;

const DAW_DEVICE_TYPE *daw_device_type(const char *id) {
  if (!strcmp(id, "daw.serumfx")) {
    id = "daw.multifx"; /* its id before 0.1: projects saved with it */
  }
  for (uint32_t i = 0; id && i < N(TYPES); i++) {
    if (strcmp(TYPES[i]->id, id) == 0) {
      return TYPES[i];
    }
  }
  for (size_t i = 0; id && i < n_runtime; i++) {
    if (strcmp(runtime[i]->id, id) == 0) {
      return runtime[i];
    }
  }
  return NULL;
}

int daw_device_type_add(const DAW_DEVICE_TYPE *t) {
  if (daw_device_type(t->id)) {
    return 0;
  }
  if (n_runtime == cap_runtime) {
    size_t cap = cap_runtime ? cap_runtime * 2 : 16;
    const DAW_DEVICE_TYPE **r = realloc(runtime, cap * sizeof(*r));
    if (!r) {
      return 0;
    }
    runtime = r;
    cap_runtime = cap;
  }
  runtime[n_runtime++] = t;
  return 1;
}

void daw_device_type_remove(const DAW_DEVICE_TYPE *t) {
  for (size_t i = 0; i < n_runtime; i++) {
    if (runtime[i] == t) {
      memmove(&runtime[i], &runtime[i + 1],
              (n_runtime - i - 1) * sizeof(*runtime));
      n_runtime--;
      break;
    }
  }
  if (!n_runtime) {
    free(runtime);
    runtime = NULL;
    cap_runtime = 0;
  }
}

const DAW_DEVICE_TYPE *daw_device_runtime_at(size_t i) {
  return i < n_runtime ? runtime[i] : NULL;
}

static const DAW_BUS_INFO MAIN_BUS = {"Main", DAW_BUS_MAIN, 2,
                                      DAW_BUS_DEFAULT_ACTIVE};

const DAW_BUS_INFO *daw_device_inputs(const DAW_DEVICE_TYPE *t, uint32_t *n) {
  if (t->inputs) {
    *n = t->n_inputs;
    return t->inputs;
  }
  *n = t->role == DAW_ROLE_EFFECT;
  return &MAIN_BUS;
}

const DAW_BUS_INFO *daw_device_outputs(const DAW_DEVICE_TYPE *t, uint32_t *n) {
  if (t->outputs) {
    *n = t->n_outputs;
    return t->outputs;
  }
  *n = t->role != DAW_ROLE_RACK && t->role != DAW_ROLE_MIDI;
  return &MAIN_BUS;
}

int daw_type_midi(const DAW_DEVICE_TYPE *t) {
  return t->role == DAW_ROLE_MIDI || t == &MIDI_RACK;
}

int daw_type_takes_sample(const DAW_DEVICE_TYPE *t) {
  return t == &daw_convolver_type || t == &daw_granular_type;
}

const DAW_DEVICE_TYPE *daw_device_type_at(size_t i) {
  return i < N(TYPES) ? TYPES[i] : NULL;
}
