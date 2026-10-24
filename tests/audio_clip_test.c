/* A file brought in as a clip's sample (import/audio_clip.h, d3d): at
 * the project's rate as it is, else converted into the cache -- in
 * pieces, yet the same bits as the sinc run over it whole -- and found
 * there again; its length to the frame and its waveform either way. */

#define _DEFAULT_SOURCE

#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/clips.h"
#include "import/audio_clip.h"
#include "import/sample_load.h"
#include "io/loader.h"
#include "io/wav.h"
#include "offline/sinc.h"
#include "wav_fixture.h"

#define RATE 48000

static char dir[] = "/tmp/daw-aclip-XXXXXX";
static char cache[256];

/* the file decoded whole and run through the sinc at once: what the
 * converted copy must hold */
static float *reference(const char *path, uint64_t *n, uint32_t *ch) {
  float *x;
  uint32_t frames, rate;
  char err[256];
  if (!daw_wav_load(path, &x, &frames, &rate, ch, err, sizeof err)) {
    return NULL;
  }
  UDSP_SINC s;
  float *table = malloc(udsp_sinc_floats(rate, RATE, UDSP_SINC_ZEROS) *
                        sizeof(float));
  udsp_sinc_init(&s, rate, RATE, UDSP_SINC_ZEROS, table);
  *n = udsp_sinc_length(&s, frames);
  float *plane = malloc(frames * sizeof(float));
  float *res = malloc(*n * sizeof(float));
  float *out = malloc(*n * *ch * sizeof(float));
  for (uint32_t c = 0; c < *ch; c++) {
    for (uint32_t i = 0; i < frames; i++) {
      plane[i] = x[i * *ch + c];
    }
    udsp_sinc_run(&s, plane, 0, frames, 0, res, *n);
    for (uint64_t i = 0; i < *n; i++) {
      out[i * *ch + c] = res[i];
    }
  }
  free(x);
  free(table);
  free(plane);
  free(res);
  return out;
}

static int same_as(const char *conv, const float *want, uint64_t n,
                   uint32_t ch) {
  float *x;
  uint32_t frames, rate, c;
  char err[256];
  if (!daw_wav_load(conv, &x, &frames, &rate, &c, err, sizeof err)) {
    return 0;
  }
  int ok = frames == n && rate == RATE && c == ch &&
           !memcmp(x, want, n * ch * sizeof(float));
  free(x);
  return ok;
}

static void test_same_rate(void) {
  char path[300];
  snprintf(path, sizeof path, "%s/flat.wav", dir);
  fx_wav(path, RATE, 50000, 0.0, 0.5, -1);
  DAW_PROJECT *p = daw_project_new(RATE);
  char err[256];
  DAW_SAMPLE *s = daw_clip_sample(p, path, cache, 0, err, sizeof err);
  DAW_TEST_ASSERT(s && !strcmp(s->path, path) && s->total == 50000 &&
                      s->frame_count == 50000 && !s->streamed,
                  "at the project's rate: the file itself, 50000 frames");
  const float v = s ? s->frames[0] : 0.0f;
  DAW_TEST_ASSERT(s && s->peaks && s->peaks->n[0] == (50000 + 63) / 64 &&
                      s->peaks->v[0][0] == v && s->peaks->v[0][1] == v &&
                      s->peaks->n[1] == (s->peaks->n[0] + 3) / 4 &&
                      s->peaks->n[DAW_PEAK_LEVELS - 1] == 1,
                  "its waveform: a bin each 64 frames, each level 4 times "
                  "coarser down to one");
  struct stat st;
  DAW_TEST_ASSERT(stat(cache, &st) != 0, "nothing converted: no cache made");
  DAW_TEST_ASSERT(daw_clip_sample(p, path, cache, 0, err, sizeof err) == s &&
                      p->n_samples == 1,
                  "asked again: the same sample");
  DAW_SAMPLE *h = NULL;
  DAW_PROJECT *q = daw_project_new(RATE);
  h = daw_clip_sample(q, path, cache, 4096, err, sizeof err);
  DAW_TEST_ASSERT(h && h->streamed && h->frame_count == 4096 &&
                      h->total == 50000,
                  "with a head: streamed past it, its length known");
  daw_project_free(q);
  daw_project_free(p);
}

static void test_convert(void) {
  /* a mono sine at 44.1 kHz, and a stereo file (float) at 96 kHz */
  char mono[300], stereo[300];
  snprintf(mono, sizeof mono, "%s/sine.wav", dir);
  fx_wav(mono, 44100, 2 * 44100 + 17, 1000.0, 0.5, -1);
  snprintf(stereo, sizeof stereo, "%s/two.wav", dir);
  char err[256];
  DAW_WAV_WRITER *w =
      daw_wav_create_channels(stereo, 96000, 2, DAW_WAV_FLOAT, err, sizeof err);
  for (int i = 0; i < 96000 + 333; i++) {
    float f[2] = {(float)(0.4 * sin(2 * M_PI * 440.0 * i / 96000.0)),
                  (float)(0.3 * sin(2 * M_PI * 3000.0 * i / 96000.0))};
    daw_wav_write(w, f, 1);
  }
  daw_wav_close(w);

  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_SAMPLE *s = daw_clip_sample(p, mono, cache, 0, err, sizeof err);
  char conv[512];
  daw_clip_cache_path(mono, cache, RATE, conv, sizeof conv);
  uint64_t n;
  uint32_t ch;
  float *want = reference(mono, &n, &ch);
  DAW_TEST_ASSERT(s && !strcmp(s->path, conv) && s->rate == RATE &&
                      s->channels == 1 && s->total == n &&
                      n == (uint64_t)ceil((2 * 44100 + 17) * 48000.0 / 44100),
                  "44.1 kHz: converted into the cache, %llu frames at 48",
                  (unsigned long long)n);
  DAW_TEST_ASSERT(want && same_as(conv, want, n, 1),
                  "in pieces: the same bits as the sinc over it whole");
  double worst = 0.0;
  for (uint64_t i = 2000; s && i + 2000 < n; i++) {
    double e =
        fabs(s->frames[i] - 0.5 * sin(2 * M_PI * 1000.0 * (double)i / RATE));
    worst = e > worst ? e : worst;
  }
  DAW_TEST_ASSERT(worst < 1e-4, "the tone at 48 kHz (off by %.2g: 16-bit's)",
                  worst);
  free(want);

  struct stat a, b;
  stat(conv, &a);
  DAW_PROJECT *q = daw_project_new(RATE);
  DAW_SAMPLE *again = daw_clip_sample(q, mono, cache, 0, err, sizeof err);
  stat(conv, &b);
  DAW_TEST_ASSERT(again && again->total == n && a.st_ino == b.st_ino &&
                      a.st_mtim.tv_nsec == b.st_mtim.tv_nsec &&
                      a.st_mtim.tv_sec == b.st_mtim.tv_sec,
                  "another project: the copy in the cache taken as it is");
  daw_project_free(q);

  s = daw_clip_sample(p, stereo, cache, 0, err, sizeof err);
  want = reference(stereo, &n, &ch);
  daw_clip_cache_path(stereo, cache, RATE, conv, sizeof conv);
  DAW_TEST_ASSERT(s && s->channels == 2 && s->total == n && want &&
                      same_as(conv, want, n, 2),
                  "stereo at 96 kHz down to 48: the same bits per channel");
  free(want);

  /* the file changed: a copy of its own */
  char before[512];
  daw_clip_cache_path(mono, cache, RATE, before, sizeof before);
  fx_wav(mono, 44100, 1000, 500.0, 0.5, -1);
  struct timespec t[2] = {{0, UTIME_NOW}, {12345, 0}};
  utimensat(AT_FDCWD, mono, t, 0);
  daw_clip_cache_path(mono, cache, RATE, conv, sizeof conv);
  DAW_TEST_ASSERT(strcmp(before, conv) != 0, "an edited file: another name");

  char none[300];
  snprintf(none, sizeof none, "%s/none.wav", dir);
  err[0] = '\0';
  DAW_TEST_ASSERT(!daw_clip_sample(p, none, cache, 0, err, sizeof err) &&
                      err[0],
                  "a file that isn't there: NULL, why (%s)", err);
  daw_project_free(p);
}

/* --- behind (u1b) -------------------------------------------------------- */

typedef struct {
  DAW_JOB job;
  DAW_CLIP_LOAD *load;
  int applied;
} JOB;

static void job_run(DAW_JOB *j) {
  daw_clip_load_run(((JOB *)j)->load, &j->cancelled, &j->progress);
}

static void job_apply(DAW_JOB *j, void *ui) {
  ((JOB *)j)->applied = daw_clip_load_apply(((JOB *)j)->load);
  *(int *)ui = ((JOB *)j)->applied;
}

static void job_free(DAW_JOB *j) {
  daw_clip_load_free(((JOB *)j)->load);
  free(j);
}

/* regions a track with one clip of s would give a plan */
static size_t regions(DAW_PROJECT *p, DAW_SAMPLE *s) {
  DAW_TRACK *t = daw_track_add(p, "a", DAW_TRACK_AUDIO, -1);
  DAW_CLIP *c = daw_clip_add(t, 0, 4 * DAW_PPQN);
  c->sample = s;
  DAW_AUDIO_REGION *r;
  size_t n = 0;
  daw_clips_regions(t, &p->tempo, 10 * RATE, &r, &n);
  free(r);
  return n;
}

/* files in the cache whose name ends in end */
static int in_cache(const char *end) {
  DIR *d = opendir(cache);
  int n = 0;
  struct dirent *e;
  while (d && (e = readdir(d))) {
    size_t a = strlen(e->d_name), b = strlen(end);
    n += a >= b && !strcmp(e->d_name + a - b, end);
  }
  if (d) {
    closedir(d);
  }
  return n;
}

static void test_behind(void) {
  char path[300], err[256];
  snprintf(path, sizeof path, "%s/behind.wav", dir);
  fx_wav(path, 44100, 3 * 44100 + 5, 220.0, 0.5, -1);
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_CLIP_LOAD *load, *again;
  DAW_SAMPLE *s = daw_clip_placeholder(p, path, cache, DAW_SAMPLE_HEAD, &load,
                                       err, sizeof err);
  const uint64_t want = (uint64_t)ceil((3 * 44100 + 5) * 48000.0 / 44100);
  DAW_TEST_ASSERT(s && load && s->loading && !s->frames && s->total == want &&
                      p->n_samples == 1,
                  "a placeholder at once: loading, no frames, its length "
                  "at 48 kHz from the header (%llu)",
                  s ? (unsigned long long)s->total : 0ull);
  DAW_TEST_ASSERT(daw_clip_placeholder(p, path, cache, DAW_SAMPLE_HEAD, &again,
                                       err, sizeof err) == s &&
                      !again && p->n_samples == 1,
                  "asked again while it loads: the same one, no second job");
  DAW_TEST_ASSERT(regions(p, s) == 0,
                  "a plan built meanwhile plays none of it");
  /* read on the loader's thread, applied on this one */
  DAW_LOADER *l = daw_loader_new();
  JOB *j = calloc(1, sizeof(*j));
  j->job.run = job_run;
  j->job.apply = job_apply;
  j->job.free = job_free;
  j->load = load;
  daw_loader_post(l, &j->job);
  int ok = 0;
  struct pollfd fd = {daw_loader_fd(l), POLLIN, 0};
  for (int i = 0; i < 50 && daw_loader_pending(l, NULL); i++) {
    if (poll(&fd, 1, 100) == 1) {
      daw_loader_collect(l, &ok);
    }
  }
  DAW_PROJECT *q = daw_project_new(RATE);
  DAW_SAMPLE *r =
      daw_clip_sample(q, path, cache, DAW_SAMPLE_HEAD, err, sizeof err);
  int same = ok && r && !s->loading && s->total == r->total &&
             s->frame_count == r->frame_count && s->streamed == r->streamed &&
             s->channels == r->channels &&
             !memcmp(s->frames, r->frames,
                     (size_t)r->frame_count * r->channels * sizeof(float)) &&
             s->peaks && s->peaks->n[0] == r->peaks->n[0] &&
             !memcmp(s->peaks->v[0], r->peaks->v[0],
                     2 * s->peaks->n[0] * sizeof(float));
  DAW_TEST_ASSERT(same, "read behind and filled in: what the import at once "
                        "gives (frames, length, waveform)");
  DAW_TEST_ASSERT(regions(p, s) == 1, "then a plan plays it");
  daw_project_free(q);
  /* a conversion cancelled half way: nothing left in the cache */
  char other[300];
  snprintf(other, sizeof other, "%s/cancel.wav", dir);
  fx_wav(other, 44100, 20 * 44100, 330.0, 0.5, -1);
  const int before = in_cache(".wav");
  DAW_SAMPLE *c = daw_clip_placeholder(p, other, cache, DAW_SAMPLE_HEAD, &load,
                                       err, sizeof err);
  _Atomic int stop = 1;
  const int ran = c && load && daw_clip_load_run(load, &stop, NULL);
  DAW_TEST_ASSERT(c && load && !ran &&
                      strstr(daw_clip_load_error(load), "cancelled") &&
                      !daw_clip_load_apply(load) && c->loading,
                  "cancelled: it says so, and the placeholder stays silent");
  DAW_TEST_ASSERT(in_cache(".wav") == before && in_cache(".tmp") == 0,
                  "no copy and no half-written one in the cache");
  daw_clip_load_free(load);
  daw_loader_free(l);
  daw_project_free(p);
}

int main(void) {
  if (!mkdtemp(dir)) {
    return 1;
  }
  snprintf(cache, sizeof cache, "%s/cache/resampled", dir);
  test_same_rate();
  test_convert();
  test_behind();
  char cmd[600];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
  if (system(cmd) != 0) {
    return 1;
  }
  return daw_test_summary();
}
