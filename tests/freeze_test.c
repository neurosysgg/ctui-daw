#define _DEFAULT_SOURCE /* mkdtemp */

/* d9e: freezing a track -- its devices' output before its fader rendered
 * into a file, played instead of them: the song the same bits frozen or
 * not (its latency, its sends, its fader after it), a muted track's too;
 * the tail fixed, cut where it's quiet, held to the devices' figure, a
 * minute at most; an unfinished freeze's file gone; the project's
 * fields round trip */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/plan.h"
#include "engine/render.h"
#include "import/audio_clip.h"
#include "import/project.h"
#include "io/freeze.h"
#include "io/wav.h"
#include "late_device.h"

#define RATE 48000
#define BEAT DAW_PPQN

static char dir[64];

/* HUM: a constant 0.25 whatever comes in, ringing on for its parameter's
 * frames (DAW_TAIL_FOREVER past 1e9) -- never quiet, so an auto tail
 * ends at its figure */
static const DAW_PARAM_INFO HUM_INFO[] = {
    {.id = 0, .name = "tail", .unit = "", .max = 4e9f},
};

static size_t hum_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(float);
}

static void hum_set(void *st, uint32_t i, float v) {
  (void)i;
  *(float *)st = v;
}

static void hum_process(void *st, const DAW_PROCESS *p) {
  (void)st;
  for (uint32_t i = 0; i < 2 * p->frames; i++) {
    p->io[i] = 0.25f;
  }
}

static uint32_t hum_tail(const void *st) {
  const float t = *(const float *)st;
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

static DAW_TRACK *midi(DAW_PROJECT *p, const char *name, uint8_t pitch) {
  DAW_TRACK *t = daw_track_add(p, name, DAW_TRACK_MIDI, -1);
  DAW_DEVICE *v = daw_chain_add(&t->chain, "utrk.voice");
  daw_device_set(v, "wave", 2.0f);
  DAW_CLIP *c = daw_clip_add(t, 0, p->length);
  daw_clip_note(c, 0, 2 * BEAT, pitch, 1.0f);
  return t;
}

/* a lead through a delay (and a late device: not in a saved project's
 * registry) into a return, a bass beside it */
static DAW_PROJECT *song_late(int with_late) {
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 4 * BEAT;
  DAW_TRACK *a = midi(p, "lead", 69);
  daw_chain_add(&a->chain, "udsp.delay");
  if (with_late) {
    late(&a->chain);
  }
  a->chain.mixer.volume = 0.5f;
  a->chain.mixer.pan = -0.25f;
  a->chain.mixer.send[0] = 0.5f;
  midi(p, "bass", 45)->chain.mixer.volume = 0.5f;
  DAW_TRACK *r = daw_track_add(p, "A", DAW_TRACK_RETURN, -1);
  daw_chain_add(&r->chain, "udsp.delay");
  return p;
}

static DAW_PROJECT *song(void) { return song_late(1); }

static size_t render(const DAW_PROJECT *p, uint32_t tail_ms, float **out) {
  DAW_RENDER r;
  char err[256];
  *out = NULL;
  if (!daw_render_open(&r, p, tail_ms, err, sizeof err)) {
    printf("    (%s)\n", err);
    return 0;
  }
  const size_t n = (size_t)r.end;
  *out = calloc(n * 2 + 2, sizeof(float));
  const size_t got = *out ? daw_render_next(&r, *out, n) : 0;
  daw_render_close(&r);
  return got;
}

/* track i frozen into dir/name: its frames and tail; 0 failed */
static int freeze(DAW_PROJECT *p, size_t i, const char *name, int64_t *frames,
                  int64_t *tail) {
  char path[256], err[512] = "";
  snprintf(path, sizeof path, "%s/%s", dir, name);
  DAW_FREEZE *f = daw_freeze_open(p, i, path, NULL, err, sizeof err);
  int r = f ? 1 : -1;
  while (r > 0) {
    r = daw_freeze_step(f, 1000, err, sizeof err);
  }
  if (r < 0) {
    printf("    (%s)\n", err);
  }
  *frames = f ? daw_freeze_frames(f) : 0;
  *tail = f ? daw_freeze_tail(f) : 0;
  daw_freeze_close(f);
  return r == 0;
}

/* the file at dir/name as track i's frozen sample */
static int thaw_in(DAW_PROJECT *p, size_t i, const char *name,
                   int64_t frames) {
  char path[256], err[512];
  snprintf(path, sizeof path, "%s/%s", dir, name);
  DAW_SAMPLE *s = daw_clip_sample(p, path, dir, 0, err, sizeof err);
  if (!s) {
    printf("    (%s)\n", err);
    return 0;
  }
  p->tracks[i]->frozen = s;
  p->tracks[i]->frozen_frames = frames;
  return 1;
}

static int64_t song_end(const DAW_PROJECT *p) {
  return daw_tempo_map_frame(&p->tempo, p->length);
}

static void test_same(void) {
  DAW_PROJECT *p = song();
  p->freeze_tail_ms = 1000;
  float *want, *got;
  const size_t n = render(p, 1000, &want);
  int64_t frames, tail;
  const int ok = freeze(p, 0, "lead.wav", &frames, &tail);
  DAW_TEST_ASSERT(ok && frames == song_end(p) + RATE && tail == RATE &&
                      n == (size_t)frames,
                  "frozen: the song and a fixed second of tail (%lld, %lld)",
                  (long long)frames, (long long)tail);
  char err[256];
  DAW_PLAN *before = daw_plan_build(p, NULL, err, sizeof err);
  thaw_in(p, 0, "lead.wav", frames);
  DAW_PLAN *after = daw_plan_build(p, NULL, err, sizeof err);
  const size_t m = render(p, 1000, &got);
  DAW_TEST_ASSERT(m == n && want && got && !memcmp(want, got, n * 2 * 4),
                  "the song frozen: the same bits -- its latency, its fader "
                  "and pan, its send to the return after the file");
  DAW_TEST_ASSERT(before && after &&
                      daw_plan_instances(after) ==
                          daw_plan_instances(before) - 3 &&
                      daw_plan_latency(after) == 0 &&
                      daw_plan_latency(before) == LATE_N,
                  "its three devices out of the plan, their latency too");
  daw_plan_free(before);
  daw_plan_free(after);
  free(want);
  free(got);

  /* muted: the file's what its devices gave all the same */
  p->tracks[0]->frozen = NULL;
  p->tracks[0]->chain.mixer.mute = 1;
  render(p, 1000, &want);
  freeze(p, 0, "muted.wav", &frames, &tail);
  float *f = NULL;
  uint32_t fn, rate, ch;
  char path[256];
  snprintf(path, sizeof path, "%s/muted.wav", dir);
  daw_wav_load(path, &f, &fn, &rate, &ch, err, sizeof err);
  float peak = 0;
  for (uint32_t i = 0; f && i < fn * 2; i++) {
    peak = fabsf(f[i]) > peak ? fabsf(f[i]) : peak;
  }
  thaw_in(p, 0, "muted.wav", frames);
  render(p, 1000, &got);
  DAW_TEST_ASSERT(peak > 0.1f && want && got && !memcmp(want, got, n * 2 * 4),
                  "a muted track frozen: its file heard or not (%g), the song "
                  "the same",
                  peak);
  free(f);
  free(want);
  free(got);
  daw_project_free(p);
}

static void test_tail(void) {
  /* a voice alone: quiet soon after the song */
  DAW_PROJECT *p = daw_project_new(RATE);
  p->length = 4 * BEAT;
  midi(p, "v", 60);
  int64_t frames, tail;
  int ok = freeze(p, 0, "v.wav", &frames, &tail);
  DAW_TEST_ASSERT(ok && tail >= 0 && tail < RATE / 2 &&
                      frames == song_end(p) + tail,
                  "auto: a voice's tail cut where it's quiet (%lld)",
                  (long long)tail);
  /* never quiet: the devices' figure */
  DAW_DEVICE *h = daw_chain_add(&p->tracks[0]->chain, "udsp.clip");
  h->type = &HUM;
  h->params[0] = 2400.0f;
  ok = freeze(p, 0, "hum.wav", &frames, &tail);
  /* the voice's own release on top (144 frames) */
  DAW_TEST_ASSERT(ok && tail >= 2400 && tail <= 2400 + RATE / 100,
                  "auto, never quiet: as long as its devices say (%lld)",
                  (long long)tail);
  /* for good: a minute */
  h->params[0] = 4e9f;
  ok = freeze(p, 0, "forever.wav", &frames, &tail);
  DAW_TEST_ASSERT(ok && tail == (int64_t)DAW_FREEZE_TAIL_MAX * RATE / 1000,
                  "auto, ringing on for good: a minute (%lld)",
                  (long long)tail);
  /* fixed: exactly that */
  p->freeze_tail_ms = 250;
  ok = freeze(p, 0, "fixed.wav", &frames, &tail);
  DAW_TEST_ASSERT(ok && tail == RATE / 4, "fixed: 250 ms (%lld)",
                  (long long)tail);
  daw_project_free(p);
}

static void test_cancel(void) {
  DAW_PROJECT *p = song();
  char path[256], err[256];
  snprintf(path, sizeof path, "%s/cancel.wav", dir);
  DAW_FREEZE *f = daw_freeze_open(p, 0, path, NULL, err, sizeof err);
  const int more = f && daw_freeze_step(f, 1000, err, sizeof err) == 1;
  const double at = f ? daw_freeze_progress(f) : -1;
  struct stat st;
  const int made = stat(path, &st) == 0;
  daw_freeze_close(f);
  DAW_TEST_ASSERT(more && at > 0 && at < 1 && made && stat(path, &st) != 0,
                  "cancelled after a step: its file gone (%g)", at);
  DAW_TEST_ASSERT(!daw_freeze_open(p, 9, path, NULL, err, sizeof err),
                  "no such track: refused (%s)", err);
  daw_project_free(p);
}

static void test_project(void) {
  DAW_PROJECT *p = song_late(0);
  p->freeze_tail_ms = 500;
  int64_t frames, tail;
  freeze(p, 0, "saved.wav", &frames, &tail);
  thaw_in(p, 0, "saved.wav", frames);
  char proj[128], err[512], warn[512] = "";
  snprintf(proj, sizeof proj, "%s/proj", dir);
  const int saved = daw_project_save(p, proj, err, sizeof err);
  DAW_PROJECT *q =
      saved ? daw_project_load(proj, 0, err, sizeof err, warn, sizeof warn)
            : NULL;
  const DAW_TRACK *t = q ? q->tracks[0] : NULL;
  DAW_TEST_ASSERT(t && t->frozen && t->frozen_frames == frames &&
                      strstr(t->frozen->path, "/proj/samples/") &&
                      q->freeze_tail_ms == 500 && !q->tracks[1]->frozen,
                  "saved and loaded: frozen, its file in the project's "
                  "samples/, the tail setting (%s%s)",
                  saved ? "" : err, warn);
  daw_project_free(q);
  daw_project_free(p);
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
  char cmd[128];
  snprintf(cmd, sizeof cmd, "rm -rf %s", dir);
  if (system(cmd) != 0) {
    printf("  (%s left)\n", dir);
  }
  return daw_test_summary();
}
