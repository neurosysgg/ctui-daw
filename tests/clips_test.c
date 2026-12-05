/* Audio clips (engine/clips.h, d3d): a clip plays its sample from its
 * offset on, at its gain, through its fades, cut at its end and the
 * sample's; streamed past a short head it's the same bits as whole --
 * offline with the pump, and live with the reader's thread around a loop,
 * from a stop, and across a new plan (the player kept); its slots come
 * back when its plan goes. d7: a warped clip read at the song's tempo
 * through the varispeed sinc, the same bits streamed, exact across a
 * tempo change; the BPM a loop's length guesses. d7b: warp markers --
 * the speed between two what joins them, the BPM's past the last.
 * Effects: reversed the file's frames backwards, the head last, the same
 * bits streamed and warped; inverted, swapped, summed, normalized. */

#define _DEFAULT_SOURCE

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/clips.h"
#include "engine/model.h"
#include "engine/plan/plan.h"
#include "engine/render.h"
#include "engine/stream.h"
#include "import/sample_load.h"
#include "io/streamer.h"
#include "offline/sinc.h"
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

/* --- in memory --------------------------------------------------------------
 */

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
  DAW_CLIP *c = daw_clip_add_audio(t, DAW_PPQN, DAW_PPQN * 2, s, 1000, RATE);
  DAW_TEST_ASSERT(c && c->sample == s && c->gain == 0.0f &&
                      c->fade_in == RATE * DAW_CLIP_FADE_MS / 1000 &&
                      c->fade_out == c->fade_in,
                  "a new audio clip: 0 dB, %d ms fades", DAW_CLIP_FADE_MS);
  if (!c) {
    daw_project_free(p);
    return;
  }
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

  /* the fades' curves: halfway is x / (x + k (1 - x)), k = (1 - c) /
   * (1 + c) -- fuller in (+0.5: 3/4 of the gain), slower out (-0.5: 1/4) */
  c->curve_in = 0.5f;
  c->curve_out = -0.5f;
  render(p, NULL, out, RATE * 4);
  half = out[2 * (BEAT + 50)];
  want = x[2 * 1050] * g * 0.75f;
  const float tail = out[2 * (end - 100)];
  const float want_tail = x[2 * (RATE - 100)] * g * 0.25f;
  DAW_TEST_ASSERT(fabsf(half - want) < 1e-6f && fabsf(tail - want_tail) < 1e-6f,
                  "curved fades halfway: +0.5 in 3/4 the gain (%g, %g), -0.5 "
                  "out 1/4 (%g, %g)",
                  half, want, tail, want_tail);
  mid = out[2 * (BEAT + 5000)];
  DAW_TEST_ASSERT(fabsf(mid - x[2 * 6000] * g) < 1e-6f,
                  "curved fades: the inside untouched");
  c->curve_in = c->curve_out = 0.0f;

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
  DAW_TEST_ASSERT(b->samples[0]->streamed && b->samples[0]->frame_count == HEAD,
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
  DAW_TEST_ASSERT(
      atomic_load(&s->underruns) == 0 && atomic_load(&s->refused) == 0,
      "no underrun (%u), no slot refused", atomic_load(&s->underruns));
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

/* one warped clip of the chirp from frame 1000, 2 beats, no fades, at
 * its BPM (thousandths) on a 120 BPM song */
static DAW_PROJECT *warped_song(uint64_t head, uint32_t bpm, int warp) {
  DAW_PROJECT *p = daw_project_new(RATE);
  char err[256];
  DAW_SAMPLE *s = daw_sample_load(p, path, head, err, sizeof err);
  if (!s) {
    return p;
  }
  s->total = 3 * RATE;
  DAW_TRACK *a = daw_track_add(p, "a", DAW_TRACK_AUDIO, -1);
  DAW_CLIP *c = daw_clip_add_audio(a, 0, 2 * DAW_PPQN, s, 1000, RATE);
  c->fade_in = c->fade_out = 0;
  c->warp = warp;
  c->bpm_milli = bpm;
  p->length = 3 * DAW_PPQN;
  return p;
}

static void test_warp(float *whole, size_t max) {
  /* 60 BPM audio on a 120 BPM song: read twice as fast */
  DAW_PROJECT *p = warped_song(0, 60000, 1);
  const size_t n = render(p, NULL, whole, max);
  const DAW_SAMPLE *s = p->samples[0];
  UDSP_VSINC vs;
  float *table = malloc(udsp_vsinc_floats(UDSP_VSINC_ZEROS) * sizeof(float));
  udsp_vsinc_init(&vs, UDSP_VSINC_ZEROS, table);
  float *ref = calloc(2 * BEAT * 2, sizeof(float));
  /* the mono file through the sinc at 2x from frame 1000, both sides */
  float *mono = malloc(2 * BEAT * 2 * sizeof(float));
  udsp_vsinc_run(&vs, s->frames, 1, 0, s->frame_count, 1000, 0,
                 2 * UDSP_VSINC_ONE, mono, 1, 2 * BEAT);
  int same = 1;
  for (size_t i = 0; i < 2 * BEAT; i++) {
    same &= whole[2 * i] == mono[i] && whole[2 * i + 1] == mono[i];
  }
  float after = 0;
  for (size_t i = 2 * BEAT; i < n; i++) {
    after = fmaxf(after, fabsf(whole[2 * i]));
  }
  DAW_TEST_ASSERT(n == 3 * BEAT && same && after == 0.0f,
                  "warped at 60 BPM on a 120 BPM song: the file read at 2x "
                  "through the sinc, to the clip's end");
  daw_project_free(p);

  /* streamed past a short head: the same bits (the window's reads, and
   * the slots ahead, in order) */
  DAW_PROJECT *b = warped_song(HEAD, 60000, 1);
  DAW_STREAMS *st = daw_streams_new();
  DAW_STREAMER *r = daw_streamer_new(st);
  DAW_HOST host = {.streams = st, .pump = daw_streamer_pump_cb, .pump_user = r};
  float *streamed = calloc(2 * max, sizeof(float));
  const size_t nb = render(b, &host, streamed, max);
  DAW_TEST_ASSERT(nb == n && !memcmp(whole, streamed, n * 2 * sizeof(float)) &&
                      atomic_load(&st->underruns) == 0,
                  "warped and streamed past a head of %d: the same bits, no "
                  "underrun (%u)",
                  HEAD, atomic_load(&st->underruns));
  daw_streamer_pump(r);
  daw_streamer_free(r);
  daw_streams_free(st);
  daw_project_free(b);

  /* at the song's own tempo: the clip as it is, warp or not */
  DAW_PROJECT *u = warped_song(0, 120000, 0), *w = warped_song(0, 120000, 1);
  render(u, NULL, whole, max);
  render(w, NULL, streamed, max);
  DAW_TEST_ASSERT(!memcmp(whole, streamed, 3 * BEAT * 2 * sizeof(float)),
                  "warped at the song's tempo: the same bits as not warped");

  /* a tempo change inside it: two regions, the second from exactly where
   * the first stops */
  DAW_TEMPO t90 = daw_tempo_bpm(90000, RATE);
  daw_tempo_map_set(&w->tempo, DAW_PPQN, t90, 4);
  DAW_AUDIO_REGION *rg;
  size_t nr;
  daw_clips_regions(w->tracks[0], &w->tempo, INT64_MAX, &rg, &nr);
  int exact = nr == 2;
  if (exact) {
    const uint64_t at =
        rg[0].frac + (uint64_t)(rg[0].end - rg[0].start) * rg[0].step;
    const int64_t f = rg[0].offset + (int64_t)(at >> 32);
    exact = rg[1].start == rg[0].end && rg[1].offset == f &&
            (int64_t)rg[1].frac - (int64_t)(uint32_t)at <= 1 &&
            (int64_t)(uint32_t)at - (int64_t)rg[1].frac <= 1 &&
            rg[0].step == DAW_CLIP_STEP_ONE &&
            rg[1].step == DAW_CLIP_STEP_ONE * 3 / 4;
  }
  DAW_TEST_ASSERT(exact,
                  "across a change to 90 BPM: a region each side, the second "
                  "going on where the first ends, at 3/4 the speed");
  free(rg);
  daw_project_free(u);
  daw_project_free(w);

  DAW_TEST_ASSERT(daw_clip_guess_bpm(8 * RATE, RATE) == 120000 &&
                      daw_clip_guess_bpm(2 * RATE, RATE) == 120000 &&
                      daw_clip_guess_bpm(RATE, RATE) == 120000 &&
                      daw_clip_guess_bpm(6 * RATE, RATE) == 160000 &&
                      daw_clip_guess_bpm(33 * RATE, RATE) == 0 &&
                      daw_clip_guess_bpm(RATE / 8, RATE) == 0,
                  "a loop's BPM from its length: 16 beats of 8 s, 4 of 2 s, "
                  "2 of 1 s are 120, 6 s 16 beats at 160; a song, a hit: "
                  "none");
  DAW_PROJECT *q = warped_song(0, 60000, 1);
  const DAW_CLIP *c = q->tracks[0]->clips[0];
  DAW_TEST_ASSERT(
      daw_clip_offset_at(c, &q->tempo, DAW_PPQN) == 1000 + 2 * BEAT &&
          daw_clip_tick_of(c, &q->tempo, 1000 + 2 * BEAT) == DAW_PPQN &&
          daw_clip_tick_of(c, &q->tempo, 0) == -DAW_PPQN / 48 &&
          daw_clip_sample_end(c, &q->tempo) == (int64_t)(3 * RATE - 1000) / 2,
      "a beat in at 2x: two beats of the file; the tick its frame "
      "plays at, back; where it would begin, where it runs out");
  daw_project_free(q);
  free(table);
  free(ref);
  free(mono);
  free(streamed);
}

/* a warped clip live, streamed past its head at about realtime: around
 * a loop past the head (its start cued as the end nears: the window's
 * fresh read predicted), then from a stop mid-clip -- the same bits as
 * the whole file's offline render */
static void test_warp_loop(float *whole, size_t max) {
  DAW_PROJECT *a = warped_song(0, 60000, 1);
  render(a, NULL, whole, max);
  daw_project_free(a);
  DAW_PROJECT *b = warped_song(HEAD, 60000, 1);
  DAW_STREAMS *s = daw_streams_new();
  DAW_STREAMER *r = daw_streamer_new(s);
  DAW_HOST host = {.streams = s};
  char err[256];
  DAW_PLAN *pl = daw_plan_build_host(b, NULL, &host, err, sizeof err);
  DAW_TEST_ASSERT(pl && daw_streamer_start(r), "warped: a plan, the reader");
  const struct timespec nap = {0, 5 * 1000 * 1000};
  static float got[512 * 2];
  const int64_t ls = BEAT / 2, le = BEAT * 3 / 2;
  int64_t pos = ls - 3000;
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
    tr.loop_start = ls;
    tr.loop_end = le;
    uint32_t k = 512;
    if (pos + k > le) {
      k = (uint32_t)(le - pos);
    }
    daw_rt_guarded = 1;
    daw_plan_process(pl, got, k, &tr);
    daw_rt_guarded = 0;
    same &= !memcmp(got, whole + 2 * pos, (size_t)k * 2 * sizeof(float));
    pos += k;
    if (pos == le) {
      pos = ls;
      wraps++;
    }
    nanosleep(&nap, NULL);
  }
  DAW_TEST_ASSERT(same && atomic_load(&s->underruns) == 0,
                  "warped, around a loop past the head at 2x: the same bits, "
                  "no underrun (%u)",
                  atomic_load(&s->underruns));
  const int64_t at = BEAT * 17 / 10;
  for (int i = 0; i < 20; i++) {
    DAW_TRANSPORT tr;
    daw_transport_at(&tr, &b->tempo, RATE, at, 0);
    daw_plan_process(pl, got, 512, &tr);
    nanosleep(&nap, NULL);
  }
  same = 1;
  pos = at;
  for (int i = 0; i < 20; i++) {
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
                  "warped, from a stop mid-clip: cued while stopped, the same "
                  "bits, no underrun");
  daw_plan_free(pl);
  daw_streamer_pump(r);
  daw_streamer_free(r);
  daw_streams_free(s);
  daw_project_free(b);
}

static void test_markers(float *whole, size_t max) {
  /* at the song's tempo, but beat 1 pinned two beats into the file: the
   * first beat read at 2x, then on at the BPM's speed from there */
  DAW_PROJECT *p = warped_song(0, 120000, 1);
  DAW_CLIP *c = p->tracks[0]->clips[0];
  DAW_TEST_ASSERT(daw_clip_marker_add(c, 0, 1000) == 0 &&
                      daw_clip_marker_add(c, DAW_PPQN, 1000 + 2 * BEAT) == 1 &&
                      daw_clip_marker_add(c, DAW_PPQN / 2, 999) < 0 &&
                      daw_clip_marker_add(c, DAW_PPQN, 5) < 0,
                  "markers kept in order; one crossing another refused");
  render(p, NULL, whole, max);
  const DAW_SAMPLE *s = p->samples[0];
  UDSP_VSINC vs;
  float *table = malloc(udsp_vsinc_floats(UDSP_VSINC_ZEROS) * sizeof(float));
  udsp_vsinc_init(&vs, UDSP_VSINC_ZEROS, table);
  float *mono = malloc(BEAT * sizeof(float));
  udsp_vsinc_run(&vs, s->frames, 1, 0, s->frame_count, 1000, 0,
                 2 * UDSP_VSINC_ONE, mono, 1, BEAT);
  int fast = 1, plain = 1;
  for (size_t i = 0; i < BEAT; i++) {
    fast &= whole[2 * i] == mono[i];
    plain &= whole[2 * (BEAT + i)] == s->frames[1000 + 2 * BEAT + i];
  }
  DAW_TEST_ASSERT(fast && plain,
                  "the first beat the file at 2x through the sinc, the "
                  "second the file as it is from the marker on");
  const DAW_TEMPO_MAP *m = &p->tempo;
  DAW_TEST_ASSERT(daw_clip_offset_at(c, m, DAW_PPQN / 2) == 1000 + BEAT &&
                      daw_clip_tick_of(c, m, 1000 + BEAT) == DAW_PPQN / 2 &&
                      daw_clip_offset_at(c, m, DAW_PPQN * 3 / 2) ==
                          1000 + 2 * BEAT + BEAT / 2 &&
                      daw_clip_tick_of(c, m, 1000 + 3 * BEAT) == DAW_PPQN * 2,
                  "frames and ticks through the markers both ways");
  daw_clip_marker_remove(c, 0);
  DAW_TEST_ASSERT(c->n_markers == 1 && c->markers[0].tick == DAW_PPQN &&
                      daw_clip_offset_at(c, m, 0) == 1000 + BEAT,
                  "one left: the BPM's speed both sides of it");
  int all = 1;
  for (int i = 1; i < DAW_CLIP_MARKERS_MAX; i++) {
    all &= daw_clip_marker_add(c, DAW_PPQN + i, 1000 + 2 * BEAT + i) == i;
  }
  DAW_TEST_ASSERT(all && c->n_markers == DAW_CLIP_MARKERS_MAX &&
                      daw_clip_marker_add(c, 4 * DAW_PPQN, 1000 + 4 * BEAT) < 0,
                  "as many as a clip holds, then refused");
  free(table);
  free(mono);
  daw_project_free(p);
}

/* --- effects ---------------------------------------------------------------
 */

/* a two second clip from frame 1000 with fx on, no fades; warped at 60
 * BPM if warp */
static DAW_PROJECT *fx_song(uint64_t head, uint32_t fx, int warp) {
  DAW_PROJECT *p = daw_project_new(RATE);
  char err[256];
  DAW_SAMPLE *s = daw_sample_load(p, path, head, err, sizeof err);
  s->total = 3 * RATE;
  DAW_TRACK *t = daw_track_add(p, "aud", DAW_TRACK_AUDIO, -1);
  DAW_CLIP *c = daw_clip_add_audio(t, 0, DAW_PPQN * 4, s, 1000, RATE);
  c->fade_in = c->fade_out = 0;
  c->fx = fx;
  if (warp) {
    c->warp = 1;
    c->bpm_milli = 60000;
  }
  p->length = DAW_PPQN * 5;
  return p;
}

static void test_reverse(float *whole, size_t max) {
  float *out = calloc(2 * max, sizeof(float));
  DAW_PROJECT *a = fx_song(0, 0, 0);
  const float *x = a->samples[0]->frames;
  const size_t n = render(a, NULL, out, max);
  DAW_PROJECT *b = fx_song(0, DAW_CLIP_REVERSE, 0);
  const size_t nb = render(b, NULL, whole, max);
  int same = n == nb;
  for (size_t i = 0; i < 2 * BEAT; i++) {
    /* offset 1000 of the mirror: the file's last frames but 1000 */
    same &= whole[2 * i] == x[3 * RATE - 1 - 1000 - i];
  }
  DAW_TEST_ASSERT(same && a->samples[0]->frame_count == 3 * RATE,
                  "reversed: the mirror's frames from its offset on");

  /* the sample's head is the mirror's end: this one starts past the file
   * in memory, streams back through it, then comes to the head */
  for (int warp = 0; warp < 2; warp++) {
    DAW_PROJECT *w = fx_song(0, DAW_CLIP_REVERSE, warp);
    DAW_PROJECT *h = fx_song(warp ? 44000 : 2 * RATE, DAW_CLIP_REVERSE, warp);
    h->tracks[0]->clips[0]->offset = w->tracks[0]->clips[0]->offset = 40000;
    const size_t nw = render(w, NULL, whole, max);
    DAW_STREAMS *st = daw_streams_new();
    DAW_STREAMER *r = daw_streamer_new(st);
    DAW_HOST host = {
        .streams = st, .pump = daw_streamer_pump_cb, .pump_user = r};
    const size_t nh = render(h, &host, out, max);
    double e = 0.0;
    for (size_t i = 0; i < nw * 2; i++) {
      e += (double)whole[i] * whole[i];
    }
    DAW_TEST_ASSERT(h->samples[0]->streamed && nw == nh && e > 100.0 &&
                        !memcmp(whole, out, nw * 2 * sizeof(float)) &&
                        atomic_load(&st->underruns) == 0,
                    "reversed%s, streamed back past a head: the same bits, "
                    "no underrun (%u)",
                    warp ? " and warped" : "", atomic_load(&st->underruns));
    daw_streamer_pump(r);
    DAW_TEST_ASSERT(all_free(st), "every slot free again");
    daw_streamer_free(r);
    daw_streams_free(st);
    daw_project_free(w);
    daw_project_free(h);
  }
  free(out);
  daw_project_free(a);
  daw_project_free(b);
}

static void test_fx(float *whole, size_t max) {
  float *out = calloc(2 * max, sizeof(float));
  DAW_PROJECT *a = fx_song(0, 0, 0);
  const size_t n = render(a, NULL, whole, max);
  DAW_PROJECT *b = fx_song(0, DAW_CLIP_INVERT, 0);
  size_t nb = render(b, NULL, out, max);
  int neg = n == nb;
  for (size_t i = 0; i < n * 2; i++) {
    neg &= out[i] == -whole[i];
  }
  DAW_TEST_ASSERT(neg, "inverted: every sample's sign");
  daw_project_free(b);

  b = fx_song(0, DAW_CLIP_NORMALIZE, 0);
  float peak = 0.0f;
  const DAW_SAMPLE *s = b->samples[0];
  for (uint32_t i = 0; i < s->frame_count * s->channels; i++) {
    peak = fmaxf(peak, fabsf(s->frames[i]));
  }
  render(b, NULL, out, max);
  float loud = 0.0f;
  for (size_t i = 0; i < 2 * BEAT; i++) {
    loud = fmaxf(loud, fabsf(out[2 * i]));
  }
  DAW_TEST_ASSERT(s->peak == peak && peak < 0.6f && loud > 0.95f &&
                      loud < 1.01f,
                  "normalized: its loudest at full scale (%.3f from %.3f)",
                  (double)loud, (double)peak);
  daw_project_free(b);
  daw_project_free(a);

  /* a stereo file: left full, right silent */
  char st[300];
  snprintf(st, sizeof st, "%s.st.wav", path);
  const float frames[8] = {0.5f, 0.0f, 0.5f, 0.0f, 0.5f, 0.0f, 0.5f, 0.0f};
  for (int k = 0; k < 2; k++) {
    DAW_PROJECT *p = daw_project_new(RATE);
    float *f = malloc(sizeof frames);
    memcpy(f, frames, sizeof frames);
    DAW_SAMPLE *m = daw_sample_add(p, st, f, 4, RATE, 2);
    m->total = 4;
    DAW_TRACK *t = daw_track_add(p, "aud", DAW_TRACK_AUDIO, -1);
    DAW_CLIP *c = daw_clip_add_audio(t, 0, 24, m, 0, RATE);
    c->fade_in = c->fade_out = 0;
    c->fx = k ? DAW_CLIP_MONO : DAW_CLIP_SWAP;
    p->length = 24;
    render(p, NULL, out, max);
    DAW_TEST_ASSERT(k ? out[0] == 0.25f && out[1] == 0.25f
                      : out[0] == 0.0f && out[1] == 0.5f,
                    "%s: L %.2f R %.2f", k ? "summed" : "swapped",
                    (double)out[0], (double)out[1]);
    daw_project_free(p);
  }
  free(out);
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
  if (!f) {
    return 1;
  }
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
  test_warp(whole, max);
  test_warp_loop(whole, max);
  test_markers(whole, max);
  test_reverse(whole, max);
  test_fx(whole, max);
  DAW_TEST_ASSERT(daw_rt_violations == 0,
                  "the realtime side allocated and locked nothing (%d)",
                  (int)daw_rt_violations);
  free(whole);
  unlink(path);
  rmdir(dir);
  return daw_test_summary();
}
