#include "daw_test.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "engine/automation.h"
#include "engine/plan/plan.h"
#include "engine/pool.h"
#include "engine/render.h"
#include "engine/stream.h"
#include "late_device.h"
#include "rt_guard.h"
#include "taker_device.h"

/* The tree: groups, mute and solo, racks with zones and the selector,
 * nested, in the order the plan sums them. Every comparison is exact:
 * gains are powers of two, so a sum through any path is the same float
 * as the single voice scaled once. */

#define FRAMES 6000
#define BEAT DAW_PPQN

typedef struct {
  float s[FRAMES * 2];
} OUT;

static DAW_PROJECT *project(void) {
  DAW_PROJECT *project = daw_project_new(48000);
  project->length = 4 * BEAT;
  return project;
}

/* a voice (a saw, so every sample differs) playing pitch from beat 0 */
static DAW_DEVICE *voice(DAW_CHAIN *chain) {
  DAW_DEVICE *voice = daw_chain_add(chain, "utrk.voice");
  daw_device_set(voice, "wave", 2.0f);
  return voice;
}

static DAW_TRACK *midi(DAW_PROJECT *project, const char *name, int parent,
                       uint8_t pitch, float velocity) {
  DAW_TRACK *track = daw_track_add(project, name, DAW_TRACK_MIDI, parent);
  voice(&track->chain);
  DAW_CLIP *clip = daw_clip_add(track, 0, project->length);

  daw_clip_note(clip, 0, 2 * BEAT, pitch, velocity);
  return track;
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

static int same(const OUT *a, const OUT *b) {
  return memcmp(a->s, b->s, sizeof(a->s)) == 0;
}

static int silent(const OUT *output) {
  for (size_t i = 0; i < FRAMES * 2; i++) {
    if (output->s[i] != 0.0f) {
      return 0;
    }
  }

  return 1;
}

/* one voice at pitch, track volume vol: what every path is held to */
static void alone(OUT *output, uint8_t pitch, float vol) {
  DAW_PROJECT *song = project();
  midi(song, "alone", -1, pitch, 1.0f)->chain.mixer.volume = vol;
  render(song, output);
  daw_project_free(song);
}

static OUT got, want, other;

static void test_empty(void) {
  DAW_PROJECT *song = project();
  render(song, &got);
  DAW_TEST_ASSERT(silent(&got), "an empty project is silence");
  daw_project_free(song);
  alone(&want, 60, 1.0f);
  DAW_TEST_ASSERT(!silent(&want), "a voice isn't");
}

static void test_groups_nest(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *group_track = daw_track_add(song, "group", DAW_TRACK_GROUP, -1);
  DAW_TRACK *inner_track = daw_track_add(song, "inner", DAW_TRACK_GROUP, 0);

  midi(song, "a", 1, 60, 1.0f)->chain.mixer.volume = 0.5f;
  group_track->chain.mixer.volume = 0.5f;
  inner_track->chain.mixer.volume = 0.5f;
  render(song, &got);
  alone(&want, 60, 0.125f);
  DAW_TEST_ASSERT(same(&got, &want),
                  "a track in two groups at 0.5 each: 0.125");
  DAW_TEST_ASSERT(daw_track_add(song, "x", DAW_TRACK_MIDI, 2) == NULL,
                  "a track can't sit in a MIDI track");
  daw_project_free(song);
}

/* each allocation of a track's add failed in turn: NULL and the project as
 * it was, or the track where it belongs (ASan: nothing freed handed back) */
static void test_track_add_fails(void) {
  long fired = 0;
  long wrong = 0;

  for (long count = 1; count < 64; count++) {
    DAW_PROJECT *song = project();
    daw_track_add(song, "group", DAW_TRACK_GROUP, -1);
    daw_track_add(song, "in", DAW_TRACK_MIDI, 0);
    daw_track_add(song, "ret", DAW_TRACK_RETURN, -1);
    const size_t had = song->n_tracks;
    daw_rt_fail_in = count;
    DAW_TRACK *new_track = daw_track_add(song, "new", DAW_TRACK_MIDI, 0);
    const int hit = daw_rt_fail_in == 0;

    daw_rt_fail_in = 0;
    if (new_track) {
      wrong += song->n_tracks != had + 1 || song->tracks[2] != new_track ||
               new_track->parent != 0 || strcmp(new_track->name, "new") != 0;
    }

    else {
      wrong += !hit || song->n_tracks != had || song->tracks[0]->parent != -1 ||
               song->tracks[1]->parent != 0 ||
               song->tracks[2]->kind != DAW_TRACK_RETURN;
    }

    fired += hit;
    daw_project_free(song);

    if (!hit) {
      break;
    }
  }

  DAW_TEST_ASSERT(fired > 0 && !wrong,
                  "a track's add out of memory: %ld allocations failed in "
                  "turn, the project as it was each time (%ld wrong)",
                  fired, wrong);
}

static void test_sum(void) {
  DAW_PROJECT *song = project();
  midi(song, "a", -1, 60, 1.0f)->chain.mixer.volume = 0.5f;
  midi(song, "b", -1, 60, 1.0f)->chain.mixer.volume = 0.5f;
  render(song, &got);
  alone(&want, 60, 1.0f);
  DAW_TEST_ASSERT(same(&got, &want), "two halves of one voice sum to it");
  daw_project_free(song);
}

static void test_mute_and_solo(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *group_track = daw_track_add(song, "group", DAW_TRACK_GROUP, -1);
  DAW_TRACK *track_a = midi(song, "a", 0, 60, 1.0f);
  DAW_TRACK *track_b = midi(song, "b", 0, 67, 1.0f);
  DAW_TRACK *track_c = midi(song, "c", -1, 72, 1.0f);

  alone(&want, 60, 1.0f);

  track_a->chain.mixer.solo = 1;
  render(song, &got);
  DAW_TEST_ASSERT(same(&got, &want),
                  "a soloed track in a group: it plays, through its group; "
                  "its sibling and the others don't");
  track_a->chain.mixer.solo = 0;

  group_track->chain.mixer.solo = 1;
  track_c->chain.mixer.mute = 1;
  track_b->chain.mixer.mute = 1;
  render(song, &got);
  DAW_TEST_ASSERT(same(&got, &want),
                  "a soloed group plays its (unmuted) children");
  group_track->chain.mixer.solo = 0;
  track_b->chain.mixer.mute = 0;

  group_track->chain.mixer.mute = 1;
  track_c->chain.mixer.mute = 0;
  render(song, &got);
  alone(&other, 72, 1.0f);
  DAW_TEST_ASSERT(same(&got, &other), "a muted group silences what's in it");
  daw_project_free(song);
}

static DAW_DEVICE *rack_track(DAW_PROJECT *project, const char *id,
                              uint8_t pitch, float velocity, DAW_TRACK **out) {
  DAW_TRACK *rack_track = daw_track_add(project, "rack", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *rack = daw_chain_add(&rack_track->chain, id);
  DAW_CLIP *clip = daw_clip_add(rack_track, 0, project->length);

  daw_clip_note(clip, 0, 2 * BEAT, pitch, velocity);
  if (out) {
    *out = rack_track;
  }

  return rack;
}

static void test_instrument_rack_zones(void) {
  DAW_PROJECT *song = project();
  DAW_DEVICE *rack = rack_track(song, DAW_INSTRUMENT_RACK, 57, 1.0f, NULL);
  DAW_CHAIN *low_chain = daw_rack_add_chain(rack, "low");
  DAW_CHAIN *high_chain = daw_rack_add_chain(rack, "high");

  voice(low_chain);
  voice(high_chain);
  low_chain->key_hi = 59;
  high_chain->key_lo = 60;
  render(song, &got);
  alone(&want, 57, 1.0f);
  DAW_TEST_ASSERT(same(&got, &want),
                  "a key split: note 57 only reaches the low chain");
  song->tracks[0]->clips[0]->notes[0].pitch = 64;
  high_chain->mixer.volume = 0.25f;
  render(song, &got);
  alone(&want, 64, 0.25f);
  DAW_TEST_ASSERT(same(&got, &want),
                  "note 64 only the high one, at its chain's volume");

  high_chain->vel_lo = 0.9f;
  song->tracks[0]->clips[0]->notes[0].velocity = 0.5f;
  render(song, &got);
  DAW_TEST_ASSERT(silent(&got), "a velocity zone above the note's: nothing");
  daw_project_free(song);
}

static void test_selector_and_chain_solo(void) {
  DAW_PROJECT *song = project();
  DAW_DEVICE *rack = rack_track(song, DAW_INSTRUMENT_RACK, 60, 1.0f, NULL);
  DAW_CHAIN *chain_a = daw_rack_add_chain(rack, "a");
  DAW_CHAIN *chain_b = daw_rack_add_chain(rack, "b");

  voice(chain_a);
  voice(chain_b);
  chain_a->sel_hi = 63.0f;
  chain_b->sel_lo = 64.0f;
  chain_b->mixer.volume = 0.5f;
  daw_device_set(rack, "selector", 100.0f);
  render(song, &got);
  alone(&want, 60, 0.5f);
  DAW_TEST_ASSERT(same(&got, &want),
                  "the selector at 100 picks the chain answering 64-127");
  daw_device_set(rack, "selector", 0.0f);
  chain_a->sel_hi = 127.0f;
  chain_b->sel_lo = 0.0f;
  chain_a->mixer.solo = 1;
  render(song, &got);
  alone(&want, 60, 1.0f);
  DAW_TEST_ASSERT(same(&got, &want),
                  "a soloed chain silences its rack's others");
  daw_project_free(song);
}

static void test_effect_rack(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track;
  DAW_DEVICE *rack = rack_track(song, DAW_EFFECT_RACK, 60, 1.0f, &track);
  /* the voice goes before the rack */
  DAW_DEVICE *device = voice(&track->chain);

  track->chain.devices[0] = device;
  track->chain.devices[1] = rack;
  DAW_CHAIN *dry_chain = daw_rack_add_chain(rack, "dry");
  DAW_CHAIN *wet_chain = daw_rack_add_chain(rack, "wet");

  dry_chain->mixer.volume = 0.5f;
  wet_chain->mixer.volume = 0.5f;
  render(song, &got);
  alone(&want, 60, 1.0f);
  DAW_TEST_ASSERT(same(&got, &want),
                  "two empty chains at 0.5 give back the input");
  daw_chain_add(wet_chain, "udsp.clip");
  render(song, &got);
  DAW_TEST_ASSERT(!same(&got, &want),
                  "a saturator on one chain changes the sum");
  wet_chain->devices[0]->bypass = 1;
  render(song, &got);
  DAW_TEST_ASSERT(same(&got, &want), "bypassed, it doesn't");
  wet_chain->mixer.mute = 1;
  render(song, &got);
  alone(&want, 60, 0.5f);
  DAW_TEST_ASSERT(same(&got, &want), "the wet chain muted: half");
  daw_project_free(song);
}

static void test_racks_nest(void) {
  DAW_PROJECT *song = project();
  DAW_DEVICE *outer = rack_track(song, DAW_INSTRUMENT_RACK, 60, 1.0f, NULL);
  DAW_CHAIN *outer_chain = daw_rack_add_chain(outer, "outer");
  DAW_DEVICE *inner = daw_chain_add(outer_chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *inner_chain = daw_rack_add_chain(inner, "inner");
  DAW_CHAIN *inner2_chain = daw_rack_add_chain(inner, "inner2");

  voice(inner_chain);
  voice(inner2_chain);
  outer_chain->mixer.volume = 0.5f;
  inner_chain->mixer.volume = 0.5f;
  inner2_chain->key_lo = 61; /* not this note */
  render(song, &got);
  alone(&want, 60, 0.25f);
  DAW_TEST_ASSERT(same(&got, &want), "a rack in a rack's chain: 0.5 * 0.5");
  char err[64];
  DAW_PLAN *plan = daw_plan_build(song, NULL, err, sizeof(err));

  DAW_TEST_ASSERT(
      plan && daw_plan_instances(plan) == 2 && daw_plan_buffers(plan) == 5,
      "two voices; master, track, outer chain, inner chains' buffers (each "
      "its own: notes/daw-threads.md p1)");
  daw_plan_free(plan);
  daw_project_free(song);
}

static void test_pan(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track = midi(song, "a", -1, 60, 1.0f);

  track->chain.mixer.pan = 1.0f;
  render(song, &got);
  alone(&want, 60, 1.0f);
  int left_quiet = 1;
  int right_same = 1;

  for (int i = 0; i < FRAMES; i++) {
    left_quiet &= fabsf(got.s[i * 2]) < 1e-6f;
    right_same &= got.s[i * 2 + 1] == want.s[i * 2 + 1];
  }

  DAW_TEST_ASSERT(left_quiet && right_same,
                  "hard right: the left silent, the right as it was");
  song->master.mixer.volume = 0.5f;
  track->chain.mixer.pan = 0.0f;
  render(song, &got);
  alone(&want, 60, 0.5f);
  DAW_TEST_ASSERT(same(&got, &want), "the master's volume scales it all");
  daw_project_free(song);
}

/* --- sidechains -----------------------------------------------------------
 * KEYED's output is its aux input (or 0.5 where it's inactive), KEYZ's
 * the input as it is: zeroes unrouted. Both put on a chain as any device
 * (a type outside the registry, swapped in). */

static const DAW_BUS_INFO KEY_BUSES[] = {
    {"Main", DAW_BUS_MAIN, 2, DAW_BUS_DEFAULT_ACTIVE},
    {"Sidechain", DAW_BUS_AUX, 2, 0},
};

static size_t key_size(const DAW_SETUP *setup) {
  (void)setup;
  return 1;
}
static void key_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)state, (void)setup, (void)data;
}
static void key_set(void *state, uint32_t i, float value) {
  (void)state, (void)i, (void)value;
}

static void keyed_process(void *state, const DAW_PROCESS *proc) {
  (void)state;
  const DAW_BUS *aux = daw_process_input(proc, 1);

  for (uint32_t i = 0; i < proc->frames * 2; i++) {
    proc->io[i] = aux ? aux->data[i] : 0.5f;
  }
}

static void keyz_process(void *state, const DAW_PROCESS *proc) {
  (void)state;
  memcpy(proc->io, proc->inputs[1].data, proc->frames * 2 * sizeof(float));
}

static const DAW_DEVICE_TYPE KEYED = {.id = "test.keyed",
                                      .name = "Keyed",
                                      .role = DAW_ROLE_EFFECT,
                                      .size = key_size,
                                      .init = key_init,
                                      .set_param = key_set,
                                      .process = keyed_process,
                                      .inputs = KEY_BUSES,
                                      .n_inputs = 2};
static const DAW_DEVICE_TYPE KEYZ = {.id = "test.keyz",
                                     .name = "Keyz",
                                     .role = DAW_ROLE_EFFECT,
                                     .size = key_size,
                                     .init = key_init,
                                     .set_param = key_set,
                                     .process = keyz_process,
                                     .inputs = KEY_BUSES,
                                     .n_inputs = 2};

static DAW_DEVICE *keyed(DAW_CHAIN *chain, const DAW_DEVICE_TYPE *type,
                         const DAW_TRACK *from, DAW_TAP tap) {
  DAW_DEVICE *udsp_clip = daw_chain_add(chain, "udsp.clip");
  udsp_clip->type = type;
  daw_device_route(udsp_clip, 1, from, tap);

  return udsp_clip;
}

/* daw.receive (session 91): another track summed in, at its gain; a muted
 * clip silent (session 91) */
static void test_receive(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track_b = daw_track_add(song, "b", DAW_TRACK_GROUP, -1);
  DAW_TRACK *track_a = midi(song, "a", -1, 60, 1.0f);
  DAW_DEVICE *receive = daw_chain_add(&track_b->chain, "daw.receive");

  DAW_TEST_ASSERT(receive &&
                      daw_device_route(receive, 1, track_a, DAW_TAP_POST_MIXER),
                  "a Receive takes a track as its source");
  render(song, &got);
  alone(&want, 60, 2.0f);
  DAW_TEST_ASSERT(same(&got, &want),
                  "a Receive on another bus: the track heard twice (FL's two "
                  "routes)");
  daw_device_set(receive, "gain", -70.0f);
  render(song, &got);
  alone(&want, 60, 1.0f);
  DAW_TEST_ASSERT(same(&got, &want), "at -70 dB: silence, the main path as is");
  daw_device_set(receive, "gain", 0.0f);
  track_a->chain.mixer.mute = 1;
  render(song, &got);
  DAW_TEST_ASSERT(silent(&got), "post mixer: its source muted, nothing");
  track_a->chain.mixer.mute = 0;
  daw_device_route(receive, 1, NULL, DAW_TAP_POST_MIXER);
  render(song, &got);
  DAW_TEST_ASSERT(same(&got, &want), "unrouted: io as it is");
  daw_project_free(song);

  song = project();
  track_a = midi(song, "a", -1, 60, 1.0f);
  track_a->clips[0]->muted = 1;
  render(song, &got);
  DAW_TEST_ASSERT(silent(&got), "a muted clip: not played");
  track_a->clips[0]->muted = 0;
  render(song, &got);
  alone(&want, 60, 1.0f);
  DAW_TEST_ASSERT(same(&got, &want), "unmuted: as before");
  daw_project_free(song);
}

static void test_sidechain(void) {
  /* b, before its source, plays what a plays: twice a */
  DAW_PROJECT *song = project();
  DAW_TRACK *track_b = daw_track_add(song, "b", DAW_TRACK_MIDI, -1);
  DAW_TRACK *track_a = midi(song, "a", -1, 60, 1.0f);
  DAW_DEVICE *device = keyed(&track_b->chain, &KEYED, track_a, DAW_TAP_POST_FX);

  render(song, &got);
  alone(&want, 60, 2.0f);
  DAW_TEST_ASSERT(same(&got, &want),
                  "a track keyed from one after it: the same block's audio");
  track_a->chain.mixer.mute = 1;
  render(song, &got);
  alone(&want, 60, 1.0f);
  DAW_TEST_ASSERT(same(&got, &want), "post FX: its source muted still keys");
  daw_device_route(device, 1, track_a, DAW_TAP_POST_MIXER);
  render(song, &got);
  DAW_TEST_ASSERT(silent(&got), "post mixer: muted, silent");
  track_a->chain.mixer.mute = 0;
  track_a->chain.mixer.volume = 0.5f;
  render(song, &got);
  DAW_TEST_ASSERT(same(&got, &want), "post mixer: at its volume (0.5 + 0.5)");
  daw_device_route(device, 1, NULL, DAW_TAP_POST_FX);
  track_a->chain.mixer.volume = 1.0f;
  device->type = &KEYZ;
  render(song, &got);
  DAW_TEST_ASSERT(same(&got, &want), "unrouted: the aux input reads zeroes");
  device->input[1].track = 9999;
  render(song, &got);
  DAW_TEST_ASSERT(same(&got, &want), "routed to no track: the same");
  daw_project_free(song);

  /* a group keyed from its own child is fine; a child keyed from its
   * group, or a track from itself, loops */
  song = project();
  DAW_TRACK *track = daw_track_add(song, "g", DAW_TRACK_GROUP, -1);

  track_a = midi(song, "a", 0, 60, 1.0f);
  keyed(&track->chain, &KEYED, track_a, DAW_TAP_POST_FX);
  render(song, &got);
  alone(&want, 60, 1.0f);
  DAW_TEST_ASSERT(same(&got, &want), "a group keyed from its child");
  char err[128] = "";
  device = keyed(&track_a->chain, &KEYED, track, DAW_TAP_POST_FX);
  DAW_PLAN *plan = daw_plan_build(song, NULL, err, sizeof(err));

  DAW_TEST_ASSERT(!plan && strstr(err, "loop"), "its child keyed from it: %s",
                  err);
  daw_device_route(device, 1, track_a, DAW_TAP_POST_FX);
  err[0] = 0;
  plan = daw_plan_build(song, NULL, err, sizeof(err));
  DAW_TEST_ASSERT(!plan && strstr(err, "loop"), "a track keyed from itself: %s",
                  err);
  device->bypass = 1;
  plan = daw_plan_build(song, NULL, err, sizeof(err));
  DAW_TEST_ASSERT(plan != NULL, "bypassed, the loop's gone");
  daw_plan_free(plan);
  daw_project_free(song);

  /* a chain of keys: `track_c` from b from a, in reverse order, a rack's device
   * among them */
  song = project();
  DAW_TRACK *track_c = daw_track_add(song, "c", DAW_TRACK_MIDI, -1);

  track_b = daw_track_add(song, "b", DAW_TRACK_MIDI, -1);
  track_a = midi(song, "a", -1, 60, 1.0f);
  DAW_DEVICE *rack = daw_chain_add(&track_c->chain, DAW_EFFECT_RACK);

  keyed(daw_rack_add_chain(rack, "x"), &KEYED, track_b, DAW_TAP_POST_FX);
  keyed(&track_b->chain, &KEYED, track_a, DAW_TAP_POST_FX);
  render(song, &got);
  alone(&want, 60, 3.0f);
  DAW_TEST_ASSERT(same(&got, &want),
                  "c's rack keyed from b keyed from a, in reverse: 3 a");
  daw_project_free(song);
}

/* d5a: a fader moved while it plays glides there (20 ms), on the
 * realtime side's rules; the master's (id 0) too */
/* m1: MIDI's other events to a track's instruments at their offsets,
 * in order -- each instrument once, past the track's MIDI effects; a
 * controller the type maps (CC 74) as its parameter's change instead; a
 * poly pressure only to the zone its key is in, played as the zone plays
 * it; the queues empty the next block -- under rt_guard */
static void test_ctl_events(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track_a = daw_track_add(song, "a", DAW_TRACK_MIDI, -1);
  daw_chain_add(&track_a->chain, "daw.pitch");
  DAW_DEVICE *rack = daw_chain_add(&track_a->chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *low_chain = daw_rack_add_chain(rack, "low");
  DAW_CHAIN *high_chain = daw_rack_add_chain(rack, "high");

  low_chain->key_hi = 59;
  high_chain->key_lo = 60;
  const DAW_DEVICE *ta = taker(low_chain);
  const DAW_DEVICE *tb = taker(high_chain);
  DAW_TRACK *track_b = daw_track_add(song, "b", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *mr = daw_chain_add(&track_b->chain, DAW_MIDI_RACK);

  daw_rack_add_chain(mr, "one");
  daw_rack_add_chain(mr, "two");
  const DAW_DEVICE *tc = taker(&track_b->chain);
  char err[256];
  DAW_PLAN *plan = daw_plan_build(song, NULL, err, sizeof err);

  DAW_TEST_ASSERT(plan != NULL, "built (%s)", plan ? "" : err);
  if (!plan) {
    daw_project_free(song);
    return;
  }

  DAW_TRANSPORT transport;
  daw_transport_at(&transport, &song->tempo, song->rate, 0, 1);

  static float out[256 * 2];
  const DAW_CTL_EVENT cc7 = {.kind = DAW_EV_CC, .number = 7, .value = 0.5f};
  const DAW_CTL_EVENT cc74 = {
      .kind = DAW_EV_CC, .number = TAKER_CC, .value = 0.25f};
  const DAW_CTL_EVENT poly = {
      .kind = DAW_EV_POLY_PRESSURE, .number = 64, .id = 9, .value = 0.75f};
  const DAW_CTL_EVENT prog = {
      .kind = DAW_EV_PROGRAM, .number = 5, .id = 3 << 7 | 1};
  const DAW_CTL_EVENT wheel = {.kind = DAW_EV_CC, .number = 1, .value = 1.0f};

  daw_rt_guarded = 1;
  daw_plan_start(plan);
  daw_plan_ctl_at(plan, 0, 10, &cc7);
  daw_plan_ctl_at(plan, 0, 20, &cc74);
  daw_plan_ctl_at(plan, 0, 30, &poly);
  daw_plan_ctl(plan, 0, &prog); /* at 0: ahead of the rest */
  daw_plan_ctl_at(plan, 1, 5, &wheel);
  daw_plan_process(plan, out, 256, &transport);
  daw_rt_guarded = 0;
  const TAKER_ST *taker_st = daw_plan_state(plan, ta->id);
  const TAKER_ST *sb = daw_plan_state(plan, tb->id);
  const TAKER_ST *sc = daw_plan_state(plan, tc->id);

  DAW_TEST_ASSERT(taker_st && sb && sc, "the takers in the plan");
  if (taker_st && sb && sc) {
    DAW_TEST_ASSERT(taker_st->n_ctls == 2 && taker_st->ctls[0].offset == 0 &&
                        taker_st->ctls[0].ev.kind == DAW_EV_PROGRAM &&
                        taker_st->ctls[0].ev.number == 5 &&
                        taker_st->ctls[0].ev.id == (3 << 7 | 1) &&
                        taker_st->ctls[1].offset == 10 &&
                        taker_st->ctls[1].ev.number == 7 &&
                        taker_st->ctls[1].ev.value == 0.5f,
                    "the low zone: the program at 0 (its bank), CC 7 at 10 -- "
                    "past the MIDI effect, no poly pressure (%u)",
                    taker_st->n_ctls);
    DAW_TEST_ASSERT(sb->n_ctls == 3 && sb->ctls[2].offset == 30 &&
                        sb->ctls[2].ev.kind == DAW_EV_POLY_PRESSURE &&
                        sb->ctls[2].ev.number == 64 && sb->ctls[2].ev.id == 9 &&
                        sb->ctls[2].ev.value == 0.75f,
                    "the high zone: the same and the poly pressure at 30, its "
                    "note's id (%u)",
                    sb->n_ctls);
    DAW_TEST_ASSERT(taker_st->n_params == 1 &&
                        taker_st->params[0].offset == 20 &&
                        taker_st->params[0].index == 0 &&
                        taker_st->params[0].value == 0.25f && sb->n_params == 1,
                    "CC 74 the type maps: its parameter at 20, not an event");
    DAW_TEST_ASSERT(
        sc->n_ctls == 1 && sc->ctls[0].offset == 5 &&
            sc->ctls[0].ev.number == 1 && sc->n_params == 0,
        "behind a MIDI rack's two chains: once (%u), track a's none",
        sc->n_ctls);
  }

  daw_rt_guarded = 1;
  daw_plan_process(plan, out, 256, &transport);
  daw_rt_guarded = 0;
  DAW_TEST_ASSERT(taker_st && taker_st->n_ctls == 2 && taker_st->n_params == 1,
                  "nothing again the next block");
  DAW_TEST_ASSERT(daw_plan_dropped(plan) == 0, "nothing dropped");
  DAW_TEST_ASSERT(daw_rt_violations == 0, "no allocation or lock (%d)",
                  daw_rt_violations);
  daw_plan_free(plan);
  daw_project_free(song);
}

static void test_live_fader(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track = daw_track_add(song, "a", DAW_TRACK_MIDI, -1);
  keyed(&track->chain, &KEYED, NULL, DAW_TAP_POST_FX); /* 0.5, unrouted */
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
  daw_rt_guarded = 1;
  daw_plan_start(plan);
  daw_plan_process(plan, out, 512, &transport);
  const float before = out[1022];
  const int known = daw_plan_mixer(plan, track->id, 0.5f, 0.0f);
  const int unknown = daw_plan_mixer(plan, 9999999, 0.5f, 0.0f);

  daw_plan_process(plan, out, 1024, &transport);
  daw_rt_guarded = 0;
  int falling = 1;

  for (int k = 1; k <= 960; k++) {
    falling &= out[2 * k] < out[2 * (k - 1)] && out[2 * k] == out[2 * k + 1];
  }

  DAW_TEST_ASSERT(before == 0.5f && known && !unknown,
                  "at 0 dB 0.5; its id found, another not");
  DAW_TEST_ASSERT(out[0] == 0.5f && falling && out[2 * 960] == 0.25f &&
                      out[2 * 1023] == 0.25f,
                  "-6 dB: down frame by frame over 960 frames, then there "
                  "(%g %g)",
                  out[2], out[2 * 960]);
  daw_rt_guarded = 1;
  daw_plan_mixer(plan, 0, 0.5f, 0.0f);
  daw_plan_process(plan, out, 1024, &transport);
  daw_plan_mixer(plan, track->id, 0.5f, 1.0f);
  daw_plan_process(plan, out, 1024, &transport);
  daw_rt_guarded = 0;
  DAW_TEST_ASSERT(fabsf(out[2 * 1023]) < 1e-6f && out[2 * 1023 + 1] == 0.125f,
                  "the master's at -6 dB too, then panned hard right: the "
                  "left silent (%g %g)",
                  out[2 * 1023], out[2 * 1023 + 1]);
  DAW_TEST_ASSERT(daw_rt_violations == 0, "no allocation or lock (%d)",
                  daw_rt_violations);
  daw_plan_free(plan);
  daw_project_free(song);
}

/* d5b: return tracks fed by sends -- post the fader, pre, a solo
 * leaving them, a return into the next only; a drum rack's own */
static void test_returns(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track = midi(song, "a", -1, 60, 1.0f);
  track->chain.mixer.volume = 0.5f;
  DAW_TRACK *track_a = daw_track_add(song, "A", DAW_TRACK_RETURN, -1);

  track->chain.mixer.send[0] = 0.5f;
  render(song, &got);
  alone(&want, 60, 0.75f);
  DAW_TEST_ASSERT(same(&got, &want),
                  "at 0.5, its send 0.5 after the fader: 0.5 + 0.25");
  track_a->chain.pre = 1;
  render(song, &got);
  alone(&want, 60, 1.0f);
  DAW_TEST_ASSERT(same(&got, &want), "pre: 0.5 + 0.5");
  track_a->chain.pre = 0;
  track->chain.mixer.solo = 1;
  render(song, &got);
  alone(&want, 60, 0.75f);
  DAW_TEST_ASSERT(same(&got, &want), "the track soloed: its return plays");
  track->chain.mixer.solo = 0;
  track->chain.mixer.mute = 1;
  render(song, &got);
  DAW_TEST_ASSERT(silent(&got), "muted: its sends too");
  track->chain.mixer.mute = 0;
  /* A into B (after it); B's send back into A goes nowhere */
  DAW_TRACK *track_b = daw_track_add(song, "B", DAW_TRACK_RETURN, -1);

  track_a->chain.mixer.send[1] = 1.0f;
  track_b->chain.mixer.send[0] = 1.0f;
  render(song, &got);
  alone(&want, 60, 1.0f);
  DAW_TEST_ASSERT(same(&got, &want), "A into B: 0.5 + 0.25 + 0.25, no loop");
  DAW_TRACK *late = daw_track_add(song, "late", DAW_TRACK_MIDI, -1);

  DAW_TEST_ASSERT(
      daw_track_index(song, late) == 1 && daw_project_first_return(song) == 2 &&
          daw_return_order(song, 3) == 1 && daw_return_track(song, 0) == 2,
      "a track made later goes before the returns");
  for (int k = 2; k < DAW_SENDS; k++) {
    daw_track_add(song, "R", DAW_TRACK_RETURN, -1);
  }

  DAW_TEST_ASSERT(daw_project_returns(song) == DAW_SENDS &&
                      !daw_track_add(song, "M", DAW_TRACK_RETURN, -1) &&
                      !daw_track_attach(song, 0, track_a) &&
                      daw_track_add(song, "g", DAW_TRACK_GROUP, -1) &&
                      !daw_track_add(song, "in", DAW_TRACK_MIDI, 3),
                  "twelve returns at most, none before a track, none a "
                  "parent");
  daw_project_free(song);

  /* an effect rack's return: a chain's send at 0.5 after its 0.5 */
  song = project();
  DAW_TRACK *rt;
  DAW_DEVICE *rack = rack_track(song, DAW_EFFECT_RACK, 60, 1.0f, &rt);
  DAW_DEVICE *device = voice(&rt->chain);

  rt->chain.devices[0] = device;
  rt->chain.devices[1] = rack;
  DAW_CHAIN *dry_chain = daw_rack_add_chain(rack, "dry");
  dry_chain->mixer.volume = 0.5f;
  DAW_CHAIN *verb_chain = daw_rack_add_return(rack, "verb");

  dry_chain->mixer.send[0] = 0.5f;
  render(song, &got);
  alone(&want, 60, 0.75f);
  DAW_TEST_ASSERT(verb_chain && same(&got, &want),
                  "a rack's return: 0.5 + 0.25 out of the rack");

  if (verb_chain) {
    verb_chain->mixer.mute = 1;
  }

  render(song, &got);
  alone(&want, 60, 0.5f);
  DAW_TEST_ASSERT(same(&got, &want), "muted, the chain alone");
  daw_project_free(song);
}

/* a return into a group (Bitwig's group FX tracks): summed into the
 * group before its fader, fed from inside it alone -- not from outside,
 * not by the group itself --, the group kept live; a sidechain through
 * it back to the group a loop */
static void test_return_into(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track = daw_track_add(song, "g", DAW_TRACK_GROUP, -1);
  DAW_TRACK *track_a = midi(song, "a", 0, 60, 1.0f);
  DAW_TRACK *track_b = midi(song, "b", -1, 60, 1.0f);
  DAW_TRACK *track_r = daw_track_add(song, "R", DAW_TRACK_RETURN, -1);
  DAW_TRACK *r2_track = daw_track_add(song, "R2", DAW_TRACK_RETURN, -1);

  track_r->into = track->id;
  track_r->chain.pre = 1;
  track->chain.mixer.volume = 0.5f;
  track_a->chain.mixer.send[0] = 0.5f;
  track_b->chain.mixer.volume = 0.0f;
  track_b->chain.mixer.send[0] = 1.0f; /* pre: would be heard if it reached */
  track->chain.mixer.send[0] = 1.0f;   /* a loop if it reached */
  render(song, &got);
  alone(&want, 60, 0.75f);
  DAW_TEST_ASSERT(same(&got, &want),
                  "a 1 + its send 0.5 in g, at 0.5: 0.75; b's and g's own "
                  "sends don't reach it");
  DAW_TEST_ASSERT(
      daw_track_up(song, 3) == 0 && daw_track_up(song, 4) == -1 &&
          daw_send_reaches(song, 1, 0) && !daw_send_reaches(song, 2, 0) &&
          !daw_send_reaches(song, 0, 0) && daw_send_reaches(song, 3, 1) &&
          daw_send_reaches(song, 0, 1) && daw_send_reaches(song, 2, 1),
      "R sums into g, R2 into the master; R reached from a alone, R2 "
      "from all, R too");
  r2_track->into = track->id;
  track_r->into = 0;
  DAW_TEST_ASSERT(!daw_send_reaches(song, 3, 1) && daw_send_reaches(song, 1, 1),
                  "a return into the master can't reach one into a group");
  track_r->into = track->id;
  uint8_t ahead[8];
  daw_plan_ahead_tracks(song, 0, ahead);
  const int live = !ahead[0] && ahead[1];

  track_r->into = 0;
  r2_track->into = 0;
  daw_plan_ahead_tracks(song, 0, ahead);
  DAW_TEST_ASSERT(live && ahead[0], "a group with a return into it is live");
  track_r->into = 12345; /* a track gone */
  DAW_TEST_ASSERT(daw_track_up(song, 3) == -1, "into nothing: the master");
  track_r->into = track->id;
  keyed(&track_r->chain, &KEYED, track, DAW_TAP_POST_FX);
  char err[256] = "";
  DAW_PLAN *plan = daw_plan_build(song, NULL, err, sizeof err);

  DAW_TEST_ASSERT(!plan && strstr(err, "loop"),
                  "keyed by its own group: a loop (%s)", err);
  daw_plan_free(plan);
  daw_project_free(song);
}

/* d5b: a send moved while it plays glides there */
static void test_live_send(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track = daw_track_add(song, "a", DAW_TRACK_MIDI, -1);

  keyed(&track->chain, &KEYED, NULL, DAW_TAP_POST_FX); /* 0.5 */
  daw_track_add(song, "A", DAW_TRACK_RETURN, -1);
  track->chain.mixer.send[0] = 1.0f;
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
  daw_rt_guarded = 1;
  daw_plan_start(plan);
  daw_plan_process(plan, out, 512, &transport);
  const float before = out[1022];
  const int known = daw_plan_send(plan, track->id, 0, 0.5f);
  const int off = daw_plan_send(plan, track->id, 1, 0.5f);

  daw_plan_process(plan, out, 1024, &transport);
  daw_plan_mixer(plan, track->id, 0.5f,
                 0.0f); /* post: the fader moves it too */
  daw_plan_process(plan, out + 0, 1024, &transport);
  daw_rt_guarded = 0;
  DAW_TEST_ASSERT(before == 1.0f && known && !off,
                  "0.5 and its send at 1: 1.0; send B not in the plan");
  DAW_TEST_ASSERT(out[2 * 1023] == 0.375f,
                  "the send at 0.5, then the fader at 0.5: 0.25 + 0.125 "
                  "(%g)",
                  out[2 * 1023]);
  DAW_TEST_ASSERT(daw_rt_violations == 0, "no allocation or lock (%d)",
                  daw_rt_violations);
  daw_plan_free(plan);
  daw_project_free(song);
}

/* d9a: what's heard, changed while it plays -- a track's mute and solo,
 * a rack's selector, a chain's mute, solo and fader, sends turned on
 * from off -- through the plan: no new one, a glide from frame AT, and
 * from AT + GLIDE on the very bits of a song built with the change */
#define AT 1500
#define GLIDE (48000 / 50) /* plan.c's GLIDE_MS */

typedef struct {
  int kind; /* 0 a track, 1 a chain, 2 the selector, 3 a send, 4 a chain's */
  uint32_t id, index, k;
  DAW_PLAN_CHAIN c;
  int mute, solo;
  float v;
} CHANGE;

static int live_render(DAW_PROJECT *project, OUT *output,
                       const CHANGE *change) {
  DAW_RENDER render;
  char err[256];

  memset(output, 0, sizeof(*output));
  if (!daw_render_open(&render, project, 0, err, sizeof(err))) {
    printf("  render: %s\n", err);
    return 0;
  }

  render.cut = 1; /* blocks end where the calls' frames do */
  daw_render_next(&render, output->s, AT);
  const int before = daw_rt_violations;
  daw_rt_guarded = 1;
  int ok = 0;

  switch (change->kind) {
  case 0:
    ok = daw_plan_track(render.plan, change->id, change->mute, change->solo);
    break;
  case 1:
    ok = daw_plan_chain(render.plan, change->id, change->index, &change->c);
    break;
  case 2:
    ok = daw_plan_param(render.plan, change->id, DAW_RACK_SELECTOR, change->v);
    break;
  case 3:
    ok = daw_plan_send(render.plan, change->id, change->k, change->v);
    break;
  default:
    ok = daw_plan_chain_send(render.plan, change->id, change->index, change->k,
                             change->v);
    break;
  }

  daw_render_next(&render, output->s + AT * 2, FRAMES - AT);
  daw_rt_guarded = 0;
  daw_render_close(&render);

  return ok && daw_rt_violations == before;
}

/* got and want the same from AT + GLIDE, not at AT (a glide, no jump) */
static int glided(void) {
  const size_t from = (size_t)(AT + GLIDE) * 2;
  return memcmp(got.s + from, want.s + from,
                sizeof(got.s) - from * sizeof(float)) == 0 &&
         memcmp(got.s, want.s, (size_t)AT * 2 * sizeof(float)) != 0;
}

static void test_live_heard(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track = daw_track_add(song, "g", DAW_TRACK_GROUP, -1);
  DAW_TRACK *track_a = midi(song, "a", 0, 60, 1.0f);
  DAW_TRACK *track_b = midi(song, "b", -1, 60, 1.0f);

  track_a->chain.mixer.volume = 0.5f;
  track_b->chain.mixer.volume = 0.5f;
  (void)track;
  alone(&want, 60, 0.5f);
  int ok = live_render(song, &got,
                       &(CHANGE){.kind = 0, .id = track_b->id, .mute = 1});

  DAW_TEST_ASSERT(ok && glided(), "b muted live: a alone, after a glide");
  ok = live_render(song, &got,
                   &(CHANGE){.kind = 0, .id = track_a->id, .solo = 1});
  DAW_TEST_ASSERT(ok && glided(), "a soloed live in its group: b out");
  track_b->chain.mixer.mute = 1;
  alone(&want, 60, 1.0f);
  ok = live_render(song, &got, &(CHANGE){.kind = 0, .id = track_b->id});
  DAW_TEST_ASSERT(ok && glided(), "b unmuted live: both again");
  daw_project_free(song);

  song = project();
  DAW_DEVICE *rack = rack_track(song, DAW_INSTRUMENT_RACK, 60, 1.0f, NULL);
  DAW_CHAIN *chain = daw_rack_add_chain(rack, "a");
  DAW_CHAIN *chain_b = daw_rack_add_chain(rack, "b");

  voice(chain);
  voice(chain_b);
  chain->sel_hi = 63.0f;
  chain_b->sel_lo = 64.0f;
  chain_b->mixer.volume = 0.5f;
  alone(&want, 60, 0.5f);
  ok = live_render(song, &got,
                   &(CHANGE){.kind = 2, .id = rack->id, .v = 100.0f});
  DAW_TEST_ASSERT(ok && glided(), "the selector moved live to 100: chain b");
  chain->sel_hi = 127.0f;
  chain_b->sel_lo = 0.0f;
  chain->mixer.volume = 0.5f;
  ok = live_render(
      song, &got,
      &(CHANGE){
          .kind = 1, .id = rack->id, .index = 1, .c = {0.5f, 0.0f, 1, 0}});
  DAW_TEST_ASSERT(ok && glided(), "chain b muted live: a's half alone");
  ok = live_render(
      song, &got,
      &(CHANGE){
          .kind = 1, .id = rack->id, .index = 0, .c = {0.5f, 0.0f, 0, 1}});
  DAW_TEST_ASSERT(ok && glided(), "chain a soloed live: b out");
  alone(&want, 60, 0.75f);
  ok = live_render(
      song, &got,
      &(CHANGE){
          .kind = 1, .id = rack->id, .index = 0, .c = {0.25f, 0.0f, 0, 0}});
  DAW_TEST_ASSERT(ok && glided(), "chain a's fader to 0.25 live: 0.75");
  daw_project_free(song);

  /* sends turned on from off: a track's, a rack chain's */
  song = project();
  DAW_TRACK *other_track = midi(song, "a", -1, 60, 1.0f);

  other_track->chain.mixer.volume = 0.5f;
  daw_track_add(song, "A", DAW_TRACK_RETURN, -1);
  alone(&want, 60, 0.75f);
  ok = live_render(
      song, &got,
      &(CHANGE){.kind = 3, .id = other_track->id, .k = 0, .v = 0.5f});
  DAW_TEST_ASSERT(ok && glided(), "a send turned on from off live: 0.75");
  daw_project_free(song);
  song = project();
  DAW_TRACK *rt;
  rack = rack_track(song, DAW_EFFECT_RACK, 60, 1.0f, &rt);

  DAW_DEVICE *device = voice(&rt->chain);
  rt->chain.devices[0] = device;
  rt->chain.devices[1] = rack;
  DAW_CHAIN *dry_chain = daw_rack_add_chain(rack, "dry");

  dry_chain->mixer.volume = 0.5f;
  daw_rack_add_return(rack, "verb");
  ok = live_render(
      song, &got,
      &(CHANGE){.kind = 4, .id = rack->id, .index = 0, .k = 0, .v = 0.5f});
  DAW_TEST_ASSERT(ok && glided(), "a chain's send on from off live: 0.75");
  daw_project_free(song);
}

/* --- delay compensation (d9b) ---------------------------------------------
 * Every path aligned through tests/late_device.h's LATE -- tracks,
 * groups, returns, sidechains, a rack's chains -- and the render's first
 * frames the song's first. */

static int64_t latency_of(const DAW_PROJECT *project, size_t *delays) {
  char err[256];
  DAW_PLAN *plan = daw_plan_build(project, NULL, err, sizeof err);
  const int64_t latency = plan ? daw_plan_latency(plan) : -1;

  *delays = plan ? daw_plan_delays(plan) : 0;
  daw_plan_free(plan);
  return latency;
}

static void test_compensation(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track_a = midi(song, "a", -1, 60, 1.0f);
  DAW_TRACK *track_b = midi(song, "b", -1, 60, 1.0f);

  track_a->chain.mixer.volume = 0.5f;
  track_b->chain.mixer.volume = 0.5f;
  size_t delays;
  DAW_TEST_ASSERT(latency_of(song, &delays) == 0 && delays == 0,
                  "nothing latent: no latency, no delays");
  late(&track_b->chain);
  render(song, &got);
  alone(&want, 60, 1.0f);
  DAW_TEST_ASSERT(latency_of(song, &delays) == LATE_N && delays == 2 &&
                      same(&got, &want),
                  "a track LATE_N late: the other delayed to it (and its "
                  "stem), the render from the song's frame 0 -- the voice "
                  "alone, bit for bit (%zu delays)",
                  delays);
  /* the stems: each delayed to the master, summing to it */
  static float st[2][FRAMES * 2];
  float *stems[2] = {st[0], st[1]};
  DAW_RENDER renderer;
  char err[256];

  daw_render_open(&renderer, song, 0, err, sizeof err);
  daw_render_next_stems(&renderer, got.s, stems, 2, FRAMES);
  daw_render_close(&renderer);
  alone(&want, 60, 0.5f);
  DAW_TEST_ASSERT(!memcmp(st[0], want.s, sizeof want.s) &&
                      !memcmp(st[1], want.s, sizeof want.s),
                  "both stems the voice at 0.5 on the timeline");
  daw_project_free(song);

  /* a group's device; a track outside it */
  song = project();
  DAW_TRACK *track = daw_track_add(song, "g", DAW_TRACK_GROUP, -1);

  track_a = midi(song, "a", 0, 60, 1.0f);
  track_b = midi(song, "b", -1, 60, 1.0f);
  track_a->chain.mixer.volume = 0.5f;
  track_b->chain.mixer.volume = 0.5f;
  late(&track->chain);
  render(song, &got);
  alone(&want, 60, 1.0f);
  DAW_TEST_ASSERT(same(&got, &want), "a group LATE_N late: aligned");
  late(&track_a->chain);
  render(song, &got);
  DAW_TEST_ASSERT(latency_of(song, &delays) == 2 * LATE_N && same(&got, &want),
                  "a late track in a late group: 2 * LATE_N, aligned");
  daw_project_free(song);

  /* a return late, the track's dry path delayed to it */
  song = project();
  track_a = midi(song, "a", -1, 60, 1.0f);
  track_a->chain.mixer.volume = 0.5f;
  track_a->chain.mixer.send[0] = 0.5f;
  DAW_TRACK *other_track = daw_track_add(song, "A", DAW_TRACK_RETURN, -1);

  late(&other_track->chain);
  render(song, &got);
  alone(&want, 60, 0.75f);
  DAW_TEST_ASSERT(same(&got, &want), "a late return: 0.5 + 0.25, aligned");
  daw_project_free(song);

  /* a late track's send makes the return late: another track sending
   * there after it on time all the same -- its send's copy delayed, not
   * the track (in place, it'd be LATE_N late and so would everything
   * mixed after it: its group, the rest of the project) */
  song = project();
  track_a = midi(song, "a", -1, 60, 1.0f);
  track = daw_track_add(song, "g", DAW_TRACK_GROUP, -1);
  track_b = midi(song, "b", 1, 60, 1.0f);
  track_a->chain.mixer.volume = 0.25f;
  track_b->chain.mixer.volume = 0.25f;
  track_a->chain.mixer.send[0] = 0.25f;
  track_b->chain.mixer.send[0] = 0.25f;
  late(&track_a->chain);
  daw_track_add(song, "A", DAW_TRACK_RETURN, -1);
  render(song, &got);
  alone(&want, 60, 0.625f); /* 0.25 each, their sends after the faders */
  char lerr[256];
  DAW_PLAN *lp = daw_plan_build(song, NULL, lerr, sizeof lerr);

  DAW_TEST_ASSERT(lp && daw_plan_latency(lp) == LATE_N &&
                      daw_plan_track_latency(lp, track_b->id) == 0 &&
                      daw_plan_track_latency(lp, track->id) == 0 &&
                      same(&got, &want),
                  "a send after a late one: its track and group on time "
                  "(%lld, %lld), the whole aligned",
                  lp ? (long long)daw_plan_track_latency(lp, track_b->id) : -1,
                  lp ? (long long)daw_plan_track_latency(lp, track->id) : -1);
  daw_plan_free(lp);
  daw_project_free(song);

  /* a sidechain: its source on time, the device keyed late on its own
   * track (and the other way) */
  song = project();
  track_b = daw_track_add(song, "b", DAW_TRACK_MIDI, -1);
  track_a = midi(song, "a", -1, 60, 1.0f);
  late(&track_b->chain);
  keyed(&track_b->chain, &KEYZ, track_a, DAW_TAP_POST_FX);
  render(song, &got);
  alone(&want, 60, 2.0f);
  DAW_TEST_ASSERT(same(&got, &want),
                  "keyed after a late device: its key delayed to it");
  daw_project_free(song);
  song = project();
  track_b = daw_track_add(song, "b", DAW_TRACK_MIDI, -1);
  track_a = midi(song, "a", -1, 60, 1.0f);
  late(&track_a->chain);
  keyed(&track_b->chain, &KEYZ, track_a, DAW_TAP_POST_FX);
  render(song, &got);
  DAW_TEST_ASSERT(same(&got, &want),
                  "keyed from a late track: the keyed one waits for it");
  daw_project_free(song);

  /* a rack's chains: one late, one not */
  song = project();
  DAW_TRACK *rt;
  DAW_DEVICE *rack = rack_track(song, DAW_EFFECT_RACK, 60, 1.0f, &rt);
  DAW_DEVICE *device = voice(&rt->chain);

  rt->chain.devices[0] = device;
  rt->chain.devices[1] = rack;
  DAW_CHAIN *dry_chain = daw_rack_add_chain(rack, "dry");
  DAW_CHAIN *wet_chain = daw_rack_add_chain(rack, "wet");

  dry_chain->mixer.volume = 0.5f;
  wet_chain->mixer.volume = 0.5f;
  late(wet_chain);
  render(song, &got);
  alone(&want, 60, 1.0f);
  DAW_TEST_ASSERT(same(&got, &want), "a rack's late chain: the dry aligned");
  daw_project_free(song);

  /* a real one: the limiter's lookahead (3 ms: 144 frames), the voice
   * under its ceiling -- a delay and nothing else */
  song = project();
  track_a = midi(song, "a", -1, 60, 1.0f);
  track_b = midi(song, "b", -1, 60, 1.0f);
  track_a->chain.mixer.volume = 0.125f;
  track_b->chain.mixer.volume = 0.125f;
  DAW_DEVICE *limiter = daw_chain_add(&track_b->chain, "daw.limiter");

  daw_device_set(limiter, "ceiling", 0.0f);
  render(song, &got);
  alone(&want, 60, 0.25f);
  DAW_TEST_ASSERT(latency_of(song, &delays) == 144 && same(&got, &want),
                  "a limiter's lookahead compensated (%lld frames)",
                  (long long)latency_of(song, &delays));
  daw_project_free(song);

  /* a fader's lane on a late track: read LATE_N back, so it moves the
   * frames it was drawn on -- the same output as without the delay */
  for (int with = 0; with < 2; with++) {
    song = project();
    track_a = midi(song, "a", -1, 60, 1.0f);

    if (with) {
      late(&track_a->chain);
    }

    DAW_ENVELOPE *volume_env =
        daw_env_get(track_a, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
    const float zero =
        (float)daw_param_to_norm(&daw_mixer_params[DAW_MIXER_VOLUME], 0.0f);
    const float minus6 =
        (float)daw_param_to_norm(&daw_mixer_params[DAW_MIXER_VOLUME], -6.0206f);

    /* a drop at frame 2100: lanes are read every control period of
     * their own timeline -- on the plan's frames, 100 late, it'd land
     * 4 frames off (the periods 32 apart from 0, not from 100) */
    daw_env_insert(volume_env, 0, zero);
    daw_env_insert(volume_env, BEAT * 2100 / 24000, zero);
    daw_env_insert(volume_env, BEAT * 2100 / 24000 + 1, minus6);
    render(song, with ? &got : &want);
    daw_project_free(song);
  }

  DAW_TEST_ASSERT(same(&got, &want),
                  "a lane on a late track: the drop where it's drawn");
}

/* d5c: automation lanes -- a fader's from the first frame, a ramp down,
 * a device's parameter, a lane overridden -- on the realtime side's
 * rules */
static float run(DAW_PLAN *plan, DAW_PROJECT *project, int64_t frame,
                 float *out, uint32_t count) {
  DAW_TRANSPORT transport;
  daw_transport_at(&transport, &project->tempo, project->rate, frame, 1);
  daw_plan_process(plan, out, count, &transport);

  return out[2 * (count - 1)];
}

static void test_automation(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track = daw_track_add(song, "a", DAW_TRACK_MIDI, -1);
  keyed(&track->chain, &KEYED, NULL, DAW_TAP_POST_FX); /* 0.5 */
  DAW_ENVELOPE *volume_env =
      daw_env_get(track, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  const float minus6 =
      (float)daw_param_to_norm(&daw_mixer_params[DAW_MIXER_VOLUME], -6.0206f);
  daw_env_insert(volume_env, 0, minus6);
  char err[256];
  static float out[1024 * 2];
  DAW_PLAN *plan = daw_plan_build(song, NULL, err, sizeof err);

  daw_rt_guarded = 1;
  daw_plan_start(plan);
  const float first = run(plan, song, 0, out, 256);
  const float at0 = out[0];

  daw_rt_guarded = 0;
  DAW_TEST_ASSERT(fabsf(at0 - 0.25f) < 1e-4f && fabsf(first - 0.25f) < 1e-4f,
                  "a lane at -6 dB: 0.25 from the first frame (%g)", at0);
  daw_plan_free(plan);

  /* a ramp: 0 dB at the start, -inf four beats on */
  volume_env->points[0].value =
      (float)daw_param_to_norm(&daw_mixer_params[DAW_MIXER_VOLUME], 0.0f);
  daw_env_insert(volume_env, 4 * BEAT, 0.0f);
  plan = daw_plan_build(song, NULL, err, sizeof err);
  daw_rt_guarded = 1;
  const int64_t end = daw_tempo_map_frame(&song->tempo, 4 * BEAT);
  const float a = run(plan, song, 0, out, 1024);
  const float mid = run(plan, song, end / 2, out, 1024);
  const float last = run(plan, song, end + 4800, out, 1024);

  daw_rt_guarded = 0;
  /* the first block's end already on its way down: read every 32 */
  DAW_TEST_ASSERT(a > 0.48f && a < 0.4999f && mid < a && mid > 0.0f &&
                      last == 0.0f,
                  "down the ramp: %g, %g halfway, silent past it", a, mid);
  daw_plan_free(plan);

  /* overridden: played as the knob is */
  volume_env->off = 1;
  plan = daw_plan_build(song, NULL, err, sizeof err);
  DAW_TEST_ASSERT(run(plan, song, end + 4800, out, 1024) == 0.5f,
                  "the lane off: the fader's 0 dB");
  daw_plan_free(plan);
  volume_env->off = 0;
  volume_env->n_points = 0;

  /* a device's: the gain's level to 0.5 */
  DAW_DEVICE *gain = daw_chain_add(&track->chain, "utrk.gain");
  DAW_ENVELOPE *level_env = daw_env_get(track, DAW_AUTO_DEVICE, gain->id, 0);

  daw_env_insert(level_env, 0, 0.25f); /* 0..2: 0.5 */
  plan = daw_plan_build(song, NULL, err, sizeof err);
  daw_rt_guarded = 1;
  daw_plan_start(plan);
  float value = 0.0f;

  for (int k = 0; k < 8; k++) {
    value = run(plan, song, k * 1024, out, 1024);
  }

  float lvl = -1.0f;
  daw_plan_value(plan, gain->id, 0, &lvl);
  daw_rt_guarded = 0;
  DAW_TEST_ASSERT(lvl == 0.5f &&
                      fabsf(value - 0.5f * 0.5f * 0.70710678f) < 1e-3f,
                  "the level at 0.5: 0.5 * 0.707 * 0.5 (%g)", value);
  DAW_TEST_ASSERT(daw_rt_violations == 0, "no allocation or lock (%d)",
                  daw_rt_violations);
  daw_plan_free(plan);
  daw_project_free(song);
}

static void render_in(DAW_PROJECT *project, OUT *output, size_t block) {
  DAW_RENDER render;
  char err[256];

  memset(output, 0, sizeof(*output));
  if (!daw_render_open(&render, project, 0, err, sizeof(err))) {
    printf("  render: %s\n", err);
    return;
  }

  for (size_t at = 0; at < FRAMES;) {
    const size_t len = daw_render_next(
        &render, output->s + at * 2, FRAMES - at < block ? FRAMES - at : block);
    if (!len) {
      break;
    }

    at += len;
  }

  daw_render_close(&render);
}

/* the lanes read every control period of their own timeline: a device's
 * ramp, a fader's and a pan's on a late track -- the same bits in blocks
 * of 6000, 100 and 7 */
static void test_automation_blocks(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track_a = midi(song, "a", -1, 60, 1.0f);
  DAW_TRACK *track_b = midi(song, "b", -1, 67, 1.0f);
  late(&track_b->chain);
  DAW_DEVICE *gain = daw_chain_add(&track_a->chain, "utrk.gain");
  DAW_ENVELOPE *level_env = daw_env_get(track_a, DAW_AUTO_DEVICE, gain->id, 0);

  daw_env_insert(level_env, 0, 0.5f);
  daw_env_insert(level_env, BEAT / 8, 0.1f);
  DAW_ENVELOPE *volume_env =
      daw_env_get(track_b, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);

  daw_env_insert(volume_env, 0, 0.8f);
  daw_env_insert(volume_env, BEAT / 16, 0.3f);
  DAW_ENVELOPE *pan_env =
      daw_env_get(track_b, DAW_AUTO_MIXER, 0, DAW_MIXER_PAN);

  daw_env_insert(pan_env, BEAT / 32, 0.1f);
  daw_env_insert(pan_env, BEAT / 10, 0.9f);
  render_in(song, &want, FRAMES);
  render_in(song, &got, 100);
  render_in(song, &other, 7);
  DAW_TEST_ASSERT(!silent(&want) && same(&got, &want) && same(&other, &want),
                  "lanes on a device, a fader, a late track's pan: blocks of "
                  "6000, 100 and 7 the same bits");
  daw_project_free(song);
}

/* COUNT: passes its input through, counting its process() calls (its
 * one parameter does nothing) */
static int g_count;
static const DAW_PARAM_INFO COUNT_INFO[] = {
    {.id = 0, .name = "x", .unit = "", .max = 1, .scale = DAW_SCALE_LINEAR},
};
static size_t count_size(const DAW_SETUP *setup) {
  (void)setup;
  return 1;
}
static void count_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)state, (void)setup, (void)data;
}
static void count_set(void *state, uint32_t i, float value) {
  (void)state, (void)i, (void)value;
}
static void count_process(void *state, const DAW_PROCESS *proc) {
  (void)state, (void)proc;
  g_count++;
}
static const DAW_DEVICE_TYPE COUNT = {.id = "test.count",
                                      .name = "Count",
                                      .role = DAW_ROLE_EFFECT,
                                      .n_params = 1,
                                      .params = COUNT_INFO,
                                      .size = count_size,
                                      .init = count_init,
                                      .set_param = count_set,
                                      .process = count_process};

static int zeros(const float *x, size_t count) {
  for (size_t i = 0; i < count; i++) {
    if (x[i] != 0.0f) {
      return 0;
    }
  }

  return 1;
}

/* daw_plan_sleep: an effect after a voice's note asleep once the voice
 * has been silent a second (it says no tail), silence out; a parameter
 * wakes it a block, a note's sound for good; a plan without it never
 * sleeps */
static void test_sleep(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track = daw_track_add(song, "a", DAW_TRACK_MIDI, -1);
  voice(&track->chain);
  DAW_DEVICE *udsp_clip = daw_chain_add(&track->chain, "udsp.clip");
  udsp_clip->type = &COUNT;
  char err[256];
  static float out[1024 * 2];

  for (int asleep = 0; asleep < 2; asleep++) {
    DAW_PLAN *plan = daw_plan_build(song, NULL, err, sizeof err);
    if (asleep) {
      daw_plan_sleep(plan, DAW_PLAN_SLEEP_DB);
    }

    daw_plan_start(plan);
    daw_rt_guarded = 1;
    const DAW_NOTE_EVENT on = {1, 60, 1.0f, 0};
    const DAW_NOTE_EVENT off = {0, 60, 0.0f, 0};
    int64_t frame = 0;

    g_count = 0;
    daw_plan_note(plan, 0, &on);

    for (int k = 0; k < 4; k++, frame += 1024) {
      run(plan, song, frame, out, 1024);
    }

    daw_plan_note(plan, 0, &off);
    /* the release, then a second and more of silence */
    for (int k = 0; k < 100; k++, frame += 1024) {
      run(plan, song, frame, out, 1024);
    }

    const int ran = g_count;
    run(plan, song, frame, out, 1024);
    frame += 1024;
    const int quiet = g_count == ran && zeros(out, 2048);

    daw_plan_param(plan, udsp_clip->id, 0, 0.5f);
    run(plan, song, frame, out, 1024);
    frame += 1024;
    run(plan, song, frame, out, 1024);
    frame += 1024;
    const int param_once = g_count == ran + 1;

    daw_plan_note(plan, 0, &on);
    run(plan, song, frame, out, 1024);
    frame += 1024;
    run(plan, song, frame, out, 1024);
    const int woke = g_count == ran + 3 && !zeros(out, 2048);

    daw_rt_guarded = 0;
    if (asleep) {
      DAW_TEST_ASSERT(ran < 104 && quiet && param_once && woke,
                      "asleep in silence (%d of 104 blocks run), a "
                      "parameter wakes it a block, a note for good",
                      ran);
    }

    else {
      DAW_TEST_ASSERT(ran == 104 && g_count == 109,
                      "without daw_plan_sleep every block runs (%d)", ran);
    }

    daw_plan_free(plan);
  }

  DAW_TEST_ASSERT(daw_rt_violations == 0, "no allocation or lock (%d)",
                  daw_rt_violations);
  daw_project_free(song);
}

/* the segments' shapes (FL's types): their ends, their counts, a hold
 * and steps by the tension, the plan's frames the same */
static void test_env_shapes(void) {
  int ends = 1;
  for (int k = 0; k < DAW_AUTO_SHAPES; k++) {
    for (int ci = -2; ci <= 2; ci++) {
      const float c = 0.5f * (float)ci;
      const double a = daw_env_seg(0.0, c, (uint8_t)k);
      const double b = daw_env_seg(1.0, c, (uint8_t)k);

      if (fabs(a) > 1e-9 || (k != DAW_AUTO_HOLD && fabs(b - 1.0) > 1e-9)) {
        printf("    (%s at %g: %g .. %g)\n", daw_env_shape_id((uint8_t)k),
               (double)c, a, b);
        ends = 0;
      }
    }
  }

  DAW_TEST_ASSERT(ends, "every shape from the first value to the second (a "
                        "hold's held)");
  DAW_TEST_ASSERT(daw_env_count(-1.0f) == 1 && daw_env_count(0.0f) == 9 &&
                      daw_env_count(1.0f) == 32 && daw_env_count(5.0f) == 32,
                  "the counts: 1, 9, 32");
  DAW_TEST_ASSERT(daw_env_seg(0.5, 0.3f, DAW_AUTO_CURVE) ==
                      daw_env_shape(0.5, 0.3f),
                  "a curve: the power bend as before");
  DAW_TEST_ASSERT(
      daw_env_seg(0.5, 1.0f, DAW_AUTO_EXP) < daw_env_shape(0.5, 1.0f) &&
          daw_env_seg(0.5, -1.0f, DAW_AUTO_EXP) > daw_env_shape(0.5, -1.0f) &&
          daw_env_seg(0.5, 0.0f, DAW_AUTO_EXP) == 0.5,
      "an exponential steeper either way, straight at 0");
  DAW_TEST_ASSERT(fabs(daw_env_seg(0.5, 0.7f, DAW_AUTO_SCURVE) - 0.5) < 1e-9 &&
                      daw_env_seg(0.25, 0.7f, DAW_AUTO_SCURVE) < 0.25 &&
                      daw_env_seg(0.25, -0.7f, DAW_AUTO_SCURVE) > 0.25,
                  "a double curve through the middle, eased or shelved");
  /* stairs at -1: two levels; pulses at -1: low, then high */
  DAW_TEST_ASSERT(daw_env_seg(0.49, -1.0f, DAW_AUTO_STAIRS) == 0.0 &&
                      daw_env_seg(0.51, -1.0f, DAW_AUTO_STAIRS) == 1.0 &&
                      daw_env_seg(0.3, -1.0f, DAW_AUTO_PULSE) == 0.0 &&
                      daw_env_seg(0.7, -1.0f, DAW_AUTO_PULSE) == 1.0 &&
                      fabs(daw_env_seg(0.5, -1.0f, DAW_AUTO_WAVE) - 0.5) < 1e-9,
                  "stairs, a pulse, a wave at their fewest");
  int steps = 0;
  double last = -1.0;

  for (int i = 0; i < 1000; i++) {
    const double value = daw_env_seg(i / 1000.0, 0.0f, DAW_AUTO_STAIRS);
    steps += value != last;
    last = value;
  }

  DAW_TEST_ASSERT(steps == 10, "nine steps at 0: ten levels (%d)", steps);
  DAW_TEST_ASSERT(daw_env_shape_of("smooth-stairs") == DAW_AUTO_SMOOTH_STAIRS &&
                      daw_env_shape_of("spline") == -1 &&
                      !strcmp(daw_env_shape_id(DAW_AUTO_HOLD), "hold"),
                  "the file's names both ways");
  const int64_t frame[2] = {0, 1000};
  const float value[2] = {0.2f, 0.8f};
  const float curve[2] = {0.0f, 0.0f};
  const uint8_t shape[2] = {DAW_AUTO_HOLD, DAW_AUTO_CURVE};
  DAW_TEST_ASSERT(
      fabs(daw_env_at_frames(frame, value, curve, shape, 2, 999) - 0.2) <
              1e-6 &&
          fabs(daw_env_at_frames(frame, value, curve, shape, 2, 1000) - 0.8) <
              1e-6,
      "the plan's: a hold held to the next point");
  DAW_ENVELOPE env = {0};

  daw_env_insert(&env, 0, 0.0f);
  daw_env_insert(&env, 50, 0.5f);
  daw_env_insert(&env, 100, 1.0f);
  env.points[0].shape = DAW_AUTO_HOLD;
  DAW_TEST_ASSERT(daw_env_thin(&env, 0.01f) == 0 && env.n_points == 3,
                  "a held segment's point not thinned out");
  free(env.points);
}

static void test_envelopes(void) {
  DAW_ENVELOPE env = {0};
  daw_env_insert(&env, 100, 1.0f);
  daw_env_insert(&env, 0, 0.0f);
  daw_env_insert(&env, 200, 0.0f);
  DAW_TEST_ASSERT(
      env.n_points == 3 && env.points[0].tick == 0 &&
          env.points[1].tick == 100 && daw_env_at(&env, -5) == 0.0 &&
          daw_env_at(&env, 50) == 0.5 && daw_env_at(&env, 150) == 0.5 &&
          daw_env_at(&env, 900) == 0.0,
      "in order; held before and after, straight between");
  env.points[0].curve = 1.0f;
  DAW_TEST_ASSERT(daw_env_at(&env, 50) < 0.1 && daw_env_shape(0.5, -1.0f) > 0.9,
                  "a curve late (0.5^4), one early");
  env.points[0].curve = 0.0f;
  daw_env_insert(&env, 50, 0.5f);
  daw_env_insert(&env, 75, 0.75f);
  daw_env_insert(&env, 150, 0.6f);
  const size_t gone = daw_env_thin(&env, 0.01f);

  DAW_TEST_ASSERT(gone == 2 && env.n_points == 4 && env.points[2].tick == 150,
                  "thinned: the two on the line out, 0.6 kept (%zu)", gone);
  daw_env_clear(&env, 100, 200);
  DAW_TEST_ASSERT(env.n_points == 2 && env.points[1].tick == 200,
                  "a range cleared");
  free(env.points);
}

/* d5d: stems -- each track as the master gets it, summing to the mix; a
 * group's its children through it; a return's its sends; a range a slice
 * of the whole */
static void test_stems(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track = midi(song, "a", -1, 60, 1.0f);
  DAW_TRACK *track_g = daw_track_add(song, "g", DAW_TRACK_GROUP, -1);

  midi(song, "b", 1, 64, 1.0f);
  track->chain.mixer.volume = 0.5f;
  track_g->chain.mixer.volume = 0.5f;
  static float st[4][FRAMES * 2];
  float *stems[4] = {st[0], st[1], st[2], st[3]};
  memset(st, 0x7f, sizeof st); /* zeroed by the render */
  DAW_RENDER render;
  char err[256];

  DAW_TEST_ASSERT(daw_render_open(&render, song, 0, err, sizeof err),
                  "opened (%s)", err);
  memset(&got, 0, sizeof got);
  const size_t count = daw_render_next_stems(&render, got.s, stems, 3, FRAMES);
  daw_render_close(&render);
  int sums = 1;
  int child = 1;

  for (size_t k = 0; k < count * 2; k++) {
    sums &= got.s[k] == st[0][k] + st[1][k];
    child &= st[1][k] == st[2][k] * 0.5f;
  }

  alone(&want, 60, 0.5f);
  DAW_TEST_ASSERT(count == FRAMES && sums && child &&
                      !memcmp(st[0], want.s, sizeof want.s),
                  "a and the group sum to the mix; the group its child at "
                  "0.5; a as alone");
  /* a range: the same frames as the whole render has there */
  DAW_TEST_ASSERT(daw_render_open(&render, song, 0, err, sizeof err), "again");
  static float part[1000 * 2];
  daw_render_range(&render, 2000, 3000);
  const size_t len = daw_render_next(&render, part, 2000);

  daw_render_close(&render);
  DAW_TEST_ASSERT(len == 1000 && !memcmp(part, got.s + 2000 * 2, sizeof part),
                  "frames 2000..3000 alone: the whole's, bit for bit");
  daw_project_free(song);
}

/* --- latency moving (d9c) -------------------------------------------------
 * A LATER switched while it plays (as daw_engine_param does): the plan
 * says its latency moved, the one built from it at SWAP aligns again,
 * its resized delays carrying what they held. */

#define SWAP 3000

/* `project` rendered, LATER `device` switched to on at AT, the plan built
 * again at SWAP: into got; the new plan's latency, and how much later than
 * the render opened with (what got is late by, from the swap on); 0 if the
 * switch wasn't seen (moved, the device's figure) or the new plan still says
 * moved */
static int switched(DAW_PROJECT *project, DAW_DEVICE *device, int on,
                    int64_t *after, int64_t *by) {
  DAW_RENDER render;
  char err[256];

  memset(&got, 0, sizeof got);
  *after = -1;

  if (!daw_render_open(&render, project, 0, err, sizeof err)) {
    printf("  render: %s\n", err);
    return 0;
  }

  render.cut = 1; /* blocks end where the calls' frames do */
  daw_render_next(&render, got.s, AT);
  const int before = daw_rt_violations;
  daw_rt_guarded = 1;
  int ok = daw_plan_param(render.plan, device->id, 0, on ? 1.0f : 0.0f) &&
           !daw_plan_latency_moved(render.plan);

  daw_render_next(&render, got.s + AT * 2, SWAP - AT);
  daw_rt_guarded = 0;
  ok = ok && daw_plan_latency_moved(render.plan) &&
       daw_plan_device_latency(render.plan, device->id) == (on ? LATE_N : 0);
  device->params[0] = on ? 1.0f : 0.0f;
  DAW_PLAN *next = daw_plan_build(project, render.plan, err, sizeof err);

  if (!next) {
    daw_render_close(&render);
    return 0;
  }

  ok = ok && !daw_plan_latency_moved(next);
  *after = daw_plan_latency(next);
  *by = *after - render.lat;
  daw_rt_guarded = 1;
  daw_plan_start(next);
  daw_rt_guarded = 0;
  daw_plan_free(render.plan);
  render.plan = next;
  daw_rt_guarded = 1;
  daw_render_next(&render, got.s + SWAP * 2, FRAMES - SWAP);
  daw_rt_guarded = 0;
  daw_render_close(&render);

  return ok && daw_rt_violations == before;
}

/* got from frame `from` on the same as want `by` frames later */
static int late_by(int64_t by, int64_t from) {
  for (int64_t frame = from; frame < FRAMES && frame - by < FRAMES; frame++) {
    if (memcmp(got.s + frame * 2, want.s + (frame - by) * 2,
               2 * sizeof(float))) {
      return 0;
    }
  }

  return 1;
}

static void test_latency_moves(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track_a = midi(song, "a", -1, 60, 1.0f);
  DAW_TRACK *track_b = midi(song, "b", -1, 60, 1.0f);

  track_a->chain.mixer.volume = 0.5f;
  track_b->chain.mixer.volume = 0.5f;
  DAW_DEVICE *device = later(&track_a->chain);
  alone(&want, 60, 1.0f);
  int64_t after;
  int64_t by;
  int ok = switched(song, device, 1, &after, &by);

  DAW_TEST_ASSERT(ok && after == LATE_N && by == LATE_N &&
                      late_by(by, SWAP + LATE_N) &&
                      !late_by(by, SWAP + LATE_N - 1),
                  "a lookahead switched on live: seen, the plan built again "
                  "LATE_N late and aligned once b's new delay is full "
                  "(%lld)",
                  (long long)after);
  daw_project_free(song);

  /* a delay resized: what it held carried over */
  song = project();
  track_a = midi(song, "a", -1, 60, 1.0f);
  track_b = midi(song, "b", -1, 60, 1.0f);
  track_a->chain.mixer.volume = 0.5f;
  track_b->chain.mixer.volume = 0.5f;
  late(&track_a->chain);
  device = later(&track_a->chain);
  ok = switched(song, device, 1, &after, &by);
  DAW_TEST_ASSERT(ok && after == 2 * LATE_N && by == LATE_N &&
                      late_by(by, SWAP + LATE_N),
                  "b's delay grown from LATE_N to 2 LATE_N: its LATE_N "
                  "frames kept, aligned LATE_N after the swap (not 2 "
                  "LATE_N)");
  ok = switched(song, device, 0, &after, &by);
  DAW_TEST_ASSERT(ok && after == LATE_N && by == -LATE_N && late_by(by, SWAP),
                  "shrunk back to LATE_N: aligned from the swap's frame, "
                  "nothing silent");
  daw_project_free(song);
}

/* Reduced Latency When Monitoring (d9c): a live plan's monitored track
 * isn't delayed to the rest, nor the rest to it; offline it is */
static int64_t live_latency(const DAW_PROJECT *project, size_t *delays) {
  char err[256];
  DAW_PLAN *plan = daw_plan_build_live(project, NULL, NULL, err, sizeof err);
  const int64_t latency = plan ? daw_plan_latency(plan) : -1;

  *delays = plan ? daw_plan_delays(plan) : 0;
  daw_plan_free(plan);
  return latency;
}

static void test_reduced_latency(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track_a = midi(song, "a", -1, 60, 1.0f);
  DAW_TRACK *track_b = midi(song, "b", -1, 60, 1.0f);

  late(&track_b->chain);
  track_a->arm = 1;
  size_t off;
  size_t on;
  const int64_t l_off = live_latency(song, &off);
  song->reduced_latency = 1;
  const int64_t l_on = live_latency(song, &on);
  size_t offline = 0;

  DAW_TEST_ASSERT(l_off == LATE_N && off == 2 && l_on == LATE_N && on == 1 &&
                      latency_of(song, &offline) == LATE_N && offline == 2,
                  "an armed track beside a late one: delayed to it, but not "
                  "with the option on (its stem still is); offline always "
                  "(%zu, %zu, %zu delays)",
                  off, on, offline);
  daw_project_free(song);
  song = project();
  track_a = midi(song, "a", -1, 60, 1.0f);
  midi(song, "b", -1, 60, 1.0f);
  late(&track_a->chain);
  track_a->arm = 1;
  song->reduced_latency = 1;
  DAW_TEST_ASSERT(live_latency(song, &on) == 0 && on == 0 &&
                      latency_of(song, &offline) == LATE_N && offline == 2,
                  "the armed track late itself: the rest not delayed for it, "
                  "the song not late (%zu delays)",
                  on);
  track_a->arm = 0;
  track_a->monitor = DAW_MONITOR_IN;
  DAW_TEST_ASSERT(live_latency(song, &on) == 0 && on == 0,
                  "a MIDI track on In, unarmed: monitored, heard early (m3)");
  track_a->arm = 1;
  track_a->monitor = DAW_MONITOR_OFF;
  DAW_TEST_ASSERT(live_latency(song, &on) == LATE_N && on == 2,
                  "armed with its monitoring off: not monitored, aligned");
  daw_project_free(song);

  /* an audio track on In, in a group with a late sibling */
  song = project();
  DAW_TRACK *track = daw_track_add(song, "g", DAW_TRACK_GROUP, -1);
  DAW_TRACK *in_track = daw_track_add(song, "in", DAW_TRACK_AUDIO, 0);

  midi(song, "late", 0, 60, 1.0f);
  late(&song->tracks[2]->chain);
  in_track->monitor = DAW_MONITOR_IN;
  song->reduced_latency = 1;
  (void)track;
  DAW_TEST_ASSERT(live_latency(song, &on) == LATE_N && on == 1,
                  "an audio track on In inside a group: not delayed to its "
                  "late sibling (its stem is: %zu delays)",
                  on);
  in_track->monitor = DAW_MONITOR_AUTO;
  DAW_TEST_ASSERT(live_latency(song, &on) == LATE_N && on == 2,
                  "on Auto unarmed: aligned");
  daw_project_free(song);
}

/* notes/daw-threads.md p0: what each op would wait for on
 * other threads -- sibling tracks nothing of each other, their group
 * both, a keyed device its key, a return every track */
static int op_of(const DAW_PLAN *plan, uint32_t device_id) {
  for (size_t i = 0; i < daw_plan_ops(plan); i++) {
    uint32_t id;
    if (!strcmp(daw_plan_op(plan, i, &id), "device") && id == device_id) {
      return (int)i;
    }
  }

  return -1;
}

/* op j is among what op i waits for, through any number of others */
static int waits(const DAW_PLAN *plan, int i, int j) {
  if (i < 0 || j < 0) {
    return 0;
  }

  size_t len;
  const uint32_t *data = daw_plan_op_deps(plan, (size_t)i, &len);

  for (size_t k = 0; k < len; k++) {
    if (data[k] < (uint32_t)i &&
        ((int)data[k] == j || waits(plan, (int)data[k], j))) {
      return 1;
    }
  }

  return 0;
}

static void test_deps(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track = daw_track_add(song, "g", DAW_TRACK_GROUP, -1);
  DAW_TRACK *track_a = midi(song, "a", 0, 60, 1.0f);
  DAW_TRACK *track_b = midi(song, "b", 0, 60, 1.0f);
  DAW_TRACK *track_c = daw_track_add(song, "c", DAW_TRACK_MIDI, -1);
  DAW_TRACK *track_r = daw_track_add(song, "R", DAW_TRACK_RETURN, -1);
  const uint32_t va = track_a->chain.devices[0]->id;
  const uint32_t vb = track_b->chain.devices[0]->id;
  const uint32_t ga = daw_chain_add(&track->chain, "daw.saturator")->id;
  const uint32_t kc =
      keyed(&track_c->chain, &KEYED, track_b, DAW_TAP_POST_FX)->id;
  const uint32_t rr = daw_chain_add(&track_r->chain, "daw.saturator")->id;
  const uint32_t mm = daw_chain_add(&song->master, "daw.saturator")->id;
  track_a->chain.mixer.send[0] = 0.5f;
  char err[128] = "";
  DAW_PLAN *plan = daw_plan_build(song, NULL, err, sizeof(err));

  DAW_TEST_ASSERT(plan != NULL, "built: %s", err);
  if (!plan) {
    daw_project_free(song);
    return;
  }

  int ok = 1;
  for (size_t i = 0; i < daw_plan_ops(plan); i++) {
    size_t len;
    const uint32_t *data = daw_plan_op_deps(plan, i, &len);

    for (size_t k = 0; k < len; k++) {
      ok &= data[k] < i;
    }
  }

  DAW_TEST_ASSERT(ok, "every op waits only for ops before it");
  const int oa = op_of(plan, va);
  const int ob = op_of(plan, vb);
  const int og = op_of(plan, ga);
  const int oc = op_of(plan, kc);
  const int orr = op_of(plan, rr);
  const int om = op_of(plan, mm);

  DAW_TEST_ASSERT(oa >= 0 && ob >= 0 && og >= 0 && oc >= 0 && orr >= 0 &&
                      om >= 0,
                  "every device has its op");
  DAW_TEST_ASSERT(!waits(plan, ob, oa) && !waits(plan, oa, ob),
                  "sibling tracks wait for nothing of each other");
  DAW_TEST_ASSERT(waits(plan, og, oa) && waits(plan, og, ob),
                  "their group waits for both");
  DAW_TEST_ASSERT(waits(plan, oc, ob) && !waits(plan, oc, oa),
                  "a keyed device waits for its key, not its key's sibling");
  /* every track's sends are in the plan, off or not (they glide in) */
  DAW_TEST_ASSERT(waits(plan, orr, oa) && waits(plan, orr, og) &&
                      waits(plan, orr, oc),
                  "a return waits for every track, its sends off or not");
  DAW_TEST_ASSERT(waits(plan, om, og) && waits(plan, om, oc) &&
                      waits(plan, om, orr),
                  "the master waits for everything under it");
  daw_plan_free(plan);
  daw_project_free(song);
}

/* p1: the ops in any order their dependencies allow give the same bits
 * -- groups, a rack in parallel and one split into bands, sends into two
 * returns, a sidechain, delays (state carried block to block) */
static void render_shuffled(DAW_PROJECT *project, OUT *output, uint64_t seed) {
  DAW_RENDER render;
  char err[256];

  memset(output, 0, sizeof(*output));
  if (!daw_render_open(&render, project, 0, err, sizeof(err))) {
    printf("  render: %s\n", err);
    return;
  }

  if (seed && !daw_plan_shuffle(render.plan, seed)) {
    printf("  shuffle: out of memory\n");
  }

  for (size_t done = 0; done < FRAMES;) {
    const size_t len =
        daw_render_next(&render, output->s + done * 2,
                        FRAMES - done < 256 ? FRAMES - done : 256);
    if (!len) {
      break;
    }

    done += len;
  }

  daw_render_close(&render);
}

/* groups, a rack in parallel and one split into bands, sends into two
 * returns (one track's at 0: b's), a sidechain, delays */
static DAW_PROJECT *busy_project(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track = daw_track_add(song, "g", DAW_TRACK_GROUP, -1);
  DAW_TRACK *track_a = midi(song, "a", 0, 60, 1.0f);
  DAW_TRACK *track_b = midi(song, "b", 0, 64, 0.8f);
  DAW_TRACK *track_c = midi(song, "c", -1, 67, 0.6f);
  DAW_TRACK *track_k = daw_track_add(song, "k", DAW_TRACK_MIDI, -1);

  daw_track_add(song, "R1", DAW_TRACK_RETURN, -1);
  daw_track_add(song, "R2", DAW_TRACK_RETURN, -1);
  DAW_TRACK *r1 = song->tracks[daw_project_first_return(song)];
  DAW_TRACK *r2 = song->tracks[daw_project_first_return(song) + 1];

  daw_chain_add(&track_a->chain, "daw.saturator");
  daw_chain_add(&track_b->chain, "daw.delay");
  DAW_DEVICE *par = daw_chain_add(&track->chain, DAW_EFFECT_RACK);

  daw_chain_add(daw_rack_add_chain(par, "x"), "daw.delay");
  daw_chain_add(daw_rack_add_chain(par, "y"), "daw.saturator");
  DAW_DEVICE *bands = daw_chain_add(&track_c->chain, DAW_EFFECT_RACK);

  bands->split = DAW_RACK_BANDS;
  daw_chain_add(daw_rack_add_chain(bands, "lo"), "daw.saturator");
  daw_chain_add(daw_rack_add_chain(bands, "hi"), "daw.delay");
  keyed(&track_k->chain, &KEYED, track_b, DAW_TAP_POST_FX);
  daw_chain_add(&r1->chain, "daw.delay");
  daw_chain_add(&r2->chain, "daw.saturator");
  daw_chain_add(&song->master, "daw.saturator");
  track_a->chain.mixer.send[0] = 0.5f;
  track_c->chain.mixer.send[1] = 0.25f;
  track->chain.mixer.send[0] = 0.125f;

  return song;
}

static void test_shuffle(void) {
  DAW_PROJECT *project = busy_project();
  render_shuffled(project, &want, 0);
  DAW_TEST_ASSERT(!silent(&want), "it plays");
  int all = 1;
  int moved = 0;

  for (uint64_t seed = 1; seed <= 16; seed++) {
    render_shuffled(project, &got, seed * 0x9e3779b97f4a7c15u);
    all &= same(&got, &want);
  }

  DAW_TEST_ASSERT(all, "16 orders the dependencies allow: the same bits");
  char err[128];
  DAW_PLAN *plan = daw_plan_build(project, NULL, err, sizeof(err));
  DAW_PLAN *sh = daw_plan_build(project, NULL, err, sizeof(err));

  if (plan && sh && daw_plan_shuffle(sh, 7)) {
    for (size_t i = 0; i < daw_plan_ops(plan); i++) {
      uint32_t x;
      uint32_t y;
      moved |=
          strcmp(daw_plan_op(plan, i, &x), daw_plan_op(sh, i, &y)) || x != y;
    }
  }

  DAW_TEST_ASSERT(moved, "a shuffle does move the ops");
  daw_plan_free(plan);
  daw_plan_free(sh);
  daw_project_free(project);
}

/* playing ahead (notes/daw-threads.md a1): which tracks can go
 * ahead, and the project as two plans -- the ahead tracks first, the
 * rest taking their outputs -- the same bits as one: an ahead group's
 * tracks' sends taken in the whole plan's order, a late track inside it
 * (its group's sum delayed after its send read it), a fader lane there;
 * on one thread and on a pool */
static void render_split(DAW_PROJECT *project, OUT *output, DAW_POOL *pool,
                         size_t *slots) {
  DAW_RENDER render;
  DAW_HOST host = {.pool = pool};
  char err[256] = "";

  memset(output, 0, sizeof(*output));
  if (!daw_render_open_split(&render, project, 0, &host, err, sizeof(err))) {
    printf("  render: %s\n", err);
    return;
  }

  *slots = daw_plan_slots(render.ahead);
  for (size_t done = 0; done < FRAMES;) {
    const size_t len =
        daw_render_next(&render, output->s + done * 2,
                        FRAMES - done < 256 ? FRAMES - done : 256);
    if (!len) {
      break;
    }

    done += len;
  }

  daw_render_close(&render);
}

static void test_ahead(void) {
  DAW_PROJECT *song = busy_project();
  uint8_t ahead[8];

  /* `track` (b inside keys k), a, b, c, k, R1, R2 */
  daw_plan_ahead_tracks(song, 0, ahead);
  DAW_TEST_ASSERT(!ahead[0] && ahead[1] && !ahead[2] && ahead[3] && !ahead[4] &&
                      !ahead[5] && !ahead[6],
                  "ahead: a and c; not b and k (a sidechain), g (b inside), "
                  "the returns");
  daw_plan_ahead_tracks(song, song->tracks[3]->id, ahead);
  DAW_TEST_ASSERT(!ahead[3] && ahead[1], "the MIDI keyboard's track kept live");
  song->tracks[1]->arm = 1;
  daw_plan_ahead_tracks(song, 0, ahead);
  DAW_TEST_ASSERT(!ahead[1], "an armed track live");
  song->tracks[1]->arm = 0;
  render_shuffled(song, &want, 0);
  size_t slots = 0;

  render_split(song, &got, NULL, &slots);
  DAW_TEST_ASSERT(slots == 2 && same(&got, &want),
                  "two tracks ahead: the same bits (%zu slots)", slots);
  daw_project_free(song);

  song = project();
  DAW_TRACK *track = daw_track_add(song, "g", DAW_TRACK_GROUP, -1);
  DAW_TRACK *track_x = midi(song, "x", 0, 60, 1.0f);
  DAW_TRACK *track_y = midi(song, "y", 0, 64, 0.8f);

  midi(song, "z", -1, 67, 0.6f);
  daw_track_add(song, "R1", DAW_TRACK_RETURN, -1);
  DAW_TRACK *r1 = song->tracks[daw_project_first_return(song)];

  daw_chain_add(&track_x->chain, "daw.delay");
  late(&track_y->chain);
  daw_chain_add(&track->chain, "daw.saturator");
  daw_chain_add(&r1->chain, "daw.delay");
  daw_chain_add(&song->master, "daw.saturator");
  track_x->chain.mixer.send[0] = 0.5f;
  track_y->chain.mixer.send[0] = 0.25f;
  track->chain.mixer.send[0] = 0.125f;
  DAW_ENVELOPE *volume_env =
      daw_env_get(track_x, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);

  daw_env_insert(volume_env, 0, 0.8f);
  daw_env_insert(volume_env, BEAT / 16, 0.3f);
  daw_plan_ahead_tracks(song, 0, ahead);
  DAW_TEST_ASSERT(ahead[0] && ahead[1] && ahead[2] && ahead[3] && !ahead[4],
                  "a group ahead with its tracks");
  render_shuffled(song, &want, 0);
  render_split(song, &got, NULL, &slots);
  DAW_TEST_ASSERT(!silent(&want) && slots == 4 && same(&got, &want),
                  "a group ahead, its tracks' sends taken, one late inside: "
                  "the same bits (%zu slots)",
                  slots);
  DAW_POOL *pool = daw_pool_new(4);

  render_split(song, &other, pool, &slots);
  DAW_TEST_ASSERT(pool && same(&other, &want), "on 4 threads too");
  daw_pool_free(pool);
  daw_project_free(song);
}

/* p2: the ops on a pool's threads, the same bits as on one -- the
 * blocks as they come, a silent send's wait freed, then a send turned
 * up, a track muted and soloed while it renders; nothing allocated on any
 * thread meanwhile */
static void render_moving(DAW_PROJECT *project, OUT *output, DAW_POOL *pool) {
  DAW_RENDER render;
  DAW_HOST host = {.pool = pool};
  char err[256];

  memset(output, 0, sizeof(*output));
  if (!daw_render_open_host(&render, project, 0, &host, err, sizeof(err))) {
    printf("  render: %s\n", err);
    return;
  }

  const uint32_t b = project->tracks[2]->id;
  const uint32_t c = project->tracks[3]->id;
  size_t done = 0;

  for (int k = 0; done < FRAMES; k++) {
    if (k == 4) {
      daw_plan_send(render.plan, b, 0, 0.7f);
    }

    else if (k == 9) {
      daw_plan_track(render.plan, c, 1, 0);
    }

    else if (k == 14) {
      daw_plan_track(render.plan, c, 0, 1);
    }

    atomic_store(&daw_rt_guard_all, 1);
    const size_t len =
        daw_render_next(&render, output->s + done * 2,
                        FRAMES - done < 256 ? FRAMES - done : 256);

    atomic_store(&daw_rt_guard_all, 0);
    if (!len) {
      break;
    }

    done += len;
  }

  daw_render_close(&render);
}

static void test_threads(void) {
  DAW_PROJECT *project = busy_project();
  render_shuffled(project, &want, 0);
  render_moving(project, &other, NULL);
  int still = 1;
  int moving = 1;

  for (unsigned count = 2; count <= 8; count *= 2) {
    DAW_POOL *pool = daw_pool_new(count);
    DAW_TEST_ASSERT(pool && daw_pool_threads(pool) == count, "%u threads",
                    count);

    for (int repeats = 0; pool && repeats < 4; repeats++) {
      DAW_RENDER render;
      DAW_HOST host = {.pool = pool};
      char err[256];

      memset(&got, 0, sizeof(got));
      if (daw_render_open_host(&render, project, 0, &host, err, sizeof(err))) {
        for (size_t done = 0; done < FRAMES;) {
          atomic_store(&daw_rt_guard_all, 1);
          const size_t part =
              daw_render_next(&render, got.s + done * 2,
                              FRAMES - done < 256 ? FRAMES - done : 256);

          atomic_store(&daw_rt_guard_all, 0);
          if (!part) {
            break;
          }

          done += part;
        }

        daw_render_close(&render);
      }

      still &= same(&got, &want);
      render_moving(project, &got, pool);
      moving &= same(&got, &other);
    }

    daw_pool_free(pool);
  }

  DAW_TEST_ASSERT(!same(&want, &other), "the moves move it");
  DAW_TEST_ASSERT(still, "2, 4, 8 threads, four renders each: the same bits");
  DAW_TEST_ASSERT(moving, "and with a send, a mute and a solo moved meanwhile");
  DAW_TEST_ASSERT(daw_rt_violations == 0,
                  "no allocation or lock on any thread (%d)",
                  daw_rt_violations);
  daw_project_free(project);
}

/* a fader's step lands on its frame whatever the plan's latency: the
 * same with another track LATE_N late (a chopped vocal's: its
 * volume's step 0.39 s late in one render, on time in the other) */
static int64_t step_at(int late_too, int grouped) {
  DAW_PROJECT *song = project();
  const int g = grouped ? 0 : -1;

  if (grouped) {
    daw_track_add(song, "group", DAW_TRACK_GROUP, -1);
  }

  DAW_TRACK *track = daw_track_add(song, "a", DAW_TRACK_MIDI, g);
  keyed(&track->chain, &KEYED, NULL, DAW_TAP_POST_FX); /* 0.5 */
  DAW_TRACK *late_track = daw_track_add(song, "late", DAW_TRACK_AUDIO, g);

  if (late_too) {
    late(&late_track->chain);
  }

  DAW_ENVELOPE *volume_env =
      daw_env_get(track, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  const float zero =
      (float)daw_param_to_norm(&daw_mixer_params[DAW_MIXER_VOLUME], 0.0f);

  daw_env_insert(volume_env, 0, zero);
  daw_env_insert(volume_env, BEAT, zero);
  daw_env_insert(volume_env, BEAT, 0.0f); /* a step, as FL's are */
  DAW_RENDER render;
  char err[256];
  static float out[48000 * 2];
  int64_t at = -1;

  if (daw_render_open(&render, song, 0, err, sizeof err)) {
    const size_t count = daw_render_next(&render, out, 48000);
    for (size_t i = 0; i < count && at < 0; i++) {
      at = out[2 * i] < 0.25f && i > 0 ? (int64_t)i : -1;
    }

    daw_render_close(&render);
  }

  daw_project_free(song);
  return at;
}

/* the same read off the track's stem, LATE on its group's own chain (who
 * are u's pre master): the stem's step on its frame too */
static int64_t stem_step_at(int late_parent) {
  DAW_PROJECT *song = project();
  DAW_TRACK *group_track = daw_track_add(song, "group", DAW_TRACK_GROUP, -1);

  if (late_parent) {
    late(&group_track->chain);
  }

  DAW_TRACK *track = daw_track_add(song, "a", DAW_TRACK_MIDI, 0);
  keyed(&track->chain, &KEYED, NULL, DAW_TAP_POST_FX); /* 0.5 */
  DAW_ENVELOPE *volume_env =
      daw_env_get(track, DAW_AUTO_MIXER, 0, DAW_MIXER_VOLUME);
  const float zero =
      (float)daw_param_to_norm(&daw_mixer_params[DAW_MIXER_VOLUME], 0.0f);

  daw_env_insert(volume_env, 0, zero);
  daw_env_insert(volume_env, BEAT, zero);
  daw_env_insert(volume_env, BEAT, 0.0f);
  DAW_RENDER render;
  char err[256];
  static float out[48000 * 2];
  static float st0[48000 * 2];
  static float st1[48000 * 2];
  float *stems[2] = {st0, st1};
  int64_t at = -1;

  if (daw_render_open(&render, song, 0, err, sizeof err)) {
    const size_t count = daw_render_next_stems(&render, out, stems, 2, 48000);
    for (size_t i = 0; i < count && at < 0; i++) {
      at = st1[2 * i] < 0.25f && i > 0 ? (int64_t)i : -1;
    }

    daw_render_close(&render);
  }

  daw_project_free(song);
  return at;
}

static void test_automation_late(void) {
  const int64_t a = step_at(0, 0);
  const int64_t b = step_at(1, 0);
  const int64_t at = step_at(1, 1);
  DAW_TEST_ASSERT(a > 0 && a == b && a == at,
                  "a fader's step at frame %lld, %lld with another track %d "
                  "late, %lld with it a sibling in a group",
                  (long long)a, (long long)b, LATE_N, (long long)at);
  const int64_t delta = stem_step_at(0);
  const int64_t found_at = stem_step_at(1);

  DAW_TEST_ASSERT(delta > 0 && delta == found_at,
                  "on the track's stem: at %lld, %lld with its group %d late",
                  (long long)delta, (long long)found_at, LATE_N);
}

/* --- the song's block grid (render.h) ---------------------------------------
 * BLOCKY plays its block's length: a plugin whose sound moves with its
 * blocks (Serum 2's, measured). Its track the same whether another track
 * adds latency or not, whatever a caller's frames at a time. */

static size_t blocky_size(const DAW_SETUP *setup) {
  (void)setup;
  return 1;
}

static void blocky_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)state, (void)setup, (void)data;
}

static void blocky_process(void *state, const DAW_PROCESS *proc) {
  (void)state;
  for (uint32_t i = 0; i < proc->frames; i++) {
    proc->io[2 * i] = proc->io[2 * i + 1] = (float)proc->frames * 1e-4f;
  }
}

static const DAW_DEVICE_TYPE BLOCKY = {.id = "test.blocky",
                                       .name = "Blocky",
                                       .role = DAW_ROLE_EFFECT,
                                       .size = blocky_size,
                                       .init = blocky_init,
                                       .set_param = late_set,
                                       .process = blocky_process};

#define GRID_FRAMES 12000

/* the master, the blocky track alone heard, read chunk frames at a time;
 * late: another track LATE_N late */
static void grid_render(int late_too, size_t chunk, float *out) {
  DAW_PROJECT *project = daw_project_new(48000);
  project->length = 8 * DAW_PPQN;
  DAW_TRACK *blocky_track =
      daw_track_add(project, "blocky", DAW_TRACK_AUDIO, -1);
  daw_chain_add(&blocky_track->chain, "udsp.clip")->type = &BLOCKY;
  DAW_TRACK *late_track = daw_track_add(project, "late", DAW_TRACK_AUDIO, -1);

  if (late_too) {
    late(&late_track->chain);
  }

  DAW_RENDER render;
  char err[256];

  memset(out, 0, GRID_FRAMES * 2 * sizeof(float));
  if (daw_render_open(&render, project, 0, err, sizeof err)) {
    for (size_t done = 0; done < GRID_FRAMES;) {
      const size_t part =
          GRID_FRAMES - done < chunk ? GRID_FRAMES - done : chunk;
      const size_t took = daw_render_next(&render, out + done * 2, part);

      if (!took) {
        break;
      }

      done += took;
    }

    daw_render_close(&render);
  }

  daw_project_free(project);
}

static void test_grid(void) {
  static float out_a[GRID_FRAMES * 2];
  static float out_b[GRID_FRAMES * 2];
  static float out_c[GRID_FRAMES * 2];
  static float out_d[GRID_FRAMES * 2];

  grid_render(0, 4096, out_a);
  grid_render(1, 4096, out_b);
  grid_render(0, 777, out_c);
  grid_render(1, 777, out_d);
  DAW_TEST_ASSERT(out_a[0] == DAW_MAX_BLOCK * 1e-4f &&
                      !memcmp(out_a, out_b, sizeof out_a) &&
                      !memcmp(out_a, out_c, sizeof out_a) &&
                      !memcmp(out_a, out_d, sizeof out_a),
                  "a track's blocks on the song's grid: the same with "
                  "another track %d frames late, read 4096 or 777 at a time",
                  LATE_N);
}

int main(void) {
  test_empty();
  test_groups_nest();
  test_track_add_fails();
  test_sum();
  test_mute_and_solo();
  test_instrument_rack_zones();
  test_ctl_events();
  test_selector_and_chain_solo();
  test_effect_rack();
  test_racks_nest();
  test_pan();
  test_sidechain();
  test_receive();
  test_live_fader();
  test_returns();
  test_return_into();
  test_live_send();
  test_live_heard();
  test_compensation();
  test_latency_moves();
  test_reduced_latency();
  test_envelopes();
  test_env_shapes();
  test_automation();
  test_automation_blocks();
  test_sleep();
  test_stems();
  test_deps();
  test_shuffle();
  test_threads();
  test_ahead();
  test_grid();
  test_automation_late();

  return daw_test_summary();
}
