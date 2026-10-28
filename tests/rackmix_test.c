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

static size_t tone_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(TONE);
}

static void tone_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)s, (void)data;
  TONE *t = st;
  t->ph[0] = t->ph[1] = 0.0;
}

static void tone_set(void *st, uint32_t i, float v) {
  (void)st, (void)i, (void)v;
}

static void tone_process(void *st, const DAW_PROCESS *p) {
  TONE *t = st;
  for (uint32_t i = 0; i < p->frames; i++) {
    p->io[2 * i] = (float)(0.5 * sin(t->ph[0]));
    p->io[2 * i + 1] = (float)(0.25 * sin(t->ph[1]));
    t->ph[0] += 6.283185307179586 * 1000.0 / RATE;
    t->ph[1] += 6.283185307179586 * 300.0 / RATE;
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
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 8 * DAW_PPQN;
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_AUDIO, -1);
  daw_chain_add(&t->chain, "udsp.clip")->type = &TONE_TYPE;
  DAW_DEVICE *r = daw_chain_add(&t->chain, DAW_EFFECT_RACK);
  DAW_CHAIN *c = daw_rack_add_chain(r, "c");
  if (latency) {
    DAW_DEVICE *k = daw_chain_add(c, "daw.compressor");
    daw_device_set(k, "ratio", 1);
    daw_device_set(k, "lookahead", 1);
  }
  DAW_DEVICE *u = daw_chain_add(c, "daw.utility");
  daw_device_set(u, "phase left", 1);
  daw_device_set(u, "phase right", 1);
  *rack = r;
  return p;
}

static void render(DAW_PROJECT *p, float *o) {
  DAW_RENDER r;
  char err[256];
  memset(o, 0, sizeof(float) * FRAMES * 2);
  if (!daw_render_open(&r, p, 0, err, sizeof(err))) {
    printf("  render: %s\n", err);
    return;
  }
  daw_rt_guarded = 1;
  daw_render_next(&r, o, FRAMES);
  daw_rt_guarded = 0;
  daw_render_close(&r);
}

/* the most got differs from k * want, from frame `from` on */
static float worst(float k, int from) {
  float w = 0.0f;
  for (int i = 2 * from; i < FRAMES * 2; i++) {
    const float d = fabsf(got[i] - k * want[i]);
    w = d > w ? d : w;
  }
  return w;
}

static void test_mix(void) {
  DAW_DEVICE *r;
  DAW_PROJECT *p = project(0, &r);
  r->bypass = 1;
  render(p, want);
  r->bypass = 0;
  render(p, got);
  DAW_TEST_ASSERT(worst(-1.0f, 0) == 0.0f,
                  "at 100 %% and 0 dB: the chain's output, the same bits");
  r->params[DAW_RACK_MIX] = 50.0f;
  render(p, got);
  DAW_TEST_ASSERT(worst(0.0f, 0) < 1e-6f,
                  "at 50 %%: the turned wet against its dry, gone (%g)",
                  (double)worst(0.0f, 0));
  r->params[DAW_RACK_MIX] = 25.0f;
  r->params[DAW_RACK_GAIN] = -6.0206f;
  render(p, got);
  DAW_TEST_ASSERT(worst(0.25f, 0) < 1e-5f,
                  "at 25 %% and -6 dB: a half of three quarters less a "
                  "quarter, a quarter (%g)",
                  (double)worst(0.25f, 0));
  daw_project_free(p);
}

/* the dry delayed to meet a wet the compressor's lookahead made late */
static void test_latency(void) {
  DAW_DEVICE *r;
  DAW_PROJECT *p = project(1, &r);
  r->params[DAW_RACK_MIX] = 50.0f;
  render(p, got);
  float peak = 0.0f;
  for (int i = 0; i < FRAMES * 2; i++) {
    peak = fabsf(got[i]) > peak ? fabsf(got[i]) : peak;
  }
  DAW_TEST_ASSERT(peak < 1e-5f,
                  "behind a lookahead: the dry aligned, the two gone at 50 %% "
                  "(%g)",
                  (double)peak);
  daw_project_free(p);
}

/* an outer rack's macro onto the inner one's dry / wet (a Snap Heap's
 * macro on a nested Multipass' mix): at 0 the chain's turned output
 * cancelled against nothing -- dry --, at 127 halfway */
static void test_macro(void) {
  DAW_DEVICE *r;
  DAW_PROJECT *p = project(0, &r);
  DAW_TRACK *t = p->tracks[0];
  r->bypass = 1;
  render(p, want);
  r->bypass = 0;
  daw_chain_group(&t->chain, 1);
  DAW_DEVICE *outer = t->chain.devices[1];
  DAW_MACRO_MAP *m = daw_macro_map(p, outer, 0, r, DAW_RACK_MIX);
  if (m) {
    m->min = 0.0f;
    m->max = 50.0f;
  }
  daw_control_move(p, outer, DAW_RACK_MACRO(0), 0.0f, NULL, NULL);
  render(p, got);
  const float dry = worst(1.0f, 0);
  daw_control_move(p, outer, DAW_RACK_MACRO(0), 127.0f, NULL, NULL);
  render(p, got);
  DAW_TEST_ASSERT(m && dry < 1e-6f && worst(0.0f, 0) < 1e-6f,
                  "an outer macro on the inner dry / wet: 0 all dry, 127 "
                  "at 50 %% (%g, %g)",
                  (double)dry, (double)worst(0.0f, 0));
  daw_project_free(p);
}

static void test_saved(void) {
  DAW_DEVICE *r;
  DAW_PROJECT *p = project(0, &r);
  r->params[DAW_RACK_MIX] = 33.0f;
  r->params[DAW_RACK_GAIN] = 3.5f;
  daw_chain_remove(&p->tracks[0]->chain, 0); /* the tone: a test's own */
  char dir[] = "/tmp/daw-rackmix-XXXXXX", path[600], err[256], warn[256];
  int ok = mkdtemp(dir) != NULL;
  snprintf(path, sizeof path, "%s/song", dir);
  ok = ok && daw_project_save(p, path, err, sizeof err);
  snprintf(path, sizeof path, "%s/song/project.json", dir);
  DAW_PROJECT *q =
      ok ? daw_project_load(path, 0, err, sizeof err, warn, sizeof warn) : NULL;
  const DAW_DEVICE *qr = q && q->n_tracks && q->tracks[0]->chain.n_devices == 1
                             ? q->tracks[0]->chain.devices[0]
                             : NULL;
  DAW_TEST_ASSERT(qr && qr->params[DAW_RACK_MIX] == 33.0f &&
                      qr->params[DAW_RACK_GAIN] == 3.5f,
                  "saved and read back (%s; %g %g)", q ? "read" : err,
                  qr ? (double)qr->params[DAW_RACK_MIX] : -1.0,
                  qr ? (double)qr->params[DAW_RACK_GAIN] : -1.0);
  daw_project_free(q);
  daw_project_free(p);
  char cmd[700];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
  if (system(cmd) != 0) {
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
