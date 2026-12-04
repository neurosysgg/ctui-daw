#define _DEFAULT_SOURCE /* mkdtemp */

/* d5d: export -- the files read back against the render: float to the
 * bit, 24 bits within a step, the stems summing to the mix, a peak and a
 * loudness normalized to, another rate, a range, dither the same twice,
 * FLAC, an unfinished export's files gone */

#include <math.h>
#include <sndfile.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "analysis/r128.h"
#include "daw_test.h"
#include "engine/render.h"
#include "io/export.h"
#include "io/wav.h"
#include "os/os.h"

#define BEAT DAW_PPQN

static char dir[64];

static DAW_PROJECT *song(void) {
  DAW_PROJECT *p = daw_project_new(48000);
  p->length = 4 * BEAT;
  const uint8_t pitch[3] = {57, 64, 69};
  for (int i = 0; i < 3; i++) {
    DAW_TRACK *t =
        daw_track_add(p, i == 1 ? "Two/Three" : "Lead", DAW_TRACK_MIDI, -1);
    DAW_DEVICE *d = daw_chain_add(&t->chain, "utrk.voice");
    daw_device_set(d, "wave", (float)i);
    DAW_CLIP *c = daw_clip_add(t, 0, p->length);
    daw_clip_note(c, (int64_t)i * BEAT, 2 * BEAT, pitch[i], 0.8f);
    t->chain.mixer.volume = 0.5f;
  }
  return p;
}

/* a whole export, step by step: 0 failed */
static int run(const DAW_PROJECT *p, const DAW_EXPORT_SET *set,
               DAW_EXPORT **out) {
  char err[512] = "";
  DAW_EXPORT *x = daw_export_open(p, set, NULL, err, sizeof err);
  int r = x ? 1 : -1;
  while (r > 0) {
    r = daw_export_step(x, 1000, err, sizeof err);
  }
  if (r < 0) {
    printf("    (%s)\n", err);
  }
  if (out) {
    *out = x;
  } else {
    daw_export_close(x);
  }
  return r == 0;
}

static float *load(const char *path, uint32_t *n, uint32_t *rate) {
  float *f = NULL;
  uint32_t ch;
  char err[256];
  if (!daw_wav_load(path, &f, n, rate, &ch, err, sizeof err) || ch != 2) {
    printf("    (%s)\n", err);
    free(f);
    return NULL;
  }
  return f;
}

/* the song as the render gives it (no tail), and its length */
static float mix[48000 * 4 * 2];
static size_t mix_n;

static void path(char *out, size_t cap, const char *name) {
  snprintf(out, cap, "%s/%s", dir, name);
}

static void test_formats(DAW_PROJECT *p) {
  DAW_EXPORT_SET set;
  char f[256];
  path(f, sizeof f, "float.wav");
  daw_export_defaults(&set, f);
  set.tail_ms = 0;
  set.bits = 32;
  uint32_t n = 0, rate = 0;
  float *a = run(p, &set, NULL) ? load(f, &n, &rate) : NULL;
  DAW_TEST_ASSERT(a && n == mix_n && rate == 48000 &&
                      !memcmp(a, mix, n * 2 * sizeof(float)),
                  "32-bit float: the render, bit for bit (%u frames)", n);
  free(a);
  path(f, sizeof f, "pcm24.wav");
  snprintf(set.path, sizeof set.path, "%s", f);
  set.bits = 24;
  a = run(p, &set, NULL) ? load(f, &n, &rate) : NULL;
  int near = a != NULL;
  for (size_t i = 0; a && i < (size_t)n * 2; i++) {
    near &= fabsf(a[i] - mix[i]) <= 2.0f / 8388608.0f;
  }
  DAW_TEST_ASSERT(near && n == mix_n,
                  "24 bits dithered: within two steps of it");
  free(a);
  /* dither: the same bits twice, not those without */
  char g[256], h[256];
  path(g, sizeof g, "d1.wav");
  path(h, sizeof h, "d2.wav");
  set.bits = 16;
  snprintf(set.path, sizeof set.path, "%s", g);
  run(p, &set, NULL);
  snprintf(set.path, sizeof set.path, "%s", h);
  run(p, &set, NULL);
  uint32_t n1, n2;
  float *b1 = load(g, &n1, &rate), *b2 = load(h, &n2, &rate);
  set.dither = 0;
  path(h, sizeof h, "d0.wav");
  snprintf(set.path, sizeof set.path, "%s", h);
  run(p, &set, NULL);
  float *b0 = load(h, &n2, &rate);
  DAW_TEST_ASSERT(b1 && b2 && b0 && n1 == mix_n &&
                      !memcmp(b1, b2, n1 * 2 * sizeof(float)) &&
                      memcmp(b1, b0, n1 * 2 * sizeof(float)),
                  "16 bits: dithered the same twice, unlike without");
  free(b0);
  free(b1);
  free(b2);
  /* FLAC: 16 bits read back as the WAV's; float refused */
  path(f, sizeof f, "song.flac");
  snprintf(set.path, sizeof set.path, "%s", f);
  set.file = DAW_EXPORT_FLAC;
  a = run(p, &set, NULL) ? load(f, &n, &rate) : NULL;
  b0 = load(h, &n2, &rate);
  DAW_TEST_ASSERT(a && b0 && n == n2 && !memcmp(a, b0, n * 2 * sizeof(float)),
                  "FLAC at 16 bits: the WAV's samples");
  free(a);
  free(b0);
  set.bits = 32;
  char err[256];
  DAW_TEST_ASSERT(!daw_export_open(p, &set, NULL, err, sizeof err) &&
                      strstr(err, "FLAC has no float"),
                  "FLAC in float refused");
}

static void test_stems(DAW_PROJECT *p) {
  DAW_EXPORT_SET set;
  char f[256];
  path(f, sizeof f, "mix.wav");
  daw_export_defaults(&set, f);
  set.tail_ms = 0;
  set.bits = 32;
  set.stems = 1;
  DAW_EXPORT *x;
  const int ok = run(p, &set, &x);
  const size_t files = x ? daw_export_count(x) : 0;
  char two[512] = "";
  if (files == 4) {
    snprintf(two, sizeof two, "%s", daw_export_file(x, 2));
  }
  daw_export_close(x);
  char want[256];
  path(want, sizeof want, "mix 02 Two-Three.wav");
  DAW_TEST_ASSERT(ok && files == 4 && !strcmp(two, want),
                  "the master and three stems, named by number and name "
                  "(%s)",
                  two);
  uint32_t n, rate;
  float *m = load(f, &n, &rate), *s[3];
  for (int i = 0; i < 3; i++) {
    char sp[300];
    snprintf(sp, sizeof sp, "%s/mix %02d %s.wav", dir, i + 1,
             i == 1 ? "Two-Three" : "Lead");
    uint32_t sn;
    s[i] = load(sp, &sn, &rate);
  }
  int sums = m && s[0] && s[1] && s[2];
  for (size_t k = 0; sums && k < (size_t)n * 2; k++) {
    sums &= m[k] == (s[0][k] + s[1][k]) + s[2][k];
  }
  DAW_TEST_ASSERT(sums, "the stems sum to the master, bit for bit");
  free(m);
  for (int i = 0; i < 3; i++) {
    free(s[i]);
  }
}

/* file's tag k ("" none) */
static void tag_of(const char *file, int k, char *out, size_t cap) {
  SF_INFO info = {0};
  SNDFILE *f = sf_open(file, SFM_READ, &info);
  const char *v = f ? sf_get_string(f, k) : NULL;
  snprintf(out, cap, "%s", v ? v : "");
  if (f) {
    sf_close(f);
  }
}

/* the song's info as the files' tags (WAV's LIST/INFO, FLAC's comments),
 * a stem's title its track's name; the samples as without them */
static void test_tags(DAW_PROJECT *p) {
  daw_project_set_info(p, DAW_INFO_TITLE, "Nacht Bus");
  daw_project_set_info(p, DAW_INFO_ARTIST, "Ünïcödé");
  daw_project_set_info(p, DAW_INFO_ALBUM, "LP");
  daw_project_set_info(p, DAW_INFO_GENRE, "UK garage");
  daw_project_set_info(p, DAW_INFO_YEAR, "2026");
  daw_project_set_info(p, DAW_INFO_TRACK, "3");
  daw_project_set_info(p, DAW_INFO_COMMENT, "first line");
  daw_project_set_info(p, DAW_INFO_COPYRIGHT, "(c) me");
  daw_project_set_info(p, DAW_INFO_URL, "https://example.org");
  static const struct {
    int k;
    const char *want;
  } TAGS[] = {{SF_STR_TITLE, "Nacht Bus"},    {SF_STR_ARTIST, "Ünïcödé"},
              {SF_STR_ALBUM, "LP"},           {SF_STR_GENRE, "UK garage"},
              {SF_STR_DATE, "2026"},          {SF_STR_TRACKNUMBER, "3"},
              {SF_STR_COMMENT, "first line"}, {SF_STR_COPYRIGHT, "(c) me"}};
  for (int flac = 0; flac < 2; flac++) {
    DAW_EXPORT_SET set;
    char f[256], v[256];
    path(f, sizeof f, flac ? "tagged.flac" : "tagged.wav");
    daw_export_defaults(&set, f);
    set.tail_ms = 0;
    set.bits = flac ? 16 : 32;
    set.file = flac ? DAW_EXPORT_FLAC : DAW_EXPORT_WAV;
    set.stems = 1;
    int ok = run(p, &set, NULL), all = ok;
    for (size_t i = 0; ok && i < sizeof TAGS / sizeof *TAGS; i++) {
      tag_of(f, TAGS[i].k, v, sizeof v);
      if (strcmp(v, TAGS[i].want)) {
        printf("    (%d: \"%s\")\n", TAGS[i].k, v);
        all = 0;
      }
    }
    tag_of(f, SF_STR_SOFTWARE, v, sizeof v);
    DAW_TEST_ASSERT(all && !strncmp(v, "ctui-daw ", 9),
                    "%s: every field a tag, ctui-daw the software",
                    flac ? "FLAC" : "WAV");
    char stem[300];
    snprintf(stem, sizeof stem, "%s/tagged 02 Two-Three.%s", dir,
             flac ? "flac" : "wav");
    char t[256], a[256];
    tag_of(stem, SF_STR_TITLE, t, sizeof t);
    tag_of(stem, SF_STR_ARTIST, a, sizeof a);
    DAW_TEST_ASSERT(!strcmp(t, "Two/Three") && !strcmp(a, "Ünïcödé"),
                    "%s: a stem's title its track's name (%s), the rest the "
                    "song's",
                    flac ? "FLAC" : "WAV", t);
    if (!flac) {
      uint32_t n, rate;
      float *a2 = load(f, &n, &rate);
      DAW_TEST_ASSERT(a2 && n == mix_n &&
                          !memcmp(a2, mix, n * 2 * sizeof(float)),
                      "the samples as without tags");
      free(a2);
    }
  }
  for (int i = 0; i < DAW_INFO_FIELDS; i++) {
    daw_project_set_info(p, (DAW_INFO)i, NULL);
  }
}

static void test_normalize(DAW_PROJECT *p) {
  DAW_EXPORT_SET set;
  char f[256];
  path(f, sizeof f, "peak.wav");
  daw_export_defaults(&set, f);
  set.bits = 32;
  set.norm = DAW_NORM_PEAK;
  set.target = -1.0f;
  uint32_t n, rate;
  float *a = run(p, &set, NULL) ? load(f, &n, &rate) : NULL;
  float peak = 0.0f;
  for (size_t i = 0; a && i < (size_t)n * 2; i++) {
    peak = fabsf(a[i]) > peak ? fabsf(a[i]) : peak;
  }
  DAW_TEST_ASSERT(fabsf(20.0f * log10f(peak) + 1.0f) < 1e-4f,
                  "peak at -1 dBFS (%.5f)", 20.0f * log10f(peak));
  free(a);
  path(f, sizeof f, "lufs.wav");
  snprintf(set.path, sizeof set.path, "%s", f);
  set.norm = DAW_NORM_LUFS;
  set.target = -20.0f;
  a = run(p, &set, NULL) ? load(f, &n, &rate) : NULL;
  static UDSP_R128 m;
  udsp_r128_init(&m, 48000, 2);
  if (a) {
    udsp_r128_add(&m, a, n);
  }
  const double lufs = udsp_r128_integrated(&m.hist);
  DAW_TEST_ASSERT(a && fabs(lufs + 20.0) < 0.05,
                  "integrated loudness at -20 LUFS (%.3f)", lufs);
  free(a);
  /* asked past 0 dBFS: held under it */
  set.target = 0.0f;
  DAW_EXPORT *x;
  run(p, &set, &x);
  int capped = 0;
  const float g = x ? daw_export_gain(x, 0, &capped) : 0.0f;
  daw_export_close(x);
  a = load(f, &n, &rate);
  peak = 0.0f;
  for (size_t i = 0; a && i < (size_t)n * 2; i++) {
    peak = fabsf(a[i]) > peak ? fabsf(a[i]) : peak;
  }
  DAW_TEST_ASSERT(capped && peak <= 1.0f && peak > 0.9999f,
                  "0 LUFS asked: held at 0 dBFS (%+.2f dB)", g);
  free(a);
}

static void test_rate_and_range(DAW_PROJECT *p) {
  DAW_EXPORT_SET set;
  char f[256];
  path(f, sizeof f, "r44.wav");
  daw_export_defaults(&set, f);
  set.tail_ms = 0;
  set.bits = 32;
  set.rate = 44100;
  uint32_t n = 0, rate = 0;
  float *a = run(p, &set, NULL) ? load(f, &n, &rate) : NULL;
  const uint32_t want = (uint32_t)((mix_n * 441 + 479) / 480);
  /* the level kept: its RMS within 1 % (not its peak: a naive saw's
   * edges overshoot once band-limited, Gibbs's) */
  double ea = 0.0, em = 0.0;
  for (size_t i = 0; a && i < (size_t)n * 2; i++) {
    ea += (double)a[i] * a[i];
  }
  for (size_t i = 0; i < mix_n * 2; i++) {
    em += (double)mix[i] * mix[i];
  }
  const double ratio = a ? sqrt((ea / n) / (em / mix_n)) : 0.0;
  DAW_TEST_ASSERT(a && rate == 44100 && n == want && fabs(ratio - 1) < 0.01,
                  "44.1 kHz: %u frames (%u), its RMS %.4f of the mix's", n,
                  want, ratio);
  free(a);
  /* beats 1 to 3: the mix's frames there, the delay before it in */
  path(f, sizeof f, "range.wav");
  snprintf(set.path, sizeof set.path, "%s", f);
  set.rate = 0;
  set.from = BEAT;
  set.to = 3 * BEAT;
  a = run(p, &set, NULL) ? load(f, &n, &rate) : NULL;
  const int64_t s0 = daw_tempo_map_frame(&p->tempo, BEAT);
  const int64_t s1 = daw_tempo_map_frame(&p->tempo, 3 * BEAT);
  DAW_TEST_ASSERT(a && n == s1 - s0 &&
                      !memcmp(a, mix + s0 * 2, n * 2 * sizeof(float)),
                  "beats 1-3: the mix's frames, bit for bit");
  free(a);
}

static void test_unfinished(DAW_PROJECT *p) {
  DAW_EXPORT_SET set;
  char f[256];
  path(f, sizeof f, "half.wav");
  daw_export_defaults(&set, f);
  char err[256];
  DAW_EXPORT *x = daw_export_open(p, &set, NULL, err, sizeof err);
  daw_export_step(x, 1000, err, sizeof err);
  struct stat st;
  daw_export_close(x);
  DAW_TEST_ASSERT(stat(f, &st) != 0, "stopped half way: no file");

  /* over last week's mix: stopped, it stands; finished, it's replaced */
  FILE *old = fopen(f, "wb");
  if (old) {
    fputs("last week", old);
    fclose(old);
  }
  char found[4400] = "";
  DAW_TEST_ASSERT(daw_export_taken(p, &set, found, sizeof found) == 1 &&
                      !strcmp(found, f),
                  "the file that's there found for the question");
  x = daw_export_open(p, &set, NULL, err, sizeof err);
  daw_export_step(x, 1000, err, sizeof err);
  daw_export_close(x);
  DAW_TEST_ASSERT(!stat(f, &st) && st.st_size == 9,
                  "stopped half way over a file: the file as it was");
  DAW_EXPORT *y;
  run(p, &set, &y);
  daw_export_close(y);
  DAW_TEST_ASSERT(!stat(f, &st) && st.st_size > 9, "finished: replaced");
  unlink(f);
  /* what's left beside it */
  DAW_OS_DIR *d = daw_os_opendir(dir);
  int parts = 0;
  for (const DAW_OS_DIRENT *e; d && (e = daw_os_readdir(d));) {
    parts += strstr(e->d_name, ".part") != NULL;
  }
  if (d) {
    daw_os_closedir(d);
  }
  DAW_TEST_ASSERT(!parts, "no part file left");
}

int main(void) {
  snprintf(dir, sizeof dir, "/tmp/daw-export-XXXXXX");
  if (!mkdtemp(dir)) {
    return 1;
  }
  DAW_PROJECT *p = song();
  DAW_RENDER r;
  char err[256];
  if (!daw_render_open(&r, p, 0, err, sizeof err)) {
    return 1;
  }
  mix_n = daw_render_next(&r, mix, sizeof mix / sizeof *mix / 2);
  daw_render_close(&r);
  test_formats(p);
  test_stems(p);
  test_tags(p);
  test_normalize(p);
  test_rate_and_range(p);
  test_unfinished(p);
  daw_project_free(p);
  if (daw_test_rm_rf(dir) != 0) {
    printf("    (%s left)\n", dir);
  }
  return daw_test_summary();
}
