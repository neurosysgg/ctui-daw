#define _DEFAULT_SOURCE /* mkdtemp */

/* d9e: freezing a track -- its devices' output before its fader rendered
 * into a file, played instead of them: the song the same bits frozen or
 * not (its latency, its sends, its fader after it), a muted track's too;
 * the tail fixed, cut where it's quiet, held to the devices' figure, a
 * minute at most; an unfinished freeze's file gone; the project's
 * fields round trip. d9f: flattened, the same bits again and undone;
 * bounced (a track, a group), the original muted and the song the same;
 * the file cut into pieces at the clips' runs */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/edit.h"
#include "engine/plan/plan.h"
#include "engine/render.h"
#include "import/audio_clip.h"
#include "import/project.h"
#include "io/freeze.h"
#include "io/wav.h"
#include "late_device.h"
#include "ui/arrange/arrange.h"

#define RATE 48000
#define BEAT DAW_PPQN

static char dir[64];

/* HUM: a constant 0.25 whatever comes in, ringing on for its parameter's
 * frames (DAW_TAIL_FOREVER past 1e9) -- never quiet, so an auto tail
 * ends at its figure */
static const DAW_PARAM_INFO HUM_INFO[] = {
    {.id = 0, .name = "tail", .unit = "", .max = 4e9f},
};

static size_t hum_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(float);
}

static void hum_set(void *state, uint32_t i, float value) {
  (void)i;
  *(float *)state = value;
}

static void hum_process(void *state, const DAW_PROCESS *proc) {
  (void)state;
  for (uint32_t i = 0; i < 2 * proc->frames; i++) {
    proc->io[i] = 0.25f;
  }
}

static uint32_t hum_tail(const void *state) {
  const float t = *(const float *)state;
  return t > 1e9f ? DAW_TAIL_FOREVER : (uint32_t)t;
}

static const DAW_DEVICE_TYPE HUM = {.id = "test.hum",
                                    .name = "Hum",
                                    .role = DAW_ROLE_EFFECT,
                                    .n_params = 1,
                                    .params = HUM_INFO,
                                    .size = hum_size,
                                    .init = late_init,
                                    .set_param = hum_set,
                                    .process = hum_process,
                                    .tail = hum_tail};

static DAW_TRACK *midi(DAW_PROJECT *project, const char *name, uint8_t pitch) {
  DAW_TRACK *track = daw_track_add(project, name, DAW_TRACK_MIDI, -1);
  DAW_DEVICE *voice = daw_chain_add(&track->chain, "utrk.voice");
  daw_device_set(voice, "wave", 2.0f);
  DAW_CLIP *clip = daw_clip_add(track, 0, project->length);

  daw_clip_note(clip, 0, 2 * BEAT, pitch, 1.0f);
  return track;
}

/* a lead through a delay (and a late device: not in a saved project's
 * registry) into a return, a bass beside it */
static DAW_PROJECT *song_late(int with_late) {
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 4 * BEAT;
  DAW_TRACK *lead_track = midi(project, "lead", 69);

  daw_chain_add(&lead_track->chain, "udsp.delay");
  if (with_late) {
    late(&lead_track->chain);
  }

  lead_track->chain.mixer.volume = 0.5f;
  lead_track->chain.mixer.pan = -0.25f;
  lead_track->chain.mixer.send[0] = 0.5f;
  midi(project, "bass", 45)->chain.mixer.volume = 0.5f;
  DAW_TRACK *track = daw_track_add(project, "A", DAW_TRACK_RETURN, -1);

  daw_chain_add(&track->chain, "udsp.delay");
  return project;
}

static DAW_PROJECT *song(void) { return song_late(1); }

static size_t render(const DAW_PROJECT *project, uint32_t tail_ms,
                     float **out) {
  DAW_RENDER render;
  char err[256];

  *out = NULL;
  if (!daw_render_open(&render, project, tail_ms, err, sizeof err)) {
    printf("    (%s)\n", err);
    return 0;
  }

  const size_t end = (size_t)render.end;
  *out = calloc(end * 2 + 2, sizeof(float));
  const size_t got = *out ? daw_render_next(&render, *out, end) : 0;

  daw_render_close(&render);
  return got;
}

/* track i frozen into dir/name: its frames and tail; 0 failed */
static int freeze(DAW_PROJECT *project, size_t i, const char *name,
                  int64_t *frames, int64_t *tail) {
  char path[256];
  char err[512] = "";
  snprintf(path, sizeof path, "%s/%s", dir, name);
  DAW_FREEZE *freeze = daw_freeze_open(project, i, path, NULL, err, sizeof err);
  int rc = freeze ? 1 : -1;

  while (rc > 0) {
    rc = daw_freeze_step(freeze, 1000, err, sizeof err);
  }

  if (rc < 0) {
    printf("    (%s)\n", err);
  }

  *frames = freeze ? daw_freeze_frames(freeze) : 0;
  *tail = freeze ? daw_freeze_tail(freeze) : 0;
  daw_freeze_close(freeze);

  return rc == 0;
}

/* the file at dir/name as track i's frozen sample */
static int thaw_in(DAW_PROJECT *project, size_t i, const char *name,
                   int64_t frames) {
  char path[256];
  char err[512];
  snprintf(path, sizeof path, "%s/%s", dir, name);
  DAW_SAMPLE *sample = daw_clip_sample(project, path, dir, 0, err, sizeof err);

  if (!sample) {
    printf("    (%s)\n", err);
    return 0;
  }

  project->tracks[i]->frozen = sample;
  project->tracks[i]->frozen_frames = frames;
  return 1;
}

static int64_t song_end(const DAW_PROJECT *project) {
  return daw_tempo_map_frame(&project->tempo, project->length);
}

static void test_same(void) {
  DAW_PROJECT *project = song();
  project->freeze_tail_ms = 1000;
  float *want;
  float *got;
  const size_t len = render(project, 1000, &want);
  int64_t frames;
  int64_t tail;
  const int ok = freeze(project, 0, "lead.wav", &frames, &tail);
  DAW_TEST_ASSERT(ok && frames == song_end(project) + RATE && tail == RATE &&
                      len == (size_t)frames,
                  "frozen: the song and a fixed second of tail (%lld, %lld)",
                  (long long)frames, (long long)tail);
  char err[256];
  DAW_PLAN *before = daw_plan_build(project, NULL, err, sizeof err);
  thaw_in(project, 0, "lead.wav", frames);
  DAW_PLAN *after = daw_plan_build(project, NULL, err, sizeof err);
  const size_t count = render(project, 1000, &got);

  DAW_TEST_ASSERT(count == len && want && got &&
                      !memcmp(want, got, len * 2 * 4),
                  "the song frozen: the same bits -- its latency, its fader "
                  "and pan, its send to the return after the file");
  DAW_TEST_ASSERT(
      before && after &&
          daw_plan_instances(after) == daw_plan_instances(before) - 3 &&
          daw_plan_latency(after) == 0 && daw_plan_latency(before) == LATE_N,
      "its three devices out of the plan, their latency too");
  daw_plan_free(before);
  daw_plan_free(after);
  free(want);
  free(got);

  /* muted: the file's what its devices gave all the same */
  project->tracks[0]->frozen = NULL;
  project->tracks[0]->chain.mixer.mute = 1;
  render(project, 1000, &want);
  freeze(project, 0, "muted.wav", &frames, &tail);
  float *frame = NULL;
  uint32_t fn;
  uint32_t rate;
  uint32_t ch;
  char path[256];

  snprintf(path, sizeof path, "%s/muted.wav", dir);
  daw_wav_load(path, &frame, &fn, &rate, &ch, err, sizeof err);
  float peak = 0;

  for (uint32_t i = 0; frame && i < fn * 2; i++) {
    peak = fabsf(frame[i]) > peak ? fabsf(frame[i]) : peak;
  }

  thaw_in(project, 0, "muted.wav", frames);
  render(project, 1000, &got);
  DAW_TEST_ASSERT(peak > 0.1f && want && got && !memcmp(want, got, len * 2 * 4),
                  "a muted track frozen: its file heard or not (%g), the song "
                  "the same",
                  peak);
  free(frame);
  free(want);
  free(got);
  daw_project_free(project);
}

static void test_tail(void) {
  /* a voice alone: quiet soon after the song */
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 4 * BEAT;
  midi(project, "v", 60);
  int64_t frames;
  int64_t tail;
  int ok = freeze(project, 0, "v.wav", &frames, &tail);
  DAW_TEST_ASSERT(
      ok && tail >= 0 && tail < RATE / 2 && frames == song_end(project) + tail,
      "auto: a voice's tail cut where it's quiet (%lld)", (long long)tail);
  /* never quiet: the devices' figure */
  DAW_DEVICE *udsp_clip =
      daw_chain_add(&project->tracks[0]->chain, "udsp.clip");

  udsp_clip->type = &HUM;
  udsp_clip->params[0] = 2400.0f;
  ok = freeze(project, 0, "hum.wav", &frames, &tail);
  /* the voice's own release on top (144 frames) */
  DAW_TEST_ASSERT(ok && tail >= 2400 && tail <= 2400 + RATE / 100,
                  "auto, never quiet: as long as its devices say (%lld)",
                  (long long)tail);
  /* for good: a minute */
  udsp_clip->params[0] = 4e9f;
  ok = freeze(project, 0, "forever.wav", &frames, &tail);
  DAW_TEST_ASSERT(ok && tail == (int64_t)DAW_FREEZE_TAIL_MAX * RATE / 1000,
                  "auto, ringing on for good: a minute (%lld)",
                  (long long)tail);
  /* fixed: exactly that */
  project->freeze_tail_ms = 250;
  ok = freeze(project, 0, "fixed.wav", &frames, &tail);
  DAW_TEST_ASSERT(ok && tail == RATE / 4, "fixed: 250 ms (%lld)",
                  (long long)tail);
  daw_project_free(project);
}

static void test_cancel(void) {
  DAW_PROJECT *project = song();
  char path[256];
  char err[256];
  snprintf(path, sizeof path, "%s/cancel.wav", dir);
  DAW_FREEZE *freeze = daw_freeze_open(project, 0, path, NULL, err, sizeof err);
  const int more =
      freeze && daw_freeze_step(freeze, 1000, err, sizeof err) == 1;
  const double at = freeze ? daw_freeze_progress(freeze) : -1;
  struct stat file_info;
  const int made = stat(path, &file_info) == 0;

  daw_freeze_close(freeze);
  DAW_TEST_ASSERT(more && at > 0 && at < 1 && made &&
                      stat(path, &file_info) != 0,
                  "cancelled after a step: its file gone (%g)", at);
  DAW_TEST_ASSERT(!daw_freeze_open(project, 9, path, NULL, err, sizeof err),
                  "no such track: refused (%s)", err);
  daw_project_free(project);
}

static void test_project(void) {
  DAW_PROJECT *project = song_late(0);
  project->freeze_tail_ms = 500;
  int64_t frames;
  int64_t tail;
  freeze(project, 0, "saved.wav", &frames, &tail);
  thaw_in(project, 0, "saved.wav", frames);
  char proj[128];
  char err[512];
  char warn[512] = "";
  snprintf(proj, sizeof proj, "%s/proj", dir);
  const int saved = daw_project_save(project, proj, err, sizeof err);
  DAW_PROJECT *reloaded =
      saved ? daw_project_load(proj, 0, err, sizeof err, warn, sizeof warn)
            : NULL;
  const DAW_TRACK *track = reloaded ? reloaded->tracks[0] : NULL;

  DAW_TEST_ASSERT(track && track->frozen && track->frozen_frames == frames &&
                      strstr(track->frozen->path, "/proj/samples/") &&
                      reloaded->freeze_tail_ms == 500 &&
                      !reloaded->tracks[1]->frozen,
                  "saved and loaded: frozen, its file in the project's "
                  "samples/, the tail setting (%s%s)",
                  saved ? "" : err, warn);
  daw_project_free(reloaded);
  daw_project_free(project);
}

/* the first `count` frames of two renders the same */
static int same_head(const float *a, const float *band, size_t count) {
  return a && band && !memcmp(a, band, count * 2 * sizeof(float));
}

static void test_flatten(void) {
  DAW_PROJECT *project = song();
  project->freeze_tail_ms = 1000;
  float *want;
  float *got;
  const size_t len = render(project, 1000, &want);
  int64_t frames;
  int64_t tail;
  freeze(project, 0, "flat.wav", &frames, &tail);
  thaw_in(project, 0, "flat.wav", frames);
  DAW_HISTORY *history = daw_history_new(project, 100);
  daw_edit_begin(history, "Flatten", 0);
  const int ok = daw_arr_flatten(history, project, 0);
  daw_edit_end(history);
  const DAW_TRACK *track = project->tracks[0];

  DAW_TEST_ASSERT(ok && track->kind == DAW_TRACK_AUDIO &&
                      !track->chain.n_devices && track->n_clips == 1 &&
                      !track->frozen && track->clips[0]->sample &&
                      !track->clips[0]->fade_in,
                  "flattened: an audio track of its file, no devices, thawed "
                  "(%zu clips)",
                  track->n_clips);
  render(project, 1000, &got);
  DAW_TEST_ASSERT(same_head(want, got, len),
                  "flattened: the song the same bits (its tail a clip now)");
  free(got);
  daw_history_undo(history);
  render(project, 1000, &got);
  DAW_TEST_ASSERT(project->tracks[0]->kind == DAW_TRACK_MIDI &&
                      project->tracks[0]->chain.n_devices == 3 &&
                      project->tracks[0]->frozen && same_head(want, got, len),
                  "undone: frozen again, its devices back, the same bits");
  free(got);
  free(want);
  daw_history_free(history);
  daw_project_free(project);
}

static void test_bounce(void) {
  /* a track: the bounce under it, the original muted -- the same song */
  DAW_PROJECT *project = song_late(0);
  project->tracks[0]->chain.mixer.send[0] = 0; /* a bounce has no sends */
  project->freeze_tail_ms = 1000;
  float *want;
  float *got;
  const size_t len = render(project, 1000, &want);
  int64_t frames;
  int64_t tail;
  freeze(project, 0, "bounce.wav", &frames, &tail);

  char path[256];
  char err[256];
  snprintf(path, sizeof path, "%s/bounce.wav", dir);
  DAW_SAMPLE *sample = daw_clip_sample(project, path, dir, 0, err, sizeof err);
  DAW_HISTORY *history = daw_history_new(project, 100);
  daw_edit_begin(history, "Bounce", 0);
  const int at =
      sample ? daw_arr_bounce(history, project, 0, sample, frames) : -1;
  daw_edit_end(history);
  const DAW_TRACK *track = at >= 0 ? project->tracks[at] : NULL;

  DAW_TEST_ASSERT(at == 1 && track && track->kind == DAW_TRACK_AUDIO &&
                      !strcmp(track->name, "lead bounce") &&
                      track->chain.mixer.volume == 0.5f &&
                      track->chain.mixer.pan == -0.25f && track->n_clips == 1 &&
                      project->tracks[0]->chain.n_devices == 2,
                  "bounced: an audio track under it, its volume and pan, "
                  "the original as it was");
  project->tracks[0]->chain.mixer.mute = 1;
  render(project, 1000, &got);
  DAW_TEST_ASSERT(same_head(want, got, len),
                  "the original muted: the song the same bits");
  free(got);
  free(want);
  daw_history_free(history);
  daw_project_free(project);

  /* a group: its tracks through their faders, before its own */
  project = daw_project_new(RATE);
  project->length = 4 * BEAT;
  DAW_TRACK *drums_track = daw_track_add(project, "drums", DAW_TRACK_GROUP, -1);
  drums_track->chain.mixer.volume = 0.5f;
  DAW_TRACK *track_x = daw_track_add(project, "x", DAW_TRACK_MIDI, 0);

  daw_chain_add(&track_x->chain, "utrk.voice");
  daw_clip_note(daw_clip_add(track_x, 0, BEAT), 0, BEAT, 60, 1.0f);
  track_x->chain.mixer.volume = 0.5f;
  DAW_TRACK *track_y = daw_track_add(project, "y", DAW_TRACK_MIDI, 0);

  daw_chain_add(&track_y->chain, "utrk.voice");
  daw_clip_note(daw_clip_add(track_y, 2 * BEAT, BEAT), 0, BEAT, 67, 1.0f);
  midi(project, "other", 48);
  project->freeze_tail_ms = 500;
  const size_t count = render(project, 500, &want);

  freeze(project, 0, "group.wav", &frames, &tail);
  snprintf(path, sizeof path, "%s/group.wav", dir);
  sample = daw_clip_sample(project, path, dir, 0, err, sizeof err);
  history = daw_history_new(project, 100);
  daw_edit_begin(history, "Bounce", 0);
  const int gat =
      sample ? daw_arr_bounce(history, project, 0, sample, frames) : -1;

  daw_edit_end(history);
  track = gat >= 0 ? project->tracks[gat] : NULL;
  DAW_TEST_ASSERT(gat == 3 && track && track->parent == -1 &&
                      track->chain.mixer.volume == 0.5f && track->n_clips == 2,
                  "a group bounced: after what's inside it, beside it, a "
                  "piece for each of its tracks' clips (%zu)",
                  track ? track->n_clips : 0);
  drums_track->chain.mixer.mute = 1;
  render(project, 500, &got);
  DAW_TEST_ASSERT(same_head(want, got, count),
                  "the group muted: the song the same bits");
  free(got);
  free(want);
  daw_history_free(history);
  daw_project_free(project);
}

static void test_parts(void) {
  /* two clips apart: a piece each, the first into the gap only while
   * it's loud; a clip overlapping the second joins it */
  DAW_PROJECT *project = daw_project_new(RATE);
  project->length = 16 * BEAT;
  DAW_TRACK *track = daw_track_add(project, "v", DAW_TRACK_MIDI, -1);

  daw_chain_add(&track->chain, "utrk.voice");
  daw_clip_note(daw_clip_add(track, 0, 4 * BEAT), 0, BEAT, 60, 1.0f);
  DAW_CLIP *c2 = daw_clip_add(track, 8 * BEAT, 2 * BEAT);
  daw_clip_note(c2, 0, BEAT, 64, 1.0f);
  DAW_CLIP *c3 = daw_clip_add(track, 9 * BEAT, 2 * BEAT);
  daw_clip_note(c3, 0, BEAT, 67, 1.0f);
  int64_t frames;
  int64_t tail;
  freeze(project, 0, "parts.wav", &frames, &tail);

  char path[256];
  char err[256];
  snprintf(path, sizeof path, "%s/parts.wav", dir);
  const DAW_SAMPLE *sample =
      daw_clip_sample(project, path, dir, 0, err, sizeof err);
  DAW_ARR_PART parts[8];
  const size_t frame_count =
      sample ? daw_arr_render_parts(project, 0, sample, frames, parts, 8) : 0;
  const int64_t frame = daw_tempo_map_frame(&project->tempo, 8 * BEAT);

  DAW_TEST_ASSERT(frame_count == 2 && parts[0].start == 0 &&
                      parts[0].offset == 0 && parts[0].length >= 4 * BEAT &&
                      parts[0].length < 5 * BEAT &&
                      parts[1].start == 8 * BEAT && parts[1].offset == frame &&
                      parts[1].length >= 3 * BEAT,
                  "two runs: a piece each, the first a little into the gap "
                  "(%lld ticks), the second the overlapping two",
                  frame_count ? (long long)parts[0].length : -1);
  daw_project_free(project);
}

int main(void) {
  snprintf(dir, sizeof dir, "/tmp/daw-freeze-XXXXXX");
  if (!mkdtemp(dir)) {
    return 1;
  }

  test_same();
  test_tail();
  test_cancel();
  test_project();
  test_flatten();
  test_bounce();
  test_parts();

  if (daw_test_rm_rf(dir) != 0) {
    printf("  (%s left)\n", dir);
  }

  return daw_test_summary();
}
