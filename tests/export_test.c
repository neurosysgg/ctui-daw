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
  DAW_PROJECT *project = daw_project_new(48000);
  project->length = 4 * BEAT;
  const uint8_t pitch[3] = {57, 64, 69};

  for (int i = 0; i < 3; i++) {
    DAW_TRACK *lead_track = daw_track_add(
        project, i == 1 ? "Two/Three" : "Lead", DAW_TRACK_MIDI, -1);
    DAW_DEVICE *voice = daw_chain_add(&lead_track->chain, "utrk.voice");
    daw_device_set(voice, "wave", (float)i);
    DAW_CLIP *clip = daw_clip_add(lead_track, 0, project->length);

    daw_clip_note(clip, (int64_t)i * BEAT, 2 * BEAT, pitch[i], 0.8f);
    lead_track->chain.mixer.volume = 0.5f;
  }

  return project;
}

/* a whole export, step by step: 0 failed */
static int run(const DAW_PROJECT *project, const DAW_EXPORT_SET *set,
               DAW_EXPORT **out) {
  char err[512] = "";
  DAW_EXPORT *export = daw_export_open(project, set, NULL, err, sizeof err);
  int rc = export ? 1 : -1;

  while (rc > 0) {
    rc = daw_export_step(export, 1000, err, sizeof err);
  }

  if (rc < 0) {
    printf("    (%s)\n", err);
  }

  if (out) {
    *out = export;
  }

  else {
    daw_export_close(export);
  }

  return rc == 0;
}

static float *load(const char *path, uint32_t *count, uint32_t *rate) {
  float *frame = NULL;
  uint32_t ch;
  char err[256];

  if (!daw_wav_load(path, &frame, count, rate, &ch, err, sizeof err) ||
      ch != 2) {
    printf("    (%s)\n", err);
    free(frame);
    return NULL;
  }

  return frame;
}

/* the song as the render gives it (no tail), and its length */
static float mix[48000 * 4 * 2];
static size_t mix_n;

static void path(char *out, size_t cap, const char *name) {
  snprintf(out, cap, "%s/%s", dir, name);
}

static void test_formats(DAW_PROJECT *project) {
  DAW_EXPORT_SET set;
  char path_a[256];

  path(path_a, sizeof path_a, "float.wav");
  daw_export_defaults(&set, path_a);
  set.tail_ms = 0;
  set.bits = 32;
  uint32_t count = 0;
  uint32_t rate = 0;
  float *a = run(project, &set, NULL) ? load(path_a, &count, &rate) : NULL;

  DAW_TEST_ASSERT(a && count == mix_n && rate == 48000 &&
                      !memcmp(a, mix, count * 2 * sizeof(float)),
                  "32-bit float: the render, bit for bit (%u frames)", count);
  free(a);
  path(path_a, sizeof path_a, "pcm24.wav");
  snprintf(set.path, sizeof set.path, "%s", path_a);
  set.bits = 24;
  a = run(project, &set, NULL) ? load(path_a, &count, &rate) : NULL;
  int near = a != NULL;

  for (size_t i = 0; a && i < (size_t)count * 2; i++) {
    near &= fabsf(a[i] - mix[i]) <= 2.0f / 8388608.0f;
  }

  DAW_TEST_ASSERT(near && count == mix_n,
                  "24 bits dithered: within two steps of it");
  free(a);
  /* dither: the same bits twice, not those without */
  char path_b[256];
  char h[256];

  path(path_b, sizeof path_b, "d1.wav");
  path(h, sizeof h, "d2.wav");
  set.bits = 16;
  snprintf(set.path, sizeof set.path, "%s", path_b);
  run(project, &set, NULL);
  snprintf(set.path, sizeof set.path, "%s", h);
  run(project, &set, NULL);
  uint32_t n1;
  uint32_t n2;
  float *b1 = load(path_b, &n1, &rate);
  float *b2 = load(h, &n2, &rate);

  set.dither = 0;
  path(h, sizeof h, "d0.wav");
  snprintf(set.path, sizeof set.path, "%s", h);
  run(project, &set, NULL);
  float *b0 = load(h, &n2, &rate);

  DAW_TEST_ASSERT(b1 && b2 && b0 && n1 == mix_n &&
                      !memcmp(b1, b2, n1 * 2 * sizeof(float)) &&
                      memcmp(b1, b0, n1 * 2 * sizeof(float)),
                  "16 bits: dithered the same twice, unlike without");
  free(b0);
  free(b1);
  free(b2);
  /* FLAC: 16 bits read back as the WAV's; float refused */
  path(path_a, sizeof path_a, "song.flac");
  snprintf(set.path, sizeof set.path, "%s", path_a);
  set.file = DAW_EXPORT_FLAC;
  a = run(project, &set, NULL) ? load(path_a, &count, &rate) : NULL;
  b0 = load(h, &n2, &rate);
  DAW_TEST_ASSERT(a && b0 && count == n2 &&
                      !memcmp(a, b0, count * 2 * sizeof(float)),
                  "FLAC at 16 bits: the WAV's samples");
  free(a);
  free(b0);
  set.bits = 32;
  char err[256];

  DAW_TEST_ASSERT(!daw_export_open(project, &set, NULL, err, sizeof err) &&
                      strstr(err, "FLAC has no float"),
                  "FLAC in float refused");
}

static void test_stems(DAW_PROJECT *project) {
  DAW_EXPORT_SET set;
  char path_a[256];

  path(path_a, sizeof path_a, "mix.wav");
  daw_export_defaults(&set, path_a);
  set.tail_ms = 0;
  set.bits = 32;
  set.stems = 1;
  DAW_EXPORT *export;
  const int ok = run(project, &set, &export);
  const size_t files = export ? daw_export_count(export) : 0;
  char two[512] = "";

  if (files == 4) {
    snprintf(two, sizeof two, "%s", daw_export_file(export, 2));
  }

  daw_export_close(export);
  char want[256];

  path(want, sizeof want, "mix 02 Two-Three.wav");
  DAW_TEST_ASSERT(ok && files == 4 && !strcmp(two, want),
                  "the master and three stems, named by number and name "
                  "(%s)",
                  two);
  uint32_t count;
  uint32_t rate;
  float *m = load(path_a, &count, &rate);
  float *samples[3];

  for (int i = 0; i < 3; i++) {
    char space[300];
    snprintf(space, sizeof space, "%s/mix %02d %s.wav", dir, i + 1,
             i == 1 ? "Two-Three" : "Lead");
    uint32_t sn;
    samples[i] = load(space, &sn, &rate);
  }

  int sums = m && samples[0] && samples[1] && samples[2];
  for (size_t k = 0; sums && k < (size_t)count * 2; k++) {
    sums &= m[k] == (samples[0][k] + samples[1][k]) + samples[2][k];
  }

  DAW_TEST_ASSERT(sums, "the stems sum to the master, bit for bit");
  free(m);

  for (int i = 0; i < 3; i++) {
    free(samples[i]);
  }
}

/* file's tag `idx` ("" none) */
static void tag_of(const char *file, int idx, char *out, size_t cap) {
  SF_INFO info = {0};
  SNDFILE *sound = sf_open(file, SFM_READ, &info);
  const char *value = sound ? sf_get_string(sound, idx) : NULL;

  snprintf(out, cap, "%s", value ? value : "");
  if (sound) {
    sf_close(sound);
  }
}

/* the song's info as the files' tags (WAV's LIST/INFO, FLAC's comments),
 * a stem's title its track's name; the samples as without them */
static void test_tags(DAW_PROJECT *project) {
  daw_project_set_info(project, DAW_INFO_TITLE, "Nacht Bus");
  daw_project_set_info(project, DAW_INFO_ARTIST, "Ünïcödé");
  daw_project_set_info(project, DAW_INFO_ALBUM, "LP");
  daw_project_set_info(project, DAW_INFO_GENRE, "UK garage");
  daw_project_set_info(project, DAW_INFO_YEAR, "2026");
  daw_project_set_info(project, DAW_INFO_TRACK, "3");
  daw_project_set_info(project, DAW_INFO_COMMENT, "first line");
  daw_project_set_info(project, DAW_INFO_COPYRIGHT, "(c) me");
  daw_project_set_info(project, DAW_INFO_URL, "https://example.org");
  static const struct {
    int k;
    const char *want;
  } TAGS[] = {{SF_STR_TITLE, "Nacht Bus"},    {SF_STR_ARTIST, "Ünïcödé"},
              {SF_STR_ALBUM, "LP"},           {SF_STR_GENRE, "UK garage"},
              {SF_STR_DATE, "2026"},          {SF_STR_TRACKNUMBER, "3"},
              {SF_STR_COMMENT, "first line"}, {SF_STR_COPYRIGHT, "(c) me"}};

  for (int flac = 0; flac < 2; flac++) {
    DAW_EXPORT_SET set;
    char path_a[256];
    char value[256];

    path(path_a, sizeof path_a, flac ? "tagged.flac" : "tagged.wav");
    daw_export_defaults(&set, path_a);
    set.tail_ms = 0;
    set.bits = flac ? 16 : 32;
    set.file = flac ? DAW_EXPORT_FLAC : DAW_EXPORT_WAV;
    set.stems = 1;
    int ok = run(project, &set, NULL);
    int all = ok;

    for (size_t i = 0; ok && i < sizeof TAGS / sizeof *TAGS; i++) {
      tag_of(path_a, TAGS[i].k, value, sizeof value);
      if (strcmp(value, TAGS[i].want)) {
        printf("    (%d: \"%s\")\n", TAGS[i].k, value);
        all = 0;
      }
    }

    tag_of(path_a, SF_STR_SOFTWARE, value, sizeof value);
    DAW_TEST_ASSERT(all && !strncmp(value, "ctui-daw ", 9),
                    "%s: every field a tag, ctui-daw the software",
                    flac ? "FLAC" : "WAV");
    char stem[300];
    snprintf(stem, sizeof stem, "%s/tagged 02 Two-Three.%s", dir,
             flac ? "flac" : "wav");
    char title[256];
    char artist[256];

    tag_of(stem, SF_STR_TITLE, title, sizeof title);
    tag_of(stem, SF_STR_ARTIST, artist, sizeof artist);
    DAW_TEST_ASSERT(!strcmp(title, "Two/Three") && !strcmp(artist, "Ünïcödé"),
                    "%s: a stem's title its track's name (%s), the rest the "
                    "song's",
                    flac ? "FLAC" : "WAV", title);

    if (!flac) {
      uint32_t count;
      uint32_t rate;
      float *a2 = load(path_a, &count, &rate);

      DAW_TEST_ASSERT(a2 && count == mix_n &&
                          !memcmp(a2, mix, count * 2 * sizeof(float)),
                      "the samples as without tags");
      free(a2);
    }
  }

  for (int i = 0; i < DAW_INFO_FIELDS; i++) {
    daw_project_set_info(project, (DAW_INFO)i, NULL);
  }
}

static void test_normalize(DAW_PROJECT *project) {
  DAW_EXPORT_SET set;
  char path_a[256];

  path(path_a, sizeof path_a, "peak.wav");
  daw_export_defaults(&set, path_a);
  set.bits = 32;
  set.norm = DAW_NORM_PEAK;
  set.target = -1.0f;
  uint32_t count;
  uint32_t rate;
  float *a = run(project, &set, NULL) ? load(path_a, &count, &rate) : NULL;
  float peak = 0.0f;

  for (size_t i = 0; a && i < (size_t)count * 2; i++) {
    peak = fabsf(a[i]) > peak ? fabsf(a[i]) : peak;
  }

  DAW_TEST_ASSERT(fabsf(20.0f * log10f(peak) + 1.0f) < 1e-4f,
                  "peak at -1 dBFS (%.5f)", 20.0f * log10f(peak));
  free(a);
  path(path_a, sizeof path_a, "lufs.wav");
  snprintf(set.path, sizeof set.path, "%s", path_a);
  set.norm = DAW_NORM_LUFS;
  set.target = -20.0f;
  a = run(project, &set, NULL) ? load(path_a, &count, &rate) : NULL;
  static UDSP_R128 r128;
  udsp_r128_init(&r128, 48000, 2);

  if (a) {
    udsp_r128_add(&r128, a, count);
  }

  const double lufs = udsp_r128_integrated(&r128.hist);
  DAW_TEST_ASSERT(a && fabs(lufs + 20.0) < 0.05,
                  "integrated loudness at -20 LUFS (%.3f)", lufs);
  free(a);
  /* asked past 0 dBFS: held under it */
  set.target = 0.0f;
  DAW_EXPORT *export;
  run(project, &set, &export);

  int capped = 0;
  const float gain = export ? daw_export_gain(export, 0, &capped) : 0.0f;

  daw_export_close(export);
  a = load(path_a, &count, &rate);
  peak = 0.0f;

  for (size_t i = 0; a && i < (size_t)count * 2; i++) {
    peak = fabsf(a[i]) > peak ? fabsf(a[i]) : peak;
  }

  DAW_TEST_ASSERT(capped && peak <= 1.0f && peak > 0.9999f,
                  "0 LUFS asked: held at 0 dBFS (%+.2f dB)", gain);
  free(a);
}

static void test_rate_and_range(DAW_PROJECT *project) {
  DAW_EXPORT_SET set;
  char path_a[256];

  path(path_a, sizeof path_a, "r44.wav");
  daw_export_defaults(&set, path_a);
  set.tail_ms = 0;
  set.bits = 32;
  set.rate = 44100;
  uint32_t count = 0;
  uint32_t rate = 0;
  float *a = run(project, &set, NULL) ? load(path_a, &count, &rate) : NULL;
  const uint32_t want = (uint32_t)((mix_n * 441 + 479) / 480);
  /* the level kept: its RMS within 1 % (not its peak: a naive saw's
   * edges overshoot once band-limited, Gibbs's) */
  double ea = 0.0;
  double em = 0.0;

  for (size_t i = 0; a && i < (size_t)count * 2; i++) {
    ea += (double)a[i] * a[i];
  }

  for (size_t i = 0; i < mix_n * 2; i++) {
    em += (double)mix[i] * mix[i];
  }

  const double ratio = a ? sqrt((ea / count) / (em / mix_n)) : 0.0;
  DAW_TEST_ASSERT(a && rate == 44100 && count == want && fabs(ratio - 1) < 0.01,
                  "44.1 kHz: %u frames (%u), its RMS %.4f of the mix's", count,
                  want, ratio);
  free(a);
  /* beats 1 to 3: the mix's frames there, the delay before it in */
  path(path_a, sizeof path_a, "range.wav");
  snprintf(set.path, sizeof set.path, "%s", path_a);
  set.rate = 0;
  set.from = BEAT;
  set.to = 3 * BEAT;
  a = run(project, &set, NULL) ? load(path_a, &count, &rate) : NULL;
  const int64_t frame = daw_tempo_map_frame(&project->tempo, BEAT);
  const int64_t frame_at = daw_tempo_map_frame(&project->tempo, 3 * BEAT);

  DAW_TEST_ASSERT(a && count == frame_at - frame &&
                      !memcmp(a, mix + frame * 2, count * 2 * sizeof(float)),
                  "beats 1-3: the mix's frames, bit for bit");
  free(a);
}

static void test_unfinished(DAW_PROJECT *project) {
  DAW_EXPORT_SET set;
  char path_a[256];

  path(path_a, sizeof path_a, "half.wav");
  daw_export_defaults(&set, path_a);
  char err[256];
  DAW_EXPORT *x = daw_export_open(project, &set, NULL, err, sizeof err);
  daw_export_step(x, 1000, err, sizeof err);
  struct stat file_info;

  daw_export_close(x);
  DAW_TEST_ASSERT(stat(path_a, &file_info) != 0, "stopped half way: no file");

  /* over last week's mix: stopped, it stands; finished, it's replaced */
  FILE *old = fopen(path_a, "wb");
  if (old) {
    fputs("last week", old);
    fclose(old);
  }

  char found[4400] = "";
  DAW_TEST_ASSERT(daw_export_taken(project, &set, found, sizeof found) == 1 &&
                      !strcmp(found, path_a),
                  "the file that's there found for the question");
  x = daw_export_open(project, &set, NULL, err, sizeof err);
  daw_export_step(x, 1000, err, sizeof err);
  daw_export_close(x);
  DAW_TEST_ASSERT(!stat(path_a, &file_info) && file_info.st_size == 9,
                  "stopped half way over a file: the file as it was");
  DAW_EXPORT *y;
  run(project, &set, &y);
  daw_export_close(y);
  DAW_TEST_ASSERT(!stat(path_a, &file_info) && file_info.st_size > 9,
                  "finished: replaced");
  unlink(path_a);
  /* what's left beside it */
  DAW_OS_DIR *folder = daw_os_opendir(dir);
  int parts = 0;

  for (const DAW_OS_DIRENT *entry;
       folder && (entry = daw_os_readdir(folder));) {
    parts += strstr(entry->d_name, ".part") != NULL;
  }

  if (folder) {
    daw_os_closedir(folder);
  }

  DAW_TEST_ASSERT(!parts, "no part file left");
}

int main(void) {
  snprintf(dir, sizeof dir, "/tmp/daw-export-XXXXXX");
  if (!mkdtemp(dir)) {
    return 1;
  }

  DAW_PROJECT *project = song();
  DAW_RENDER render;
  char err[256];

  if (!daw_render_open(&render, project, 0, err, sizeof err)) {
    return 1;
  }

  mix_n = daw_render_next(&render, mix, sizeof mix / sizeof *mix / 2);
  daw_render_close(&render);
  test_formats(project);
  test_stems(project);
  test_tags(project);
  test_normalize(project);
  test_rate_and_range(project);
  test_unfinished(project);
  daw_project_free(project);

  if (daw_test_rm_rf(dir) != 0) {
    printf("    (%s left)\n", dir);
  }

  return daw_test_summary();
}
