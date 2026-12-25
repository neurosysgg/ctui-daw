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
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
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
  DAW_VST3_SCAN_OPTS opts = {VST3_HELPER, NULL, 5000, 0};
  daw_vst3_scan_bundles(&plugins, bundles, &opts, NULL);
  const DAW_VST3_BUNDLE *the_bundle = NULL;
  const DAW_VST3_CLASS *class_info =
      daw_vst3_class(&plugins, GAIN_CID, &the_bundle);
  const DAW_VST3_CLASS *other_class_info =
      daw_vst3_class(&plugins, SINE_CID, NULL);

  gain_t = class_info ? daw_vst3_type_new(the_bundle, class_info) : NULL;
  sine_t =
      other_class_info ? daw_vst3_type_new(the_bundle, other_class_info) : NULL;
  const DAW_VST3_CLASS *this_class_info =
      daw_vst3_class(&plugins, FIFTH_CID, NULL);

  fifth_t =
      this_class_info ? daw_vst3_type_new(the_bundle, this_class_info) : NULL;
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
  const DAW_PARAM_INFO *info = gain_t->params;
  DAW_TEST_ASSERT(gain_t->n_params == 5 && info[0].id == 0 &&
                      info[0].scale == DAW_SCALE_LINEAR &&
                      info[0].def == 0.5f && strcmp(info[0].unit, "dB") == 0 &&
                      strcmp(info[0].short_name, "Gn") == 0 &&
                      (info[0].flags & DAW_PARAM_AUTOMATE) &&
                      info[1].scale == DAW_SCALE_TOGGLE &&
                      (info[4].flags & DAW_PARAM_HIDDEN),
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
static void *inst(const DAW_DEVICE_TYPE *type, const DAW_HOST *host,
                  const void *data, int set) {
  DAW_SETUP setup = {RATE, DAW_MAX_BLOCK, host, type, NULL, NULL};
  void *state = calloc(1, type->size(&setup));

  type->init(state, &setup, data);
  for (uint32_t i = 0; set && i < type->n_params; i++) {
    type->set_param(state, i, type->params[i].def);
  }

  return state;
}

static void drop(const DAW_DEVICE_TYPE *type, void *state) {
  type->fini(state);
  free(state);
}

static DAW_TRANSPORT tr = {RATE, 1, 0, 0.0, 120.0, 4, 0, 0,
                           0,    0, 4, 0.0, NULL,  0, 0};

static void run(const DAW_DEVICE_TYPE *type, void *state, float *io,
                uint32_t count, const DAW_PARAM_AT *params,
                uint32_t param_count, const DAW_NOTE_AT *notes,
                uint32_t number) {
  DAW_PROCESS proc = {io,   count, notes, number, params, param_count, &tr,
                      NULL, 0,     NULL,  0,      NULL,   NULL,        0};
  type->process(state, &proc);
}

static void ramp(float *io, uint32_t count) {
  for (uint32_t i = 0; i < count * 2; i++) {
    io[i] = (float)(i % 97) / 97.0f - 0.5f;
  }
}

static void test_gain(void) {
  if (!gain_t) {
    return;
  }

  void *state = inst(gain_t, &offline, NULL, 1);
  DAW_BRIDGE *bridge = daw_bridge_of(state);

  DAW_TEST_ASSERT(bridge && daw_vst3_bridge_pid(bridge) > 0,
                  "an instance: its helper started, READY (%s)",
                  offline_host.error);
  if (!bridge) {
    free(state);
    return;
  }

  DAW_TEST_ASSERT(bridge->shm->n_in == 2 && bridge->shm->in_ch[0] == 2 &&
                      bridge->shm->in_ch[1] == 2 && bridge->shm->n_out == 1 &&
                      bridge->shm->out_ch[0] == 2 &&
                      gain_t->latency(state) == 0,
                  "its buses arranged: stereo in, a sidechain, stereo out");
  float io[FRAMES * 2];
  float in[FRAMES * 2];

  ramp(io, FRAMES);
  memcpy(in, io, sizeof io);
  DAW_TEST_ASSERT(bridge->known && bridge->n_dirty == 0,
                  "its values read back as it started: the defaults set "
                  "after are the plugin's own, nothing to send");
  run(gain_t, state, io, FRAMES, NULL, 0, NULL, 0);
  DAW_TEST_ASSERT(bridge->shm->n_changes == 0, "its first block: no changes");
  DAW_TEST_ASSERT(memcmp(io, in, sizeof io) == 0,
                  "at its default (x1): the input, to the bit");
  /* gain 0.25 (x0.5) from the block's start, back to 0.5 at frame 100 */
  DAW_PARAM_AT ch[2] = {{0, 0, 0.25f}, {100, 0, 0.5f}};

  memcpy(io, in, sizeof io);
  run(gain_t, state, io, FRAMES, ch, 2, NULL, 0);
  int ok = 1;

  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    ok &= io[i] == (i / 2 < 100 ? in[i] * 0.5f : in[i]);
  }

  DAW_TEST_ASSERT(ok, "parameter changes at their offsets, sample-exact");
  gain_t->set_param(state, 1, 1.0f); /* bypass, before it plays on */
  DAW_PARAM_AT down = {0, 0, 0.0f};

  memcpy(io, in, sizeof io);
  run(gain_t, state, io, FRAMES, &down, 1, NULL, 0);
  DAW_TEST_ASSERT(memcmp(io, in, sizeof io) == 0,
                  "a set_param waiting goes with the next block (bypassed)");

  /* the state: the component's two doubles, no controller state */
  void *blob = NULL;
  size_t len = 0;
  double values[2] = {0, 0};
  uint32_t cluster = 0;

  DAW_TEST_ASSERT(
      daw_vst3_bridge_get_state(bridge, &blob, &len) && len == 24 &&
          (memcpy(&cluster, blob, 4), cluster == 16) &&
          (memcpy(values, (char *)blob + 4, 16), values[0] == 0.0) &&
          values[1] == 1.0,
      "its state: gain and bypass as it plays now (%zu bytes)", len);
  DAW_TEST_ASSERT(bridge->late == 0 && bridge->blocks == 4 && !bridge->dead,
                  "four blocks answered (offline_settle's and three), none "
                  "late");
  /* its text, its way (its gain in dB, 2 v), its unit after; a switch's */
  char t1[64] = "";
  char text2[64] = "";
  char t3[64] = "";
  float back = 0;

  DAW_TEST_ASSERT(
      daw_vst3_bridge_text(bridge, gain_t, 0, 0.25f, t1, sizeof t1) &&
          !strcmp(t1, "-6.0 dB") &&
          daw_vst3_bridge_text(bridge, gain_t, 0, 0.25f, text2, sizeof text2) &&
          !strcmp(text2, t1) &&
          daw_vst3_bridge_text(bridge, gain_t, 1, 1.0f, t3, sizeof t3) &&
          !strcmp(t3, "On"),
      "the plugin's own text: \"%s\", \"%s\"", t1, t3);
  DAW_TEST_ASSERT(daw_vst3_bridge_parse(bridge, gain_t, 0, "0", &back) &&
                      back == 0.5f &&
                      !daw_vst3_bridge_parse(bridge, gain_t, 0, "loud", &back),
                  "and read back its way (0 dB: x1, %g)", back);
  drop(gain_t, state);

  /* a new instance from a state (no parameters set: the state's stand) */
  if (blob && len == 24) {
    values[0] = 0.125; /* x0.25 */
    values[1] = 0;
    memcpy((char *)blob + 4, values, 16);
    DAW_BRIDGE_DATA data = {blob, len, 0};

    state = inst(gain_t, &offline, &data, 0);
    memcpy(io, in, sizeof io);
    run(gain_t, state, io, FRAMES, NULL, 0, NULL, 0);
    ok = daw_bridge_of(state) != NULL;

    for (uint32_t i = 0; i < FRAMES * 2; i++) {
      ok &= io[i] == in[i] * 0.25f;
    }

    DAW_TEST_ASSERT(ok, "started from a state: it plays as the state says");
    DAW_TEST_ASSERT(!daw_vst3_bridge_set_state(daw_bridge_of(state), "xx", 2),
                    "a state that isn't one: refused");
    float plain[5] = {-1, -1, -1, -1, -1};

    DAW_TEST_ASSERT(
        daw_vst3_bridge_get_params(daw_bridge_of(state), gain_t, plain) &&
            plain[0] == 0.125f && plain[1] == 0 && plain[2] == 0 &&
            plain[4] == 0,
        "its parameters read back as the state set them "
        "(gain %g)",
        plain[0]);
    drop(gain_t, state);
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
  void *state = inst(gain_t, &offline, NULL, 1);
  unsetenv("DAW_TEST_PLUGIN_OUTS");
  DAW_BRIDGE *bridge = daw_bridge_of(state);

  DAW_TEST_ASSERT(bridge && bridge->shm->n_out == DAW_MAX_BUSES,
                  "six outputs: loaded, the DAW's %d of them (%s)",
                  DAW_MAX_BUSES, offline_host.error);
  if (!bridge) {
    free(state);
    return;
  }

  float io[FRAMES * 2];
  float in[FRAMES * 2];

  ramp(io, FRAMES);
  memcpy(in, io, sizeof io);
  DAW_PARAM_AT half = {0, 0, 0.25f};
  run(gain_t, state, io, FRAMES, &half, 1, NULL, 0);
  int ok = 1;

  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    ok &= io[i] == in[i] * 0.5f;
  }

  DAW_TEST_ASSERT(ok && bridge->late == 0 && !bridge->dead,
                  "its main bus plays (x0.5), the aux ones dropped");
  drop(gain_t, state);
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
  void *state = inst(gain_t, &behind, NULL, 0);
  gain_t->set_param(state, 0, 0.25f); /* x0.5, asked while it loads */
  DAW_BRIDGE *bridge = daw_bridge_of(state);

  DAW_TEST_ASSERT(bridge && daw_vst3_bridge_pid(bridge) > 0 &&
                      !atomic_load(&bridge->ready),
                  "opened behind: its helper started, not waited for");
  if (!bridge) {
    drop(gain_t, state);
    return;
  }

  float io[FRAMES * 2];
  float in[FRAMES * 2];

  ramp(io, FRAMES);
  memcpy(in, io, sizeof io);
  void *blob = NULL;
  size_t len = 0;
  const double t0 = secs();
  const int asked = daw_vst3_bridge_get_state(bridge, &blob, &len);

  DAW_TEST_ASSERT(!asked && secs() - t0 < 0.1,
                  "asked while loading: no answer, at once");
  run(gain_t, state, io, FRAMES, NULL, 0, NULL, 0);
  DAW_TEST_ASSERT(!memcmp(io, in, sizeof io) && bridge->blocks == 0,
                  "loading: the effect's input as it came, nothing sent");
  int rc = 0;

  for (int i = 0; i < 5000 && !(rc = daw_vst3_bridge_settle(bridge)); i++) {
    usleep(1000);
  }

  DAW_TEST_ASSERT(rc == 1 && atomic_load(&bridge->ready) && bridge->known &&
                      bridge->n_dirty == 1,
                  "settled: loaded, its values read back, the one the "
                  "device asked for still to send");
  memcpy(io, in, sizeof io);
  run(gain_t, state, io, FRAMES, NULL, 0, NULL, 0);
  int half = 1;

  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    half &= io[i] == in[i] * 0.5f;
  }

  DAW_TEST_ASSERT(half && bridge->blocks == 1,
                  "then played, at the gain asked for while it loaded");
  drop(gain_t, state);
  /* an instrument: silent while it loads */
  state = inst(sine_t, &behind, NULL, 1);
  DAW_NOTE_AT on = {0, {1, 69, 0.8f, 0}};

  ramp(io, FRAMES);
  run(sine_t, state, io, FRAMES, NULL, 0, &on, 1);
  float top = 0.0f;

  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    top = fabsf(io[i]) > top ? fabsf(io[i]) : top;
  }

  DAW_TEST_ASSERT(top == 0.0f, "an instrument loading: silence");
  drop(sine_t, state);
  /* its helper gone before it loaded (held back in initialize(): killed
   * by then whatever the machine's load) */
  setenv("DAW_TEST_PLUGIN_SLOW", "2000", 1);
  state = inst(gain_t, &behind, NULL, 1);
  unsetenv("DAW_TEST_PLUGIN_SLOW");
  bridge = daw_bridge_of(state);

  if (bridge) {
    daw_test_kill(daw_vst3_bridge_pid(bridge));
    rc = 0;

    for (int i = 0; i < 5000 && !(rc = daw_vst3_bridge_settle(bridge)); i++) {
      usleep(1000);
    }

    memcpy(io, in, sizeof io);
    run(gain_t, state, io, FRAMES, NULL, 0, NULL, 0);
    DAW_TEST_ASSERT(rc == -1 && atomic_load(&bridge->dead) &&
                        daw_vst3_bridge_settle(bridge) == -1 &&
                        !memcmp(io, in, sizeof io) &&
                        strstr(behind_host.error, "ended"),
                    "its helper gone while loading: failed for good (%s), "
                    "the input through",
                    behind_host.error);
  }

  drop(gain_t, state);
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

  void *state = inst(gain_t, &offline, NULL, 0);
  void *state2 = inst(gain_t, &offline, NULL, 0);
  DAW_BRIDGE *bridge = daw_bridge_of(state);
  DAW_BRIDGE *b2 = daw_bridge_of(state2);
  char text[64] = "";
  /* a frame's wait each ask, as the screen's: under load (the suites side
   * by side, sanitized) the reply may come a frame or more later */
  DAW_VST3_EVENT events[4];
  int got = 0;

  for (int i = 0; bridge && b2 && i < 2000 &&
                  !(got = daw_vst3_bridge_text(bridge, gain_t, 0, 0.25f, text,
                                               sizeof text));
       i++) {
    daw_vst3_bridge_events(bridge, events, 4);
    usleep(1000);
  }

  DAW_TEST_ASSERT(bridge && b2 && got && !strcmp(text, "-6.0 dB"),
                  "a quick plugin's text, asked frame by frame (\"%s\")", text);
  if (!bridge || !b2) {
    drop(gain_t, state);
    drop(gain_t, state2);
    return;
  }

  /* both asked, then both taken: by the slowest's time, not the sum */
  void *s1 = NULL;
  void *s2 = NULL;
  size_t l1 = 0;
  size_t l2 = 0;

  DAW_TEST_ASSERT(
      daw_vst3_bridge_state_ask(bridge) && daw_vst3_bridge_state_ask(b2) &&
          daw_vst3_bridge_state_take(bridge, daw_vst3_deadline(5000), &s1,
                                     &l1) &&
          daw_vst3_bridge_state_take(b2, daw_vst3_deadline(5000), &s2, &l2) &&
          l1 == 24 && l2 == 24,
      "two states asked side by side, each taken (%zu, %zu bytes)", l1, l2);
  free(s1);
  free(s2);

  daw_test_hold(daw_vst3_bridge_pid(bridge));
  double t0 = secs();
  text[0] = 0;
  int rc = daw_vst3_bridge_text(bridge, gain_t, 0, 0.5f, text, sizeof text);

  DAW_TEST_ASSERT(rc && !strcmp(text, "-6.0 dB") && secs() - t0 < 0.05,
                  "not answering: the last text while its own is on the way, "
                  "at once (\"%s\", %.1f ms)",
                  text, (secs() - t0) * 1e3);
  t0 = secs();
  rc = daw_vst3_bridge_text(bridge, gain_t, 1, 1.0f, text, sizeof text);
  DAW_TEST_ASSERT(!rc && secs() - t0 < 0.05,
                  "a parameter with no text yet: none (the caller's own)");
  DAW_TEST_ASSERT(
      daw_vst3_bridge_state_ask(bridge) &&
          !daw_vst3_bridge_state_take(bridge, daw_vst3_deadline(30), &s1, &l1),
      "a state not come by its deadline: none, dropped");
  usleep(300000); /* past STUCK_NS */
  t0 = secs();
  rc = daw_vst3_bridge_text(bridge, gain_t, 0, 0.5f, text, sizeof text);
  const int asked = daw_vst3_bridge_get_state(bridge, &s1, &l1);

  DAW_TEST_ASSERT(!rc && !asked && secs() - t0 < 0.05,
                  "stuck past a moment: no stale text, asks fail at once "
                  "(%.1f ms)",
                  (secs() - t0) * 1e3);
  daw_test_go_on(daw_vst3_bridge_pid(bridge));

  for (int i = 0; i < 200 && !daw_vst3_bridge_text(bridge, gain_t, 0, 0.5f,
                                                   text, sizeof text);
       i++) {
    daw_vst3_bridge_events(bridge, events, 4); /* the tick's: replies read */
    usleep(1000);
  }

  DAW_TEST_ASSERT(!strcmp(text, "0.0 dB"),
                  "going on: the late text kept for its value (\"%s\")", text);
  DAW_TEST_ASSERT(
      daw_vst3_bridge_get_state(bridge, &s1, &l1) && l1 == 24 &&
          daw_vst3_bridge_text(bridge, gain_t, 1, 1.0f, text, sizeof text) &&
          !strcmp(text, "On"),
      "and asks answered again, each its own reply (%zu bytes, "
      "\"%s\")",
      l1, text);
  free(s1);
  drop(gain_t, state);
  drop(gain_t, state2);
}

static void test_sine(void) {
  if (!sine_t) {
    return;
  }

  void *state = inst(sine_t, &offline, NULL, 1);
  float io[FRAMES * 2];
  memset(io, 0x7f, sizeof io); /* an instrument writes all of it */
  DAW_NOTE_AT notes[2] = {{10, {1, 69, 1.0f, 0}}, {200, {0, 69, 0.0f, 0}}};
  run(sine_t, state, io, FRAMES, NULL, 0, notes, 2);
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
  run(sine_t, state, io, FRAMES, NULL, 0, &on, 1);
  DAW_BRIDGE *bridge = daw_bridge_of(state);
  int heard = 0;

  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    heard |= io[i] != 0;
  }

  drop(sine_t, state);

  /* live: a block the plugin takes 50 ms over (Stall), the next one --
   * the note-off -- skipped while it's late, then caught up */
  state = inst(sine_t, &live, NULL, 1);
  bridge = daw_bridge_of(state);
  run(sine_t, state, io, FRAMES, NULL, 0, &on, 1);
  heard = 0;

  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    heard |= io[i] != 0;
  }

  DAW_PARAM_AT stall = {0, 1, 1.0f};
  DAW_NOTE_AT off = {0, {0, 60, 0.0f, 0}};

  run(sine_t, state, io, FRAMES, &stall, 1, NULL, 0);
  run(sine_t, state, io, FRAMES, NULL, 0, &off, 1);
  usleep(100000);
  run(sine_t, state, io, FRAMES, NULL, 0, NULL, 0);
  int quiet = 1;

  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    quiet &= io[i] == 0;
  }

  DAW_TEST_ASSERT(heard && quiet && bridge && bridge->late == 2 &&
                      !bridge->dead,
                  "a note let go during a late block: off at the next one "
                  "answered (%u late)",
                  bridge ? bridge->late : 0);
  drop(sine_t, state);
}

/* m7 e5c: a note's expressions to a plugin that lists them -- its pitch
 * as tuning (0.5 + semitones / 240), its pressure as the plugin's own
 * type (its physical mapping's) -- by the note's id, after its on; one of
 * another id heard by no note */
static void test_sine_expr(void) {
  if (!sine_t) {
    return;
  }

  void *state = inst(sine_t, &offline, NULL, 1);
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
  DAW_PROCESS proc = {.io = io,
                      .frames = FRAMES,
                      .notes = notes,
                      .n_notes = 2,
                      .transport = &tr,
                      .ctls = ctls,
                      .n_ctls = 4};
  sine_t->process(state, &proc);
  /* the plugin's arithmetic */
  int ok = 1;
  double phase = 0;
  double tune = 0;
  double press = 0;

  for (uint32_t i = 0; i < FRAMES; i++) {
    if (i == 10) {
      tune = ((0.5 + 12.0 / 240.0) - 0.5) * 240;
      press = 1.0;
    }

    else if (i == 100) {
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
  drop(sine_t, state);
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
  void *state = inst(sine_t, &offline, NULL, 1);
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
  DAW_PROCESS proc = {.io = io[0],
                      .frames = FRAMES,
                      .notes = &on,
                      .n_notes = 1,
                      .transport = &tr,
                      .ctls = start,
                      .n_ctls = 2};

  sine_t->process(state, &proc);
  proc = (DAW_PROCESS){.io = io[1],
                       .frames = FRAMES,
                       .notes = &off,
                       .n_notes = 1,
                       .transport = &tr,
                       .ctls = &back,
                       .n_ctls = 1};
  sine_t->process(state, &proc);
  proc = (DAW_PROCESS){.io = io[2],
                       .frames = FRAMES,
                       .notes = &plain,
                       .n_notes = 1,
                       .transport = &tr};
  sine_t->process(state, &proc);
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
  drop(sine_t, state);
}

/* m8a: what else a plugin's given -- a SysEx (inside F0 .. F7) at its
 * offset, a poly pressure at its, a program change as its program
 * parameter's (the plugin's own, VST3's kIsProgramChange) */
static void test_sine_midi(void) {
  if (!sine_t) {
    return;
  }

  const DAW_BRIDGE_PLUGIN *plugin = sine_t->plugin;
  DAW_TEST_ASSERT(plugin->program == 5, "its program parameter found (%d)",
                  plugin->program);
  void *state = inst(sine_t, &offline, NULL, 1);
  static float io[2][FRAMES * 2];
  static const uint8_t SX[] = {0xf0, 0x7d, 0x01, 0x40, 0xf7};
  const DAW_NOTE_AT on = {0, {1, 69, 1.0f, 1}};
  const DAW_CTL_AT c1[] = {
      {50, {.kind = DAW_EV_SYSEX, .len = sizeof SX, .data = SX}},
      {150,
       {.kind = DAW_EV_POLY_PRESSURE, .number = 69, .id = 1, .value = 1.0f}}};
  const DAW_CTL_AT c2[] = {
      {0, {.kind = DAW_EV_PROGRAM, .number = 1, .id = DAW_EV_NO_BANK}}};
  DAW_PROCESS proc = {.io = io[0],
                      .frames = FRAMES,
                      .notes = &on,
                      .n_notes = 1,
                      .transport = &tr,
                      .ctls = c1,
                      .n_ctls = 2};

  sine_t->process(state, &proc);
  proc = (DAW_PROCESS){
      .io = io[1], .frames = FRAMES, .transport = &tr, .ctls = c2, .n_ctls = 1};
  sine_t->process(state, &proc);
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
  drop(sine_t, state);
}

/* gain plugin on a track after a voice, at x1: the track as without it;
 * at x0.5: half (a power of two: exact through the mixer) */
#define RFRAMES 4096

static void render(DAW_PROJECT *project, float *out) {
  DAW_RENDER render;
  char err[256];

  memset(out, 0, RFRAMES * 2 * sizeof(float));
  if (!daw_render_open_host(&render, project, 0, &offline, err, sizeof err)) {
    printf("  render: %s\n", err);
    return;
  }

  daw_render_next(&render, out, RFRAMES);
  daw_render_close(&render);
}

static DAW_PROJECT *song(int plugin, float gain) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 4 * DAW_PPQN;
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *voice = daw_chain_add(&track->chain, "utrk.voice");

  daw_device_set(voice, "wave", 2.0f);
  if (plugin) {
    DAW_DEVICE *vst3 = daw_chain_add(&track->chain, "vst3." GAIN_CID);
    if (vst3) {
      vst3->params[0] = gain;
    }
  }

  DAW_CLIP *clip = daw_clip_add(track, 0, project->length);
  daw_clip_note(clip, 0, 2 * DAW_PPQN, 57, 1.0f);
  return project;
}

static void test_render(void) {
  if (!gain_t || !daw_device_type(gain_t->id)) {
    return;
  }

  static float run_a[RFRAMES * 2];
  static float run_b[RFRAMES * 2];
  static float run_c[RFRAMES * 2];
  static float run_d[RFRAMES * 2];
  DAW_PROJECT *project = song(0, 0);

  render(project, run_a);
  daw_project_free(project);
  project = song(1, 0.5f);
  render(project, run_b);
  render(project, run_d); /* again: the same bits */
  daw_project_free(project);
  project = song(1, 0.25f);
  render(project, run_c);
  daw_project_free(project);
  int loud = 0;
  int half = 1;

  for (size_t i = 0; i < RFRAMES * 2; i++) {
    loud |= run_a[i] != 0;
    half &= run_c[i] == run_a[i] * 0.5f;
  }

  DAW_TEST_ASSERT(loud && memcmp(run_a, run_b, sizeof run_a) == 0,
                  "in a plan's render, at x1: the track as without it");
  DAW_TEST_ASSERT(memcmp(run_b, run_d, sizeof run_b) == 0,
                  "rendered again: the same bits");
  DAW_TEST_ASSERT(half, "at x0.5: half of it, exactly");

  /* the sine as a track's instrument, through the plan's notes */
  project = daw_project_new(RATE);
  project->length = 4 * DAW_PPQN;
  DAW_TRACK *track = daw_track_add(project, "s", DAW_TRACK_MIDI, -1);
  daw_chain_add(&track->chain, "vst3." SINE_CID);
  DAW_CLIP *clip = daw_clip_add(track, 0, project->length);

  daw_clip_note(clip, DAW_PPQN / 8, DAW_PPQN / 8, 69, 1.0f);
  render(project, run_a);
  daw_project_free(project);
  /* 120 BPM at 48 kHz: an eighth of a beat is 3000 frames */
  int before = 1;
  int during = 0;
  int after = 1;

  for (size_t i = 0; i < RFRAMES; i++) {
    float x = run_a[i * 2];
    if (i < 3000) {
      before &= x == 0;
    }

    else if (i < 4000) {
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

  void *state = inst(fifth_t, &offline, NULL, 1);
  const DAW_NOTE_AT in[] = {{10, {1, 60, 1.0f, 4}}, {100, {0, 60, 0.0f, 4}}};
  DAW_NOTE_AT got[16];
  DAW_NOTES out = {got, 0, 16};
  DAW_PROCESS proc = {.frames = FRAMES,
                      .notes = in,
                      .n_notes = 2,
                      .transport = &tr,
                      .notes_out = &out};

  fifth_t->process(state, &proc);
  DAW_TEST_ASSERT(out.n == 4 && got[0].offset == 10 && got[0].ev.on == 1 &&
                      got[0].ev.pitch == 60 && got[1].ev.pitch == 67 &&
                      got[1].offset == 10 && got[2].offset == 100 &&
                      !got[2].ev.on && got[3].ev.pitch == 67 && !got[3].ev.id,
                  "its notes passed on: 60 and 67 at 10, both off at 100 "
                  "(%u)",
                  out.n);
  drop(fifth_t, state);
  /* a song: the fifth ahead of the sine (one voice: the last on, 67) is
   * the sine playing 67 */
  static float run_a[RFRAMES * 2];
  static float run_b[RFRAMES * 2];
  static float run_c[RFRAMES * 2];
  float *outs[3] = {run_a, run_b, run_c};

  for (int k = 0; k < 3; k++) {
    DAW_PROJECT *other = daw_project_new(RATE);
    other->length = 4 * DAW_PPQN;
    DAW_TRACK *track = daw_track_add(other, "t", DAW_TRACK_MIDI, -1);

    if (k == 0) {
      daw_chain_add(&track->chain, "vst3." FIFTH_CID);
    }

    daw_chain_add(&track->chain, "vst3." SINE_CID);
    DAW_CLIP *clip = daw_clip_add(track, 0, other->length);

    daw_clip_note(clip, 0, DAW_PPQN, k == 1 ? 67 : 60, 1.0f);
    render(other, outs[k]);
    daw_project_free(other);
  }

  int same = 1;
  int differs = 0;
  int heard = 0;

  for (uint32_t i = 0; i < RFRAMES * 2; i++) {
    same &= run_a[i] == run_b[i];
    differs |= run_a[i] != run_c[i];
    heard |= run_a[i] != 0;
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
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 4 * DAW_PPQN;

  for (int k = 0; k < OTRACKS; k++) {
    DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
    DAW_DEVICE *voice = daw_chain_add(&track->chain, "utrk.voice");

    daw_device_set(voice, "wave", (float)(k % 3));
    for (int g = 0; plugins && g < 2; g++) {
      DAW_DEVICE *vst3 = daw_chain_add(&track->chain, "vst3." GAIN_CID);
      if (vst3) {
        vst3->params[0] = g ? 1.0f : 0.25f;
      }
    }

    DAW_CLIP *clip = daw_clip_add(track, 0, project->length);
    daw_clip_note(clip, 0, 2 * DAW_PPQN, 45 + 7 * k, 1.0f);
  }

  return project;
}

static void render_on(DAW_PROJECT *project, DAW_POOL *pool, float *out) {
  DAW_HOST host = offline;
  host.pool = pool;
  DAW_RENDER render;
  char err[256];

  memset(out, 0, RFRAMES * 2 * sizeof(float));
  if (!daw_render_open_host(&render, project, 0, &host, err, sizeof err)) {
    printf("  render: %s\n", err);
    return;
  }

  for (size_t done = 0; done < RFRAMES;) {
    atomic_store(&daw_rt_guard_all, 1);
    const size_t len = daw_render_next(&render, out + done * 2, 256);

    atomic_store(&daw_rt_guard_all, 0);
    if (!len) {
      break;
    }

    done += len;
  }

  daw_render_close(&render);
}

static void test_overlap(void) {
  if (!gain_t || !sine_t || !daw_device_type(gain_t->id)) {
    return;
  }

  static float want[RFRAMES * 2];
  static float got[RFRAMES * 2];
  DAW_PROJECT *project = gains_song(0);

  render_on(project, NULL, want);
  daw_project_free(project);
  project = gains_song(1);
  atomic_store(&daw_rt_violations, 0);
  render_on(project, NULL, got);
  int loud = 0;

  for (size_t i = 0; i < RFRAMES * 2; i++) {
    loud |= want[i] != 0;
  }

  DAW_TEST_ASSERT(loud && memcmp(want, got, sizeof want) == 0,
                  "%d plugins on one thread, overlapped: the tracks as "
                  "without them",
                  OTRACKS * 2);
  int same = 1;

  for (unsigned count = 2; count <= 8; count *= 2) {
    DAW_POOL *pool = daw_pool_new(count);
    for (int repeats = 0; pool && repeats < 3; repeats++) {
      render_on(project, pool, got);
      same &= memcmp(want, got, sizeof want) == 0;
    }

    same &= pool != NULL;
    daw_pool_free(pool);
  }

  daw_project_free(project);
  DAW_TEST_ASSERT(same, "on 2, 4 and 8 threads, three renders each: the "
                        "same bits");
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == 0,
                  "nothing allocated or locked on any thread (%d)",
                  atomic_load(&daw_rt_violations));

  project = daw_project_new(RATE);
  project->length = 4 * DAW_PPQN;
  uint32_t ids[4];

  for (int k = 0; k < 4; k++) {
    DAW_TRACK *track = daw_track_add(project, "s", DAW_TRACK_MIDI, -1);
    DAW_DEVICE *vst3 = daw_chain_add(&track->chain, "vst3." SINE_CID);

    ids[k] = vst3 ? vst3->id : 0;
  }

  DAW_RENDER render;
  char err[256];
  double ms = -1;

  if (daw_render_open_host(&render, project, 0, &offline, err, sizeof err)) {
    for (int k = 0; k < 4; k++) {
      /* Stall: the next block 50 ms late */
      daw_plan_param(render.plan, ids[k], 1, 1.0f);
    }

    struct timespec t0;
    struct timespec t1;

    clock_gettime(CLOCK_MONOTONIC, &t0);
    daw_render_next(&render, got, 256);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
    daw_render_close(&render);
  }

  daw_project_free(project);
  DAW_TEST_ASSERT(ms >= 50 && ms < 150,
                  "four plugins stalled 50 ms in a block, on one thread: "
                  "%.0f ms, not 200",
                  ms);
}

static void test_failures(void) {
  if (!gain_t) {
    return;
  }

  float io[FRAMES * 2];
  float in[FRAMES * 2];
  ramp(in, FRAMES);

  /* a crash: aborted inside process() -- the effect passes its input */
  void *state = inst(gain_t, &live, NULL, 1);
  DAW_BRIDGE *bridge = daw_bridge_of(state);
  DAW_PARAM_AT crash = {10, 2, 1.0f};

  memcpy(io, in, sizeof io);
  run(gain_t, state, io, FRAMES, &crash, 1, NULL, 0);
  int passed = memcmp(io, in, sizeof io) == 0;
  int blocks = 1;

  /* live, the block it crashed in may go late before the process is
   * gone: a block every 5 ms until it's found dead */
  while (bridge && !bridge->dead && blocks < 100) {
    usleep(5000);
    memcpy(io, in, sizeof io);
    run(gain_t, state, io, FRAMES, NULL, 0, NULL, 0);
    passed &= memcmp(io, in, sizeof io) == 0;
    blocks++;
  }

  DAW_TEST_ASSERT(bridge && bridge->dead && passed,
                  "a plugin crashing: the device dead within %d blocks, its "
                  "input passed meanwhile",
                  blocks);
  memcpy(io, in, sizeof io);
  daw_rt_guarded = 1;
  run(gain_t, state, io, FRAMES, NULL, 0, NULL, 0);
  daw_rt_guarded = 0;
  DAW_TEST_ASSERT(memcmp(io, in, sizeof io) == 0,
                  "and after: passed again, not waited for");
  drop(gain_t, state);

  /* a hang live: the block goes without it, so does the next */
  state = inst(gain_t, &live, NULL, 1);
  bridge = daw_bridge_of(state);
  DAW_PARAM_AT hang = {0, 3, 1.0f};
  memcpy(io, in, sizeof io);
  struct timespec t0;
  struct timespec t1;

  clock_gettime(CLOCK_MONOTONIC, &t0);
  run(gain_t, state, io, FRAMES, &hang, 1, NULL, 0);
  clock_gettime(CLOCK_MONOTONIC, &t1);
  double ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;

  DAW_TEST_ASSERT(bridge && bridge->late == 1 && !bridge->dead &&
                      memcmp(io, in, sizeof io) == 0 && ms < 50,
                  "a plugin hanging live: late within the block's time "
                  "(%.1f ms; 256 frames are 5.3), its input passed",
                  ms);
  clock_gettime(CLOCK_MONOTONIC, &t0);
  run(gain_t, state, io, FRAMES, NULL, 0, NULL, 0);
  clock_gettime(CLOCK_MONOTONIC, &t1);
  ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
  DAW_TEST_ASSERT(bridge && bridge->late == 2 && ms < 1,
                  "the next block: late at once, not waited for (%.2f ms)", ms);
  clock_gettime(CLOCK_MONOTONIC, &t0);
  drop(gain_t, state);
  clock_gettime(CLOCK_MONOTONIC, &t1);
  ms = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6;
  DAW_TEST_ASSERT(ms < 1000, "a hung helper let go: killed (%.0f ms)", ms);

  /* killed from outside, offline: found gone, not waited for 30 s */
  state = inst(gain_t, &offline, NULL, 1);
  bridge = daw_bridge_of(state);

  if (bridge) {
    daw_test_kill(daw_vst3_bridge_pid(bridge));
    usleep(20000);
  }

  memcpy(io, in, sizeof io);
  run(gain_t, state, io, FRAMES, NULL, 0, NULL, 0);
  DAW_TEST_ASSERT(bridge && bridge->dead && memcmp(io, in, sizeof io) == 0,
                  "its helper killed: dead at the next block");
  drop(gain_t, state);

  /* won't load: the class isn't there, the module crashes at it */
  DAW_BRIDGE_PLUGIN bad = *(const DAW_BRIDGE_PLUGIN *)gain_t->plugin;
  DAW_DEVICE_TYPE type = *gain_t;

  type.plugin = &bad;
  bad.cid = "00000000000000000000000000000000";
  state = inst(&type, &offline, NULL, 1);
  DAW_TEST_ASSERT(!daw_bridge_of(state) && offline_host.error[0],
                  "no such class: no instance (%s)", offline_host.error);
  memcpy(io, in, sizeof io);
  run(&type, state, io, FRAMES, NULL, 0, NULL, 0);
  DAW_TEST_ASSERT(memcmp(io, in, sizeof io) == 0, "the effect passes");
  drop(&type, state);
  bad = *(const DAW_BRIDGE_PLUGIN *)gain_t->plugin;
  bad.bundle = VST3_TEST "/ctui-daw-crash.vst3";
  state = inst(&type, &offline, NULL, 1);
  DAW_TEST_ASSERT(!daw_bridge_of(state) && strstr(offline_host.error, "ended"),
                  "a plugin crashing as it loads: none (%s)",
                  offline_host.error);
  drop(&type, state);
  type = *sine_t;
  bad = *(const DAW_BRIDGE_PLUGIN *)sine_t->plugin;
  bad.cid = "00000000000000000000000000000000";
  type.plugin = &bad;
  state = inst(&type, &offline, NULL, 1);
  memset(io, 0x7f, sizeof io);
  run(&type, state, io, FRAMES, NULL, 0, NULL, 0);
  int quiet = 1;

  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    quiet &= io[i] == 0;
  }

  DAW_TEST_ASSERT(quiet, "an instrument that didn't load: silent");
  drop(&type, state);
}

static void test_realtime(void) {
  if (!sine_t) {
    return;
  }

  void *state = inst(sine_t, &live, NULL, 1);
  float io[FRAMES * 2];
  DAW_NOTE_AT on = {0, {1, 64, 0.5f, 0}};
  DAW_PARAM_AT lv = {5, 0, 0.75f};

  run(sine_t, state, io, FRAMES, NULL, 0, NULL, 0); /* the parameters go */
  atomic_store(&daw_rt_violations, 0);
  daw_rt_guarded = 1;

  for (int i = 0; i < 50; i++) {
    run(sine_t, state, io, FRAMES, &lv, 1, i == 0 ? &on : NULL, i == 0);
  }

  daw_rt_guarded = 0;
  DAW_BRIDGE *bridge = daw_bridge_of(state);

  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == 0 && bridge &&
                      bridge->late == 0,
                  "fifty blocks on the realtime side: no allocation, no "
                  "lock, none late");
  drop(sine_t, state);
}

/* the controller told what the DAW sent the processor: its values (what
 * get_params reads, what an editor shows) follow */
static void test_controller(void) {
  if (!gain_t) {
    return;
  }

  void *state = inst(gain_t, &offline, NULL, 1);
  DAW_BRIDGE *bridge = daw_bridge_of(state);
  static float io[FRAMES * 2];
  DAW_PARAM_AT param_at = {0, 0, 0.8f};
  run(gain_t, state, io, FRAMES, &param_at, 1, NULL, 0);
  float plain[5] = {0};

  DAW_TEST_ASSERT(bridge && daw_vst3_bridge_get_params(bridge, gain_t, plain) &&
                      fabsf(plain[0] - 0.8f) < 1e-6f,
                  "a change the DAW sent: the controller has it (%g)",
                  plain[0]);
  drop(gain_t, state);
}

#ifndef _WIN32 /* a Windows plugin has its messages: no run loop */
/* the run loop on the host's context (setHostContext's IRunLoop, what
 * Serum 2 runs everything on): served by the helper, no editor open --
 * the sine's timer ticks, its Ticks says so */
static void test_run_loop(void) {
  if (!sine_t) {
    return;
  }

  void *state = inst(sine_t, &offline, NULL, 1);
  DAW_BRIDGE *bridge = daw_bridge_of(state);
  float plain[6] = {0};
  int ok = 0;

  for (int i = 0; bridge && !ok && i < 200; i++) {
    ok = daw_vst3_bridge_get_params(bridge, sine_t, plain) && plain[3] == 1.0f;
    if (!ok) {
      nanosleep(&(struct timespec){0, 5000000}, NULL);
    }
  }

  DAW_TEST_ASSERT(ok && !daw_vst3_bridge_editor_shown(bridge),
                  "the host context's run loop: the plugin's timer ticked, "
                  "no editor open (Ticks %g)",
                  plain[3]);
  drop(sine_t, state);
}
#endif

/* d9c: the plugin's latency changed (restartComponent's kLatencyChanged,
 * asked from its process()): the helper restarts its processing, the
 * device's figure follows, and it plays on */
static int latency_is(void *state, uint32_t want) {
  for (int i = 0; i < 200; i++) {
    if (daw_bridge_latency(state) == want) {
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

  void *state = inst(sine_t, &live, NULL, 1);
  DAW_BRIDGE *bridge = daw_bridge_of(state);
  float io[FRAMES * 2];
  DAW_PARAM_AT late = {0, 4, 1.0f};
  DAW_NOTE_AT on = {0, {1, 69, 1.0f, 0}};
  const int zero = bridge && daw_bridge_latency(state) == 0;
  run(sine_t, state, io, FRAMES, &late, 1, NULL, 0);
  const int moved = latency_is(state, 64);

  run(sine_t, state, io, FRAMES, NULL, 0, &on, 1);
  run(sine_t, state, io, FRAMES, NULL, 0, NULL, 0);
  int heard = 0;

  for (uint32_t i = 0; i < FRAMES * 2; i++) {
    heard |= io[i] != 0;
  }

  late.value = 0.0f;
  run(sine_t, state, io, FRAMES, &late, 1, NULL, 0);
  DAW_TEST_ASSERT(zero && moved && heard && latency_is(state, 0) &&
                      !bridge->dead,
                  "Late on: the restart done, 64 frames said, a note "
                  "heard after it; off: 0 again");
  drop(sine_t, state);
}

/* a latency said only once it has run with its values (LSP's): a render's
 * plan asks once, so the first question has to find it, no block played */
static void test_latency_offline(void) {
  if (!sine_t) {
    return;
  }

  void *state = inst(sine_t, &offline, NULL, 1);
  const int zero_first = daw_bridge_of(state) != NULL;
  sine_t->set_param(state, 4, 1.0f);
  const uint32_t latency = zero_first ? sine_t->latency(state) : 0;

  DAW_TEST_ASSERT(latency == 64, "offline, the first question finds it (%u)",
                  latency);
  drop(sine_t, state);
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
  const uint32_t cluster = 16;
  const uint32_t tl = 0;
  const double values[2] = {1.0, 1.0};

  memcpy(blob, &cluster, 4);
  memcpy(blob + 4, values, 16);
  memcpy(blob + 20, &tl, 4);
  DAW_BRIDGE_DATA data = {blob, sizeof blob, 0};
  void *state = inst(sine_t, &offline, &data, 0);
  uint32_t latency = daw_bridge_of(state) ? daw_bridge_latency(state) : 0;

  DAW_TEST_ASSERT(latency == 64, "a state's latency there once loaded (%u)",
                  latency);
  drop(sine_t, state);
  /* asked for from its run loop's next tick (10 ms), as Serum 2 does
   * (under wine a timer's message, as Kilohearts' sample loads): offline,
   * the load waits for it */
  const double later[2] = {1.0, 2.0};

  memcpy(blob + 4, later, 16);
  state = inst(sine_t, &offline, &data, 0);
  latency = daw_bridge_of(state) ? daw_bridge_latency(state) : 0;
  DAW_TEST_ASSERT(latency == 64, "one said from its run loop: there too (%u)",
                  latency);
  drop(sine_t, state);
}

#ifndef _WIN32
/* the editor where there's no display: refused, said why */
static void test_no_display(void) {
  if (!gain_t || getenv("DAW_TEST_X")) {
    return;
  }

  char *was = getenv("DISPLAY") ? strdup(getenv("DISPLAY")) : NULL;
  setenv("DISPLAY", ":9876", 1); /* never the desktop's */
  void *state = inst(gain_t, &offline, NULL, 1);
  DAW_BRIDGE *bridge = daw_bridge_of(state);
  char err[256];

  DAW_TEST_ASSERT(bridge &&
                      !daw_vst3_bridge_editor(bridge, 1, "t", NULL, NULL, NULL,
                                              err, sizeof err) &&
                      strstr(err, "no X display") &&
                      !daw_vst3_bridge_editor_shown(bridge),
                  "no display: refused (%s)", err);
  drop(gain_t, state);

  if (was) {
    setenv("DISPLAY", was, 1);
    free(was);
  }

  else {
    unsetenv("DISPLAY");
  }
}

static xcb_atom_t atom(xcb_connection_t *x, const char *name) {
  xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(
      x, xcb_intern_atom(x, 0, (uint16_t)strlen(name), name), NULL);
  xcb_atom_t atom = reply ? reply->atom : XCB_ATOM_NONE;

  free(reply);
  return atom;
}
#endif

/* the events until one of kind came, 3 s at most */
static int wait_event(DAW_BRIDGE *bridge, uint32_t kind) {
  for (int i = 0; i < 300; i++) {
    DAW_VST3_EVENT events[16];
    int count = daw_vst3_bridge_events(bridge, events, 16);

    for (int k = 0; k < count; k++) {
      if (events[k].kind == kind) {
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
  int w = 0;
  int h = 0;
  uint32_t id = 0;
  DAW_TEST_ASSERT(b &&
                      daw_vst3_bridge_editor(b, 1, "Gain - Test", &w, &h, &id,
                                             err, sizeof err) &&
                      daw_vst3_bridge_editor_shown(b),
                  "its editor shown (%s)", err);
  HWND win = (HWND)(uintptr_t)id;
  char cls[64] = "";
  char title[64] = "";

  GetClassNameA(win, cls, sizeof cls);
  GetWindowTextA(win, title, sizeof title);
  DAW_TEST_ASSERT(w == 320 && h == 200 && IsWindowVisible(win) &&
                      !strcmp(cls, "ctui-daw-vst3") && GetWindow(win, GW_CHILD),
                  "its size the plugin's resize (%d x %d), the plugin's "
                  "window in it (%s)",
                  w, h, cls);
  /* its timer's fifth tick a gesture, the tenth a resize, the fifteenth
   * a preset of its own */
  int begun = 0;
  int ended = 0;
  int restart = 0;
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

    if (!in[0]) {
      /* another process's control: asked, not looked up */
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

  void *state = inst(gain_t, &offline, NULL, 1);
  DAW_BRIDGE *bridge = daw_bridge_of(state);
  char err[256];
  int w = 0;
  int h = 0;
  uint32_t win = 0;

  DAW_TEST_ASSERT(bridge &&
                      daw_vst3_bridge_editor(bridge, 1, "Gain - Test", &w, &h,
                                             &win, err, sizeof err) &&
                      daw_vst3_bridge_editor_shown(bridge),
                  "its editor shown (%s)", err);
  DAW_TEST_ASSERT(w == 320 && h == 200 && win,
                  "its size the plugin's resize (%d x %d)", w, h);
  xcb_connection_t *x = xcb_connect(NULL, NULL);
  /* a mapped window's resize goes through the window manager: a moment */
  xcb_get_geometry_reply_t *reply = NULL;

  for (int i = 0; win && i < 100; i++) {
    free(reply);
    reply = xcb_get_geometry_reply(x, xcb_get_geometry(x, win), NULL);

    if (reply && reply->width == 320 && reply->height == 200) {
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
  DAW_TEST_ASSERT(reply && reply->width == 320 && reply->height == 200 && cls &&
                      xcb_get_property_value_length(cls) > 13 &&
                      !memcmp(xcb_get_property_value(cls), "ctui-daw-vst3", 13),
                  "the window on the display: 320 x 200, ctui-daw-vst3's "
                  "(%d x %d, class %d)",
                  reply ? reply->width : -1, reply ? reply->height : -1,
                  cls ? xcb_get_property_value_length(cls) : -1);
  free(cls);
  /* its timer's fifth tick: a gesture on its Gain, told as one (the
   * steps coalesced into the latest); the fifteenth a preset of its own */
  int begun = 0;
  int ended = 0;
  int restart = 0;
  double last = -1;

  for (int i = 0; i < 100 && !restart; i++) {
    DAW_VST3_EVENT events[16];
    int count = daw_vst3_bridge_events(bridge, events, 16);

    for (int k = 0; k < count; k++) {
      begun += events[k].kind == DAW_VST3_EV_BEGIN && events[k].id == 0;
      ended += events[k].kind == DAW_VST3_EV_END && begun;
      last = events[k].kind == DAW_VST3_EV_PERFORM && events[k].id == 0
                 ? events[k].value
                 : last;
      restart |= events[k].kind == DAW_VST3_EV_RESTART && (events[k].id & 4);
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
    free(reply);
    reply = xcb_get_geometry_reply(x, xcb_get_geometry(x, win), NULL);

    if (reply && reply->width == 360 && reply->height == 240) {
      break;
    }

    nanosleep(&(struct timespec){0, 10000000}, NULL);
  }

  DAW_TEST_ASSERT(!follows ||
                      (reply && reply->width == 360 && reply->height == 240),
                  "resized by the plugin once shown: the window follows "
                  "(%d x %d)",
                  reply ? reply->width : -1, reply ? reply->height : -1);
  free(reply);
  reply = NULL;
  float plain[5];
  DAW_TEST_ASSERT(daw_vst3_bridge_get_params(bridge, gain_t, plain),
                  "requests answered while it's shown");

  /* the window's close button */
  xcb_client_message_event_t event = {0};
  event.response_type = XCB_CLIENT_MESSAGE;
  event.format = 32;
  event.window = win;
  event.type = atom(x, "WM_PROTOCOLS");
  event.data.data32[0] = atom(x, "WM_DELETE_WINDOW");
  xcb_send_event(x, 0, win, XCB_EVENT_MASK_NO_EVENT, (const char *)&event);
  xcb_flush(x);
  DAW_TEST_ASSERT(wait_event(bridge, DAW_VST3_EV_CLOSED) &&
                      !daw_vst3_bridge_editor_shown(bridge),
                  "closed by its close button: the DAW told");
  /* destroyed from outside: told as closed, and it opens again */
  DAW_TEST_ASSERT(daw_vst3_bridge_editor(bridge, 1, "gone", NULL, NULL, &win,
                                         err, sizeof err),
                  "shown (%s)", err);
  xcb_destroy_window(x, win);
  xcb_flush(x);
  DAW_TEST_ASSERT(wait_event(bridge, DAW_VST3_EV_CLOSED) &&
                      !daw_vst3_bridge_editor_shown(bridge),
                  "a window destroyed from outside: the DAW told");
  DAW_TEST_ASSERT(daw_vst3_bridge_editor(bridge, 1, "again", NULL, NULL, &win,
                                         err, sizeof err) &&
                      daw_vst3_bridge_editor(bridge, 0, NULL, NULL, NULL, NULL,
                                             err, sizeof err) &&
                      !daw_vst3_bridge_editor_shown(bridge),
                  "shown again, closed by the DAW");
  xcb_disconnect(x);
  drop(gain_t, state);

  /* the sine has none */
  state = inst(sine_t, &offline, NULL, 1);
  bridge = daw_bridge_of(state);
  DAW_TEST_ASSERT(bridge &&
                      !daw_vst3_bridge_editor(bridge, 1, "s", NULL, NULL, NULL,
                                              err, sizeof err) &&
                      strstr(err, "no editor"),
                  "a plugin without an editor: said so (%s)", err);
  drop(sine_t, state);
}

#endif

/* the block scribbled on: a plugin's stray write reaches it, it's mapped in the
 * plugin's process. No helper here: the answer's the wake's */
static void scribble_wake(DAW_BRIDGE *bridge) {
  atomic_store(&bridge->shm->done, atomic_load(&bridge->shm->request));
}
static int scribble_wait(DAW_BRIDGE *bridge, uint32_t seq) {
  (void)bridge, (void)seq;
  return 1;
}
static int scribble_gone(DAW_BRIDGE *bridge) {
  (void)bridge;
  return 0;
}
static const DAW_BRIDGE_OPS SCRIBBLE_OPS = {scribble_wake, scribble_wait,
                                            scribble_gone};
static DAW_BRIDGE *scribble_b;
static DAW_BRIDGE *scribble_open(void *user, const DAW_SETUP *setup,
                                 const void *data) {
  (void)user, (void)setup, (void)data;
  return scribble_b;
}

static void test_scribbled(void) {
  const size_t size = daw_bridge_shm_size(FRAMES);
  DAW_BRIDGE_SHM *shm = daw_os_aligned_alloc(64, size);

  memset(shm, 0, size);
  shm->max_block = FRAMES;
  shm->n_in = shm->n_out = 1;
  shm->in_ch[0] = shm->out_ch[0] = 2;
  DAW_BRIDGE bridge = {.shm = shm, .ops = &SCRIBBLE_OPS, .max_block = FRAMES};

  daw_bridge_take_buses(&bridge);
  atomic_store(&bridge.ready, 1);
  float *l = daw_bridge_out(shm, 0, 0);
  float *r = daw_bridge_out(shm, 0, 1);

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

  scribble_b = &bridge;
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
  DAW_PROCESS proc = {.io = io, .frames = FRAMES};

  daw_bridge_process(st, &proc);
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
