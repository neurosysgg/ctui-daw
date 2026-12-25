/* The monitors (engine/monitors/, ui/monitor.h): they leave the audio to
 * the bit wherever they sit, run under the realtime rules, and what they
 * read off known signals is right. */

#define _GNU_SOURCE
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "rt_guard.h"

#include "analysis/chroma.h"
#include "engine/effects/eq8.h"
#include "engine/effects/graphiceq.h"
#include "engine/model.h"
#include "engine/monitors/monitor.h"
#include "engine/plan/plan.h"
#include "engine/render.h"
#include "import/project.h"
#include "ui/layout.h"
#include "ui/monitor.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define RATE 48000
#define BLOCK 256
#define BEAT DAW_PPQN

/* --- the device alone ---------------------------------------------------- */

typedef struct {
  const DAW_DEVICE_TYPE *t;
  void *st;
} DEV;

static DEV dev_new(const DAW_DEVICE_TYPE *type) {
  const DAW_SETUP setup = {.rate = RATE, .max_block = BLOCK, .type = type};
  DEV dev = {type, calloc(1, type->size(&setup))};

  type->init(dev.st, &setup, NULL);
  for (uint32_t i = 0; i < type->n_params; i++) {
    type->set_param(dev.st, i, type->params[i].def);
  }

  return dev;
}

/* frames of x through it, a block at a time, under the realtime guard */
static void dev_run(DEV *dev, const float *x, size_t frames, int playing) {
  float io[2 * BLOCK];
  DAW_TRANSPORT transport = {.rate = RATE, .playing = (uint32_t)playing};

  for (size_t at = 0; at < frames; at += BLOCK) {
    const uint32_t frame_count =
        frames - at < BLOCK ? (uint32_t)(frames - at) : BLOCK;
    memcpy(io, x + 2 * at, frame_count * 2 * sizeof *io);
    const DAW_PROCESS proc = {
        .io = io, .frames = frame_count, .transport = &transport};

    daw_rt_guarded = 1;
    dev->t->process(dev->st, &proc);
    daw_rt_guarded = 0;
    DAW_TEST_ASSERT(!memcmp(io, x + 2 * at, frame_count * 2 * sizeof *io) || at,
                    "%s leaves its block alone", dev->t->id);
  }
}

static void defaults(const DAW_DEVICE_TYPE *type, float *params) {
  for (uint32_t i = 0; i < type->n_params; i++) {
    params[i] = type->params[i].def;
  }
}

/* frames of sines of notes (MIDI), each at amp, harmonics at 1/h, into an
 * interleaved buffer */
static float *tones(const int *notes, int count, int harmonics, float amp,
                    size_t frames) {
  float *x = calloc(2 * frames, sizeof *x);
  for (int k = 0; k < count; k++) {
    const double hz = 440.0 * pow(2.0, (notes[k] - 69) / 12.0);
    for (int h = 1; h <= harmonics; h++) {
      for (size_t i = 0; i < frames; i++) {
        const float value =
            amp / (float)h * (float)sin(2 * M_PI * h * hz * (double)i / RATE);
        x[2 * i] += value;
        x[2 * i + 1] += value;
      }
    }
  }

  return x;
}

/* --- in a chain: the bits ------------------------------------------------- */

static void test_every_type_is_a_monitor(void) {
  const DAW_DEVICE_TYPE *types[] = {&daw_mon_loudness_type,
                                    &daw_mon_spectrum_type, &daw_mon_notes_type,
                                    &daw_mon_scope_type, &daw_mon_stereo_type};
  for (size_t i = 0; i < 5; i++) {
    DAW_TEST_ASSERT(daw_device_type(types[i]->id) == types[i], "%s found",
                    types[i]->id);
    DAW_TEST_ASSERT(types[i]->monitor && types[i]->role == DAW_ROLE_EFFECT &&
                        !types[i]->latency && !types[i]->tail,
                    "%s: an effect, no latency, no tail", types[i]->id);
    const DAW_DEVICE_TYPE *list[DAW_UI_PICK_MAX];
    const int count = daw_ui_effects(list, DAW_UI_PICK_MAX);
    int found = 0;

    for (int k = 0; k < count; k++) {
      found |= list[k] == types[i];
    }

    DAW_TEST_ASSERT(found, "%s in the picker", types[i]->id);
  }
}

static DAW_PROJECT *song(int monitors) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);

  project->length = 4 * BEAT;
  daw_device_set(daw_chain_add(&track->chain, "utrk.voice"), "wave", 2.0f);
  daw_clip_note(daw_clip_add(track, 0, project->length), 0, 2 * BEAT, 60, 0.9f);
  static const char *const IDS[] = {"daw.mon.loudness", "daw.mon.spectrum",
                                    "daw.mon.notes", "daw.mon.scope",
                                    "daw.mon.stereo"};

  if (monitors) {
    daw_chain_add(&track->chain, IDS[0]);
  }

  daw_chain_add(&track->chain, "udsp.clip");
  DAW_DEVICE *rack = daw_chain_add(&track->chain, DAW_EFFECT_RACK);
  DAW_CHAIN *wet_chain = daw_rack_add_chain(rack, "wet");

  if (monitors) {
    daw_chain_add(wet_chain, IDS[1]);
  }

  daw_chain_add(wet_chain, "udsp.delay");
  if (monitors) {
    for (int i = 2; i < 5; i++) {
      daw_chain_add(&track->chain, IDS[i]);
    }
  }

  return project;
}

static float *render(DAW_PROJECT *project, size_t frames) {
  DAW_RENDER render;
  char err[256] = "";

  if (!daw_render_open(&render, project, 0, err, sizeof err)) {
    DAW_TEST_ASSERT(0, "render: %s", err);
    return NULL;
  }

  float *out = calloc(2 * frames, sizeof *out);
  daw_render_next(&render, out, frames);
  daw_render_close(&render);

  return out;
}

static void test_the_same_bits_with_them(void) {
  const size_t frames = RATE;
  DAW_PROJECT *plain = song(0);
  DAW_PROJECT *watched = song(1);
  float *x = render(plain, frames);
  float *y = render(watched, frames);
  float peak = 0.0f;

  for (size_t i = 0; x && i < 2 * frames; i++) {
    peak = fabsf(x[i]) > peak ? fabsf(x[i]) : peak;
  }

  DAW_TEST_ASSERT(peak > 0.01f, "the song sounds (%.3f)", (double)peak);
  DAW_TEST_ASSERT(x && y && !memcmp(x, y, 2 * frames * sizeof *x),
                  "monitors before, inside a rack and after: the same bits");
  free(x);
  free(y);
  daw_project_free(plain);
  daw_project_free(watched);
}

/* a monitor doesn't sleep: its input gone quiet, what it shows must see it */
static void test_never_asleep(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  daw_chain_add(&track->chain, "utrk.voice");
  DAW_DEVICE *mon_scope = daw_chain_add(&track->chain, "daw.mon.scope");
  char err[256] = "";
  DAW_PLAN *plan = daw_plan_build(project, NULL, err, sizeof err);

  daw_plan_sleep(plan, DAW_PLAN_SLEEP_DB);
  daw_plan_start(plan);
  float out[2 * BLOCK];
  DAW_TRANSPORT transport = {.rate = RATE, .playing = 1, .bpm = 120.0};
  const uint32_t blocks = 3 * RATE / BLOCK;

  for (uint32_t b = 0; b < blocks; b++) {
    daw_plan_process(plan, out, BLOCK, &transport);
  }

  const DAW_MON_RING *ring =
      daw_mon_ring(mon_scope->type, daw_plan_state(plan, mon_scope->id));
  DAW_TEST_ASSERT(ring &&
                      daw_mon_ring_written(ring) == (uint64_t)blocks * BLOCK,
                  "three silent seconds all seen");
  daw_plan_free(plan);
  daw_project_free(project);
}

/* --- the ring ------------------------------------------------------------- */

static void test_ring(void) {
  DEV dev = dev_new(&daw_mon_scope_type);
  float *x = malloc(2 * sizeof *x * (DAW_MON_RING_FRAMES + 1000));

  for (size_t i = 0; i < 2 * (size_t)(DAW_MON_RING_FRAMES + 1000); i++) {
    x[i] = (float)i;
  }

  const DAW_MON_RING *ring = daw_mon_ring(dev.t, dev.st);
  float got[2 * 8];

  dev_run(&dev, x, 4, 0);
  DAW_TEST_ASSERT(daw_mon_ring_read(ring, got, 8) == 4, "four written");
  DAW_TEST_ASSERT(got[0] == 0.0f && got[7] == 0.0f && got[8] == 0.0f &&
                      got[15] == 7.0f,
                  "what was never written reads silent, the newest last");
  dev_run(&dev, x + 8, DAW_MON_RING_FRAMES + 996, 0);
  DAW_TEST_ASSERT(daw_mon_ring_read(ring, got, 8) == DAW_MON_RING_FRAMES + 1000,
                  "the count runs on past the ring");
  const float last = 2.0f * (DAW_MON_RING_FRAMES + 1000) - 1.0f;

  DAW_TEST_ASSERT(got[15] == last && got[0] == last - 15.0f,
                  "round the end, in order");
  free(x);
  free(dev.st);
}

/* a reader beside the writer (TSan's): whatever it reads is a frame written */
typedef struct {
  DEV *d;
  atomic_int done;
} WRITER;

static void *writer(void *arg) {
  WRITER *w = arg;
  float io[2 * BLOCK];

  for (int b = 0; b < 4000; b++) {
    for (int i = 0; i < 2 * BLOCK; i++) {
      io[i] = 0.5f;
    }

    const DAW_PROCESS proc = {.io = io, .frames = BLOCK};
    w->d->t->process(w->d->st, &proc);
  }

  atomic_store(&w->done, 1);
  return NULL;
}

static void test_ring_threads(void) {
  DEV dev = dev_new(&daw_mon_spectrum_type);
  WRITER w = {&dev, 0};
  pthread_t th;
  pthread_create(&th, NULL, writer, &w);

  static float got[2 * 4096];
  int ok = 1;

  while (!atomic_load(&w.done)) {
    daw_mon_ring_read(daw_mon_ring(dev.t, dev.st), got, 4096);
    for (int i = 0; i < 2 * 4096; i++) {
      ok &= got[i] == 0.5f || got[i] == 0.0f;
    }
  }

  pthread_join(th, NULL);
  DAW_TEST_ASSERT(ok, "read beside the writer: only what was written");
  free(dev.st);
}

/* --- Loudness ------------------------------------------------------------- */

static void test_loudness(void) {
  enum { SECONDS = 5 };
  const size_t frames = SECONDS * RATE;
  float *x = malloc(2 * frames * sizeof *x);
  const float amp = powf(10.0f, -23.0f / 20.0f);

  for (size_t i = 0; i < frames; i++) {
    x[2 * i] = x[2 * i + 1] =
        amp * (float)sin(2 * M_PI * 1000 * (double)i / RATE);
  }

  DEV dev = dev_new(&daw_mon_loudness_type);
  DAW_MON_LOUDNESS mon_loudness;
  daw_mon_loudness_read(dev.st, &mon_loudness);
  DAW_TEST_ASSERT(isinf(mon_loudness.integrated) &&
                      isinf(mon_loudness.true_peak),
                  "nothing yet");
  dev_run(&dev, x, frames, 1);
  daw_mon_loudness_read(dev.st, &mon_loudness);
  DAW_TEST_ASSERT(fabsf(mon_loudness.momentary + 23.0f) < 0.1f, "M %.2f",
                  (double)mon_loudness.momentary);
  DAW_TEST_ASSERT(fabsf(mon_loudness.shortterm + 23.0f) < 0.1f, "S %.2f",
                  (double)mon_loudness.shortterm);
  DAW_TEST_ASSERT(fabsf(mon_loudness.integrated + 23.0f) < 0.1f, "I %.2f",
                  (double)mon_loudness.integrated);
  DAW_TEST_ASSERT(fabsf(mon_loudness.true_peak + 23.0f) < 0.1f, "TP %.2f",
                  (double)mon_loudness.true_peak);
  DAW_TEST_ASSERT(mon_loudness.range < 0.2f, "LRA %.2f",
                  (double)mon_loudness.range);

  /* M a frame's step on, not a 100 ms hop's: louder, a block on shows */
  {
    float *loud = malloc(2 * BLOCK * sizeof *loud);
    for (size_t i = 0; i < 2 * BLOCK; i++) {
      loud[i] = x[i] * 4.0f;
    }

    const float was = mon_loudness.momentary;
    dev_run(&dev, loud, BLOCK, 1);
    daw_mon_loudness_read(dev.st, &mon_loudness);
    DAW_TEST_ASSERT(mon_loudness.momentary > was + 0.05f,
                    "a block louder: M up at once (%.3f -> %.3f)", (double)was,
                    (double)mon_loudness.momentary);
    free(loud);
  }

  /* stopped, the program holds; M and S go on */
  float *quiet = calloc(2 * RATE, sizeof *quiet);
  dev_run(&dev, quiet, RATE, 0);
  daw_mon_loudness_read(dev.st, &mon_loudness);
  DAW_TEST_ASSERT(fabsf(mon_loudness.integrated + 23.0f) < 0.1f,
                  "held while stopped");
  DAW_TEST_ASSERT(mon_loudness.momentary < -60.0f ||
                      isinf(mon_loudness.momentary),
                  "M fell while stopped");

  /* played again: forgotten, then measured */
  dev_run(&dev, x, RATE, 1);
  daw_mon_loudness_read(dev.st, &mon_loudness);
  DAW_TEST_ASSERT(fabsf(mon_loudness.integrated + 23.0f) < 1.0f,
                  "measured again (%.2f)", (double)mon_loudness.integrated);
  DAW_TEST_ASSERT(mon_loudness.max_short <= -22.0f,
                  "and its maxima anew (%.1f)", (double)mon_loudness.max_short);

  daw_mon_loudness_reset(dev.st);
  dev_run(&dev, x, BLOCK, 1);
  daw_mon_loudness_read(dev.st, &mon_loudness);
  dev_run(&dev, x, 2400 * 3, 1); /* past a 100 ms hop's publishing */
  daw_mon_loudness_read(dev.st, &mon_loudness);
  DAW_TEST_ASSERT(isinf(mon_loudness.integrated) ||
                      mon_loudness.integrated > -24.0f,
                  "a reset from the screen's side taken");

  DAW_MON_VIEW *view = daw_mon_view_new(dev.t);
  float params[LM_PARAMS];

  defaults(dev.t, params);
  daw_mon_view_update(view, dev.st, params, RATE, 0.25);
  char line[64];

  daw_mon_view_line(view, params, 0, 40, line, sizeof line);
  DAW_TEST_ASSERT(strstr(line, "-23.") != NULL, "its line: %s", line);
  unsigned char rgba[4 * 64 * 32];

  daw_mon_view_paint(view, params, 0, 0, &daw_mon_colors, rgba, 64, 32);
  daw_mon_view_free(view);

  /* the history slides between its points: a step from quiet to -23
   * moves left as time goes on, before the next point is taken */
  view = daw_mon_view_new(dev.t);
  params[LM_HISTORY] = 3.0f; /* 30 points over 64 px */

  for (int i = 0; i < 70; i++) {
    /* quiet past S's 3 s, then -23 */
    dev_run(&dev, i < 60 ? quiet : x, RATE / 10, 1);
    daw_mon_view_update(view, dev.st, params, RATE, 0.1);
  }

  static unsigned char bytes[sizeof rgba];
  static unsigned char buf[sizeof rgba];

  daw_mon_view_paint(view, params, 0, 0, &daw_mon_colors, bytes, 64, 32);
  daw_mon_view_update(view, NULL, params, RATE, 0.05);
  daw_mon_view_paint(view, params, 0, 0, &daw_mon_colors, buf, 64, 32);
  /* the step's column: the first with a curve in it (the quiet's under
   * the plot's floor) */
  int step_a = -1;
  int step_b = -1;
  const DAW_MON_COLORS *colors = &daw_mon_colors;

  for (int xx = 0; xx < 64; xx++) {
    for (int yy = 0; yy < 32; yy++) {
      const size_t at = 4 * ((size_t)yy * 64 + (size_t)xx);
      for (int k = 0; k < 2; k++) {
        const unsigned char *cur = k ? buf + at : bytes + at;
        const int curve = memcmp(cur, colors->bg, 3) &&
                          memcmp(cur, colors->grid, 3) &&
                          memcmp(cur, colors->warm, 3);
        int *step = k ? &step_b : &step_a;

        *step = *step < 0 && curve ? xx : *step;
      }
    }
  }

  DAW_TEST_ASSERT(step_a > 0 && step_b > 0 && step_b < step_a,
                  "half a point on, the history's step moved left (%d -> %d)",
                  step_a, step_b);
  daw_mon_view_free(view);
  free(x);
  free(quiet);
  free(dev.st);
}

/* --- the spectrum --------------------------------------------------------- */

static void test_spectrum(void) {
  const size_t frames = 40000;
  const int a1[] = {33}; /* A0, 55 Hz: the low tier's */
  float *x = tones(a1, 1, 1, 0.5f, frames);
  const int a6[] = {93}; /* 1760 Hz: the high tier's */
  float *y = tones(a6, 1, 1, 0.5f, frames);

  for (size_t i = 0; i < 2 * frames; i++) {
    x[i] += y[i];
  }

  DEV dev = dev_new(&daw_mon_spectrum_type);
  dev_run(&dev, x, frames, 1);
  DAW_MON_VIEW *view = daw_mon_view_new(dev.t);
  float params[SP_PARAMS];

  defaults(dev.t, params);
  params[SP_TILT] = 0.0f;
  daw_mon_view_update(view, dev.st, params, RATE, 0.033);
  const float *band = daw_mon_view_bands(view);
  const int lo = daw_mon_band_at(55.0);
  const int hi = daw_mon_band_at(1760.0);

  /* a Hann window's main lobe: within half a tier's bins */
  DAW_TEST_ASSERT(fabsf(band[lo] + 6.0f) < 2.0f, "55 Hz at -6 dB (%.1f)",
                  (double)band[lo]);
  DAW_TEST_ASSERT(fabsf(band[hi] + 6.0f) < 2.0f, "1760 Hz at -6 dB (%.1f)",
                  (double)band[hi]);
  DAW_TEST_ASSERT(band[daw_mon_band_at(70.0)] < -40.0f,
                  "70 Hz, a few semitones off, clear (%.1f)",
                  (double)band[daw_mon_band_at(70.0)]);
  DAW_TEST_ASSERT(band[daw_mon_band_at(300.0)] < -60.0f, "300 Hz down (%.1f)",
                  (double)band[daw_mon_band_at(300.0)]);

  const int w = 200;
  const int h = 80;
  unsigned char *rgba = malloc(4 * (size_t)w * h);

  for (int mode = SP_BOTH; mode <= SP_WATERFALL; mode++) {
    params[SP_MODE] = (float)mode;
    memset(rgba, 0, 4 * (size_t)w * h);
    daw_mon_view_paint(view, params, 9, 2, &daw_mon_colors, rgba, w, h);
    int opaque = 1;

    for (int i = 0; i < w * h; i++) {
      opaque &= rgba[4 * i + 3] == 255;
    }

    DAW_TEST_ASSERT(opaque, "mode %d: every pixel painted", mode);
  }

  char line[300];
  daw_mon_view_line(view, params, 0, 80, line, sizeof line);
  DAW_TEST_ASSERT(strstr(line, "C1") && strstr(line, "C6"), "the ruler: %s",
                  line);
  params[SP_KEYS] = 0.0f;
  daw_mon_view_line(view, params, 0, 80, line, sizeof line);
  DAW_TEST_ASSERT(strstr(line, "1k"), "keys off, Hz: %s", line);

  /* frozen, it stays */
  params[SP_FREEZE] = 1.0f;
  const float kept = band[lo];

  daw_mon_view_update(view, NULL, params, RATE, 0.5);
  DAW_TEST_ASSERT(band[lo] == kept, "frozen");
  params[SP_FREEZE] = 0.0f;

  for (int i = 0; i < 60; i++) {
    daw_mon_view_update(view, NULL, params, RATE, 0.1);
  }

  DAW_TEST_ASSERT(band[lo] < -80.0f, "no instance: it falls away (%.1f)",
                  (double)band[lo]);
  free(rgba);
  daw_mon_view_free(view);
  free(x);
  free(y);
  free(dev.st);
}

/* g2: an EQ's tap (DAW_MON_TAP) -- nothing written unwatched; watched,
 * its output, the watch counted down to none and the writes stopping;
 * all under the realtime guard; its spectrum fed as the Spectrum's */
/* the Graphic EQ's tap, as the Parametric EQ's: nothing unwatched, its
 * output while watched */
static void test_geq_tap(void) {
  DEV dev = dev_new(&daw_graphiceq_type);
  dev.t->set_param(dev.st, GEQ_A0 + 20, 8.0f);
  DAW_MON_TAP *tap = daw_graphiceq_tap(dev.st);
  const int a6[] = {93};
  float *x = tones(a6, 1, 1, 0.5f, 8 * BLOCK);
  float io[2 * BLOCK];
  float out[2 * 4 * BLOCK];
  float got[2 * 4 * BLOCK];
  DAW_TRANSPORT transport = {.rate = RATE, .playing = 1};

  for (int pass = 0; pass < 2; pass++) {
    if (pass) {
      daw_mon_tap_watch(tap, (uint32_t)(4 * BLOCK));
    }

    for (int k = 0; k < 4; k++) {
      memcpy(io, x + 2 * (size_t)(pass * 4 + k) * BLOCK, sizeof io);
      const DAW_PROCESS proc = {
          .io = io, .frames = BLOCK, .transport = &transport};

      daw_rt_guarded = 1;
      dev.t->process(dev.st, &proc);
      daw_rt_guarded = 0;
      memcpy(out + 2 * (size_t)k * BLOCK, io, sizeof io);
    }

    if (!pass) {
      DAW_TEST_ASSERT(atomic_load(&tap->written) == 0,
                      "the Graphic EQ unwatched: nothing written");
    }
  }

  DAW_TEST_ASSERT(daw_mon_tap_read(tap, got, 4 * BLOCK) == 4 * BLOCK &&
                      !memcmp(got, out, sizeof got),
                  "watched: its output");
  free(x);
  free(dev.st);
}

static void test_eq_tap(void) {
  DEV dev = dev_new(&daw_eq8_type);
  dev.t->set_param(dev.st, EQ8_BAND(2) + EQ8_GAIN, 6.0f);
  DAW_MON_TAP *tap = daw_eq8_tap(dev.st);
  const int a6[] = {93}; /* 1760 Hz */
  const size_t frames = 4 * BLOCK;
  float *x = tones(a6, 1, 1, 0.5f, 3 * frames);
  float io[2 * BLOCK];
  float *out = calloc(2 * frames, sizeof *out);
  DAW_TRANSPORT the_transport = {.rate = RATE, .playing = 1};
  /* run frames of x from at through it: its output kept in out */
  size_t at = 0;
#define RUN()                                                                  \
  for (size_t k = 0; k < frames; k += BLOCK) {                                 \
    memcpy(io, x + 2 * (at + k), sizeof io);                                   \
    const DAW_PROCESS p = {                                                    \
        .io = io, .frames = BLOCK, .transport = &the_transport};               \
    daw_rt_guarded = 1;                                                        \
    dev.t->process(dev.st, &p);                                                \
    daw_rt_guarded = 0;                                                        \
    memcpy(out + 2 * k, io, sizeof io);                                        \
  }                                                                            \
  at += frames
  RUN();
  DAW_TEST_ASSERT(atomic_load(&tap->written) == 0,
                  "unwatched: nothing written");
  daw_mon_tap_watch(tap, (uint32_t)(3 * BLOCK));
  RUN();
  float got[2 * 4 * BLOCK];
  const uint64_t w = daw_mon_tap_read(tap, got, 3 * BLOCK);

  DAW_TEST_ASSERT(w == 3 * BLOCK && atomic_load(&tap->watch) == 0 &&
                      !memcmp(got, out, sizeof(float) * 2 * 3 * BLOCK),
                  "watched for three blocks: their output, then the watch "
                  "run out (%llu written)",
                  (unsigned long long)w);
  RUN();
  DAW_TEST_ASSERT(daw_mon_tap_read(tap, got, 4 * BLOCK) == 3 * BLOCK &&
                      got[0] == 0.0f,
                  "run out: nothing more; what was never written reads 0");
#undef RUN
  /* its spectrum: the tone at its level, 6 dB up (the third band's bell
   * isn't near it: as it came) */
  float *long_x = tones(a6, 1, 1, 0.5f, DAW_MON_TAP_FRAMES);
  DAW_MON_VIEW *view = daw_mon_view_new(&daw_mon_spectrum_type);
  daw_mon_view_feed(view, long_x, DAW_MON_TAP_FRAMES, RATE, 0.033);
  const float *band = daw_mon_view_bands(view);
  const float tilt =
      daw_mon_spectrum_type.params[SP_TILT].def * (float)log2(1760.0 / 1000.0);

  DAW_TEST_ASSERT(fabsf(band[daw_mon_band_at(1760.0)] - tilt + 6.0f) < 2.5f &&
                      band[daw_mon_band_at(300.0)] < -50.0f,
                  "fed: 1760 Hz at -6 dB and the tilt (%.1f), 300 Hz down",
                  (double)band[daw_mon_band_at(1760.0)]);
  for (int i = 0; i < 60; i++) {
    daw_mon_view_feed(view, NULL, 0, RATE, 0.1);
  }

  DAW_TEST_ASSERT(band[daw_mon_band_at(1760.0)] < -80.0f,
                  "fed silence: it falls away");
  daw_mon_view_free(view);
  free(long_x);
  free(out);
  free(x);
  free(dev.st);
}

/* --- notes ---------------------------------------------------------------- */

static void test_notes(void) {
  const size_t frames = 60000;
  /* A minor over a bass on A0: harmonics and all, the root still A0 */
  const int bass[] = {33};
  const int am[] = {57, 60, 64};
  float *x = tones(bass, 1, 6, 0.25f, frames);
  float *y = tones(am, 3, 3, 0.1f, frames);

  for (size_t i = 0; i < 2 * frames; i++) {
    x[i] += y[i];
  }

  DEV dev = dev_new(&daw_mon_notes_type);
  dev_run(&dev, x, frames, 1);
  DAW_MON_VIEW *view = daw_mon_view_new(dev.t);
  float params[NT_PARAMS];

  defaults(dev.t, params);
  for (int i = 0; i < 20; i++) {
    daw_mon_view_update(view, dev.st, params, RATE, 0.1);
  }

  DAW_MON_HEARD h;
  daw_mon_view_heard(view, &h);
  DAW_TEST_ASSERT(h.root == 33, "the root: A0 (%d)", h.root);
  DAW_TEST_ASSERT(h.chord_root == 9 && (h.chord == UDSP_CHORD_MINOR ||
                                        h.chord == UDSP_CHORD_MIN7),
                  "the chord: Am (%d, %d)", h.chord_root, h.chord);
  int has_c = 0;

  for (int i = 0; i < h.n_notes; i++) {
    has_c |= h.note[i] == 60;
    if (i) {
      DAW_TEST_ASSERT(h.note[i] > h.note[i - 1], "by rising pitch");
    }
  }

  DAW_TEST_ASSERT(has_c, "C3 among the notes");
  char line[128];

  daw_mon_view_line(view, params, 0, 60, line, sizeof line);
  DAW_TEST_ASSERT(strstr(line, "A0") && strstr(line, "Am"), "%s", line);
  daw_mon_view_line(view, params, 1, 60, line, sizeof line);
  DAW_TEST_ASSERT(strstr(line, "C3"), "%s", line);
  unsigned char rgba[4 * 120 * 40];

  daw_mon_view_paint(view, params, 9, 2, &daw_mon_colors, rgba, 120, 40);

  for (int i = 0; i < 20; i++) {
    daw_mon_view_update(view, NULL, params, RATE, 0.1);
  }

  daw_mon_view_heard(view, &h);
  DAW_TEST_ASSERT(h.root == -1 && h.n_notes == 0, "silence: nothing named");
  daw_mon_view_free(view);
  free(x);
  free(y);
  free(dev.st);
}

/* --- the scope and the vectorscope ---------------------------------------- */

static void test_scope(void) {
  const int a3[] = {57};
  float *x = tones(a3, 1, 1, 0.5f, 20000);
  DEV dev = dev_new(&daw_mon_scope_type);
  dev_run(&dev, x, 20000, 1);
  DAW_MON_VIEW *view = daw_mon_view_new(dev.t);
  float params[SC_PARAMS];

  defaults(dev.t, params);
  daw_mon_view_update(view, dev.st, params, RATE, 0.033);
  char line[80];

  daw_mon_view_line(view, params, 0, 60, line, sizeof line);
  DAW_TEST_ASSERT(strstr(line, "peak -6.0") != NULL, "%s", line);
  unsigned char rgba[4 * 100 * 40];

  params[SC_MODE] = SC_FREE;
  daw_mon_view_update(view, dev.st, params, RATE, 0.033);
  daw_mon_view_paint(view, params, 0, 0, &daw_mon_colors, rgba, 100, 40);
  int lit = 0;

  for (int i = 0; i < 100 * 40; i++) {
    lit += !memcmp(&rgba[4 * i], daw_mon_colors.accent, 3) ||
           !memcmp(&rgba[4 * i], daw_mon_colors.warm, 3);
  }

  DAW_TEST_ASSERT(lit > 100, "a trace drawn (%d)", lit);
  daw_mon_view_free(view);
  free(x);
  free(dev.st);
}

static void stereo_reads(const float *x, size_t frames,
                         DAW_MON_STEREO *mon_stereo) {
  DEV dev = dev_new(&daw_mon_stereo_type);
  DAW_MON_VIEW *view = daw_mon_view_new(dev.t);
  float params[VS_PARAMS];

  defaults(dev.t, params);
  /* a screen's ticks through the signal */
  for (size_t at = 0; at + 1600 <= frames; at += 1600) {
    dev_run(&dev, x + 2 * at, 1600, 1);
    daw_mon_view_update(view, dev.st, params, RATE, 1600.0 / RATE);
  }

  daw_mon_view_stereo(view, mon_stereo);
  unsigned char rgba[4 * 80 * 80];

  daw_mon_view_paint(view, params, 0, 0, &daw_mon_colors, rgba, 80, 80);
  daw_mon_view_free(view);
  free(dev.st);
}

static void test_stereo(void) {
  const size_t frames = 96000; /* its readings settle over 150 ms */
  const int a3[] = {57};
  float *x = tones(a3, 1, 1, 0.5f, frames);
  DAW_MON_STEREO mon_stereo;
  stereo_reads(x, frames, &mon_stereo);
  DAW_TEST_ASSERT(mon_stereo.correlation > 0.99f, "mono: correlation 1 (%.2f)",
                  (double)mon_stereo.correlation);
  DAW_TEST_ASSERT(mon_stereo.width < 0.01f, "mono: no width");

  for (size_t i = 0; i < frames; i++) {
    x[2 * i + 1] = -x[2 * i + 1];
  }

  stereo_reads(x, frames, &mon_stereo);
  DAW_TEST_ASSERT(mon_stereo.correlation < -0.99f, "out of phase: -1 (%.2f)",
                  (double)mon_stereo.correlation);

  for (size_t i = 0; i < frames; i++) {
    x[2 * i + 1] = -x[2 * i + 1] * 0.5f;
  }

  stereo_reads(x, frames, &mon_stereo);
  DAW_TEST_ASSERT(mon_stereo.balance < -5.5f && mon_stereo.balance > -6.5f,
                  "right 6 dB down: %.1f", (double)mon_stereo.balance);
  free(x);
}

/* its display settings stay with the project */
static void test_saved(void) {
  char dir[] = "/tmp/daw-monitor-XXXXXX";
  char err[256] = "";
  char warn[256] = "";
  DAW_TEST_ASSERT(mkdtemp(dir) != NULL, "a folder");
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *mon_spectrum = daw_chain_add(&track->chain, "daw.mon.spectrum");

  mon_spectrum->params[SP_MODE] = SP_WATERFALL; /* the first of them */
  mon_spectrum->params[SP_FLOOR] = -70.0f;
  DAW_TEST_ASSERT(daw_project_save(project, dir, err, sizeof err), "saved: %s",
                  err);
  DAW_PROJECT *reloaded =
      daw_project_load(dir, 0, err, sizeof err, warn, sizeof warn);

  DAW_TEST_ASSERT(reloaded != NULL, "loaded: %s", err);
  if (reloaded) {
    const DAW_DEVICE *device = reloaded->tracks[0]->chain.devices[0];
    DAW_TEST_ASSERT(device->type == &daw_mon_spectrum_type, "the type");
    DAW_TEST_ASSERT(device->params[SP_MODE] == SP_WATERFALL &&
                        device->params[SP_FLOOR] == -70.0f,
                    "its settings");
    daw_project_free(reloaded);
  }

  daw_project_free(project);
  DAW_TEST_ASSERT(daw_test_rm_rf(dir) == 0, "cleaned");
}

/* --- the file ------------------------------------------------------------ */

static void test_png(void) {
  DAW_TEST_ASSERT(daw_mon_crc32(0, "123456789", 9) == 0xcbf43926u,
                  "CRC-32's check value");
  enum { W = 300, H = 200 }; /* past one stored block */
  static unsigned char rgba[4 * W * H];

  for (size_t i = 0; i < sizeof rgba; i++) {
    rgba[i] = (unsigned char)(i * 7);
  }

  const size_t cap = daw_mon_png_size(W, H);
  unsigned char *bytes = malloc(cap);
  const size_t count = daw_mon_png(rgba, W, H, bytes);

  DAW_TEST_ASSERT(count == cap, "the size it said");
  DAW_TEST_ASSERT(!memcmp(bytes, "\x89PNG\r\n\x1a\n", 8), "the signature");
  /* the raw rows come back out of the stored blocks, in order */
  size_t at = 8 + 25 + 8 + 2;
  size_t in = 0;
  const size_t stride = 4 * W + 1;
  int ok = 1;
  int last = 0;

  while (!last) {
    last = bytes[at];
    const size_t len = (size_t)bytes[at + 1] | (size_t)bytes[at + 2] << 8;

    ok &= ((bytes[at + 1] ^ bytes[at + 3]) == 255) &&
          ((bytes[at + 2] ^ bytes[at + 4]) == 255);
    at += 5;

    for (size_t i = 0; i < len; i++, in++) {
      const size_t col = in % stride;
      ok &= bytes[at + i] == (col ? rgba[in / stride * (4 * W) + col - 1] : 0);
    }

    at += len;
  }

  DAW_TEST_ASSERT(ok && in == stride * H, "every row stored, filter 0");
  const size_t idat = 8 + 25;
  const uint32_t body = (uint32_t)bytes[idat] << 24 |
                        (uint32_t)bytes[idat + 1] << 16 |
                        (uint32_t)bytes[idat + 2] << 8 | bytes[idat + 3];
  const uint32_t crc = daw_mon_crc32(0, bytes + idat + 4, 4 + (size_t)body);
  const unsigned char *color = bytes + idat + 8 + body;

  DAW_TEST_ASSERT(((uint32_t)color[0] << 24 | (uint32_t)color[1] << 16 |
                   (uint32_t)color[2] << 8 | color[3]) == crc,
                  "IDAT's CRC");
  free(bytes);
}

/* --- the panel ------------------------------------------------------------ */

static void test_panel(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *mon_spectrum = daw_chain_add(&track->chain, "daw.mon.spectrum");
  static DAW_UI_LAYOUT layout;

  for (int rows = 1; rows <= 3; rows++) {
    daw_ui_layout(&layout, &track->chain, rows, NULL, NULL, 0, 0);
    const DAW_UI_PANEL *panel = &layout.panel[0];
    DAW_TEST_ASSERT(panel->dev == mon_spectrum && panel->n_views == 1,
                    "a view");
    const int wide = (8 + rows - 1) * DAW_UI_SLOT_W;

    DAW_TEST_ASSERT(panel->views[0].w == wide &&
                        panel->views[0].h == rows * DAW_UI_SLOT_H,
                    "%d rows: the panel's height, slots across", rows);
    DAW_TEST_ASSERT(panel->h == 2 + rows * DAW_UI_SLOT_H,
                    "the height there is");
    int clear = 1;

    for (int i = 0; i < layout.n_slots; i++) {
      clear &= layout.slot[i].col >= panel->views[0].col + wide;
    }

    DAW_TEST_ASSERT(clear && layout.n_slots == SP_PARAMS, "its knobs after it");
    const int row = panel->views[0].row + rows * DAW_UI_SLOT_H - 1;
    const int c = panel->views[0].col + wide - 1;
    const DAW_UI_HIT hit = daw_ui_hit(&layout, row, c);

    DAW_TEST_ASSERT(hit.kind == DAW_UI_HIT_PICTURE, "its far corner, a hit");
  }

  daw_project_free(project);
}

int main(void) {
  test_every_type_is_a_monitor();
  test_the_same_bits_with_them();
  test_never_asleep();
  test_ring();
  test_ring_threads();
  test_loudness();
  test_spectrum();
  test_eq_tap();
  test_geq_tap();
  test_notes();
  test_scope();
  test_stereo();
  test_saved();
  test_png();
  test_panel();
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == 0,
                  "nothing allocated or locked on the realtime side");

  return daw_test_summary();
}
