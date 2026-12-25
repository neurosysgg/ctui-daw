#define _POSIX_C_SOURCE 200809L

#include "audio_clip.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "files.h"
#include "io/audio.h"
#include "io/wav.h"
#include "offline/sinc.h"
#include "os/os.h"
#include "sample_load.h"

/* --- the waveform ------------------------------------------------------- */

typedef struct {
  DAW_PEAKS *pk;
  uint64_t cap;            /* level 0's pairs allocated */
  uint32_t in;             /* frames in the bin under way */
  float lo, hi;            /* its min and max */
  uint64_t total;          /* frames seen */
  float peak;              /* the loudest, any channel */
  float k_lo, k_hi;        /* the bands' one-poles, by the rate */
  float z_lo, z_hi;        /* their states */
  float e[DAW_PEAK_BANDS]; /* the bin's energies */
} PEAK_BUILD;

/* the bands' crossovers at a sample's rate */
static void peaks_rate(PEAK_BUILD *peaks, uint32_t rate) {
  const double w = 2.0 * 3.14159265358979323846 / (double)rate;
  peaks->k_lo = (float)(1.0 - exp(-w * 250.0));
  peaks->k_hi = (float)(1.0 - exp(-w * 4000.0));
}

static int peaks_push(PEAK_BUILD *peaks) {
  DAW_PEAKS *other_peaks = peaks->pk;
  if (other_peaks->n[0] == peaks->cap) {
    uint64_t cap = peaks->cap ? peaks->cap * 2 : 1024;
    float *values = realloc(other_peaks->v[0], (size_t)cap * 2 * sizeof(float));

    if (!values) {
      return 0;
    }

    other_peaks->v[0] = values;
    float *env = realloc(other_peaks->e[0],
                         (size_t)cap * DAW_PEAK_BANDS * sizeof(float));

    if (!env) {
      return 0;
    }

    other_peaks->e[0] = env;
    peaks->cap = cap;
  }

  other_peaks->v[0][2 * other_peaks->n[0]] = peaks->lo;
  other_peaks->v[0][2 * other_peaks->n[0] + 1] = peaks->hi;
  memcpy(&other_peaks->e[0][DAW_PEAK_BANDS * other_peaks->n[0]], peaks->e,
         sizeof peaks->e);
  memset(peaks->e, 0, sizeof peaks->e);
  other_peaks->n[0]++;
  peaks->in = 0;

  return 1;
}

/* `count` frames of ch channels into the bins; 0 out of memory */
static int peaks_add(PEAK_BUILD *peaks, const float *x, size_t count,
                     uint32_t ch) {
  for (size_t i = 0; i < count; i++) {
    float lo = x[i * ch];
    float hi = lo;
    float sum = lo;

    for (uint32_t c = 1; c < ch; c++) {
      float value = x[i * ch + c];
      lo = value < lo ? value : lo;
      hi = value > hi ? value : hi;
      sum += value;
    }

    peaks->peak = -lo > peaks->peak ? -lo : peaks->peak;
    peaks->peak = hi > peaks->peak ? hi : peaks->peak;
    /* the mean split by two one-poles: what's under 250 Hz, what's over
     * 4 kHz, the rest between */
    sum /= (float)ch;
    peaks->z_lo += peaks->k_lo * (sum - peaks->z_lo);
    peaks->z_hi += peaks->k_hi * (sum - peaks->z_hi);
    const float low = peaks->z_lo;
    const float high = sum - peaks->z_hi;
    const float mid = sum - low - high;

    peaks->e[0] += low * low;
    peaks->e[1] += mid * mid;
    peaks->e[2] += high * high;

    if (peaks->in == 0) {
      peaks->lo = lo;
      peaks->hi = hi;
    }

    else {
      peaks->lo = lo < peaks->lo ? lo : peaks->lo;
      peaks->hi = hi > peaks->hi ? hi : peaks->hi;
    }

    if (++peaks->in == DAW_PEAK_BASE && !peaks_push(peaks)) {
      return 0;
    }
  }

  peaks->total += count;
  return 1;
}

/* the last bin closed and the coarser levels made from level 0 */
static int peaks_finish(PEAK_BUILD *peaks) {
  if (peaks->in && !peaks_push(peaks)) {
    return 0;
  }

  DAW_PEAKS *other_peaks = peaks->pk;
  const uint32_t span = 1u << DAW_PEAK_STEP;

  for (int k = 1; k < DAW_PEAK_LEVELS; k++) {
    const uint64_t count = (other_peaks->n[k - 1] + span - 1) / span;
    other_peaks->v[k] = malloc((size_t)(count ? count : 1) * 2 * sizeof(float));
    other_peaks->e[k] =
        calloc((size_t)(count ? count : 1), DAW_PEAK_BANDS * sizeof(float));

    if (!other_peaks->v[k] || !other_peaks->e[k]) {
      return 0;
    }

    for (uint64_t i = 0; i < count; i++) {
      const float *samples = other_peaks->v[k - 1] + 2 * i * span;
      uint64_t part = other_peaks->n[k - 1] - i * span < span
                          ? other_peaks->n[k - 1] - i * span
                          : span;
      float lo = samples[0];
      float hi = samples[1];

      for (uint64_t j = 1; j < part; j++) {
        lo = samples[2 * j] < lo ? samples[2 * j] : lo;
        hi = samples[2 * j + 1] > hi ? samples[2 * j + 1] : hi;
      }

      other_peaks->v[k][2 * i] = lo;
      other_peaks->v[k][2 * i + 1] = hi;

      for (uint64_t j = 0; j < part; j++) {
        for (int e = 0; e < DAW_PEAK_BANDS; e++) {
          other_peaks->e[k][DAW_PEAK_BANDS * i + (uint64_t)e] +=
              other_peaks
                  ->e[k - 1][DAW_PEAK_BANDS * (i * span + j) + (uint64_t)e];
        }
      }
    }

    other_peaks->n[k] = count;
  }

  return 1;
}

DAW_PEAKS *daw_peaks_of(const float *x, uint64_t frames, uint32_t ch,
                        uint32_t rate) {
  PEAK_BUILD peaks = {.pk = calloc(1, sizeof(DAW_PEAKS))};
  if (!peaks.pk || !ch) {
    free(peaks.pk);
    return NULL;
  }

  peaks_rate(&peaks, rate);
  if (!peaks_add(&peaks, x, (size_t)frames, ch) || !peaks_finish(&peaks)) {
    daw_peaks_free(peaks.pk);
    return NULL;
  }

  return peaks.pk;
}

/* --- the cache's names ---------------------------------------------------- */

int daw_clip_cache_dir(char *buf, size_t cap) {
  char cache[4000];
  const int written = daw_os_folder(DAW_OS_CACHE, cache, sizeof cache)
                          ? snprintf(buf, cap, "%s/ctui-daw/resampled", cache)
                          : -1;
  return written > 0 && (size_t)written < cap;
}

int daw_clip_cache_path(const char *path, const char *cache, uint32_t rate,
                        char *buf, size_t cap) {
  struct stat file_info;
  if (stat(path, &file_info) != 0) {
    return 0;
  }

  /* FNV-1a over the path, the size and the time */
  uint64_t hash = 1469598103934665603ull;
  for (const char *c = path; *c; c++) {
    hash = (hash ^ (unsigned char)*c) * 1099511628211ull;
  }

  struct timespec mt = {0, 0};
  daw_os_mtime(path, &mt);
  const uint64_t more[3] = {(uint64_t)file_info.st_size, (uint64_t)mt.tv_sec,
                            (uint64_t)mt.tv_nsec};

  for (int i = 0; i < 3; i++) {
    for (int k = 0; k < 8; k++) {
      hash = (hash ^ ((more[i] >> (8 * k)) & 0xff)) * 1099511628211ull;
    }
  }

  const char *name = strrchr(path, '/');
  name = name ? name + 1 : path;
  const char *dot = strrchr(name, '.');
  int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
  int written = snprintf(buf, cap, "%s/%.*s-%016llx.%u.wav", cache, stem, name,
                         (unsigned long long)hash, rate);

  return written > 0 && (size_t)written < cap;
}

/* --- reading through ----------------------------------------------------- */

#define CHUNK 8192

/* a read on the loader's thread (u1b): stopped when cancelled, its
 * progress against the frames expected; NULL fields none */
typedef struct {
  _Atomic int *cancel;
  _Atomic uint32_t *progress;
  uint64_t expect, done; /* input frames */
} CTL;

/* `count` more frames read; 0 once cancelled */
static int ctl_step(CTL *ctl, size_t count) {
  if (!ctl) {
    return 1;
  }

  ctl->done += count;
  if (ctl->progress && ctl->expect) {
    const uint64_t idx = ctl->done * 1000 / ctl->expect;
    atomic_store(ctl->progress, (uint32_t)(idx < 999 ? idx : 999));
  }

  return !ctl->cancel || !atomic_load(ctl->cancel);
}

/* the whole file read for its length and waveform; 0 with the reason in
 * err */
static int scan(const char *path, PEAK_BUILD *peaks, CTL *ctl, char *err,
                size_t errlen) {
  DAW_AUDIO_INFO info;
  DAW_AUDIO_FILE *audio = daw_audio_open(path, &info, err, errlen);

  if (!audio) {
    return 0;
  }

  float *x = malloc((size_t)CHUNK * info.channels * sizeof(float));
  int ok = x != NULL;
  size_t got;
  int going = 1;

  while (ok && going && (got = daw_audio_read(audio, x, CHUNK)) > 0) {
    ok = peaks_add(peaks, x, got, info.channels);
    going = ctl_step(ctl, got);
  }

  free(x);
  daw_audio_close(audio);
  ok = ok && peaks_finish(peaks);

  if (!ok) {
    snprintf(err, errlen, "%s: out of memory", path);
  }

  else if (!going) {
    snprintf(err, errlen, "%s: cancelled", path);
    ok = 0;
  }

  return ok;
}

/* path at its rate into out at rate (the sinc, in pieces: the input's
 * frames each output block reads, kept per channel) as a float WAV,
 * counted into `peaks` on the way; 0 with the reason in err */
static int convert(const char *path, const char *out, uint32_t rate,
                   PEAK_BUILD *peaks, CTL *ctl, char *err, size_t errlen) {
  DAW_AUDIO_INFO info;
  DAW_AUDIO_FILE *audio = daw_audio_open(path, &info, err, errlen);

  if (!audio) {
    return 0;
  }

  const uint32_t ch = info.channels;
  UDSP_SINC sinc;
  size_t floats = udsp_sinc_floats(info.rate, rate, UDSP_SINC_ZEROS);
  float *table = floats ? malloc(floats * sizeof(float)) : NULL;

  if (!table ||
      !udsp_sinc_init(&sinc, info.rate, rate, UDSP_SINC_ZEROS, table)) {
    snprintf(err, errlen, "%s: can't convert %u Hz to %u Hz", path, info.rate,
             rate);
    free(table);
    daw_audio_close(audio);

    return 0;
  }

  enum { OUT = 4096 };
  /* the input a block reads, and a chunk read on top of it */
  const size_t cap =
      (size_t)OUT * sinc.down / sinc.up + sinc.taps + 2 + 2 * CHUNK;
  float *buf[2] = {malloc(cap * sizeof(float)), malloc(cap * sizeof(float))};
  float *raw = malloc((size_t)CHUNK * ch * sizeof(float));
  float *res[2] = {malloc(OUT * sizeof(float)), malloc(OUT * sizeof(float))};
  float *mix = malloc((size_t)OUT * ch * sizeof(float));
  char tmp[4096 + 8];
  snprintf(tmp, sizeof tmp, "%.4096s.tmp", out);
  DAW_WAV_WRITER *writer = NULL;
  int ok = buf[0] && buf[1] && raw && res[0] && res[1] && mix;

  if (!ok) {
    snprintf(err, errlen, "%s: out of memory", path);
  }

  else if (!(writer = daw_wav_create_channels(tmp, rate, ch, DAW_WAV_FLOAT, err,
                                              errlen))) {
    ok = 0;
  }

  int64_t base = 0; /* the input frame buf[c][0] holds */
  size_t have = 0;
  int eof = 0;
  uint64_t o = 0;
  uint64_t end = UINT64_MAX;

  while (ok && o < end) {
    int64_t lo;
    int64_t hi;
    udsp_sinc_span(&sinc, o, OUT, &lo, &hi);

    /* what no block reads any more goes */
    if (lo > base) {
      size_t drop = (size_t)(lo - base) < have ? (size_t)(lo - base) : have;
      for (uint32_t c = 0; c < ch; c++) {
        memmove(buf[c], buf[c] + drop, (have - drop) * sizeof(float));
      }

      base += (int64_t)drop;
      have -= drop;
    }

    while (!eof && base + (int64_t)have < hi) {
      size_t room = cap - have < CHUNK ? cap - have : CHUNK;
      if (room == 0) {
        /* can't be: a block's span and a chunk fit */
        snprintf(err, errlen, "%s: the window overflowed", path);
        ok = 0;
        break;
      }

      size_t got = daw_audio_read(audio, raw, room);
      for (size_t i = 0; i < got; i++) {
        for (uint32_t c = 0; c < ch; c++) {
          buf[c][have + i] = raw[i * ch + c];
        }
      }

      have += got;
      eof = got < room;

      if (!ctl_step(ctl, got)) {
        snprintf(err, errlen, "%s: cancelled", path);
        ok = 0;
        break;
      }
    }

    if (!ok) {
      break;
    }

    if (eof) {
      end = udsp_sinc_length(&sinc, (uint64_t)base + have);
      if (o >= end) {
        break;
      }
    }

    size_t count = end - o < OUT ? (size_t)(end - o) : OUT;
    for (uint32_t c = 0; c < ch; c++) {
      udsp_sinc_run(&sinc, buf[c], base, have, o, res[c], count);
    }

    for (size_t i = 0; i < count; i++) {
      for (uint32_t c = 0; c < ch; c++) {
        mix[i * ch + c] = res[c][i];
      }
    }

    ok = daw_wav_write(writer, mix, count) && peaks_add(peaks, mix, count, ch);
    if (!ok) {
      snprintf(err, errlen, "%s: can't write", tmp);
    }

    o += count;
  }

  if (writer && !daw_wav_close(writer) && ok) {
    snprintf(err, errlen, "%s: can't write", tmp);
    ok = 0;
  }

  if (ok && !peaks_finish(peaks)) {
    snprintf(err, errlen, "%s: out of memory", path);
    ok = 0;
  }

  if (ok && daw_os_rename(tmp, out) != 0) {
    snprintf(err, errlen, "%s: can't rename", tmp);
    ok = 0;
  }

  if (!ok) {
    unlink(tmp);
  }

  free(buf[0]);
  free(buf[1]);
  free(raw);
  free(res[0]);
  free(res[1]);
  free(mix);
  free(table);
  daw_audio_close(audio);

  return ok;
}

/* --- the sample ----------------------------------------------------------- */

static DAW_SAMPLE *in_project(DAW_PROJECT *project, const char *path) {
  for (size_t i = 0; i < project->n_samples; i++) {
    if (project->samples[i]->path && !project->samples[i]->missing &&
        !strcmp(project->samples[i]->path, path)) {
      return project->samples[i];
    }
  }

  return NULL;
}

DAW_SAMPLE *daw_clip_sample(DAW_PROJECT *project, const char *path,
                            const char *cache, uint64_t head, char *err,
                            size_t errlen) {
  DAW_AUDIO_INFO info;
  DAW_AUDIO_FILE *audio = daw_audio_open(path, &info, err, errlen);

  if (!audio) {
    return NULL;
  }

  daw_audio_close(audio);
  char conv[4096];
  const char *use = path;

  if (info.rate != project->rate) {
    if (!daw_clip_cache_path(path, cache, project->rate, conv, sizeof conv)) {
      snprintf(err, errlen, "%s: can't name its copy in %s", path, cache);
      return NULL;
    }

    use = conv;
  }

  DAW_SAMPLE *sample = in_project(project, use);
  if (sample && sample->peaks && sample->total) {
    return sample;
  }

  PEAK_BUILD peaks = {.pk = calloc(1, sizeof(DAW_PEAKS))};
  if (!peaks.pk) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }

  peaks_rate(&peaks, project->rate);
  struct stat file_info;
  int ok;

  if (use == path || stat(use, &file_info) == 0) {
    ok = scan(use, &peaks, NULL, err,
              errlen); /* at the rate, or converted before */
  }

  else {
    ok = daw_file_mkdirs(cache);
    if (!ok) {
      snprintf(err, errlen, "%s: can't make it", cache);
    }

    else {
      ok = convert(path, use, project->rate, &peaks, NULL, err, errlen);
    }
  }

  if (ok && !sample) {
    sample = daw_sample_load(project, use, head, err, errlen);
    ok = sample != NULL;
  }

  if (!ok) {
    daw_peaks_free(peaks.pk);
    return NULL;
  }

  daw_peaks_free(sample->peaks);
  sample->peaks = peaks.pk;
  sample->total = peaks.total;
  sample->peak = peaks.peak;

  return sample;
}

/* --- loaded behind (u1b) -------------------------------------------------- */

struct DAW_CLIP_LOAD {
  DAW_SAMPLE *ph; /* the placeholder (the UI's) */
  char *path, *use, *cache;
  uint32_t rate; /* the project's */
  uint64_t head;
  int convert; /* use is a copy to make, if it isn't there */
  /* run()'s */
  DAW_SAMPLE got; /* frames, frame_count, streamed, root, loop */
  PEAK_BUILD b;
  int ok;
  char err[512];
};

static char *dup_str(const char *text) {
  size_t len = strlen(text) + 1;
  char *buf = malloc(len);

  if (buf) {
    memcpy(buf, text, len);
  }

  return buf;
}

DAW_SAMPLE *daw_clip_placeholder(DAW_PROJECT *project, const char *path,
                                 const char *cache, uint64_t head,
                                 DAW_CLIP_LOAD **job, char *err,
                                 size_t errlen) {
  *job = NULL;
  DAW_AUDIO_INFO info;
  DAW_AUDIO_FILE *audio = daw_audio_open(path, &info, err, errlen);

  if (!audio) {
    return NULL;
  }

  daw_audio_close(audio);
  char conv[4096];
  const char *use = path;

  if (info.rate != project->rate) {
    if (!daw_clip_cache_path(path, cache, project->rate, conv, sizeof conv)) {
      snprintf(err, errlen, "%s: can't name its copy in %s", path, cache);
      return NULL;
    }

    use = conv;
  }

  DAW_SAMPLE *sample = in_project(project, use);
  if (sample && (sample->loading || (sample->peaks && sample->total))) {
    return sample; /* read already, or being read */
  }

  /* the length the header gives (exact for PCM), at `project`'s rate */
  uint64_t frames = (uint64_t)(info.seconds * info.rate + 0.5);
  if (info.rate != project->rate && info.rate) {
    /* udsp_sinc_length's, without its table: up / down the rates over
     * their gcd */
    uint32_t a = info.rate;
    uint32_t b = project->rate;

    while (b) {
      const uint32_t rest = a % b;
      a = b;
      b = rest;
    }

    const UDSP_SINC sinc = {.up = project->rate / a, .down = info.rate / a};
    frames = udsp_sinc_length(&sinc, frames);
  }

  DAW_CLIP_LOAD *load = calloc(1, sizeof(*load));
  if (load) {
    load->path = dup_str(path);
    load->use = dup_str(use);
    load->cache = dup_str(cache);
    load->b.pk = calloc(1, sizeof(DAW_PEAKS));
  }

  if (!load || !load->path || !load->use || !load->cache || !load->b.pk ||
      !frames) {
    snprintf(err, errlen, frames ? "out of memory" : "%s: no length", path);
    daw_clip_load_free(load);
    return NULL;
  }

  load->rate = project->rate;
  peaks_rate(&load->b, project->rate);
  load->head = head;
  load->convert = use != path;

  if (!sample) {
    sample =
        daw_sample_add(project, use, NULL, 0, project->rate, info.channels);
    if (!sample) {
      snprintf(err, errlen, "out of memory");
      daw_clip_load_free(load);
      return NULL;
    }
  }

  sample->loading = 1;
  sample->total = frames;
  load->ph = sample;
  *job = load;

  return sample;
}

int daw_clip_load_run(DAW_CLIP_LOAD *load, _Atomic int *cancel,
                      _Atomic uint32_t *progress) {
  DAW_AUDIO_INFO info;
  DAW_AUDIO_FILE *audio =
      daw_audio_open(load->path, &info, load->err, sizeof load->err);

  if (!audio) {
    return 0;
  }

  daw_audio_close(audio);
  CTL ctl = {cancel, progress, (uint64_t)(info.seconds * info.rate + 0.5), 0};
  struct stat file_info;
  int ok;

  if (!load->convert || stat(load->use, &file_info) == 0) {
    ok = scan(load->use, &load->b, &ctl, load->err, sizeof load->err);
  }

  else if (!daw_file_mkdirs(load->cache)) {
    snprintf(load->err, sizeof load->err, "%s: can't make it", load->cache);
    ok = 0;
  }

  else {
    ok = convert(load->path, load->use, load->rate, &load->b, &ctl, load->err,
                 sizeof load->err);
  }

  float *frames = NULL;
  uint64_t count = 0;
  int complete = 0;

  if (ok) {
    ok = daw_audio_load(load->use, load->head, &frames, &count, &complete,
                        &info, load->err, sizeof load->err);
  }

  if (ok && !complete && info.has_loop && info.loop_end > info.loop_start) {
    free(frames); /* a loop goes round in memory: the whole of it */
    frames = NULL;
    ok = daw_audio_load(load->use, 0, &frames, &count, &complete, &info,
                        load->err, sizeof load->err);
  }

  if (ok) {
    load->got.frames = frames;
    load->got.frame_count = count > UINT32_MAX ? UINT32_MAX : (uint32_t)count;
    load->got.channels = info.channels;
    load->got.streamed = !complete;
    load->got.has_root = info.has_root;
    load->got.root = info.root_note;
    load->got.has_loop = info.has_loop && info.loop_end > info.loop_start;
    load->got.loop_start = info.loop_start;
    load->got.loop_end = info.loop_end;
  }

  load->ok = ok;
  return ok;
}

int daw_clip_load_apply(DAW_CLIP_LOAD *load) {
  DAW_SAMPLE *sample = load->ph;
  if (!load->ok) {
    return 0; /* left loading: silent */
  }

  free(sample->frames);
  sample->frames = load->got.frames;
  load->got.frames = NULL;
  sample->frame_count = load->got.frame_count;
  sample->channels = load->got.channels;
  sample->streamed = load->got.streamed;
  sample->has_root = load->got.has_root;
  sample->root = load->got.root;
  sample->has_loop = load->got.has_loop;
  sample->loop_start = load->got.loop_start;
  sample->loop_end = load->got.loop_end;
  daw_peaks_free(sample->peaks);
  sample->peaks = load->b.pk;
  load->b.pk = NULL;
  sample->total = load->b.total;
  sample->peak = load->b.peak;
  sample->loading = 0;

  return 1;
}

DAW_SAMPLE *daw_clip_load_sample(const DAW_CLIP_LOAD *load) { return load->ph; }

const char *daw_clip_load_error(const DAW_CLIP_LOAD *load) { return load->err; }

void daw_clip_load_free(DAW_CLIP_LOAD *load) {
  if (!load) {
    return;
  }

  free(load->got.frames);
  daw_peaks_free(load->b.pk);
  free(load->path);
  free(load->use);
  free(load->cache);
  free(load);
}
