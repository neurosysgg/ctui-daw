/* d6b: a plugin in a process of its own, as a device -- the suites' VST3
 * (tests/vst3/plugin.c) through the bridge (engine/bridge.c, the block
 * and the helper's host mode): its run-time type, blocks with their
 * parameters and notes at their offsets, its state both ways, inside a
 * plan's render (the same bits as without it, where it's unity), and
 * what a crash, a hang, a kill and a plugin that won't load leave. d6d:
 * the controller kept up with the DAW's changes, and the plugin's editor
 * -- refused without a display, and with DAW_TEST_X (tools/x-private.sh:
 * an X server of its own, never the desktop's) shown in a window of the
 * helper's, its size the plugin's, its timer run, closed by the window's
 * close button and by the DAW.
 *
 * With $DAW_TEST_WINE naming the plugin built for Windows (`make
 * test-wine`: it, the Windows helper and a wine prefix set), the cases
 * that aren't Linux's alone run on it through the bridge under wine
 * (io/plugins/wine.h): the same plugin, the same answers. */

#define _GNU_SOURCE

#include "test_proc.h"

#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifndef _WIN32
#include <xcb/xcb.h>
#endif

#include "daw_test.h"
#include "engine/bridge.h"
#include "engine/plan/plan.h"
#include "engine/pool.h"
#include "engine/render.h"
#include "engine/stream.h"
#include "io/plugins/vst3dev.h"
#include "io/plugins/vst3host.h"
#include "io/plugins/vst3proto_kinds.h"
#include "io/plugins/vst3scan.h"
#include "rt_guard.h"

#define RATE 48000
#define TEST_BUNDLE VST3_TEST "/ctui-daw-test.vst3"
#define GAIN_CID "C7D1A0E16A2B4C3D9E8F706152433A01"
#define SINE_CID "C7D1A0E16A2B4C3D9E8F706152433A03"
#define FIFTH_CID "C7D1A0E16A2B4C3D9E8F706152433A04"
#define FRAMES 256

static double secs(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static DAW_VST3_PLUGINS plugins;
static DAW_DEVICE_TYPE *gain_t, *sine_t, *fifth_t;
static DAW_VST3_HOST offline_host, live_host;
static DAW_HOST offline, live;

static void hosts(void) {
  offline_host = (DAW_VST3_HOST){.offline = 1, .quit_ms = 300};
  live_host = (DAW_VST3_HOST){.deadline = 1.0, .quit_ms = 300};
  snprintf(offline_host.helper, sizeof offline_host.helper, "%s", VST3_HELPER);
  snprintf(live_host.helper, sizeof live_host.helper, "%s", VST3_HELPER);
  offline = (DAW_HOST){.bridge_open = daw_vst3_bridge_open,
                       .bridge_close = daw_vst3_bridge_close,
                       .bridge_user = &offline_host};
  live = offline;
  live.bridge_user = &live_host;
}

/* the bundle the cases play: the suites' plugin, or its Windows build */
static const char *bundle = TEST_BUNDLE;

static void test_types(void) {
  const char *bundles[] = {bundle, NULL};
  DAW_VST3_SCAN_OPTS o = {VST3_HELPER, NULL, 5000, 0};
  daw_vst3_scan_bundles(&plugins, bundles, &o, NULL);
  const DAW_VST3_BUNDLE *b = NULL;
  const DAW_VST3_CLASS *g = daw_vst3_class(&plugins, GAIN_CID, &b);
  const DAW_VST3_CLASS *s = daw_vst3_class(&plugins, SINE_CID, NULL);
  gain_t = g ? daw_vst3_type_new(b, g) : NULL;
  sine_t = s ? daw_vst3_type_new(b, s) : NULL;
  const DAW_VST3_CLASS *f = daw_vst3_class(&plugins, FIFTH_CID, NULL);
  fifth_t = f ? daw_vst3_type_new(b, f) : NULL;
  DAW_TEST_ASSERT(fifth_t && fifth_t->role == DAW_ROLE_MIDI &&
                      !fifth_t->n_inputs && !fifth_t->n_outputs,
                  "a note effect's type: a MIDI effect, no audio");
  DAW_TEST_ASSERT(gain_t && sine_t, "a type for each class scanned");
  if (!gain_t || !sine_t) {
    return;
  }
  DAW_TEST_ASSERT(strcmp(gain_t->id, "vst3." GAIN_CID) == 0 &&
                      strcmp(gain_t->name, "ctui-daw Test Gain") == 0 &&
                      gain_t->role == DAW_ROLE_EFFECT &&
                      sine_t->role == DAW_ROLE_INSTRUMENT,
                  "its id, name and role (%s)", gain_t->id);
  const DAW_PARAM_INFO *p = gain_t->params;
  DAW_TEST_ASSERT(
      gain_t->n_params == 5 && p[0].id == 0 && p[0].scale == DAW_SCALE_LINEAR &&
          p[0].def == 0.5f && strcmp(p[0].unit, "dB") == 0 &&
          strcmp(p[0].short_name, "Gn") == 0 &&
          (p[0].flags & DAW_PARAM_AUTOMATE) && p[1].scale == DAW_SCALE_TOGGLE &&
          (p[4].flags & DAW_PARAM_HIDDEN),
      "the plugin's parameters: ids, scales, flags");
  const DAW_BRIDGE_PLUGIN *sp = sine_t->plugin;
  DAW_TEST_ASSERT(sine_t->n_params == 6 && sp->ids[2] == 12 &&
                      (sine_t->params[2].flags & DAW_PARAM_HIDDEN) &&
                      sp->send[2] == DAW_BRIDGE_CONTROLLER && sp->send[0],
                  "a controller's stand-in (IMidiMapping's CC 7): hidden, "
                  "sent only as a controller moves it");
  DAW_TEST_ASSERT(gain_t->n_inputs == 2 &&
                      gain_t->inputs[0].type == DAW_BUS_MAIN &&
                      gain_t->inputs[1].type == DAW_BUS_AUX &&
                      gain_t->inputs[1].channels == 2 &&
                      !gain_t->inputs[1].flags && gain_t->n_outputs == 1 &&
                      sine_t->n_inputs == 0 && sine_t->n_outputs == 1,
                  "its buses as the plan routes them: stereo each");
  DAW_TEST_ASSERT(daw_device_type_add(gain_t) && daw_device_type_add(sine_t) &&
                      daw_device_type("vst3." SINE_CID) == sine_t &&
                      !daw_device_type_add(gain_t),
                  "added: found by id beside the built-ins, once");
  int listed = 0;
  for (size_t i = 0; daw_device_type_at(i); i++) {
    listed |= daw_device_type_at(i) == gain_t;
  }
  DAW_TEST_ASSERT(!listed && daw_device_runtime_at(0) == gain_t,
                  "not among the built-ins' list");
  if (fifth_t && !daw_device_type_add(fifth_t)) {
    DAW_TEST_ASSERT(0, "the fifth added");
  }
}

/* an instance on a host, its parameters at their defaults */
static void *inst(const DAW_DEVICE_TYPE *t, const DAW_HOST *h, const void *data,
                  int set) {
  DAW_SETUP su = {RATE, DAW_MAX_BLOCK, h, t, NULL, NULL};
  void *st = calloc(1, t->size(&su));
  t->init(st, &su, data);
  for (uint32_t i = 0; set && i < t->n_params; i++) {
    t->set_param(st, i, t->params[i].def);
  }
  return st;
}

static void drop(const DAW_DEVICE_TYPE *t, void *st) {
  t->fini(st);
  free(st);
}

static DAW_TRANSPORT tr = {RATE, 1, 0, 0.0, 120.0, 4, 0, 0,
                           0,    0, 4, 0.0, NULL,  0, 0};

static void run(const DAW_DEVICE_TYPE *t, void *st, float *io, uint32_t n,
                const DAW_PARAM_AT *params, uint32_t np,
                const DAW_NOTE_AT *notes, uint32_t nn) {
  DAW_PROCESS p = {io,   n, notes, nn, params, np,   &tr,
                   NULL, 0, NULL,  0,  NULL,   NULL, 0};
  t->process(st, &p);
}

static void ramp(float *io, uint32_t n) {
  for (uint32_t i = 0; i < n * 2; i++) {
    io[i] = (float)(i % 97) / 97.0f - 0.5f;
  }
}

static void test_gain(void) {
  if (!gain_t) {
    return;
  }
  void *st = inst(gain_t, &offline, NULL, 1);
  DAW_BRIDGE *b = daw_bridge_of(st);
  DAW_TEST_ASSERT(b && daw_vst3_bridge_pid(b) > 0,
                  "an instance: its helper started, READY (%s)",
                  offline_host.error);
  if (!b) {
    free(st);
    return;
  }
  DAW_TEST_ASSERT(b->shm->n_in == 2 && b->shm->in_ch[0] == 2 &&
                      b->shm->in_ch[1] == 2 && b->shm->n_out == 1 &&
                      b->shm->out_ch[0] == 2 && gain_t->latency(st) == 0,
                  "its buses arranged: stereo in, a sidechain, stereo out");
  float io[FRAMES * 2], in[FRAMES * 2];
  ramp(io, FRAMES);
  memcpy(in, io, sizeof io);
  DAW_TEST_ASSERT(b->known && b->n_dirty == 0,
                  "its values read back as it started: the defaults set "
                  "after are the plugin's own, nothing to send");
  run(gain_t, st, io, FRAMES, NULL, 0, NULL, 0);
  DAW_TEST_ASSERT(b->shm->n_changes == 0, "its first block: no changes");
  DAW_TEST_ASSERT(memcmp(io, in, sizeof io) == 0,
                  "at its default (x1): the input, to the bit");
  /* gain 0.25 (x0.5) from the block's start, back to 0.5 at frame 100 */
  DAW_PARAM_AT ch[2] = {{0, 0, 0.25f}, {100, 0, 0.5f}};
  memcpy(io, in, sizeof io);
  run(gain_t, st, io, FRAMES, ch, 2, NULL, 0);
  int ok = 1;
  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    ok &= io[i] == (i / 2 < 100 ? in[i] * 0.5f : in[i]);
  }
  DAW_TEST_ASSERT(ok, "parameter changes at their offsets, sample-exact");
  gain_t->set_param(st, 1, 1.0f); /* bypass, before it plays on */
  DAW_PARAM_AT down = {0, 0, 0.0f};
  memcpy(io, in, sizeof io);
  run(gain_t, st, io, FRAMES, &down, 1, NULL, 0);
  DAW_TEST_ASSERT(memcmp(io, in, sizeof io) == 0,
                  "a set_param waiting goes with the next block (bypassed)");

  /* the state: the component's two doubles, no controller state */
  void *blob = NULL;
  size_t len = 0;
  double v[2] = {0, 0};
  uint32_t cl = 0;
  DAW_TEST_ASSERT(
      daw_vst3_bridge_get_state(b, &blob, &len) && len == 24 &&
          (memcpy(&cl, blob, 4), cl == 16) &&
          (memcpy(v, (char *)blob + 4, 16), v[0] == 0.0) && v[1] == 1.0,
      "its state: gain and bypass as it plays now (%zu bytes)", len);
  DAW_TEST_ASSERT(b->late == 0 && b->blocks == 4 && !b->dead,
                  "four blocks answered (offline_settle's and three), none "
                  "late");
  /* its text, its way (its gain in dB, 2 v), its unit after; a switch's */
  char t1[64] = "", t2[64] = "", t3[64] = "";
  float back = 0;
  DAW_TEST_ASSERT(
      daw_vst3_bridge_text(b, gain_t, 0, 0.25f, t1, sizeof t1) &&
          !strcmp(t1, "-6.0 dB") &&
          daw_vst3_bridge_text(b, gain_t, 0, 0.25f, t2, sizeof t2) &&
          !strcmp(t2, t1) &&
          daw_vst3_bridge_text(b, gain_t, 1, 1.0f, t3, sizeof t3) &&
          !strcmp(t3, "On"),
      "the plugin's own text: \"%s\", \"%s\"", t1, t3);
  DAW_TEST_ASSERT(daw_vst3_bridge_parse(b, gain_t, 0, "0", &back) &&
                      back == 0.5f &&
                      !daw_vst3_bridge_parse(b, gain_t, 0, "loud", &back),
                  "and read back its way (0 dB: x1, %g)", back);
  drop(gain_t, st);

  /* a new instance from a state (no parameters set: the state's stand) */
  if (blob && len == 24) {
    v[0] = 0.125; /* x0.25 */
    v[1] = 0;
    memcpy((char *)blob + 4, v, 16);
    DAW_BRIDGE_DATA d = {blob, len, 0};
    st = inst(gain_t, &offline, &d, 0);
    memcpy(io, in, sizeof io);
    run(gain_t, st, io, FRAMES, NULL, 0, NULL, 0);
    ok = daw_bridge_of(st) != NULL;
    for (uint32_t i = 0; i < FRAMES * 2; i++) {
      ok &= io[i] == in[i] * 0.25f;
    }
    DAW_TEST_ASSERT(ok, "started from a state: it plays as the state says");
    DAW_TEST_ASSERT(!daw_vst3_bridge_set_state(daw_bridge_of(st), "xx", 2),
                    "a state that isn't one: refused");
    float plain[5] = {-1, -1, -1, -1, -1};
    DAW_TEST_ASSERT(
        daw_vst3_bridge_get_params(daw_bridge_of(st), gain_t, plain) &&
            plain[0] == 0.125f && plain[1] == 0 && plain[2] == 0 &&
            plain[4] == 0,
        "its parameters read back as the state set them "
        "(gain %g)",
        plain[0]);
    drop(gain_t, st);
  }
  free(blob);
}

/* a plugin with more buses than the DAW takes (Kilohearts' Multipass:
 * six outputs): the rest left inactive, given buffers of their own --
 * it loads and plays its main bus (it failed to load, played through) */
static void test_many_buses(void) {
  if (!gain_t) {
    return;
  }
  setenv("DAW_TEST_PLUGIN_OUTS", "6", 1);
  void *st = inst(gain_t, &offline, NULL, 1);
  unsetenv("DAW_TEST_PLUGIN_OUTS");
  DAW_BRIDGE *b = daw_bridge_of(st);
  DAW_TEST_ASSERT(b && b->shm->n_out == DAW_MAX_BUSES,
                  "six outputs: loaded, the DAW's %d of them (%s)",
                  DAW_MAX_BUSES, offline_host.error);
  if (!b) {
    free(st);
    return;
  }
  float io[FRAMES * 2], in[FRAMES * 2];
  ramp(io, FRAMES);
  memcpy(in, io, sizeof io);
  DAW_PARAM_AT half = {0, 0, 0.25f};
  run(gain_t, st, io, FRAMES, &half, 1, NULL, 0);
  int ok = 1;
  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    ok &= io[i] == in[i] * 0.5f;
  }
  DAW_TEST_ASSERT(ok && b->late == 0 && !b->dead,
                  "its main bus plays (x0.5), the aux ones dropped");
  drop(gain_t, st);
}

/* u1d: a live host that doesn't wait for a plugin to load -- the
 * instance answers as one that doesn't (an effect's input, an
 * instrument's silence) until it's settled, then plays what the device
 * asked for meanwhile; a helper gone while loading fails once */
static void test_behind(void) {
  if (!gain_t || !sine_t) {
    return;
  }
  DAW_VST3_HOST behind_host = live_host;
  behind_host.behind = 1;
  behind_host.deadline = 400.0; /* its first blocks waited for */
  DAW_HOST behind = live;
  behind.bridge_user = &behind_host;
  void *st = inst(gain_t, &behind, NULL, 0);
  gain_t->set_param(st, 0, 0.25f); /* x0.5, asked while it loads */
  DAW_BRIDGE *b = daw_bridge_of(st);
  DAW_TEST_ASSERT(b && daw_vst3_bridge_pid(b) > 0 && !atomic_load(&b->ready),
                  "opened behind: its helper started, not waited for");
  if (!b) {
    drop(gain_t, st);
    return;
  }
  float io[FRAMES * 2], in[FRAMES * 2];
  ramp(io, FRAMES);
  memcpy(in, io, sizeof io);
  void *blob = NULL;
  size_t len = 0;
  const double t0 = secs();
  const int asked = daw_vst3_bridge_get_state(b, &blob, &len);
  DAW_TEST_ASSERT(!asked && secs() - t0 < 0.1,
                  "asked while loading: no answer, at once");
  run(gain_t, st, io, FRAMES, NULL, 0, NULL, 0);
  DAW_TEST_ASSERT(!memcmp(io, in, sizeof io) && b->blocks == 0,
                  "loading: the effect's input as it came, nothing sent");
  int r = 0;
  for (int i = 0; i < 5000 && !(r = daw_vst3_bridge_settle(b)); i++) {
    usleep(1000);
  }
  DAW_TEST_ASSERT(r == 1 && atomic_load(&b->ready) && b->known &&
                      b->n_dirty == 1,
                  "settled: loaded, its values read back, the one the "
                  "device asked for still to send");
  memcpy(io, in, sizeof io);
  run(gain_t, st, io, FRAMES, NULL, 0, NULL, 0);
  int half = 1;
  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    half &= io[i] == in[i] * 0.5f;
  }
  DAW_TEST_ASSERT(half && b->blocks == 1,
                  "then played, at the gain asked for while it loaded");
  drop(gain_t, st);
  /* an instrument: silent while it loads */
  st = inst(sine_t, &behind, NULL, 1);
  DAW_NOTE_AT on = {0, {1, 69, 0.8f, 0}};
  ramp(io, FRAMES);
  run(sine_t, st, io, FRAMES, NULL, 0, &on, 1);
  float m = 0.0f;
  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    m = fabsf(io[i]) > m ? fabsf(io[i]) : m;
  }
  DAW_TEST_ASSERT(m == 0.0f, "an instrument loading: silence");
  drop(sine_t, st);
  /* its helper gone before it loaded (held back in initialize(): killed
   * by then whatever the machine's load) */
  setenv("DAW_TEST_PLUGIN_SLOW", "2000", 1);
  st = inst(gain_t, &behind, NULL, 1);
  unsetenv("DAW_TEST_PLUGIN_SLOW");
  b = daw_bridge_of(st);
  if (b) {
    daw_test_kill(daw_vst3_bridge_pid(b));
    r = 0;
    for (int i = 0; i < 5000 && !(r = daw_vst3_bridge_settle(b)); i++) {
      usleep(1000);
    }
    memcpy(io, in, sizeof io);
    run(gain_t, st, io, FRAMES, NULL, 0, NULL, 0);
    DAW_TEST_ASSERT(
        r == -1 && atomic_load(&b->dead) && daw_vst3_bridge_settle(b) == -1 &&
            !memcmp(io, in, sizeof io) && strstr(behind_host.error, "ended"),
        "its helper gone while loading: failed for good (%s), "
        "the input through",
        behind_host.error);
  }
  drop(gain_t, st);
}

/* u1e: the control channel's requests in flight -- a helper that stops
 * answering (SIGSTOP: not gone, not answering) costs a text a moment,
 * the last text standing in, then nothing; its late replies, once it
 * goes on, kept where they're for; states asked of two side by side, a
 * late one dropped, not taken for the next ask's */
static void test_inflight(void) {
  if (!gain_t) {
    return;
  }
  void *st = inst(gain_t, &offline, NULL, 0);
  void *st2 = inst(gain_t, &offline, NULL, 0);
  DAW_BRIDGE *b = daw_bridge_of(st), *b2 = daw_bridge_of(st2);
  char t[64] = "";
  /* a frame's wait each ask, as the screen's: under load (the suites side
   * by side, sanitized) the reply may come a frame or more later */
  DAW_VST3_EVENT ev[4];
  int got = 0;
  for (int i = 0;
       b && b2 && i < 2000 &&
       !(got = daw_vst3_bridge_text(b, gain_t, 0, 0.25f, t, sizeof t));
       i++) {
    daw_vst3_bridge_events(b, ev, 4);
    usleep(1000);
  }
  DAW_TEST_ASSERT(b && b2 && got && !strcmp(t, "-6.0 dB"),
                  "a quick plugin's text, asked frame by frame (\"%s\")", t);
  if (!b || !b2) {
    drop(gain_t, st);
    drop(gain_t, st2);
    return;
  }
  /* both asked, then both taken: by the slowest's time, not the sum */
  void *s1 = NULL, *s2 = NULL;
  size_t l1 = 0, l2 = 0;
  DAW_TEST_ASSERT(
      daw_vst3_bridge_state_ask(b) && daw_vst3_bridge_state_ask(b2) &&
          daw_vst3_bridge_state_take(b, daw_vst3_deadline(5000), &s1, &l1) &&
          daw_vst3_bridge_state_take(b2, daw_vst3_deadline(5000), &s2, &l2) &&
          l1 == 24 && l2 == 24,
      "two states asked side by side, each taken (%zu, %zu bytes)", l1, l2);
  free(s1);
  free(s2);

  daw_test_hold(daw_vst3_bridge_pid(b));
  double t0 = secs();
  t[0] = 0;
  int r = daw_vst3_bridge_text(b, gain_t, 0, 0.5f, t, sizeof t);
  DAW_TEST_ASSERT(r && !strcmp(t, "-6.0 dB") && secs() - t0 < 0.05,
                  "not answering: the last text while its own is on the way, "
                  "at once (\"%s\", %.1f ms)",
                  t, (secs() - t0) * 1e3);
  t0 = secs();
  r = daw_vst3_bridge_text(b, gain_t, 1, 1.0f, t, sizeof t);
  DAW_TEST_ASSERT(!r && secs() - t0 < 0.05,
                  "a parameter with no text yet: none (the caller's own)");
  DAW_TEST_ASSERT(
      daw_vst3_bridge_state_ask(b) &&
          !daw_vst3_bridge_state_take(b, daw_vst3_deadline(30), &s1, &l1),
      "a state not come by its deadline: none, dropped");
  usleep(300000); /* past STUCK_NS */
  t0 = secs();
  r = daw_vst3_bridge_text(b, gain_t, 0, 0.5f, t, sizeof t);
  const int asked = daw_vst3_bridge_get_state(b, &s1, &l1);
  DAW_TEST_ASSERT(!r && !asked && secs() - t0 < 0.05,
                  "stuck past a moment: no stale text, asks fail at once "
                  "(%.1f ms)",
                  (secs() - t0) * 1e3);
  daw_test_go_on(daw_vst3_bridge_pid(b));
  for (int i = 0;
       i < 200 && !daw_vst3_bridge_text(b, gain_t, 0, 0.5f, t, sizeof t); i++) {
    daw_vst3_bridge_events(b, ev, 4); /* the tick's: replies read */
    usleep(1000);
  }
  DAW_TEST_ASSERT(!strcmp(t, "0.0 dB"),
                  "going on: the late text kept for its value (\"%s\")", t);
  DAW_TEST_ASSERT(daw_vst3_bridge_get_state(b, &s1, &l1) && l1 == 24 &&
                      daw_vst3_bridge_text(b, gain_t, 1, 1.0f, t, sizeof t) &&
                      !strcmp(t, "On"),
                  "and asks answered again, each its own reply (%zu bytes, "
                  "\"%s\")",
                  l1, t);
  free(s1);
  drop(gain_t, st);
  drop(gain_t, st2);
}

static void test_sine(void) {
  if (!sine_t) {
    return;
  }
  void *st = inst(sine_t, &offline, NULL, 1);
  float io[FRAMES * 2];
  memset(io, 0x7f, sizeof io); /* an instrument writes all of it */
  DAW_NOTE_AT notes[2] = {{10, {1, 69, 1.0f, 0}}, {200, {0, 69, 0.0f, 0}}};
  run(sine_t, st, io, FRAMES, NULL, 0, notes, 2);
  /* the plugin's own arithmetic, here */
  int ok = 1;
  double phase = 0;
  for (uint32_t i = 0; i < FRAMES; i++) {
    float y = 0;
    if (i >= 10 && i < 200) {
      y = (float)(0.5 * 1.0 * sin(phase));
      phase += 2 * M_PI * 440 * pow(2, (69 - 69) / 12.0) / RATE;
    }
    ok &= io[i * 2] == y && io[i * 2 + 1] == y;
  }
  DAW_TEST_ASSERT(ok, "an instrument: notes at their offsets, to the bit");

  /* a note held while blocks go late isn't left on: let go meanwhile,
   * the plugin's told at the next block it hears */
  DAW_NOTE_AT on = {0, {1, 60, 1.0f, 0}};
  run(sine_t, st, io, FRAMES, NULL, 0, &on, 1);
  DAW_BRIDGE *b = daw_bridge_of(st);
  int heard = 0;
  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    heard |= io[i] != 0;
  }
  drop(sine_t, st);

  /* live: a block the plugin takes 50 ms over (Stall), the next one --
   * the note-off -- skipped while it's late, then caught up */
  st = inst(sine_t, &live, NULL, 1);
  b = daw_bridge_of(st);
  run(sine_t, st, io, FRAMES, NULL, 0, &on, 1);
  heard = 0;
  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    heard |= io[i] != 0;
  }
  DAW_PARAM_AT stall = {0, 1, 1.0f};
  DAW_NOTE_AT off = {0, {0, 60, 0.0f, 0}};
  run(sine_t, st, io, FRAMES, &stall, 1, NULL, 0);
  run(sine_t, st, io, FRAMES, NULL, 0, &off, 1);
  usleep(100000);
  run(sine_t, st, io, FRAMES, NULL, 0, NULL, 0);
  int quiet = 1;
  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    quiet &= io[i] == 0;
  }
  DAW_TEST_ASSERT(heard && quiet && b && b->late == 2 && !b->dead,
                  "a note let go during a late block: off at the next one "
                  "answered (%u late)",
                  b ? b->late : 0);
  drop(sine_t, st);
}

/* m7 e5c: a note's expressions to a plugin that lists them -- its pitch
 * as tuning (0.5 + semitones / 240), its pressure as the plugin's own
 * type (its physical mapping's) -- by the note's id, after its on; one of
 * another id heard by no note */
static void test_sine_expr(void) {
  if (!sine_t) {
    return;
  }
  void *st = inst(sine_t, &offline, NULL, 1);
  static float io[FRAMES * 2];
  const DAW_NOTE_AT notes[2] = {{10, {1, 69, 1.0f, 5}},
                                {200, {0, 69, 0.0f, 5}}};
  const DAW_CTL_AT ctls[] = {{10,
                              {.kind = DAW_EV_EXPR,
                               .number = DAW_EXPR_PITCH,
                               .id = 5,
                               .value = 12.0f}},
                             {10,
                              {.kind = DAW_EV_EXPR,
                               .number = DAW_EXPR_PRESSURE,
                               .id = 5,
                               .value = 1.0f}},
                             {50,
                              {.kind = DAW_EV_EXPR,
                               .number = DAW_EXPR_PITCH,
                               .id = 9,
                               .value = -12.0f}},
                             {100,
                              {.kind = DAW_EV_EXPR,
                               .number = DAW_EXPR_PITCH,
                               .id = 5,
                               .value = 0.0f}}};
  DAW_PROCESS p = {.io = io,
                   .frames = FRAMES,
                   .notes = notes,
                   .n_notes = 2,
                   .transport = &tr,
                   .ctls = ctls,
                   .n_ctls = 4};
  sine_t->process(st, &p);
  /* the plugin's arithmetic */
  int ok = 1;
  double phase = 0, tune = 0, press = 0;
  for (uint32_t i = 0; i < FRAMES; i++) {
    if (i == 10) {
      tune = ((0.5 + 12.0 / 240.0) - 0.5) * 240;
      press = 1.0;
    } else if (i == 100) {
      tune = (0.5 - 0.5) * 240;
    }
    float y = 0;
    if (i >= 10 && i < 200) {
      y = (float)(0.5 * 1.0 * 1.0 * (1 - press / 2) * sin(phase));
      phase += 2 * M_PI * 440 * pow(2, (69 + tune - 69) / 12.0) / RATE;
    }
    ok &= io[i * 2] == y && io[i * 2 + 1] == y;
  }
  DAW_TEST_ASSERT(ok, "a note's tuning and pressure to the plugin by its id, "
                      "to the bit; another id's to none");
  drop(sine_t, st);
}

/* e5c2: a plugin with no note expressions whose MIDI mapping gives each
 * channel its own bend and aftertouch ($DAW_TEST_PLUGIN_MPE's sine): a
 * note with expressions on a channel of its own, its pitch that channel's
 * bend (0.5 + semitones / 96) and its pressure its aftertouch; a note
 * with none on channel 1 as ever */
static void test_sine_channels(void) {
  if (!sine_t) {
    return;
  }
  setenv("DAW_TEST_PLUGIN_MPE", "1", 1);
  void *st = inst(sine_t, &offline, NULL, 1);
  unsetenv("DAW_TEST_PLUGIN_MPE");
  static float io[3][FRAMES * 2];
  const DAW_NOTE_AT on = {10, {1, 69, 1.0f, 5}};
  const DAW_CTL_AT start[] = {{10,
                               {.kind = DAW_EV_EXPR,
                                .number = DAW_EXPR_PITCH,
                                .id = 5,
                                .value = 12.0f}},
                              {10,
                               {.kind = DAW_EV_EXPR,
                                .number = DAW_EXPR_PRESSURE,
                                .id = 5,
                                .value = 1.0f}}};
  const DAW_NOTE_AT off = {200, {0, 69, 0.0f, 5}};
  const DAW_CTL_AT back = {
      0, {.kind = DAW_EV_EXPR, .number = DAW_EXPR_PITCH, .id = 5, .value = 0}};
  const DAW_NOTE_AT plain = {0, {1, 69, 1.0f, 6}};
  DAW_PROCESS p = {.io = io[0],
                   .frames = FRAMES,
                   .notes = &on,
                   .n_notes = 1,
                   .transport = &tr,
                   .ctls = start,
                   .n_ctls = 2};
  sine_t->process(st, &p);
  p = (DAW_PROCESS){.io = io[1],
                    .frames = FRAMES,
                    .notes = &off,
                    .n_notes = 1,
                    .transport = &tr,
                    .ctls = &back,
                    .n_ctls = 1};
  sine_t->process(st, &p);
  p = (DAW_PROCESS){.io = io[2],
                    .frames = FRAMES,
                    .notes = &plain,
                    .n_notes = 1,
                    .transport = &tr};
  sine_t->process(st, &p);
  /* the plugin's arithmetic: a block's channel values from its start */
  int ok = 1;
  double phase = 0;
  for (int b = 0; b < 3; b++) {
    const double tune = b == 0 ? ((0.5 + 12.0 / 96.0) - 0.5) * 96 : 0;
    const double press = b < 2 ? 1.0 : 0.0;
    phase = b == 2 ? 0 : phase;
    for (uint32_t i = 0; i < FRAMES; i++) {
      float y = 0;
      if ((b == 0 && i >= 10) || (b == 1 && i < 200) || b == 2) {
        y = (float)(0.5 * 1.0 * 1.0 * (1 - press / 2) * sin(phase));
        phase += 2 * M_PI * 440 * pow(2, (69 + tune - 69) / 12.0) / RATE;
      }
      ok &= io[b][i * 2] == y;
    }
  }
  DAW_TEST_ASSERT(ok, "the channels' way: a note's bend and aftertouch on "
                      "its own channel, to the bit; a plain note on 1");
  drop(sine_t, st);
}

/* m8a: what else a plugin's given -- a SysEx (inside F0 .. F7) at its
 * offset, a poly pressure at its, a program change as its program
 * parameter's (the plugin's own, VST3's kIsProgramChange) */
static void test_sine_midi(void) {
  if (!sine_t) {
    return;
  }
  const DAW_BRIDGE_PLUGIN *pl = sine_t->plugin;
  DAW_TEST_ASSERT(pl->program == 5, "its program parameter found (%d)",
                  pl->program);
  void *st = inst(sine_t, &offline, NULL, 1);
  static float io[2][FRAMES * 2];
  static const uint8_t SX[] = {0xf0, 0x7d, 0x01, 0x40, 0xf7};
  const DAW_NOTE_AT on = {0, {1, 69, 1.0f, 1}};
  const DAW_CTL_AT c1[] = {
      {50, {.kind = DAW_EV_SYSEX, .len = sizeof SX, .data = SX}},
      {150,
       {.kind = DAW_EV_POLY_PRESSURE, .number = 69, .id = 1, .value = 1.0f}}};
  const DAW_CTL_AT c2[] = {
      {0, {.kind = DAW_EV_PROGRAM, .number = 1, .id = DAW_EV_NO_BANK}}};
  DAW_PROCESS p = {.io = io[0],
                   .frames = FRAMES,
                   .notes = &on,
                   .n_notes = 1,
                   .transport = &tr,
                   .ctls = c1,
                   .n_ctls = 2};
  sine_t->process(st, &p);
  p = (DAW_PROCESS){
      .io = io[1], .frames = FRAMES, .transport = &tr, .ctls = c2, .n_ctls = 1};
  sine_t->process(st, &p);
  int ok = 1;
  double phase = 0;
  for (int b = 0; b < 2; b++) {
    for (uint32_t i = 0; i < FRAMES; i++) {
      const double level = b || i >= 50 ? 0x40 / 127.0 : 0.5;
      const double press = b || i >= 150 ? 1.0 : 0.0;
      const float y =
          (float)(level * 1.0 * 1.0 * (1 - press / 2) / (1 + b) * sin(phase));
      phase += 2 * M_PI * 440 * pow(2, (69 - 69) / 12.0) / RATE;
      ok &= io[b][i * 2] == y;
    }
  }
  DAW_TEST_ASSERT(ok, "a SysEx and a poly pressure at their offsets, a "
                      "program change its parameter: to the bit");
  drop(sine_t, st);
}

/* gain plugin on a track after a voice, at x1: the track as without it;
 * at x0.5: half (a power of two: exact through the mixer) */
#define RFRAMES 4096

static void render(DAW_PROJECT *p, float *out) {
  DAW_RENDER r;
  char err[256];
  memset(out, 0, RFRAMES * 2 * sizeof(float));
  if (!daw_render_open_host(&r, p, 0, &offline, err, sizeof err)) {
    printf("  render: %s\n", err);
    return;
  }
  daw_render_next(&r, out, RFRAMES);
  daw_render_close(&r);
}

static DAW_PROJECT *song(int plugin, float gain) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 4 * DAW_PPQN;
  DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *v = daw_chain_add(&t->chain, "utrk.voice");
  daw_device_set(v, "wave", 2.0f);
  if (plugin) {
    DAW_DEVICE *g = daw_chain_add(&t->chain, "vst3." GAIN_CID);
    if (g) {
      g->params[0] = gain;
    }
  }
  DAW_CLIP *c = daw_clip_add(t, 0, p->length);
  daw_clip_note(c, 0, 2 * DAW_PPQN, 57, 1.0f);
  return p;
}

static void test_render(void) {
  if (!gain_t || !daw_device_type(gain_t->id)) {
    return;
  }
  static float a[RFRAMES * 2], b[RFRAMES * 2], c[RFRAMES * 2], d[RFRAMES * 2];
  DAW_PROJECT *p = song(0, 0);
  render(p, a);
  daw_project_free(p);
  p = song(1, 0.5f);
  render(p, b);
  render(p, d); /* again: the same bits */
  daw_project_free(p);
  p = song(1, 0.25f);
  render(p, c);
  daw_project_free(p);
  int loud = 0, half = 1;
  for (size_t i = 0; i < RFRAMES * 2; i++) {
    loud |= a[i] != 0;
    half &= c[i] == a[i] * 0.5f;
  }
  DAW_TEST_ASSERT(loud && memcmp(a, b, sizeof a) == 0,
                  "in a plan's render, at x1: the track as without it");
  DAW_TEST_ASSERT(memcmp(b, d, sizeof b) == 0, "rendered again: the same bits");
  DAW_TEST_ASSERT(half, "at x0.5: half of it, exactly");

  /* the sine as a track's instrument, through the plan's notes */
  p = daw_project_new(RATE);
  p->length = 4 * DAW_PPQN;
  DAW_TRACK *t = daw_track_add(p, "s", DAW_TRACK_MIDI, -1);
  daw_chain_add(&t->chain, "vst3." SINE_CID);
  DAW_CLIP *cl = daw_clip_add(t, 0, p->length);
  daw_clip_note(cl, DAW_PPQN / 8, DAW_PPQN / 8, 69, 1.0f);
  render(p, a);
  daw_project_free(p);
  /* 120 BPM at 48 kHz: an eighth of a beat is 3000 frames */
  int before = 1, during = 0, after = 1;
  for (size_t i = 0; i < RFRAMES; i++) {
    float x = a[i * 2];
    if (i < 3000) {
      before &= x == 0;
    } else if (i < 4000) {
      during |= x != 0;
    }
  }
  (void)after;
  DAW_TEST_ASSERT(before && during,
                  "an instrument in a track: silent until its note, then "
                  "sounding");
}

/* m8b: a note effect's notes passed on -- its own and a fifth above,
 * at their offsets; through a plan, what follows it plays them */
static void test_fifth(void) {
  if (!fifth_t || !sine_t) {
    return;
  }
  void *st = inst(fifth_t, &offline, NULL, 1);
  const DAW_NOTE_AT in[] = {{10, {1, 60, 1.0f, 4}}, {100, {0, 60, 0.0f, 4}}};
  DAW_NOTE_AT got[16];
  DAW_NOTES out = {got, 0, 16};
  DAW_PROCESS p = {.frames = FRAMES,
                   .notes = in,
                   .n_notes = 2,
                   .transport = &tr,
                   .notes_out = &out};
  fifth_t->process(st, &p);
  DAW_TEST_ASSERT(out.n == 4 && got[0].offset == 10 && got[0].ev.on == 1 &&
                      got[0].ev.pitch == 60 && got[1].ev.pitch == 67 &&
                      got[1].offset == 10 && got[2].offset == 100 &&
                      !got[2].ev.on && got[3].ev.pitch == 67 && !got[3].ev.id,
                  "its notes passed on: 60 and 67 at 10, both off at 100 "
                  "(%u)",
                  out.n);
  drop(fifth_t, st);
  /* a song: the fifth ahead of the sine (one voice: the last on, 67) is
   * the sine playing 67 */
  static float a[RFRAMES * 2], b[RFRAMES * 2], c[RFRAMES * 2];
  float *outs[3] = {a, b, c};
  for (int k = 0; k < 3; k++) {
    DAW_PROJECT *s = daw_project_new(RATE);
    s->length = 4 * DAW_PPQN;
    DAW_TRACK *t = daw_track_add(s, "t", DAW_TRACK_MIDI, -1);
    if (k == 0) {
      daw_chain_add(&t->chain, "vst3." FIFTH_CID);
    }
    daw_chain_add(&t->chain, "vst3." SINE_CID);
    DAW_CLIP *cl = daw_clip_add(t, 0, s->length);
    daw_clip_note(cl, 0, DAW_PPQN, k == 1 ? 67 : 60, 1.0f);
    render(s, outs[k]);
    daw_project_free(s);
  }
  int same = 1, differs = 0, heard = 0;
  for (uint32_t i = 0; i < RFRAMES * 2; i++) {
    same &= a[i] == b[i];
    differs |= a[i] != c[i];
    heard |= a[i] != 0;
  }
  DAW_TEST_ASSERT(heard && same && differs,
                  "the fifth ahead of the sine: what follows it plays its "
                  "notes (the sine's 67, to the bit)");
}

/* p4 (notes/daw-threads.md): the plugins' round trips
 * overlapped -- a task reaching a plugin parks while its helper works, its
 * thread taking other tasks meanwhile, on one thread as on a pool. Six
 * tracks of a voice and two gains, x0.5 then x2 (exact: the track as
 * without them; a task parked twice in a row), rendered without a pool
 * and on 2, 4 and 8 threads: the same bits; nothing allocated or locked
 * on any thread; four sines each stalled 50 ms in the same block, on one
 * thread: the stalls overlapped */
#define OTRACKS 6

static DAW_PROJECT *gains_song(int plugins) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 4 * DAW_PPQN;
  for (int k = 0; k < OTRACKS; k++) {
    DAW_TRACK *t = daw_track_add(p, "t", DAW_TRACK_MIDI, -1);
    DAW_DEVICE *v = daw_chain_add(&t->chain, "utrk.voice");
    daw_device_set(v, "wave", (float)(k % 3));
    for (int g = 0; plugins && g < 2; g++) {
      DAW_DEVICE *d = daw_chain_add(&t->chain, "vst3." GAIN_CID);
      if (d) {
        d->params[0] = g ? 1.0f : 0.25f;
      }
    }
    DAW_CLIP *c = daw_clip_add(t, 0, p->length);
    daw_clip_note(c, 0, 2 * DAW_PPQN, 45 + 7 * k, 1.0f);
  }
  return p;
}

static void render_on(DAW_PROJECT *p, DAW_POOL *pool, float *out) {
  DAW_HOST h = offline;
  h.pool = pool;
  DAW_RENDER r;
  char err[256];
  memset(out, 0, RFRAMES * 2 * sizeof(float));
  if (!daw_render_open_host(&r, p, 0, &h, err, sizeof err)) {
    printf("  render: %s\n", err);
    return;
  }
  for (size_t done = 0; done < RFRAMES;) {
    atomic_store(&daw_rt_guard_all, 1);
    const size_t n = daw_render_next(&r, out + done * 2, 256);
    atomic_store(&daw_rt_guard_all, 0);
    if (!n) {
      break;
    }
    done += n;
  }
  daw_render_close(&r);
}

static void test_overlap(void) {
  if (!gain_t || !sine_t || !daw_device_type(gain_t->id)) {
    return;
  }
  static float want[RFRAMES * 2], got[RFRAMES * 2];
  DAW_PROJECT *p = gains_song(0);
  render_on(p, NULL, want);
  daw_project_free(p);
  p = gains_song(1);
  atomic_store(&daw_rt_violations, 0);
  render_on(p, NULL, got);
  int loud = 0;
  for (size_t i = 0; i < RFRAMES * 2; i++) {
    loud |= want[i] != 0;
  }
  DAW_TEST_ASSERT(loud && memcmp(want, got, sizeof want) == 0,
                  "%d plugins on one thread, overlapped: the tracks as "
                  "without them",
                  OTRACKS * 2);
  int same = 1;
  for (unsigned n = 2; n <= 8; n *= 2) {
    DAW_POOL *pool = daw_pool_new(n);
    for (int rep = 0; pool && rep < 3; rep++) {
      render_on(p, pool, got);
      same &= memcmp(want, got, sizeof want) == 0;
    }
    same &= pool != NULL;
    daw_pool_free(pool);
  }
  daw_project_free(p);
  DAW_TEST_ASSERT(same, "on 2, 4 and 8 threads, three renders each: the "
                        "same bits");
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == 0,
                  "nothing allocated or locked on any thread (%d)",
                  atomic_load(&daw_rt_violations));

  p = daw_project_new(RATE);
  p->length = 4 * DAW_PPQN;
  uint32_t ids[4];
  for (int k = 0; k < 4; k++) {
    DAW_TRACK *t = daw_track_add(p, "s", DAW_TRACK_MIDI, -1);
    DAW_DEVICE *d = daw_chain_add(&t->chain, "vst3." SINE_CID);
    ids[k] = d ? d->id : 0;
  }
  DAW_RENDER r;
  char err[256];
  double ms = -1;
  if (daw_render_open_host(&r, p, 0, &offline, err, sizeof err)) {
    for (int k = 0; k < 4; k++) { /* Stall: the next block 50 ms late */
      daw_plan_param(r.plan, ids[k], 1, 1.0f);
    }
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    daw_render_next(&r, got, 256);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
    daw_render_close(&r);
  }
  daw_project_free(p);
  DAW_TEST_ASSERT(ms >= 50 && ms < 150,
                  "four plugins stalled 50 ms in a block, on one thread: "
                  "%.0f ms, not 200",
                  ms);
}

static void test_failures(void) {
  if (!gain_t) {
    return;
  }
  float io[FRAMES * 2], in[FRAMES * 2];
  ramp(in, FRAMES);

  /* a crash: aborted inside process() -- the effect passes its input */
  void *st = inst(gain_t, &live, NULL, 1);
  DAW_BRIDGE *b = daw_bridge_of(st);
  DAW_PARAM_AT crash = {10, 2, 1.0f};
  memcpy(io, in, sizeof io);
  run(gain_t, st, io, FRAMES, &crash, 1, NULL, 0);
  int passed = memcmp(io, in, sizeof io) == 0, blocks = 1;
  /* live, the block it crashed in may go late before the process is
   * gone: a block every 5 ms until it's found dead */
  while (b && !b->dead && blocks < 100) {
    usleep(5000);
    memcpy(io, in, sizeof io);
    run(gain_t, st, io, FRAMES, NULL, 0, NULL, 0);
    passed &= memcmp(io, in, sizeof io) == 0;
    blocks++;
  }
  DAW_TEST_ASSERT(b && b->dead && passed,
                  "a plugin crashing: the device dead within %d blocks, its "
                  "input passed meanwhile",
                  blocks);
  memcpy(io, in, sizeof io);
  daw_rt_guarded = 1;
  run(gain_t, st, io, FRAMES, NULL, 0, NULL, 0);
  daw_rt_guarded = 0;
  DAW_TEST_ASSERT(memcmp(io, in, sizeof io) == 0,
                  "and after: passed again, not waited for");
  drop(gain_t, st);

  /* a hang live: the block goes without it, so does the next */
  st = inst(gain_t, &live, NULL, 1);
  b = daw_bridge_of(st);
  DAW_PARAM_AT hang = {0, 3, 1.0f};
  memcpy(io, in, sizeof io);
  struct timespec t0, t1;
  clock_gettime(CLOCK_MONOTONIC, &t0);
  run(gain_t, st, io, FRAMES, &hang, 1, NULL, 0);
  clock_gettime(CLOCK_MONOTONIC, &t1);
  double ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
  DAW_TEST_ASSERT(b && b->late == 1 && !b->dead &&
                      memcmp(io, in, sizeof io) == 0 && ms < 50,
                  "a plugin hanging live: late within the block's time "
                  "(%.1f ms; 256 frames are 5.3), its input passed",
                  ms);
  clock_gettime(CLOCK_MONOTONIC, &t0);
  run(gain_t, st, io, FRAMES, NULL, 0, NULL, 0);
  clock_gettime(CLOCK_MONOTONIC, &t1);
  ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
  DAW_TEST_ASSERT(b && b->late == 2 && ms < 1,
                  "the next block: late at once, not waited for (%.2f ms)", ms);
  clock_gettime(CLOCK_MONOTONIC, &t0);
  drop(gain_t, st);
  clock_gettime(CLOCK_MONOTONIC, &t1);
  ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
  DAW_TEST_ASSERT(ms < 1000, "a hung helper let go: killed (%.0f ms)", ms);

  /* killed from outside, offline: found gone, not waited for 30 s */
  st = inst(gain_t, &offline, NULL, 1);
  b = daw_bridge_of(st);
  if (b) {
    daw_test_kill(daw_vst3_bridge_pid(b));
    usleep(20000);
  }
  memcpy(io, in, sizeof io);
  run(gain_t, st, io, FRAMES, NULL, 0, NULL, 0);
  DAW_TEST_ASSERT(b && b->dead && memcmp(io, in, sizeof io) == 0,
                  "its helper killed: dead at the next block");
  drop(gain_t, st);

  /* won't load: the class isn't there, the module crashes at it */
  DAW_BRIDGE_PLUGIN bad = *(const DAW_BRIDGE_PLUGIN *)gain_t->plugin;
  DAW_DEVICE_TYPE t = *gain_t;
  t.plugin = &bad;
  bad.cid = "00000000000000000000000000000000";
  st = inst(&t, &offline, NULL, 1);
  DAW_TEST_ASSERT(!daw_bridge_of(st) && offline_host.error[0],
                  "no such class: no instance (%s)", offline_host.error);
  memcpy(io, in, sizeof io);
  run(&t, st, io, FRAMES, NULL, 0, NULL, 0);
  DAW_TEST_ASSERT(memcmp(io, in, sizeof io) == 0, "the effect passes");
  drop(&t, st);
  bad = *(const DAW_BRIDGE_PLUGIN *)gain_t->plugin;
  bad.bundle = VST3_TEST "/ctui-daw-crash.vst3";
  st = inst(&t, &offline, NULL, 1);
  DAW_TEST_ASSERT(!daw_bridge_of(st) && strstr(offline_host.error, "ended"),
                  "a plugin crashing as it loads: none (%s)",
                  offline_host.error);
  drop(&t, st);
  t = *sine_t;
  bad = *(const DAW_BRIDGE_PLUGIN *)sine_t->plugin;
  bad.cid = "00000000000000000000000000000000";
  t.plugin = &bad;
  st = inst(&t, &offline, NULL, 1);
  memset(io, 0x7f, sizeof io);
  run(&t, st, io, FRAMES, NULL, 0, NULL, 0);
  int quiet = 1;
  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    quiet &= io[i] == 0;
  }
  DAW_TEST_ASSERT(quiet, "an instrument that didn't load: silent");
  drop(&t, st);
}

static void test_realtime(void) {
  if (!sine_t) {
    return;
  }
  void *st = inst(sine_t, &live, NULL, 1);
  float io[FRAMES * 2];
  DAW_NOTE_AT on = {0, {1, 64, 0.5f, 0}};
  DAW_PARAM_AT lv = {5, 0, 0.75f};
  run(sine_t, st, io, FRAMES, NULL, 0, NULL, 0); /* the parameters go */
  atomic_store(&daw_rt_violations, 0);
  daw_rt_guarded = 1;
  for (int i = 0; i < 50; i++) {
    run(sine_t, st, io, FRAMES, &lv, 1, i == 0 ? &on : NULL, i == 0);
  }
  daw_rt_guarded = 0;
  DAW_BRIDGE *b = daw_bridge_of(st);
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == 0 && b && b->late == 0,
                  "fifty blocks on the realtime side: no allocation, no "
                  "lock, none late");
  drop(sine_t, st);
}

/* the controller told what the DAW sent the processor: its values (what
 * get_params reads, what an editor shows) follow */
static void test_controller(void) {
  if (!gain_t) {
    return;
  }
  void *st = inst(gain_t, &offline, NULL, 1);
  DAW_BRIDGE *b = daw_bridge_of(st);
  static float io[FRAMES * 2];
  DAW_PARAM_AT pa = {0, 0, 0.8f};
  run(gain_t, st, io, FRAMES, &pa, 1, NULL, 0);
  float plain[5] = {0};
  DAW_TEST_ASSERT(b && daw_vst3_bridge_get_params(b, gain_t, plain) &&
                      fabsf(plain[0] - 0.8f) < 1e-6f,
                  "a change the DAW sent: the controller has it (%g)",
                  plain[0]);
  drop(gain_t, st);
}

#ifndef _WIN32 /* a Windows plugin has its messages: no run loop */
/* the run loop on the host's context (setHostContext's IRunLoop, what
 * Serum 2 runs everything on): served by the helper, no editor open --
 * the sine's timer ticks, its Ticks says so */
static void test_run_loop(void) {
  if (!sine_t) {
    return;
  }
  void *st = inst(sine_t, &offline, NULL, 1);
  DAW_BRIDGE *b = daw_bridge_of(st);
  float plain[6] = {0};
  int ok = 0;
  for (int i = 0; b && !ok && i < 200; i++) {
    ok = daw_vst3_bridge_get_params(b, sine_t, plain) && plain[3] == 1.0f;
    if (!ok) {
      nanosleep(&(struct timespec){0, 5000000}, NULL);
    }
  }
  DAW_TEST_ASSERT(ok && !daw_vst3_bridge_editor_shown(b),
                  "the host context's run loop: the plugin's timer ticked, "
                  "no editor open (Ticks %g)",
                  plain[3]);
  drop(sine_t, st);
}
#endif

/* d9c: the plugin's latency changed (restartComponent's kLatencyChanged,
 * asked from its process()): the helper restarts its processing, the
 * device's figure follows, and it plays on */
static int latency_is(void *st, uint32_t want) {
  for (int i = 0; i < 200; i++) {
    if (daw_bridge_latency(st) == want) {
      return 1;
    }
    nanosleep(&(struct timespec){0, 5000000}, NULL);
  }
  return 0;
}

static void test_latency_restart(void) {
  if (!sine_t) {
    return;
  }
  void *st = inst(sine_t, &live, NULL, 1);
  DAW_BRIDGE *b = daw_bridge_of(st);
  float io[FRAMES * 2];
  DAW_PARAM_AT late = {0, 4, 1.0f};
  DAW_NOTE_AT on = {0, {1, 69, 1.0f, 0}};
  const int zero = b && daw_bridge_latency(st) == 0;
  run(sine_t, st, io, FRAMES, &late, 1, NULL, 0);
  const int moved = latency_is(st, 64);
  run(sine_t, st, io, FRAMES, NULL, 0, &on, 1);
  run(sine_t, st, io, FRAMES, NULL, 0, NULL, 0);
  int heard = 0;
  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    heard |= io[i] != 0;
  }
  late.value = 0.0f;
  run(sine_t, st, io, FRAMES, &late, 1, NULL, 0);
  DAW_TEST_ASSERT(zero && moved && heard && latency_is(st, 0) && !b->dead,
                  "Late on: the restart done, 64 frames said, a note "
                  "heard after it; off: 0 again");
  drop(sine_t, st);
}

/* a latency said only once it has run with its values (LSP's): a render's
 * plan asks once, so the first question has to find it, no block played */
static void test_latency_offline(void) {
  if (!sine_t) {
    return;
  }
  void *st = inst(sine_t, &offline, NULL, 1);
  const int zero_first = daw_bridge_of(st) != NULL;
  sine_t->set_param(st, 4, 1.0f);
  const uint32_t l = zero_first ? sine_t->latency(st) : 0;
  DAW_TEST_ASSERT(l == 64, "offline, the first question finds it (%u)", l);
  drop(sine_t, st);
}

/* a latency its state moves (Multipass, Snap Heap: said at once, no
 * restart asked for; Ozone's ask): the figure there once the load's
 * done, for a render's plan to align to -- it was the one read at
 * activation, or (a restart's) came later from the helper's edits */
static void test_latency_state(void) {
  if (!sine_t) {
    return;
  }
  uint8_t blob[24];
  const uint32_t cl = 16, tl = 0;
  const double v[2] = {1.0, 1.0};
  memcpy(blob, &cl, 4);
  memcpy(blob + 4, v, 16);
  memcpy(blob + 20, &tl, 4);
  DAW_BRIDGE_DATA d = {blob, sizeof blob, 0};
  void *st = inst(sine_t, &offline, &d, 0);
  uint32_t l = daw_bridge_of(st) ? daw_bridge_latency(st) : 0;
  DAW_TEST_ASSERT(l == 64, "a state's latency there once loaded (%u)", l);
  drop(sine_t, st);
  /* asked for from its run loop's next tick (10 ms), as Serum 2 does
   * (under wine a timer's message, as Kilohearts' sample loads): offline,
   * the load waits for it */
  const double later[2] = {1.0, 2.0};
  memcpy(blob + 4, later, 16);
  st = inst(sine_t, &offline, &d, 0);
  l = daw_bridge_of(st) ? daw_bridge_latency(st) : 0;
  DAW_TEST_ASSERT(l == 64, "one said from its run loop: there too (%u)", l);
  drop(sine_t, st);
}

#ifndef _WIN32
/* the editor where there's no display: refused, said why */
static void test_no_display(void) {
  if (!gain_t || getenv("DAW_TEST_X")) {
    return;
  }
  char *was = getenv("DISPLAY") ? strdup(getenv("DISPLAY")) : NULL;
  setenv("DISPLAY", ":9876", 1); /* never the desktop's */
  void *st = inst(gain_t, &offline, NULL, 1);
  DAW_BRIDGE *b = daw_bridge_of(st);
  char err[256];
  DAW_TEST_ASSERT(b &&
                      !daw_vst3_bridge_editor(b, 1, "t", NULL, NULL, NULL, err,
                                              sizeof err) &&
                      strstr(err, "no X display") &&
                      !daw_vst3_bridge_editor_shown(b),
                  "no display: refused (%s)", err);
  drop(gain_t, st);
  if (was) {
    setenv("DISPLAY", was, 1);
    free(was);
  } else {
    unsetenv("DISPLAY");
  }
}

static xcb_atom_t atom(xcb_connection_t *x, const char *name) {
  xcb_intern_atom_reply_t *r = xcb_intern_atom_reply(
      x, xcb_intern_atom(x, 0, (uint16_t)strlen(name), name), NULL);
  xcb_atom_t a = r ? r->atom : XCB_ATOM_NONE;
  free(r);
  return a;
}
#endif

/* the events until one of kind came, 3 s at most */
static int wait_event(DAW_BRIDGE *b, uint32_t kind) {
  for (int i = 0; i < 300; i++) {
    DAW_VST3_EVENT ev[16];
    int n = daw_vst3_bridge_events(b, ev, 16);
    for (int k = 0; k < n; k++) {
      if (ev[k].kind == kind) {
        return 1;
      }
    }
    nanosleep(&(struct timespec){0, 10000000}, NULL);
  }
  return 0;
}

#ifdef _WIN32
/* the window's inside w x h within 1.5 s */
static int window_is(HWND win, int w, int h, RECT *r) {
  for (int i = 0; i < 150; i++) {
    if (GetClientRect(win, r) && r->right == w && r->bottom == h) {
      return 1;
    }
    usleep(10000);
  }
  return 0;
}

static void test_editor(void) {
  if (!gain_t || !getenv("DAW_TEST_X")) {
    return;
  }
  void *st = inst(gain_t, &offline, NULL, 1);
  DAW_BRIDGE *b = daw_bridge_of(st);
  char err[256];
  int w = 0, h = 0;
  uint32_t id = 0;
  DAW_TEST_ASSERT(b &&
                      daw_vst3_bridge_editor(b, 1, "Gain - Test", &w, &h, &id,
                                             err, sizeof err) &&
                      daw_vst3_bridge_editor_shown(b),
                  "its editor shown (%s)", err);
  HWND win = (HWND)(uintptr_t)id;
  char cls[64] = "", title[64] = "";
  GetClassNameA(win, cls, sizeof cls);
  GetWindowTextA(win, title, sizeof title);
  DAW_TEST_ASSERT(w == 320 && h == 200 && IsWindowVisible(win) &&
                      !strcmp(cls, "ctui-daw-vst3") && GetWindow(win, GW_CHILD),
                  "its size the plugin's resize (%d x %d), the plugin's "
                  "window in it (%s)",
                  w, h, cls);
  /* its timer's fifth tick a gesture, the tenth a resize, the fifteenth
   * a preset of its own */
  int begun = 0, ended = 0, restart = 0;
  double last = -1;
  for (int i = 0; b && i < 200 && !restart; i++) {
    DAW_VST3_EVENT ev[16];
    const int n = daw_vst3_bridge_events(b, ev, 16);
    for (int k = 0; k < n; k++) {
      begun += ev[k].kind == DAW_VST3_EV_BEGIN && ev[k].id == 0;
      ended += ev[k].kind == DAW_VST3_EV_END && begun;
      last = ev[k].kind == DAW_VST3_EV_PERFORM && ev[k].id == 0 ? ev[k].value
                                                                : last;
      restart |= ev[k].kind == DAW_VST3_EV_RESTART && (ev[k].id & 4);
    }
    usleep(10000);
  }
  DAW_TEST_ASSERT(begun == 1 && ended == 1 && fabs(last - 0.35) < 1e-9 &&
                      restart,
                  "an edit in its editor told: begun, 0.35, ended (%d %d %g), "
                  "then a preset",
                  begun, ended, last);
  RECT r = {0, 0, 0, 0};
  DAW_TEST_ASSERT(window_is(win, 360, 240, &r),
                  "resized by the plugin once shown: the window follows "
                  "(%ld x %ld)",
                  r.right, r.bottom);
  /* the plugin in a message loop of its own (a dialog's): requests are
   * answered from inside it, none lost */
  const HWND view = GetWindow(win, GW_CHILD);
  PostMessageW(view, WM_APP + 7, 0, 0);
  char in[8] = "";
  for (int i = 0; i < 200 && strcmp(in, "in"); i++) {
    usleep(5000);
    GetWindowTextA(view, in, sizeof in);
    if (!in[0]) { /* another process's control: asked, not looked up */
      SendMessageTimeoutA(view, WM_GETTEXT, sizeof in, (LPARAM)in, SMTO_NORMAL,
                          100, NULL);
    }
  }
  float plain[5];
  const int answered = b && daw_vst3_bridge_get_params(b, gain_t, plain);
  DAW_TEST_ASSERT(!strcmp(in, "in") && answered,
                  "the plugin in a loop of its own (\"%s\"): a request "
                  "answered from in it (%d)",
                  in, answered);
  PostMessageW(view, WM_APP + 8, 0, 0);
  PostMessageW(win, WM_CLOSE, 0, 0);
  DAW_TEST_ASSERT(b && wait_event(b, DAW_VST3_EV_CLOSED) &&
                      !daw_vst3_bridge_editor_shown(b) && !IsWindow(win),
                  "closed by its close button: the DAW told");
  DAW_TEST_ASSERT(b &&
                      daw_vst3_bridge_editor(b, 1, "again", NULL, NULL, NULL,
                                             err, sizeof err) &&
                      daw_vst3_bridge_editor(b, 0, NULL, NULL, NULL, NULL, err,
                                             sizeof err) &&
                      !daw_vst3_bridge_editor_shown(b),
                  "shown again, closed by the DAW");
  drop(gain_t, st);
  st = inst(sine_t, &offline, NULL, 1);
  b = daw_bridge_of(st);
  DAW_TEST_ASSERT(b &&
                      !daw_vst3_bridge_editor(b, 1, "s", NULL, NULL, NULL, err,
                                              sizeof err) &&
                      strstr(err, "no editor"),
                  "a plugin without an editor: said so (%s)", err);
  drop(sine_t, st);
}
#else
static void test_editor(void) {
  if (!gain_t || !getenv("DAW_TEST_X")) {
    return;
  }
  void *st = inst(gain_t, &offline, NULL, 1);
  DAW_BRIDGE *b = daw_bridge_of(st);
  char err[256];
  int w = 0, h = 0;
  uint32_t win = 0;
  DAW_TEST_ASSERT(b &&
                      daw_vst3_bridge_editor(b, 1, "Gain - Test", &w, &h, &win,
                                             err, sizeof err) &&
                      daw_vst3_bridge_editor_shown(b),
                  "its editor shown (%s)", err);
  DAW_TEST_ASSERT(w == 320 && h == 200 && win,
                  "its size the plugin's resize (%d x %d)", w, h);
  xcb_connection_t *x = xcb_connect(NULL, NULL);
  /* a mapped window's resize goes through the window manager: a moment */
  xcb_get_geometry_reply_t *g = NULL;
  for (int i = 0; win && i < 100; i++) {
    free(g);
    g = xcb_get_geometry_reply(x, xcb_get_geometry(x, win), NULL);
    if (g && g->width == 320 && g->height == 200) {
      break;
    }
    nanosleep(&(struct timespec){0, 10000000}, NULL);
  }
  xcb_get_property_reply_t *cls =
      win ? xcb_get_property_reply(x,
                                   xcb_get_property(x, 0, win,
                                                    XCB_ATOM_WM_CLASS,
                                                    XCB_ATOM_STRING, 0, 64),
                                   NULL)
          : NULL;
  DAW_TEST_ASSERT(g && g->width == 320 && g->height == 200 && cls &&
                      xcb_get_property_value_length(cls) > 13 &&
                      !memcmp(xcb_get_property_value(cls), "ctui-daw-vst3", 13),
                  "the window on the display: 320 x 200, ctui-daw-vst3's "
                  "(%d x %d, class %d)",
                  g ? g->width : -1, g ? g->height : -1,
                  cls ? xcb_get_property_value_length(cls) : -1);
  free(cls);
  /* its timer's fifth tick: a gesture on its Gain, told as one (the
   * steps coalesced into the latest); the fifteenth a preset of its own */
  int begun = 0, ended = 0, restart = 0;
  double last = -1;
  for (int i = 0; i < 100 && !restart; i++) {
    DAW_VST3_EVENT ev[16];
    int n = daw_vst3_bridge_events(b, ev, 16);
    for (int k = 0; k < n; k++) {
      begun += ev[k].kind == DAW_VST3_EV_BEGIN && ev[k].id == 0;
      ended += ev[k].kind == DAW_VST3_EV_END && begun;
      last = ev[k].kind == DAW_VST3_EV_PERFORM && ev[k].id == 0 ? ev[k].value
                                                                : last;
      restart |= ev[k].kind == DAW_VST3_EV_RESTART && (ev[k].id & 4);
    }
    nanosleep(&(struct timespec){0, 10000000}, NULL);
  }
  DAW_TEST_ASSERT(begun == 1 && ended == 1 && fabs(last - 0.35) < 1e-9,
                  "an edit in its editor told: begun, 0.35, ended (%d %d %g)",
                  begun, ended, last);
  DAW_TEST_ASSERT(restart, "a preset it loaded told: its values changed");
  /* its timer's tenth tick resizes it, shown: the window follows (not
   * under sway, which keeps a shown window's size: x-private.sh) */
  const int follows =
      strcmp(getenv("DAW_TEST_X_WM") ? getenv("DAW_TEST_X_WM") : "", "sway") !=
      0;
  for (int i = 0; follows && win && i < 150; i++) {
    free(g);
    g = xcb_get_geometry_reply(x, xcb_get_geometry(x, win), NULL);
    if (g && g->width == 360 && g->height == 240) {
      break;
    }
    nanosleep(&(struct timespec){0, 10000000}, NULL);
  }
  DAW_TEST_ASSERT(!follows || (g && g->width == 360 && g->height == 240),
                  "resized by the plugin once shown: the window follows "
                  "(%d x %d)",
                  g ? g->width : -1, g ? g->height : -1);
  free(g);
  g = NULL;
  float plain[5];
  DAW_TEST_ASSERT(daw_vst3_bridge_get_params(b, gain_t, plain),
                  "requests answered while it's shown");

  /* the window's close button */
  xcb_client_message_event_t m = {0};
  m.response_type = XCB_CLIENT_MESSAGE;
  m.format = 32;
  m.window = win;
  m.type = atom(x, "WM_PROTOCOLS");
  m.data.data32[0] = atom(x, "WM_DELETE_WINDOW");
  xcb_send_event(x, 0, win, XCB_EVENT_MASK_NO_EVENT, (const char *)&m);
  xcb_flush(x);
  DAW_TEST_ASSERT(wait_event(b, DAW_VST3_EV_CLOSED) &&
                      !daw_vst3_bridge_editor_shown(b),
                  "closed by its close button: the DAW told");
  /* destroyed from outside: told as closed, and it opens again */
  DAW_TEST_ASSERT(
      daw_vst3_bridge_editor(b, 1, "gone", NULL, NULL, &win, err, sizeof err),
      "shown (%s)", err);
  xcb_destroy_window(x, win);
  xcb_flush(x);
  DAW_TEST_ASSERT(wait_event(b, DAW_VST3_EV_CLOSED) &&
                      !daw_vst3_bridge_editor_shown(b),
                  "a window destroyed from outside: the DAW told");
  DAW_TEST_ASSERT(daw_vst3_bridge_editor(b, 1, "again", NULL, NULL, &win, err,
                                         sizeof err) &&
                      daw_vst3_bridge_editor(b, 0, NULL, NULL, NULL, NULL, err,
                                             sizeof err) &&
                      !daw_vst3_bridge_editor_shown(b),
                  "shown again, closed by the DAW");
  xcb_disconnect(x);
  drop(gain_t, st);

  /* the sine has none */
  st = inst(sine_t, &offline, NULL, 1);
  b = daw_bridge_of(st);
  DAW_TEST_ASSERT(b &&
                      !daw_vst3_bridge_editor(b, 1, "s", NULL, NULL, NULL, err,
                                              sizeof err) &&
                      strstr(err, "no editor"),
                  "a plugin without an editor: said so (%s)", err);
  drop(sine_t, st);
}

#endif

/* the block scribbled on: a plugin's stray write reaches it, it's mapped in the
 * plugin's process. No helper here: the answer's the wake's */
static void scribble_wake(DAW_BRIDGE *b) {
  atomic_store(&b->shm->done, atomic_load(&b->shm->request));
}
static int scribble_wait(DAW_BRIDGE *b, uint32_t seq) {
  (void)b, (void)seq;
  return 1;
}
static int scribble_gone(DAW_BRIDGE *b) {
  (void)b;
  return 0;
}
static const DAW_BRIDGE_OPS SCRIBBLE_OPS = {scribble_wake, scribble_wait,
                                            scribble_gone};
static DAW_BRIDGE *scribble_b;
static DAW_BRIDGE *scribble_open(void *user, const DAW_SETUP *s,
                                 const void *data) {
  (void)user, (void)s, (void)data;
  return scribble_b;
}

static void test_scribbled(void) {
  const size_t size = daw_bridge_shm_size(FRAMES);
  DAW_BRIDGE_SHM *shm = daw_os_aligned_alloc(64, size);
  memset(shm, 0, size);
  shm->max_block = FRAMES;
  shm->n_in = shm->n_out = 1;
  shm->in_ch[0] = shm->out_ch[0] = 2;
  DAW_BRIDGE b = {.shm = shm, .ops = &SCRIBBLE_OPS, .max_block = FRAMES};
  daw_bridge_take_buses(&b);
  atomic_store(&b.ready, 1);
  float *l = daw_bridge_out(shm, 0, 0), *r = daw_bridge_out(shm, 0, 1);
  for (int i = 0; i < FRAMES; i++) {
    l[i] = 0.25f;
    r[i] = -0.25f;
  }
  /* what a stray write leaves: garbage in everything of the layout */
  shm->n_in = shm->n_out = 0xFFFFFFFFu;
  shm->max_block = 0x7FFFFFFFu;
  shm->rate = 0;
  for (int k = 0; k < DAW_MAX_BUSES; k++) {
    shm->in_ch[k] = shm->out_ch[k] = 0xFFFFFFFFu;
  }
  scribble_b = &b;
  DAW_HOST host = {.bridge_open = scribble_open};
  DAW_BRIDGE_PLUGIN plugin = {.bundle = "x", .cid = "x"};
  DAW_DEVICE_TYPE type = {
      .id = "test.scribble", .role = DAW_ROLE_EFFECT, .plugin = &plugin};
  _Alignas(16) char st[1024];
  memset(st, 0, sizeof st);
  DAW_TEST_ASSERT(daw_bridge_size(NULL) <= sizeof st, "room for an instance");
  DAW_SETUP setup = {
      .rate = RATE, .max_block = FRAMES, .host = &host, .type = &type};
  daw_bridge_init(st, &setup, NULL);
  float io[FRAMES * 2];
  memset(io, 0, sizeof io);
  DAW_PROCESS p = {.io = io, .frames = FRAMES};
  daw_bridge_process(st, &p);
  DAW_TEST_ASSERT(io[0] == 0.25f && io[1] == -0.25f &&
                      io[FRAMES * 2 - 2] == 0.25f,
                  "a scribbled block: its layout not believed, the audio read "
                  "where the host put it");
  daw_os_aligned_free(shm);
}

int main(void) {
  test_scribbled();
  hosts();
  const char *wine = getenv("DAW_TEST_WINE");
  if (wine && *wine) {
    bundle = wine;
    test_types();
    test_gain();
    test_many_buses();
    test_behind();
    test_inflight();
    test_sine();
    test_sine_expr();
    test_sine_channels();
    test_sine_midi();
    test_fifth();
    test_render();
    test_overlap();
    test_realtime();
    test_controller();
    test_latency_restart();
    test_latency_offline();
    test_latency_state();
    daw_device_type_remove(gain_t);
    daw_device_type_remove(sine_t);
    daw_device_type_remove(fifth_t);
    daw_vst3_type_free(gain_t);
    daw_vst3_type_free(sine_t);
    daw_vst3_type_free(fifth_t);
    daw_vst3_plugins_free(&plugins);
    return daw_test_summary();
  }
  test_types();
  test_gain();
  test_many_buses();
  test_behind();
  test_inflight();
  test_sine();
  test_sine_expr();
  test_sine_channels();
  test_sine_midi();
  test_fifth();
  test_render();
  test_overlap();
  test_failures();
  test_realtime();
  test_controller();
#ifdef _WIN32
  test_latency_offline();
#else
  test_run_loop();
  test_no_display();
#endif
  test_latency_restart();
  test_latency_state();
  test_editor();
  if (gain_t) {
    daw_device_type_remove(gain_t);
  }
  if (sine_t) {
    daw_device_type_remove(sine_t);
  }
  if (fifth_t) {
    daw_device_type_remove(fifth_t);
  }
  daw_vst3_type_free(gain_t);
  daw_vst3_type_free(sine_t);
  daw_vst3_type_free(fifth_t);
  daw_vst3_plugins_free(&plugins);
  return daw_test_summary();
}
