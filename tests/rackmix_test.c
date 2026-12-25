#define _POSIX_C_SOURCE 200809L

#include "daw_test.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "engine/control.h"
#include "engine/plan/plan.h"
#include "engine/render.h"
#include "import/project.h"
#include "rt_guard.h"

/* An effect rack's dry / wet and gain (v4b, model.h's DAW_RACK_MIX /
 * DAW_RACK_GAIN, the plan's daw.rackmix): at their defaults the same bits
 * as a rack without them; a phase-turned chain against its dry -- gone at
 * 50 %, a quarter of it at 25 % and -6 dB; the dry aligned behind a chain
 * with latency (a compressor's lookahead); an outer rack's macro moving
 * an inner one's dry / wet; saved and read back. TONE writes the rack's
 * input: a sine left, another right. */

#define RATE 48000
#define FRAMES 9600

typedef struct {
  double ph[2];
} TONE;

static size_t tone_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(TONE);
}

static void tone_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)setup, (void)data;
  TONE *tone = state;

  tone->ph[0] = tone->ph[1] = 0.0;
}

static void tone_set(void *state, uint32_t i, float value) {
  (void)state, (void)i, (void)value;
}

static void tone_process(void *state, const DAW_PROCESS *proc) {
  TONE *tone = state;
  for (uint32_t i = 0; i < proc->frames; i++) {
    proc->io[2 * i] = (float)(0.5 * sin(tone->ph[0]));
    proc->io[2 * i + 1] = (float)(0.25 * sin(tone->ph[1]));
    tone->ph[0] += 6.283185307179586 * 1000.0 / RATE;
    tone->ph[1] += 6.283185307179586 * 300.0 / RATE;
  }
}

static const DAW_DEVICE_TYPE TONE_TYPE = {.id = "test.tone",
                                          .name = "Tone",
                                          .role = DAW_ROLE_EFFECT,
                                          .size = tone_size,
                                          .init = tone_init,
                                          .set_param = tone_set,
                                          .process = tone_process};

static float got[FRAMES * 2], want[FRAMES * 2];

/* an audio track: the tone, then an effect rack whose one chain turns
 * the phase over (after a compressor looking 1 ms ahead with latency) */
static DAW_PROJECT *project(int latency, DAW_DEVICE **rack) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 8 * DAW_PPQN;
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_AUDIO, -1);
  daw_chain_add(&track->chain, "udsp.clip")->type = &TONE_TYPE;
  DAW_DEVICE *receive = daw_chain_add(&track->chain, DAW_EFFECT_RACK);
  DAW_CHAIN *chain = daw_rack_add_chain(receive, "c");

  if (latency) {
    DAW_DEVICE *compressor = daw_chain_add(chain, "daw.compressor");
    daw_device_set(compressor, "ratio", 1);
    daw_device_set(compressor, "lookahead", 1);
  }

  DAW_DEVICE *utility = daw_chain_add(chain, "daw.utility");
  daw_device_set(utility, "phase left", 1);
  daw_device_set(utility, "phase right", 1);
  *rack = receive;

  return project;
}

static void render(DAW_PROJECT *project, float *out) {
  DAW_RENDER render;
  char err[256];

  memset(out, 0, sizeof(float) * FRAMES * 2);
  if (!daw_render_open(&render, project, 0, err, sizeof(err))) {
    printf("  render: %s\n", err);
    return;
  }

  daw_rt_guarded = 1;
  daw_render_next(&render, out, FRAMES);
  daw_rt_guarded = 0;
  daw_render_close(&render);
}

/* the most got differs from factor * want, from frame `from` on */
static float worst(float factor, int from) {
  float w = 0.0f;
  for (int i = 2 * from; i < FRAMES * 2; i++) {
    const float diff = fabsf(got[i] - factor * want[i]);
    w = diff > w ? diff : w;
  }

  return w;
}

static void test_mix(void) {
  DAW_DEVICE *rack;
  DAW_PROJECT *song = project(0, &rack);

  rack->bypass = 1;
  render(song, want);
  rack->bypass = 0;
  render(song, got);
  DAW_TEST_ASSERT(worst(-1.0f, 0) == 0.0f,
                  "at 100 %% and 0 dB: the chain's output, the same bits");
  rack->params[DAW_RACK_MIX] = 50.0f;
  render(song, got);
  DAW_TEST_ASSERT(worst(0.0f, 0) < 1e-6f,
                  "at 50 %%: the turned wet against its dry, gone (%g)",
                  (double)worst(0.0f, 0));
  rack->params[DAW_RACK_MIX] = 25.0f;
  rack->params[DAW_RACK_GAIN] = -6.0206f;
  render(song, got);
  DAW_TEST_ASSERT(worst(0.25f, 0) < 1e-5f,
                  "at 25 %% and -6 dB: a half of three quarters less a "
                  "quarter, a quarter (%g)",
                  (double)worst(0.25f, 0));
  daw_project_free(song);
}

/* the dry delayed to meet a wet the compressor's lookahead made late */
static void test_latency(void) {
  DAW_DEVICE *rack;
  DAW_PROJECT *song = project(1, &rack);

  rack->params[DAW_RACK_MIX] = 50.0f;
  render(song, got);
  float peak = 0.0f;

  for (int i = 0; i < FRAMES * 2; i++) {
    peak = fabsf(got[i]) > peak ? fabsf(got[i]) : peak;
  }

  DAW_TEST_ASSERT(peak < 1e-5f,
                  "behind a lookahead: the dry aligned, the two gone at 50 %% "
                  "(%g)",
                  (double)peak);
  daw_project_free(song);
}

/* an outer rack's macro onto the inner one's dry / wet (a Snap Heap's
 * macro on a nested Multipass' mix): at 0 the chain's turned output
 * cancelled against nothing -- dry --, at 127 halfway */
static void test_macro(void) {
  DAW_DEVICE *rack;
  DAW_PROJECT *song = project(0, &rack);
  DAW_TRACK *track = song->tracks[0];

  rack->bypass = 1;
  render(song, want);
  rack->bypass = 0;
  daw_chain_group(&track->chain, 1);
  DAW_DEVICE *outer = track->chain.devices[1];
  DAW_MACRO_MAP *mapped = daw_macro_map(song, outer, 0, rack, DAW_RACK_MIX);

  if (mapped) {
    mapped->min = 0.0f;
    mapped->max = 50.0f;
  }

  daw_control_move(song, outer, DAW_RACK_MACRO(0), 0.0f, NULL, NULL);
  render(song, got);
  const float dry = worst(1.0f, 0);

  daw_control_move(song, outer, DAW_RACK_MACRO(0), 127.0f, NULL, NULL);
  render(song, got);
  DAW_TEST_ASSERT(mapped && dry < 1e-6f && worst(0.0f, 0) < 1e-6f,
                  "an outer macro on the inner dry / wet: 0 all dry, 127 "
                  "at 50 %% (%g, %g)",
                  (double)dry, (double)worst(0.0f, 0));
  daw_project_free(song);
}

static void test_saved(void) {
  DAW_DEVICE *rack;
  DAW_PROJECT *song = project(0, &rack);

  rack->params[DAW_RACK_MIX] = 33.0f;
  rack->params[DAW_RACK_GAIN] = 3.5f;
  daw_chain_remove(&song->tracks[0]->chain, 0); /* the tone: a test's own */
  char dir[] = "/tmp/daw-rackmix-XXXXXX";
  char path[600];
  char err[256];
  char warn[256];
  int ok = mkdtemp(dir) != NULL;

  snprintf(path, sizeof path, "%s/song", dir);
  ok = ok && daw_project_save(song, path, err, sizeof err);
  snprintf(path, sizeof path, "%s/song/project.json", dir);
  DAW_PROJECT *reloaded =
      ok ? daw_project_load(path, 0, err, sizeof err, warn, sizeof warn) : NULL;
  const DAW_DEVICE *reloaded_rack =
      reloaded && reloaded->n_tracks &&
              reloaded->tracks[0]->chain.n_devices == 1
          ? reloaded->tracks[0]->chain.devices[0]
          : NULL;

  DAW_TEST_ASSERT(
      reloaded_rack && reloaded_rack->params[DAW_RACK_MIX] == 33.0f &&
          reloaded_rack->params[DAW_RACK_GAIN] == 3.5f,
      "saved and read back (%s; %g %g)", reloaded ? "read" : err,
      reloaded_rack ? (double)reloaded_rack->params[DAW_RACK_MIX] : -1.0,
      reloaded_rack ? (double)reloaded_rack->params[DAW_RACK_GAIN] : -1.0);
  daw_project_free(reloaded);
  daw_project_free(song);

  if (daw_test_rm_rf(dir) != 0) {
    printf("  %s left behind\n", dir);
  }
}

int main(void) {
  printf("rackmix_test\n");
  test_mix();
  test_latency();
  test_macro();
  test_saved();
  DAW_TEST_ASSERT(daw_rt_violations == 0, "no allocation or lock (%d)",
                  daw_rt_violations);

  return daw_test_summary();
}
