#define _GNU_SOURCE

#include "daw_test.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "engine/automation.h"
#include "engine/capture.h"
#include "engine/edit.h"
#include "engine/engine.h"
#include "import/project.h"
#include "io/driver.h"
#include "io/latency.h"
#include "io/recorder.h"
#include "io/wav.h"
#include "rt_guard.h"
#include "ui/arrange/arrange.h"
#include "ui/record.h"
#include "ui/roll.h"

/* Recording (d4b): the capture's ring, the engine writing the armed
 * tracks' inputs while it plays (a count-in, a loop's passes, a stop's
 * tail), every frame where it was played -- under rt_guard -- and the
 * take's segments on the timeline, the latency taken off; the writer's
 * files, and a take put on the timeline as clips (a loop's passes, a
 * punch). MIDI (d4c): the notes the engine plays live on the track
 * recorded, as heard (the pedal, a loop's end, the stop), at the ticks
 * the performer heard, then into clips (a new one, an overdub into the
 * one there, a loop's passes, a punch); step input's chords. */

#define RATE 48000
#define BEAT 24000 /* frames, 120 BPM */
#define CYCLE 256

/* the input: each frame its own number on the driver's clock, so a frame
 * out of place shows (exact in a float below 2^24) */
static float g_in[CYCLE];
static int64_t g_clock;

static void cycle(DAW_ENGINE *e) {
  static float out[CYCLE * 2];
  for (int i = 0; i < CYCLE; i++) {
    g_in[i] = (float)(g_clock + i);
  }
  const float *in[DAW_ENGINE_INPUTS] = {NULL, NULL, NULL, g_in};
  daw_engine_input(e, in, DAW_ENGINE_INPUTS);
  daw_rt_guarded = 1;
  daw_engine_process(e, out, CYCLE);
  daw_rt_guarded = 0;
  g_clock += CYCLE;
}

static DAW_ENGINE_STATE state(DAW_ENGINE *e) {
  DAW_ENGINE_STATE st;
  memset(&st, 0, sizeof st);
  daw_engine_state(e, &st);
  return st;
}

static DAW_PROJECT *project(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 64 * DAW_PPQN;
  DAW_TRACK *t = daw_track_add(p, "Vox", DAW_TRACK_AUDIO, -1);
  t->input.source = strdup("mic");
  t->slot[0] = 3;
  t->arm = 1;
  return p;
}

/* a mono lane from slot 3 */
static DAW_CAPTURE *capture(const DAW_PROJECT *p, int64_t latency,
                            uint32_t tail) {
  DAW_CAPTURE *c = daw_capture_new(1, 0);
  c->lane[0].track_id = p->tracks[0]->id;
  c->lane[0].slot[0] = 3;
  c->lane[0].latency = latency;
  c->tail = tail;
  return c;
}

/* everything the lane holds, *n frames */
static float *drain(DAW_CAPTURE *c, size_t *n) {
  float *all = malloc((size_t)DAW_CAPTURE_RING * sizeof(float));
  *n = daw_capture_read(c, 0, all, DAW_CAPTURE_RING);
  return all;
}

static void test_ring(void) {
  DAW_CAPTURE *c = daw_capture_new(1, 0);
  c->lane[0].channels = 2;
  c->lane[0].slot[0] = 0;
  c->lane[0].slot[1] = 1;
  float l[100], r[100], out[400];
  for (int i = 0; i < 100; i++) {
    l[i] = (float)i;
    r[i] = (float)-i;
  }
  const float *in[2] = {l, r};
  daw_capture_write(c, in, 100);
  size_t n = daw_capture_read(c, 0, out, 60);
  int ok = n == 60;
  for (int i = 0; i < 60 && ok; i++) {
    ok = out[2 * i] == (float)i && out[2 * i + 1] == (float)-i;
  }
  DAW_TEST_ASSERT(ok, "a stereo lane: interleaved, in order (%zu)", n);
  n = daw_capture_read(c, 0, out, 200);
  DAW_TEST_ASSERT(n == 40 && out[0] == 60.0f, "the rest after it (%zu)", n);
  /* round the ring's end: written past it, read back across */
  for (uint32_t k = 0; k < DAW_CAPTURE_RING / 100 - 1; k++) {
    daw_capture_write(c, in, 100);
    daw_capture_read(c, 0, out, 200);
  }
  daw_capture_write(c, in, 100);
  n = daw_capture_read(c, 0, out, 200);
  DAW_TEST_ASSERT(n == 100 && out[2 * 99] == 99.0f && out[2 * 99 + 1] == -99.0f,
                  "across the ring's end: whole");
  const float *none[2] = {NULL, NULL};
  c->lane[0].slot[1] = -1;
  daw_capture_write(c, none, 10);
  n = daw_capture_read(c, 0, out, 200);
  DAW_TEST_ASSERT(n == 10 && out[0] == 0.0f && out[19] == 0.0f,
                  "silent slots: zeros");
  for (uint32_t k = 0; k <= DAW_CAPTURE_RING / 100; k++) {
    daw_capture_write(c, in, 100);
  }
  DAW_TEST_ASSERT(atomic_load(&c->lane[0].lost) == 100,
                  "the ring full: a block dropped, counted (%llu)",
                  (unsigned long long)atomic_load(&c->lane[0].lost));
  daw_capture_free(c);
}

static void test_segments(void) {
  DAW_CAPTURE *c = daw_capture_new(1, 0);
  c->lane[0].latency = 100;
  c->mark[0] = (DAW_CAPTURE_MARK){0, 5000};
  c->mark[1] = (DAW_CAPTURE_MARK){1000, 2000};
  c->mark[2] = (DAW_CAPTURE_MARK){3000, 2000};
  atomic_store(&c->n_marks, 3);
  atomic_store(&c->played, 4000);
  DAW_CAPTURE_SEGMENT s[8];
  size_t n = daw_capture_segments(c, 0, 4100, s, 8);
  DAW_TEST_ASSERT(n == 3 && s[0].pos == 5000 && s[0].offset == 100 &&
                      s[0].length == 1000 && s[1].pos == 2000 &&
                      s[1].offset == 1100 && s[1].length == 2000 &&
                      s[2].offset == 3100 && s[2].length == 1000,
                  "a pass a segment, each latency frames on in the file");
  n = daw_capture_segments(c, 0, 4050, s, 8);
  DAW_TEST_ASSERT(n == 3 && s[2].length == 950,
                  "a tail cut short: the last one ends with the file");
  c->lane[0].latency = -300;
  n = daw_capture_segments(c, 0, 4000, s, 8);
  DAW_TEST_ASSERT(n == 3 && s[0].pos == 5300 && s[0].offset == 0 &&
                      s[0].length == 700 && s[1].offset == 700,
                  "a negative offset: the first frames before the file "
                  "dropped");
  daw_capture_free(c);
}

static void test_take(void) {
  DAW_PROJECT *p = project();
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_install(e, p, err, sizeof err);
  int before = atomic_load(&daw_rt_violations);
  cycle(e);
  DAW_CAPTURE *c = capture(p, 300, 500);
  daw_engine_record(e, c);
  for (int i = 0; i < 4; i++) {
    cycle(e);
  }
  DAW_TEST_ASSERT(atomic_load(&c->lane[0].written) == 0 && !state(e).recording,
                  "handed over, stopped: nothing written yet");
  daw_engine_locate(e, 2 * DAW_PPQN); /* beat 3: frame 48000 */
  daw_engine_play(e);
  const int64_t t0 = g_clock;
  for (int i = 0; i < 40; i++) {
    cycle(e);
  }
  DAW_ENGINE_STATE st = state(e);
  DAW_TEST_ASSERT(st.recording && st.rec_from == 2 * BEAT,
                  "playing: recording from beat 3 (%lld)",
                  (long long)st.rec_from);
  daw_engine_stop(e);
  for (int i = 0; i < 4; i++) {
    cycle(e);
  }
  DAW_TEST_ASSERT(atomic_load(&c->done) && !state(e).recording,
                  "stopped: done after its tail");
  size_t n;
  float *all = drain(c, &n);
  int ok = n == 40 * CYCLE + 500;
  for (size_t j = 0; j < n && ok; j++) {
    ok = all[j] == (float)(t0 + (int64_t)j);
  }
  DAW_TEST_ASSERT(ok,
                  "every frame from the play on, in order, the tail's 500 "
                  "after (%zu frames)",
                  n);
  DAW_CAPTURE_SEGMENT s[4];
  size_t ns = daw_capture_segments(c, 0, (int64_t)n, s, 4);
  DAW_TEST_ASSERT(ns == 1 && s[0].pos == 2 * BEAT && s[0].offset == 300 &&
                      s[0].length == 40 * CYCLE,
                  "one segment: beat 3 on, 300 frames into the file");
  free(all);
  daw_capture_free(c);

  /* taken back while playing: its tail, the transport playing on */
  daw_engine_play(e);
  c = capture(p, 0, 100);
  daw_engine_record(e, c);
  for (int i = 0; i < 3; i++) {
    cycle(e);
  }
  daw_engine_record(e, NULL);
  cycle(e);
  DAW_TEST_ASSERT(atomic_load(&c->done) &&
                      atomic_load(&c->lane[0].written) == 3 * CYCLE + 100 &&
                      state(e).playing,
                  "punched out by hand: done after the tail, still playing");
  daw_capture_free(c);

  /* handed over and taken back before it ran: done at once */
  daw_engine_stop(e);
  c = capture(p, 0, 100);
  daw_engine_record(e, c);
  cycle(e);
  daw_engine_record(e, NULL);
  cycle(e);
  DAW_TEST_ASSERT(atomic_load(&c->done) && atomic_load(&c->n_marks) == 0,
                  "never played: done, empty");
  daw_capture_free(c);
  c = capture(p, 0, 100);
  daw_engine_record(e, c);
  daw_engine_play_count(e, 1);
  cycle(e);
  daw_engine_stop(e);
  cycle(e);
  DAW_TEST_ASSERT(atomic_load(&c->done) && atomic_load(&c->n_marks) == 0 &&
                      !state(e).counting,
                  "stopped in the count-in: done, empty");
  daw_capture_free(c);
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "nothing allocated or locked in the cycle");
  daw_engine_free(e);
  daw_project_free(p);
}

static void test_loop(void) {
  DAW_PROJECT *p = project();
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_install(e, p, err, sizeof err);
  /* a loop over beats 2-3 (frames 24000-48000), from beat 1 */
  daw_engine_loop(e, 1, DAW_PPQN, 2 * DAW_PPQN);
  DAW_CAPTURE *c = capture(p, 0, 0);
  daw_engine_record(e, c);
  daw_engine_play(e);
  const int64_t t0 = g_clock;
  const int cycles = (BEAT + 3 * BEAT) / CYCLE + 10; /* past three passes */
  for (int i = 0; i < cycles; i++) {
    cycle(e);
  }
  daw_engine_stop(e);
  cycle(e);
  size_t n;
  float *all = drain(c, &n);
  DAW_CAPTURE_SEGMENT s[8];
  size_t ns = daw_capture_segments(c, 0, (int64_t)n, s, 8);
  int ok = ns == 4 && s[0].pos == 0 && s[0].length == 2 * BEAT;
  for (size_t k = 1; k < ns && ok; k++) {
    ok = s[k].pos == BEAT && s[k].offset == s[k - 1].offset + s[k - 1].length;
  }
  ok = ok && s[1].length == BEAT && s[2].length == BEAT &&
       s[3].length == (int64_t)cycles * CYCLE - 4 * BEAT;
  DAW_TEST_ASSERT(ok,
                  "a segment from the start to the loop's end, then one a "
                  "pass from the loop's start (%zu)",
                  ns);
  DAW_TEST_ASSERT(n == (size_t)cycles * CYCLE &&
                      all[n - 1] == (float)(t0 + (int64_t)n - 1),
                  "the file whole across the passes, no tail (%zu)", n);
  free(all);
  daw_capture_free(c);
  daw_engine_free(e);
  daw_project_free(p);
}

static void test_count_in(void) {
  DAW_PROJECT *p = project();
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_install(e, p, err, sizeof err);
  DAW_CAPTURE *c = capture(p, 0, 0);
  daw_engine_record(e, c);
  daw_engine_play_count(e, 1); /* a bar of 4/4 at 120: 96000 frames */
  const int64_t t0 = g_clock;
  cycle(e);
  DAW_ENGINE_STATE st = state(e);
  DAW_TEST_ASSERT(
      st.playing && st.counting == 4 && st.frame == 0 && !st.recording,
      "counting in: four beats to go, the playhead still (%u)", st.counting);
  while (g_clock - t0 < 4 * BEAT - CYCLE) {
    cycle(e);
  }
  st = state(e);
  DAW_TEST_ASSERT(st.counting == 1 && st.frame == 0 &&
                      atomic_load(&c->lane[0].written) == 0,
                  "the last beat: nothing recorded yet");
  for (int i = 0; i < 10; i++) {
    cycle(e);
  }
  st = state(e);
  DAW_TEST_ASSERT(!st.counting && st.recording &&
                      st.frame == g_clock - t0 - 4 * BEAT,
                  "past it: rolling and recording from the start (%lld)",
                  (long long)st.frame);
  daw_engine_stop(e);
  cycle(e);
  size_t n;
  float *all = drain(c, &n);
  DAW_TEST_ASSERT(n > 0 && all[0] == (float)(t0 + 4 * BEAT),
                  "its first frame the count-in's end (%.0f)",
                  n ? (double)all[0] : -1.0);
  free(all);
  daw_capture_free(c);
  daw_engine_free(e);
  daw_project_free(p);
}

/* `ctui-daw latency`'s measure over a loop of its own: what goes out
 * comes back delay frames later (an interface's filters smear it, a
 * little noise under it) */
static DAW_LATENCY_RESULT loop_back(int64_t delay, int cabled) {
  DAW_LATENCY m;
  daw_latency_init(&m, RATE, 8);
  atomic_store(&m.go, 1);
  static float line[RATE * 8], out[CYCLE * 2], in[CYCLE];
  memset(line, 0, sizeof line);
  uint32_t noise = 1;
  int64_t t = 0;
  daw_rt_guarded = 1;
  while (!atomic_load(&m.done)) {
    for (int i = 0; i < CYCLE; i++) {
      noise = noise * 1664525u + 1013904223u;
      const float hiss = ((float)(noise >> 9) / 8388608.0f - 0.5f) * 2e-3f;
      in[i] = cabled && t + i >= delay
                  ? 0.6f * line[t + i - delay] +
                        0.3f * (t + i > delay ? line[t + i - delay - 1] : 0) +
                        hiss
                  : hiss;
    }
    daw_latency_cycle(&m, out, CYCLE, in);
    for (int i = 0; i < CYCLE && t + i < (int64_t)(sizeof line / sizeof *line);
         i++) {
      line[t + i] = out[2 * i];
    }
    t += CYCLE;
  }
  daw_rt_guarded = 0;
  DAW_LATENCY_RESULT r = daw_latency_result(&m);
  daw_latency_fini(&m);
  return r;
}

static void test_latency(void) {
  int before = atomic_load(&daw_rt_violations);
  DAW_LATENCY_RESULT r = loop_back(1234, 1);
  DAW_TEST_ASSERT(r.heard == 8 && r.frames == 1234 && r.spread == 0,
                  "a loop 1234 frames long: every click found there (%u: "
                  "%lld, spread %lld)",
                  r.heard, (long long)r.frames, (long long)r.spread);
  r = loop_back(0, 0);
  DAW_TEST_ASSERT(r.heard == 0, "nothing cabled: no click heard (%u)", r.heard);
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "its cycle allocates nothing");
}

static char dir[] = "/tmp/daw-record-XXXXXX";

static void test_ui_capture(void) {
  DAW_PROJECT *p = project();
  DAW_TRACK *st = daw_track_add(p, "Gtr", DAW_TRACK_AUDIO, -1);
  st->input.source = strdup("box");
  st->input.channels = 2;
  st->slot[0] = 5;
  st->slot[1] = 6;
  st->arm = 1;
  DAW_TRACK *off = daw_track_add(p, "Off", DAW_TRACK_AUDIO, -1);
  off->input.source = strdup("box");
  off->slot[0] = 7;
  daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1)->arm = 1;
  int64_t lat[DAW_CAPTURE_LANES] = {0};
  lat[3] = 700;
  lat[5] = 900;
  uint32_t armed;
  DAW_CAPTURE *c = daw_ui_capture(p, lat, 1200, NULL, 0, 0, &armed);
  DAW_TEST_ASSERT(c && armed == 2 && c->n_lanes == 2 && c->tail == 1200,
                  "the armed audio tracks a lane each (%u)", armed);
  DAW_TEST_ASSERT(c && c->lane[0].track_id == p->tracks[0]->id &&
                      c->lane[0].channels == 1 && c->lane[0].slot[1] == -1 &&
                      c->lane[0].latency == 700 && c->lane[1].channels == 2 &&
                      c->lane[1].slot[0] == 5 && c->lane[1].slot[1] == 6 &&
                      c->lane[1].latency == 900,
                  "mono and stereo as their inputs, each its slot's latency");
  DAW_TEST_ASSERT(c && !c->notes && !c->n_midi, "no MIDI asked: none");
  daw_capture_free(c);
  p->tracks[0]->arm = st->arm = 0;
  DAW_TEST_ASSERT(!daw_ui_capture(p, lat, 0, NULL, 0, 0, &armed) && armed == 0,
                  "nothing armed: no capture");
  const uint32_t mid = p->tracks[3]->id;
  c = daw_ui_capture(p, lat, 0, &mid, 1, 256, &armed);
  DAW_TEST_ASSERT(c && c->n_lanes == 0 && c->notes && c->n_midi == 1 &&
                      c->midi_track[0] == p->tracks[3]->id &&
                      c->midi_latency == 256,
                  "a MIDI track alone: no lanes, room for its notes");
  daw_capture_free(c);
  daw_project_free(p);

  char path[512];
  DAW_TEST_ASSERT(daw_ui_take_path(dir, "1 Au/dio", path, sizeof path) &&
                      strstr(path, "/1 Au-dio 1.wav"),
                  "a take's file: its track's name, 1 (%s)", path);
  FILE *f = fopen(path, "w");
  if (f) {
    fclose(f);
  }
  DAW_TEST_ASSERT(daw_ui_take_path(dir, "1 Au/dio", path, sizeof path) &&
                      strstr(path, "/1 Au-dio 2.wav"),
                  "then 2 (%s)", path);
}

/* the engine to the writer to the file: every frame there */
static void test_recorder(void) {
  DAW_PROJECT *p = project();
  char err[256];
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_install(e, p, err, sizeof err);
  DAW_RECORDER *r = daw_recorder_new();
  DAW_CAPTURE *c = capture(p, 0, 256);
  char path[512];
  snprintf(path, sizeof path, "%s/take.wav", dir);
  const char *paths[1] = {path};
  DAW_TAKE *t = daw_recorder_add(r, c, paths, RATE, err, sizeof err);
  DAW_TEST_ASSERT(t != NULL, "a take begun (%s)", t ? "" : err);
  daw_engine_record(e, c);
  daw_engine_play(e);
  const int64_t t0 = g_clock;
  /* longer than the ring: the writer keeps up */
  const int cycles = (int)(DAW_CAPTURE_RING / CYCLE) * 2;
  for (int i = 0; i < cycles; i++) {
    cycle(e);
    if (i % 64 == 0) {
      daw_recorder_pump(r);
    }
  }
  DAW_TEST_ASSERT(!daw_recorder_collect(r), "playing: not finished");
  daw_engine_stop(e);
  cycle(e);
  daw_recorder_pump(r);
  DAW_TAKE *got = daw_recorder_collect(r);
  const int64_t want = (int64_t)cycles * CYCLE + 256;
  DAW_TEST_ASSERT(got == t && got && !got->failed && got->frames[0] == want &&
                      atomic_load(&c->lane[0].lost) == 0,
                  "stopped: finished, every frame written, none lost (%lld)",
                  got ? (long long)got->frames[0] : -1LL);
  float *frames = NULL;
  uint32_t n = 0, rate = 0, ch = 0;
  int ok = daw_wav_load(path, &frames, &n, &rate, &ch, err, sizeof err) &&
           n == want && rate == RATE && ch == 1;
  for (uint32_t j = 0; ok && j < n; j++) {
    ok = frames[j] == (float)(t0 + j);
  }
  DAW_TEST_ASSERT(ok, "the file: 32-bit float, mono, the input to the frame");
  free(frames);
  daw_take_free(got);
  daw_recorder_free(r);
  daw_engine_free(e);
  daw_project_free(p);
}

static void on_cycle(void *user, float *out, uint32_t frames,
                     const DAW_DRIVER_CYCLE *c) {
  daw_engine_input(user, c->in, DAW_DRIVER_INPUTS);
  daw_engine_process(user, out, frames);
}

static void nap(int ms) {
  struct timespec ts = {0, ms * 1000000L};
  nanosleep(&ts, NULL);
}

/* live: the null driver's thread recording, the recorder's writing, the
 * UI's collecting (TSAN's case) */
static void test_threads(void) {
  DAW_PROJECT *p = project();
  char err[256];
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_install(e, p, err, sizeof err);
  DAW_RECORDER *r = daw_recorder_new();
  daw_recorder_start(r);
  DAW_DRIVER_CONFIG cfg = {"test", RATE, 64, on_cycle, e, 0};
  DAW_DRIVER *d = daw_driver_open("null", &cfg, err, sizeof err);
  daw_driver_active(d, 1);
  DAW_CAPTURE *c = capture(p, 0, 64);
  char path[512];
  snprintf(path, sizeof path, "%s/live.wav", dir);
  const char *paths[1] = {path};
  DAW_TAKE *t = daw_recorder_add(r, c, paths, RATE, err, sizeof err);
  daw_engine_record(e, c);
  daw_engine_play(e);
  nap(300);
  daw_engine_stop(e);
  DAW_TAKE *got = NULL;
  for (int i = 0; i < 200 && !got; i++) {
    nap(5);
    got = daw_recorder_collect(r);
  }
  daw_driver_close(d);
  DAW_TEST_ASSERT(got == t && got && got->frames[0] > RATE / 10 &&
                      got->frames[0] ==
                          (int64_t)atomic_load(&c->lane[0].written) &&
                      !atomic_load(&c->lane[0].lost),
                  "the threads: a take written whole (%lld frames)",
                  got ? (long long)got->frames[0] : -1LL);
  daw_take_free(got);
  daw_recorder_free(r);
  daw_engine_free(e);
  daw_project_free(p);
}

static void test_place(void) {
  DAW_PROJECT *p = project();
  DAW_TRACK *t = p->tracks[0];
  DAW_HISTORY *h = daw_history_new(p, 10);
  float *fr = calloc(10 * RATE, sizeof(float));
  DAW_SAMPLE *s = daw_sample_add(p, "take.wav", fr, 10 * RATE, RATE, 1);
  s->total = 10 * RATE;
  /* a loop over beats 2-3 recorded from beat 1: the start to the loop's
   * end, then two passes and a bit -- the last pass over the earlier */
  const DAW_CAPTURE_SEGMENT seg[4] = {{0, 300, 2 * BEAT},
                                      {BEAT, 300 + 2 * BEAT, BEAT},
                                      {BEAT, 300 + 3 * BEAT, BEAT},
                                      {BEAT, 300 + 4 * BEAT, BEAT / 2}};
  daw_edit_begin(h, "Record", 0);
  int made = daw_ui_take_place(h, p, t, s, seg, 4, NULL, NULL);
  daw_edit_end(h);
  DAW_TEST_ASSERT(made == 4, "a clip a segment (%d)", made);
  int at0 = daw_arr_clip_at(t, 0), at1 = daw_arr_clip_at(t, DAW_PPQN),
      at2 = daw_arr_clip_at(t, DAW_PPQN + DAW_PPQN / 2 + 1);
  const DAW_CLIP *a = at0 >= 0 ? t->clips[at0] : NULL;
  const DAW_CLIP *b = at1 >= 0 ? t->clips[at1] : NULL;
  const DAW_CLIP *d = at2 >= 0 ? t->clips[at2] : NULL;
  DAW_TEST_ASSERT(a && a->start == 0 && a->length == DAW_PPQN &&
                      a->offset == 300,
                  "beat 1: the first pass's start, cut where the passes "
                  "begin");
  DAW_TEST_ASSERT(b && b->start == DAW_PPQN && b->length == DAW_PPQN / 2 &&
                      b->offset == 300 + 4 * BEAT,
                  "beat 2's first half: the last pass (%lld)",
                  b ? (long long)b->offset : -1LL);
  DAW_TEST_ASSERT(d && d->offset == 300 + 3 * BEAT + BEAT / 2 &&
                      t->n_clips == 3,
                  "its second half: the pass before, in its place (%zu "
                  "clips)",
                  t->n_clips);
  daw_history_undo(h);
  DAW_TEST_ASSERT(t->n_clips == 0, "one undo takes it all back");

  const int64_t punch[2] = {DAW_PPQN / 2, DAW_PPQN + DAW_PPQN / 4};
  const DAW_CAPTURE_SEGMENT one = {0, 300, 4 * BEAT};
  daw_edit_begin(h, "Record", 0);
  int64_t span[2] = {INT64_MAX, INT64_MIN};
  made = daw_ui_take_place(h, p, t, s, &one, 1, punch, span);
  daw_edit_end(h);
  DAW_TEST_ASSERT(made == 1 && t->n_clips == 1 &&
                      t->clips[0]->start == punch[0] &&
                      t->clips[0]->length == punch[1] - punch[0] &&
                      t->clips[0]->offset == 300 + BEAT / 2,
                  "punched: only the brace, its frames from there");
  DAW_TEST_ASSERT(span[0] == punch[0] && span[1] == punch[1],
                  "the span placed: the brace");
  daw_history_free(h);
  daw_project_free(p);
}

/* --- MIDI (d4c) ----------------------------------------------------------- */

#define MLAT 250 /* frames: the out latency, 10 ticks at 120 BPM */

static DAW_CAPTURE *midi_capture(uint32_t track) {
  DAW_CAPTURE *c = daw_capture_new(0, 1);
  c->midi_track[0] = track;
  c->n_midi = 1;
  c->midi_latency = MLAT;
  return c;
}

static void midi(DAW_ENGINE *e, uint8_t kind, uint8_t data1, float value,
                 uint32_t offset) {
  DAW_MIDI_EVENT ev = {offset, kind, 0, data1, value, 0, 0, NULL};
  daw_engine_midi(e, &ev, 1);
}

static void cycles(DAW_ENGINE *e, int n) {
  for (int i = 0; i < n; i++) {
    cycle(e);
  }
}

/* the capture's notes against what's expected: on, pitch, tick */
static int notes_are(const DAW_CAPTURE *c, const int64_t (*want)[3],
                     uint32_t n) {
  if (atomic_load(&c->n_notes) != n) {
    return 0;
  }
  for (uint32_t i = 0; i < n; i++) {
    if (c->notes[i].on != want[i][0] || c->notes[i].pitch != want[i][1] ||
        c->notes[i].tick != want[i][2]) {
      return 0;
    }
  }
  return 1;
}

static void dump_notes(const DAW_CAPTURE *c) {
  for (uint32_t i = 0; i < atomic_load(&c->n_notes); i++) {
    fprintf(stderr, "  %s %u @%lld\n", c->notes[i].on ? "on " : "off",
            c->notes[i].pitch, (long long)c->notes[i].tick);
  }
}

static void test_midi_engine(void) {
  DAW_PROJECT *p = project();
  DAW_TRACK *keys = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  const DAW_TEMPO_MAP *m = &p->tempo;
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_install(e, p, err, sizeof err);
  daw_engine_midi_track(e, keys->id);
  int before = atomic_load(&daw_rt_violations);
  DAW_CAPTURE *c = midi_capture(keys->id);
  daw_engine_record(e, c);
  daw_engine_play(e);
  cycles(e, 10);
  midi(e, DAW_MIDI_NOTE_ON, 60, 0.5f, 100); /* frame 2660 */
  cycles(e, 10);
  midi(e, DAW_MIDI_NOTE_OFF, 60, 0.0f, 0); /* 5120 */
  midi(e, DAW_MIDI_CC, 74, 0.5f, 0);       /* m2: a controller, 5120 too */
  midi(e, DAW_MIDI_BEND, 0, -0.5f, 0);     /* ... a bend */
  midi(e, DAW_MIDI_CC, 99, 9 / 127.0f, 0); /* ... NRPN 9:82, 64 then 5 */
  midi(e, DAW_MIDI_CC, 98, 82 / 127.0f, 0);
  midi(e, DAW_MIDI_CC, 6, 64 / 127.0f, 0);
  midi(e, DAW_MIDI_CC, 38, 5 / 127.0f, 0);
  cycles(e, 10);
  midi(e, DAW_MIDI_CC, DAW_MIDI_CC_SUSTAIN, 1.0f, 0);
  cycle(e);
  midi(e, DAW_MIDI_NOTE_ON, 62, 0.7f, 10); /* 7946 */
  cycle(e);
  midi(e, DAW_MIDI_NOTE_OFF, 62, 0.0f, 5); /* held by the pedal */
  cycles(e, 8);
  midi(e, DAW_MIDI_CC, DAW_MIDI_CC_SUSTAIN, 0.0f, 50); /* 10290 */
  cycles(e, 10);
  /* the keyboard, and a note on another track */
  daw_engine_note(e, keys->id, (DAW_NOTE_EVENT){1, 64, 0.8f, 0}); /* 12800 */
  daw_engine_note(e, p->tracks[0]->id, (DAW_NOTE_EVENT){1, 40, 0.8f, 0});
  cycles(e, 2);
  daw_engine_note(e, keys->id, (DAW_NOTE_EVENT){0, 64, 0.0f, 0}); /* 13312 */
  cycles(e, 8);
  midi(e, DAW_MIDI_NOTE_ON, 67, 1.0f, 0); /* 15360, held to the stop */
  cycles(e, 10);
  daw_engine_stop(e); /* 17920 */
  cycles(e, 2);
  const int64_t want[][3] = {
      {1, 60, daw_tempo_map_tick(m, 2660 - MLAT)},
      {0, 60, daw_tempo_map_tick(m, 5120 - MLAT)},
      {1, 62, daw_tempo_map_tick(m, 7946 - MLAT)},
      {0, 62, daw_tempo_map_tick(m, 10290 - MLAT)},
      {1, 64, daw_tempo_map_tick(m, 12800 - MLAT)},
      {0, 64, daw_tempo_map_tick(m, 13312 - MLAT)},
      {1, 67, daw_tempo_map_tick(m, 15360 - MLAT)},
      {0, 67, daw_tempo_map_tick(m, 17920)},
  };
  int ok = notes_are(c, want, 8);
  if (!ok) {
    dump_notes(c);
  }
  DAW_TEST_ASSERT(ok, "the notes as heard, the latency back: the pedal's "
                      "release ends one, the keyboard's count, another track's "
                      "don't, the stop ends the last");
  DAW_TEST_ASSERT(atomic_load(&c->done) && c->notes[0].velocity == 0.5f &&
                      c->notes[4].velocity == 0.8f,
                  "done; the velocities kept");
  const int64_t at = daw_tempo_map_tick(m, 5120 - MLAT);
  DAW_TEST_ASSERT(
      atomic_load(&c->n_ctls) == 4 && c->ctls[0].tick == at &&
          c->ctls[0].kind == DAW_EV_CC && c->ctls[0].number == 74 &&
          c->ctls[0].value == 0.5f && c->ctls[1].tick == at &&
          c->ctls[1].kind == DAW_EV_BEND && c->ctls[1].value == 0.25f &&
          c->ctls[2].kind == DAW_EV_NRPN && c->ctls[2].number == 1234 &&
          c->ctls[2].value == 8192.0f / 16383.0f && c->ctls[3].number == 1234 &&
          c->ctls[3].value == 8197.0f / 16383.0f,
      "m2: CC 74 and the bend as heard (the bend as its lane "
      "holds it), NRPN 1234's MSB then its whole value -- its "
      "number's CCs and the pedal not among them (%u)",
      atomic_load(&c->n_ctls));
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "recorded without allocating or locking");
  daw_capture_free(c);

  /* a loop over beats 2-3 (frames 24000-48000) from beat 2 */
  daw_engine_locate(e, DAW_PPQN);
  daw_engine_loop(e, 1, DAW_PPQN, 2 * DAW_PPQN);
  c = midi_capture(keys->id);
  daw_engine_record(e, c);
  daw_engine_play(e);
  cycles(e, 60);
  midi(e, DAW_MIDI_NOTE_ON, 72, 0.6f, 0); /* 39360, held over the end */
  cycles(e, 34);
  midi(e, DAW_MIDI_NOTE_ON, 70, 0.6f, 0); /* 24064: early, held to here */
  cycle(e);
  midi(e, DAW_MIDI_NOTE_OFF, 70, 0.0f, 0); /* 24320 */
  cycles(e, 5);
  midi(e, DAW_MIDI_NOTE_OFF, 72, 0.0f, 0); /* 25600 */
  cycle(e);
  daw_engine_stop(e);
  cycle(e);
  const int64_t loop[][3] = {
      {1, 72, daw_tempo_map_tick(m, 39360 - MLAT)},
      {0, 72, 2 * DAW_PPQN},
      {1, 72, DAW_PPQN},
      {1, 70, DAW_PPQN},
      {0, 70, daw_tempo_map_tick(m, 24320 - MLAT)},
      {0, 72, daw_tempo_map_tick(m, 25600 - MLAT)},
  };
  ok = notes_are(c, loop, 6);
  if (!ok) {
    dump_notes(c);
  }
  DAW_TEST_ASSERT(ok, "a note held over the loop's end ended there and struck "
                      "again at its start; one played early in a pass not "
                      "before it");
  DAW_TEST_ASSERT(c->notes[0].pass == 0 && c->notes[1].pass == 0 &&
                      c->notes[2].pass == 1 && c->notes[5].pass == 1,
                  "each note its pass: the cut off the first's, the rest "
                  "the second's");
  daw_capture_free(c);
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "nothing allocated or locked in the cycle");
  daw_engine_free(e);
  daw_project_free(p);
}

/* a take by hand: marks (file frame, timeline frame) and notes (on,
 * pitch, tick) */
static DAW_CAPTURE *take(uint32_t track, const int64_t (*marks)[2], uint32_t nm,
                         int64_t played, const int64_t (*notes)[3],
                         uint32_t nn) {
  DAW_CAPTURE *c = daw_capture_new(0, 1);
  c->midi_track[0] = track;
  c->n_midi = 1;
  for (uint32_t i = 0; i < nm; i++) {
    c->mark[i] = (DAW_CAPTURE_MARK){(uint64_t)marks[i][0], marks[i][1]};
  }
  atomic_store(&c->n_marks, nm);
  atomic_store(&c->played, (uint64_t)played);
  for (uint32_t i = 0; i < nn; i++) {
    daw_capture_note(c, 0, notes[i][2], (int)notes[i][0], (uint8_t)notes[i][1],
                     0.5f);
  }
  atomic_store(&c->done, 1);
  return c;
}

/* m2: a take's controllers into the clip they fall in, as held points --
 * a lane's recorded stretch replacing what it had there, the rest kept;
 * a bend as the lane holds it; one undo with the notes */
static void test_midi_ctls(void) {
  DAW_PROJECT *p = project();
  DAW_TRACK *t = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  DAW_HISTORY *h = daw_history_new(p, 10);
  const int64_t Q = DAW_PPQN;
  DAW_CLIP *cl = daw_clip_add(t, 0, 4 * Q);
  daw_clip_ctl_add(cl, DAW_EV_CC, 74, 0, 0.1f);      /* before: kept */
  daw_clip_ctl_add(cl, DAW_EV_CC, 74, Q + 10, 0.9f); /* inside: replaced */
  daw_clip_ctl_add(cl, DAW_EV_CC, 74, 3 * Q, 0.3f);  /* after: kept */
  const int64_t m1[][2] = {{0, 0}};
  const int64_t n1[][3] = {{1, 60, Q / 2}, {0, 60, Q}};
  DAW_CAPTURE *c = take(t->id, m1, 1, 4 * BEAT, n1, 2);
  daw_capture_ctl(c, 0, Q, DAW_EV_CC, 74, 0.25f);
  daw_capture_ctl(c, 0, Q + Q / 2, DAW_EV_CC, 74, 0.5f);
  daw_capture_ctl(c, 0, 2 * Q, DAW_EV_CC, 74, 0.75f);
  daw_capture_ctl(c, 0, Q, DAW_EV_BEND, 0, 0.5f);
  daw_capture_ctl(c, 0, 9 * Q, DAW_EV_CC, 1, 1.0f); /* past every clip */
  char terr[128];
  char *before = daw_project_text(p, NULL, terr, sizeof terr);
  daw_edit_begin(h, "Record", 0);
  const int n = daw_ui_take_notes(h, p, t, c, NULL, NULL);
  daw_edit_end(h);
  size_t f74, fb, f1;
  const size_t n74 = daw_clip_ctl_lane(cl, DAW_EV_CC, 74, &f74);
  const size_t nb = daw_clip_ctl_lane(cl, DAW_EV_BEND, 0, &fb);
  DAW_TEST_ASSERT(
      n == 5 && n74 == 5 && cl->ctls[f74].tick == 0 &&
          cl->ctls[f74 + 1].tick == Q && cl->ctls[f74 + 1].value == 0.25f &&
          cl->ctls[f74 + 1].shape == DAW_AUTO_HOLD &&
          cl->ctls[f74 + 3].tick == 2 * Q && cl->ctls[f74 + 4].tick == 3 * Q,
      "CC 74: the take's three held over beat 2-3 (the 0.9 there "
      "gone), the points either side kept (%d, %zu)",
      n, n74);
  DAW_TEST_ASSERT(nb == 1 && cl->ctls[fb].value == 0.5f &&
                      daw_clip_ctl_lane(cl, DAW_EV_CC, 1, &f1) == 0,
                  "the bend its lane; past every clip: not kept");
  daw_history_undo(h);
  char *undone = daw_project_text(p, NULL, terr, sizeof terr);
  DAW_TEST_ASSERT(before && undone && !strcmp(before, undone),
                  "one undo: the notes and the lanes as they were");
  free(before);
  free(undone);
  daw_capture_free(c);
  daw_history_free(h);
  daw_project_free(p);
}

static void test_midi_place(void) {
  DAW_PROJECT *p = project();
  DAW_TRACK *t = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  DAW_HISTORY *h = daw_history_new(p, 10);
  const int64_t Q = DAW_PPQN;
  /* beats 1-4 played, two notes */
  const int64_t m1[][2] = {{0, 0}};
  const int64_t n1[][3] = {
      {1, 60, Q / 2}, {0, 60, Q}, {1, 64, 2 * Q}, {0, 64, 3 * Q}};
  DAW_CAPTURE *c = take(t->id, m1, 1, 4 * BEAT, n1, 4);
  int64_t span[2] = {INT64_MAX, INT64_MIN};
  daw_edit_begin(h, "Record", 0);
  int n = daw_ui_take_notes(h, p, t, c, NULL, span);
  daw_edit_end(h);
  DAW_TEST_ASSERT(n == 2 && t->n_clips == 1 && t->clips[0]->start == 0 &&
                      t->clips[0]->length == 4 * Q && t->clips[0]->n_notes == 2,
                  "a clip across what was played, the notes in it (%d)", n);
  DAW_TEST_ASSERT(t->n_clips == 1 && t->clips[0]->notes[0].start == Q / 2 &&
                      t->clips[0]->notes[0].length == Q / 2 &&
                      t->clips[0]->notes[1].start == 2 * Q && span[0] == 0 &&
                      span[1] == 4 * Q,
                  "where they were played, as long; the span the clip");
  daw_capture_free(c);

  /* again over beats 3-6: the first two into the clip there (overdub),
   * a clip made for the rest */
  const int64_t m2[][2] = {{0, 2 * BEAT}};
  const int64_t n2[][3] = {{1, 60, 2 * Q},
                           {0, 60, 2 * Q + Q / 2},
                           {1, 67, 5 * Q},
                           {0, 67, 5 * Q + 10}};
  c = take(t->id, m2, 1, 4 * BEAT, n2, 4);
  daw_edit_begin(h, "Record", 0);
  n = daw_ui_take_notes(h, p, t, c, NULL, NULL);
  daw_edit_end(h);
  const int i0 = daw_arr_clip_at(t, 0), i1 = daw_arr_clip_at(t, 5 * Q);
  DAW_TEST_ASSERT(
      n == 2 && t->n_clips == 2 && i0 >= 0 && i1 >= 0 &&
          t->clips[i0]->n_notes == 3 && t->clips[i1]->start == 4 * Q &&
          t->clips[i1]->length == 2 * Q && t->clips[i1]->n_notes == 1,
      "overdubbed into the clip there, a clip made after it "
      "(%zu clips)",
      t->n_clips);
  daw_capture_free(c);
  daw_history_undo(h);
  daw_history_undo(h);
  DAW_TEST_ASSERT(t->n_clips == 0, "each take one undo");

  /* a loop over beats 2-3, from beat 1, three passes: one clip, every
   * pass's notes in it */
  const int64_t m3[][2] = {{0, 0}, {2 * BEAT, BEAT}, {3 * BEAT, BEAT}};
  const int64_t n3[][3] = {{1, 60, Q / 4},     {0, 60, Q / 2},
                           {1, 62, Q + 10},    {0, 62, Q + 100},
                           {1, 64, Q + Q / 2}, {0, 64, 2 * Q - 1}};
  c = take(t->id, m3, 3, 4 * BEAT, n3, 6);
  daw_edit_begin(h, "Record", 0);
  n = daw_ui_take_notes(h, p, t, c, NULL, NULL);
  daw_edit_end(h);
  DAW_TEST_ASSERT(n == 3 && t->n_clips == 1 && t->clips[0]->start == 0 &&
                      t->clips[0]->length == 2 * Q && t->clips[0]->n_notes == 3,
                  "a loop's passes: one clip, all their notes");
  daw_capture_free(c);
  daw_history_undo(h);

  /* punched on beats 2-3: only what starts inside, ended at its end */
  const int64_t punch[2] = {Q, 2 * Q};
  const int64_t n4[][3] = {
      {1, 60, Q / 2}, {0, 60, Q + 5}, {1, 62, Q + Q / 2}, {0, 62, 3 * Q}};
  c = take(t->id, m1, 1, 4 * BEAT, n4, 4);
  daw_edit_begin(h, "Record", 0);
  n = daw_ui_take_notes(h, p, t, c, punch, NULL);
  daw_edit_end(h);
  DAW_TEST_ASSERT(n == 1 && t->n_clips == 1 && t->clips[0]->start == Q &&
                      t->clips[0]->length == Q &&
                      t->clips[0]->notes[0].start == Q / 2 &&
                      t->clips[0]->notes[0].length == Q / 2,
                  "punched: the brace's clip, its note cut at its end");
  daw_capture_free(c);
  daw_history_undo(h);

  /* nothing played: no clip */
  c = take(t->id, m1, 1, 4 * BEAT, NULL, 0);
  daw_edit_begin(h, "Record", 0);
  n = daw_ui_take_notes(h, p, t, c, NULL, NULL);
  daw_edit_end(h);
  DAW_TEST_ASSERT(n == 0 && t->n_clips == 0, "no notes: no clip");
  daw_capture_free(c);

  /* a knob turned with no note: a clip across what was played, the CC in
   * it; a note's expression alone makes none */
  c = take(t->id, m1, 1, 4 * BEAT, NULL, 0);
  daw_capture_ctl(c, 0, Q, DAW_EV_CC, 74, 0.25f);
  daw_edit_begin(h, "Record", 0);
  n = daw_ui_take_notes(h, p, t, c, NULL, NULL);
  daw_edit_end(h);
  size_t f74 = 0;
  DAW_TEST_ASSERT(n == 1 && t->n_clips == 1 && t->clips[0]->start == 0 &&
                      t->clips[0]->length == 4 * Q &&
                      daw_clip_ctl_lane(t->clips[0], DAW_EV_CC, 74, &f74) == 1,
                  "a controller alone: its clip made, the CC in it (%d)", n);
  daw_capture_free(c);
  daw_history_undo(h);
  c = take(t->id, m1, 1, 4 * BEAT, NULL, 0);
  daw_capture_expr(c, 0, Q, 60, 0, 1.0f);
  daw_edit_begin(h, "Record", 0);
  n = daw_ui_take_notes(h, p, t, c, NULL, NULL);
  daw_edit_end(h);
  DAW_TEST_ASSERT(n >= 0 && t->n_clips == 0,
                  "a note's expression alone: no clip");
  daw_capture_free(c);

  /* a SysEx dump with no note: its clip; outside a punch: none */
  static const uint8_t dump[] = {0xf0, 0x41, 0x10, 0x00, 0xf7};
  c = take(t->id, m1, 1, 4 * BEAT, NULL, 0);
  daw_capture_sysex(c, 0, 2 * Q, dump, sizeof dump);
  daw_edit_begin(h, "Record", 0);
  n = daw_ui_take_notes(h, p, t, c, punch, NULL);
  daw_edit_end(h);
  DAW_TEST_ASSERT(n == 0 && t->n_clips == 0,
                  "a SysEx outside the punch: no clip");
  daw_edit_begin(h, "Record", 0);
  n = daw_ui_take_notes(h, p, t, c, NULL, NULL);
  daw_edit_end(h);
  DAW_TEST_ASSERT(n == 1 && t->n_clips == 1 && t->clips[0]->n_sysex == 1 &&
                      t->clips[0]->sysex[0].tick == 2 * Q,
                  "a SysEx alone: its clip made, the message in it (%d)", n);
  daw_capture_free(c);
  daw_history_free(h);
  daw_project_free(p);
}

/* take lanes (d4d): a loop's passes a lane each, the track's own lane as
 * before; a take over clips keeps them on a lane first; a single pass
 * over nothing makes none; a MIDI loop's passes a lane each with their
 * own notes */
static void test_lanes(void) {
  DAW_PROJECT *p = project();
  DAW_TRACK *t = p->tracks[0];
  DAW_HISTORY *h = daw_history_new(p, 10);
  float *fr = calloc(10 * RATE, sizeof(float));
  DAW_SAMPLE *s = daw_sample_add(p, "take.wav", fr, 10 * RATE, RATE, 1);
  s->total = 10 * RATE;
  const DAW_CAPTURE_SEGMENT seg[3] = {{0, 300, 2 * BEAT},
                                      {BEAT, 300 + 2 * BEAT, BEAT},
                                      {BEAT, 300 + 3 * BEAT, BEAT / 2}};
  daw_edit_begin(h, "Record", 0);
  int lanes = daw_ui_take_lanes(h, p, t, s, seg, 3, NULL);
  int made = daw_ui_take_place(h, p, t, s, seg, 3, NULL, NULL);
  daw_edit_end(h);
  DAW_TEST_ASSERT(lanes == 3 && t->n_takes == 3 && t->takes_shown && made == 3,
                  "three passes: three lanes, shown; the track's own lane as "
                  "before (%d)",
                  lanes);
  DAW_TEST_ASSERT(t->n_takes == 3 && t->takes[0]->n_clips == 1 &&
                      t->takes[0]->clips[0]->start == 0 &&
                      t->takes[0]->clips[0]->length == 2 * DAW_PPQN &&
                      t->takes[1]->clips[0]->start == DAW_PPQN &&
                      t->takes[1]->clips[0]->offset == 300 + 2 * BEAT &&
                      t->takes[2]->clips[0]->length == DAW_PPQN / 2 &&
                      !strcmp(t->takes[2]->name, "Take 3"),
                  "each lane its pass, whole, from where it is in the file");
  daw_history_undo(h);
  DAW_TEST_ASSERT(t->n_takes == 0 && t->n_clips == 0,
                  "one undo takes the lanes back too");

  /* one pass over nothing: no lanes; one over that clip: it kept first */
  const DAW_CAPTURE_SEGMENT one = {0, 300, 2 * BEAT};
  daw_edit_begin(h, "Record", 0);
  lanes = daw_ui_take_lanes(h, p, t, s, &one, 1, NULL);
  daw_ui_take_place(h, p, t, s, &one, 1, NULL, NULL);
  daw_edit_end(h);
  DAW_TEST_ASSERT(lanes == 0 && t->n_takes == 0 && t->n_clips == 1,
                  "a single take over nothing: no lanes");
  const DAW_CAPTURE_SEGMENT over = {BEAT, 500 + 4 * BEAT, 2 * BEAT};
  daw_edit_begin(h, "Record", 0);
  lanes = daw_ui_take_lanes(h, p, t, s, &over, 1, NULL);
  daw_ui_take_place(h, p, t, s, &over, 1, NULL, NULL);
  daw_edit_end(h);
  DAW_TEST_ASSERT(lanes == 1 && t->n_takes == 2 && t->takes[0]->n_clips == 1 &&
                      t->takes[0]->clips[0]->offset == 300 &&
                      t->takes[0]->clips[0]->length == 2 * DAW_PPQN &&
                      t->takes[1]->clips[0]->offset == 500 + 4 * BEAT,
                  "over a clip: it kept whole on Take 1, the take on Take 2");
  daw_history_free(h);
  daw_project_free(p);

  /* MIDI: three passes (a loop over beats 2-3 from beat 1) */
  p = project();
  DAW_TRACK *k = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  h = daw_history_new(p, 10);
  const int64_t Q = DAW_PPQN;
  const int64_t m3[][2] = {{0, 0}, {2 * BEAT, BEAT}, {3 * BEAT, BEAT}};
  const int64_t n3[][3] = {{1, 60, Q / 4},     {0, 60, Q / 2},
                           {1, 62, Q + 10},    {0, 62, Q + 100},
                           {1, 64, Q + Q / 2}, {0, 64, 2 * Q - 1}};
  DAW_CAPTURE *c = take(k->id, m3, 3, 4 * BEAT, n3, 6);
  const uint16_t pass[6] = {0, 0, 1, 1, 2, 2};
  for (int i = 0; i < 6; i++) {
    c->notes[i].pass = pass[i];
  }
  daw_edit_begin(h, "Record", 0);
  lanes = daw_ui_take_note_lanes(h, p, k, c, NULL);
  int notes = daw_ui_take_notes(h, p, k, c, NULL, NULL);
  daw_edit_end(h);
  DAW_TEST_ASSERT(lanes == 3 && notes == 3 && k->n_takes == 3 &&
                      k->n_clips == 1 && k->clips[0]->n_notes == 3,
                  "three passes: three lanes; the track's clip all of them");
  DAW_TEST_ASSERT(k->n_takes == 3 && k->takes[0]->clips[0]->start == 0 &&
                      k->takes[0]->clips[0]->length == 2 * Q &&
                      k->takes[0]->clips[0]->n_notes == 1 &&
                      k->takes[1]->clips[0]->start == Q &&
                      k->takes[1]->clips[0]->n_notes == 1 &&
                      k->takes[1]->clips[0]->notes[0].pitch == 62 &&
                      k->takes[1]->clips[0]->notes[0].start == 10 &&
                      k->takes[2]->clips[0]->notes[0].pitch == 64,
                  "each lane its pass's notes");
  daw_capture_free(c);
  const int64_t m1[][2] = {{0, 0}};
  c = take(k->id, m1, 1, 4 * BEAT, n3, 2);
  daw_edit_begin(h, "Record", 0);
  lanes = daw_ui_take_note_lanes(h, p, k, c, NULL);
  daw_edit_end(h);
  DAW_TEST_ASSERT(lanes == 0 && k->n_takes == 3,
                  "a single pass: no lanes (its notes the overdub's)");
  daw_capture_free(c);
  daw_history_free(h);
  daw_project_free(p);
}

static void test_step(void) {
  DAW_UI_STEP st = {0};
  int a = daw_ui_step_input(&st, 1, 60);
  int b = daw_ui_step_input(&st, 1, 64);
  int c = daw_ui_step_input(&st, 0, 60);
  int d = daw_ui_step_input(&st, 0, 64);
  DAW_TEST_ASSERT(!a && !b && !c && d,
                  "a chord: the marker on once its last key is up");
  DAW_TEST_ASSERT(!daw_ui_step_input(&st, 0, 64) &&
                      !daw_ui_step_input(&st, 0, 50),
                  "an off without its on: nothing");
  daw_ui_step_input(&st, 1, 200);
  DAW_TEST_ASSERT(daw_ui_step_input(&st, 0, 200 & 0x7f),
                  "a pitch past 127 kept in range");
}

/* m3: two MIDI tracks recording at once, each what it heard -- a's
 * port 1, b's every port's channel 2 --, a lane each; the keyboard's
 * note on b's; each track's take its own notes */
static void test_midi_several(void) {
  DAW_PROJECT *p = project();
  DAW_TRACK *a = daw_track_add(p, "A", DAW_TRACK_MIDI, -1);
  DAW_TRACK *b = daw_track_add(p, "B", DAW_TRACK_MIDI, -1);
  const DAW_TEMPO_MAP *m = &p->tempo;
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  daw_engine_install(e, p, err, sizeof err);
  const DAW_ENGINE_LISTENER l[] = {{a->id, 1, 0, 1, 0, 0},
                                   {b->id, DAW_MIDI_PORT_ANY, 2, 0, 0, 0}};
  daw_engine_midi_listen(e, l, 2);
  const int before = atomic_load(&daw_rt_violations);
  DAW_CAPTURE *c = daw_capture_new(0, 1);
  c->midi_track[0] = a->id;
  c->midi_track[1] = b->id;
  c->n_midi = 2;
  c->midi_latency = MLAT;
  daw_engine_record(e, c);
  daw_engine_play(e);
  cycles(e, 10);
  /* port 1, channel 1: a's; port 1, channel 2: both; port 2's channel
   * 2: b's */
  DAW_MIDI_EVENT in[] = {{100, DAW_MIDI_NOTE_ON, 0, 60, 0.5f, 1, 0, NULL},
                         {100, DAW_MIDI_NOTE_ON, 1, 62, 0.5f, 1, 0, NULL},
                         {100, DAW_MIDI_NOTE_ON, 1, 64, 0.5f, 2, 0, NULL}};
  daw_engine_midi(e, in, 3); /* frame 2660 */
  cycles(e, 10);
  DAW_MIDI_EVENT out[] = {{0, DAW_MIDI_NOTE_OFF, 0, 60, 0, 1, 0, NULL},
                          {0, DAW_MIDI_NOTE_OFF, 1, 62, 0, 1, 0, NULL},
                          {0, DAW_MIDI_NOTE_OFF, 1, 64, 0, 2, 0, NULL},
                          {0, DAW_MIDI_CC, 1, 74, 0.5f, 2, 0, NULL}};
  daw_engine_midi(e, out, 4); /* 5120 */
  cycles(e, 2);
  daw_engine_note(e, b->id, (DAW_NOTE_EVENT){1, 67, 0.8f, 0}); /* 5632 */
  cycles(e, 2);
  daw_engine_note(e, b->id, (DAW_NOTE_EVENT){0, 67, 0.0f, 0}); /* 6144 */
  cycles(e, 4);
  daw_engine_stop(e);
  cycles(e, 2);
  const int64_t on = daw_tempo_map_tick(m, 2660 - MLAT),
                off = daw_tempo_map_tick(m, 5120 - MLAT);
  int got[2][128] = {{0}};
  int bad = 0;
  for (uint32_t i = 0; i < atomic_load(&c->n_notes); i++) {
    const DAW_CAPTURE_NOTE *n = &c->notes[i];
    got[n->lane][n->pitch]++;
    bad |= n->pitch < 67 && n->tick != (n->on ? on : off);
  }
  DAW_TEST_ASSERT(atomic_load(&c->done) && !bad && got[0][60] == 2 &&
                      got[0][62] == 2 && got[0][64] == 0 && got[1][60] == 0 &&
                      got[1][62] == 2 && got[1][64] == 2 && got[1][67] == 2 &&
                      atomic_load(&c->n_notes) == 10,
                  "each lane what its track heard (b recording only, its "
                  "monitoring off), the keyboard's on b's");
  DAW_TEST_ASSERT(atomic_load(&c->n_ctls) == 1 && c->ctls[0].lane == 1,
                  "the controller on b's lane alone");
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "recorded without allocating or locking");
  DAW_HISTORY *h = daw_history_new(p, 10);
  daw_edit_begin(h, "Record tracks", 0);
  const int na = daw_ui_take_notes(h, p, a, c, NULL, NULL);
  const int nb = daw_ui_take_notes(h, p, b, c, NULL, NULL);
  daw_edit_end(h);
  DAW_TEST_ASSERT(na == 2 && nb == 4 && a->n_clips == 1 && b->n_clips == 1 &&
                      a->clips[0]->n_notes == 2 && b->clips[0]->n_notes == 3,
                  "each track's take its own notes (%d, %d)", na, nb);
  daw_history_free(h);
  daw_capture_free(c);
  daw_engine_free(e);
  daw_project_free(p);
}

int main(void) {
  if (!mkdtemp(dir)) {
    return 1;
  }
  test_ring();
  test_segments();
  test_take();
  test_loop();
  test_count_in();
  test_ui_capture();
  test_recorder();
  test_place();
  test_midi_engine();
  test_midi_several();
  test_midi_place();
  test_midi_ctls();
  test_lanes();
  test_step();
  test_threads();
  test_latency();
  char cmd[256];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
  if (system(cmd) != 0) {
    return 1;
  }
  return daw_test_summary();
}
