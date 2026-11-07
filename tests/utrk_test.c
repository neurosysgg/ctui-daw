#include "daw_test.h"

#include <stdlib.h>
#include <string.h>

#include "engine/render.h"
#include "import/utrk.h"
#include "import/utrk/song.h"
#include "io/wav.h"

/* utracker's songs, rendered by the engine and compared with the
 * golden renders tools/utrk_golden.py makes with utracker's independent
 * reference renderer -- the one `tracker_core --export` matches to the
 * bit. Sample for sample, no tolerance. */

static int16_t *read_pcm(const char *path, size_t *n) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    return NULL;
  }
  fseek(f, 0, SEEK_END);
  long bytes = ftell(f);
  fseek(f, 0, SEEK_SET);
  int16_t *pcm = malloc((size_t)bytes);
  *n = fread(pcm, 2, (size_t)bytes / 2, f);
  fclose(f);
  return pcm;
}

/* the whole render as 16-bit, in chunks of `chunk` frames */
static int16_t *render(DAW_PROJECT *p, size_t chunk, size_t *n) {
  DAW_RENDER r;
  char err[256];
  if (!daw_render_open(&r, p, 1000, err, sizeof(err))) {
    printf("  render: %s\n", err);
    return NULL;
  }
  size_t total = (size_t)r.end, done = 0;
  float *buf = malloc(chunk * 2 * sizeof(float));
  int16_t *pcm = malloc(total * 2 * sizeof(int16_t));
  size_t got;
  while ((got = daw_render_next(&r, buf, chunk)) > 0) {
    daw_pcm16(buf, pcm + done * 2, got * 2);
    done += got;
  }
  daw_render_close(&r);
  free(buf);
  *n = done * 2;
  return pcm;
}

static size_t differing(const int16_t *a, const int16_t *b, size_t n,
                        size_t *first) {
  size_t d = 0;
  *first = n;
  for (size_t i = 0; i < n; i++) {
    if (a[i] != b[i]) {
      if (d++ == 0) {
        *first = i;
      }
    }
  }
  return d;
}

static void check_golden(const char *name) {
  char path[256], err[256], warn[512];
  snprintf(path, sizeof(path), "data/utrk/%s.utrk", name);
  DAW_PROJECT *p = daw_utrk_import(path, err, sizeof(err), warn, sizeof(warn));
  DAW_TEST_ASSERT(p && !warn[0], "%s imports without warnings (%s%s)", name,
                  p ? "" : err, warn);
  if (!p) {
    return;
  }
  snprintf(path, sizeof(path), "data/utrk/%s.pcm", name);
  size_t nw = 0, ng = 0, first;
  int16_t *want = read_pcm(path, &nw);
  int16_t *got = render(p, 4096, &ng);
  DAW_TEST_ASSERT(
      want && got && nw == ng,
      "%s: the render is the reference's length (%zu vs %zu samples)", name, ng,
      nw);
  if (want && got && nw == ng) {
    size_t d = differing(got, want, nw, &first);
    DAW_TEST_ASSERT(
        d == 0,
        "%s: every one of %zu samples is the reference's (%zu differ, "
        "first at %zu: %d vs %d)",
        name, nw, d, first, d ? got[first] : 0, d ? want[first] : 0);
  }
  /* the block size isn't observable: every source and effect is per
   * sample, and a block is cut at every note */
  size_t n1 = 0, n37 = 0;
  int16_t *one = render(p, 1, &n1);
  int16_t *odd = render(p, 37, &n37);
  DAW_TEST_ASSERT(one && odd && n1 == ng && n37 == ng &&
                      differing(one, got, ng, &first) == 0 &&
                      differing(odd, got, ng, &first) == 0,
                  "%s: rendered a frame at a time or 37 at a time, the same",
                  name);
  free(one);
  free(odd);
  /* a control: the comparison notices a lane missing */
  p->tracks[1]->chain.mixer.mute = 1;
  size_t nm = 0;
  int16_t *muted = render(p, 4096, &nm);
  size_t d = muted && want ? differing(muted, want, nw, &first) : 0;
  DAW_TEST_ASSERT(d > nw / 100, "%s: without the kick, %zu samples differ",
                  name, d);
  free(muted);
  free(want);
  free(got);
  daw_project_free(p);
}

static void test_import_shape(void) {
  char err[256], warn[512];
  DAW_PROJECT *p = daw_utrk_import("data/utrk/fixture.utrk", err, sizeof(err),
                                   warn, sizeof(warn));
  if (!p) {
    DAW_TEST_ASSERT(0, "fixture.utrk imports (%s)", err);
    return;
  }
  DAW_TEST_ASSERT(p->n_tracks == 3 && p->n_samples == 2,
                  "three lanes, two samples");
  DAW_TEST_ASSERT(p->length == 96 * 40,
                  "a pattern of 96 ticks at 24/beat is 3840 of ours");
  DAW_TEST_ASSERT(daw_tempo_map_frame(&p->tempo, p->length) == 90000,
                  "and ends on utracker's frame (96 * 937.5)");
  DAW_TEST_ASSERT(daw_tempo_map_frame(&p->tempo, 17 * 40) == 15937,
                  "tick 17 fires on frame 15937, utracker's floor");
  const DAW_CLIP *tri = p->tracks[2]->clips[0];
  DAW_TEST_ASSERT(tri->n_notes == 3 && tri->notes[0].start == 0 &&
                      tri->notes[0].length == 24 * 40 &&
                      tri->notes[0].pitch == 57,
                  "the triangle's A-3 lasts until its note-off at tick 24");
  DAW_TEST_ASSERT(tri->notes[2].start == 72 * 40 &&
                      tri->notes[2].length == 24 * 40,
                  "its last note runs to the song's end");
  DAW_TEST_ASSERT(p->tracks[0]->chain.mixer.volume == 0.4f,
                  "lane gain 400 is volume 0.4");
  daw_project_free(p);

  p = daw_utrk_import_text("utracker 1\nbpm 120\nticks_per_beat 7\n"
                           "rows_per_beat 7\nlane 0 wave=sine\n"
                           "pattern 0 rows=7\norder 0\n",
                           "", err, sizeof(err), warn, sizeof(warn));
  DAW_TEST_ASSERT(!p && strstr(err, "isn't a tempo here"),
                  "7 ticks per beat doesn't divide 960: refused (%s)", err);
  daw_project_free(p);
}

static void test_import_effects(void) {
  char err[256], warn[512];
  const char *song = "utracker 1\n"
                     "lane 0 wave=saw gain=500\n"
                     "fx 0 0 svf cutoff=440 res=700 mode=2\n"
                     "fx 0 1 delay time=125 feedback=600\n"
                     "fx 0 2 clip drive=4000\n"
                     "fx 0 3 gain level=1500 pan=-1000\n"
                     "pattern 0 rows=16\n"
                     "  ev 0 0 C-4 100\n"
                     "auto 0 fx:0:cutoff 0:200 96:4000\n"
                     "order 0\n";
  DAW_PROJECT *p =
      daw_utrk_import_text(song, "", err, sizeof(err), warn, sizeof(warn));
  DAW_TEST_ASSERT(p != NULL, "a lane with four effects imports (%s)",
                  p ? "" : err);
  if (!p) {
    return;
  }
  const DAW_CHAIN *c = &p->tracks[0]->chain;
  DAW_TEST_ASSERT(c->n_devices == 5 &&
                      strcmp(c->devices[1]->type->id, "udsp.svf") == 0 &&
                      strcmp(c->devices[2]->type->id, "udsp.delay") == 0 &&
                      strcmp(c->devices[3]->type->id, "udsp.clip") == 0 &&
                      strcmp(c->devices[4]->type->id, "utrk.gain") == 0,
                  "the voice, then svf, delay, clip and gain in slot order");
  /* utracker's own float expressions, which aren't always the nearest
   * float to the decimal (700 * 0.001f isn't 0.7f) */
  DAW_TEST_ASSERT(c->devices[1]->params[0] == 440.0f &&
                      c->devices[1]->params[1] == (float)700 * 0.001f &&
                      c->devices[1]->params[2] == 2.0f,
                  "svf: 440 Hz, resonance 0.7, band");
  DAW_TEST_ASSERT(c->devices[2]->params[0] == 125.0f &&
                      c->devices[2]->params[1] == (float)600 * 0.001f &&
                      c->devices[2]->params[2] == (float)350 * 0.001f,
                  "delay: 125 ms, feedback 0.6, the default mix 0.35");
  DAW_TEST_ASSERT(c->devices[3]->params[0] == 4.0f &&
                      c->devices[4]->params[1] == -1.0f,
                  "clip drive 4, gain hard left");
  DAW_TEST_ASSERT(strstr(warn, "automation") != NULL,
                  "automation is warned about");
  DAW_RENDER r;
  static float buf[48000 * 2];
  int ok = daw_render_open(&r, p, 500, err, sizeof(err));
  size_t n = ok ? daw_render_next(&r, buf, 48000) : 0;
  float right = 0.0f, left = 0.0f;
  for (size_t i = 0; i < n; i++) {
    left += buf[i * 2] < 0 ? -buf[i * 2] : buf[i * 2];
    right += buf[i * 2 + 1] < 0 ? -buf[i * 2 + 1] : buf[i * 2 + 1];
  }
  DAW_TEST_ASSERT(
      ok && n > 0 && left > 1.0f && right < 0.01f * left,
      "it renders, panned hard left by its gain slot (left %g, right %g)",
      (double)left, (double)right);
  if (ok) {
    daw_render_close(&r);
  }
  daw_project_free(p);
}

/* the lifted song.c still round-trips: written and parsed back, the same
 * song (utracker's host test asserts it there) */
static void test_song_round_trip(void) {
  static UTRK_SONG a, b;
  static char text[65536], again[65536];
  char err[128];
  FILE *f = fopen("data/utrk/fixture.utrk", "rb");
  size_t n = f ? fread(text, 1, sizeof(text) - 1, f) : 0;
  if (f) {
    fclose(f);
  }
  text[n] = '\0';
  int ok = utrk_song_parse(&a, text, err, sizeof(err));
  uint32_t w = ok ? utrk_song_write(&a, again, sizeof(again)) : 0;
  ok = ok && w > 0 && utrk_song_parse(&b, again, err, sizeof(err));
  DAW_TEST_ASSERT(ok && memcmp(&a, &b, sizeof(a)) == 0,
                  "fixture.utrk parses, writes and parses back the same");
}

int main(void) {
  test_song_round_trip();
  test_import_shape();
  test_import_effects();
  check_golden("fixture");
  check_golden("fixture-hot");
  return daw_test_summary();
}
