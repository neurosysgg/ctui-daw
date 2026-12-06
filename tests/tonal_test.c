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
  size_t first = 0, last = 0, count = 0;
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
  DAW_PROJECT *p = daw_project_new(RATE);
  const int n = RATE * 8;
  float *x = malloc((size_t)n * sizeof(float));
  for (int i = 0; i < n; i++) {
    const double a = env ? 0.1 + 0.8 * i / n : 0.5;
    x[i] = (float)(a * sin(2.0 * M_PI * 440.0 * i / RATE));
  }
  DAW_SAMPLE *s = daw_sample_add(p, "/x/sine.wav", x, (uint32_t)n, RATE, 1);
  s->total = (uint64_t)n;
  DAW_TRACK *t = daw_track_add(p, "Au", DAW_TRACK_AUDIO, -1);
  *out = daw_clip_add_audio(t, 4 * BEAT, beats * BEAT, s, 0, RATE);
  p->length = 64 * BEAT;
  return p;
}

static void test_needs(void) {
  DAW_CLIP *c;
  DAW_PROJECT *p = sine_project(0, 4, &c);
  const int plain = daw_tonal_needs(c);
  c->warp = 1;
  c->bpm_milli = 120000;
  const int repitch = daw_tonal_needs(c);
  c->tonal = 1;
  const int tonal = daw_tonal_needs(c);
  c->tonal = 0;
  c->transpose = 1;
  const int moved = daw_tonal_needs(c);
  c->muted = 1;
  const int muted = daw_tonal_needs(c);
  DAW_TEST_ASSERT(!plain && !repitch && tonal && moved && !muted,
                  "a render for Tonal warped or transposed only (not muted)");
  daw_project_free(p);
}

/* the clip's render made in place: its frames, NULL none */
static const DAW_SAMPLE *made(DAW_PROJECT *p, const DAW_CLIP *c) {
  char err[256];
  if (!daw_tonal_make_all(p, err, sizeof err)) {
    printf("  (%s)\n", err);
  }
  return c->render;
}

/* a fifth up, unwarped: 659 Hz at its level, the clip's length */
static void test_transpose(void) {
  DAW_CLIP *c;
  DAW_PROJECT *p = sine_project(0, 4, &c);
  c->transpose = 700;
  const DAW_SAMPLE *r = made(p, c);
  const size_t n = r ? r->frame_count : 0;
  const double hz = r ? freq(r->frames, 1, n / 4, 3 * n / 4) : 0;
  const double lv = r ? rms(r->frames, 1, n / 4, 3 * n / 4) : 0;
  const double want = 440.0 * pow(2.0, 7.0 / 12.0);
  DAW_TEST_ASSERT(r && n == RATE * 2 && fabs(hz / want - 1.0) < 0.002 &&
                      fabs(20.0 * log10(lv / (0.5 / sqrt(2.0)))) < 0.5,
                  "a fifth up: %.2f Hz (%.2f), 2 s long (%zu frames)", hz, want,
                  n);
  daw_project_free(p);
}

/* warped at 120 BPM in a song at 90: Re-Pitch would be 330 Hz; Tonal
 * keeps 440, and a Re-Pitch clip an octave up is 660 */
static void test_tempo(void) {
  for (int k = 0; k < 2; k++) {
    DAW_CLIP *c;
    DAW_PROJECT *p = sine_project(0, 4, &c);
    daw_tempo_map_set(&p->tempo, 0, daw_tempo_bpm(90000, RATE), 4);
    c->warp = 1;
    c->bpm_milli = 120000;
    c->tonal = k == 0;
    c->transpose = k == 0 ? 0 : 1200;
    const DAW_SAMPLE *r = made(p, c);
    const size_t n = r ? r->frame_count : 0;
    const double hz = r ? freq(r->frames, 1, n / 4, 3 * n / 4) : 0;
    const double want = k == 0 ? 440.0 : 660.0;
    /* four beats at 90 BPM */
    DAW_TEST_ASSERT(r && n == (size_t)RATE * 4 * 60 / 90 &&
                        fabs(hz / want - 1.0) < 0.002,
                    "%s at 90 BPM: %.2f Hz (%.0f), %zu frames",
                    k == 0 ? "Tonal" : "Re-Pitch an octave up", hz, want, n);
    daw_project_free(p);
  }
}

/* reversed, a semitone up: the envelope falls as the mirror's does, the
 * region plays the render forwards */
static void test_reversed(void) {
  DAW_CLIP *c;
  DAW_PROJECT *p = sine_project(1, 8, &c);
  c->fx |= DAW_CLIP_REVERSE;
  c->transpose = 100;
  const DAW_SAMPLE *r = made(p, c);
  const size_t n = r ? r->frame_count : 0;
  const double head = r ? rms(r->frames, 1, n / 10, 2 * n / 10) : 0;
  const double tail = r ? rms(r->frames, 1, 8 * n / 10, 9 * n / 10) : 1;
  DAW_AUDIO_REGION *g = NULL;
  size_t ng = 0;
  daw_clips_regions(p->tracks[0], &p->tempo, INT64_MAX, &g, &ng);
  DAW_TEST_ASSERT(r && head > 1.05 * tail && ng == 1 && g[0].sample == r &&
                      !(g[0].fx & DAW_CLIP_REVERSE) && g[0].offset == 0,
                  "reversed: its level falls (%.3f to %.3f), the region the "
                  "render's forwards",
                  head, tail);
  free(g);
  daw_project_free(p);
}

/* its source from the file past its head: the same render, bit for bit */
static void test_streamed(void) {
  char path[300], err[256];
  snprintf(path, sizeof path, "%s/sine.wav", dir);
  DAW_CLIP *c;
  DAW_PROJECT *p = sine_project(1, 4, &c);
  c->transpose = -300;
  c->offset = RATE; /* from its second second */
  DAW_SAMPLE *s = (DAW_SAMPLE *)c->sample;
  DAW_WAV_WRITER *w =
      daw_wav_create_channels(path, RATE, 1, DAW_WAV_FLOAT, err, sizeof err);
  const int wrote = w && daw_wav_write(w, s->frames, s->frame_count);
  const int closed = w && daw_wav_close(w);
  const DAW_SAMPLE *r = made(p, c);
  const uint64_t whole =
      r ? daw_fnv(DAW_FNV_BASIS, r->frames, r->frame_count * sizeof(float)) : 0;
  /* a new sample of the file, only its first 1000 frames in memory */
  float *head = malloc(1000 * sizeof(float));
  memcpy(head, s->frames, 1000 * sizeof(float));
  DAW_SAMPLE *st = daw_sample_add(p, path, head, 1000, RATE, 1);
  st->streamed = 1;
  st->total = s->total;
  c->sample = st;
  r = made(p, c);
  const uint64_t streamed =
      r ? daw_fnv(DAW_FNV_BASIS, r->frames, r->frame_count * sizeof(float)) : 1;
  DAW_TEST_ASSERT(wrote && closed && whole == streamed && p->n_renders == 2,
                  "streamed: its source read from the file, the same render");
  daw_project_free(p);
}

typedef struct {
  int asked;
} ASK;

static void ask(void *ctx, const DAW_CLIP *c, uint64_t key,
                DAW_TONAL_SPEC *sp) {
  (void)c;
  (void)key;
  (void)sp;
  ((ASK *)ctx)->asked++;
}

/* the cache: a clip moved keeps its render, a new transpose asks for
 * another once for two clips, the old one freed only after the songs
 * that played it */
static void test_cache(void) {
  DAW_CLIP *c;
  DAW_PROJECT *p = sine_project(0, 4, &c);
  c->transpose = 500;
  const DAW_SAMPLE *r = made(p, c);
  ASK a = {0};
  c->start += 8 * BEAT;
  size_t missing = daw_tonal_sync(p, 3, 0, 1, ask, &a);
  const int kept = missing == 0 && a.asked == 0 && c->render == r && r;
  DAW_CLIP *d =
      daw_clip_add_audio(p->tracks[0], 32 * BEAT, 4 * BEAT, c->sample, 0, RATE);
  d->transpose = c->transpose = 600;
  missing = daw_tonal_sync(p, 4, 2, 1, ask, &a);
  const int once = missing == 2 && a.asked == 1 && !c->render &&
                   p->n_renders == 1; /* played by song 3, 2 retired */
  const int held = daw_tonal_sync(p, 5, 3, 0, NULL, NULL) == 2 &&
                   p->n_renders == 1; /* not while freeing's off */
  missing = daw_tonal_sync(p, 5, 3, 1, NULL, NULL);
  DAW_TEST_ASSERT(kept && once && held && missing == 2 && p->n_renders == 0,
                  "the cache: moved, the same render; transposed, one asked "
                  "for two clips; the old one freed once song 3 is");
  daw_project_free(p);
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
