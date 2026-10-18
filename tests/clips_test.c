/* Audio clips (engine/clips.h, d3d): a clip plays its sample from its
 * offset on, at its gain, through its fades, cut at its end and the
 * sample's; streamed past a short head it's the same bits as whole --
 * offline with the pump, and live with the reader's thread around a loop,
 * from a stop, and across a new plan (the player kept); its slots come
 * back when its plan goes. */

#define _DEFAULT_SOURCE

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/model.h"
#include "engine/plan.h"
#include "engine/render.h"
#include "engine/stream.h"
#include "import/sample_load.h"
#include "io/streamer.h"
#include "rt_guard.h"
#include "wav_fixture.h"

#define RATE 48000
#define BEAT 24000 /* frames a beat at 120 BPM */
#define HEAD 4096

static char path[256];

static size_t render(DAW_PROJECT *p, const DAW_HOST *host, float *out,
                     size_t max) {
  DAW_RENDER r;
  char err[256];
  if (!daw_render_open_host(&r, p, 0, host, err, sizeof err)) {
    printf("render: %s\n", err);
    return 0;
  }
  size_t n = 0, got;
  while ((got = daw_render_next(&r, out + 2 * n,
                                max - n < 777 ? max - n : 777)) > 0) {
    n += got;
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

static int claimed(const DAW_STREAMS *s) {
  int n = 0;
  for (int i = 0; i < DAW_STREAM_SLOTS; i++) {
    n += atomic_load(&s->slot[i].state) == DAW_SLOT_CLAIMED;
  }
  return n;
}

/* --- in memory -------------------------------------------------------------- */

static void test_memory(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  float *x = malloc((size_t)RATE * 2 * sizeof(float));
  for (int i = 0; i < RATE; i++) {
    x[2 * i] = (float)sin(i * 0.01) * 0.8f;
    x[2 * i + 1] = -x[2 * i];
  }
  DAW_SAMPLE *s = daw_sample_add(p, "mem", x, RATE, RATE, 2);
  s->total = RATE;
  DAW_TRACK *t = daw_track_add(p, "audio", DAW_TRACK_AUDIO, -1);
  DAW_CLIP *c =
      daw_clip_add_audio(t, DAW_PPQN, DAW_PPQN * 2, s, 1000, RATE);
  DAW_TEST_ASSERT(c && c->sample == s && c->gain == 0.0f &&
                      c->fade_in == RATE * DAW_CLIP_FADE_MS / 1000 &&
                      c->fade_out == c->fade_in,
                  "a new audio clip: 0 dB, %d ms fades", DAW_CLIP_FADE_MS);
  c->gain = -6.0206f;
  c->fade_in = 100;
  c->fade_out = 200;
  p->length = DAW_PPQN * 8;
  static float out[2 * RATE * 4];
  size_t n = render(p, NULL, out, RATE * 4);
  DAW_TEST_ASSERT(n == RATE * 4, "rendered to the song's end (%zu)", n);
  float before = 0.0f;
  for (int i = 0; i < BEAT; i++) {
    before = fmaxf(before, fabsf(out[2 * i]) + fabsf(out[2 * i + 1]));
  }
  DAW_TEST_ASSERT(before == 0.0f && out[2 * BEAT] == 0.0f,
                  "silence before the clip, and on its first frame (the "
                  "fade in from 0)");
  const float g = 0.5f; /* -6.02 dB */
  float half = out[2 * (BEAT + 50)], want = x[2 * 1050] * g * 0.5f;
  DAW_TEST_ASSERT(fabsf(half - want) < 1e-6f,
                  "halfway through the fade in: half the gain (%g, %g)", half,
                  want);
  float mid = out[2 * (BEAT + 5000)];
  DAW_TEST_ASSERT(fabsf(mid - x[2 * 6000] * g) < 1e-6f &&
                      out[2 * (BEAT + 5000) + 1] == -mid,
                  "inside: the sample from its offset, at the gain, both "
                  "channels");
  /* 48000 - 1000 frames of sample: it runs out before the clip's end */
  const int end = BEAT + RATE - 1000;
  float last = out[2 * (end - 1)], want_last = x[2 * (RATE - 1)] * g / 200.0f;
  float after = 0.0f;
  for (int i = end; i < RATE * 4; i++) {
    after = fmaxf(after, fabsf(out[2 * i]) + fabsf(out[2 * i + 1]));
  }
  DAW_TEST_ASSERT(fabsf(last - want_last) < 1e-7f && after == 0.0f,
                  "the sample's end: the fade out's last frame, then "
                  "silence");

  /* a mono sample on both sides; a clip cut by the song's end */
  float *m = malloc(RATE * sizeof(float));
  for (int i = 0; i < RATE; i++) {
    m[i] = 0.25f;
  }
  DAW_SAMPLE *ms = daw_sample_add(p, "mono", m, RATE, RATE, 1);
  ms->total = RATE;
  t->n_clips = 0;
  daw_clip_free(c);
  c = daw_clip_add_audio(t, DAW_PPQN * 7, DAW_PPQN * 4, ms, 0, RATE);
  c->fade_in = c->fade_out = 0;
  n = render(p, NULL, out, RATE * 4);
  DAW_TEST_ASSERT(n == RATE * 4 && out[2 * (7 * BEAT)] == 0.25f &&
                      out[2 * (7 * BEAT) + 1] == 0.25f &&
                      out[2 * (RATE * 4 - 1)] == 0.25f,
                  "mono on both sides, played to the song's end");
  daw_project_free(p);
}

/* --- streamed ----------------------------------------------------------- */

/* clips over the head's end, past it, at frame 0 past it, and a second
 * track's crossing them */
static DAW_PROJECT *song(uint64_t head) {
  DAW_PROJECT *p = daw_project_new(RATE);
  char err[256];
  DAW_SAMPLE *s = daw_sample_load(p, path, head, err, sizeof err);
  if (!s) {
    printf("%s\n", err);
    return p;
  }
  s->total = 3 * RATE;
  DAW_TRACK *a = daw_track_add(p, "a", DAW_TRACK_AUDIO, -1);
  DAW_TRACK *b = daw_track_add(p, "b", DAW_TRACK_AUDIO, -1);
  daw_clip_add_audio(a, 0, DAW_PPQN, s, 0, RATE);
  daw_clip_add_audio(a, DAW_PPQN * 2, DAW_PPQN, s, 50000, RATE);
  daw_clip_add_audio(a, DAW_PPQN * 7 / 2, DAW_PPQN * 2, s, 2000, RATE);
  daw_clip_add_audio(b, 0, DAW_PPQN / 2, s, 60000, RATE);
  daw_clip_add_audio(b, DAW_PPQN, DAW_PPQN * 3, s, 90000, RATE)->gain = -3.0f;
  p->length = DAW_PPQN * 6;
  return p;
}

static void test_offline(float *whole, size_t max) {
  DAW_PROJECT *a = song(0);
  size_t na = render(a, NULL, whole, max);
  DAW_PROJECT *b = song(HEAD);
  DAW_TEST_ASSERT(b->samples[0]->streamed &&
                      b->samples[0]->frame_count == HEAD,
                  "a head of %d: streamed past it", HEAD);
  DAW_STREAMS *s = daw_streams_new();
  DAW_STREAMER *r = daw_streamer_new(s);
  DAW_HOST host = {.streams = s, .pump = daw_streamer_pump_cb, .pump_user = r};
  float *streamed = calloc(2 * max, sizeof(float));
  size_t nb = render(b, &host, streamed, max);
  double e = 0.0;
  for (size_t i = 0; i < na * 2; i++) {
    e += (double)whole[i] * whole[i];
  }
  DAW_TEST_ASSERT(na == nb && na == 6 * BEAT && e > 100.0 &&
                      !memcmp(whole, streamed, na * 2 * sizeof(float)),
                  "offline, pumped: the same bits as whole (%zu frames)", na);
  DAW_TEST_ASSERT(atomic_load(&s->underruns) == 0 &&
                      atomic_load(&s->refused) == 0,
                  "no underrun (%u), no slot refused",
                  atomic_load(&s->underruns));
  daw_streamer_pump(r);
  DAW_TEST_ASSERT(all_free(s), "the render closed: every slot free again");

  /* no host: the heads alone */
  size_t nc = render(b, NULL, streamed, max);
  float past = 0.0f;
  for (size_t i = 2 * BEAT; i < 3 * BEAT; i++) {
    past = fmaxf(past, fabsf(streamed[2 * i]));
  }
  DAW_TEST_ASSERT(nc == na && past == 0.0f && fabsf(streamed[2 * 1000]) > 0.0f,
                  "no host: the head plays, past it silence");
  free(streamed);
  daw_streamer_free(r);
  daw_streams_free(s);
  daw_project_free(a);
  daw_project_free(b);
}

/* blocks of 512 at about realtime: loop over [beat 2, 3) -- a clip from
 * past the head -- from beat 1.6 on, wrapping four times */
static void test_loop(const float *whole) {
  DAW_PROJECT *b = song(HEAD);
  DAW_STREAMS *s = daw_streams_new();
  DAW_STREAMER *r = daw_streamer_new(s);
  DAW_HOST host = {.streams = s};
  char err[256];
  DAW_PLAN *pl = daw_plan_build_host(b, NULL, &host, err, sizeof err);
  DAW_TEST_ASSERT(pl && daw_streamer_start(r), "a plan, the reader running");
  const struct timespec nap = {0, 5 * 1000 * 1000};
  static float got[512 * 2];
  int64_t pos = BEAT * 16 / 10;
  /* stopped there first: track b's clip is past its head already */
  for (int i = 0; i < 10; i++) {
    DAW_TRANSPORT tr;
    daw_transport_at(&tr, &b->tempo, RATE, pos, 0);
    daw_plan_process(pl, got, 512, &tr);
    nanosleep(&nap, NULL);
  }
  int wraps = 0, same = 1;
  while (wraps < 4) {
    DAW_TRANSPORT tr;
    daw_transport_at(&tr, &b->tempo, RATE, pos, 1);
    tr.looping = 1;
    tr.loop_start = 2 * BEAT;
    tr.loop_end = 3 * BEAT;
    uint32_t k = 512;
    if (pos + k > tr.loop_end) {
      k = (uint32_t)(tr.loop_end - pos);
    }
    daw_rt_guarded = 1;
    daw_plan_process(pl, got, k, &tr);
    daw_rt_guarded = 0;
    same &= !memcmp(got, whole + 2 * pos, (size_t)k * 2 * sizeof(float));
    pos += k;
    if (pos == tr.loop_end) {
      pos = tr.loop_start;
      wraps++;
    }
    nanosleep(&nap, NULL);
  }
  DAW_TEST_ASSERT(same && atomic_load(&s->underruns) == 0,
                  "around the loop, past the head: the same bits, no "
                  "underrun (%u)",
                  atomic_load(&s->underruns));

  /* stopped mid-clip past the head, then playing from there */
  const int64_t at = BEAT * 45 / 10;
  for (int i = 0; i < 20; i++) {
    DAW_TRANSPORT tr;
    daw_transport_at(&tr, &b->tempo, RATE, at, 0);
    daw_plan_process(pl, got, 512, &tr);
    nanosleep(&nap, NULL);
  }
  same = 1;
  pos = at;
  for (int i = 0; i < 30; i++) {
    DAW_TRANSPORT tr;
    daw_transport_at(&tr, &b->tempo, RATE, pos, 1);
    daw_rt_guarded = 1;
    daw_plan_process(pl, got, 512, &tr);
    daw_rt_guarded = 0;
    same &= !memcmp(got, whole + 2 * pos, 512 * 2 * sizeof(float));
    pos += 512;
    nanosleep(&nap, NULL);
  }
  DAW_TEST_ASSERT(same && atomic_load(&s->underruns) == 0,
                  "play from a stop past the head: cued while stopped, no "
                  "underrun");

  /* a new plan mid-play takes the players over: on without a gap */
  int before = claimed(s), during = 0;
  DAW_PLAN *next = daw_plan_build_host(b, pl, &host, err, sizeof err);
  daw_plan_start(next);
  for (int i = 0; i < 20; i++) {
    DAW_TRANSPORT tr;
    daw_transport_at(&tr, &b->tempo, RATE, pos, 1);
    daw_rt_guarded = 1;
    daw_plan_process(next, got, 512, &tr);
    daw_rt_guarded = 0;
    same &= !memcmp(got, whole + 2 * pos, 512 * 2 * sizeof(float));
    pos += 512;
    if (i == 3) {
      during = claimed(s); /* the clip still playing */
    }
    nanosleep(&nap, NULL);
  }
  daw_plan_free(pl);
  DAW_TEST_ASSERT(next && before > 0 && same &&
                      atomic_load(&s->underruns) == 0 && during == before,
                  "a new plan mid-play: the same bits on, its slots kept "
                  "(%d)",
                  before);
  daw_streamer_free(r);
  r = daw_streamer_new(s);
  daw_plan_free(next);
  daw_streamer_pump(r);
  DAW_TEST_ASSERT(all_free(s), "its plan freed: the slots let go");
  daw_streamer_free(r);
  daw_streams_free(s);
  daw_project_free(b);
}

int main(void) {
  char dir[] = "/tmp/daw-clips-XXXXXX";
  if (!mkdtemp(dir)) {
    return 1;
  }
  snprintf(path, sizeof path, "%s/long.wav", dir);
  /* three seconds at the project's rate that change all along (a chirp),
   * so a frame out of place shows */
  fx_wav(path, RATE, 3 * RATE, 220.0, 0.5, -1);
  FILE *f = fopen(path, "r+b");
  fseek(f, 44, SEEK_SET);
  for (int i = 0; i < 3 * RATE; i++) {
    double t = (double)i / RATE;
    long v =
        lround(0.5 * sin(2.0 * M_PI * (110.0 * t + 60.0 * t * t)) * 32767.0);
    unsigned char b[2];
    fx_u16(b, (unsigned)(v & 0xffff));
    fwrite(b, 1, 2, f);
  }
  fclose(f);
  test_memory();
  size_t max = (size_t)RATE * 4;
  float *whole = calloc(2 * max, sizeof(float));
  test_offline(whole, max);
  test_loop(whole);
  DAW_TEST_ASSERT(daw_rt_violations == 0,
                  "the realtime side allocated and locked nothing (%d)",
                  (int)daw_rt_violations);
  free(whole);
  unlink(path);
  rmdir(dir);
  return daw_test_summary();
}
