/* The drum rack (plan.c's play notes and choke groups, model.c's pads,
 * folder.c's kit into a rack): a pad plays its note as C3, a choke group
 * stops its other pads and nothing else, zones inside a pad see the
 * note it plays, and a kit folder becomes a rack that plays. */

#define _DEFAULT_SOURCE

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/instruments/sampler_device.h"
#include "engine/plan/plan.h"
#include "import/folder.h"
#include "rt_guard.h"
#include "wav_fixture.h"

#define RATE 48000

static DAW_PROJECT *P;

/* a pad's keymap: a sine at hz rooted on C3 (a one-shot, a second) */
static DAW_KEYMAP *tone(double hz, float level) {
  float *frame = malloc(RATE * sizeof(float));
  for (int i = 0; i < RATE; i++) {
    frame[i] = level * (float)sin(2.0 * M_PI * hz * i / RATE);
  }

  DAW_KEYMAP *keymap = daw_keymap_add(P, "tone");
  DAW_REGION *region =
      daw_keymap_region(keymap, daw_sample_add(P, "t", frame, RATE, RATE, 1));

  region->root = 60;
  region->loop_mode = DAW_LOOP_ONE_SHOT;
  return keymap;
}

static DAW_CHAIN *pad(DAW_DEVICE *rack, uint8_t note, double hz,
                      uint32_t choke) {
  DAW_CHAIN *pad_chain = daw_rack_add_pad(rack, "pad", note);
  DAW_DEVICE *sampler = daw_chain_add(pad_chain, "daw.sampler");

  sampler->data = tone(hz, 0.5f);
  daw_device_set(sampler, "velocity", 0.0f);
  pad_chain->choke = choke;

  return pad_chain;
}

static float g_sound[2 * RATE];

/* frames of the plan into g_x from at, notes on at the start */
static void run(DAW_PLAN *plan, uint32_t at, uint32_t frames) {
  DAW_TRANSPORT transport = {RATE, 1, 0, 0.0, 120.0, 4, 0, 0,
                             0,    0, 4, 0.0, NULL,  0, 0};
  for (uint32_t done = 0; done < frames; done += 256) {
    uint32_t part = frames - done < 256 ? frames - done : 256;
    daw_rt_guarded = 1;
    daw_plan_process(plan, g_sound + 2 * (at + done), part, &transport);
    daw_rt_guarded = 0;
  }
}

static void note(DAW_PLAN *plan, uint8_t pitch, float velocity) {
  DAW_NOTE_EVENT event = {velocity > 0.0f, pitch, velocity, 0};
  daw_rt_guarded = 1;
  daw_plan_note(plan, 0, &event);
  daw_rt_guarded = 0;
}

static double freq(uint32_t from, uint32_t to) {
  double first = -1.0;
  double last = 0.0;
  int count = 0;

  for (uint32_t i = from + 1; i < to; i++) {
    float a = g_sound[2 * (i - 1)];
    float b = g_sound[2 * i];

    if (a < 0.0f && b >= 0.0f) {
      double t = (i - 1) + a / (a - b);
      first = first < 0.0 ? t : first;
      last = t;
      count++;
    }
  }

  return count > 1 ? (count - 1) * (double)RATE / (last - first) : 0.0;
}

static float peak(uint32_t from, uint32_t to) {
  float peak = 0.0f;
  for (uint32_t i = from; i < to; i++) {
    peak = fabsf(g_sound[2 * i]) > peak ? fabsf(g_sound[2 * i]) : peak;
  }

  return peak;
}

static void test_pads(void) {
  DAW_TRACK *drums_track = daw_track_add(P, "drums", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&drums_track->chain, DAW_DRUM_RACK);

  pad(rack, 36, 200.0, 0);
  pad(rack, 38, 300.0, 0);
  pad(rack, 42, 400.0, 1); /* closed hat */
  pad(rack, 46, 500.0, 1); /* open hat */
  char err[256];
  DAW_PLAN *plan = daw_plan_build(P, NULL, err, sizeof err);

  DAW_TEST_ASSERT(plan != NULL, "a drum rack builds");
  if (!plan) {
    return;
  }

  note(plan, 36, 1.0f);
  run(plan, 0, 4800);
  DAW_TEST_ASSERT(fabs(freq(500, 4800) - 200.0) < 0.5,
                  "pad 36 plays its sample as it is: 200 Hz (the note it "
                  "gets is C3, not 36)");
  note(plan, 37, 1.0f);
  run(plan, 0, 4800);
  note(plan, 38, 1.0f);
  run(plan, 0, 9600);
  DAW_TEST_ASSERT(peak(7000, 9600) > 0.6f,
                  "37 is no pad (nothing new); 38 sounds over 36 still on");

  daw_plan_free(plan);

  /* the same hats alone, to hear the choke */
  DAW_PROJECT *keep = P;
  P = daw_project_new(RATE);
  drums_track = daw_track_add(P, "hats", DAW_TRACK_MIDI, -1);
  rack = daw_chain_add(&drums_track->chain, DAW_DRUM_RACK);
  pad(rack, 42, 400.0, 1);
  pad(rack, 46, 500.0, 1);
  pad(rack, 38, 300.0, 0);
  plan = daw_plan_build(P, NULL, err, sizeof err);
  note(plan, 46, 1.0f);
  note(plan, 38, 1.0f);
  run(plan, 0, 4800);
  note(plan, 42, 1.0f);
  run(plan, 4800, 9600);
  /* after ~10 ms: the closed hat and the snare, the open one gone */
  double s400 = 0;
  double s500 = 0;
  double s300 = 0;

  for (int i = 4800 + 960; i < 14400; i++) {
    double tt = (double)i / RATE;
    s400 += g_sound[2 * i] * sin(2.0 * M_PI * 400.0 * tt);
    s500 += g_sound[2 * i] * sin(2.0 * M_PI * 500.0 * tt);
    s300 += g_sound[2 * i] * sin(2.0 * M_PI * 300.0 * tt);
  }

  DAW_TEST_ASSERT(fabs(s500) < fabs(s400) / 100.0 &&
                      fabs(s300) > fabs(s400) / 3.0,
                  "the closed hat chokes the open one (its group), not the "
                  "snare (%.1f %.1f %.1f)",
                  s400, s500, s300);
  daw_plan_free(plan);
  daw_project_free(P);
  P = keep;
}

static void test_zone_inside(void) {
  DAW_PROJECT *keep = P;
  P = daw_project_new(RATE);
  DAW_TRACK *layers_track = daw_track_add(P, "layers", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&layers_track->chain, DAW_DRUM_RACK);
  DAW_CHAIN *layered_chain = daw_rack_add_pad(rack, "layered", 36);
  DAW_DEVICE *inner = daw_chain_add(layered_chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *at60 = daw_rack_add_chain(inner, "at C3");
  at60->key_lo = at60->key_hi = 60;
  DAW_DEVICE *sampler = daw_chain_add(at60, "daw.sampler");

  sampler->data = tone(250.0, 0.5f);
  daw_device_set(sampler, "velocity", 0.0f);
  DAW_CHAIN *at36 = daw_rack_add_chain(inner, "at 36");

  at36->key_lo = at36->key_hi = 36;
  sampler = daw_chain_add(at36, "daw.sampler");
  sampler->data = tone(350.0, 0.5f);
  char err[256];
  DAW_PLAN *plan = daw_plan_build(P, NULL, err, sizeof err);

  note(plan, 36, 1.0f);
  run(plan, 0, 4800);
  DAW_TEST_ASSERT(fabs(freq(500, 4800) - 250.0) < 0.5,
                  "inside a pad, zones see the note it plays: the C3 layer "
                  "(250 Hz), not the one keyed to 36");
  daw_plan_free(plan);
  daw_project_free(P);
  P = keep;
}

static void test_kit_folder(void) {
  char dir[] = "/tmp/daw-drum-XXXXXX";
  if (!mkdtemp(dir)) {
    return;
  }

  char path[512];
  snprintf(path, sizeof path, "%s/Kick.wav", dir);
  fx_wav(path, RATE, RATE / 2, 60.0, 0.5, -1);
  snprintf(path, sizeof path, "%s/Snare.wav", dir);
  fx_wav(path, RATE, RATE / 2, 180.0, 0.5, -1);
  snprintf(path, sizeof path, "%s/HH Closed.wav", dir);
  fx_wav(path, RATE, RATE / 2, 900.0, 0.5, -1);
  snprintf(path, sizeof path, "%s/HH Open.wav", dir);
  fx_wav(path, RATE, RATE / 2, 1100.0, 0.5, -1);
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_FOLDER folder;
  char err[256];
  int ok = daw_folder_load(project, dir, 0, &folder, err, sizeof err);
  DAW_TRACK *kit_track = daw_track_add(project, "kit", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack =
      ok ? daw_folder_add_device(&kit_track->chain, &folder) : NULL;
  DAW_TEST_ASSERT(
      rack && rack->n_chains == 4 && rack->chains[0]->key_lo == 36 &&
          rack->chains[1]->key_lo == 38 && rack->chains[2]->key_lo == 42 &&
          rack->chains[2]->choke == 1 && rack->chains[3]->key_lo == 46 &&
          rack->chains[3]->choke == 1,
      "a kit folder: a drum rack, pads in note order (36 38 42 "
      "46), the hats one choke group");
  DAW_PLAN *plan = rack ? daw_plan_build(project, NULL, err, sizeof err) : NULL;

  if (plan) {
    note(plan, 38, 1.0f);
    run(plan, 0, 9600);
    DAW_TEST_ASSERT(fabs(freq(1000, 9600) - 180.0) < 0.5,
                    "GM's snare (38) plays the snare");
    daw_plan_free(plan);
  }

  daw_folder_free(&folder);
  daw_project_free(project);

  if (daw_test_rm_rf(dir) != 0) {
    printf("left %s\n", dir);
  }
}

int main(void) {
  P = daw_project_new(RATE);
  test_pads();
  test_zone_inside();
  test_kit_folder();
  daw_project_free(P);
  DAW_TEST_ASSERT(daw_rt_violations == 0,
                  "the realtime side allocated and locked nothing (%d)",
                  (int)daw_rt_violations);

  return daw_test_summary();
}
