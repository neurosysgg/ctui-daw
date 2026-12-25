#define _POSIX_C_SOURCE 200809L
#include "daw_test.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "engine/clips.h"
#include "engine/hash.h"
#include "engine/tempo.h"
#include "engine/tonal.h"
#include "io/tonal_src.h"
#include "io/wav.h"

#define RATE 48000
#define BEAT DAW_PPQN /* half a second at 120 BPM */

static char dir[] = "/tmp/daw-tonal-XXXXXX";

/* the frequency of x's frames [from, to) by its rising zero crossings */
static double freq(const float *x, uint32_t ch, size_t from, size_t to) {
  size_t first = 0;
  size_t last = 0;
  size_t count = 0;

  for (size_t i = from + 1; i < to; i++) {
    if (x[(i - 1) * ch] < 0.0f && x[i * ch] >= 0.0f) {
      first = count ? first : i;
      last = i;
      count++;
    }
  }

  return count > 1 ? (double)(count - 1) * RATE / (double)(last - first) : 0;
}

static double rms(const float *x, uint32_t ch, size_t from, size_t to) {
  double s = 0.0;
  for (size_t i = from; i < to; i++) {
    s += (double)x[i * ch] * x[i * ch];
  }

  return sqrt(s / (double)(to - from));
}

/* a project at 120 BPM with an audio track, its sample 8 s of a 440 Hz
 * sine at 0.5 (rising from 0.1 to 0.9 with env), a clip of `beats` at
 * beat 4 playing it from its start */
static DAW_PROJECT *sine_project(int env, int64_t beats, DAW_CLIP **out) {
  DAW_PROJECT *project = daw_project_new(RATE);
  const int count = RATE * 8;
  float *x = malloc((size_t)count * sizeof(float));

  for (int i = 0; i < count; i++) {
    const double a = env ? 0.1 + 0.8 * i / count : 0.5;
    x[i] = (float)(a * sin(2.0 * M_PI * 440.0 * i / RATE));
  }

  DAW_SAMPLE *sample =
      daw_sample_add(project, "/x/sine.wav", x, (uint32_t)count, RATE, 1);
  sample->total = (uint64_t)count;
  DAW_TRACK *au_track = daw_track_add(project, "Au", DAW_TRACK_AUDIO, -1);

  *out = daw_clip_add_audio(au_track, 4 * BEAT, beats * BEAT, sample, 0, RATE);
  project->length = 64 * BEAT;
  return project;
}

static void test_needs(void) {
  DAW_CLIP *clip;
  DAW_PROJECT *project = sine_project(0, 4, &clip);
  const int plain = daw_tonal_needs(clip);

  clip->warp = 1;
  clip->bpm_milli = 120000;
  const int repitch = daw_tonal_needs(clip);
  clip->tonal = 1;
  const int tonal = daw_tonal_needs(clip);

  clip->tonal = 0;
  clip->transpose = 1;
  const int moved = daw_tonal_needs(clip);
  clip->muted = 1;
  const int muted = daw_tonal_needs(clip);

  DAW_TEST_ASSERT(!plain && !repitch && tonal && moved && !muted,
                  "a render for Tonal warped or transposed only (not muted)");
  daw_project_free(project);
}

/* the clip's render made in place: its frames, NULL none */
static const DAW_SAMPLE *made(DAW_PROJECT *project, const DAW_CLIP *clip) {
  char err[256];
  if (!daw_tonal_make_all(project, err, sizeof err)) {
    printf("  (%s)\n", err);
  }

  return clip->render;
}

/* a fifth up, unwarped: 659 Hz at its level, the clip's length */
static void test_transpose(void) {
  DAW_CLIP *clip;
  DAW_PROJECT *project = sine_project(0, 4, &clip);
  clip->transpose = 700;
  const DAW_SAMPLE *sample = made(project, clip);
  const size_t frame_count = sample ? sample->frame_count : 0;
  const double hz =
      sample ? freq(sample->frames, 1, frame_count / 4, 3 * frame_count / 4)
             : 0;
  const double level =
      sample ? rms(sample->frames, 1, frame_count / 4, 3 * frame_count / 4) : 0;
  const double want = 440.0 * pow(2.0, 7.0 / 12.0);

  DAW_TEST_ASSERT(sample && frame_count == RATE * 2 &&
                      fabs(hz / want - 1.0) < 0.002 &&
                      fabs(20.0 * log10(level / (0.5 / sqrt(2.0)))) < 0.5,
                  "a fifth up: %.2f Hz (%.2f), 2 s long (%zu frames)", hz, want,
                  frame_count);
  daw_project_free(project);
}

/* warped at 120 BPM in a song at 90: Re-Pitch would be 330 Hz; Tonal
 * keeps 440, and a Re-Pitch clip an octave up is 660 */
static void test_tempo(void) {
  for (int k = 0; k < 2; k++) {
    DAW_CLIP *clip;
    DAW_PROJECT *project = sine_project(0, 4, &clip);

    daw_tempo_map_set(&project->tempo, 0, daw_tempo_bpm(90000, RATE), 4);
    clip->warp = 1;
    clip->bpm_milli = 120000;
    clip->tonal = k == 0;
    clip->transpose = k == 0 ? 0 : 1200;
    const DAW_SAMPLE *sample = made(project, clip);
    const size_t frame_count = sample ? sample->frame_count : 0;
    const double hz =
        sample ? freq(sample->frames, 1, frame_count / 4, 3 * frame_count / 4)
               : 0;
    const double want = k == 0 ? 440.0 : 660.0;

    /* four beats at 90 BPM */
    DAW_TEST_ASSERT(sample && frame_count == (size_t)RATE * 4 * 60 / 90 &&
                        fabs(hz / want - 1.0) < 0.002,
                    "%s at 90 BPM: %.2f Hz (%.0f), %zu frames",
                    k == 0 ? "Tonal" : "Re-Pitch an octave up", hz, want,
                    frame_count);
    daw_project_free(project);
  }
}

/* reversed, a semitone up: the envelope falls as the mirror's does, the
 * region plays the render forwards */
static void test_reversed(void) {
  DAW_CLIP *clip;
  DAW_PROJECT *project = sine_project(1, 8, &clip);

  clip->fx |= DAW_CLIP_REVERSE;
  clip->transpose = 100;
  const DAW_SAMPLE *sample = made(project, clip);
  const size_t frame_count = sample ? sample->frame_count : 0;
  const double head =
      sample ? rms(sample->frames, 1, frame_count / 10, 2 * frame_count / 10)
             : 0;
  const double tail = sample ? rms(sample->frames, 1, 8 * frame_count / 10,
                                   9 * frame_count / 10)
                             : 1;
  DAW_AUDIO_REGION *region = NULL;
  size_t ng = 0;

  daw_clips_regions(project->tracks[0], &project->tempo, INT64_MAX, &region,
                    &ng);
  DAW_TEST_ASSERT(
      sample && head > 1.05 * tail && ng == 1 && region[0].sample == sample &&
          !(region[0].fx & DAW_CLIP_REVERSE) && region[0].offset == 0,
      "reversed: its level falls (%.3f to %.3f), the region the "
      "render's forwards",
      head, tail);
  free(region);
  daw_project_free(project);
}

/* its source from the file past its head: the same render, bit for bit */
static void test_streamed(void) {
  char path[300];
  char err[256];
  snprintf(path, sizeof path, "%s/sine.wav", dir);
  DAW_CLIP *clip;
  DAW_PROJECT *project = sine_project(1, 4, &clip);

  clip->transpose = -300;
  clip->offset = RATE; /* from its second second */
  DAW_SAMPLE *sample = (DAW_SAMPLE *)clip->sample;
  DAW_WAV_WRITER *writer =
      daw_wav_create_channels(path, RATE, 1, DAW_WAV_FLOAT, err, sizeof err);
  const int wrote =
      writer && daw_wav_write(writer, sample->frames, sample->frame_count);
  const int closed = writer && daw_wav_close(writer);
  const DAW_SAMPLE *other_sample = made(project, clip);
  const uint64_t whole =
      other_sample ? daw_fnv(DAW_FNV_BASIS, other_sample->frames,
                             other_sample->frame_count * sizeof(float))
                   : 0;
  /* a new sample of the file, only its first 1000 frames in memory */
  float *head = malloc(1000 * sizeof(float));
  memcpy(head, sample->frames, 1000 * sizeof(float));
  DAW_SAMPLE *st = daw_sample_add(project, path, head, 1000, RATE, 1);

  st->streamed = 1;
  st->total = sample->total;
  clip->sample = st;
  other_sample = made(project, clip);
  const uint64_t streamed =
      other_sample ? daw_fnv(DAW_FNV_BASIS, other_sample->frames,
                             other_sample->frame_count * sizeof(float))
                   : 1;

  DAW_TEST_ASSERT(wrote && closed && whole == streamed &&
                      project->n_renders == 2,
                  "streamed: its source read from the file, the same render");
  daw_project_free(project);
}

typedef struct {
  int asked;
} ASK;

static void ask(void *ctx, const DAW_CLIP *clip, uint64_t key,
                DAW_TONAL_SPEC *spec) {
  (void)clip;
  (void)key;
  (void)spec;
  ((ASK *)ctx)->asked++;
}

/* the cache: a clip moved keeps its render, a new transpose asks for
 * another once for two clips, the old one freed only after the songs
 * that played it */
static void test_cache(void) {
  DAW_CLIP *clip;
  DAW_PROJECT *project = sine_project(0, 4, &clip);
  clip->transpose = 500;
  const DAW_SAMPLE *sample = made(project, clip);
  ASK the_ask = {0};
  clip->start += 8 * BEAT;
  size_t missing = daw_tonal_sync(project, 3, 0, 1, ask, &the_ask);
  const int kept =
      missing == 0 && the_ask.asked == 0 && clip->render == sample && sample;
  DAW_CLIP *other_clip = daw_clip_add_audio(project->tracks[0], 32 * BEAT,
                                            4 * BEAT, clip->sample, 0, RATE);

  other_clip->transpose = clip->transpose = 600;
  missing = daw_tonal_sync(project, 4, 2, 1, ask, &the_ask);
  const int once = missing == 2 && the_ask.asked == 1 && !clip->render &&
                   project->n_renders == 1; /* played by song 3, 2 retired */
  const int held = daw_tonal_sync(project, 5, 3, 0, NULL, NULL) == 2 &&
                   project->n_renders == 1; /* not while freeing's off */

  missing = daw_tonal_sync(project, 5, 3, 1, NULL, NULL);
  DAW_TEST_ASSERT(kept && once && held && missing == 2 &&
                      project->n_renders == 0,
                  "the cache: moved, the same render; transposed, one asked "
                  "for two clips; the old one freed once song 3 is");
  daw_project_free(project);
}

int main(void) {
  if (!mkdtemp(dir)) {
    return 1;
  }

  printf("tonal_test\n");
  test_needs();
  test_transpose();
  test_tempo();
  test_reversed();
  test_streamed();
  test_cache();
  char path[300];

  snprintf(path, sizeof path, "%s/sine.wav", dir);
  unlink(path);
  rmdir(dir);

  return daw_test_summary();
}
