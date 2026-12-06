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
static void peaks_rate(PEAK_BUILD *b, uint32_t rate) {
  const double w = 2.0 * 3.14159265358979323846 / (double)rate;
  b->k_lo = (float)(1.0 - exp(-w * 250.0));
  b->k_hi = (float)(1.0 - exp(-w * 4000.0));
}

static int peaks_push(PEAK_BUILD *b) {
  DAW_PEAKS *pk = b->pk;
  if (pk->n[0] == b->cap) {
    uint64_t cap = b->cap ? b->cap * 2 : 1024;
    float *v = realloc(pk->v[0], (size_t)cap * 2 * sizeof(float));
    if (!v) {
      return 0;
    }
    pk->v[0] = v;
    float *e = realloc(pk->e[0], (size_t)cap * DAW_PEAK_BANDS * sizeof(float));
    if (!e) {
      return 0;
    }
    pk->e[0] = e;
    b->cap = cap;
  }
  pk->v[0][2 * pk->n[0]] = b->lo;
  pk->v[0][2 * pk->n[0] + 1] = b->hi;
  memcpy(&pk->e[0][DAW_PEAK_BANDS * pk->n[0]], b->e, sizeof b->e);
  memset(b->e, 0, sizeof b->e);
  pk->n[0]++;
  b->in = 0;
  return 1;
}

/* n frames of ch channels into the bins; 0 out of memory */
static int peaks_add(PEAK_BUILD *b, const float *x, size_t n, uint32_t ch) {
  for (size_t i = 0; i < n; i++) {
    float lo = x[i * ch], hi = lo, sum = lo;
    for (uint32_t c = 1; c < ch; c++) {
      float v = x[i * ch + c];
      lo = v < lo ? v : lo;
      hi = v > hi ? v : hi;
      sum += v;
    }
    b->peak = -lo > b->peak ? -lo : b->peak;
    b->peak = hi > b->peak ? hi : b->peak;
    /* the mean split by two one-poles: what's under 250 Hz, what's over
     * 4 kHz, the rest between */
    sum /= (float)ch;
    b->z_lo += b->k_lo * (sum - b->z_lo);
    b->z_hi += b->k_hi * (sum - b->z_hi);
    const float low = b->z_lo, high = sum - b->z_hi, mid = sum - low - high;
    b->e[0] += low * low;
    b->e[1] += mid * mid;
    b->e[2] += high * high;
    if (b->in == 0) {
      b->lo = lo;
      b->hi = hi;
    } else {
      b->lo = lo < b->lo ? lo : b->lo;
      b->hi = hi > b->hi ? hi : b->hi;
    }
    if (++b->in == DAW_PEAK_BASE && !peaks_push(b)) {
      return 0;
    }
  }
  b->total += n;
  return 1;
}

/* the last bin closed and the coarser levels made from level 0 */
static int peaks_finish(PEAK_BUILD *b) {
  if (b->in && !peaks_push(b)) {
    return 0;
  }
  DAW_PEAKS *pk = b->pk;
  const uint32_t f = 1u << DAW_PEAK_STEP;
  for (int k = 1; k < DAW_PEAK_LEVELS; k++) {
    const uint64_t n = (pk->n[k - 1] + f - 1) / f;
    pk->v[k] = malloc((size_t)(n ? n : 1) * 2 * sizeof(float));
    pk->e[k] = calloc((size_t)(n ? n : 1), DAW_PEAK_BANDS * sizeof(float));
    if (!pk->v[k] || !pk->e[k]) {
      return 0;
    }
    for (uint64_t i = 0; i < n; i++) {
      const float *s = pk->v[k - 1] + 2 * i * f;
      uint64_t m = pk->n[k - 1] - i * f < f ? pk->n[k - 1] - i * f : f;
      float lo = s[0], hi = s[1];
      for (uint64_t j = 1; j < m; j++) {
        lo = s[2 * j] < lo ? s[2 * j] : lo;
        hi = s[2 * j + 1] > hi ? s[2 * j + 1] : hi;
      }
      pk->v[k][2 * i] = lo;
      pk->v[k][2 * i + 1] = hi;
      for (uint64_t j = 0; j < m; j++) {
        for (int e = 0; e < DAW_PEAK_BANDS; e++) {
          pk->e[k][DAW_PEAK_BANDS * i + (uint64_t)e] +=
              pk->e[k - 1][DAW_PEAK_BANDS * (i * f + j) + (uint64_t)e];
        }
      }
    }
    pk->n[k] = n;
  }
  return 1;
}

DAW_PEAKS *daw_peaks_of(const float *x, uint64_t frames, uint32_t ch,
                        uint32_t rate) {
  PEAK_BUILD b = {.pk = calloc(1, sizeof(DAW_PEAKS))};
  if (!b.pk || !ch) {
    free(b.pk);
    return NULL;
  }
  peaks_rate(&b, rate);
  if (!peaks_add(&b, x, (size_t)frames, ch) || !peaks_finish(&b)) {
    daw_peaks_free(b.pk);
    return NULL;
  }
  return b.pk;
}

/* --- the cache's names ---------------------------------------------------- */

int daw_clip_cache_dir(char *buf, size_t cap) {
  char cache[4000];
  const int n = daw_os_folder(DAW_OS_CACHE, cache, sizeof cache)
                    ? snprintf(buf, cap, "%s/ctui-daw/resampled", cache)
                    : -1;
  return n > 0 && (size_t)n < cap;
}

int daw_clip_cache_path(const char *path, const char *cache, uint32_t rate,
                        char *buf, size_t cap) {
  struct stat st;
  if (stat(path, &st) != 0) {
    return 0;
  }
  /* FNV-1a over the path, the size and the time */
  uint64_t h = 1469598103934665603ull;
  for (const char *c = path; *c; c++) {
    h = (h ^ (unsigned char)*c) * 1099511628211ull;
  }
  struct timespec mt = {0, 0};
  daw_os_mtime(path, &mt);
  const uint64_t more[3] = {(uint64_t)st.st_size, (uint64_t)mt.tv_sec,
                            (uint64_t)mt.tv_nsec};
  for (int i = 0; i < 3; i++) {
    for (int k = 0; k < 8; k++) {
      h = (h ^ ((more[i] >> (8 * k)) & 0xff)) * 1099511628211ull;
    }
  }
  const char *name = strrchr(path, '/');
  name = name ? name + 1 : path;
  const char *dot = strrchr(name, '.');
  int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
  int n = snprintf(buf, cap, "%s/%.*s-%016llx.%u.wav", cache, stem, name,
                   (unsigned long long)h, rate);
  return n > 0 && (size_t)n < cap;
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

/* n more frames read; 0 once cancelled */
static int ctl_step(CTL *c, size_t n) {
  if (!c) {
    return 1;
  }
  c->done += n;
  if (c->progress && c->expect) {
    const uint64_t k = c->done * 1000 / c->expect;
    atomic_store(c->progress, (uint32_t)(k < 999 ? k : 999));
  }
  return !c->cancel || !atomic_load(c->cancel);
}

/* the whole file read for its length and waveform; 0 with the reason in
 * err */
static int scan(const char *path, PEAK_BUILD *b, CTL *ctl, char *err,
                size_t errlen) {
  DAW_AUDIO_INFO in;
  DAW_AUDIO_FILE *f = daw_audio_open(path, &in, err, errlen);
  if (!f) {
    return 0;
  }
  float *x = malloc((size_t)CHUNK * in.channels * sizeof(float));
  int ok = x != NULL;
  size_t got;
  int going = 1;
  while (ok && going && (got = daw_audio_read(f, x, CHUNK)) > 0) {
    ok = peaks_add(b, x, got, in.channels);
    going = ctl_step(ctl, got);
  }
  free(x);
  daw_audio_close(f);
  ok = ok && peaks_finish(b);
  if (!ok) {
    snprintf(err, errlen, "%s: out of memory", path);
  } else if (!going) {
    snprintf(err, errlen, "%s: cancelled", path);
    ok = 0;
  }
  return ok;
}

/* path at its rate into out at rate (the sinc, in pieces: the input's
 * frames each output block reads, kept per channel) as a float WAV,
 * counted into b on the way; 0 with the reason in err */
static int convert(const char *path, const char *out, uint32_t rate,
                   PEAK_BUILD *b, CTL *ctl, char *err, size_t errlen) {
  DAW_AUDIO_INFO in;
  DAW_AUDIO_FILE *f = daw_audio_open(path, &in, err, errlen);
  if (!f) {
    return 0;
  }
  const uint32_t ch = in.channels;
  UDSP_SINC s;
  size_t floats = udsp_sinc_floats(in.rate, rate, UDSP_SINC_ZEROS);
  float *table = floats ? malloc(floats * sizeof(float)) : NULL;
  if (!table || !udsp_sinc_init(&s, in.rate, rate, UDSP_SINC_ZEROS, table)) {
    snprintf(err, errlen, "%s: can't convert %u Hz to %u Hz", path, in.rate,
             rate);
    free(table);
    daw_audio_close(f);
    return 0;
  }
  enum { OUT = 4096 };
  /* the input a block reads, and a chunk read on top of it */
  const size_t cap = (size_t)OUT * s.down / s.up + s.taps + 2 + 2 * CHUNK;
  float *buf[2] = {malloc(cap * sizeof(float)), malloc(cap * sizeof(float))};
  float *raw = malloc((size_t)CHUNK * ch * sizeof(float));
  float *res[2] = {malloc(OUT * sizeof(float)), malloc(OUT * sizeof(float))};
  float *mix = malloc((size_t)OUT * ch * sizeof(float));
  char tmp[4096 + 8];
  snprintf(tmp, sizeof tmp, "%.4096s.tmp", out);
  DAW_WAV_WRITER *w = NULL;
  int ok = buf[0] && buf[1] && raw && res[0] && res[1] && mix;
  if (!ok) {
    snprintf(err, errlen, "%s: out of memory", path);
  } else if (!(w = daw_wav_create_channels(tmp, rate, ch, DAW_WAV_FLOAT, err,
                                           errlen))) {
    ok = 0;
  }
  int64_t base = 0; /* the input frame buf[c][0] holds */
  size_t have = 0;
  int eof = 0;
  uint64_t o = 0, end = UINT64_MAX;
  while (ok && o < end) {
    int64_t lo, hi;
    udsp_sinc_span(&s, o, OUT, &lo, &hi);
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
      if (room == 0) { /* can't be: a block's span and a chunk fit */
        snprintf(err, errlen, "%s: the window overflowed", path);
        ok = 0;
        break;
      }
      size_t got = daw_audio_read(f, raw, room);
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
      end = udsp_sinc_length(&s, (uint64_t)base + have);
      if (o >= end) {
        break;
      }
    }
    size_t n = end - o < OUT ? (size_t)(end - o) : OUT;
    for (uint32_t c = 0; c < ch; c++) {
      udsp_sinc_run(&s, buf[c], base, have, o, res[c], n);
    }
    for (size_t i = 0; i < n; i++) {
      for (uint32_t c = 0; c < ch; c++) {
        mix[i * ch + c] = res[c][i];
      }
    }
    ok = daw_wav_write(w, mix, n) && peaks_add(b, mix, n, ch);
    if (!ok) {
      snprintf(err, errlen, "%s: can't write", tmp);
    }
    o += n;
  }
  if (w && !daw_wav_close(w) && ok) {
    snprintf(err, errlen, "%s: can't write", tmp);
    ok = 0;
  }
  if (ok && !peaks_finish(b)) {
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
  daw_audio_close(f);
  return ok;
}

/* --- the sample ----------------------------------------------------------- */

static DAW_SAMPLE *in_project(DAW_PROJECT *p, const char *path) {
  for (size_t i = 0; i < p->n_samples; i++) {
    if (p->samples[i]->path && !p->samples[i]->missing &&
        !strcmp(p->samples[i]->path, path)) {
      return p->samples[i];
    }
  }
  return NULL;
}

DAW_SAMPLE *daw_clip_sample(DAW_PROJECT *p, const char *path, const char *cache,
                            uint64_t head, char *err, size_t errlen) {
  DAW_AUDIO_INFO in;
  DAW_AUDIO_FILE *f = daw_audio_open(path, &in, err, errlen);
  if (!f) {
    return NULL;
  }
  daw_audio_close(f);
  char conv[4096];
  const char *use = path;
  if (in.rate != p->rate) {
    if (!daw_clip_cache_path(path, cache, p->rate, conv, sizeof conv)) {
      snprintf(err, errlen, "%s: can't name its copy in %s", path, cache);
      return NULL;
    }
    use = conv;
  }
  DAW_SAMPLE *s = in_project(p, use);
  if (s && s->peaks && s->total) {
    return s;
  }
  PEAK_BUILD b = {.pk = calloc(1, sizeof(DAW_PEAKS))};
  if (!b.pk) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  peaks_rate(&b, p->rate);
  struct stat st;
  int ok;
  if (use == path || stat(use, &st) == 0) {
    ok =
        scan(use, &b, NULL, err, errlen); /* at the rate, or converted before */
  } else {
    ok = daw_file_mkdirs(cache);
    if (!ok) {
      snprintf(err, errlen, "%s: can't make it", cache);
    } else {
      ok = convert(path, use, p->rate, &b, NULL, err, errlen);
    }
  }
  if (ok && !s) {
    s = daw_sample_load(p, use, head, err, errlen);
    ok = s != NULL;
  }
  if (!ok) {
    daw_peaks_free(b.pk);
    return NULL;
  }
  daw_peaks_free(s->peaks);
  s->peaks = b.pk;
  s->total = b.total;
  s->peak = b.peak;
  return s;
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

static char *dup_str(const char *s) {
  size_t n = strlen(s) + 1;
  char *d = malloc(n);
  if (d) {
    memcpy(d, s, n);
  }
  return d;
}

DAW_SAMPLE *daw_clip_placeholder(DAW_PROJECT *p, const char *path,
                                 const char *cache, uint64_t head,
                                 DAW_CLIP_LOAD **job, char *err,
                                 size_t errlen) {
  *job = NULL;
  DAW_AUDIO_INFO in;
  DAW_AUDIO_FILE *f = daw_audio_open(path, &in, err, errlen);
  if (!f) {
    return NULL;
  }
  daw_audio_close(f);
  char conv[4096];
  const char *use = path;
  if (in.rate != p->rate) {
    if (!daw_clip_cache_path(path, cache, p->rate, conv, sizeof conv)) {
      snprintf(err, errlen, "%s: can't name its copy in %s", path, cache);
      return NULL;
    }
    use = conv;
  }
  DAW_SAMPLE *s = in_project(p, use);
  if (s && (s->loading || (s->peaks && s->total))) {
    return s; /* read already, or being read */
  }
  /* the length the header gives (exact for PCM), at p's rate */
  uint64_t frames = (uint64_t)(in.seconds * in.rate + 0.5);
  if (in.rate != p->rate && in.rate) {
    /* udsp_sinc_length's, without its table: up / down the rates over
     * their gcd */
    uint32_t a = in.rate, b = p->rate;
    while (b) {
      const uint32_t r = a % b;
      a = b;
      b = r;
    }
    const UDSP_SINC sc = {.up = p->rate / a, .down = in.rate / a};
    frames = udsp_sinc_length(&sc, frames);
  }
  DAW_CLIP_LOAD *j = calloc(1, sizeof(*j));
  if (j) {
    j->path = dup_str(path);
    j->use = dup_str(use);
    j->cache = dup_str(cache);
    j->b.pk = calloc(1, sizeof(DAW_PEAKS));
  }
  if (!j || !j->path || !j->use || !j->cache || !j->b.pk || !frames) {
    snprintf(err, errlen, frames ? "out of memory" : "%s: no length", path);
    daw_clip_load_free(j);
    return NULL;
  }
  j->rate = p->rate;
  peaks_rate(&j->b, p->rate);
  j->head = head;
  j->convert = use != path;
  if (!s) {
    s = daw_sample_add(p, use, NULL, 0, p->rate, in.channels);
    if (!s) {
      snprintf(err, errlen, "out of memory");
      daw_clip_load_free(j);
      return NULL;
    }
  }
  s->loading = 1;
  s->total = frames;
  j->ph = s;
  *job = j;
  return s;
}

int daw_clip_load_run(DAW_CLIP_LOAD *j, _Atomic int *cancel,
                      _Atomic uint32_t *progress) {
  DAW_AUDIO_INFO in;
  DAW_AUDIO_FILE *f = daw_audio_open(j->path, &in, j->err, sizeof j->err);
  if (!f) {
    return 0;
  }
  daw_audio_close(f);
  CTL ctl = {cancel, progress, (uint64_t)(in.seconds * in.rate + 0.5), 0};
  struct stat st;
  int ok;
  if (!j->convert || stat(j->use, &st) == 0) {
    ok = scan(j->use, &j->b, &ctl, j->err, sizeof j->err);
  } else if (!daw_file_mkdirs(j->cache)) {
    snprintf(j->err, sizeof j->err, "%s: can't make it", j->cache);
    ok = 0;
  } else {
    ok = convert(j->path, j->use, j->rate, &j->b, &ctl, j->err, sizeof j->err);
  }
  float *frames = NULL;
  uint64_t n = 0;
  int complete = 0;
  if (ok) {
    ok = daw_audio_load(j->use, j->head, &frames, &n, &complete, &in, j->err,
                        sizeof j->err);
  }
  if (ok && !complete && in.has_loop && in.loop_end > in.loop_start) {
    free(frames); /* a loop goes round in memory: the whole of it */
    frames = NULL;
    ok = daw_audio_load(j->use, 0, &frames, &n, &complete, &in, j->err,
                        sizeof j->err);
  }
  if (ok) {
    j->got.frames = frames;
    j->got.frame_count = n > UINT32_MAX ? UINT32_MAX : (uint32_t)n;
    j->got.channels = in.channels;
    j->got.streamed = !complete;
    j->got.has_root = in.has_root;
    j->got.root = in.root_note;
    j->got.has_loop = in.has_loop && in.loop_end > in.loop_start;
    j->got.loop_start = in.loop_start;
    j->got.loop_end = in.loop_end;
  }
  j->ok = ok;
  return ok;
}

int daw_clip_load_apply(DAW_CLIP_LOAD *j) {
  DAW_SAMPLE *s = j->ph;
  if (!j->ok) {
    return 0; /* left loading: silent */
  }
  free(s->frames);
  s->frames = j->got.frames;
  j->got.frames = NULL;
  s->frame_count = j->got.frame_count;
  s->channels = j->got.channels;
  s->streamed = j->got.streamed;
  s->has_root = j->got.has_root;
  s->root = j->got.root;
  s->has_loop = j->got.has_loop;
  s->loop_start = j->got.loop_start;
  s->loop_end = j->got.loop_end;
  daw_peaks_free(s->peaks);
  s->peaks = j->b.pk;
  j->b.pk = NULL;
  s->total = j->b.total;
  s->peak = j->b.peak;
  s->loading = 0;
  return 1;
}

DAW_SAMPLE *daw_clip_load_sample(const DAW_CLIP_LOAD *j) { return j->ph; }

const char *daw_clip_load_error(const DAW_CLIP_LOAD *j) { return j->err; }

void daw_clip_load_free(DAW_CLIP_LOAD *j) {
  if (!j) {
    return;
  }
  free(j->got.frames);
  daw_peaks_free(j->b.pk);
  free(j->path);
  free(j->use);
  free(j->cache);
  free(j);
}
