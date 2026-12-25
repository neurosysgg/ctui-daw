/* A file brought in as a clip's sample (import/audio_clip.h, d3d): at
 * the project's rate as it is, else converted into the cache -- in
 * pieces, yet the same bits as the sinc run over it whole -- and found
 * there again; its length to the frame and its waveform either way. */

#define _DEFAULT_SOURCE

#include <fcntl.h>
#include <math.h>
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
#include "os/os.h"
#include "wav_fixture.h"

#define RATE 48000

static char dir[] = "/tmp/daw-aclip-XXXXXX";
static char cache[256];

/* the file decoded whole and run through the sinc at once: what the
 * converted copy must hold */
static float *reference(const char *path, uint64_t *count, uint32_t *ch) {
  float *x;
  uint32_t frames;
  uint32_t rate;
  char err[256];

  if (!daw_wav_load(path, &x, &frames, &rate, ch, err, sizeof err)) {
    return NULL;
  }

  UDSP_SINC sinc;
  float *table =
      malloc(udsp_sinc_floats(rate, RATE, UDSP_SINC_ZEROS) * sizeof(float));

  udsp_sinc_init(&sinc, rate, RATE, UDSP_SINC_ZEROS, table);
  *count = udsp_sinc_length(&sinc, frames);
  float *plane = malloc(frames * sizeof(float));
  float *res = malloc(*count * sizeof(float));
  float *out = malloc(*count * *ch * sizeof(float));

  for (uint32_t c = 0; c < *ch; c++) {
    for (uint32_t i = 0; i < frames; i++) {
      plane[i] = x[i * *ch + c];
    }

    udsp_sinc_run(&sinc, plane, 0, frames, 0, res, *count);
    for (uint64_t i = 0; i < *count; i++) {
      out[i * *ch + c] = res[i];
    }
  }

  free(x);
  free(table);
  free(plane);
  free(res);

  return out;
}

static int same_as(const char *conv, const float *want, uint64_t count,
                   uint32_t ch) {
  float *x;
  uint32_t frames;
  uint32_t rate;
  uint32_t c;
  char err[256];

  if (!daw_wav_load(conv, &x, &frames, &rate, &c, err, sizeof err)) {
    return 0;
  }

  int ok = frames == count && rate == RATE && c == ch &&
           !memcmp(x, want, count * ch * sizeof(float));
  free(x);
  return ok;
}

static void test_same_rate(void) {
  char path[300];
  snprintf(path, sizeof path, "%s/flat.wav", dir);
  fx_wav(path, RATE, 50000, 0.0, 0.5, -1);
  DAW_PROJECT *project = daw_project_new(RATE);
  char err[256];
  DAW_SAMPLE *sample =
      daw_clip_sample(project, path, cache, 0, err, sizeof err);
  DAW_TEST_ASSERT(sample && !strcmp(sample->path, path) &&
                      sample->total == 50000 && sample->frame_count == 50000 &&
                      !sample->streamed,
                  "at the project's rate: the file itself, 50000 frames");
  const float first = sample ? sample->frames[0] : 0.0f;
  DAW_TEST_ASSERT(
      sample && sample->peaks && sample->peaks->n[0] == (50000 + 63) / 64 &&
          sample->peaks->v[0][0] == first && sample->peaks->v[0][1] == first &&
          sample->peaks->n[1] == (sample->peaks->n[0] + 3) / 4 &&
          sample->peaks->n[DAW_PEAK_LEVELS - 1] == 1,
      "its waveform: a bin each 64 frames, each level 4 times "
      "coarser down to one");
  struct stat file_info;
  DAW_TEST_ASSERT(stat(cache, &file_info) != 0,
                  "nothing converted: no cache made");
  DAW_TEST_ASSERT(daw_clip_sample(project, path, cache, 0, err, sizeof err) ==
                          sample &&
                      project->n_samples == 1,
                  "asked again: the same sample");
  DAW_SAMPLE *other_sample = NULL;
  DAW_PROJECT *other = daw_project_new(RATE);

  other_sample = daw_clip_sample(other, path, cache, 4096, err, sizeof err);
  DAW_TEST_ASSERT(other_sample && other_sample->streamed &&
                      other_sample->frame_count == 4096 &&
                      other_sample->total == 50000,
                  "with a head: streamed past it, its length known");
  daw_project_free(other);
  daw_project_free(project);
}

static void test_convert(void) {
  /* a mono sine at 44.1 kHz, and a stereo file (float) at 96 kHz */
  char mono[300];
  char stereo[300];

  snprintf(mono, sizeof mono, "%s/sine.wav", dir);
  fx_wav(mono, 44100, 2 * 44100 + 17, 1000.0, 0.5, -1);
  snprintf(stereo, sizeof stereo, "%s/two.wav", dir);
  char err[256];
  DAW_WAV_WRITER *writer =
      daw_wav_create_channels(stereo, 96000, 2, DAW_WAV_FLOAT, err, sizeof err);

  for (int i = 0; i < 96000 + 333; i++) {
    float frame[2] = {(float)(0.4 * sin(2 * M_PI * 440.0 * i / 96000.0)),
                      (float)(0.3 * sin(2 * M_PI * 3000.0 * i / 96000.0))};
    daw_wav_write(writer, frame, 1);
  }

  daw_wav_close(writer);

  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_SAMPLE *sample =
      daw_clip_sample(project, mono, cache, 0, err, sizeof err);
  char conv[512];
  daw_clip_cache_path(mono, cache, RATE, conv, sizeof conv);
  uint64_t count;
  uint32_t ch;
  float *want = reference(mono, &count, &ch);

  DAW_TEST_ASSERT(
      sample && !strcmp(sample->path, conv) && sample->rate == RATE &&
          sample->channels == 1 && sample->total == count &&
          count == (uint64_t)ceil((2 * 44100 + 17) * 48000.0 / 44100),
      "44.1 kHz: converted into the cache, %llu frames at 48",
      (unsigned long long)count);
  DAW_TEST_ASSERT(want && same_as(conv, want, count, 1),
                  "in pieces: the same bits as the sinc over it whole");
  double worst = 0.0;

  for (uint64_t i = 2000; sample && i + 2000 < count; i++) {
    double e = fabs(sample->frames[i] -
                    0.5 * sin(2 * M_PI * 1000.0 * (double)i / RATE));
    worst = e > worst ? e : worst;
  }

  DAW_TEST_ASSERT(worst < 1e-4, "the tone at 48 kHz (off by %.2g: 16-bit's)",
                  worst);
  free(want);

  struct timespec a = {0, 0};
  struct timespec b = {0, 1};
  daw_os_mtime(conv, &a);
  DAW_PROJECT *other = daw_project_new(RATE);
  DAW_SAMPLE *again = daw_clip_sample(other, mono, cache, 0, err, sizeof err);

  daw_os_mtime(conv, &b);
  DAW_TEST_ASSERT(again && again->total == count && a.tv_nsec == b.tv_nsec &&
                      a.tv_sec == b.tv_sec,
                  "another project: the copy in the cache taken as it is");
  daw_project_free(other);

  sample = daw_clip_sample(project, stereo, cache, 0, err, sizeof err);
  want = reference(stereo, &count, &ch);
  daw_clip_cache_path(stereo, cache, RATE, conv, sizeof conv);
  DAW_TEST_ASSERT(sample && sample->channels == 2 && sample->total == count &&
                      want && same_as(conv, want, count, 2),
                  "stereo at 96 kHz down to 48: the same bits per channel");
  free(want);

  /* the file changed: a copy of its own */
  char before[512];
  daw_clip_cache_path(mono, cache, RATE, before, sizeof before);
  fx_wav(mono, 44100, 1000, 500.0, 0.5, -1);
  daw_os_set_mtime(mono, 12345);
  daw_clip_cache_path(mono, cache, RATE, conv, sizeof conv);
  DAW_TEST_ASSERT(strcmp(before, conv) != 0, "an edited file: another name");

  char none[300];
  snprintf(none, sizeof none, "%s/none.wav", dir);
  err[0] = '\0';
  DAW_TEST_ASSERT(!daw_clip_sample(project, none, cache, 0, err, sizeof err) &&
                      err[0],
                  "a file that isn't there: NULL, why (%s)", err);
  daw_project_free(project);
}

/* --- behind (u1b) -------------------------------------------------------- */

typedef struct {
  DAW_JOB job;
  DAW_CLIP_LOAD *load;
  int applied;
} JOB;

static void job_run(DAW_JOB *job) {
  daw_clip_load_run(((JOB *)job)->load, &job->cancelled, &job->progress);
}

static void job_apply(DAW_JOB *job, void *ui) {
  ((JOB *)job)->applied = daw_clip_load_apply(((JOB *)job)->load);
  *(int *)ui = ((JOB *)job)->applied;
}

static void job_free(DAW_JOB *job) {
  daw_clip_load_free(((JOB *)job)->load);
  free(job);
}

/* regions a track with one clip of `sample` would give a plan */
static size_t regions(DAW_PROJECT *project, DAW_SAMPLE *sample) {
  DAW_TRACK *track = daw_track_add(project, "a", DAW_TRACK_AUDIO, -1);
  DAW_CLIP *clip = daw_clip_add(track, 0, 4 * DAW_PPQN);
  clip->sample = sample;
  DAW_AUDIO_REGION *region;
  size_t len = 0;

  daw_clips_regions(track, &project->tempo, 10 * RATE, &region, &len);
  free(region);
  return len;
}

/* files in the cache whose name ends in end */
static int in_cache(const char *end) {
  DAW_OS_DIR *folder = daw_os_opendir(cache);
  int count = 0;
  const DAW_OS_DIRENT *entry;

  while (folder && (entry = daw_os_readdir(folder))) {
    size_t a = strlen(entry->d_name);
    size_t b = strlen(end);

    count += a >= b && !strcmp(entry->d_name + a - b, end);
  }

  if (folder) {
    daw_os_closedir(folder);
  }

  return count;
}

static void test_behind(void) {
  char path[300];
  char err[256];

  snprintf(path, sizeof path, "%s/behind.wav", dir);
  fx_wav(path, 44100, 3 * 44100 + 5, 220.0, 0.5, -1);
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_CLIP_LOAD *load;
  DAW_CLIP_LOAD *again;
  DAW_SAMPLE *sample = daw_clip_placeholder(
      project, path, cache, DAW_SAMPLE_HEAD, &load, err, sizeof err);
  const uint64_t want = (uint64_t)ceil((3 * 44100 + 5) * 48000.0 / 44100);

  DAW_TEST_ASSERT(sample && load && sample->loading && !sample->frames &&
                      sample->total == want && project->n_samples == 1,
                  "a placeholder at once: loading, no frames, its length "
                  "at 48 kHz from the header (%llu)",
                  sample ? (unsigned long long)sample->total : 0ull);
  DAW_TEST_ASSERT(daw_clip_placeholder(project, path, cache, DAW_SAMPLE_HEAD,
                                       &again, err, sizeof err) == sample &&
                      !again && project->n_samples == 1,
                  "asked again while it loads: the same one, no second job");
  DAW_TEST_ASSERT(regions(project, sample) == 0,
                  "a plan built meanwhile plays none of it");
  /* read on the loader's thread, applied on this one */
  DAW_LOADER *loader = daw_loader_new();
  JOB *j = calloc(1, sizeof(*j));

  j->job.run = job_run;
  j->job.apply = job_apply;
  j->job.free = job_free;
  j->load = load;
  daw_loader_post(loader, &j->job);
  int ok = 0;

  for (int i = 0; i < 50 && daw_loader_pending(loader, NULL); i++) {
    if (daw_loader_wait(loader, 100)) {
      daw_loader_collect(loader, &ok);
    }
  }

  DAW_PROJECT *second_project = daw_project_new(RATE);
  DAW_SAMPLE *other_sample = daw_clip_sample(second_project, path, cache,
                                             DAW_SAMPLE_HEAD, err, sizeof err);
  int same = ok && other_sample && !sample->loading &&
             sample->total == other_sample->total &&
             sample->frame_count == other_sample->frame_count &&
             sample->streamed == other_sample->streamed &&
             sample->channels == other_sample->channels &&
             !memcmp(sample->frames, other_sample->frames,
                     (size_t)other_sample->frame_count *
                         other_sample->channels * sizeof(float)) &&
             sample->peaks &&
             sample->peaks->n[0] == other_sample->peaks->n[0] &&
             !memcmp(sample->peaks->v[0], other_sample->peaks->v[0],
                     2 * sample->peaks->n[0] * sizeof(float));

  DAW_TEST_ASSERT(same, "read behind and filled in: what the import at once "
                        "gives (frames, length, waveform)");
  DAW_TEST_ASSERT(regions(project, sample) == 1, "then a plan plays it");
  daw_project_free(second_project);
  /* a conversion cancelled half way: nothing left in the cache */
  char other[300];

  snprintf(other, sizeof other, "%s/cancel.wav", dir);
  fx_wav(other, 44100, 20 * 44100, 330.0, 0.5, -1);
  const int before = in_cache(".wav");
  DAW_SAMPLE *this_sample = daw_clip_placeholder(
      project, other, cache, DAW_SAMPLE_HEAD, &load, err, sizeof err);
  _Atomic int stop = 1;
  const int ran = this_sample && load && daw_clip_load_run(load, &stop, NULL);

  DAW_TEST_ASSERT(this_sample && load && !ran &&
                      strstr(daw_clip_load_error(load), "cancelled") &&
                      !daw_clip_load_apply(load) && this_sample->loading,
                  "cancelled: it says so, and the placeholder stays silent");
  DAW_TEST_ASSERT(in_cache(".wav") == before && in_cache(".tmp") == 0,
                  "no copy and no half-written one in the cache");
  daw_clip_load_free(load);
  daw_loader_free(loader);
  daw_project_free(project);
}

/* se2's crop: frames of a sample into a file of their own, the same bits,
 * from memory or (streamed: past its head) from its file */
static void test_crop(void) {
  char src[300];
  char out[300];
  char err[256];

  snprintf(src, sizeof src, "%s/long.wav", dir);
  snprintf(out, sizeof out, "%s/crop.wav", dir);
  const int total = RATE * 30 + 17;
  DAW_WAV_WRITER *writer =
      daw_wav_create_channels(src, RATE, 2, DAW_WAV_FLOAT, err, sizeof err);

  for (int i = 0; i < total; i++) {
    const float frame[2] = {(float)(0.4 * sin(i * 0.013)),
                            (float)(0.3 * sin(i * 0.0071))};
    daw_wav_write(writer, frame, 1);
  }

  daw_wav_close(writer);
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_SAMPLE *whole = daw_clip_sample(project, src, cache, 0, err, sizeof err);
  DAW_PROJECT *other = daw_project_new(RATE);
  DAW_SAMPLE *head =
      daw_clip_sample(other, src, cache, DAW_SAMPLE_HEAD, err, sizeof err);
  const uint64_t from[2] = {12345, (uint64_t)RATE * 25};

  for (int k = 0; k < 2 && whole && head; k++) {
    const DAW_SAMPLE *sample = k ? head : whole;
    const uint64_t count = k ? (uint64_t)RATE * 3 : 90001;
    const int wrote =
        daw_wav_crop(sample, from[k], count, out, err, sizeof err);
    float *x = NULL;
    uint32_t frames = 0;
    uint32_t rate = 0;
    uint32_t ch = 0;
    const int read =
        wrote && daw_wav_load(out, &x, &frames, &rate, &ch, err, sizeof err);

    DAW_TEST_ASSERT(
        read && frames == count && rate == RATE && ch == 2 &&
            !memcmp(x, whole->frames + from[k] * 2, count * 2 * sizeof(float)),
        "cropped %s: %llu frames from %llu, the same bits (%s)",
        k ? "past a streamed head, from the file" : "from memory",
        (unsigned long long)count, (unsigned long long)from[k],
        read ? "" : err);
    DAW_TEST_ASSERT(!k || head->streamed,
                    "(the second one was streamed: frames past its head)");
    free(x);
  }

  DAW_TEST_ASSERT(whole && !daw_wav_crop(whole, (uint64_t)total - 10, 20, out,
                                         err, sizeof err),
                  "past the file's end: refused");
  DAW_TEST_ASSERT(whole && !daw_wav_crop(whole, (uint64_t)-1100, 16800, out,
                                         err, sizeof err),
                  "a first frame before the file (a negative one cast): "
                  "refused, not wrapped round");
  daw_project_free(other);
  daw_project_free(project);
}

int main(void) {
  if (!mkdtemp(dir)) {
    return 1;
  }

  snprintf(cache, sizeof cache, "%s/cache/resampled", dir);
  test_same_rate();
  test_convert();
  test_behind();
  test_crop();

  if (daw_test_rm_rf(dir) != 0) {
    return 1;
  }

  return daw_test_summary();
}
