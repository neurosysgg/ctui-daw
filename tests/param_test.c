#include "daw_test.h"

#include <math.h>
#include <string.h>

#include "engine/device.h"
#include "engine/engine.h"
#include "engine/model.h"
#include "engine/plan/plan.h"
#include "rt_guard.h"

/* The parameter model (scales, a knob's travel, the text both ways), the
 * VST3-shaped process() (events at their offsets), and parameters moved
 * live through the engine. */

static const char *const MODES[] = {"low", "high", "band"};
static const DAW_PARAM_INFO CUTOFF = {1,        "cutoff", "Hz",          20.0f,
                                      18000.0f, 1000.0f,  DAW_SCALE_LOG, NULL,
                                      0,        0,        NULL};
static const DAW_PARAM_INFO MIX = {
    2, "mix", "", 0.0f, 1.0f, 0.5f, DAW_SCALE_LINEAR, NULL, 0, 0, NULL};
static const DAW_PARAM_INFO MODE = {
    3, "mode", "", 0.0f, 2.0f, 0.0f, DAW_SCALE_LIST, MODES, 0, 0, NULL};
static const DAW_PARAM_INFO TIME = {
    4, "time", "ms", 1.0f, 2000.0f, 250.0f, DAW_SCALE_LOG, NULL, 0, 0, NULL};
static const DAW_PARAM_INFO GAIN = {
    5, "gain", "dB", -60.0f, 12.0f, 0.0f, DAW_SCALE_LINEAR, NULL, 0, 0, NULL};
static const DAW_PARAM_INFO ROOT = {
    6, "root", "", 0.0f, 127.0f, 60.0f, DAW_SCALE_INT, NULL, 0, 0, NULL};
static const DAW_PARAM_INFO LOOP = {
    7, "loop", "", 0.0f, 1.0f, 0.0f, DAW_SCALE_TOGGLE, NULL, 0, 0, NULL};

static void test_norm(void) {
  DAW_TEST_ASSERT(daw_param_to_norm(&MIX, 0.25f) == 0.25 &&
                      daw_param_from_norm(&MIX, 0.75) == 0.75f,
                  "linear: the travel is the value");
  double mid = daw_param_to_norm(&CUTOFF, sqrtf(20.0f * 18000.0f));
  DAW_TEST_ASSERT(
      fabs(mid - 0.5) < 1e-6 && daw_param_from_norm(&CUTOFF, 0.0) == 20.0f &&
          fabsf(daw_param_from_norm(&CUTOFF, 1.0) - 18000.0f) < 0.01f,
      "log: the geometric middle is half way (%g)", mid);
  int ok = 1;
  for (int i = 0; i <= 100; i++) {
    float v = daw_param_from_norm(&CUTOFF, i / 100.0);
    ok &= fabs(daw_param_to_norm(&CUTOFF, v) - i / 100.0) < 1e-5;
  }
  DAW_TEST_ASSERT(ok, "log: to and from the travel, 101 points");
  DAW_TEST_ASSERT(daw_param_from_norm(&MODE, 0.6) == 1.0f &&
                      daw_param_from_norm(&MODE, 0.8) == 2.0f &&
                      daw_param_to_norm(&MODE, 1.0f) == 0.5,
                  "a list: the travel in steps");
  DAW_TEST_ASSERT(daw_param_clamp(&ROOT, 61.6f) == 62.0f &&
                      daw_param_clamp(&ROOT, 300.0f) == 127.0f &&
                      daw_param_clamp(&MIX, NAN) == 0.5f &&
                      daw_param_from_norm(&MIX, -3.0) == 0.0f,
                  "clamped, whole for an int, NaN is the default");
}

static int text_is(const DAW_PARAM_INFO *p, float v, const char *want) {
  char buf[32];
  daw_param_text(p, v, buf, sizeof(buf));
  if (strcmp(buf, want) != 0) {
    printf("  text: \"%s\", wanted \"%s\"\n", buf, want);
    return 0;
  }
  return 1;
}

static void test_text(void) {
  DAW_TEST_ASSERT(text_is(&CUTOFF, 1200.0f, "1.20 kHz") &&
                      text_is(&CUTOFF, 440.0f, "440 Hz") &&
                      text_is(&CUTOFF, 55.5f, "55.5 Hz") &&
                      text_is(&CUTOFF, 12000.0f, "12.0 kHz"),
                  "Hz: three digits, kHz from 1000");
  DAW_TEST_ASSERT(
      text_is(&TIME, 250.0f, "250 ms") && text_is(&TIME, 1500.0f, "1.50 s") &&
          text_is(&GAIN, -6.0f, "-6.0 dB") && text_is(&MIX, 0.35f, "0.35"),
      "ms and s, dB, a plain number");
  DAW_TEST_ASSERT(text_is(&MODE, 2.0f, "band") && text_is(&LOOP, 1.0f, "on") &&
                      text_is(&ROOT, 60.0f, "60"),
                  "a list's label, a toggle, an int");
  float v = 0;
  DAW_TEST_ASSERT(daw_param_parse(&CUTOFF, "1.2k", &v) && v == 1200.0f &&
                      daw_param_parse(&CUTOFF, "1.2 kHz", &v) && v == 1200.0f &&
                      daw_param_parse(&CUTOFF, "440 hz", &v) && v == 440.0f &&
                      daw_param_parse(&CUTOFF, "5", &v) && v == 20.0f,
                  "Hz back: 1.2k, 1.2 kHz, 440 hz; clamped");
  DAW_TEST_ASSERT(daw_param_parse(&TIME, "2 s", &v) && v == 2000.0f &&
                      daw_param_parse(&TIME, "40ms", &v) && v == 40.0f &&
                      daw_param_parse(&MODE, "High", &v) && v == 1.0f &&
                      daw_param_parse(&LOOP, "off", &v) && v == 0.0f &&
                      daw_param_parse(&GAIN, "-6 dB", &v) && v == -6.0f,
                  "seconds, ms, a label, a toggle, dB");
  DAW_TEST_ASSERT(!daw_param_parse(&CUTOFF, "loud", &v) &&
                      !daw_param_parse(&CUTOFF, "3 ms", &v) &&
                      !daw_param_parse(&MODE, "", &v),
                  "not a value: refused");
  const DAW_DEVICE_TYPE *svf = daw_device_type("udsp.svf");
  int ids = 1;
  for (size_t i = 0; daw_device_type_at(i); i++) {
    const DAW_DEVICE_TYPE *t = daw_device_type_at(i);
    for (uint32_t k = 0; k < t->n_params; k++) {
      ids &=
          t->params[k].id != 0 && daw_param_by_id(t, t->params[k].id) == (int)k;
      char buf[32];
      ids &= daw_param_text(&t->params[k], t->params[k].def, buf, sizeof(buf)) >
                 0 &&
             daw_param_parse(&t->params[k], buf, &v) &&
             fabsf(v - t->params[k].def) <= 0.01f * fabsf(t->params[k].def);
    }
  }
  DAW_TEST_ASSERT(svf && daw_param_index(svf, "res") == 1 && ids,
                  "every built-in parameter: an id, and its default's text "
                  "reads back");
}

/* a device's calls, in order */
static char trace[256];

static void t_param(void *st, uint32_t index, float v) {
  (void)st;
  char b[32];
  snprintf(b, sizeof(b), "p%u=%g ", index, (double)v);
  strcat(trace, b);
}

static void t_note(void *st, const DAW_NOTE_EVENT *ev) {
  (void)st;
  char b[32];
  snprintf(b, sizeof(b), "n%u%s ", ev->pitch, ev->on ? "+" : "-");
  strcat(trace, b);
}

static void t_render(void *st, float *io, uint32_t frames) {
  (void)st;
  (void)io;
  char b[32];
  snprintf(b, sizeof(b), "r%u ", frames);
  strcat(trace, b);
}

static void test_split(void) {
  static float io[64 * 2];
  const DAW_NOTE_AT notes[] = {{10, {1, 60, 1.0f, 0}}, {20, {0, 60, 0.0f, 0}}};
  const DAW_PARAM_AT params[] = {{0, 1, 0.5f}, {10, 0, 2.0f}};
  const DAW_PROCESS p = {io, 64,   notes, 2,    params, 2, NULL, NULL,
                         0,  NULL, 0,     NULL, NULL,   0, NULL};
  const DAW_SPLIT s = {t_param, t_note, t_render, NULL};
  trace[0] = '\0';
  daw_process_split(NULL, &p, &s);
  DAW_TEST_ASSERT(strcmp(trace, "p1=0.5 r10 p0=2 n60+ r10 n60- r44 ") == 0,
                  "split at each offset, changes before notes: %s", trace);
}

/* a sine through utrk.gain, its level moved live */
static void test_live_param(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TRACK *t = daw_track_add(p, "a", DAW_TRACK_MIDI, -1);
  daw_chain_add(&t->chain, "utrk.voice");
  DAW_DEVICE *g = daw_chain_add(&t->chain, "utrk.gain");
  DAW_CLIP *c = daw_clip_add(t, 0, 64 * DAW_PPQN);
  daw_clip_note(c, 0, 64 * DAW_PPQN, 69, 1.0f);
  p->length = 64 * DAW_PPQN;
  char err[128];
  DAW_ENGINE *e = daw_engine_new(48000);
  static float buf[4800 * 2];
  const int before = atomic_load(&daw_rt_violations);
  daw_engine_install(e, p, err, sizeof(err));
  daw_engine_play(e);
  daw_rt_guarded = 1;
  daw_engine_process(e, buf, 4800);
  daw_rt_guarded = 0;
  const int level = daw_param_index(g->type, "level");
  daw_device_set(g, "level", 0.0f);
  DAW_TEST_ASSERT(daw_engine_param(e, g->id, (uint32_t)level, 0.0f),
                  "a parameter command sent");
  daw_rt_guarded = 1;
  daw_engine_process(e, buf, 4800);
  daw_rt_guarded = 0;
  /* the envelope of the sine: its largest |x| per 48 frames (one
   * period at 1 kHz is 48; this is 440 Hz, ~109) */
  float early = 0, mid = 0, late = 0;
  for (int i = 0; i < 100; i++) {
    early = fmaxf(early, fabsf(buf[i * 2]));
    mid = fmaxf(mid, fabsf(buf[(400 + i) * 2]));
    late = fmaxf(late, fabsf(buf[(1000 + i) * 2]));
  }
  DAW_ENGINE_STATE st;
  daw_engine_state(e, &st);
  DAW_TEST_ASSERT(st.generation == 1 && early > 0.5f && mid > 0.05f &&
                      mid < early && late == 0.0f,
                  "level to 0 glides down in 20 ms, no new song (%.3f, "
                  "%.3f, %.3f)",
                  (double)early, (double)mid, (double)late);
  /* the next song keeps the instance at 0: nothing queued again */
  daw_engine_install(e, p, err, sizeof(err));
  daw_rt_guarded = 1;
  daw_engine_process(e, buf, 4800);
  daw_rt_guarded = 0;
  float any = 0;
  for (int i = 0; i < 4800 * 2; i++) {
    any = fmaxf(any, fabsf(buf[i]));
  }
  DAW_TEST_ASSERT(any == 0.0f, "a new song after it: still silent");
  int sent = daw_engine_param(e, g->id, 99, 1.0f) &&
             daw_engine_param(e, 424242, 0, 1.0f);
  daw_rt_guarded = 1;
  daw_engine_process(e, buf, 4800);
  daw_rt_guarded = 0;
  any = 0;
  for (int i = 0; i < 4800 * 2; i++) {
    any = fmaxf(any, fabsf(buf[i]));
  }
  DAW_TEST_ASSERT(sent && any == 0.0f,
                  "an unknown index or device: taken, and nothing moves");
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "the realtime side never allocated or locked");
  daw_engine_free(e);
  daw_project_free(p);
}

static void test_transport(void) {
  DAW_TEMPO_MAP m;
  daw_tempo_map_init(&m, daw_tempo_bpm(120000, 48000));
  daw_tempo_map_set(&m, 8 * DAW_PPQN, daw_tempo_bpm(90000, 48000), 3);
  DAW_TRANSPORT t;
  daw_transport_at(&t, &m, 48000, 24000, 1);
  DAW_TEST_ASSERT(t.beat == 1.0 && fabs(t.bpm - 120.0) < 1e-9 &&
                      t.beats_per_bar == 4 && t.playing,
                  "beat 1.0 at 24000, 120 BPM in 4/4");
  daw_transport_at(&t, &m, 48000, 192000 + 32000, 0);
  DAW_TEST_ASSERT(
      t.beat == 9.0 && fabs(t.bpm - 90.0) < 1e-9 && t.beats_per_bar == 3,
      "after the change: beat 9.0, 90 BPM in 3/4 (%g, %g)", t.beat, t.bpm);
  daw_tempo_map_fini(&m);
  const DAW_DEVICE_TYPE *d = daw_device_type("udsp.delay");
  DAW_TEST_ASSERT(d->tail && d->latency == NULL,
                  "the delay reports a tail, no latency");
}

/* m1: an event's VST3 controller number (IMidiMapping's), if it has one */
static void test_ctl_controller(void) {
  float v = 0.0f;
  const DAW_CTL_EVENT cc = {.kind = DAW_EV_CC, .number = 74, .value = 0.5f};
  const DAW_CTL_EVENT cc14 = {.kind = DAW_EV_CC14, .number = 1, .value = 0.25f};
  const DAW_CTL_EVENT bad14 = {.kind = DAW_EV_CC14, .number = 40};
  const DAW_CTL_EVENT bend = {.kind = DAW_EV_BEND, .value = -0.5f};
  const DAW_CTL_EVENT press = {.kind = DAW_EV_PRESSURE, .value = 1.0f};
  DAW_TEST_ASSERT(daw_ctl_controller(&cc, &v) == 74 && v == 0.5f,
                  "a CC its number");
  DAW_TEST_ASSERT(daw_ctl_controller(&cc14, &v) == 1 && v == 0.25f &&
                      daw_ctl_controller(&bad14, &v) == -1,
                  "a 14-bit CC its MSB's number, only 0-31");
  DAW_TEST_ASSERT(daw_ctl_controller(&bend, &v) == DAW_CTL_BEND && v == -0.5f &&
                      daw_ctl_controller(&press, &v) == DAW_CTL_PRESSURE,
                  "the bend and the pressure VST3's numbers past the CCs");
  const DAW_EV_KIND none[] = {DAW_EV_RPN, DAW_EV_NRPN, DAW_EV_POLY_PRESSURE,
                              DAW_EV_PROGRAM, DAW_EV_SYSEX};
  int all = 1;
  for (size_t i = 0; i < sizeof none / sizeof *none; i++) {
    const DAW_CTL_EVENT e = {.kind = (uint8_t)none[i]};
    all &= daw_ctl_controller(&e, &v) == -1;
  }
  DAW_TEST_ASSERT(all, "RPN, NRPN, poly pressure, programs, SysEx: none");
}

int main(void) {
  test_norm();
  test_ctl_controller();
  test_text();
  test_split();
  test_live_param();
  test_transport();
  return daw_test_summary();
}
