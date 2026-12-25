#include "daw_test.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "engine/control.h"
#include "engine/edit.h"
#include "engine/modulator.h"
#include "engine/plan/plan.h"
#include "engine/render.h"
#include "import/preset.h"
#include "import/project.h"
#include "rt_guard.h"

/* A rack's modulators (d13a): the LFO's and the random one's values tick
 * by tick (engine/modulator.h), synced ones on the grid; through a plan
 * (PROBE writes its parameters as it gets them, at their offsets: left
 * its level, right its tone) a square LFO moving a level on the frame its
 * tick says, at any block size and across a rebuild, the base moved under
 * it, a macro modulated fanning out; the model's routes, saved and read
 * back, undone, pruned. */

#define RATE 48000
#define FRAMES 9600

typedef struct {
  float level, tone;
  int unsorted; /* a queue that wasn't in offset order */
} PROBE_ST;

static const DAW_PARAM_INFO PROBE_PARAMS[] = {
    {0, "level", "", 0.0f, 1.0f, 0.5f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE, 0, NULL},
    {1, "tone", "", 0.0f, 1.0f, 0.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE, 0, NULL},
    {2, "size", "", 0.0f, 1.0f, 0.0f, DAW_SCALE_LINEAR, NULL,
     DAW_PARAM_AUTOMATE | DAW_PARAM_REBUILD, 0, NULL},
};

static size_t probe_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(PROBE_ST);
}

static void probe_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)state, (void)setup, (void)data;
}

static void probe_set(void *state, uint32_t i, float value) {
  PROBE_ST *probe_st = state;
  if (i == 0) {
    probe_st->level = value;
  }

  else if (i == 1) {
    probe_st->tone = value;
  }
}

static void probe_process(void *state, const DAW_PROCESS *proc) {
  PROBE_ST *probe_st = state;
  uint32_t idx = 0;

  for (uint32_t i = 1; i < proc->n_params; i++) {
    probe_st->unsorted |= proc->params[i].offset < proc->params[i - 1].offset;
  }

  for (uint32_t i = 0; i < proc->frames; i++) {
    for (; idx < proc->n_params && proc->params[idx].offset <= i; idx++) {
      probe_set(state, proc->params[idx].index, proc->params[idx].value);
    }

    proc->io[2 * i] = probe_st->level;
    proc->io[2 * i + 1] = probe_st->tone;
  }
}

static const DAW_DEVICE_TYPE PROBE = {.id = "test.probe",
                                      .name = "Probe",
                                      .role = DAW_ROLE_EFFECT,
                                      .n_params = 3,
                                      .params = PROBE_PARAMS,
                                      .size = probe_size,
                                      .init = probe_init,
                                      .set_param = probe_set,
                                      .process = probe_process};

static DAW_DEVICE *probe_add(DAW_CHAIN *chain) {
  DAW_DEVICE *udsp_clip = daw_chain_add(chain, "udsp.clip");
  udsp_clip->type = &PROBE;
  free(udsp_clip->params);
  udsp_clip->params = malloc(3 * sizeof(float));

  for (int i = 0; i < 3; i++) {
    udsp_clip->params[i] = PROBE_PARAMS[i].def;
  }

  return udsp_clip;
}

/* an audio track: an effect rack, PROBE in its chain; modulator 1 a
 * square LFO at 10 Hz (4800 frames a turn: +1 for the first half), its
 * route onto PROBE's level at depth */
static DAW_PROJECT *project(DAW_DEVICE **rack, DAW_DEVICE **probe,
                            float depth) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 8 * DAW_PPQN;
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *receive = daw_chain_add(&track->chain, DAW_EFFECT_RACK);
  DAW_DEVICE *device = probe_add(daw_rack_add_chain(receive, "c"));

  receive->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_LFO;
  receive->params[DAW_RACK_MOD(0, DAW_MOD_SHAPE)] = 4; /* square */
  receive->params[DAW_RACK_MOD(0, DAW_MOD_RATE)] = 10.0f;

  if (depth != 0.0f) {
    daw_mod_route(receive, 0, device, 0, depth);
  }

  *rack = receive;
  *probe = device;
  return project;
}

static float out_a[FRAMES * 2], out_b[FRAMES * 2];

/* frames [from, to) of `project`'s plan into out, blocks of bs */
static void play(DAW_PLAN *plan, const DAW_PROJECT *project, float *out,
                 size_t from, size_t to, uint32_t bs) {
  for (size_t pos = from; pos < to;) {
    const uint32_t count = (uint32_t)(to - pos < bs ? to - pos : bs);
    DAW_TRANSPORT transport;
    daw_transport_at(&transport, &project->tempo, project->rate, (int64_t)pos,
                     1);
    daw_plan_process(plan, out + 2 * pos, count, &transport);
    pos += count;
  }
}

static int render(const DAW_PROJECT *project, float *out, uint32_t bs) {
  char err[256];
  DAW_PLAN *plan = daw_plan_build(project, NULL, err, sizeof err);

  if (!plan) {
    printf("  build: %s\n", err);
    return 0;
  }

  daw_rt_guarded = 1;
  daw_plan_start(plan);
  play(plan, project, out, 0, FRAMES, bs);
  daw_rt_guarded = 0;
  daw_plan_free(plan);

  return 1;
}

/* --- the arithmetic ---------------------------------------------------- */

/* a rack's parameters at their defaults, modulator 1 of kind at a rate
 * whose turn is 16 ticks (2^28 of phase a tick: exact) */
static void params_of(float *pr, int kind, float shape) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *rack = daw_chain_add(&track->chain, DAW_EFFECT_RACK);

  memcpy(pr, rack->params, DAW_RACK_ALL * sizeof(float));
  daw_project_free(project);
  pr[DAW_RACK_MOD(0, DAW_MOD_KIND)] = (float)kind;
  pr[DAW_RACK_MOD(0, DAW_MOD_SHAPE)] = shape;
  pr[DAW_RACK_MOD(0, DAW_MOD_RATE)] = RATE / (32.0f * 16.0f);
}

static void ticks(DAW_MODS *mods, const float *pr, float *values, int count) {
  for (int k = 0; k < count; k++) {
    daw_mods_tick(mods, pr, 120.0, RATE);
    values[k] = mods->m[0].value;
  }
}

static void test_lfo(void) {
  float params[DAW_RACK_ALL];
  float values[32];
  DAW_MODS mods;

  params_of(params, DAW_MOD_LFO, 2); /* saw up */
  daw_mods_init(&mods, 1);
  ticks(&mods, params, values, 17);
  int saw = 1;

  for (int k = 0; k < 17; k++) {
    saw &= values[k] == 2.0f * (float)(k % 16) / 16.0f - 1.0f;
  }

  DAW_TEST_ASSERT(saw, "a saw up: -1 at the first tick, 1/8 up each, round "
                       "after 16");
  params_of(params, DAW_MOD_LFO, 4); /* square */
  params[DAW_RACK_MOD(0, DAW_MOD_PHASE)] = 90.0f;
  daw_mods_init(&mods, 1);
  ticks(&mods, params, values, 16);
  int sq = 1;

  for (int k = 0; k < 16; k++) {
    sq &= values[k] == (k < 4 || k >= 12 ? 1.0f : -1.0f);
  }

  DAW_TEST_ASSERT(sq, "a square a quarter on: +1 for 4 ticks, -1 for 8, +1");
  params[DAW_RACK_MOD(0, DAW_MOD_UNIPOLAR)] = 1.0f;
  daw_mods_init(&mods, 1);
  ticks(&mods, params, values, 8);
  DAW_TEST_ASSERT(values[0] == 1.0f && values[4] == 0.0f,
                  "unipolar: 1 and 0 (%g, %g)", values[0], values[4]);
  /* drawn (its points, the synth's way): up from -1 to 1 by half a
   * cycle, down again to the cycle's end */
  params_of(params, DAW_MOD_LFO, DAW_MOD_DRAWN);
  const float pts[] = {2, 0.0f, -1.0f, 0.0f, 0.5f, 1.0f, 0.0f};

  memcpy(&params[DAW_RACK_MOD(0, DAW_MOD_POINTS)], pts, sizeof pts);
  daw_mods_init(&mods, 1);
  ticks(&mods, params, values, 16);
  DAW_TEST_ASSERT(values[0] == -1.0f && values[4] == 0.0f &&
                      values[8] == 1.0f && values[12] == 0.0f,
                  "drawn: its points -- -1, 0, 1, 0 a quarter apart (%g %g "
                  "%g %g)",
                  values[0], values[4], values[8], values[12]);
  params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_OFF;
  ticks(&mods, params, values, 1);
  DAW_TEST_ASSERT(values[0] == 0.0f, "off: 0");
}

static void test_random(void) {
  float params[DAW_RACK_ALL];
  float values[48];
  DAW_MODS mods;

  params_of(params, DAW_MOD_RANDOM, 0);
  daw_mods_init(&mods, 7);
  ticks(&mods, params, values, 48);
  int held = 1;

  for (int k = 0; k < 48; k++) {
    held &= values[k] == values[k / 16 * 16];
  }

  DAW_TEST_ASSERT(held && values[0] != values[16] && values[16] != values[32] &&
                      values[0] >= -1.0f && values[0] <= 1.0f,
                  "random: held a turn, a new value the next (%g, %g, %g)",
                  values[0], values[16], values[32]);
  DAW_MODS s2;
  float again[48];

  daw_mods_init(&s2, 7);
  ticks(&s2, params, again, 48);
  DAW_TEST_ASSERT(!memcmp(values, again, sizeof again),
                  "the same seed: the same values");
  params[DAW_RACK_MOD(0, DAW_MOD_SMOOTH)] = 100.0f;
  daw_mods_init(&mods, 7);
  ticks(&mods, params, values, 33);
  const float from = mods.m[0].from;
  const float to = mods.m[0].to;
  (void)from;
  DAW_MODS s3;
  daw_mods_init(&s3, 7);

  float w[33];
  ticks(&s3, params, w, 17); /* tick 16: the second turn's start */
  const float a = s3.m[0].from;
  const float b = s3.m[0].to;

  DAW_TEST_ASSERT(w[16] == a && values[24] == a + (b - a) * 0.5f &&
                      values[32] == b && to != b,
                  "smoothed all the way: from the last step's value, half "
                  "way there at half a turn, there at the next");
}

static void test_sync(void) {
  float params[DAW_RACK_ALL];
  float values[1];
  DAW_MODS mods;

  params_of(params, DAW_MOD_LFO, 2); /* saw up */
  params[DAW_RACK_MOD(0, DAW_MOD_SYNC)] = 1.0f;
  params[DAW_RACK_MOD(0, DAW_MOD_DIV)] = 3; /* 1/4: a beat */
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRANSPORT transport;
  daw_transport_at(&transport, &project->tempo, RATE, RATE / 4,
                   1); /* half a beat */
  daw_mods_init(&mods, 1);
  daw_mods_block(&mods, params, &transport, 256, 0);
  ticks(&mods, params, values, 1);
  DAW_TEST_ASSERT(fabsf(values[0]) < 1e-6f,
                  "synced, starting half a beat in: a saw up half way (%g)",
                  values[0]);

  /* on: no jump, no reset; then a jump to the beat */
  for (int k = 1; k < 8; k++) {
    ticks(&mods, params, values, 1);
  }

  const float ran = values[0];
  daw_transport_at(&transport, &project->tempo, RATE, RATE / 4 + 256, 1);
  daw_mods_block(&mods, params, &transport, 256, 0);
  ticks(&mods, params, values, 1);
  const float on = values[0];

  daw_transport_at(&transport, &project->tempo, RATE, RATE, 1); /* two beats */
  daw_mods_block(&mods, params, &transport, 256, 16);
  ticks(&mods, params, values, 1);
  /* 16 frames past the beat: 16 / 24000 of a turn up from -1 */
  const float want = 2.0f * (16.0f / 24000.0f) - 1.0f;

  DAW_TEST_ASSERT(on > ran && fabsf(values[0] - want) < 1e-4f,
                  "running on (%g > %g); a jump onto the beat: there, 16 "
                  "frames on (%g, %g)",
                  on, ran, values[0], want);
  daw_project_free(project);
}

/* --- through the plan -------------------------------------------------- */

static void test_render(void) {
  DAW_DEVICE *rack;
  DAW_DEVICE *device;
  DAW_PROJECT *song = project(&rack, &device, 0.25f);
  daw_rt_violations = 0;
  const int ok = render(song, out_a, 1024);
  DAW_TEST_ASSERT(ok && out_a[0] == 0.75f && out_a[2 * 2399] == 0.75f &&
                      out_a[2 * 2400] == 0.25f && out_a[2 * 4799] == 0.25f &&
                      out_a[2 * 4800] == 0.75f,
                  "the level 0.5 up 0.25 for half a turn, down after, on the "
                  "tick's frame (%g %g %g %g)",
                  out_a[0], out_a[2 * 2399], out_a[2 * 2400], out_a[2 * 4800]);
  int same = 1;
  const uint32_t sizes[] = {37, 1, 100, 333};

  for (size_t k = 0; k < sizeof sizes / sizeof *sizes; k++) {
    render(song, out_b, sizes[k]);
    same &= !memcmp(out_a, out_b, sizeof out_a);
  }

  uint64_t hash = 1469598103934665603ull; /* FNV-1a: the same in every build */
  const unsigned char *by = (const unsigned char *)out_a;

  for (size_t k = 0; k < sizeof out_a; k++) {
    hash = (hash ^ by[k]) * 1099511628211ull;
  }

  DAW_TEST_ASSERT(same, "the same bits in blocks of 37, 1, 100, 333 (%016llx)",
                  (unsigned long long)hash);
  DAW_TEST_ASSERT(daw_rt_violations == 0, "no allocation or lock (%d)",
                  daw_rt_violations);
  /* a list's change point: its knob's travel, the depth's share of it */
  daw_mod_route(rack, 0, device, 0, -1.0f);
  render(song, out_b, 1024);
  DAW_TEST_ASSERT(out_b[0] == 0.0f && out_b[2 * 2400] == 1.0f,
                  "depth -1: clamped at both ends (%g, %g)", out_b[0],
                  out_b[2 * 2400]);
  daw_project_free(song);
}

/* track 0's stem through a render (daw_render: its input the plan's
 * latency ahead), FRAMES of it */
static int stem0(const DAW_PROJECT *project, float *out) {
  DAW_RENDER render;
  char err[256];

  if (!daw_render_open(&render, project, 0, err, sizeof err)) {
    printf("  render: %s\n", err);
    return 0;
  }

  static float master[FRAMES * 2];
  float *stems[1] = {out};

  memset(out, 0, sizeof(float) * FRAMES * 2);
  for (size_t done = 0; done < FRAMES;) {
    float *at[1] = {stems[0] + done * 2};
    const size_t len =
        daw_render_next_stems(&render, master + done * 2, at, 1, FRAMES - done);

    if (!len) {
      break;
    }

    done += len;
  }

  daw_render_close(&render);
  return 1;
}

/* a track's modulation the same whatever the rest of the project delays
 * the plan by: a synced and a free LFO, an unrelated track's limiter
 * looking ahead (the plan's latency) or not */
static void test_latency(void) {
  for (int sync = 0; sync < 2; sync++) {
    DAW_DEVICE *rack;
    DAW_DEVICE *device;
    DAW_PROJECT *song = project(&rack, &device, 0.25f);

    song->length = 64 * DAW_PPQN;
    rack->params[DAW_RACK_MOD(0, DAW_MOD_SYNC)] = (float)sync;
    rack->params[DAW_RACK_MOD(0, DAW_MOD_DIV)] = 6; /* a 32nd: 3000 frames */
    stem0(song, out_a);
    DAW_TRACK *late_track = daw_track_add(song, "late", DAW_TRACK_AUDIO, -1);
    DAW_DEVICE *limiter = daw_chain_add(&late_track->chain, "daw.limiter");

    for (uint32_t i = 0; limiter && i < limiter->type->n_params; i++) {
      if (limiter->type->params[i].id == 4) {
        limiter->params[i] = 0; /* 1.5 ms ahead: 72 frames, off the ticks */
      }
    }

    stem0(song, out_b);
    size_t diff = 0;

    for (size_t k = 0; k < FRAMES * 2; k++) {
      diff += out_a[k] != out_b[k];
    }

    DAW_TEST_ASSERT(limiter && diff == 0,
                    "%s LFO: its track the same with another track's "
                    "lookahead delaying the plan (%zu samples differ)",
                    sync ? "a synced" : "a free", diff);
    daw_project_free(song);
  }
}

/* a rack's modulation lined up with its own input, however late that
 * comes: a limiter looking ahead (72 frames, off the ticks) before the
 * rack on its track, its stem the same as without -- a synced and a
 * free LFO */
static void test_shift(void) {
  for (int sync = 0; sync < 2; sync++) {
    DAW_DEVICE *rack;
    DAW_DEVICE *device;
    DAW_PROJECT *song = project(&rack, &device, 0.25f);

    song->length = 64 * DAW_PPQN;
    rack->params[DAW_RACK_MOD(0, DAW_MOD_SYNC)] = (float)sync;
    rack->params[DAW_RACK_MOD(0, DAW_MOD_DIV)] = 6; /* a 32nd: 3000 frames */
    stem0(song, out_a);
    DAW_DEVICE *limiter =
        daw_chain_insert(&song->tracks[0]->chain, 0, "daw.limiter");

    for (uint32_t i = 0; limiter && i < limiter->type->n_params; i++) {
      if (limiter->type->params[i].id == 4) {
        limiter->params[i] = 0;
      }
    }

    stem0(song, out_b);
    size_t diff = 0;

    for (size_t k = 0; k < FRAMES * 2; k++) {
      diff += out_a[k] != out_b[k];
    }

    DAW_TEST_ASSERT(limiter && diff == 0,
                    "%s LFO: its track the same with a lookahead ahead of "
                    "its rack (%zu samples differ)",
                    sync ? "a synced" : "a free", diff);
    daw_project_free(song);
  }
}

static void test_base(void) {
  DAW_DEVICE *rack;
  DAW_DEVICE *device;
  DAW_PROJECT *song = project(&rack, &device, 0.25f);
  char err[256];
  DAW_PLAN *plan = daw_plan_build(song, NULL, err, sizeof err);

  if (!plan) {
    DAW_TEST_ASSERT(0, "built (%s)", err);
    daw_project_free(song);
    return;
  }

  daw_plan_start(plan);
  play(plan, song, out_a, 0, 1024, 1024);
  daw_plan_param(plan, device->id, 0, 0.6f);
  play(plan, song, out_a, 1024, 3072, 1024);
  float base = 0.0f;
  float now = 0.0f;
  const int v = daw_plan_value(plan, device->id, 0, &base);
  const int count = daw_plan_modulated(plan, device->id, 0, &now);

  DAW_TEST_ASSERT(v && base == 0.6f && count == 2 && fabsf(now - 0.35f) < 1e-6f,
                  "the knob moved under it: its value 0.6, modulated 0.35 "
                  "(%g, %d %g)",
                  base, count, now);
  DAW_TEST_ASSERT(fabsf(out_a[2 * 1024] - 0.85f) < 1e-6f &&
                      fabsf(out_a[2 * 2400] - 0.35f) < 1e-6f,
                  "heard from the block it came in: 0.85, then 0.35 (%g, %g)",
                  out_a[2 * 1024], out_a[2 * 2400]);
  float tone;
  DAW_TEST_ASSERT(daw_plan_modulated(plan, device->id, 1, &tone) == 1 &&
                      tone == 0.0f,
                  "the tone isn't modulated: 1, its value");

  float shown = -1.0f;
  float value = -2.0f;
  float phase = -1.0f;

  DAW_TEST_ASSERT(daw_plan_mod_now(plan, device->id, 0, &shown) == 1 &&
                      shown == now &&
                      daw_plan_mod_now(plan, device->id, 1, &tone) == 0,
                  "the screen's copy: the modulated value (%g), none for the "
                  "tone",
                  shown);
  DAW_TEST_ASSERT(
      daw_plan_rack_mod(plan, rack->id, 0, &value, &phase) == 1 &&
          value >= -1.0f && value <= 1.0f && phase >= 0.0f && phase < 1.0f &&
          daw_plan_rack_mod(plan, rack->id, DAW_RACK_MODS, &value, &phase) ==
              0 &&
          daw_plan_rack_mod(plan, device->id, 0, &value, &phase) == 0,
      "a modulator's value and phase (%g, %g); none past the "
      "eighth or off a rack",
      value, phase);
  daw_plan_free(plan);
  daw_project_free(song);
}

static void test_macro(void) {
  DAW_DEVICE *rack;
  DAW_DEVICE *device;
  DAW_PROJECT *song = project(&rack, &device, 0.0f);

  daw_macro_map(song, rack, 0, device, 1); /* macro 1: the tone, 0..1 */
  daw_mod_route(rack, 0, rack, DAW_RACK_MACRO(0), 0.5f);
  /* modulator 2, an LFO, moves modulator 1's rate */
  rack->params[DAW_RACK_MOD(1, DAW_MOD_KIND)] = DAW_MOD_LFO;
  render(song, out_a, 1024);
  DAW_TEST_ASSERT(fabsf(out_a[1] - 0.5f) < 1e-6f && out_a[2 * 2400 + 1] == 0.0f,
                  "a macro modulated: its mapping moved each tick (%g, %g)",
                  out_a[1], out_a[2 * 2400 + 1]);
  daw_mod_route(rack, 1, rack, DAW_RACK_MOD(0, DAW_MOD_RATE), 0.2f);
  char err[256];
  DAW_PLAN *plan = daw_plan_build(song, NULL, err, sizeof err);
  float rate = 0.0f;
  int count = 0;

  if (plan) {
    daw_plan_start(plan);
    play(plan, song, out_b, 0, 512, 512);
    count = daw_plan_modulated(plan, rack->id, DAW_RACK_MOD(0, DAW_MOD_RATE),
                               &rate);
  }

  DAW_TEST_ASSERT(count == 2 && rate != 10.0f,
                  "a modulator's rate moved by another (%d, %g Hz)", count,
                  rate);
  render(song, out_b, 1024);
  DAW_TEST_ASSERT(memcmp(out_a, out_b, sizeof out_a) != 0,
                  "its square's edges elsewhere");
  daw_plan_free(plan);
  daw_project_free(song);
}

/* a plan built from the one playing keeps the modulators where they are,
 * and their clock */
static void test_rebuild(void) {
  DAW_DEVICE *rack;
  DAW_DEVICE *device;
  DAW_PROJECT *song = project(&rack, &device, 0.25f);

  rack->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_RANDOM;
  rack->params[DAW_RACK_MOD(0, DAW_MOD_RATE)] = 37.0f;
  rack->params[DAW_RACK_MOD(0, DAW_MOD_SMOOTH)] = 50.0f;
  render(song, out_a, 512);
  char err[256];
  DAW_PLAN *plan = daw_plan_build(song, NULL, err, sizeof err);
  DAW_PLAN *next = NULL;

  if (plan) {
    daw_plan_start(plan);
    play(plan, song, out_b, 0, 4000, 512); /* not on a tick, not on a block */
    next = daw_plan_build(song, plan, err, sizeof err);
  }

  if (next) {
    daw_plan_start(next);
    play(next, song, out_b, 4000, FRAMES, 512);
  }

  DAW_TEST_ASSERT(next && !memcmp(out_a, out_b, sizeof out_a),
                  "built again half way: the same bits as played through");
  daw_plan_free(plan);
  daw_plan_free(next);
  daw_project_free(song);
}

/* a random modulator: the same project, the same bits, whatever was made
 * before it in the process (its seed not the rack's id, a process-wide
 * count) */
static DAW_PROJECT *random_project(void) {
  DAW_DEVICE *rack;
  DAW_DEVICE *device;
  DAW_PROJECT *song = project(&rack, &device, 0.25f);

  rack->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_RANDOM;
  rack->params[DAW_RACK_MOD(0, DAW_MOD_RATE)] = 37.0f;
  return song;
}

static void test_random_seed(void) {
  DAW_PROJECT *project = random_project();
  render(project, out_a, 512);
  DAW_PROJECT *between = random_project(); /* ids taken in between */
  DAW_PROJECT *other = random_project();

  render(other, out_b, 512);
  DAW_TEST_ASSERT(project->tracks[0]->chain.devices[0]->id !=
                          other->tracks[0]->chain.devices[0]->id &&
                      !memcmp(out_a, out_b, sizeof out_a),
                  "a random modulator: the same project made again, other "
                  "ids, the same bits");
  daw_project_free(project);
  daw_project_free(between);
  daw_project_free(other);
}

/* a route taken out while it plays: the plan built again gives the kept
 * instance its own value back */
static void test_unrouted(void) {
  DAW_DEVICE *rack;
  DAW_DEVICE *device;
  DAW_PROJECT *song = project(&rack, &device, 0.25f);
  char err[256];
  DAW_PLAN *plan = daw_plan_build(song, NULL, err, sizeof err);
  DAW_PLAN *next = NULL;

  if (plan) {
    daw_plan_start(plan);
    play(plan, song, out_a, 0, 1024, 1024);
    daw_mod_unroute(rack, 0, device->id, 0);
    next = daw_plan_build(song, plan, err, sizeof err);
  }

  if (next) {
    daw_plan_start(next);
    play(next, song, out_a, 1024, 2048, 1024);
  }

  /* kept: the device and the rack's mix */
  DAW_TEST_ASSERT(next && daw_plan_kept(next) == 2 &&
                      out_a[2 * 1023] == 0.75f && out_a[2 * 1024] == 0.5f,
                  "unrouted: kept, back at its own 0.5 (%g -> %g)",
                  out_a[2 * 1023], out_a[2 * 1024]);
  daw_plan_free(plan);
  daw_plan_free(next);
  daw_project_free(song);
}

/* --- envelopes (d13b) -------------------------------------------------- */

static void test_envelope(void) {
  float params[DAW_RACK_ALL];
  float values[600];
  DAW_MODS mods;

  params_of(params, DAW_MOD_ENV, 0);
  /* a tick is 1/1500 s: attack 10 ms 15 ticks, decay 300 ms to 50 % 450 */
  daw_mods_init(&mods, 1);
  ticks(&mods, params, values, 3);
  const int idle = values[0] == 0.0f && values[2] == 0.0f;

  daw_mods_note(&mods, params, 1);
  ticks(&mods, params, values, 15);
  const int up = fabsf(values[0] - 1.0f / 15.0f) < 1e-5f && values[14] == 1.0f;
  ticks(&mods, params, values, 460);
  const int held = values[459] == 0.5f && values[0] < 1.0f && values[0] > 0.99f;

  daw_mods_note(&mods, params, 1); /* a second note: from where it is */
  daw_mods_note(&mods, params, 0);
  ticks(&mods, params, values, 2);
  const int again = values[0] > 0.5f && values[1] > values[0];

  ticks(&mods, params, values, 200);
  daw_mods_note(&mods, params,
                0); /* the last off: released, 500 ms = 750 ticks */
  ticks(&mods, params, values, 200);
  const int falling = values[199] < values[0] && values[199] > 0.0f;
  float rest[600];

  ticks(&mods, params, rest, 600);
  DAW_TEST_ASSERT(idle && up && held && again && falling && rest[599] == 0.0f &&
                      mods.m[0].stage == DAW_ENV_IDLE,
                  "an envelope: 0 idle, up in 10 ms, down to its sustain, "
                  "started again by a note from where it is, held while one "
                  "is, released to 0 after the last");
  /* slopes: FM's curve -- late (1) and early (-1) attacks, a late decay,
   * an early release; a note mid-attack goes on from where it is */
  DAW_TEST_ASSERT(daw_mod_bend(0.5f, 0.0f) == 0.5f &&
                      fabsf(daw_mod_bend(0.5f, 1.0f) - 7.0f / 63.0f) < 1e-6f &&
                      daw_mod_bend(0.0f, -1.0f) == 0.0f &&
                      daw_mod_bend(1.0f, -1.0f) == 1.0f,
                  "the curve: a line at 0, (2^3 - 1) / (2^6 - 1) halfway at 1");
  params_of(params, DAW_MOD_ENV, 0);
  params[DAW_RACK_MOD(0, DAW_MOD_A_SLOPE)] = 1.0f;
  daw_mods_init(&mods, 1);
  daw_mods_note(&mods, params, 1);
  ticks(&mods, params, values, 15);
  const int late = values[6] < 0.15f && values[14] == 1.0f;

  params[DAW_RACK_MOD(0, DAW_MOD_A_SLOPE)] = -1.0f;
  params[DAW_RACK_MOD(0, DAW_MOD_D_SLOPE)] = 1.0f;
  daw_mods_init(&mods, 1);
  daw_mods_note(&mods, params, 1);
  ticks(&mods, params, values, 15 + 225);
  const int early = values[6] > 0.85f && values[14] == 1.0f;
  /* the decay halfway in time: still near the top (late) */
  const int decay_late = values[14 + 225] > 0.9f;
  ticks(&mods, params, values, 300);
  const int sustained = values[299] == 0.5f;

  params[DAW_RACK_MOD(0, DAW_MOD_R_SLOPE)] = -1.0f;
  daw_mods_note(&mods, params, 0);
  ticks(&mods, params, values,
        375); /* half the release: an early one most of the way */
  const int released = values[374] < 0.1f && values[374] > 0.0f;

  params[DAW_RACK_MOD(0, DAW_MOD_A_SLOPE)] = 1.0f;
  daw_mods_init(&mods, 1);
  daw_mods_note(&mods, params, 1);
  ticks(&mods, params, values, 12);
  daw_mods_note(&mods, params, 1); /* again, mid-attack */
  ticks(&mods, params, values + 12, 2);
  DAW_TEST_ASSERT(late && early && decay_late && sustained && released &&
                      values[12] >= values[11] && values[13] > values[12] &&
                      values[13] - values[12] < 0.2f,
                  "slopes: a late attack low halfway, an early one high; a "
                  "late decay, an early release; again mid-attack from where "
                  "it is (%g %g %g)",
                  values[11], values[12], values[13]);
  /* an LFO's retrigger: back to its phase at the note's tick */
  params_of(params, DAW_MOD_LFO, 2); /* saw up */
  params[DAW_RACK_MOD(0, DAW_MOD_RETRIG)] = 1.0f;
  daw_mods_init(&mods, 1);
  ticks(&mods, params, values, 7);
  daw_mods_note(&mods, params, 1);
  ticks(&mods, params, values + 7, 2);
  DAW_TEST_ASSERT(values[6] > -0.3f && values[7] == -1.0f &&
                      values[8] == -1.0f + 0.125f,
                  "an LFO retriggered: -1 at the note's tick, on from there");
}

/* a MIDI track (notes only: no instrument), PROBE's level in an effect
 * rack moved by an envelope at depth 1; *rack, *probe */
static DAW_PROJECT *env_project(DAW_DEVICE **rack, DAW_DEVICE **probe,
                                int audio) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 8 * DAW_PPQN;
  daw_track_add(project, "keys", DAW_TRACK_MIDI, -1);
  DAW_TRACK *bus_track =
      audio ? daw_track_add(project, "bus", DAW_TRACK_AUDIO, -1)
            : project->tracks[0];
  DAW_DEVICE *receive = daw_chain_add(&bus_track->chain, DAW_EFFECT_RACK);
  DAW_DEVICE *device = probe_add(daw_rack_add_chain(receive, "c"));

  device->params[0] = 0.0f;
  receive->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_ENV;
  receive->params[DAW_RACK_MOD(0, DAW_MOD_SUSTAIN)] = 100.0f;
  receive->params[DAW_RACK_MOD(0, DAW_MOD_RELEASE)] = 20.0f;
  daw_mod_route(receive, 0, device, 0, 1.0f);
  *rack = receive;
  *probe = device;

  return project;
}

/* frames [0, FRAMES) of `project`, a note on track at frame 0, off at 2400 (its
 * envelope's 20 ms release long done at the end); out_a's frame at */
static float env_level(DAW_PROJECT *project, size_t track, size_t at) {
  char err[256];
  DAW_PLAN *plan = daw_plan_build(project, NULL, err, sizeof err);

  if (!plan) {
    printf("  build: %s\n", err);
    return -1.0f;
  }

  daw_plan_start(plan);
  const DAW_NOTE_EVENT on = {1, 60, 0.8f, 0};
  const DAW_NOTE_EVENT off = {0, 60, 0.0f, 0};

  daw_rt_guarded = 1;
  daw_plan_note(plan, track, &on);
  play(plan, project, out_a, 0, 2400, 256);
  daw_plan_note(plan, track, &off);
  play(plan, project, out_a, 2400, FRAMES, 256);
  daw_rt_guarded = 0;
  daw_plan_free(plan);

  return out_a[2 * at];
}

static void test_env_plan(void) {
  DAW_DEVICE *rack;
  DAW_DEVICE *device;
  daw_rt_violations = 0;
  DAW_PROJECT *project = env_project(&rack, &device, 0);
  const float before = env_level(project, 0, 0);
  const float held = env_level(project, 0, 2399);
  const float gone = env_level(project, 0, FRAMES - 1);

  DAW_TEST_ASSERT(before > 0.0f && before < 0.1f && held == 1.0f &&
                      gone == 0.0f,
                  "its track's note: the envelope up from the note's tick, "
                  "held, released (%g, %g, %g)",
                  before, held, gone);
  daw_project_free(project);
  /* on an audio track: deaf, then the MIDI track's notes (a sidechain) */
  project = env_project(&rack, &device, 1);
  const float deaf = env_level(project, 0, 2399);
  rack->notes_from = project->tracks[0]->id;
  const float side = env_level(project, 0, 2399);

  DAW_TEST_ASSERT(deaf == 0.0f && side == 1.0f,
                  "an audio track's rack: no notes of its own; the MIDI "
                  "track's as its sidechain (%g, %g)",
                  deaf, side);
  /* saved with the project, read back by the new track ids */
  rack->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_ENV;
  device->type = daw_device_type("udsp.clip"); /* a type the file knows */
  char err[256];
  char *text = daw_project_text(project, NULL, err, sizeof err);
  DAW_PROJECT *back =
      text ? daw_project_parse(text, NULL, 0, err, sizeof err, NULL, 0) : NULL;
  const DAW_DEVICE *track =
      back && back->n_tracks == 2 && back->tracks[1]->chain.n_devices
          ? back->tracks[1]->chain.devices[0]
          : NULL;

  DAW_TEST_ASSERT(
      text && strstr(text, "\"notes_from\"") && track &&
          track->notes_from == back->tracks[0]->id && track->n_routes == 1,
      "its notes' track saved and read back (%s)", track ? "" : err);
  free(text);
  daw_project_free(back);
  device->type = &PROBE;
  daw_project_free(project);
  /* behind a MIDI effect: what it gives (a transpose: the same note on) */
  project = env_project(&rack, &device, 0);
  daw_chain_insert(&project->tracks[0]->chain, 0, "daw.pitch");
  const float behind = env_level(project, 0, 2399);

  DAW_TEST_ASSERT(behind == 1.0f,
                  "behind a MIDI effect: its notes reach the envelope (%g)",
                  behind);
  daw_project_free(project);
  /* its input 72 frames late (a limiter looking ahead before it): the
   * notes heard as late, the envelope where its audio is */
  project = env_project(&rack, &device, 0);
  env_level(project, 0, 0);
  memcpy(out_b, out_a, sizeof(float) * FRAMES * 2);
  DAW_DEVICE *limiter =
      daw_chain_insert(&project->tracks[0]->chain, 0, "daw.limiter");

  for (uint32_t i = 0; limiter && i < limiter->type->n_params; i++) {
    if (limiter->type->params[i].id == 4) {
      limiter->params[i] = 0;
    }
  }

  env_level(project, 0, 0);
  size_t diff = 0;

  for (size_t k = 0; k < (FRAMES - 72) * 2; k++) {
    diff += out_b[k] != out_a[k + 72 * 2];
  }

  DAW_TEST_ASSERT(limiter && diff == 0 && out_a[0] == 0.0f,
                  "its input late: the notes heard as late (%zu samples "
                  "differ, %g first)",
                  diff, out_a[0]);
  DAW_TEST_ASSERT(daw_rt_violations == 0, "no allocation or lock (%d)",
                  daw_rt_violations);
  daw_project_free(project);
}

/* --- the model --------------------------------------------------------- */

static void test_routes(void) {
  DAW_DEVICE *rack;
  DAW_DEVICE *device;
  DAW_PROJECT *song = project(&rack, &device, 0.0f);
  DAW_TRACK *track = daw_track_add(song, "u", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *out = probe_add(&track->chain);
  DAW_TEST_ASSERT(
      !daw_mod_route(rack, 0, out, 0, 0.5f) &&
          !daw_mod_route(rack, 0, device, 2, 0.5f) &&
          !daw_mod_route(rack, 0, rack, DAW_RACK_MOD(1, DAW_MOD_KIND), 0.5f) &&
          !daw_mod_route(rack, DAW_RACK_MODS, device, 0, 0.5f) &&
          !daw_mod_route(rack, 0, rack, DAW_RACK_ALL_FX, 0.5f),
      "refused: outside the rack, a rebuilding parameter, a "
      "modulator's kind, no such modulator, no such parameter");
  DAW_MOD_ROUTE *a = daw_mod_route(rack, 0, device, 0, 0.5f);
  DAW_MOD_ROUTE *b = daw_mod_route(rack, 0, device, 0, 3.0f);

  daw_mod_route(rack, 1, device, 0, -0.25f);
  daw_mod_route(rack, 2, rack, DAW_RACK_SPLIT(1), 0.1f);
  DAW_TEST_ASSERT(a && a == b && b->depth == 1.0f && rack->n_routes == 3 &&
                      daw_mod_routes_on(song, device->id, 0, NULL, NULL) == 2,
                  "one route a modulator and target: its depth again "
                  "(clamped); two onto the level");
  /* saved and read back (a rack of a device the registry knows);
   * unset modulators' fields not written */
  DAW_DEVICE *r2 = daw_chain_add(&track->chain, DAW_EFFECT_RACK);
  DAW_DEVICE *clip = daw_chain_add(daw_rack_add_chain(r2, "c"), "udsp.clip");

  r2->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_LFO;
  r2->params[DAW_RACK_MOD(0, DAW_MOD_RATE)] = 3.0f;
  daw_mod_route(r2, 0, clip, 0, 0.5f);
  daw_mod_route(r2, 1, clip, 0, -0.25f);
  daw_mod_route(r2, 2, r2, DAW_RACK_MACRO(3), 0.1f);
  char *text = daw_preset_text(r2);
  char err[256];
  DAW_DEVICE *back =
      text ? daw_preset_build(song, &track->chain, 2, text, 0, err, sizeof err)
           : NULL;

  DAW_TEST_ASSERT(
      text && strstr(text, "\"modulation\"") && strstr(text, "\"100\": 1") &&
          !strstr(text, "\"101\"") && !strstr(text, "\"116\"") && back &&
          back->n_routes == 3 && back->routes[1].depth == -0.25f &&
          back->routes[1].device == back->chains[0]->devices[0]->id &&
          back->routes[2].device == back->id &&
          back->routes[2].param == DAW_RACK_MACRO(3) &&
          back->params[DAW_RACK_MOD(0, DAW_MOD_RATE)] == 3.0f,
      "saved (modulator 1's set fields only) and read back");
  free(text);
  /* onto a device in a drum rack's return: its path past the chains */
  DAW_DEVICE *drum = daw_chain_add(&track->chain, DAW_DRUM_RACK);
  daw_rack_add_pad(drum, "kick", 36);
  DAW_CHAIN *chain = daw_rack_add_return(drum, "A");
  DAW_DEVICE *udsp_clip = daw_chain_add(chain, "udsp.clip");

  daw_mod_route(drum, 0, udsp_clip, 0, 0.75f);
  text = daw_preset_text(drum);
  back =
      text ? daw_preset_build(song, &track->chain, 4, text, 0, err, sizeof err)
           : NULL;
  DAW_TEST_ASSERT(text && strstr(text, "\"device\": [1, 0]") && back &&
                      back->n_routes == 1 &&
                      back->routes[0].device ==
                          back->returns[0]->devices[0]->id,
                  "a route into a drum rack's return: saved by its path, read "
                  "back");
  free(text);
  /* undone */
  DAW_HISTORY *history = daw_history_new(song, 16);

  daw_edit_begin(history, "Modulate", 0);
  daw_edit_touch_mappings(history);
  daw_mod_unroute(rack, 1, device->id, 0);
  daw_edit_end(history);
  const size_t gone = rack->n_routes;

  daw_history_undo(history);
  DAW_TEST_ASSERT(gone == 2 && rack->n_routes == 3 && rack->routes[1].mod == 1,
                  "a route taken out, undone: back");
  /* pruned with its target; the rack's own kept, its own macro's too */
  daw_macro_map(song, rack, 0, rack, DAW_RACK_SELECTOR);
  daw_chain_remove(rack->chains[0], 0);
  daw_project_prune(song);
  DAW_TEST_ASSERT(rack->n_routes == 1 && rack->routes[0].device == rack->id &&
                      rack->n_maps == 1,
                  "its target removed: its routes gone, the rack's own "
                  "route and macro kept (%zu, %zu)",
                  rack->n_routes, rack->n_maps);
  daw_history_free(history);
  daw_project_free(song);
}

/* retriggered once (LFOTool's Env): free-running before a note; from the
 * note one cycle, then held at its end; the next note again */
static void test_once(void) {
  float params[DAW_RACK_ALL];
  float values[64];
  DAW_MODS mods;

  params_of(params, DAW_MOD_LFO, 2); /* saw up, 16 ticks a cycle */
  params[DAW_RACK_MOD(0, DAW_MOD_RETRIG)] = DAW_RETRIG_ONCE;
  daw_mods_init(&mods, 1);
  ticks(&mods, params, values, 20);
  const int ran =
      values[17] < values[15] && values[16] == -1.0f; /* looped freely */

  daw_mods_note(&mods, params, 1);
  ticks(&mods, params, values, 40);
  const int cycle = values[0] == -1.0f && values[15] == -1.0f + 15 * 0.125f;
  int held = 1;

  for (int k = 16; k < 40; k++) {
    held &= values[k] > 0.999f && values[k] == values[16];
  }

  daw_mods_note(&mods, params, 0);
  ticks(&mods, params, values + 40, 2);
  daw_mods_note(&mods, params, 1);
  ticks(&mods, params, values + 42, 3);
  DAW_TEST_ASSERT(ran && cycle && held && values[41] == values[16] &&
                      values[42] == -1.0f && values[44] == -0.75f,
                  "once: free before a note, a cycle from it, held at its end "
                  "(a note off changes nothing), again at the next (%g %g)",
                  values[16], values[44]);
  DAW_TEST_ASSERT(!strcmp(DAW_MOD_RETRIG_LABELS[DAW_RETRIG_ONCE], "once"),
                  "the retrigger's list: off, on, once");
}

int main(void) {
  test_lfo();
  test_once();
  test_random();
  test_random_seed();
  test_sync();
  test_render();
  test_latency();
  test_shift();
  test_base();
  test_macro();
  test_rebuild();
  test_envelope();
  test_env_plan();
  test_unrouted();
  test_routes();

  return daw_test_summary();
}
