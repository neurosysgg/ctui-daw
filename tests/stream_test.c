/* Streaming (engine/stream.h, io/streamer.c): a song rendered from a
 * sample streamed past a short head is the same bits as from the sample
 * whole -- offline with the pump, and live with the reader's thread
 * (under rt_guard); slots come back when voices end, when an instance
 * is freed (fini), and none taken plays the head alone. */

#define _DEFAULT_SOURCE

#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/instruments/sampler_device.h"
#include "engine/model.h"
#include "engine/plan/plan.h"
#include "engine/render.h"
#include "engine/stream.h"
#include "import/sample_load.h"
#include "io/streamer.h"
#include "rt_guard.h"
#include "wav_fixture.h"

#define RATE 48000
#define HEAD 4096

static char path[256];

/* a song on one sampler track: notes across the head's end, an octave
 * up (twice the frames a frame), held long, overlapping */
static DAW_PROJECT *song(uint64_t head, DAW_DEVICE **device) {
  DAW_PROJECT *project = daw_project_new(RATE);
  char err[256];
  DAW_SAMPLE *sample = daw_sample_load(project, path, head, err, sizeof err);
  DAW_KEYMAP *keymap = daw_keymap_add(project, "long");
  DAW_REGION *region = daw_keymap_region(keymap, sample);
  region->root = 60;
  DAW_TRACK *smp_track = daw_track_add(project, "smp", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *sampler = daw_chain_add(&smp_track->chain, "daw.sampler");

  sampler->data = keymap;
  daw_device_set(sampler, "velocity", 0.0f);
  DAW_CLIP *clip = daw_clip_add(smp_track, 0, DAW_PPQN * 16);

  daw_clip_note(clip, 0, DAW_PPQN * 6, 60, 1.0f);
  daw_clip_note(clip, DAW_PPQN / 2, DAW_PPQN * 4, 72, 0.8f);
  daw_clip_note(clip, DAW_PPQN * 3, DAW_PPQN * 2, 55, 0.6f);
  daw_clip_note(clip, DAW_PPQN * 7, DAW_PPQN * 3, 67, 0.9f);
  project->length = DAW_PPQN * 12;

  if (device) {
    *device = sampler;
  }

  return project;
}

static size_t render(DAW_PROJECT *project, const DAW_HOST *host, float *out,
                     size_t max) {
  DAW_RENDER render;
  char err[256];

  if (!daw_render_open_host(&render, project, 500, host, err, sizeof err)) {
    printf("render: %s\n", err);
    return 0;
  }

  size_t len = 0;
  size_t got;

  while ((got = daw_render_next(&render, out + 2 * len,
                                max - len < 777 ? max - len : 777)) > 0) {
    len += got; /* odd blocks: the pump between them all */
  }

  daw_render_close(&render);
  return len;
}

static int all_free(const DAW_STREAMS *streams) {
  for (int i = 0; i < DAW_STREAM_SLOTS; i++) {
    if (atomic_load(&streams->slot[i].state) != DAW_SLOT_FREE) {
      return 0;
    }
  }

  return 1;
}

static void test_offline(float *whole, float *streamed, size_t max) {
  DAW_PROJECT *other = song(0, NULL);
  DAW_TEST_ASSERT(!other->samples[0]->streamed &&
                      other->samples[0]->frame_count == 3 * 44100,
                  "head 0: the sample whole, not streamed");
  size_t count_a = render(other, NULL, whole, max);

  DAW_PROJECT *second_project = song(HEAD, NULL);
  DAW_TEST_ASSERT(second_project->samples[0]->streamed &&
                      second_project->samples[0]->frame_count == HEAD,
                  "a head of %d: streamed past it", HEAD);
  DAW_STREAMS *streams = daw_streams_new();
  DAW_STREAMER *streamer = daw_streamer_new(streams);
  DAW_HOST host = {
      .streams = streams, .pump = daw_streamer_pump_cb, .pump_user = streamer};
  size_t count_b = render(second_project, &host, streamed, max);
  double e = 0;

  for (size_t i = 0; i < count_a * 2; i++) {
    e += (double)whole[i] * whole[i];
  }

  DAW_TEST_ASSERT(count_a == count_b && count_a > RATE * 6 && e > 100.0 &&
                      memcmp(whole, streamed, count_a * 2 * sizeof(float)) == 0,
                  "offline, pumped between blocks: the same bits as whole "
                  "(%zu frames)",
                  count_a);
  DAW_TEST_ASSERT(atomic_load(&streams->underruns) == 0 &&
                      atomic_load(&streams->refused) == 0,
                  "no underrun, no slot refused");
  daw_streamer_pump(streamer);
  DAW_TEST_ASSERT(all_free(streams), "the voices ended: every slot free again");

  /* no host: the head alone */
  size_t nc = render(second_project, NULL, streamed, max);
  /* the first two notes' heads end by 0.3 s, the third starts at 1.5 */
  float tail = 0.0f;

  for (size_t i = (size_t)(RATE * 0.4); i < (size_t)(RATE * 1.45); i++) {
    tail = fabsf(streamed[2 * i]) > tail ? fabsf(streamed[2 * i]) : tail;
  }

  DAW_TEST_ASSERT(nc == count_a && tail == 0.0f,
                  "no host: the heads play, then silence until the next "
                  "note");
  daw_streamer_free(streamer);
  daw_streams_free(streams);
  daw_project_free(other);
  daw_project_free(second_project);
}

/* the live way: a sampler instance processed block by block at about
 * realtime, the reader's thread keeping its rings ahead */
static void test_thread(const float *whole) {
  DAW_PROJECT *other = song(HEAD, NULL);
  DAW_STREAMS *streams = daw_streams_new();
  DAW_STREAMER *streamer = daw_streamer_new(streams);
  DAW_HOST host = {.streams = streams};
  char err[256];
  DAW_PLAN *plan = daw_plan_build_host(other, NULL, &host, err, sizeof err);
  DAW_TEST_ASSERT(plan && daw_streamer_start(streamer),
                  "a plan and the reader running");
  /* the song's first note alone, as the render plays it */
  DAW_PROJECT *second_project = song(0, NULL);
  second_project->tracks[0]->clips[0]->n_notes = 1;
  static float ref[2 * RATE * 4];
  static float got[2 * RATE * 4];
  size_t count = render(second_project, NULL, ref, RATE * 4);
  DAW_NOTE_EVENT on = {1, 60, 1.0f, 0};
  daw_plan_note(plan, 0, &on);
  DAW_TRANSPORT transport = {RATE, 1, 0, 0.0, 120.0, 4, 0, 0,
                             0,    0, 4, 0.0, NULL,  0, 0};
  const struct timespec block = {0, 5 * 1000 * 1000};
  uint32_t off_at = (uint32_t)daw_tempo_map_frame(&other->tempo, DAW_PPQN * 6);

  for (size_t at = 0; at < count; at += 512) {
    uint32_t part = count - at < 512 ? (uint32_t)(count - at) : 512;
    if (at <= off_at && at + part > off_at) {
      part = off_at - (uint32_t)at; /* the note off on its frame */
      if (part == 0) {
        DAW_NOTE_EVENT off = {0, 60, 0.0f, 0};
        daw_plan_note(plan, 0, &off);
        part = count - at < 512 ? (uint32_t)(count - at) : 512;
      }
    }

    daw_rt_guarded = 1;
    daw_plan_process(plan, got + 2 * at, part, &transport);
    daw_rt_guarded = 0;
    at -= 512 - part;
    nanosleep(&block, NULL); /* ~realtime: 512 frames are 10.7 ms */
  }

  DAW_TEST_ASSERT(memcmp(ref, got, count * 2 * sizeof(float)) == 0,
                  "live with the reader's thread: the same bits as whole");
  DAW_TEST_ASSERT(atomic_load(&streams->underruns) == 0, "... no underrun (%u)",
                  atomic_load(&streams->underruns));
  (void)whole;

  /* an instance freed with a voice still on: fini lets its slot go */
  DAW_NOTE_EVENT again = {1, 64, 1.0f, 0};
  daw_plan_note(plan, 0, &again);
  daw_plan_process(plan, got, 256, &transport);
  daw_streamer_free(streamer); /* the thread stopped: the pump's turn */
  streamer = daw_streamer_new(streams);
  int claimed = 0;

  for (int i = 0; i < DAW_STREAM_SLOTS; i++) {
    claimed += atomic_load(&streams->slot[i].state) == DAW_SLOT_CLAIMED;
  }

  daw_plan_free(plan);
  daw_streamer_pump(streamer);
  DAW_TEST_ASSERT(claimed == 1 && all_free(streams),
                  "a sounding voice's slot freed with its instance (fini)");
  daw_streamer_free(streamer);
  daw_streams_free(streams);
  daw_project_free(second_project);
  daw_project_free(other);
}

static void test_refused(void) {
  DAW_STREAMS *streams = daw_streams_new();
  DAW_SAMPLE sample = {0};
  sample.channels = 1;
  int count = 0;

  while (daw_stream_claim(streams, &sample, 0) >= 0 && count < 1000) {
    count++;
  }

  DAW_TEST_ASSERT(count == DAW_STREAM_SLOTS &&
                      atomic_load(&streams->refused) == 1,
                  "%d slots, then refused (counted)", DAW_STREAM_SLOTS);
  DAW_PROJECT *other = song(HEAD, NULL);
  DAW_HOST host = {.streams = streams};
  static float out[2 * RATE * 8];
  size_t got = render(other, &host, out, RATE * 8);

  DAW_TEST_ASSERT(got > 0 && atomic_load(&streams->refused) > 1,
                  "every slot taken: its voices play their heads, no crash");
  daw_project_free(other);
  daw_streams_free(streams);
}

int main(void) {
  char dir[] = "/tmp/daw-stream-XXXXXX";
  if (!mkdtemp(dir)) {
    return 1;
  }

  snprintf(path, sizeof path, "%s/long.wav", dir);
  /* three seconds at 44.1 kHz that change all along (a chirp), so a
   * frame out of place shows */
  fx_wav(path, 44100, 3 * 44100, 220.0, 0.5, -1);
  /* the chirp: rewrite the data in place */
  FILE *file = fopen(path, "r+b");

  if (!file) {
    return 1;
  }

  fseek(file, 44, SEEK_SET);
  for (int i = 0; i < 3 * 44100; i++) {
    double t = i / 44100.0;
    long value =
        lround(0.5 * sin(2.0 * M_PI * (110.0 * t + 60.0 * t * t)) * 32767.0);
    unsigned char bytes[2];

    fx_u16(bytes, (unsigned)(value & 0xffff));
    fwrite(bytes, 1, 2, file);
  }

  fclose(file);
  size_t max = (size_t)RATE * 12;
  float *whole = calloc(2 * max, sizeof(float));
  float *streamed = calloc(2 * max, sizeof(float));

  test_offline(whole, streamed, max);
  test_thread(whole);
  test_refused();
  DAW_TEST_ASSERT(daw_rt_violations == 0,
                  "the realtime side allocated and locked nothing (%d)",
                  (int)daw_rt_violations);
  free(whole);
  free(streamed);
  unlink(path);
  rmdir(dir);

  return daw_test_summary();
}
