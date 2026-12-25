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

static void cycle(DAW_ENGINE *engine) {
  static float out[CYCLE * 2];
  for (int i = 0; i < CYCLE; i++) {
    g_in[i] = (float)(g_clock + i);
  }

  const float *in[DAW_ENGINE_INPUTS] = {NULL, NULL, NULL, g_in};
  daw_engine_input(engine, in, DAW_ENGINE_INPUTS);
  daw_rt_guarded = 1;
  daw_engine_process(engine, out, CYCLE);
  daw_rt_guarded = 0;
  g_clock += CYCLE;
}

static DAW_ENGINE_STATE state(DAW_ENGINE *engine) {
  DAW_ENGINE_STATE state;
  memset(&state, 0, sizeof state);
  daw_engine_state(engine, &state);

  return state;
}

static DAW_PROJECT *project(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 64 * DAW_PPQN;
  DAW_TRACK *vox_track = daw_track_add(project, "Vox", DAW_TRACK_AUDIO, -1);

  vox_track->input.source = strdup("mic");
  vox_track->slot[0] = 3;
  vox_track->arm = 1;

  return project;
}

/* a mono lane from slot 3 */
static DAW_CAPTURE *capture(const DAW_PROJECT *project, int64_t latency,
                            uint32_t tail) {
  DAW_CAPTURE *capture = daw_capture_new(1, 0);
  capture->lane[0].track_id = project->tracks[0]->id;
  capture->lane[0].slot[0] = 3;
  capture->lane[0].latency = latency;
  capture->tail = tail;

  return capture;
}

/* everything the lane holds, *count frames */
static float *drain(DAW_CAPTURE *capture, size_t *count) {
  float *all = malloc((size_t)DAW_CAPTURE_RING * sizeof(float));
  *count = daw_capture_read(capture, 0, all, DAW_CAPTURE_RING);
  return all;
}

static void test_ring(void) {
  DAW_CAPTURE *capture = daw_capture_new(1, 0);
  capture->lane[0].channels = 2;
  capture->lane[0].slot[0] = 0;
  capture->lane[0].slot[1] = 1;
  float l[100];
  float r[100];
  float out[400];

  for (int i = 0; i < 100; i++) {
    l[i] = (float)i;
    r[i] = (float)-i;
  }

  const float *in[2] = {l, r};
  daw_capture_write(capture, in, 100);
  size_t got = daw_capture_read(capture, 0, out, 60);
  int ok = got == 60;

  for (int i = 0; i < 60 && ok; i++) {
    ok = out[2 * i] == (float)i && out[2 * i + 1] == (float)-i;
  }

  DAW_TEST_ASSERT(ok, "a stereo lane: interleaved, in order (%zu)", got);
  got = daw_capture_read(capture, 0, out, 200);
  DAW_TEST_ASSERT(got == 40 && out[0] == 60.0f, "the rest after it (%zu)", got);

  /* round the ring's end: written past it, read back across */
  for (uint32_t k = 0; k < DAW_CAPTURE_RING / 100 - 1; k++) {
    daw_capture_write(capture, in, 100);
    daw_capture_read(capture, 0, out, 200);
  }

  daw_capture_write(capture, in, 100);
  got = daw_capture_read(capture, 0, out, 200);
  DAW_TEST_ASSERT(got == 100 && out[2 * 99] == 99.0f &&
                      out[2 * 99 + 1] == -99.0f,
                  "across the ring's end: whole");
  const float *none[2] = {NULL, NULL};

  capture->lane[0].slot[1] = -1;
  daw_capture_write(capture, none, 10);
  got = daw_capture_read(capture, 0, out, 200);
  DAW_TEST_ASSERT(got == 10 && out[0] == 0.0f && out[19] == 0.0f,
                  "silent slots: zeros");

  for (uint32_t k = 0; k <= DAW_CAPTURE_RING / 100; k++) {
    daw_capture_write(capture, in, 100);
  }

  DAW_TEST_ASSERT(atomic_load(&capture->lane[0].lost) == 100,
                  "the ring full: a block dropped, counted (%llu)",
                  (unsigned long long)atomic_load(&capture->lane[0].lost));
  daw_capture_free(capture);
}

static void test_segments(void) {
  DAW_CAPTURE *capture = daw_capture_new(1, 0);
  capture->lane[0].latency = 100;
  capture->mark[0] = (DAW_CAPTURE_MARK){0, 5000};
  capture->mark[1] = (DAW_CAPTURE_MARK){1000, 2000};
  capture->mark[2] = (DAW_CAPTURE_MARK){3000, 2000};
  atomic_store(&capture->n_marks, 3);
  atomic_store(&capture->played, 4000);
  DAW_CAPTURE_SEGMENT segs[8];
  size_t len = daw_capture_segments(capture, 0, 4100, segs, 8);

  DAW_TEST_ASSERT(len == 3 && segs[0].pos == 5000 && segs[0].offset == 100 &&
                      segs[0].length == 1000 && segs[1].pos == 2000 &&
                      segs[1].offset == 1100 && segs[1].length == 2000 &&
                      segs[2].offset == 3100 && segs[2].length == 1000,
                  "a pass a segment, each latency frames on in the file");
  len = daw_capture_segments(capture, 0, 4050, segs, 8);
  DAW_TEST_ASSERT(len == 3 && segs[2].length == 950,
                  "a tail cut short: the last one ends with the file");
  capture->lane[0].latency = -300;
  len = daw_capture_segments(capture, 0, 4000, segs, 8);
  DAW_TEST_ASSERT(len == 3 && segs[0].pos == 5300 && segs[0].offset == 0 &&
                      segs[0].length == 700 && segs[1].offset == 700,
                  "a negative offset: the first frames before the file "
                  "dropped");
  daw_capture_free(capture);
}

static void test_take(void) {
  DAW_PROJECT *song = project();
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);
  daw_engine_install(engine, song, err, sizeof err);
  int before = atomic_load(&daw_rt_violations);
  cycle(engine);
  DAW_CAPTURE *recording = capture(song, 300, 500);

  daw_engine_record(engine, recording);
  for (int i = 0; i < 4; i++) {
    cycle(engine);
  }

  DAW_TEST_ASSERT(atomic_load(&recording->lane[0].written) == 0 &&
                      !state(engine).recording,
                  "handed over, stopped: nothing written yet");
  daw_engine_locate(engine, 2 * DAW_PPQN); /* beat 3: frame 48000 */
  daw_engine_play(engine);
  const int64_t t0 = g_clock;

  for (int i = 0; i < 40; i++) {
    cycle(engine);
  }

  DAW_ENGINE_STATE state_now = state(engine);
  DAW_TEST_ASSERT(state_now.recording && state_now.rec_from == 2 * BEAT,
                  "playing: recording from beat 3 (%lld)",
                  (long long)state_now.rec_from);
  daw_engine_stop(engine);

  for (int i = 0; i < 4; i++) {
    cycle(engine);
  }

  DAW_TEST_ASSERT(atomic_load(&recording->done) && !state(engine).recording,
                  "stopped: done after its tail");
  size_t len;
  float *all = drain(recording, &len);
  int ok = len == 40 * CYCLE + 500;

  for (size_t j = 0; j < len && ok; j++) {
    ok = all[j] == (float)(t0 + (int64_t)j);
  }

  DAW_TEST_ASSERT(ok,
                  "every frame from the play on, in order, the tail's 500 "
                  "after (%zu frames)",
                  len);
  DAW_CAPTURE_SEGMENT segs[4];
  size_t ns = daw_capture_segments(recording, 0, (int64_t)len, segs, 4);

  DAW_TEST_ASSERT(ns == 1 && segs[0].pos == 2 * BEAT && segs[0].offset == 300 &&
                      segs[0].length == 40 * CYCLE,
                  "one segment: beat 3 on, 300 frames into the file");
  free(all);
  daw_capture_free(recording);

  /* taken back while playing: its tail, the transport playing on */
  daw_engine_play(engine);
  recording = capture(song, 0, 100);
  daw_engine_record(engine, recording);

  for (int i = 0; i < 3; i++) {
    cycle(engine);
  }

  daw_engine_record(engine, NULL);
  cycle(engine);
  DAW_TEST_ASSERT(atomic_load(&recording->done) &&
                      atomic_load(&recording->lane[0].written) ==
                          3 * CYCLE + 100 &&
                      state(engine).playing,
                  "punched out by hand: done after the tail, still playing");
  daw_capture_free(recording);

  /* handed over and taken back before it ran: done at once */
  daw_engine_stop(engine);
  recording = capture(song, 0, 100);
  daw_engine_record(engine, recording);
  cycle(engine);
  daw_engine_record(engine, NULL);
  cycle(engine);
  DAW_TEST_ASSERT(atomic_load(&recording->done) &&
                      atomic_load(&recording->n_marks) == 0,
                  "never played: done, empty");
  daw_capture_free(recording);
  recording = capture(song, 0, 100);
  daw_engine_record(engine, recording);
  daw_engine_play_count(engine, 1);
  cycle(engine);
  daw_engine_stop(engine);
  cycle(engine);
  DAW_TEST_ASSERT(atomic_load(&recording->done) &&
                      atomic_load(&recording->n_marks) == 0 &&
                      !state(engine).counting,
                  "stopped in the count-in: done, empty");
  daw_capture_free(recording);
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "nothing allocated or locked in the cycle");
  daw_engine_free(engine);
  daw_project_free(song);
}

static void test_loop(void) {
  DAW_PROJECT *song = project();
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);

  daw_engine_install(engine, song, err, sizeof err);
  /* a loop over beats 2-3 (frames 24000-48000), from beat 1 */
  daw_engine_loop(engine, 1, DAW_PPQN, 2 * DAW_PPQN);
  DAW_CAPTURE *recording = capture(song, 0, 0);

  daw_engine_record(engine, recording);
  daw_engine_play(engine);
  const int64_t t0 = g_clock;
  const int cycles = (BEAT + 3 * BEAT) / CYCLE + 10; /* past three passes */

  for (int i = 0; i < cycles; i++) {
    cycle(engine);
  }

  daw_engine_stop(engine);
  cycle(engine);
  size_t len;
  float *all = drain(recording, &len);
  DAW_CAPTURE_SEGMENT segs[8];
  size_t ns = daw_capture_segments(recording, 0, (int64_t)len, segs, 8);
  int ok = ns == 4 && segs[0].pos == 0 && segs[0].length == 2 * BEAT;

  for (size_t k = 1; k < ns && ok; k++) {
    ok = segs[k].pos == BEAT &&
         segs[k].offset == segs[k - 1].offset + segs[k - 1].length;
  }

  ok = ok && segs[1].length == BEAT && segs[2].length == BEAT &&
       segs[3].length == (int64_t)cycles * CYCLE - 4 * BEAT;
  DAW_TEST_ASSERT(ok,
                  "a segment from the start to the loop's end, then one a "
                  "pass from the loop's start (%zu)",
                  ns);
  DAW_TEST_ASSERT(len == (size_t)cycles * CYCLE &&
                      all[len - 1] == (float)(t0 + (int64_t)len - 1),
                  "the file whole across the passes, no tail (%zu)", len);
  free(all);
  daw_capture_free(recording);
  daw_engine_free(engine);
  daw_project_free(song);
}

static void test_count_in(void) {
  DAW_PROJECT *song = project();
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);
  daw_engine_install(engine, song, err, sizeof err);
  DAW_CAPTURE *recording = capture(song, 0, 0);

  daw_engine_record(engine, recording);
  daw_engine_play_count(engine, 1); /* a bar of 4/4 at 120: 96000 frames */
  const int64_t t0 = g_clock;
  cycle(engine);
  DAW_ENGINE_STATE state_now = state(engine);

  DAW_TEST_ASSERT(state_now.playing && state_now.counting == 4 &&
                      state_now.frame == 0 && !state_now.recording,
                  "counting in: four beats to go, the playhead still (%u)",
                  state_now.counting);
  while (g_clock - t0 < 4 * BEAT - CYCLE) {
    cycle(engine);
  }

  state_now = state(engine);
  DAW_TEST_ASSERT(state_now.counting == 1 && state_now.frame == 0 &&
                      atomic_load(&recording->lane[0].written) == 0,
                  "the last beat: nothing recorded yet");

  for (int i = 0; i < 10; i++) {
    cycle(engine);
  }

  state_now = state(engine);
  DAW_TEST_ASSERT(!state_now.counting && state_now.recording &&
                      state_now.frame == g_clock - t0 - 4 * BEAT,
                  "past it: rolling and recording from the start (%lld)",
                  (long long)state_now.frame);
  daw_engine_stop(engine);
  cycle(engine);
  size_t len;
  float *all = drain(recording, &len);

  DAW_TEST_ASSERT(len > 0 && all[0] == (float)(t0 + 4 * BEAT),
                  "its first frame the count-in's end (%.0f)",
                  len ? (double)all[0] : -1.0);
  free(all);
  daw_capture_free(recording);
  daw_engine_free(engine);
  daw_project_free(song);
}

/* `ctui-daw latency`'s measure over a loop of its own: what goes out
 * comes back delay frames later (an interface's filters smear it, a
 * little noise under it) */
static DAW_LATENCY_RESULT loop_back(int64_t delay, int cabled) {
  DAW_LATENCY latency;
  daw_latency_init(&latency, RATE, 8);
  atomic_store(&latency.go, 1);
  static float line[RATE * 8];
  static float out[CYCLE * 2];
  static float in[CYCLE];
  memset(line, 0, sizeof line);
  uint32_t noise = 1;
  int64_t tick = 0;

  daw_rt_guarded = 1;
  while (!atomic_load(&latency.done)) {
    for (int i = 0; i < CYCLE; i++) {
      noise = noise * 1664525u + 1013904223u;
      const float hiss = ((float)(noise >> 9) / 8388608.0f - 0.5f) * 2e-3f;

      in[i] =
          cabled && tick + i >= delay
              ? 0.6f * line[tick + i - delay] +
                    0.3f * (tick + i > delay ? line[tick + i - delay - 1] : 0) +
                    hiss
              : hiss;
    }

    daw_latency_cycle(&latency, out, CYCLE, in);
    for (int i = 0;
         i < CYCLE && tick + i < (int64_t)(sizeof line / sizeof *line); i++) {
      line[tick + i] = out[2 * i];
    }

    tick += CYCLE;
  }

  daw_rt_guarded = 0;
  DAW_LATENCY_RESULT result = daw_latency_result(&latency);

  daw_latency_fini(&latency);
  return result;
}

static void test_latency(void) {
  int before = atomic_load(&daw_rt_violations);
  DAW_LATENCY_RESULT result = loop_back(1234, 1);

  DAW_TEST_ASSERT(
      result.heard == 8 && result.frames == 1234 && result.spread == 0,
      "a loop 1234 frames long: every click found there (%u: "
      "%lld, spread %lld)",
      result.heard, (long long)result.frames, (long long)result.spread);
  result = loop_back(0, 0);
  DAW_TEST_ASSERT(result.heard == 0, "nothing cabled: no click heard (%u)",
                  result.heard);
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "its cycle allocates nothing");
}

static char dir[] = "/tmp/daw-record-XXXXXX";

static void test_ui_capture(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *gtr_track = daw_track_add(song, "Gtr", DAW_TRACK_AUDIO, -1);

  gtr_track->input.source = strdup("box");
  gtr_track->input.channels = 2;
  gtr_track->slot[0] = 5;
  gtr_track->slot[1] = 6;
  gtr_track->arm = 1;
  DAW_TRACK *off_track = daw_track_add(song, "Off", DAW_TRACK_AUDIO, -1);

  off_track->input.source = strdup("box");
  off_track->slot[0] = 7;
  daw_track_add(song, "Keys", DAW_TRACK_MIDI, -1)->arm = 1;
  int64_t lat[DAW_CAPTURE_LANES] = {0};

  lat[3] = 700;
  lat[5] = 900;
  uint32_t armed;
  DAW_CAPTURE *capture = daw_ui_capture(song, lat, 1200, NULL, 0, 0, &armed);

  DAW_TEST_ASSERT(capture && armed == 2 && capture->n_lanes == 2 &&
                      capture->tail == 1200,
                  "the armed audio tracks a lane each (%u)", armed);
  DAW_TEST_ASSERT(
      capture && capture->lane[0].track_id == song->tracks[0]->id &&
          capture->lane[0].channels == 1 && capture->lane[0].slot[1] == -1 &&
          capture->lane[0].latency == 700 && capture->lane[1].channels == 2 &&
          capture->lane[1].slot[0] == 5 && capture->lane[1].slot[1] == 6 &&
          capture->lane[1].latency == 900,
      "mono and stereo as their inputs, each its slot's latency");
  DAW_TEST_ASSERT(capture && !capture->notes && !capture->n_midi,
                  "no MIDI asked: none");
  daw_capture_free(capture);
  song->tracks[0]->arm = gtr_track->arm = 0;
  DAW_TEST_ASSERT(!daw_ui_capture(song, lat, 0, NULL, 0, 0, &armed) &&
                      armed == 0,
                  "nothing armed: no capture");
  const uint32_t mid = song->tracks[3]->id;

  capture = daw_ui_capture(song, lat, 0, &mid, 1, 256, &armed);
  DAW_TEST_ASSERT(capture && capture->n_lanes == 0 && capture->notes &&
                      capture->n_midi == 1 &&
                      capture->midi_track[0] == song->tracks[3]->id &&
                      capture->midi_latency == 256,
                  "a MIDI track alone: no lanes, room for its notes");
  daw_capture_free(capture);
  daw_project_free(song);

  char path[512];
  DAW_TEST_ASSERT(daw_ui_take_path(dir, "1 Au/dio", path, sizeof path) &&
                      strstr(path, "/1 Au-dio 1.wav"),
                  "a take's file: its track's name, 1 (%s)", path);
  FILE *file = fopen(path, "w");

  if (file) {
    fclose(file);
  }

  DAW_TEST_ASSERT(daw_ui_take_path(dir, "1 Au/dio", path, sizeof path) &&
                      strstr(path, "/1 Au-dio 2.wav"),
                  "then 2 (%s)", path);
}

/* the engine to the writer to the file: every frame there */
static void test_recorder(void) {
  DAW_PROJECT *song = project();
  char err[256];
  DAW_ENGINE *engine = daw_engine_new(RATE);
  daw_engine_install(engine, song, err, sizeof err);
  DAW_RECORDER *recorder = daw_recorder_new();
  DAW_CAPTURE *recording = capture(song, 0, 256);
  char path[512];
  snprintf(path, sizeof path, "%s/take.wav", dir);
  const char *paths[1] = {path};
  DAW_TAKE *take =
      daw_recorder_add(recorder, recording, paths, RATE, err, sizeof err);

  DAW_TEST_ASSERT(take != NULL, "a take begun (%s)", take ? "" : err);
  daw_engine_record(engine, recording);
  daw_engine_play(engine);
  const int64_t t0 = g_clock;
  /* longer than the ring: the writer keeps up */
  const int cycles = (int)(DAW_CAPTURE_RING / CYCLE) * 2;

  for (int i = 0; i < cycles; i++) {
    cycle(engine);
    if (i % 64 == 0) {
      daw_recorder_pump(recorder);
    }
  }

  DAW_TEST_ASSERT(!daw_recorder_collect(recorder), "playing: not finished");
  daw_engine_stop(engine);
  cycle(engine);
  daw_recorder_pump(recorder);
  DAW_TAKE *got = daw_recorder_collect(recorder);
  const int64_t want = (int64_t)cycles * CYCLE + 256;
  DAW_TEST_ASSERT(got == take && got && !got->failed &&
                      got->frames[0] == want &&
                      atomic_load(&recording->lane[0].lost) == 0,
                  "stopped: finished, every frame written, none lost (%lld)",
                  got ? (long long)got->frames[0] : -1LL);
  float *frames = NULL;
  uint32_t count = 0;
  uint32_t rate = 0;
  uint32_t ch = 0;
  int ok = daw_wav_load(path, &frames, &count, &rate, &ch, err, sizeof err) &&
           count == want && rate == RATE && ch == 1;

  for (uint32_t j = 0; ok && j < count; j++) {
    ok = frames[j] == (float)(t0 + j);
  }

  DAW_TEST_ASSERT(ok, "the file: 32-bit float, mono, the input to the frame");
  free(frames);
  daw_take_free(got);
  daw_recorder_free(recorder);
  daw_engine_free(engine);
  daw_project_free(song);
}

static void on_cycle(void *user, float *out, uint32_t frames,
                     const DAW_DRIVER_CYCLE *cycle) {
  daw_engine_input(user, cycle->in, DAW_DRIVER_INPUTS);
  daw_engine_process(user, out, frames);
}

static void nap(int ms) {
  struct timespec now = {0, ms * 1000000L};
  nanosleep(&now, NULL);
}

/* live: the null driver's thread recording, the recorder's writing, the
 * UI's collecting (TSAN's case) */
static void test_threads(void) {
  DAW_PROJECT *song = project();
  char err[256];
  DAW_ENGINE *engine = daw_engine_new(RATE);
  daw_engine_install(engine, song, err, sizeof err);
  DAW_RECORDER *recorder = daw_recorder_new();
  daw_recorder_start(recorder);
  DAW_DRIVER_CONFIG config = {"test", RATE, 64, on_cycle, engine, 0};
  DAW_DRIVER *driver = daw_driver_open("null", &config, err, sizeof err);
  daw_driver_active(driver, 1);
  DAW_CAPTURE *recording = capture(song, 0, 64);
  char path[512];
  snprintf(path, sizeof path, "%s/live.wav", dir);
  const char *paths[1] = {path};
  DAW_TAKE *take =
      daw_recorder_add(recorder, recording, paths, RATE, err, sizeof err);

  daw_engine_record(engine, recording);
  daw_engine_play(engine);
  nap(300);
  daw_engine_stop(engine);
  DAW_TAKE *got = NULL;

  for (int i = 0; i < 200 && !got; i++) {
    nap(5);
    got = daw_recorder_collect(recorder);
  }

  daw_driver_close(driver);
  DAW_TEST_ASSERT(got == take && got && got->frames[0] > RATE / 10 &&
                      got->frames[0] ==
                          (int64_t)atomic_load(&recording->lane[0].written) &&
                      !atomic_load(&recording->lane[0].lost),
                  "the threads: a take written whole (%lld frames)",
                  got ? (long long)got->frames[0] : -1LL);
  daw_take_free(got);
  daw_recorder_free(recorder);
  daw_engine_free(engine);
  daw_project_free(song);
}

static void test_place(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track = song->tracks[0];
  DAW_HISTORY *history = daw_history_new(song, 10);
  float *frame = calloc(10 * RATE, sizeof(float));
  DAW_SAMPLE *sample =
      daw_sample_add(song, "take.wav", frame, 10 * RATE, RATE, 1);
  sample->total = 10 * RATE;
  /* a loop over beats 2-3 recorded from beat 1: the start to the loop's
   * end, then two passes and a bit -- the last pass over the earlier */
  const DAW_CAPTURE_SEGMENT segs[4] = {{0, 300, 2 * BEAT},
                                       {BEAT, 300 + 2 * BEAT, BEAT},
                                       {BEAT, 300 + 3 * BEAT, BEAT},
                                       {BEAT, 300 + 4 * BEAT, BEAT / 2}};
  daw_edit_begin(history, "Record", 0);
  int made =
      daw_ui_take_place(history, song, track, sample, segs, 4, NULL, NULL);

  daw_edit_end(history);
  DAW_TEST_ASSERT(made == 4, "a clip a segment (%d)", made);
  int at = daw_arr_clip_at(track, 0);
  int found_at = daw_arr_clip_at(track, DAW_PPQN);
  int at2 = daw_arr_clip_at(track, DAW_PPQN + DAW_PPQN / 2 + 1);
  const DAW_CLIP *clip_a = at >= 0 ? track->clips[at] : NULL;
  const DAW_CLIP *clip_b = found_at >= 0 ? track->clips[found_at] : NULL;
  const DAW_CLIP *clip = at2 >= 0 ? track->clips[at2] : NULL;

  DAW_TEST_ASSERT(clip_a && clip_a->start == 0 && clip_a->length == DAW_PPQN &&
                      clip_a->offset == 300,
                  "beat 1: the first pass's start, cut where the passes "
                  "begin");
  DAW_TEST_ASSERT(clip_b && clip_b->start == DAW_PPQN &&
                      clip_b->length == DAW_PPQN / 2 &&
                      clip_b->offset == 300 + 4 * BEAT,
                  "beat 2's first half: the last pass (%lld)",
                  clip_b ? (long long)clip_b->offset : -1LL);
  DAW_TEST_ASSERT(clip && clip->offset == 300 + 3 * BEAT + BEAT / 2 &&
                      track->n_clips == 3,
                  "its second half: the pass before, in its place (%zu "
                  "clips)",
                  track->n_clips);
  daw_history_undo(history);
  DAW_TEST_ASSERT(track->n_clips == 0, "one undo takes it all back");

  const int64_t punch[2] = {DAW_PPQN / 2, DAW_PPQN + DAW_PPQN / 4};
  const DAW_CAPTURE_SEGMENT one = {0, 300, 4 * BEAT};
  daw_edit_begin(history, "Record", 0);
  int64_t span[2] = {INT64_MAX, INT64_MIN};

  made = daw_ui_take_place(history, song, track, sample, &one, 1, punch, span);
  daw_edit_end(history);
  DAW_TEST_ASSERT(made == 1 && track->n_clips == 1 &&
                      track->clips[0]->start == punch[0] &&
                      track->clips[0]->length == punch[1] - punch[0] &&
                      track->clips[0]->offset == 300 + BEAT / 2,
                  "punched: only the brace, its frames from there");
  DAW_TEST_ASSERT(span[0] == punch[0] && span[1] == punch[1],
                  "the span placed: the brace");
  daw_history_free(history);
  daw_project_free(song);
}

/* --- MIDI (d4c) ----------------------------------------------------------- */

#define MLAT 250 /* frames: the out latency, 10 ticks at 120 BPM */

static DAW_CAPTURE *midi_capture(uint32_t track) {
  DAW_CAPTURE *capture = daw_capture_new(0, 1);
  capture->midi_track[0] = track;
  capture->n_midi = 1;
  capture->midi_latency = MLAT;

  return capture;
}

static void midi(DAW_ENGINE *engine, uint8_t kind, uint8_t data1, float value,
                 uint32_t offset) {
  DAW_MIDI_EVENT event = {offset, kind, 0, data1, value, 0, 0, NULL};
  daw_engine_midi(engine, &event, 1);
}

static void cycles(DAW_ENGINE *engine, int count) {
  for (int i = 0; i < count; i++) {
    cycle(engine);
  }
}

/* the capture's notes against what's expected: on, pitch, tick */
static int notes_are(const DAW_CAPTURE *capture, const int64_t (*want)[3],
                     uint32_t count) {
  if (atomic_load(&capture->n_notes) != count) {
    return 0;
  }

  for (uint32_t i = 0; i < count; i++) {
    if (capture->notes[i].on != want[i][0] ||
        capture->notes[i].pitch != want[i][1] ||
        capture->notes[i].tick != want[i][2]) {
      return 0;
    }
  }

  return 1;
}

static void dump_notes(const DAW_CAPTURE *capture) {
  for (uint32_t i = 0; i < atomic_load(&capture->n_notes); i++) {
    fprintf(stderr, "  %s %u @%lld\n", capture->notes[i].on ? "on " : "off",
            capture->notes[i].pitch, (long long)capture->notes[i].tick);
  }
}

static void test_midi_engine(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *keys = daw_track_add(song, "Keys", DAW_TRACK_MIDI, -1);
  const DAW_TEMPO_MAP *tempo_map = &song->tempo;
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);

  daw_engine_install(engine, song, err, sizeof err);
  daw_engine_midi_track(engine, keys->id);
  int before = atomic_load(&daw_rt_violations);
  DAW_CAPTURE *capture = midi_capture(keys->id);

  daw_engine_record(engine, capture);
  daw_engine_play(engine);
  cycles(engine, 10);
  midi(engine, DAW_MIDI_NOTE_ON, 60, 0.5f, 100); /* frame 2660 */
  cycles(engine, 10);
  midi(engine, DAW_MIDI_NOTE_OFF, 60, 0.0f, 0); /* 5120 */
  midi(engine, DAW_MIDI_CC, 74, 0.5f, 0);       /* m2: a controller, 5120 too */
  midi(engine, DAW_MIDI_BEND, 0, -0.5f, 0);     /* ... a bend */
  midi(engine, DAW_MIDI_CC, 99, 9 / 127.0f, 0); /* ... NRPN 9:82, 64 then 5 */
  midi(engine, DAW_MIDI_CC, 98, 82 / 127.0f, 0);
  midi(engine, DAW_MIDI_CC, 6, 64 / 127.0f, 0);
  midi(engine, DAW_MIDI_CC, 38, 5 / 127.0f, 0);
  cycles(engine, 10);
  midi(engine, DAW_MIDI_CC, DAW_MIDI_CC_SUSTAIN, 1.0f, 0);
  cycle(engine);
  midi(engine, DAW_MIDI_NOTE_ON, 62, 0.7f, 10); /* 7946 */
  cycle(engine);
  midi(engine, DAW_MIDI_NOTE_OFF, 62, 0.0f, 5); /* held by the pedal */
  cycles(engine, 8);
  midi(engine, DAW_MIDI_CC, DAW_MIDI_CC_SUSTAIN, 0.0f, 50); /* 10290 */
  cycles(engine, 10);
  /* the keyboard, and a note on another track */
  daw_engine_note(engine, keys->id,
                  (DAW_NOTE_EVENT){1, 64, 0.8f, 0}); /* 12800 */
  daw_engine_note(engine, song->tracks[0]->id,
                  (DAW_NOTE_EVENT){1, 40, 0.8f, 0});
  cycles(engine, 2);
  daw_engine_note(engine, keys->id,
                  (DAW_NOTE_EVENT){0, 64, 0.0f, 0}); /* 13312 */
  cycles(engine, 8);
  midi(engine, DAW_MIDI_NOTE_ON, 67, 1.0f, 0); /* 15360, held to the stop */
  cycles(engine, 10);
  daw_engine_stop(engine); /* 17920 */
  cycles(engine, 2);
  const int64_t want[][3] = {
      {1, 60, daw_tempo_map_tick(tempo_map, 2660 - MLAT)},
      {0, 60, daw_tempo_map_tick(tempo_map, 5120 - MLAT)},
      {1, 62, daw_tempo_map_tick(tempo_map, 7946 - MLAT)},
      {0, 62, daw_tempo_map_tick(tempo_map, 10290 - MLAT)},
      {1, 64, daw_tempo_map_tick(tempo_map, 12800 - MLAT)},
      {0, 64, daw_tempo_map_tick(tempo_map, 13312 - MLAT)},
      {1, 67, daw_tempo_map_tick(tempo_map, 15360 - MLAT)},
      {0, 67, daw_tempo_map_tick(tempo_map, 17920)},
  };
  int ok = notes_are(capture, want, 8);

  if (!ok) {
    dump_notes(capture);
  }

  DAW_TEST_ASSERT(ok, "the notes as heard, the latency back: the pedal's "
                      "release ends one, the keyboard's count, another track's "
                      "don't, the stop ends the last");
  DAW_TEST_ASSERT(atomic_load(&capture->done) &&
                      capture->notes[0].velocity == 0.5f &&
                      capture->notes[4].velocity == 0.8f,
                  "done; the velocities kept");
  const int64_t at = daw_tempo_map_tick(tempo_map, 5120 - MLAT);

  DAW_TEST_ASSERT(
      atomic_load(&capture->n_ctls) == 4 && capture->ctls[0].tick == at &&
          capture->ctls[0].kind == DAW_EV_CC && capture->ctls[0].number == 74 &&
          capture->ctls[0].value == 0.5f && capture->ctls[1].tick == at &&
          capture->ctls[1].kind == DAW_EV_BEND &&
          capture->ctls[1].value == 0.25f &&
          capture->ctls[2].kind == DAW_EV_NRPN &&
          capture->ctls[2].number == 1234 &&
          capture->ctls[2].value == 8192.0f / 16383.0f &&
          capture->ctls[3].number == 1234 &&
          capture->ctls[3].value == 8197.0f / 16383.0f,
      "m2: CC 74 and the bend as heard (the bend as its lane "
      "holds it), NRPN 1234's MSB then its whole value -- its "
      "number's CCs and the pedal not among them (%u)",
      atomic_load(&capture->n_ctls));
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "recorded without allocating or locking");
  daw_capture_free(capture);

  /* a loop over beats 2-3 (frames 24000-48000) from beat 2 */
  daw_engine_locate(engine, DAW_PPQN);
  daw_engine_loop(engine, 1, DAW_PPQN, 2 * DAW_PPQN);
  capture = midi_capture(keys->id);
  daw_engine_record(engine, capture);
  daw_engine_play(engine);
  cycles(engine, 60);
  midi(engine, DAW_MIDI_NOTE_ON, 72, 0.6f, 0); /* 39360, held over the end */
  cycles(engine, 34);
  midi(engine, DAW_MIDI_NOTE_ON, 70, 0.6f, 0); /* 24064: early, held to here */
  cycle(engine);
  midi(engine, DAW_MIDI_NOTE_OFF, 70, 0.0f, 0); /* 24320 */
  cycles(engine, 5);
  midi(engine, DAW_MIDI_NOTE_OFF, 72, 0.0f, 0); /* 25600 */
  cycle(engine);
  daw_engine_stop(engine);
  cycle(engine);
  const int64_t loop[][3] = {
      {1, 72, daw_tempo_map_tick(tempo_map, 39360 - MLAT)},
      {0, 72, 2 * DAW_PPQN},
      {1, 72, DAW_PPQN},
      {1, 70, DAW_PPQN},
      {0, 70, daw_tempo_map_tick(tempo_map, 24320 - MLAT)},
      {0, 72, daw_tempo_map_tick(tempo_map, 25600 - MLAT)},
  };

  ok = notes_are(capture, loop, 6);
  if (!ok) {
    dump_notes(capture);
  }

  DAW_TEST_ASSERT(ok, "a note held over the loop's end ended there and struck "
                      "again at its start; one played early in a pass not "
                      "before it");
  DAW_TEST_ASSERT(capture->notes[0].pass == 0 && capture->notes[1].pass == 0 &&
                      capture->notes[2].pass == 1 &&
                      capture->notes[5].pass == 1,
                  "each note its pass: the cut off the first's, the rest "
                  "the second's");
  daw_capture_free(capture);
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "nothing allocated or locked in the cycle");
  daw_engine_free(engine);
  daw_project_free(song);
}

/* a take by hand: marks (file frame, timeline frame) and notes (on,
 * pitch, tick) */
static DAW_CAPTURE *take(uint32_t track, const int64_t (*marks)[2], uint32_t nm,
                         int64_t played, const int64_t (*notes)[3],
                         uint32_t number) {
  DAW_CAPTURE *capture = daw_capture_new(0, 1);
  capture->midi_track[0] = track;
  capture->n_midi = 1;

  for (uint32_t i = 0; i < nm; i++) {
    capture->mark[i] = (DAW_CAPTURE_MARK){(uint64_t)marks[i][0], marks[i][1]};
  }

  atomic_store(&capture->n_marks, nm);
  atomic_store(&capture->played, (uint64_t)played);

  for (uint32_t i = 0; i < number; i++) {
    daw_capture_note(capture, 0, notes[i][2], (int)notes[i][0],
                     (uint8_t)notes[i][1], 0.5f);
  }

  atomic_store(&capture->done, 1);
  return capture;
}

/* m2: a take's controllers into the clip they fall in, as held points --
 * a lane's recorded stretch replacing what it had there, the rest kept;
 * a bend as the lane holds it; one undo with the notes */
static void test_midi_ctls(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *keys_track = daw_track_add(song, "Keys", DAW_TRACK_MIDI, -1);
  DAW_HISTORY *history = daw_history_new(song, 10);
  const int64_t Q = DAW_PPQN;
  DAW_CLIP *clip = daw_clip_add(keys_track, 0, 4 * Q);

  daw_clip_ctl_add(clip, DAW_EV_CC, 74, 0, 0.1f);      /* before: kept */
  daw_clip_ctl_add(clip, DAW_EV_CC, 74, Q + 10, 0.9f); /* inside: replaced */
  daw_clip_ctl_add(clip, DAW_EV_CC, 74, 3 * Q, 0.3f);  /* after: kept */
  const int64_t m1[][2] = {{0, 0}};
  const int64_t n1[][3] = {{1, 60, Q / 2}, {0, 60, Q}};
  DAW_CAPTURE *capture = take(keys_track->id, m1, 1, 4 * BEAT, n1, 2);

  daw_capture_ctl(capture, 0, Q, DAW_EV_CC, 74, 0.25f);
  daw_capture_ctl(capture, 0, Q + Q / 2, DAW_EV_CC, 74, 0.5f);
  daw_capture_ctl(capture, 0, 2 * Q, DAW_EV_CC, 74, 0.75f);
  daw_capture_ctl(capture, 0, Q, DAW_EV_BEND, 0, 0.5f);
  daw_capture_ctl(capture, 0, 9 * Q, DAW_EV_CC, 1, 1.0f); /* past every clip */
  char terr[128];
  char *before = daw_project_text(song, NULL, terr, sizeof terr);
  daw_edit_begin(history, "Record", 0);
  const int count =
      daw_ui_take_notes(history, song, keys_track, capture, NULL, NULL);
  daw_edit_end(history);
  size_t f74;
  size_t fb;
  size_t frame1;
  const size_t n74 = daw_clip_ctl_lane(clip, DAW_EV_CC, 74, &f74);
  const size_t bytes = daw_clip_ctl_lane(clip, DAW_EV_BEND, 0, &fb);

  DAW_TEST_ASSERT(count == 5 && n74 == 5 && clip->ctls[f74].tick == 0 &&
                      clip->ctls[f74 + 1].tick == Q &&
                      clip->ctls[f74 + 1].value == 0.25f &&
                      clip->ctls[f74 + 1].shape == DAW_AUTO_HOLD &&
                      clip->ctls[f74 + 3].tick == 2 * Q &&
                      clip->ctls[f74 + 4].tick == 3 * Q,
                  "CC 74: the take's three held over beat 2-3 (the 0.9 there "
                  "gone), the points either side kept (%d, %zu)",
                  count, n74);
  DAW_TEST_ASSERT(bytes == 1 && clip->ctls[fb].value == 0.5f &&
                      daw_clip_ctl_lane(clip, DAW_EV_CC, 1, &frame1) == 0,
                  "the bend its lane; past every clip: not kept");
  daw_history_undo(history);
  char *undone = daw_project_text(song, NULL, terr, sizeof terr);

  DAW_TEST_ASSERT(before && undone && !strcmp(before, undone),
                  "one undo: the notes and the lanes as they were");
  free(before);
  free(undone);
  daw_capture_free(capture);
  daw_history_free(history);
  daw_project_free(song);
}

static void test_midi_place(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *keys_track = daw_track_add(song, "Keys", DAW_TRACK_MIDI, -1);
  DAW_HISTORY *history = daw_history_new(song, 10);
  const int64_t Q = DAW_PPQN;
  /* beats 1-4 played, two notes */
  const int64_t m1[][2] = {{0, 0}};
  const int64_t n1[][3] = {
      {1, 60, Q / 2}, {0, 60, Q}, {1, 64, 2 * Q}, {0, 64, 3 * Q}};
  DAW_CAPTURE *capture = take(keys_track->id, m1, 1, 4 * BEAT, n1, 4);
  int64_t span[2] = {INT64_MAX, INT64_MIN};
  daw_edit_begin(history, "Record", 0);
  int count = daw_ui_take_notes(history, song, keys_track, capture, NULL, span);

  daw_edit_end(history);
  DAW_TEST_ASSERT(count == 2 && keys_track->n_clips == 1 &&
                      keys_track->clips[0]->start == 0 &&
                      keys_track->clips[0]->length == 4 * Q &&
                      keys_track->clips[0]->n_notes == 2,
                  "a clip across what was played, the notes in it (%d)", count);
  DAW_TEST_ASSERT(keys_track->n_clips == 1 &&
                      keys_track->clips[0]->notes[0].start == Q / 2 &&
                      keys_track->clips[0]->notes[0].length == Q / 2 &&
                      keys_track->clips[0]->notes[1].start == 2 * Q &&
                      span[0] == 0 && span[1] == 4 * Q,
                  "where they were played, as long; the span the clip");
  daw_capture_free(capture);

  /* again over beats 3-6: the first two into the clip there (overdub),
   * a clip made for the rest */
  const int64_t m2[][2] = {{0, 2 * BEAT}};
  const int64_t n2[][3] = {{1, 60, 2 * Q},
                           {0, 60, 2 * Q + Q / 2},
                           {1, 67, 5 * Q},
                           {0, 67, 5 * Q + 10}};

  capture = take(keys_track->id, m2, 1, 4 * BEAT, n2, 4);
  daw_edit_begin(history, "Record", 0);
  count = daw_ui_take_notes(history, song, keys_track, capture, NULL, NULL);
  daw_edit_end(history);
  const int at = daw_arr_clip_at(keys_track, 0);
  const int found_at = daw_arr_clip_at(keys_track, 5 * Q);

  DAW_TEST_ASSERT(count == 2 && keys_track->n_clips == 2 && at >= 0 &&
                      found_at >= 0 && keys_track->clips[at]->n_notes == 3 &&
                      keys_track->clips[found_at]->start == 4 * Q &&
                      keys_track->clips[found_at]->length == 2 * Q &&
                      keys_track->clips[found_at]->n_notes == 1,
                  "overdubbed into the clip there, a clip made after it "
                  "(%zu clips)",
                  keys_track->n_clips);
  daw_capture_free(capture);
  daw_history_undo(history);
  daw_history_undo(history);
  DAW_TEST_ASSERT(keys_track->n_clips == 0, "each take one undo");

  /* a loop over beats 2-3, from beat 1, three passes: one clip, every
   * pass's notes in it */
  const int64_t m3[][2] = {{0, 0}, {2 * BEAT, BEAT}, {3 * BEAT, BEAT}};
  const int64_t n3[][3] = {{1, 60, Q / 4},     {0, 60, Q / 2},
                           {1, 62, Q + 10},    {0, 62, Q + 100},
                           {1, 64, Q + Q / 2}, {0, 64, 2 * Q - 1}};

  capture = take(keys_track->id, m3, 3, 4 * BEAT, n3, 6);
  daw_edit_begin(history, "Record", 0);
  count = daw_ui_take_notes(history, song, keys_track, capture, NULL, NULL);
  daw_edit_end(history);
  DAW_TEST_ASSERT(count == 3 && keys_track->n_clips == 1 &&
                      keys_track->clips[0]->start == 0 &&
                      keys_track->clips[0]->length == 2 * Q &&
                      keys_track->clips[0]->n_notes == 3,
                  "a loop's passes: one clip, all their notes");
  daw_capture_free(capture);
  daw_history_undo(history);

  /* punched on beats 2-3: only what starts inside, ended at its end */
  const int64_t punch[2] = {Q, 2 * Q};
  const int64_t n4[][3] = {
      {1, 60, Q / 2}, {0, 60, Q + 5}, {1, 62, Q + Q / 2}, {0, 62, 3 * Q}};

  capture = take(keys_track->id, m1, 1, 4 * BEAT, n4, 4);
  daw_edit_begin(history, "Record", 0);
  count = daw_ui_take_notes(history, song, keys_track, capture, punch, NULL);
  daw_edit_end(history);
  DAW_TEST_ASSERT(count == 1 && keys_track->n_clips == 1 &&
                      keys_track->clips[0]->start == Q &&
                      keys_track->clips[0]->length == Q &&
                      keys_track->clips[0]->notes[0].start == Q / 2 &&
                      keys_track->clips[0]->notes[0].length == Q / 2,
                  "punched: the brace's clip, its note cut at its end");
  daw_capture_free(capture);
  daw_history_undo(history);

  /* nothing played: no clip */
  capture = take(keys_track->id, m1, 1, 4 * BEAT, NULL, 0);
  daw_edit_begin(history, "Record", 0);
  count = daw_ui_take_notes(history, song, keys_track, capture, NULL, NULL);
  daw_edit_end(history);
  DAW_TEST_ASSERT(count == 0 && keys_track->n_clips == 0, "no notes: no clip");
  daw_capture_free(capture);

  /* a knob turned with no note: a clip across what was played, the CC in
   * it; a note's expression alone makes none */
  capture = take(keys_track->id, m1, 1, 4 * BEAT, NULL, 0);
  daw_capture_ctl(capture, 0, Q, DAW_EV_CC, 74, 0.25f);
  daw_edit_begin(history, "Record", 0);
  count = daw_ui_take_notes(history, song, keys_track, capture, NULL, NULL);
  daw_edit_end(history);
  size_t f74 = 0;

  DAW_TEST_ASSERT(
      count == 1 && keys_track->n_clips == 1 &&
          keys_track->clips[0]->start == 0 &&
          keys_track->clips[0]->length == 4 * Q &&
          daw_clip_ctl_lane(keys_track->clips[0], DAW_EV_CC, 74, &f74) == 1,
      "a controller alone: its clip made, the CC in it (%d)", count);
  daw_capture_free(capture);
  daw_history_undo(history);
  capture = take(keys_track->id, m1, 1, 4 * BEAT, NULL, 0);
  daw_capture_expr(capture, 0, Q, 60, 0, 1.0f);
  daw_edit_begin(history, "Record", 0);
  count = daw_ui_take_notes(history, song, keys_track, capture, NULL, NULL);
  daw_edit_end(history);
  DAW_TEST_ASSERT(count >= 0 && keys_track->n_clips == 0,
                  "a note's expression alone: no clip");
  daw_capture_free(capture);

  /* a SysEx dump with no note: its clip; outside a punch: none */
  static const uint8_t dump[] = {0xf0, 0x41, 0x10, 0x00, 0xf7};
  capture = take(keys_track->id, m1, 1, 4 * BEAT, NULL, 0);
  daw_capture_sysex(capture, 0, 2 * Q, dump, sizeof dump);
  daw_edit_begin(history, "Record", 0);
  count = daw_ui_take_notes(history, song, keys_track, capture, punch, NULL);
  daw_edit_end(history);
  DAW_TEST_ASSERT(count == 0 && keys_track->n_clips == 0,
                  "a SysEx outside the punch: no clip");
  daw_edit_begin(history, "Record", 0);
  count = daw_ui_take_notes(history, song, keys_track, capture, NULL, NULL);
  daw_edit_end(history);
  DAW_TEST_ASSERT(count == 1 && keys_track->n_clips == 1 &&
                      keys_track->clips[0]->n_sysex == 1 &&
                      keys_track->clips[0]->sysex[0].tick == 2 * Q,
                  "a SysEx alone: its clip made, the message in it (%d)",
                  count);
  daw_capture_free(capture);
  daw_history_free(history);
  daw_project_free(song);
}

/* take lanes (d4d): a loop's passes a lane each, the track's own lane as
 * before; a take over clips keeps them on a lane first; a single pass
 * over nothing makes none; a MIDI loop's passes a lane each with their
 * own notes */
static void test_lanes(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track = song->tracks[0];
  DAW_HISTORY *history = daw_history_new(song, 10);
  float *frame = calloc(10 * RATE, sizeof(float));
  DAW_SAMPLE *sample =
      daw_sample_add(song, "take.wav", frame, 10 * RATE, RATE, 1);
  sample->total = 10 * RATE;
  const DAW_CAPTURE_SEGMENT segs[3] = {{0, 300, 2 * BEAT},
                                       {BEAT, 300 + 2 * BEAT, BEAT},
                                       {BEAT, 300 + 3 * BEAT, BEAT / 2}};
  daw_edit_begin(history, "Record", 0);
  int lanes = daw_ui_take_lanes(history, song, track, sample, segs, 3, NULL);
  int made =
      daw_ui_take_place(history, song, track, sample, segs, 3, NULL, NULL);

  daw_edit_end(history);
  DAW_TEST_ASSERT(lanes == 3 && track->n_takes == 3 && track->takes_shown &&
                      made == 3,
                  "three passes: three lanes, shown; the track's own lane as "
                  "before (%d)",
                  lanes);
  DAW_TEST_ASSERT(track->n_takes == 3 && track->takes[0]->n_clips == 1 &&
                      track->takes[0]->clips[0]->start == 0 &&
                      track->takes[0]->clips[0]->length == 2 * DAW_PPQN &&
                      track->takes[1]->clips[0]->start == DAW_PPQN &&
                      track->takes[1]->clips[0]->offset == 300 + 2 * BEAT &&
                      track->takes[2]->clips[0]->length == DAW_PPQN / 2 &&
                      !strcmp(track->takes[2]->name, "Take 3"),
                  "each lane its pass, whole, from where it is in the file");
  daw_history_undo(history);
  DAW_TEST_ASSERT(track->n_takes == 0 && track->n_clips == 0,
                  "one undo takes the lanes back too");

  /* one pass over nothing: no lanes; one over that clip: it kept first */
  const DAW_CAPTURE_SEGMENT one = {0, 300, 2 * BEAT};
  daw_edit_begin(history, "Record", 0);
  lanes = daw_ui_take_lanes(history, song, track, sample, &one, 1, NULL);
  daw_ui_take_place(history, song, track, sample, &one, 1, NULL, NULL);
  daw_edit_end(history);
  DAW_TEST_ASSERT(lanes == 0 && track->n_takes == 0 && track->n_clips == 1,
                  "a single take over nothing: no lanes");
  const DAW_CAPTURE_SEGMENT over = {BEAT, 500 + 4 * BEAT, 2 * BEAT};

  daw_edit_begin(history, "Record", 0);
  lanes = daw_ui_take_lanes(history, song, track, sample, &over, 1, NULL);
  daw_ui_take_place(history, song, track, sample, &over, 1, NULL, NULL);
  daw_edit_end(history);
  DAW_TEST_ASSERT(lanes == 1 && track->n_takes == 2 &&
                      track->takes[0]->n_clips == 1 &&
                      track->takes[0]->clips[0]->offset == 300 &&
                      track->takes[0]->clips[0]->length == 2 * DAW_PPQN &&
                      track->takes[1]->clips[0]->offset == 500 + 4 * BEAT,
                  "over a clip: it kept whole on Take 1, the take on Take 2");
  daw_history_free(history);
  daw_project_free(song);

  /* MIDI: three passes (a loop over beats 2-3 from beat 1) */
  song = project();
  DAW_TRACK *keys_track = daw_track_add(song, "Keys", DAW_TRACK_MIDI, -1);
  history = daw_history_new(song, 10);
  const int64_t Q = DAW_PPQN;
  const int64_t m3[][2] = {{0, 0}, {2 * BEAT, BEAT}, {3 * BEAT, BEAT}};
  const int64_t n3[][3] = {{1, 60, Q / 4},     {0, 60, Q / 2},
                           {1, 62, Q + 10},    {0, 62, Q + 100},
                           {1, 64, Q + Q / 2}, {0, 64, 2 * Q - 1}};
  DAW_CAPTURE *capture = take(keys_track->id, m3, 3, 4 * BEAT, n3, 6);
  const uint16_t pass[6] = {0, 0, 1, 1, 2, 2};

  for (int i = 0; i < 6; i++) {
    capture->notes[i].pass = pass[i];
  }

  daw_edit_begin(history, "Record", 0);
  lanes = daw_ui_take_note_lanes(history, song, keys_track, capture, NULL);
  int notes = daw_ui_take_notes(history, song, keys_track, capture, NULL, NULL);

  daw_edit_end(history);
  DAW_TEST_ASSERT(lanes == 3 && notes == 3 && keys_track->n_takes == 3 &&
                      keys_track->n_clips == 1 &&
                      keys_track->clips[0]->n_notes == 3,
                  "three passes: three lanes; the track's clip all of them");
  DAW_TEST_ASSERT(keys_track->n_takes == 3 &&
                      keys_track->takes[0]->clips[0]->start == 0 &&
                      keys_track->takes[0]->clips[0]->length == 2 * Q &&
                      keys_track->takes[0]->clips[0]->n_notes == 1 &&
                      keys_track->takes[1]->clips[0]->start == Q &&
                      keys_track->takes[1]->clips[0]->n_notes == 1 &&
                      keys_track->takes[1]->clips[0]->notes[0].pitch == 62 &&
                      keys_track->takes[1]->clips[0]->notes[0].start == 10 &&
                      keys_track->takes[2]->clips[0]->notes[0].pitch == 64,
                  "each lane its pass's notes");
  daw_capture_free(capture);
  const int64_t m1[][2] = {{0, 0}};

  capture = take(keys_track->id, m1, 1, 4 * BEAT, n3, 2);
  daw_edit_begin(history, "Record", 0);
  lanes = daw_ui_take_note_lanes(history, song, keys_track, capture, NULL);
  daw_edit_end(history);
  DAW_TEST_ASSERT(lanes == 0 && keys_track->n_takes == 3,
                  "a single pass: no lanes (its notes the overdub's)");
  daw_capture_free(capture);
  daw_history_free(history);
  daw_project_free(song);
}

static void test_step(void) {
  DAW_UI_STEP step = {0};
  int a = daw_ui_step_input(&step, 1, 60);
  int b = daw_ui_step_input(&step, 1, 64);
  int c = daw_ui_step_input(&step, 0, 60);
  int d = daw_ui_step_input(&step, 0, 64);

  DAW_TEST_ASSERT(!a && !b && !c && d,
                  "a chord: the marker on once its last key is up");
  DAW_TEST_ASSERT(!daw_ui_step_input(&step, 0, 64) &&
                      !daw_ui_step_input(&step, 0, 50),
                  "an off without its on: nothing");
  daw_ui_step_input(&step, 1, 200);
  DAW_TEST_ASSERT(daw_ui_step_input(&step, 0, 200 & 0x7f),
                  "a pitch past 127 kept in range");
}

/* m3: two MIDI tracks recording at once, each what it heard -- a's
 * port 1, b's every port's channel 2 --, a lane each; the keyboard's
 * note on b's; each track's take its own notes */
static void test_midi_several(void) {
  DAW_PROJECT *song = project();
  DAW_TRACK *track_a = daw_track_add(song, "A", DAW_TRACK_MIDI, -1);
  DAW_TRACK *track_b = daw_track_add(song, "B", DAW_TRACK_MIDI, -1);
  const DAW_TEMPO_MAP *tempo_map = &song->tempo;
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);
  daw_engine_install(engine, song, err, sizeof err);
  const DAW_ENGINE_LISTENER listeners[] = {
      {track_a->id, 1, 0, 1, 0, 0},
      {track_b->id, DAW_MIDI_PORT_ANY, 2, 0, 0, 0}};
  daw_engine_midi_listen(engine, listeners, 2);
  const int before = atomic_load(&daw_rt_violations);
  DAW_CAPTURE *capture = daw_capture_new(0, 1);

  capture->midi_track[0] = track_a->id;
  capture->midi_track[1] = track_b->id;
  capture->n_midi = 2;
  capture->midi_latency = MLAT;
  daw_engine_record(engine, capture);
  daw_engine_play(engine);
  cycles(engine, 10);
  /* port 1, channel 1: a's; port 1, channel 2: both; port 2's channel
   * 2: b's */
  DAW_MIDI_EVENT in[] = {{100, DAW_MIDI_NOTE_ON, 0, 60, 0.5f, 1, 0, NULL},
                         {100, DAW_MIDI_NOTE_ON, 1, 62, 0.5f, 1, 0, NULL},
                         {100, DAW_MIDI_NOTE_ON, 1, 64, 0.5f, 2, 0, NULL}};

  daw_engine_midi(engine, in, 3); /* frame 2660 */
  cycles(engine, 10);
  DAW_MIDI_EVENT out[] = {{0, DAW_MIDI_NOTE_OFF, 0, 60, 0, 1, 0, NULL},
                          {0, DAW_MIDI_NOTE_OFF, 1, 62, 0, 1, 0, NULL},
                          {0, DAW_MIDI_NOTE_OFF, 1, 64, 0, 2, 0, NULL},
                          {0, DAW_MIDI_CC, 1, 74, 0.5f, 2, 0, NULL}};

  daw_engine_midi(engine, out, 4); /* 5120 */
  cycles(engine, 2);
  daw_engine_note(engine, track_b->id,
                  (DAW_NOTE_EVENT){1, 67, 0.8f, 0}); /* 5632 */
  cycles(engine, 2);
  daw_engine_note(engine, track_b->id,
                  (DAW_NOTE_EVENT){0, 67, 0.0f, 0}); /* 6144 */
  cycles(engine, 4);
  daw_engine_stop(engine);
  cycles(engine, 2);
  const int64_t on = daw_tempo_map_tick(tempo_map, 2660 - MLAT);
  const int64_t off = daw_tempo_map_tick(tempo_map, 5120 - MLAT);
  int got[2][128] = {{0}};
  int bad = 0;

  for (uint32_t i = 0; i < atomic_load(&capture->n_notes); i++) {
    const DAW_CAPTURE_NOTE *note = &capture->notes[i];
    got[note->lane][note->pitch]++;
    bad |= note->pitch < 67 && note->tick != (note->on ? on : off);
  }

  DAW_TEST_ASSERT(atomic_load(&capture->done) && !bad && got[0][60] == 2 &&
                      got[0][62] == 2 && got[0][64] == 0 && got[1][60] == 0 &&
                      got[1][62] == 2 && got[1][64] == 2 && got[1][67] == 2 &&
                      atomic_load(&capture->n_notes) == 10,
                  "each lane what its track heard (b recording only, its "
                  "monitoring off), the keyboard's on b's");
  DAW_TEST_ASSERT(atomic_load(&capture->n_ctls) == 1 &&
                      capture->ctls[0].lane == 1,
                  "the controller on b's lane alone");
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "recorded without allocating or locking");
  DAW_HISTORY *history = daw_history_new(song, 10);
  daw_edit_begin(history, "Record tracks", 0);
  const int count_a =
      daw_ui_take_notes(history, song, track_a, capture, NULL, NULL);
  const int count_b =
      daw_ui_take_notes(history, song, track_b, capture, NULL, NULL);

  daw_edit_end(history);
  DAW_TEST_ASSERT(count_a == 2 && count_b == 4 && track_a->n_clips == 1 &&
                      track_b->n_clips == 1 &&
                      track_a->clips[0]->n_notes == 2 &&
                      track_b->clips[0]->n_notes == 3,
                  "each track's take its own notes (%d, %d)", count_a, count_b);
  daw_history_free(history);
  daw_capture_free(capture);
  daw_engine_free(engine);
  daw_project_free(song);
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

  if (daw_test_rm_rf(dir) != 0) {
    return 1;
  }

  return daw_test_summary();
}
