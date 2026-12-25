#include "daw_test.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "engine/plan/plan.h"
#include "engine/render.h"
#include "import/preset.h"
#include "rt_guard.h"

/* An effect rack's split (d10d, model.h's DAW_RACK_SPLIT_MODE): mid /
 * side and left / right giving their input back, a chain each part, the
 * chains past the parts silent; bands summing flat, a band muted taking
 * its frequencies out, a split point moved (built, and live), the bands'
 * instance kept from plan to plan; saved and read back. TONE writes the
 * rack's input: a sine left, another right. */

#define RATE 48000
#define FRAMES 9600

static float tone_l = 1000.0f, tone_r = 300.0f;

typedef struct {
  double ph[2], inc[2];
} TONE;

static size_t tone_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(TONE);
}

static void tone_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  TONE *tone = state;

  tone->ph[0] = tone->ph[1] = 0.0;
  tone->inc[0] = 6.283185307179586 * tone_l / setup->rate;
  tone->inc[1] = 6.283185307179586 * tone_r / setup->rate;
}

static void tone_set(void *state, uint32_t i, float value) {
  (void)state, (void)i, (void)value;
}

static void tone_process(void *state, const DAW_PROCESS *proc) {
  TONE *tone = state;
  for (uint32_t i = 0; i < proc->frames; i++) {
    proc->io[2 * i] = (float)(0.5 * sin(tone->ph[0]));
    proc->io[2 * i + 1] = (float)(0.25 * sin(tone->ph[1]));
    tone->ph[0] += tone->inc[0];
    tone->ph[1] += tone->inc[1];
  }
}

static const DAW_DEVICE_TYPE TONE_TYPE = {.id = "test.tone",
                                          .name = "Tone",
                                          .role = DAW_ROLE_EFFECT,
                                          .size = tone_size,
                                          .init = tone_init,
                                          .set_param = tone_set,
                                          .process = tone_process};

typedef struct {
  float s[FRAMES * 2];
} OUT;

static OUT got, want;

/* an audio track: the tone, then an effect rack of `count` empty chains split
 * by mode */
static DAW_PROJECT *project(int mode, size_t count, DAW_DEVICE **rack) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 8 * DAW_PPQN;
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_AUDIO, -1);
  daw_chain_add(&track->chain, "udsp.clip")->type = &TONE_TYPE;
  DAW_DEVICE *receive = daw_chain_add(&track->chain, DAW_EFFECT_RACK);

  receive->split = mode;
  for (size_t k = 0; k < count; k++) {
    daw_rack_add_chain(receive, "c");
  }

  *rack = receive;
  return project;
}

static void render(DAW_PROJECT *project, OUT *output) {
  DAW_RENDER render;
  char err[256];

  memset(output, 0, sizeof(*output));
  if (!daw_render_open(&render, project, 0, err, sizeof(err))) {
    printf("  render: %s\n", err);
    return;
  }

  daw_render_next(&render, output->s, FRAMES);
  daw_render_close(&render);
}

/* what the rack was given: its output with it switched off */
static void input(DAW_PROJECT *project, DAW_DEVICE *rack, OUT *output) {
  rack->bypass = 1;
  render(project, output);
  rack->bypass = 0;
}

/* the most a channel (0, 1; 2 both) differs from f(want's frame) */
static float worst(const OUT *output, int ch,
                   float (*f)(float l, float r, int c)) {
  float w = 0.0f;
  for (int i = 0; i < FRAMES; i++) {
    for (int c = 0; c < 2; c++) {
      if (ch != 2 && c != ch) {
        continue;
      }

      const float x = f(want.s[2 * i], want.s[2 * i + 1], c);
      const float diff = fabsf(output->s[2 * i + c] - x);

      w = diff > w ? diff : w;
    }
  }

  return w;
}

static float as_is(float l, float r, int c) { return c ? r : l; }
static float mid(float l, float r, int c) {
  (void)c;
  return 0.5f * (l + r);
}
static float side(float l, float r, int c) {
  return c ? -0.5f * (l - r) : 0.5f * (l - r);
}
static float zero(float l, float r, int c) {
  (void)l, (void)r, (void)c;
  return 0.0f;
}

static void test_mid_side(void) {
  DAW_DEVICE *rack;
  DAW_PROJECT *song = project(DAW_RACK_MID_SIDE, 2, &rack);

  input(song, rack, &want);
  render(song, &got);
  DAW_TEST_ASSERT(worst(&got, 2, as_is) < 1e-6f,
                  "mid / side, two empty chains: the input back (%g)",
                  (double)worst(&got, 2, as_is));
  rack->chains[1]->mixer.mute = 1;
  render(song, &got);
  DAW_TEST_ASSERT(worst(&got, 2, mid) < 1e-6f,
                  "the side muted: the mid in both channels (%g)",
                  (double)worst(&got, 2, mid));
  rack->chains[1]->mixer.mute = 0;
  rack->chains[0]->mixer.mute = 1;
  render(song, &got);
  DAW_TEST_ASSERT(worst(&got, 2, side) < 1e-6f,
                  "the mid muted: the side, the right turned over (%g)",
                  (double)worst(&got, 2, side));
  daw_project_free(song);
}

static void test_left_right(void) {
  DAW_DEVICE *rack;
  DAW_PROJECT *song = project(DAW_RACK_LEFT_RIGHT, 2, &rack);

  input(song, rack, &want);
  render(song, &got);
  DAW_TEST_ASSERT(!memcmp(&got, &want, sizeof got),
                  "left / right, two empty chains: the input, the same bits");
  rack->chains[1]->mixer.mute = 1;
  render(song, &got);
  DAW_TEST_ASSERT(worst(&got, 0, as_is) == 0.0f && worst(&got, 1, zero) == 0.0f,
                  "the right muted: the left as it was, the right silent");
  /* a chain's own devices see its channel in both: a soft clip on the
   * left's leaves the right untouched */
  daw_chain_add(rack->chains[0], "udsp.clip");
  rack->chains[1]->mixer.mute = 0;
  render(song, &got);
  DAW_TEST_ASSERT(worst(&got, 1, as_is) == 0.0f && worst(&got, 0, as_is) > 0.0f,
                  "a saturator on the left's chain: the right the same bits");
  daw_project_free(song);
}

/* the chains past the parts get nothing; whole, every chain all of it */
static void test_parts(void) {
  DAW_DEVICE *rack;
  DAW_PROJECT *song = project(DAW_RACK_MID_SIDE, 3, &rack);

  input(song, rack, &want);
  rack->chains[0]->mixer.mute = rack->chains[1]->mixer.mute = 1;
  render(song, &got);
  DAW_TEST_ASSERT(worst(&got, 2, zero) == 0.0f && daw_rack_parts(rack) == 2,
                  "mid / side, three chains: the third gets nothing");
  rack->split = DAW_RACK_WHOLE;
  render(song, &got);
  DAW_TEST_ASSERT(!memcmp(&got, &want, sizeof got) && daw_rack_parts(rack) == 3,
                  "whole: the third all of it");
  rack->split = DAW_RACK_BANDS;

  for (int k = 0; k < 3; k++) {
    daw_rack_add_chain(rack, "more");
  }

  DAW_TEST_ASSERT(daw_rack_parts(rack) == DAW_RACK_BANDS_MAX,
                  "six chains in bands: five parts");
  daw_project_free(song);
}

/* the level over the second half (settled), in dB over the input's */
static double level(const OUT *output, const OUT *in) {
  double a = 0.0;
  double b = 0.0;

  for (int i = FRAMES; i < 2 * FRAMES; i++) {
    a += (double)output->s[i] * output->s[i];
    b += (double)in->s[i] * in->s[i];
  }

  return 10.0 * log10((a + 1e-30) / (b + 1e-30));
}

static void tone(float hz) { tone_l = tone_r = hz; }

static void test_bands(void) {
  static const float HZ[] = {60.0f, 1000.0f, 8000.0f};
  DAW_DEVICE *rack;
  DAW_PROJECT *song = project(DAW_RACK_BANDS, 3, &rack);
  double flat = 0.0;
  double notch[3];

  for (int k = 0; k < 3; k++) {
    tone(HZ[k]);
    input(song, rack, &want);
    render(song, &got);
    const double l = fabs(level(&got, &want));

    flat = l > flat ? l : flat;
    rack->chains[1]->mixer.mute = 1;
    render(song, &got);
    notch[k] = level(&got, &want);
    rack->chains[1]->mixer.mute = 0;
  }

  DAW_TEST_ASSERT(flat < 0.05, "three bands sum flat: 60 Hz, 1k, 8k (%.4f dB)",
                  flat);
  DAW_TEST_ASSERT(notch[1] < -30.0 && fabs(notch[0]) < 1.0 &&
                      fabs(notch[2]) < 1.0,
                  "the middle band muted: 1k out (%.1f dB), 60 Hz and 8k "
                  "kept (%.2f, %.2f)",
                  notch[1], notch[0], notch[2]);
  /* the high split down under 1k: it's the high band's now */
  daw_device_set(rack, "split 2", 500.0f);
  tone(1000.0f);
  input(song, rack, &want);
  rack->chains[1]->mixer.mute = 1;
  render(song, &got);
  const double moved = level(&got, &want);

  DAW_TEST_ASSERT(fabs(moved) < 1.0,
                  "split 2 at 500 Hz: 1k in the high band, kept (%.2f dB)",
                  moved);
  /* five bands from five chains */
  rack->chains[1]->mixer.mute = 0;
  daw_device_set(rack, "split 2", 2500.0f);
  daw_rack_add_chain(rack, "c");
  daw_rack_add_chain(rack, "c");
  flat = 0.0;

  for (int k = 0; k < 3; k++) {
    tone(HZ[k]);
    input(song, rack, &want);
    render(song, &got);
    const double l = fabs(level(&got, &want));

    flat = l > flat ? l : flat;
  }

  DAW_TEST_ASSERT(flat < 0.05, "five bands sum flat too (%.4f dB)", flat);
  daw_project_free(song);
}

/* bands at 12 dB (LFOTool's split): two at 500 Hz -- an octave under,
 * the low band 1 / (1 + w^2) (-1.94 dB) and the high -13.98, summed flat */
static void test_bands_12(void) {
  DAW_DEVICE *rack;
  DAW_PROJECT *song = project(DAW_RACK_BANDS_12, 2, &rack);

  daw_device_set(rack, "split 1", 500.0f);
  tone(250.0f);
  input(song, rack, &want);
  render(song, &got);
  const double sum = level(&got, &want);

  rack->chains[1]->mixer.mute = 1;
  render(song, &got);
  const double low = level(&got, &want);

  rack->chains[1]->mixer.mute = 0;
  rack->chains[0]->mixer.mute = 1;
  render(song, &got);
  const double high = level(&got, &want);
  DAW_TEST_ASSERT(fabs(sum) < 0.01 && fabs(low + 1.938) < 0.02 &&
                      fabs(high + 13.979) < 0.05,
                  "250 Hz: summed flat (%.4f dB), the low %.3f, the high %.3f",
                  sum, low, high);
  char *text = daw_preset_text(rack);
  char err[256];
  DAW_DEVICE *back = text ? daw_preset_build(song, &song->tracks[0]->chain, 2,
                                             text, 0, err, sizeof err)
                          : NULL;

  DAW_TEST_ASSERT(text && strstr(text, "\"split\": \"bands_12\"") && back &&
                      back->split == DAW_RACK_BANDS_12 &&
                      daw_rack_parts(back) == 2,
                  "saved as \"bands_12\", read back");
  free(text);
  daw_project_free(song);
}

/* bands at linear phase (Kilohearts' Multipass): two at 500 Hz -- an
 * octave under, the low band Linkwitz-Riley's 1 / (1 + w^4) (-0.53 dB)
 * and the high w^4 / (1 + w^4) (-24.6), in phase: their sum the input
 * itself, 784 frames late (the plan aligns it) */
static void test_bands_linear(void) {
  DAW_DEVICE *rack;
  DAW_PROJECT *song = project(DAW_RACK_BANDS_LINEAR, 2, &rack);

  daw_device_set(rack, "split 1", 500.0f);
  tone(250.0f);
  input(song, rack, &want);
  render(song, &got);
  const float sum = worst(&got, 2, as_is);
  char err[256];
  DAW_PLAN *plan = daw_plan_build(song, NULL, err, sizeof err);
  const int64_t lat = plan ? daw_plan_latency(plan) : -1;

  daw_plan_free(plan);
  rack->chains[1]->mixer.mute = 1;
  render(song, &got);
  const double low = level(&got, &want);

  rack->chains[1]->mixer.mute = 0;
  rack->chains[0]->mixer.mute = 1;
  render(song, &got);
  const double high = level(&got, &want);

  rack->chains[0]->mixer.mute = 0;
  DAW_TEST_ASSERT(sum < 1e-5f && lat == 784,
                  "summed: the input itself (%g off), %lld frames late", sum,
                  (long long)lat);
  DAW_TEST_ASSERT(fabs(low + 0.527) < 0.02 && fabs(high + 24.6) < 0.3,
                  "250 Hz: the low band %.3f dB, the high %.2f", low, high);
  char *text = daw_preset_text(rack);
  DAW_DEVICE *back = text ? daw_preset_build(song, &song->tracks[0]->chain, 2,
                                             text, 0, err, sizeof err)
                          : NULL;

  DAW_TEST_ASSERT(text && strstr(text, "\"split\": \"bands_linear\"") && back &&
                      back->split == DAW_RACK_BANDS_LINEAR &&
                      daw_rack_parts(back) == 2,
                  "saved as \"bands_linear\", read back");
  free(text);
  daw_project_free(song);
}

/* a split point moved on a running plan glides there; a rebuild keeps
 * the bands' instance */
static void test_live(void) {
  DAW_DEVICE *rack;
  tone(1000.0f);
  DAW_PROJECT *song = project(DAW_RACK_BANDS, 3, &rack);
  rack->chains[1]->mixer.mute = 1;
  char err[256];
  DAW_PLAN *plan = daw_plan_build(song, NULL, err, sizeof err);

  DAW_TEST_ASSERT(plan != NULL, "built (%s)", plan ? "" : err);
  if (!plan) {
    daw_project_free(song);
    return;
  }

  DAW_TRANSPORT transport;
  daw_transport_at(&transport, &song->tempo, song->rate, 0, 1);

  static float out[1024 * 2];
  double before = 0.0;
  double after = 0.0;

  daw_rt_guarded = 1;
  daw_plan_start(plan);

  for (int b = 0; b < 8; b++) {
    daw_plan_process(plan, out, 1024, &transport);
  }

  for (int i = 0; i < 2048; i++) {
    before += (double)out[i] * out[i];
  }

  const int took = daw_plan_param(plan, rack->id, DAW_RACK_SPLIT(1), 500.0f) &&
                   !daw_plan_param(plan, rack->id, DAW_RACK_ALL_FX, 1.0f);
  for (int b = 0; b < 8; b++) {
    daw_plan_process(plan, out, 1024, &transport);
  }

  daw_rt_guarded = 0;
  for (int i = 0; i < 2048; i++) {
    after += (double)out[i] * out[i];
  }

  DAW_TEST_ASSERT(took, "the rack's split point taken, past them not");
  DAW_TEST_ASSERT(after > 1000.0 * before && after > 100.0,
                  "1k muted with the middle band, back once split 2 is at "
                  "500 Hz (%.3g -> %.3g)",
                  before, after);
  DAW_TEST_ASSERT(daw_rt_violations == 0, "no allocation or lock (%d)",
                  daw_rt_violations);
  rack->params[DAW_RACK_SPLIT(1)] = 500.0f;
  DAW_PLAN *next = daw_plan_build(song, plan, err, sizeof err);

  DAW_TEST_ASSERT(
      next && daw_plan_kept(next) == 3,
      "built again: the tone, the bands and the rack's mix kept (%zu)",
      next ? daw_plan_kept(next) : 0);
  daw_plan_free(plan);
  daw_plan_free(next);
  daw_project_free(song);
}

static void test_saved(void) {
  DAW_DEVICE *rack;
  DAW_PROJECT *song = project(DAW_RACK_BANDS, 3, &rack);
  daw_device_set(rack, "split 1", 300.0f);
  char *text = daw_preset_text(rack);
  char err[256];
  DAW_DEVICE *back = text ? daw_preset_build(song, &song->tracks[0]->chain, 2,
                                             text, 0, err, sizeof err)
                          : NULL;

  DAW_TEST_ASSERT(text && strstr(text, "\"split\": \"bands\"") && back &&
                      back->split == DAW_RACK_BANDS && back->n_chains == 3 &&
                      back->params[DAW_RACK_SPLIT(0)] == 300.0f,
                  "saved as \"bands\", read back with its split point");
  free(text);
  rack->split = DAW_RACK_WHOLE;
  text = daw_preset_text(rack);
  DAW_TEST_ASSERT(text && !strstr(text, "\"split\""), "whole: nothing written");
  free(text);
  rack->split = DAW_RACK_LEFT_RIGHT;
  text = daw_preset_text(rack);
  back = text ? daw_preset_build(song, &song->tracks[0]->chain, 3, text, 0, err,
                                 sizeof err)
              : NULL;
  DAW_TEST_ASSERT(back && back->split == DAW_RACK_LEFT_RIGHT,
                  "left / right read back");
  free(text);
  daw_project_free(song);
}

/* the last of `count` blocks of `plan`'s output into out (1024 frames) */
static void blocks(DAW_PLAN *plan, DAW_TRANSPORT *transport, int count,
                   float *out) {
  for (int b = 0; b < count; b++) {
    daw_plan_process(plan, out, 1024, transport);
  }
}

/* a rack's dry through its chain's band split (dry_bands, Kilohearts'
 * Multipass): at mix 0 the split's bands summed -- what the split gives
 * with nothing in its bands, at mix 100 -- not the input; saved; a split
 * point moved live moves the dry's crossover too */
static void test_dry_bands(void) {
  DAW_DEVICE *outer;
  tone(1000.0f);
  DAW_PROJECT *song = project(DAW_RACK_WHOLE, 1, &outer);
  DAW_DEVICE *in = daw_chain_add(outer->chains[0], DAW_EFFECT_RACK);

  in->split = DAW_RACK_BANDS;
  for (int k = 0; k < 3; k++) {
    daw_rack_add_chain(in, "c");
  }

  daw_device_set(in, "split 1", 500.0f);
  daw_device_set(in, "split 2", 1100.0f);
  render(song, &want); /* the bands summed, all wet */
  const float ap = worst(&want, 2, zero);

  outer->params[DAW_RACK_MIX] = 0.0f;
  render(song, &got);
  const float plain = worst(&got, 2, as_is);

  outer->dry_bands = 1;
  render(song, &got);
  const float dry = worst(&got, 2, as_is);
  OUT x;
  input(song, outer, &x);

  float moved = 0.0f; /* how far the crossover's sum is from the input */
  for (int i = 0; i < 2 * FRAMES; i++) {
    const float diff = fabsf(want.s[i] - x.s[i]);
    moved = diff > moved ? diff : moved;
  }

  DAW_TEST_ASSERT(ap > 0.2f && moved > 0.1f && plain > 0.1f && dry < 1e-6f,
                  "mix 0: the input (%g off the bands' sum), with dry_bands "
                  "the bands' sum (%g off; it %g off the input)",
                  plain, dry, moved);
  char *text = daw_preset_text(outer);
  char err[256];
  DAW_DEVICE *back = text ? daw_preset_build(song, &song->tracks[0]->chain, 2,
                                             text, 0, err, sizeof err)
                          : NULL;

  DAW_TEST_ASSERT(text && strstr(text, "\"dry\": \"bands\"") && back &&
                      back->dry_bands,
                  "saved as \"dry\": \"bands\", read back");
  free(text);

  if (back) {
    daw_chain_remove(&song->tracks[0]->chain, 2);
  }

  /* split 2 moved on a running plan: the dry where a plan built there is */
  static float out_a[1024 * 2];
  static float out_b[1024 * 2];
  DAW_TRANSPORT transport;
  daw_device_set(in, "split 2", 2500.0f);
  DAW_PLAN *plan = daw_plan_build(song, NULL, err, sizeof err);
  daw_device_set(in, "split 2", 1100.0f);
  DAW_PLAN *ref = daw_plan_build(song, NULL, err, sizeof err);

  if (!plan || !ref) {
    DAW_TEST_ASSERT(0, "built (%s)", err);
    daw_plan_free(plan);
    daw_plan_free(ref);
    daw_project_free(song);

    return;
  }

  daw_transport_at(&transport, &song->tempo, song->rate, 0, 1);
  daw_plan_start(ref);
  blocks(ref, &transport, 24, out_a);
  daw_transport_at(&transport, &song->tempo, song->rate, 0, 1);
  daw_plan_start(plan);
  blocks(plan, &transport, 8, out_b);
  const int took = daw_plan_param(plan, in->id, DAW_RACK_SPLIT(1), 1100.0f);
  blocks(plan, &transport, 16, out_b);
  float off = 0.0f;

  for (int i = 0; i < 2048; i++) {
    const float diff = fabsf(out_a[i] - out_b[i]);
    off = diff > off ? diff : off;
  }

  DAW_TEST_ASSERT(took && off < 1e-3f,
                  "split 2 to 1100 Hz live: the dry as built there (%g off)",
                  off);
  daw_plan_free(plan);
  daw_plan_free(ref);
  daw_project_free(song);
}

int main(void) {
  test_dry_bands();
  test_bands_12();
  test_bands_linear();
  test_mid_side();
  test_left_right();
  test_parts();
  test_bands();
  test_live();
  test_saved();

  return daw_test_summary();
}
