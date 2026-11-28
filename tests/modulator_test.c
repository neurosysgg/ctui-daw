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

static size_t probe_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(PROBE_ST);
}

static void probe_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)st, (void)s, (void)data;
}

static void probe_set(void *st, uint32_t i, float v) {
  PROBE_ST *p = st;
  if (i == 0) {
    p->level = v;
  } else if (i == 1) {
    p->tone = v;
  }
}

static void probe_process(void *st, const DAW_PROCESS *p) {
  PROBE_ST *s = st;
  uint32_t k = 0;
  for (uint32_t i = 1; i < p->n_params; i++) {
    s->unsorted |= p->params[i].offset < p->params[i - 1].offset;
  }
  for (uint32_t i = 0; i < p->frames; i++) {
    for (; k < p->n_params && p->params[k].offset <= i; k++) {
      probe_set(st, p->params[k].index, p->params[k].value);
    }
    p->io[2 * i] = s->level;
    p->io[2 * i + 1] = s->tone;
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

static DAW_DEVICE *probe_add(DAW_CHAIN *c) {
  DAW_DEVICE *d = daw_chain_add(c, "udsp.clip");
  d->type = &PROBE;
  free(d->params);
  d->params = malloc(3 * sizeof(float));
  for (int i = 0; i < 3; i++) {
    d->params[i] = PROBE_PARAMS[i].def;
  }
  return d;
}

/* an audio track: an effect rack, PROBE in its chain; modulator 1 a
 * square LFO at 10 Hz (4800 frames a turn: +1 for the first half), its
 * route onto PROBE's level at depth */
static DAW_PROJECT *project(DAW_DEVICE **rack, DAW_DEVICE **probe,
                            float depth) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 8 * DAW_PPQN;
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *r = daw_chain_add(&t->chain, DAW_EFFECT_RACK);
  DAW_DEVICE *d = probe_add(daw_rack_add_chain(r, "c"));
  r->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_LFO;
  r->params[DAW_RACK_MOD(0, DAW_MOD_SHAPE)] = 4; /* square */
  r->params[DAW_RACK_MOD(0, DAW_MOD_RATE)] = 10.0f;
  if (depth != 0.0f) {
    daw_mod_route(r, 0, d, 0, depth);
  }
  *rack = r;
  *probe = d;
  return p;
}

static float out_a[FRAMES * 2], out_b[FRAMES * 2];

/* frames [from, to) of p's plan into out, blocks of bs */
static void play(DAW_PLAN *pl, const DAW_PROJECT *p, float *out, size_t from,
                 size_t to, uint32_t bs) {
  for (size_t pos = from; pos < to;) {
    const uint32_t n = (uint32_t)(to - pos < bs ? to - pos : bs);
    DAW_TRANSPORT tr;
    daw_transport_at(&tr, &p->tempo, p->rate, (int64_t)pos, 1);
    daw_plan_process(pl, out + 2 * pos, n, &tr);
    pos += n;
  }
}

static int render(const DAW_PROJECT *p, float *out, uint32_t bs) {
  char err[256];
  DAW_PLAN *pl = daw_plan_build(p, NULL, err, sizeof err);
  if (!pl) {
    printf("  build: %s\n", err);
    return 0;
  }
  daw_rt_guarded = 1;
  daw_plan_start(pl);
  play(pl, p, out, 0, FRAMES, bs);
  daw_rt_guarded = 0;
  daw_plan_free(pl);
  return 1;
}

/* --- the arithmetic ---------------------------------------------------- */

/* a rack's parameters at their defaults, modulator 1 of kind at a rate
 * whose turn is 16 ticks (2^28 of phase a tick: exact) */
static void params_of(float *pr, int kind, float shape) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *r = daw_chain_add(&t->chain, DAW_EFFECT_RACK);
  memcpy(pr, r->params, DAW_RACK_ALL * sizeof(float));
  daw_project_free(p);
  pr[DAW_RACK_MOD(0, DAW_MOD_KIND)] = (float)kind;
  pr[DAW_RACK_MOD(0, DAW_MOD_SHAPE)] = shape;
  pr[DAW_RACK_MOD(0, DAW_MOD_RATE)] = RATE / (32.0f * 16.0f);
}

static void ticks(DAW_MODS *s, const float *pr, float *v, int n) {
  for (int k = 0; k < n; k++) {
    daw_mods_tick(s, pr, 120.0, RATE);
    v[k] = s->m[0].value;
  }
}

static void test_lfo(void) {
  float pr[DAW_RACK_ALL], v[32];
  DAW_MODS s;
  params_of(pr, DAW_MOD_LFO, 2); /* saw up */
  daw_mods_init(&s, 1);
  ticks(&s, pr, v, 17);
  int saw = 1;
  for (int k = 0; k < 17; k++) {
    saw &= v[k] == 2.0f * (float)(k % 16) / 16.0f - 1.0f;
  }
  DAW_TEST_ASSERT(saw, "a saw up: -1 at the first tick, 1/8 up each, round "
                       "after 16");
  params_of(pr, DAW_MOD_LFO, 4); /* square */
  pr[DAW_RACK_MOD(0, DAW_MOD_PHASE)] = 90.0f;
  daw_mods_init(&s, 1);
  ticks(&s, pr, v, 16);
  int sq = 1;
  for (int k = 0; k < 16; k++) {
    sq &= v[k] == (k < 4 || k >= 12 ? 1.0f : -1.0f);
  }
  DAW_TEST_ASSERT(sq, "a square a quarter on: +1 for 4 ticks, -1 for 8, +1");
  pr[DAW_RACK_MOD(0, DAW_MOD_UNIPOLAR)] = 1.0f;
  daw_mods_init(&s, 1);
  ticks(&s, pr, v, 8);
  DAW_TEST_ASSERT(v[0] == 1.0f && v[4] == 0.0f, "unipolar: 1 and 0 (%g, %g)",
                  v[0], v[4]);
  /* drawn (its points, the synth's way): up from -1 to 1 by half a
   * cycle, down again to the cycle's end */
  params_of(pr, DAW_MOD_LFO, DAW_MOD_DRAWN);
  const float pts[] = {2, 0.0f, -1.0f, 0.0f, 0.5f, 1.0f, 0.0f};
  memcpy(&pr[DAW_RACK_MOD(0, DAW_MOD_POINTS)], pts, sizeof pts);
  daw_mods_init(&s, 1);
  ticks(&s, pr, v, 16);
  DAW_TEST_ASSERT(v[0] == -1.0f && v[4] == 0.0f && v[8] == 1.0f &&
                      v[12] == 0.0f,
                  "drawn: its points -- -1, 0, 1, 0 a quarter apart (%g %g "
                  "%g %g)",
                  v[0], v[4], v[8], v[12]);
  pr[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_OFF;
  ticks(&s, pr, v, 1);
  DAW_TEST_ASSERT(v[0] == 0.0f, "off: 0");
}

static void test_random(void) {
  float pr[DAW_RACK_ALL], v[48];
  DAW_MODS s;
  params_of(pr, DAW_MOD_RANDOM, 0);
  daw_mods_init(&s, 7);
  ticks(&s, pr, v, 48);
  int held = 1;
  for (int k = 0; k < 48; k++) {
    held &= v[k] == v[k / 16 * 16];
  }
  DAW_TEST_ASSERT(held && v[0] != v[16] && v[16] != v[32] && v[0] >= -1.0f &&
                      v[0] <= 1.0f,
                  "random: held a turn, a new value the next (%g, %g, %g)",
                  v[0], v[16], v[32]);
  DAW_MODS s2;
  float again[48];
  daw_mods_init(&s2, 7);
  ticks(&s2, pr, again, 48);
  DAW_TEST_ASSERT(!memcmp(v, again, sizeof again),
                  "the same seed: the same values");
  pr[DAW_RACK_MOD(0, DAW_MOD_SMOOTH)] = 100.0f;
  daw_mods_init(&s, 7);
  ticks(&s, pr, v, 33);
  const float from = s.m[0].from, to = s.m[0].to;
  (void)from;
  DAW_MODS s3;
  daw_mods_init(&s3, 7);
  float w[33];
  ticks(&s3, pr, w, 17); /* tick 16: the second turn's start */
  const float a = s3.m[0].from, b = s3.m[0].to;
  DAW_TEST_ASSERT(w[16] == a && v[24] == a + (b - a) * 0.5f && v[32] == b &&
                      to != b,
                  "smoothed all the way: from the last step's value, half "
                  "way there at half a turn, there at the next");
}

static void test_sync(void) {
  float pr[DAW_RACK_ALL], v[1];
  DAW_MODS s;
  params_of(pr, DAW_MOD_LFO, 2); /* saw up */
  pr[DAW_RACK_MOD(0, DAW_MOD_SYNC)] = 1.0f;
  pr[DAW_RACK_MOD(0, DAW_MOD_DIV)] = 3; /* 1/4: a beat */
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRANSPORT tr;
  daw_transport_at(&tr, &p->tempo, RATE, RATE / 4, 1); /* half a beat */
  daw_mods_init(&s, 1);
  daw_mods_block(&s, pr, &tr, 256, 0);
  ticks(&s, pr, v, 1);
  DAW_TEST_ASSERT(fabsf(v[0]) < 1e-6f,
                  "synced, starting half a beat in: a saw up half way (%g)",
                  v[0]);
  /* on: no jump, no reset; then a jump to the beat */
  for (int k = 1; k < 8; k++) {
    ticks(&s, pr, v, 1);
  }
  const float ran = v[0];
  daw_transport_at(&tr, &p->tempo, RATE, RATE / 4 + 256, 1);
  daw_mods_block(&s, pr, &tr, 256, 0);
  ticks(&s, pr, v, 1);
  const float on = v[0];
  daw_transport_at(&tr, &p->tempo, RATE, RATE, 1); /* two beats */
  daw_mods_block(&s, pr, &tr, 256, 16);
  ticks(&s, pr, v, 1);
  /* 16 frames past the beat: 16 / 24000 of a turn up from -1 */
  const float want = 2.0f * (16.0f / 24000.0f) - 1.0f;
  DAW_TEST_ASSERT(on > ran && fabsf(v[0] - want) < 1e-4f,
                  "running on (%g > %g); a jump onto the beat: there, 16 "
                  "frames on (%g, %g)",
                  on, ran, v[0], want);
  daw_project_free(p);
}

/* --- through the plan -------------------------------------------------- */

static void test_render(void) {
  DAW_DEVICE *r, *d;
  DAW_PROJECT *p = project(&r, &d, 0.25f);
  daw_rt_violations = 0;
  const int ok = render(p, out_a, 1024);
  DAW_TEST_ASSERT(ok && out_a[0] == 0.75f && out_a[2 * 2399] == 0.75f &&
                      out_a[2 * 2400] == 0.25f && out_a[2 * 4799] == 0.25f &&
                      out_a[2 * 4800] == 0.75f,
                  "the level 0.5 up 0.25 for half a turn, down after, on the "
                  "tick's frame (%g %g %g %g)",
                  out_a[0], out_a[2 * 2399], out_a[2 * 2400], out_a[2 * 4800]);
  int same = 1;
  const uint32_t sizes[] = {37, 1, 100, 333};
  for (size_t k = 0; k < sizeof sizes / sizeof *sizes; k++) {
    render(p, out_b, sizes[k]);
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
  daw_mod_route(r, 0, d, 0, -1.0f);
  render(p, out_b, 1024);
  DAW_TEST_ASSERT(out_b[0] == 0.0f && out_b[2 * 2400] == 1.0f,
                  "depth -1: clamped at both ends (%g, %g)", out_b[0],
                  out_b[2 * 2400]);
  daw_project_free(p);
}

/* track 0's stem through a render (daw_render: its input the plan's
 * latency ahead), FRAMES of it */
static int stem0(const DAW_PROJECT *p, float *out) {
  DAW_RENDER r;
  char err[256];
  if (!daw_render_open(&r, p, 0, err, sizeof err)) {
    printf("  render: %s\n", err);
    return 0;
  }
  static float master[FRAMES * 2];
  float *stems[1] = {out};
  memset(out, 0, sizeof(float) * FRAMES * 2);
  for (size_t done = 0; done < FRAMES;) {
    float *at[1] = {stems[0] + done * 2};
    const size_t n =
        daw_render_next_stems(&r, master + done * 2, at, 1, FRAMES - done);
    if (!n) {
      break;
    }
    done += n;
  }
  daw_render_close(&r);
  return 1;
}

/* a track's modulation the same whatever the rest of the project delays
 * the plan by: a synced and a free LFO, an unrelated track's limiter
 * looking ahead (the plan's latency) or not */
static void test_latency(void) {
  for (int sync = 0; sync < 2; sync++) {
    DAW_DEVICE *r, *d;
    DAW_PROJECT *p = project(&r, &d, 0.25f);
    p->length = 64 * DAW_PPQN;
    r->params[DAW_RACK_MOD(0, DAW_MOD_SYNC)] = (float)sync;
    r->params[DAW_RACK_MOD(0, DAW_MOD_DIV)] = 6; /* a 32nd: 3000 frames */
    stem0(p, out_a);
    DAW_TRACK *t = daw_track_add(p, "late", DAW_TRACK_AUDIO, -1);
    DAW_DEVICE *l = daw_chain_add(&t->chain, "daw.limiter");
    for (uint32_t i = 0; l && i < l->type->n_params; i++) {
      if (l->type->params[i].id == 4) {
        l->params[i] = 0; /* 1.5 ms ahead: 72 frames, off the ticks */
      }
    }
    stem0(p, out_b);
    size_t diff = 0;
    for (size_t k = 0; k < FRAMES * 2; k++) {
      diff += out_a[k] != out_b[k];
    }
    DAW_TEST_ASSERT(l && diff == 0,
                    "%s LFO: its track the same with another track's "
                    "lookahead delaying the plan (%zu samples differ)",
                    sync ? "a synced" : "a free", diff);
    daw_project_free(p);
  }
}

/* a rack's modulation lined up with its own input, however late that
 * comes: a limiter looking ahead (72 frames, off the ticks) before the
 * rack on its track, its stem the same as without -- a synced and a
 * free LFO */
static void test_shift(void) {
  for (int sync = 0; sync < 2; sync++) {
    DAW_DEVICE *r, *d;
    DAW_PROJECT *p = project(&r, &d, 0.25f);
    p->length = 64 * DAW_PPQN;
    r->params[DAW_RACK_MOD(0, DAW_MOD_SYNC)] = (float)sync;
    r->params[DAW_RACK_MOD(0, DAW_MOD_DIV)] = 6; /* a 32nd: 3000 frames */
    stem0(p, out_a);
    DAW_DEVICE *l = daw_chain_insert(&p->tracks[0]->chain, 0, "daw.limiter");
    for (uint32_t i = 0; l && i < l->type->n_params; i++) {
      if (l->type->params[i].id == 4) {
        l->params[i] = 0;
      }
    }
    stem0(p, out_b);
    size_t diff = 0;
    for (size_t k = 0; k < FRAMES * 2; k++) {
      diff += out_a[k] != out_b[k];
    }
    DAW_TEST_ASSERT(l && diff == 0,
                    "%s LFO: its track the same with a lookahead ahead of "
                    "its rack (%zu samples differ)",
                    sync ? "a synced" : "a free", diff);
    daw_project_free(p);
  }
}

static void test_base(void) {
  DAW_DEVICE *r, *d;
  DAW_PROJECT *p = project(&r, &d, 0.25f);
  char err[256];
  DAW_PLAN *pl = daw_plan_build(p, NULL, err, sizeof err);
  if (!pl) {
    DAW_TEST_ASSERT(0, "built (%s)", err);
    daw_project_free(p);
    return;
  }
  daw_plan_start(pl);
  play(pl, p, out_a, 0, 1024, 1024);
  daw_plan_param(pl, d->id, 0, 0.6f);
  play(pl, p, out_a, 1024, 3072, 1024);
  float base = 0.0f, now = 0.0f;
  const int v = daw_plan_value(pl, d->id, 0, &base);
  const int m = daw_plan_modulated(pl, d->id, 0, &now);
  DAW_TEST_ASSERT(v && base == 0.6f && m == 2 && fabsf(now - 0.35f) < 1e-6f,
                  "the knob moved under it: its value 0.6, modulated 0.35 "
                  "(%g, %d %g)",
                  base, m, now);
  DAW_TEST_ASSERT(fabsf(out_a[2 * 1024] - 0.85f) < 1e-6f &&
                      fabsf(out_a[2 * 2400] - 0.35f) < 1e-6f,
                  "heard from the block it came in: 0.85, then 0.35 (%g, %g)",
                  out_a[2 * 1024], out_a[2 * 2400]);
  float tone;
  DAW_TEST_ASSERT(daw_plan_modulated(pl, d->id, 1, &tone) == 1 && tone == 0.0f,
                  "the tone isn't modulated: 1, its value");
  float shown = -1.0f, value = -2.0f, phase = -1.0f;
  DAW_TEST_ASSERT(daw_plan_mod_now(pl, d->id, 0, &shown) == 1 && shown == now &&
                      daw_plan_mod_now(pl, d->id, 1, &tone) == 0,
                  "the screen's copy: the modulated value (%g), none for the "
                  "tone",
                  shown);
  DAW_TEST_ASSERT(
      daw_plan_rack_mod(pl, r->id, 0, &value, &phase) == 1 && value >= -1.0f &&
          value <= 1.0f && phase >= 0.0f && phase < 1.0f &&
          daw_plan_rack_mod(pl, r->id, DAW_RACK_MODS, &value, &phase) == 0 &&
          daw_plan_rack_mod(pl, d->id, 0, &value, &phase) == 0,
      "a modulator's value and phase (%g, %g); none past the "
      "eighth or off a rack",
      value, phase);
  daw_plan_free(pl);
  daw_project_free(p);
}

static void test_macro(void) {
  DAW_DEVICE *r, *d;
  DAW_PROJECT *p = project(&r, &d, 0.0f);
  daw_macro_map(p, r, 0, d, 1); /* macro 1: the tone, 0..1 */
  daw_mod_route(r, 0, r, DAW_RACK_MACRO(0), 0.5f);
  /* modulator 2, an LFO, moves modulator 1's rate */
  r->params[DAW_RACK_MOD(1, DAW_MOD_KIND)] = DAW_MOD_LFO;
  render(p, out_a, 1024);
  DAW_TEST_ASSERT(fabsf(out_a[1] - 0.5f) < 1e-6f && out_a[2 * 2400 + 1] == 0.0f,
                  "a macro modulated: its mapping moved each tick (%g, %g)",
                  out_a[1], out_a[2 * 2400 + 1]);
  daw_mod_route(r, 1, r, DAW_RACK_MOD(0, DAW_MOD_RATE), 0.2f);
  char err[256];
  DAW_PLAN *pl = daw_plan_build(p, NULL, err, sizeof err);
  float rate = 0.0f;
  int m = 0;
  if (pl) {
    daw_plan_start(pl);
    play(pl, p, out_b, 0, 512, 512);
    m = daw_plan_modulated(pl, r->id, DAW_RACK_MOD(0, DAW_MOD_RATE), &rate);
  }
  DAW_TEST_ASSERT(m == 2 && rate != 10.0f,
                  "a modulator's rate moved by another (%d, %g Hz)", m, rate);
  render(p, out_b, 1024);
  DAW_TEST_ASSERT(memcmp(out_a, out_b, sizeof out_a) != 0,
                  "its square's edges elsewhere");
  daw_plan_free(pl);
  daw_project_free(p);
}

/* a plan built from the one playing keeps the modulators where they are,
 * and their clock */
static void test_rebuild(void) {
  DAW_DEVICE *r, *d;
  DAW_PROJECT *p = project(&r, &d, 0.25f);
  r->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_RANDOM;
  r->params[DAW_RACK_MOD(0, DAW_MOD_RATE)] = 37.0f;
  r->params[DAW_RACK_MOD(0, DAW_MOD_SMOOTH)] = 50.0f;
  render(p, out_a, 512);
  char err[256];
  DAW_PLAN *pl = daw_plan_build(p, NULL, err, sizeof err);
  DAW_PLAN *next = NULL;
  if (pl) {
    daw_plan_start(pl);
    play(pl, p, out_b, 0, 4000, 512); /* not on a tick, not on a block */
    next = daw_plan_build(p, pl, err, sizeof err);
  }
  if (next) {
    daw_plan_start(next);
    play(next, p, out_b, 4000, FRAMES, 512);
  }
  DAW_TEST_ASSERT(next && !memcmp(out_a, out_b, sizeof out_a),
                  "built again half way: the same bits as played through");
  daw_plan_free(pl);
  daw_plan_free(next);
  daw_project_free(p);
}

/* a random modulator: the same project, the same bits, whatever was made
 * before it in the process (its seed not the rack's id, a process-wide
 * count) */
static DAW_PROJECT *random_project(void) {
  DAW_DEVICE *r, *d;
  DAW_PROJECT *p = project(&r, &d, 0.25f);
  r->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_RANDOM;
  r->params[DAW_RACK_MOD(0, DAW_MOD_RATE)] = 37.0f;
  return p;
}

static void test_random_seed(void) {
  DAW_PROJECT *p = random_project();
  render(p, out_a, 512);
  DAW_PROJECT *between = random_project(); /* ids taken in between */
  DAW_PROJECT *q = random_project();
  render(q, out_b, 512);
  DAW_TEST_ASSERT(p->tracks[0]->chain.devices[0]->id !=
                          q->tracks[0]->chain.devices[0]->id &&
                      !memcmp(out_a, out_b, sizeof out_a),
                  "a random modulator: the same project made again, other "
                  "ids, the same bits");
  daw_project_free(p);
  daw_project_free(between);
  daw_project_free(q);
}

/* a route taken out while it plays: the plan built again gives the kept
 * instance its own value back */
static void test_unrouted(void) {
  DAW_DEVICE *r, *d;
  DAW_PROJECT *p = project(&r, &d, 0.25f);
  char err[256];
  DAW_PLAN *pl = daw_plan_build(p, NULL, err, sizeof err);
  DAW_PLAN *next = NULL;
  if (pl) {
    daw_plan_start(pl);
    play(pl, p, out_a, 0, 1024, 1024);
    daw_mod_unroute(r, 0, d->id, 0);
    next = daw_plan_build(p, pl, err, sizeof err);
  }
  if (next) {
    daw_plan_start(next);
    play(next, p, out_a, 1024, 2048, 1024);
  }
  /* kept: the device and the rack's mix */
  DAW_TEST_ASSERT(next && daw_plan_kept(next) == 2 &&
                      out_a[2 * 1023] == 0.75f && out_a[2 * 1024] == 0.5f,
                  "unrouted: kept, back at its own 0.5 (%g -> %g)",
                  out_a[2 * 1023], out_a[2 * 1024]);
  daw_plan_free(pl);
  daw_plan_free(next);
  daw_project_free(p);
}

/* --- envelopes (d13b) -------------------------------------------------- */

static void test_envelope(void) {
  float pr[DAW_RACK_ALL], v[600];
  DAW_MODS s;
  params_of(pr, DAW_MOD_ENV, 0);
  /* a tick is 1/1500 s: attack 10 ms 15 ticks, decay 300 ms to 50 % 450 */
  daw_mods_init(&s, 1);
  ticks(&s, pr, v, 3);
  const int idle = v[0] == 0.0f && v[2] == 0.0f;
  daw_mods_note(&s, pr, 1);
  ticks(&s, pr, v, 15);
  const int up = fabsf(v[0] - 1.0f / 15.0f) < 1e-5f && v[14] == 1.0f;
  ticks(&s, pr, v, 460);
  const int held = v[459] == 0.5f && v[0] < 1.0f && v[0] > 0.99f;
  daw_mods_note(&s, pr, 1); /* a second note: from where it is */
  daw_mods_note(&s, pr, 0);
  ticks(&s, pr, v, 2);
  const int again = v[0] > 0.5f && v[1] > v[0];
  ticks(&s, pr, v, 200);
  daw_mods_note(&s, pr, 0); /* the last off: released, 500 ms = 750 ticks */
  ticks(&s, pr, v, 200);
  const int falling = v[199] < v[0] && v[199] > 0.0f;
  float rest[600];
  ticks(&s, pr, rest, 600);
  DAW_TEST_ASSERT(idle && up && held && again && falling && rest[599] == 0.0f &&
                      s.m[0].stage == DAW_ENV_IDLE,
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
  params_of(pr, DAW_MOD_ENV, 0);
  pr[DAW_RACK_MOD(0, DAW_MOD_A_SLOPE)] = 1.0f;
  daw_mods_init(&s, 1);
  daw_mods_note(&s, pr, 1);
  ticks(&s, pr, v, 15);
  const int late = v[6] < 0.15f && v[14] == 1.0f;
  pr[DAW_RACK_MOD(0, DAW_MOD_A_SLOPE)] = -1.0f;
  pr[DAW_RACK_MOD(0, DAW_MOD_D_SLOPE)] = 1.0f;
  daw_mods_init(&s, 1);
  daw_mods_note(&s, pr, 1);
  ticks(&s, pr, v, 15 + 225);
  const int early = v[6] > 0.85f && v[14] == 1.0f;
  /* the decay halfway in time: still near the top (late) */
  const int decay_late = v[14 + 225] > 0.9f;
  ticks(&s, pr, v, 300);
  const int sustained = v[299] == 0.5f;
  pr[DAW_RACK_MOD(0, DAW_MOD_R_SLOPE)] = -1.0f;
  daw_mods_note(&s, pr, 0);
  ticks(&s, pr, v, 375); /* half the release: an early one most of the way */
  const int released = v[374] < 0.1f && v[374] > 0.0f;
  pr[DAW_RACK_MOD(0, DAW_MOD_A_SLOPE)] = 1.0f;
  daw_mods_init(&s, 1);
  daw_mods_note(&s, pr, 1);
  ticks(&s, pr, v, 12);
  daw_mods_note(&s, pr, 1); /* again, mid-attack */
  ticks(&s, pr, v + 12, 2);
  DAW_TEST_ASSERT(late && early && decay_late && sustained && released &&
                      v[12] >= v[11] && v[13] > v[12] && v[13] - v[12] < 0.2f,
                  "slopes: a late attack low halfway, an early one high; a "
                  "late decay, an early release; again mid-attack from where "
                  "it is (%g %g %g)",
                  v[11], v[12], v[13]);
  /* an LFO's retrigger: back to its phase at the note's tick */
  params_of(pr, DAW_MOD_LFO, 2); /* saw up */
  pr[DAW_RACK_MOD(0, DAW_MOD_RETRIG)] = 1.0f;
  daw_mods_init(&s, 1);
  ticks(&s, pr, v, 7);
  daw_mods_note(&s, pr, 1);
  ticks(&s, pr, v + 7, 2);
  DAW_TEST_ASSERT(v[6] > -0.3f && v[7] == -1.0f && v[8] == -1.0f + 0.125f,
                  "an LFO retriggered: -1 at the note's tick, on from there");
}

/* a MIDI track (notes only: no instrument), PROBE's level in an effect
 * rack moved by an envelope at depth 1; *rack, *probe */
static DAW_PROJECT *env_project(DAW_DEVICE **rack, DAW_DEVICE **probe,
                                int audio) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 8 * DAW_PPQN;
  daw_track_add(p, "keys", DAW_TRACK_MIDI, -1);
  DAW_TRACK *t =
      audio ? daw_track_add(p, "bus", DAW_TRACK_AUDIO, -1) : p->tracks[0];
  DAW_DEVICE *r = daw_chain_add(&t->chain, DAW_EFFECT_RACK);
  DAW_DEVICE *d = probe_add(daw_rack_add_chain(r, "c"));
  d->params[0] = 0.0f;
  r->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_ENV;
  r->params[DAW_RACK_MOD(0, DAW_MOD_SUSTAIN)] = 100.0f;
  r->params[DAW_RACK_MOD(0, DAW_MOD_RELEASE)] = 20.0f;
  daw_mod_route(r, 0, d, 0, 1.0f);
  *rack = r;
  *probe = d;
  return p;
}

/* frames [0, FRAMES) of p, a note on track at frame 0, off at 2400 (its
 * envelope's 20 ms release long done at the end); out_a's frame at */
static float env_level(DAW_PROJECT *p, size_t track, size_t at) {
  char err[256];
  DAW_PLAN *pl = daw_plan_build(p, NULL, err, sizeof err);
  if (!pl) {
    printf("  build: %s\n", err);
    return -1.0f;
  }
  daw_plan_start(pl);
  const DAW_NOTE_EVENT on = {1, 60, 0.8f, 0}, off = {0, 60, 0.0f, 0};
  daw_rt_guarded = 1;
  daw_plan_note(pl, track, &on);
  play(pl, p, out_a, 0, 2400, 256);
  daw_plan_note(pl, track, &off);
  play(pl, p, out_a, 2400, FRAMES, 256);
  daw_rt_guarded = 0;
  daw_plan_free(pl);
  return out_a[2 * at];
}

static void test_env_plan(void) {
  DAW_DEVICE *r, *d;
  daw_rt_violations = 0;
  DAW_PROJECT *p = env_project(&r, &d, 0);
  const float before = env_level(p, 0, 0), held = env_level(p, 0, 2399),
              gone = env_level(p, 0, FRAMES - 1);
  DAW_TEST_ASSERT(before > 0.0f && before < 0.1f && held == 1.0f &&
                      gone == 0.0f,
                  "its track's note: the envelope up from the note's tick, "
                  "held, released (%g, %g, %g)",
                  before, held, gone);
  daw_project_free(p);
  /* on an audio track: deaf, then the MIDI track's notes (a sidechain) */
  p = env_project(&r, &d, 1);
  const float deaf = env_level(p, 0, 2399);
  r->notes_from = p->tracks[0]->id;
  const float side = env_level(p, 0, 2399);
  DAW_TEST_ASSERT(deaf == 0.0f && side == 1.0f,
                  "an audio track's rack: no notes of its own; the MIDI "
                  "track's as its sidechain (%g, %g)",
                  deaf, side);
  /* saved with the project, read back by the new track ids */
  r->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_ENV;
  d->type = daw_device_type("udsp.clip"); /* a type the file knows */
  char err[256];
  char *text = daw_project_text(p, NULL, err, sizeof err);
  DAW_PROJECT *back =
      text ? daw_project_parse(text, NULL, 0, err, sizeof err, NULL, 0) : NULL;
  const DAW_DEVICE *br =
      back && back->n_tracks == 2 && back->tracks[1]->chain.n_devices
          ? back->tracks[1]->chain.devices[0]
          : NULL;
  DAW_TEST_ASSERT(text && strstr(text, "\"notes_from\"") && br &&
                      br->notes_from == back->tracks[0]->id &&
                      br->n_routes == 1,
                  "its notes' track saved and read back (%s)", br ? "" : err);
  free(text);
  daw_project_free(back);
  d->type = &PROBE;
  daw_project_free(p);
  /* behind a MIDI effect: what it gives (a transpose: the same note on) */
  p = env_project(&r, &d, 0);
  daw_chain_insert(&p->tracks[0]->chain, 0, "daw.pitch");
  const float behind = env_level(p, 0, 2399);
  DAW_TEST_ASSERT(behind == 1.0f,
                  "behind a MIDI effect: its notes reach the envelope (%g)",
                  behind);
  daw_project_free(p);
  /* its input 72 frames late (a limiter looking ahead before it): the
   * notes heard as late, the envelope where its audio is */
  p = env_project(&r, &d, 0);
  env_level(p, 0, 0);
  memcpy(out_b, out_a, sizeof(float) * FRAMES * 2);
  DAW_DEVICE *l = daw_chain_insert(&p->tracks[0]->chain, 0, "daw.limiter");
  for (uint32_t i = 0; l && i < l->type->n_params; i++) {
    if (l->type->params[i].id == 4) {
      l->params[i] = 0;
    }
  }
  env_level(p, 0, 0);
  size_t diff = 0;
  for (size_t k = 0; k < (FRAMES - 72) * 2; k++) {
    diff += out_b[k] != out_a[k + 72 * 2];
  }
  DAW_TEST_ASSERT(l && diff == 0 && out_a[0] == 0.0f,
                  "its input late: the notes heard as late (%zu samples "
                  "differ, %g first)",
                  diff, out_a[0]);
  DAW_TEST_ASSERT(daw_rt_violations == 0, "no allocation or lock (%d)",
                  daw_rt_violations);
  daw_project_free(p);
}

/* --- the model --------------------------------------------------------- */

static void test_routes(void) {
  DAW_DEVICE *r, *d;
  DAW_PROJECT *p = project(&r, &d, 0.0f);
  DAW_TRACK *t2 = daw_track_add(p, "u", DAW_TRACK_AUDIO, -1);
  DAW_DEVICE *out = probe_add(&t2->chain);
  DAW_TEST_ASSERT(
      !daw_mod_route(r, 0, out, 0, 0.5f) && !daw_mod_route(r, 0, d, 2, 0.5f) &&
          !daw_mod_route(r, 0, r, DAW_RACK_MOD(1, DAW_MOD_KIND), 0.5f) &&
          !daw_mod_route(r, DAW_RACK_MODS, d, 0, 0.5f) &&
          !daw_mod_route(r, 0, r, DAW_RACK_ALL_FX, 0.5f),
      "refused: outside the rack, a rebuilding parameter, a "
      "modulator's kind, no such modulator, no such parameter");
  DAW_MOD_ROUTE *a = daw_mod_route(r, 0, d, 0, 0.5f);
  DAW_MOD_ROUTE *b = daw_mod_route(r, 0, d, 0, 3.0f);
  daw_mod_route(r, 1, d, 0, -0.25f);
  daw_mod_route(r, 2, r, DAW_RACK_SPLIT(1), 0.1f);
  DAW_TEST_ASSERT(a && a == b && b->depth == 1.0f && r->n_routes == 3 &&
                      daw_mod_routes_on(p, d->id, 0, NULL, NULL) == 2,
                  "one route a modulator and target: its depth again "
                  "(clamped); two onto the level");
  /* saved and read back (a rack of a device the registry knows);
   * unset modulators' fields not written */
  DAW_DEVICE *r2 = daw_chain_add(&t2->chain, DAW_EFFECT_RACK);
  DAW_DEVICE *clip = daw_chain_add(daw_rack_add_chain(r2, "c"), "udsp.clip");
  r2->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_LFO;
  r2->params[DAW_RACK_MOD(0, DAW_MOD_RATE)] = 3.0f;
  daw_mod_route(r2, 0, clip, 0, 0.5f);
  daw_mod_route(r2, 1, clip, 0, -0.25f);
  daw_mod_route(r2, 2, r2, DAW_RACK_MACRO(3), 0.1f);
  char *text = daw_preset_text(r2);
  char err[256];
  DAW_DEVICE *back =
      text ? daw_preset_build(p, &t2->chain, 2, text, 0, err, sizeof err)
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
  DAW_DEVICE *drum = daw_chain_add(&t2->chain, DAW_DRUM_RACK);
  daw_rack_add_pad(drum, "kick", 36);
  DAW_CHAIN *ret = daw_rack_add_return(drum, "A");
  DAW_DEVICE *rc = daw_chain_add(ret, "udsp.clip");
  daw_mod_route(drum, 0, rc, 0, 0.75f);
  text = daw_preset_text(drum);
  back = text ? daw_preset_build(p, &t2->chain, 4, text, 0, err, sizeof err)
              : NULL;
  DAW_TEST_ASSERT(text && strstr(text, "\"device\": [1, 0]") && back &&
                      back->n_routes == 1 &&
                      back->routes[0].device ==
                          back->returns[0]->devices[0]->id,
                  "a route into a drum rack's return: saved by its path, read "
                  "back");
  free(text);
  /* undone */
  DAW_HISTORY *h = daw_history_new(p, 16);
  daw_edit_begin(h, "Modulate", 0);
  daw_edit_touch_mappings(h);
  daw_mod_unroute(r, 1, d->id, 0);
  daw_edit_end(h);
  const size_t gone = r->n_routes;
  daw_history_undo(h);
  DAW_TEST_ASSERT(gone == 2 && r->n_routes == 3 && r->routes[1].mod == 1,
                  "a route taken out, undone: back");
  /* pruned with its target; the rack's own kept, its own macro's too */
  daw_macro_map(p, r, 0, r, DAW_RACK_SELECTOR);
  daw_chain_remove(r->chains[0], 0);
  daw_project_prune(p);
  DAW_TEST_ASSERT(r->n_routes == 1 && r->routes[0].device == r->id &&
                      r->n_maps == 1,
                  "its target removed: its routes gone, the rack's own "
                  "route and macro kept (%zu, %zu)",
                  r->n_routes, r->n_maps);
  daw_history_free(h);
  daw_project_free(p);
}

/* retriggered once (LFOTool's Env): free-running before a note; from the
 * note one cycle, then held at its end; the next note again */
static void test_once(void) {
  float pr[DAW_RACK_ALL], v[64];
  DAW_MODS s;
  params_of(pr, DAW_MOD_LFO, 2); /* saw up, 16 ticks a cycle */
  pr[DAW_RACK_MOD(0, DAW_MOD_RETRIG)] = DAW_RETRIG_ONCE;
  daw_mods_init(&s, 1);
  ticks(&s, pr, v, 20);
  const int ran = v[17] < v[15] && v[16] == -1.0f; /* looped freely */
  daw_mods_note(&s, pr, 1);
  ticks(&s, pr, v, 40);
  const int cycle = v[0] == -1.0f && v[15] == -1.0f + 15 * 0.125f;
  int held = 1;
  for (int k = 16; k < 40; k++) {
    held &= v[k] > 0.999f && v[k] == v[16];
  }
  daw_mods_note(&s, pr, 0);
  ticks(&s, pr, v + 40, 2);
  daw_mods_note(&s, pr, 1);
  ticks(&s, pr, v + 42, 3);
  DAW_TEST_ASSERT(ran && cycle && held && v[41] == v[16] && v[42] == -1.0f &&
                      v[44] == -0.75f,
                  "once: free before a note, a cycle from it, held at its end "
                  "(a note off changes nothing), again at the next (%g %g)",
                  v[16], v[44]);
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
