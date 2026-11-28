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
static DAW_PROJECT *song(uint64_t head, DAW_DEVICE **dev) {
  DAW_PROJECT *p = daw_project_new(RATE);
  char err[256];
  DAW_SAMPLE *s = daw_sample_load(p, path, head, err, sizeof err);
  DAW_KEYMAP *k = daw_keymap_add(p, "long");
  DAW_REGION *r = daw_keymap_region(k, s);
  r->root = 60;
  DAW_TRACK *t = daw_track_add(p, "smp", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *d = daw_chain_add(&t->chain, "daw.sampler");
  d->data = k;
  daw_device_set(d, "velocity", 0.0f);
  DAW_CLIP *c = daw_clip_add(t, 0, DAW_PPQN * 16);
  daw_clip_note(c, 0, DAW_PPQN * 6, 60, 1.0f);
  daw_clip_note(c, DAW_PPQN / 2, DAW_PPQN * 4, 72, 0.8f);
  daw_clip_note(c, DAW_PPQN * 3, DAW_PPQN * 2, 55, 0.6f);
  daw_clip_note(c, DAW_PPQN * 7, DAW_PPQN * 3, 67, 0.9f);
  p->length = DAW_PPQN * 12;
  if (dev) {
    *dev = d;
  }
  return p;
}

static size_t render(DAW_PROJECT *p, const DAW_HOST *host, float *out,
                     size_t max) {
  DAW_RENDER r;
  char err[256];
  if (!daw_render_open_host(&r, p, 500, host, err, sizeof err)) {
    printf("render: %s\n", err);
    return 0;
  }
  size_t n = 0, got;
  while ((got = daw_render_next(&r, out + 2 * n,
                                max - n < 777 ? max - n : 777)) > 0) {
    n += got; /* odd blocks: the pump between them all */
  }
  daw_render_close(&r);
  return n;
}

static int all_free(const DAW_STREAMS *s) {
  for (int i = 0; i < DAW_STREAM_SLOTS; i++) {
    if (atomic_load(&s->slot[i].state) != DAW_SLOT_FREE) {
      return 0;
    }
  }
  return 1;
}

static void test_offline(float *whole, float *streamed, size_t max) {
  DAW_PROJECT *a = song(0, NULL);
  DAW_TEST_ASSERT(!a->samples[0]->streamed &&
                      a->samples[0]->frame_count == 3 * 44100,
                  "head 0: the sample whole, not streamed");
  size_t na = render(a, NULL, whole, max);

  DAW_PROJECT *b = song(HEAD, NULL);
  DAW_TEST_ASSERT(b->samples[0]->streamed && b->samples[0]->frame_count == HEAD,
                  "a head of %d: streamed past it", HEAD);
  DAW_STREAMS *s = daw_streams_new();
  DAW_STREAMER *r = daw_streamer_new(s);
  DAW_HOST host = {.streams = s, .pump = daw_streamer_pump_cb, .pump_user = r};
  size_t nb = render(b, &host, streamed, max);
  double e = 0;
  for (size_t i = 0; i < na * 2; i++) {
    e += (double)whole[i] * whole[i];
  }
  DAW_TEST_ASSERT(na == nb && na > RATE * 6 && e > 100.0 &&
                      memcmp(whole, streamed, na * 2 * sizeof(float)) == 0,
                  "offline, pumped between blocks: the same bits as whole "
                  "(%zu frames)",
                  na);
  DAW_TEST_ASSERT(atomic_load(&s->underruns) == 0 &&
                      atomic_load(&s->refused) == 0,
                  "no underrun, no slot refused");
  daw_streamer_pump(r);
  DAW_TEST_ASSERT(all_free(s), "the voices ended: every slot free again");

  /* no host: the head alone */
  size_t nc = render(b, NULL, streamed, max);
  /* the first two notes' heads end by 0.3 s, the third starts at 1.5 */
  float tail = 0.0f;
  for (size_t i = (size_t)(RATE * 0.4); i < (size_t)(RATE * 1.45); i++) {
    tail = fabsf(streamed[2 * i]) > tail ? fabsf(streamed[2 * i]) : tail;
  }
  DAW_TEST_ASSERT(nc == na && tail == 0.0f,
                  "no host: the heads play, then silence until the next "
                  "note");
  daw_streamer_free(r);
  daw_streams_free(s);
  daw_project_free(a);
  daw_project_free(b);
}

/* the live way: a sampler instance processed block by block at about
 * realtime, the reader's thread keeping its rings ahead */
static void test_thread(const float *whole) {
  DAW_PROJECT *b = song(HEAD, NULL);
  DAW_STREAMS *s = daw_streams_new();
  DAW_STREAMER *r = daw_streamer_new(s);
  DAW_HOST host = {.streams = s};
  char err[256];
  DAW_PLAN *pl = daw_plan_build_host(b, NULL, &host, err, sizeof err);
  DAW_TEST_ASSERT(pl && daw_streamer_start(r), "a plan and the reader running");
  /* the song's first note alone, as the render plays it */
  DAW_PROJECT *a = song(0, NULL);
  a->tracks[0]->clips[0]->n_notes = 1;
  static float ref[2 * RATE * 4], got[2 * RATE * 4];
  size_t n = render(a, NULL, ref, RATE * 4);
  DAW_NOTE_EVENT on = {1, 60, 1.0f, 0};
  daw_plan_note(pl, 0, &on);
  DAW_TRANSPORT tr = {RATE, 1, 0, 0.0, 120.0, 4, 0, 0,
                      0,    0, 4, 0.0, NULL,  0, 0};
  const struct timespec block = {0, 5 * 1000 * 1000};
  uint32_t off_at = (uint32_t)daw_tempo_map_frame(&b->tempo, DAW_PPQN * 6);
  for (size_t at = 0; at < n; at += 512) {
    uint32_t k = n - at < 512 ? (uint32_t)(n - at) : 512;
    if (at <= off_at && at + k > off_at) {
      k = off_at - (uint32_t)at; /* the note off on its frame */
      if (k == 0) {
        DAW_NOTE_EVENT off = {0, 60, 0.0f, 0};
        daw_plan_note(pl, 0, &off);
        k = n - at < 512 ? (uint32_t)(n - at) : 512;
      }
    }
    daw_rt_guarded = 1;
    daw_plan_process(pl, got + 2 * at, k, &tr);
    daw_rt_guarded = 0;
    at -= 512 - k;
    nanosleep(&block, NULL); /* ~realtime: 512 frames are 10.7 ms */
  }
  DAW_TEST_ASSERT(memcmp(ref, got, n * 2 * sizeof(float)) == 0,
                  "live with the reader's thread: the same bits as whole");
  DAW_TEST_ASSERT(atomic_load(&s->underruns) == 0, "... no underrun (%u)",
                  atomic_load(&s->underruns));
  (void)whole;

  /* an instance freed with a voice still on: fini lets its slot go */
  DAW_NOTE_EVENT again = {1, 64, 1.0f, 0};
  daw_plan_note(pl, 0, &again);
  daw_plan_process(pl, got, 256, &tr);
  daw_streamer_free(r); /* the thread stopped: the pump's turn */
  r = daw_streamer_new(s);
  int claimed = 0;
  for (int i = 0; i < DAW_STREAM_SLOTS; i++) {
    claimed += atomic_load(&s->slot[i].state) == DAW_SLOT_CLAIMED;
  }
  daw_plan_free(pl);
  daw_streamer_pump(r);
  DAW_TEST_ASSERT(claimed == 1 && all_free(s),
                  "a sounding voice's slot freed with its instance (fini)");
  daw_streamer_free(r);
  daw_streams_free(s);
  daw_project_free(a);
  daw_project_free(b);
}

static void test_refused(void) {
  DAW_STREAMS *s = daw_streams_new();
  DAW_SAMPLE smp = {0};
  smp.channels = 1;
  int n = 0;
  while (daw_stream_claim(s, &smp, 0) >= 0 && n < 1000) {
    n++;
  }
  DAW_TEST_ASSERT(n == DAW_STREAM_SLOTS && atomic_load(&s->refused) == 1,
                  "%d slots, then refused (counted)", DAW_STREAM_SLOTS);
  DAW_PROJECT *b = song(HEAD, NULL);
  DAW_HOST host = {.streams = s};
  static float out[2 * RATE * 8];
  size_t got = render(b, &host, out, RATE * 8);
  DAW_TEST_ASSERT(got > 0 && atomic_load(&s->refused) > 1,
                  "every slot taken: its voices play their heads, no crash");
  daw_project_free(b);
  daw_streams_free(s);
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
  FILE *f = fopen(path, "r+b");
  if (!f) {
    return 1;
  }
  fseek(f, 44, SEEK_SET);
  for (int i = 0; i < 3 * 44100; i++) {
    double t = i / 44100.0;
    long v =
        lround(0.5 * sin(2.0 * M_PI * (110.0 * t + 60.0 * t * t)) * 32767.0);
    unsigned char b[2];
    fx_u16(b, (unsigned)(v & 0xffff));
    fwrite(b, 1, 2, f);
  }
  fclose(f);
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
