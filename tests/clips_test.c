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

static size_t render(DAW_PROJECT *project, const DAW_HOST *host, float *out,
                     size_t max) {
  DAW_RENDER render;
  char err[256];

  if (!daw_render_open_host(&render, project, 0, host, err, sizeof err)) {
    printf("render: %s\n", err);
    return 0;
  }

  size_t len = 0;
  size_t got;

  while ((got = daw_render_next(&render, out + 2 * len,
                                max - len < 777 ? max - len : 777)) > 0) {
    len += got;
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

static int claimed(const DAW_STREAMS *streams) {
  int count = 0;
  for (int i = 0; i < DAW_STREAM_SLOTS; i++) {
    count += atomic_load(&streams->slot[i].state) == DAW_SLOT_CLAIMED;
  }

  return count;
}

/* --- in memory --------------------------------------------------------------
 */

static void test_memory(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  float *x = malloc((size_t)RATE * 2 * sizeof(float));

  for (int i = 0; i < RATE; i++) {
    x[2 * i] = (float)sin(i * 0.01) * 0.8f;
    x[2 * i + 1] = -x[2 * i];
  }

  DAW_SAMPLE *sample = daw_sample_add(project, "mem", x, RATE, RATE, 2);
  sample->total = RATE;
  DAW_TRACK *audio_track = daw_track_add(project, "audio", DAW_TRACK_AUDIO, -1);
  DAW_CLIP *clip = daw_clip_add_audio(audio_track, DAW_PPQN, DAW_PPQN * 2,
                                      sample, 1000, RATE);

  DAW_TEST_ASSERT(clip && clip->sample == sample && clip->gain == 0.0f &&
                      clip->fade_in == RATE * DAW_CLIP_FADE_MS / 1000 &&
                      clip->fade_out == clip->fade_in,
                  "a new audio clip: 0 dB, %d ms fades", DAW_CLIP_FADE_MS);
  if (!clip) {
    daw_project_free(project);
    return;
  }

  clip->gain = -6.0206f;
  clip->fade_in = 100;
  clip->fade_out = 200;
  project->length = DAW_PPQN * 8;
  static float out[2 * RATE * 4];
  size_t len = render(project, NULL, out, RATE * 4);
  DAW_TEST_ASSERT(len == RATE * 4, "rendered to the song's end (%zu)", len);
  float before = 0.0f;

  for (int i = 0; i < BEAT; i++) {
    before = fmaxf(before, fabsf(out[2 * i]) + fabsf(out[2 * i + 1]));
  }

  DAW_TEST_ASSERT(before == 0.0f && out[2 * BEAT] == 0.0f,
                  "silence before the clip, and on its first frame (the "
                  "fade in from 0)");
  const float gain = 0.5f; /* -6.02 dB */
  float half = out[2 * (BEAT + 50)];
  float want = x[2 * 1050] * gain * 0.5f;
  DAW_TEST_ASSERT(fabsf(half - want) < 1e-6f,
                  "halfway through the fade in: half the gain (%g, %g)", half,
                  want);
  float mid = out[2 * (BEAT + 5000)];
  DAW_TEST_ASSERT(fabsf(mid - x[2 * 6000] * gain) < 1e-6f &&
                      out[2 * (BEAT + 5000) + 1] == -mid,
                  "inside: the sample from its offset, at the gain, both "
                  "channels");
  /* 48000 - 1000 frames of sample: it runs out before the clip's end */
  const int end = BEAT + RATE - 1000;
  float last = out[2 * (end - 1)];
  float want_last = x[2 * (RATE - 1)] * gain / 200.0f;
  float after = 0.0f;

  for (int i = end; i < RATE * 4; i++) {
    after = fmaxf(after, fabsf(out[2 * i]) + fabsf(out[2 * i + 1]));
  }

  DAW_TEST_ASSERT(fabsf(last - want_last) < 1e-7f && after == 0.0f,
                  "the sample's end: the fade out's last frame, then "
                  "silence");

  /* the fades' curves: halfway is x / (x + k (1 - x)), k = (1 - c) /
   * (1 + c) -- fuller in (+0.5: 3/4 of the gain), slower out (-0.5: 1/4) */
  clip->curve_in = 0.5f;
  clip->curve_out = -0.5f;
  render(project, NULL, out, RATE * 4);
  half = out[2 * (BEAT + 50)];
  want = x[2 * 1050] * gain * 0.75f;
  const float tail = out[2 * (end - 100)];
  const float want_tail = x[2 * (RATE - 100)] * gain * 0.25f;

  DAW_TEST_ASSERT(fabsf(half - want) < 1e-6f && fabsf(tail - want_tail) < 1e-6f,
                  "curved fades halfway: +0.5 in 3/4 the gain (%g, %g), -0.5 "
                  "out 1/4 (%g, %g)",
                  half, want, tail, want_tail);
  mid = out[2 * (BEAT + 5000)];
  DAW_TEST_ASSERT(fabsf(mid - x[2 * 6000] * gain) < 1e-6f,
                  "curved fades: the inside untouched");
  clip->curve_in = clip->curve_out = 0.0f;

  /* a mono sample on both sides; a clip cut by the song's end */
  float *mono = malloc(RATE * sizeof(float));
  for (int i = 0; i < RATE; i++) {
    mono[i] = 0.25f;
  }

  DAW_SAMPLE *ms = daw_sample_add(project, "mono", mono, RATE, RATE, 1);
  ms->total = RATE;
  audio_track->n_clips = 0;
  daw_clip_free(clip);
  clip =
      daw_clip_add_audio(audio_track, DAW_PPQN * 7, DAW_PPQN * 4, ms, 0, RATE);
  clip->fade_in = clip->fade_out = 0;
  len = render(project, NULL, out, RATE * 4);
  DAW_TEST_ASSERT(len == RATE * 4 && out[2 * (7 * BEAT)] == 0.25f &&
                      out[2 * (7 * BEAT) + 1] == 0.25f &&
                      out[2 * (RATE * 4 - 1)] == 0.25f,
                  "mono on both sides, played to the song's end");
  daw_project_free(project);
}

/* --- streamed ----------------------------------------------------------- */

/* clips over the head's end, past it, at frame 0 past it, and a second
 * track's crossing them */
static DAW_PROJECT *song(uint64_t head) {
  DAW_PROJECT *project = daw_project_new(RATE);
  char err[256];
  DAW_SAMPLE *sample = daw_sample_load(project, path, head, err, sizeof err);

  if (!sample) {
    printf("%s\n", err);
    return project;
  }

  sample->total = 3 * RATE;
  DAW_TRACK *track_a = daw_track_add(project, "a", DAW_TRACK_AUDIO, -1);
  DAW_TRACK *track_b = daw_track_add(project, "b", DAW_TRACK_AUDIO, -1);

  daw_clip_add_audio(track_a, 0, DAW_PPQN, sample, 0, RATE);
  daw_clip_add_audio(track_a, DAW_PPQN * 2, DAW_PPQN, sample, 50000, RATE);
  daw_clip_add_audio(track_a, DAW_PPQN * 7 / 2, DAW_PPQN * 2, sample, 2000,
                     RATE);
  daw_clip_add_audio(track_b, 0, DAW_PPQN / 2, sample, 60000, RATE);
  daw_clip_add_audio(track_b, DAW_PPQN, DAW_PPQN * 3, sample, 90000, RATE)
      ->gain = -3.0f;
  project->length = DAW_PPQN * 6;

  return project;
}

static void test_offline(float *whole, size_t max) {
  DAW_PROJECT *other = song(0);
  size_t count_a = render(other, NULL, whole, max);
  DAW_PROJECT *second_project = song(HEAD);
  DAW_TEST_ASSERT(second_project->samples[0]->streamed &&
                      second_project->samples[0]->frame_count == HEAD,
                  "a head of %d: streamed past it", HEAD);
  DAW_STREAMS *streams = daw_streams_new();
  DAW_STREAMER *streamer = daw_streamer_new(streams);
  DAW_HOST host = {
      .streams = streams, .pump = daw_streamer_pump_cb, .pump_user = streamer};
  float *streamed = calloc(2 * max, sizeof(float));
  size_t count_b = render(second_project, &host, streamed, max);
  double e = 0.0;

  for (size_t i = 0; i < count_a * 2; i++) {
    e += (double)whole[i] * whole[i];
  }

  DAW_TEST_ASSERT(count_a == count_b && count_a == 6 * BEAT && e > 100.0 &&
                      !memcmp(whole, streamed, count_a * 2 * sizeof(float)),
                  "offline, pumped: the same bits as whole (%zu frames)",
                  count_a);
  DAW_TEST_ASSERT(atomic_load(&streams->underruns) == 0 &&
                      atomic_load(&streams->refused) == 0,
                  "no underrun (%u), no slot refused",
                  atomic_load(&streams->underruns));
  daw_streamer_pump(streamer);
  DAW_TEST_ASSERT(all_free(streams),
                  "the render closed: every slot free again");

  /* no host: the heads alone */
  size_t nc = render(second_project, NULL, streamed, max);
  float past = 0.0f;

  for (size_t i = 2 * BEAT; i < 3 * BEAT; i++) {
    past = fmaxf(past, fabsf(streamed[2 * i]));
  }

  DAW_TEST_ASSERT(nc == count_a && past == 0.0f &&
                      fabsf(streamed[2 * 1000]) > 0.0f,
                  "no host: the head plays, past it silence");
  free(streamed);
  daw_streamer_free(streamer);
  daw_streams_free(streams);
  daw_project_free(other);
  daw_project_free(second_project);
}

/* blocks of 512 at about realtime: loop over [beat 2, 3) -- a clip from
 * past the head -- from beat 1.6 on, wrapping four times */
static void test_loop(const float *whole) {
  DAW_PROJECT *other = song(HEAD);
  DAW_STREAMS *streams = daw_streams_new();
  DAW_STREAMER *streamer = daw_streamer_new(streams);
  DAW_HOST host = {.streams = streams};
  char err[256];
  DAW_PLAN *plan = daw_plan_build_host(other, NULL, &host, err, sizeof err);
  DAW_TEST_ASSERT(plan && daw_streamer_start(streamer),
                  "a plan, the reader running");
  const struct timespec nap = {0, 5 * 1000 * 1000};
  static float got[512 * 2];
  int64_t pos = BEAT * 16 / 10;

  /* stopped there first: track b's clip is past its head already */
  for (int i = 0; i < 10; i++) {
    DAW_TRANSPORT transport;
    daw_transport_at(&transport, &other->tempo, RATE, pos, 0);
    daw_plan_process(plan, got, 512, &transport);
    nanosleep(&nap, NULL);
  }

  int wraps = 0;
  int same = 1;

  while (wraps < 4) {
    DAW_TRANSPORT transport;
    daw_transport_at(&transport, &other->tempo, RATE, pos, 1);
    transport.looping = 1;
    transport.loop_start = 2 * BEAT;
    transport.loop_end = 3 * BEAT;
    uint32_t idx = 512;

    if (pos + idx > transport.loop_end) {
      idx = (uint32_t)(transport.loop_end - pos);
    }

    daw_rt_guarded = 1;
    daw_plan_process(plan, got, idx, &transport);
    daw_rt_guarded = 0;
    same &= !memcmp(got, whole + 2 * pos, (size_t)idx * 2 * sizeof(float));
    pos += idx;

    if (pos == transport.loop_end) {
      pos = transport.loop_start;
      wraps++;
    }

    nanosleep(&nap, NULL);
  }

  DAW_TEST_ASSERT(same && atomic_load(&streams->underruns) == 0,
                  "around the loop, past the head: the same bits, no "
                  "underrun (%u)",
                  atomic_load(&streams->underruns));

  /* stopped mid-clip past the head, then playing from there */
  const int64_t at = BEAT * 45 / 10;
  for (int i = 0; i < 20; i++) {
    DAW_TRANSPORT transport;
    daw_transport_at(&transport, &other->tempo, RATE, at, 0);
    daw_plan_process(plan, got, 512, &transport);
    nanosleep(&nap, NULL);
  }

  same = 1;
  pos = at;

  for (int i = 0; i < 30; i++) {
    DAW_TRANSPORT transport;
    daw_transport_at(&transport, &other->tempo, RATE, pos, 1);
    daw_rt_guarded = 1;
    daw_plan_process(plan, got, 512, &transport);
    daw_rt_guarded = 0;
    same &= !memcmp(got, whole + 2 * pos, 512 * 2 * sizeof(float));
    pos += 512;
    nanosleep(&nap, NULL);
  }

  DAW_TEST_ASSERT(same && atomic_load(&streams->underruns) == 0,
                  "play from a stop past the head: cued while stopped, no "
                  "underrun");

  /* a new plan mid-play takes the players over: on without a gap */
  int before = claimed(streams);
  int during = 0;
  DAW_PLAN *next = daw_plan_build_host(other, plan, &host, err, sizeof err);

  daw_plan_start(next);
  for (int i = 0; i < 20; i++) {
    DAW_TRANSPORT transport;
    daw_transport_at(&transport, &other->tempo, RATE, pos, 1);
    daw_rt_guarded = 1;
    daw_plan_process(next, got, 512, &transport);
    daw_rt_guarded = 0;
    same &= !memcmp(got, whole + 2 * pos, 512 * 2 * sizeof(float));
    pos += 512;

    if (i == 3) {
      during = claimed(streams); /* the clip still playing */
    }

    nanosleep(&nap, NULL);
  }

  daw_plan_free(plan);
  DAW_TEST_ASSERT(next && before > 0 && same &&
                      atomic_load(&streams->underruns) == 0 && during == before,
                  "a new plan mid-play: the same bits on, its slots kept "
                  "(%d)",
                  before);
  daw_streamer_free(streamer);
  streamer = daw_streamer_new(streams);
  daw_plan_free(next);
  daw_streamer_pump(streamer);
  DAW_TEST_ASSERT(all_free(streams), "its plan freed: the slots let go");
  daw_streamer_free(streamer);
  daw_streams_free(streams);
  daw_project_free(other);
}

/* one warped clip of the chirp from frame 1000, 2 beats, no fades, at
 * its BPM (thousandths) on a 120 BPM song */
static DAW_PROJECT *warped_song(uint64_t head, uint32_t bpm, int warp) {
  DAW_PROJECT *project = daw_project_new(RATE);
  char err[256];
  DAW_SAMPLE *sample = daw_sample_load(project, path, head, err, sizeof err);

  if (!sample) {
    return project;
  }

  sample->total = 3 * RATE;
  DAW_TRACK *track = daw_track_add(project, "a", DAW_TRACK_AUDIO, -1);
  DAW_CLIP *clip =
      daw_clip_add_audio(track, 0, 2 * DAW_PPQN, sample, 1000, RATE);

  clip->fade_in = clip->fade_out = 0;
  clip->warp = warp;
  clip->bpm_milli = bpm;
  project->length = 3 * DAW_PPQN;

  return project;
}

static void test_warp(float *whole, size_t max) {
  /* 60 BPM audio on a 120 BPM song: read twice as fast */
  DAW_PROJECT *project = warped_song(0, 60000, 1);
  const size_t count = render(project, NULL, whole, max);
  const DAW_SAMPLE *sample = project->samples[0];
  UDSP_VSINC vsinc;
  float *table = malloc(udsp_vsinc_floats(UDSP_VSINC_ZEROS) * sizeof(float));
  udsp_vsinc_init(&vsinc, UDSP_VSINC_ZEROS, table);
  float *ref = calloc(2 * BEAT * 2, sizeof(float));
  /* the mono file through the sinc at 2x from frame 1000, both sides */
  float *mono = malloc(2 * BEAT * 2 * sizeof(float));
  udsp_vsinc_run(&vsinc, sample->frames, 1, 0, sample->frame_count, 1000, 0,
                 2 * UDSP_VSINC_ONE, mono, 1, 2 * BEAT);
  int same = 1;

  for (size_t i = 0; i < 2 * BEAT; i++) {
    same &= whole[2 * i] == mono[i] && whole[2 * i + 1] == mono[i];
  }

  float after = 0;
  for (size_t i = 2 * BEAT; i < count; i++) {
    after = fmaxf(after, fabsf(whole[2 * i]));
  }

  DAW_TEST_ASSERT(count == 3 * BEAT && same && after == 0.0f,
                  "warped at 60 BPM on a 120 BPM song: the file read at 2x "
                  "through the sinc, to the clip's end");
  daw_project_free(project);

  /* streamed past a short head: the same bits (the window's reads, and
   * the slots ahead, in order) */
  DAW_PROJECT *other = warped_song(HEAD, 60000, 1);
  DAW_STREAMS *streams = daw_streams_new();
  DAW_STREAMER *streamer = daw_streamer_new(streams);
  DAW_HOST host = {
      .streams = streams, .pump = daw_streamer_pump_cb, .pump_user = streamer};
  float *streamed = calloc(2 * max, sizeof(float));
  const size_t bytes = render(other, &host, streamed, max);

  DAW_TEST_ASSERT(bytes == count &&
                      !memcmp(whole, streamed, count * 2 * sizeof(float)) &&
                      atomic_load(&streams->underruns) == 0,
                  "warped and streamed past a head of %d: the same bits, no "
                  "underrun (%u)",
                  HEAD, atomic_load(&streams->underruns));
  daw_streamer_pump(streamer);
  daw_streamer_free(streamer);
  daw_streams_free(streams);
  daw_project_free(other);

  /* at the song's own tempo: the clip as it is, warp or not */
  DAW_PROJECT *second_project = warped_song(0, 120000, 0);
  DAW_PROJECT *song = warped_song(0, 120000, 1);

  render(second_project, NULL, whole, max);
  render(song, NULL, streamed, max);
  DAW_TEST_ASSERT(!memcmp(whole, streamed, 3 * BEAT * 2 * sizeof(float)),
                  "warped at the song's tempo: the same bits as not warped");

  /* a tempo change inside it: two regions, the second from exactly where
   * the first stops */
  DAW_TEMPO t90 = daw_tempo_bpm(90000, RATE);
  daw_tempo_map_set(&song->tempo, DAW_PPQN, t90, 4);
  DAW_AUDIO_REGION *region;
  size_t region_count;
  daw_clips_regions(song->tracks[0], &song->tempo, INT64_MAX, &region,
                    &region_count);

  int exact = region_count == 2;
  if (exact) {
    const uint64_t at =
        region[0].frac +
        (uint64_t)(region[0].end - region[0].start) * region[0].step;
    const int64_t frame = region[0].offset + (int64_t)(at >> 32);

    exact = region[1].start == region[0].end && region[1].offset == frame &&
            (int64_t)region[1].frac - (int64_t)(uint32_t)at <= 1 &&
            (int64_t)(uint32_t)at - (int64_t)region[1].frac <= 1 &&
            region[0].step == DAW_CLIP_STEP_ONE &&
            region[1].step == DAW_CLIP_STEP_ONE * 3 / 4;
  }

  DAW_TEST_ASSERT(exact,
                  "across a change to 90 BPM: a region each side, the second "
                  "going on where the first ends, at 3/4 the speed");
  free(region);
  daw_project_free(second_project);
  daw_project_free(song);

  DAW_TEST_ASSERT(daw_clip_guess_bpm(8 * RATE, RATE) == 120000 &&
                      daw_clip_guess_bpm(2 * RATE, RATE) == 120000 &&
                      daw_clip_guess_bpm(RATE, RATE) == 120000 &&
                      daw_clip_guess_bpm(6 * RATE, RATE) == 160000 &&
                      daw_clip_guess_bpm(33 * RATE, RATE) == 0 &&
                      daw_clip_guess_bpm(RATE / 8, RATE) == 0,
                  "a loop's BPM from its length: 16 beats of 8 s, 4 of 2 s, "
                  "2 of 1 s are 120, 6 s 16 beats at 160; a song, a hit: "
                  "none");
  DAW_PROJECT *this_project = warped_song(0, 60000, 1);
  const DAW_CLIP *clip = this_project->tracks[0]->clips[0];

  DAW_TEST_ASSERT(
      daw_clip_offset_at(clip, &this_project->tempo, DAW_PPQN) ==
              1000 + 2 * BEAT &&
          daw_clip_tick_of(clip, &this_project->tempo, 1000 + 2 * BEAT) ==
              DAW_PPQN &&
          daw_clip_tick_of(clip, &this_project->tempo, 0) == -DAW_PPQN / 48 &&
          daw_clip_sample_end(clip, &this_project->tempo) ==
              (int64_t)(3 * RATE - 1000) / 2,
      "a beat in at 2x: two beats of the file; the tick its frame "
      "plays at, back; where it would begin, where it runs out");
  daw_project_free(this_project);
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
  DAW_PROJECT *other = warped_song(0, 60000, 1);
  render(other, NULL, whole, max);
  daw_project_free(other);
  DAW_PROJECT *second_project = warped_song(HEAD, 60000, 1);
  DAW_STREAMS *streams = daw_streams_new();
  DAW_STREAMER *streamer = daw_streamer_new(streams);
  DAW_HOST host = {.streams = streams};
  char err[256];
  DAW_PLAN *plan =
      daw_plan_build_host(second_project, NULL, &host, err, sizeof err);
  DAW_TEST_ASSERT(plan && daw_streamer_start(streamer),
                  "warped: a plan, the reader");
  const struct timespec nap = {0, 5 * 1000 * 1000};
  static float got[512 * 2];
  const int64_t ls = BEAT / 2;
  const int64_t le = BEAT * 3 / 2;
  int64_t pos = ls - 3000;

  for (int i = 0; i < 10; i++) {
    DAW_TRANSPORT transport;
    daw_transport_at(&transport, &second_project->tempo, RATE, pos, 0);
    daw_plan_process(plan, got, 512, &transport);
    nanosleep(&nap, NULL);
  }

  int wraps = 0;
  int same = 1;

  while (wraps < 4) {
    DAW_TRANSPORT transport;
    daw_transport_at(&transport, &second_project->tempo, RATE, pos, 1);
    transport.looping = 1;
    transport.loop_start = ls;
    transport.loop_end = le;
    uint32_t idx = 512;

    if (pos + idx > le) {
      idx = (uint32_t)(le - pos);
    }

    daw_rt_guarded = 1;
    daw_plan_process(plan, got, idx, &transport);
    daw_rt_guarded = 0;
    same &= !memcmp(got, whole + 2 * pos, (size_t)idx * 2 * sizeof(float));
    pos += idx;

    if (pos == le) {
      pos = ls;
      wraps++;
    }

    nanosleep(&nap, NULL);
  }

  DAW_TEST_ASSERT(same && atomic_load(&streams->underruns) == 0,
                  "warped, around a loop past the head at 2x: the same bits, "
                  "no underrun (%u)",
                  atomic_load(&streams->underruns));
  const int64_t at = BEAT * 17 / 10;

  for (int i = 0; i < 20; i++) {
    DAW_TRANSPORT transport;
    daw_transport_at(&transport, &second_project->tempo, RATE, at, 0);
    daw_plan_process(plan, got, 512, &transport);
    nanosleep(&nap, NULL);
  }

  same = 1;
  pos = at;

  for (int i = 0; i < 20; i++) {
    DAW_TRANSPORT transport;
    daw_transport_at(&transport, &second_project->tempo, RATE, pos, 1);
    daw_rt_guarded = 1;
    daw_plan_process(plan, got, 512, &transport);
    daw_rt_guarded = 0;
    same &= !memcmp(got, whole + 2 * pos, 512 * 2 * sizeof(float));
    pos += 512;
    nanosleep(&nap, NULL);
  }

  DAW_TEST_ASSERT(same && atomic_load(&streams->underruns) == 0,
                  "warped, from a stop mid-clip: cued while stopped, the same "
                  "bits, no underrun");
  daw_plan_free(plan);
  daw_streamer_pump(streamer);
  daw_streamer_free(streamer);
  daw_streams_free(streams);
  daw_project_free(second_project);
}

static void test_markers(float *whole, size_t max) {
  /* at the song's tempo, but beat 1 pinned two beats into the file: the
   * first beat read at 2x, then on at the BPM's speed from there */
  DAW_PROJECT *project = warped_song(0, 120000, 1);
  DAW_CLIP *clip = project->tracks[0]->clips[0];

  DAW_TEST_ASSERT(daw_clip_marker_add(clip, 0, 1000) == 0 &&
                      daw_clip_marker_add(clip, DAW_PPQN, 1000 + 2 * BEAT) ==
                          1 &&
                      daw_clip_marker_add(clip, DAW_PPQN / 2, 999) < 0 &&
                      daw_clip_marker_add(clip, DAW_PPQN, 5) < 0,
                  "markers kept in order; one crossing another refused");
  render(project, NULL, whole, max);
  const DAW_SAMPLE *sample = project->samples[0];
  UDSP_VSINC vsinc;
  float *table = malloc(udsp_vsinc_floats(UDSP_VSINC_ZEROS) * sizeof(float));
  udsp_vsinc_init(&vsinc, UDSP_VSINC_ZEROS, table);
  float *mono = malloc(BEAT * sizeof(float));
  udsp_vsinc_run(&vsinc, sample->frames, 1, 0, sample->frame_count, 1000, 0,
                 2 * UDSP_VSINC_ONE, mono, 1, BEAT);
  int fast = 1;
  int plain = 1;

  for (size_t i = 0; i < BEAT; i++) {
    fast &= whole[2 * i] == mono[i];
    plain &= whole[2 * (BEAT + i)] == sample->frames[1000 + 2 * BEAT + i];
  }

  DAW_TEST_ASSERT(fast && plain,
                  "the first beat the file at 2x through the sinc, the "
                  "second the file as it is from the marker on");
  const DAW_TEMPO_MAP *tempo_map = &project->tempo;

  DAW_TEST_ASSERT(
      daw_clip_offset_at(clip, tempo_map, DAW_PPQN / 2) == 1000 + BEAT &&
          daw_clip_tick_of(clip, tempo_map, 1000 + BEAT) == DAW_PPQN / 2 &&
          daw_clip_offset_at(clip, tempo_map, DAW_PPQN * 3 / 2) ==
              1000 + 2 * BEAT + BEAT / 2 &&
          daw_clip_tick_of(clip, tempo_map, 1000 + 3 * BEAT) == DAW_PPQN * 2,
      "frames and ticks through the markers both ways");
  daw_clip_marker_remove(clip, 0);
  DAW_TEST_ASSERT(clip->n_markers == 1 && clip->markers[0].tick == DAW_PPQN &&
                      daw_clip_offset_at(clip, tempo_map, 0) == 1000 + BEAT,
                  "one left: the BPM's speed both sides of it");
  int all = 1;

  for (int i = 1; i < DAW_CLIP_MARKERS_MAX; i++) {
    all &= daw_clip_marker_add(clip, DAW_PPQN + i, 1000 + 2 * BEAT + i) == i;
  }

  DAW_TEST_ASSERT(all && clip->n_markers == DAW_CLIP_MARKERS_MAX &&
                      daw_clip_marker_add(clip, 4 * DAW_PPQN, 1000 + 4 * BEAT) <
                          0,
                  "as many as a clip holds, then refused");
  free(table);
  free(mono);
  daw_project_free(project);
}

/* --- effects ---------------------------------------------------------------
 */

/* a two second clip from frame 1000 with fx on, no fades; warped at 60
 * BPM if warp */
static DAW_PROJECT *fx_song(uint64_t head, uint32_t fx, int warp) {
  DAW_PROJECT *project = daw_project_new(RATE);
  char err[256];
  DAW_SAMPLE *sample = daw_sample_load(project, path, head, err, sizeof err);
  sample->total = 3 * RATE;
  DAW_TRACK *aud_track = daw_track_add(project, "aud", DAW_TRACK_AUDIO, -1);
  DAW_CLIP *clip =
      daw_clip_add_audio(aud_track, 0, DAW_PPQN * 4, sample, 1000, RATE);

  clip->fade_in = clip->fade_out = 0;
  clip->fx = fx;

  if (warp) {
    clip->warp = 1;
    clip->bpm_milli = 60000;
  }

  project->length = DAW_PPQN * 5;
  return project;
}

static void test_reverse(float *whole, size_t max) {
  float *out = calloc(2 * max, sizeof(float));
  DAW_PROJECT *other = fx_song(0, 0, 0);
  const float *x = other->samples[0]->frames;
  const size_t len = render(other, NULL, out, max);
  DAW_PROJECT *second_project = fx_song(0, DAW_CLIP_REVERSE, 0);
  const size_t bytes = render(second_project, NULL, whole, max);
  int same = len == bytes;

  for (size_t i = 0; i < 2 * BEAT; i++) {
    /* offset 1000 of the mirror: the file's last frames but 1000 */
    same &= whole[2 * i] == x[3 * RATE - 1 - 1000 - i];
  }

  DAW_TEST_ASSERT(same && other->samples[0]->frame_count == 3 * RATE,
                  "reversed: the mirror's frames from its offset on");

  /* the sample's head is the mirror's end: this one starts past the file
   * in memory, streams back through it, then comes to the head */
  for (int warp = 0; warp < 2; warp++) {
    DAW_PROJECT *project = fx_song(0, DAW_CLIP_REVERSE, warp);
    DAW_PROJECT *song =
        fx_song(warp ? 44000 : 2 * RATE, DAW_CLIP_REVERSE, warp);
    song->tracks[0]->clips[0]->offset = project->tracks[0]->clips[0]->offset =
        40000;
    const size_t new_w = render(project, NULL, whole, max);
    DAW_STREAMS *streams = daw_streams_new();
    DAW_STREAMER *streamer = daw_streamer_new(streams);
    DAW_HOST host = {.streams = streams,
                     .pump = daw_streamer_pump_cb,
                     .pump_user = streamer};
    const size_t new_h = render(song, &host, out, max);
    double e = 0.0;

    for (size_t i = 0; i < new_w * 2; i++) {
      e += (double)whole[i] * whole[i];
    }

    DAW_TEST_ASSERT(song->samples[0]->streamed && new_w == new_h && e > 100.0 &&
                        !memcmp(whole, out, new_w * 2 * sizeof(float)) &&
                        atomic_load(&streams->underruns) == 0,
                    "reversed%s, streamed back past a head: the same bits, "
                    "no underrun (%u)",
                    warp ? " and warped" : "",
                    atomic_load(&streams->underruns));
    daw_streamer_pump(streamer);
    DAW_TEST_ASSERT(all_free(streams), "every slot free again");
    daw_streamer_free(streamer);
    daw_streams_free(streams);
    daw_project_free(project);
    daw_project_free(song);
  }

  free(out);
  daw_project_free(other);
  daw_project_free(second_project);
}

static void test_fx(float *whole, size_t max) {
  float *out = calloc(2 * max, sizeof(float));
  DAW_PROJECT *other = fx_song(0, 0, 0);
  const size_t count = render(other, NULL, whole, max);
  DAW_PROJECT *second_project = fx_song(0, DAW_CLIP_INVERT, 0);
  size_t bytes = render(second_project, NULL, out, max);
  int neg = count == bytes;

  for (size_t i = 0; i < count * 2; i++) {
    neg &= out[i] == -whole[i];
  }

  DAW_TEST_ASSERT(neg, "inverted: every sample's sign");
  daw_project_free(second_project);

  second_project = fx_song(0, DAW_CLIP_NORMALIZE, 0);
  float peak = 0.0f;
  const DAW_SAMPLE *sample = second_project->samples[0];

  for (uint32_t i = 0; i < sample->frame_count * sample->channels; i++) {
    peak = fmaxf(peak, fabsf(sample->frames[i]));
  }

  render(second_project, NULL, out, max);
  float loud = 0.0f;

  for (size_t i = 0; i < 2 * BEAT; i++) {
    loud = fmaxf(loud, fabsf(out[2 * i]));
  }

  DAW_TEST_ASSERT(sample->peak == peak && peak < 0.6f && loud > 0.95f &&
                      loud < 1.01f,
                  "normalized: its loudest at full scale (%.3f from %.3f)",
                  (double)loud, (double)peak);
  daw_project_free(second_project);
  daw_project_free(other);

  /* a stereo file: left full, right silent */
  char st[300];
  snprintf(st, sizeof st, "%s.st.wav", path);
  const float frames[8] = {0.5f, 0.0f, 0.5f, 0.0f, 0.5f, 0.0f, 0.5f, 0.0f};

  for (int k = 0; k < 2; k++) {
    DAW_PROJECT *project = daw_project_new(RATE);
    float *frame = malloc(sizeof frames);
    memcpy(frame, frames, sizeof frames);
    DAW_SAMPLE *other_sample = daw_sample_add(project, st, frame, 4, RATE, 2);
    other_sample->total = 4;
    DAW_TRACK *aud_track = daw_track_add(project, "aud", DAW_TRACK_AUDIO, -1);
    DAW_CLIP *clip =
        daw_clip_add_audio(aud_track, 0, 24, other_sample, 0, RATE);

    clip->fade_in = clip->fade_out = 0;
    clip->fx = k ? DAW_CLIP_MONO : DAW_CLIP_SWAP;
    project->length = 24;
    render(project, NULL, out, max);
    DAW_TEST_ASSERT(k ? out[0] == 0.25f && out[1] == 0.25f
                      : out[0] == 0.0f && out[1] == 0.5f,
                    "%s: L %.2f R %.2f", k ? "summed" : "swapped",
                    (double)out[0], (double)out[1]);
    daw_project_free(project);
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
  FILE *file = fopen(path, "r+b");

  if (!file) {
    return 1;
  }

  fseek(file, 44, SEEK_SET);
  for (int i = 0; i < 3 * RATE; i++) {
    double t = (double)i / RATE;
    long value =
        lround(0.5 * sin(2.0 * M_PI * (110.0 * t + 60.0 * t * t)) * 32767.0);
    unsigned char bytes[2];

    fx_u16(bytes, (unsigned)(value & 0xffff));
    fwrite(bytes, 1, 2, file);
  }

  fclose(file);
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
