#include "export.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "analysis/r128.h"
#include "engine/render.h"
#include "io/wav.h"
#include "offline/dither.h"
#include "offline/sinc.h"
#include "version.h"

/* frames a step renders at most, the outputs the resampler makes at a
 * time */
#define CHUNK 4096
#define RES_CHUNK 256

/* a file: the master's (track -1) or a track's stem; what pass 1
 * measured, the gain it gets; the resampler's input so far (a channel
 * each, from frame hist_first) and the outputs made */
typedef struct {
  char path[4400];
  char part[4440]; /* where it's written until it's whole (daw_wav_part) */
  int track;
  DAW_WAV_WRITER *w;
  UDSP_R128 *loud;
  float peak, gain_db;
  int capped;
  UDSP_DITHER dither;
  float *hist[2];
  size_t hist_n, hist_cap;
  int64_t hist_first;
  uint64_t out_next;
} OUT;

struct DAW_EXPORT {
  const DAW_PROJECT *p;
  DAW_EXPORT_SET set;
  const struct DAW_HOST *host;
  DAW_RENDER r;
  int rendering;
  int pass, passes; /* 0 measuring (when normalizing), the last writing */
  int done;
  OUT *out;
  size_t n_out;
  int64_t start, end, pos; /* frames of the song */
  uint64_t in_total;       /* this pass's input frames */
  float *buf;              /* CHUNK frames, the master's */
  float **stems;           /* by track: CHUNK frames each */
  size_t n_stems;
  int resample;
  UDSP_SINC sinc;
  float *table;
  float *res[2], *frames; /* RES_CHUNK outputs: a channel each, then both */
  float *gained;          /* CHUNK frames: a block with its gain, dithered */
};

void daw_export_defaults(DAW_EXPORT_SET *set, const char *path) {
  memset(set, 0, sizeof *set);
  set->tail_ms = 1000;
  set->file = DAW_EXPORT_WAV;
  set->bits = 24;
  set->dither = 1;
  set->target = -14.0f;
  snprintf(set->path, sizeof set->path, "%s", path);
}

/* a stem's path: the master's without its extension, the track's number
 * and name ("/" and control characters as "-"), the extension */
static void stem_path(char *out, size_t cap, const char *master,
                      const DAW_PROJECT *p, int i, const char *ext) {
  char base[4096], name[300];
  snprintf(base, sizeof base, "%s", master);
  char *dot = strrchr(base, '.'), *slash = strrchr(base, '/');
  if (dot && (!slash || dot > slash)) {
    *dot = '\0';
  }
  const int r = daw_return_order(p, i);
  if (r >= 0) {
    snprintf(name, sizeof name, "%c %s", 'A' + r, p->tracks[i]->name);
  } else {
    snprintf(name, sizeof name, "%s", p->tracks[i]->name);
  }
  for (char *c = name; *c; c++) {
    if (*c == '/' || (unsigned char)*c < 0x20) {
      *c = '-';
    }
  }
  snprintf(out, cap, "%s %02d %s%s", base, i + 1, name, ext);
}

static int open_render(DAW_EXPORT *x, char *err, size_t errlen) {
  if (!daw_render_open_host(&x->r, x->p, x->set.tail_ms, x->host, err,
                            errlen)) {
    return 0;
  }
  x->rendering = 1;
  daw_render_range(&x->r, x->start, x->end);
  x->pos = x->start;
  x->in_total = 0;
  for (size_t k = 0; k < x->n_out; k++) {
    OUT *o = &x->out[k];
    o->hist_n = 0;
    o->hist_first = 0;
    o->out_next = 0;
    udsp_dither_init(&o->dither, 0x9e3779b9u + (uint32_t)k);
  }
  return 1;
}

static int open_writers(DAW_EXPORT *x, char *err, size_t errlen) {
  const DAW_WAV_FORMAT fmt = x->set.bits == 32   ? DAW_WAV_FLOAT
                             : x->set.bits == 24 ? DAW_WAV_PCM24
                                                 : DAW_WAV_PCM16;
  const uint32_t rate = x->set.rate ? x->set.rate : x->p->rate;
  for (size_t k = 0; k < x->n_out; k++) {
    OUT *o = &x->out[k];
    daw_wav_part(o->path, o->part, sizeof o->part);
    o->w = daw_wav_create_file(o->part, rate, 2, fmt,
                               x->set.file == DAW_EXPORT_FLAC, err, errlen);
    if (!o->w) {
      return 0;
    }
    /* a stem's title its track's name, the rest the song's */
    const DAW_PROJECT *p = x->p;
    if (!daw_wav_tags(o->w, p->info,
                      o->track >= 0 ? p->tracks[o->track]->name : NULL,
                      "ctui-daw " DAW_VERSION)) {
      snprintf(err, errlen, "%s: the tags refused", o->path);
      return 0;
    }
  }
  return 1;
}

void daw_export_close(DAW_EXPORT *x) {
  if (!x) {
    return;
  }
  for (size_t k = 0; x->out && k < x->n_out; k++) {
    OUT *o = &x->out[k];
    if (o->w) {
      daw_wav_close(o->w);
      o->w = NULL;
      if (strcmp(o->part, o->path)) {
        unlink(o->part); /* an unfinished file: gone, what path held stands */
      }
    }
    free(o->loud);
    free(o->hist[0]);
    free(o->hist[1]);
  }
  if (x->rendering) {
    daw_render_close(&x->r);
  }
  for (size_t i = 0; x->stems && i < x->n_stems; i++) {
    free(x->stems[i]);
  }
  free(x->stems);
  free(x->out);
  free(x->buf);
  free(x->table);
  free(x->res[0]);
  free(x->res[1]);
  free(x->frames);
  free(x->gained);
  free(x);
}

int daw_export_taken(const DAW_PROJECT *p, const DAW_EXPORT_SET *set,
                     char *found, size_t cap) {
  struct stat st;
  const char *ext = set->file == DAW_EXPORT_FLAC ? ".flac" : ".wav";
  snprintf(found, cap, "%s", set->path);
  int n = !stat(found, &st);
  const size_t tracks =
      p->n_tracks < DAW_RENDER_STEMS ? p->n_tracks : DAW_RENDER_STEMS;
  for (size_t i = 0; set->stems && i < tracks; i++) {
    char stem[4400];
    stem_path(stem, sizeof stem, set->path, p, (int)i, ext);
    if (!stat(stem, &st)) {
      if (!n) {
        snprintf(found, cap, "%s", stem);
      }
      n++;
    }
  }
  return n;
}

DAW_EXPORT *daw_export_open(const DAW_PROJECT *p, const DAW_EXPORT_SET *set,
                            const struct DAW_HOST *host, char *err,
                            size_t errlen) {
  if (set->bits != 16 && set->bits != 24 && set->bits != 32) {
    snprintf(err, errlen, "%d bits: 16, 24 or 32 (float)", set->bits);
    return NULL;
  }
  if (set->file == DAW_EXPORT_FLAC && set->bits == 32) {
    snprintf(err, errlen, "FLAC has no float samples: 16 or 24 bits");
    return NULL;
  }
  DAW_EXPORT *x = calloc(1, sizeof *x);
  if (!x) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  x->p = p;
  x->set = *set;
  x->host = host;
  x->passes = set->norm == DAW_NORM_OFF ? 1 : 2;
  x->pass = 0;
  /* the range in frames: the brace's, or the song to its end and tail */
  x->start = set->to > set->from && set->from > 0
                 ? daw_tempo_map_frame(&p->tempo, set->from)
                 : 0;
  x->end =
      set->to > set->from ? daw_tempo_map_frame(&p->tempo, set->to) : INT64_MAX;
  const char *ext = set->file == DAW_EXPORT_FLAC ? ".flac" : ".wav";
  const size_t tracks =
      p->n_tracks < DAW_RENDER_STEMS ? p->n_tracks : DAW_RENDER_STEMS;
  x->n_out = 1 + (set->stems ? tracks : 0);
  x->out = calloc(x->n_out, sizeof *x->out);
  x->buf = malloc(CHUNK * 2 * sizeof(float));
  x->gained = malloc(CHUNK * 2 * sizeof(float));
  if (!x->out || !x->buf || !x->gained) {
    snprintf(err, errlen, "out of memory");
    daw_export_close(x);
    return NULL;
  }
  x->out[0].track = -1;
  snprintf(x->out[0].path, sizeof x->out[0].path, "%s", set->path);
  if (set->stems) {
    x->n_stems = tracks;
    x->stems = calloc(tracks ? tracks : 1, sizeof *x->stems);
    for (size_t i = 0; x->stems && i < tracks; i++) {
      x->stems[i] = malloc(CHUNK * 2 * sizeof(float));
      x->out[1 + i].track = (int)i;
      stem_path(x->out[1 + i].path, sizeof x->out[1 + i].path, set->path, p,
                (int)i, ext);
    }
    for (size_t i = 0; i < tracks; i++) {
      if (!x->stems || !x->stems[i]) {
        snprintf(err, errlen, "out of memory"); /* the rest freed by close */
        daw_export_close(x);
        return NULL;
      }
    }
  }
  for (size_t k = 0; k < x->n_out && x->passes == 2; k++) {
    x->out[k].loud = malloc(sizeof(UDSP_R128));
    if (!x->out[k].loud) {
      snprintf(err, errlen, "out of memory");
      daw_export_close(x);
      return NULL;
    }
  }
  const uint32_t rate = set->rate ? set->rate : p->rate;
  x->resample = rate != p->rate;
  if (x->resample) {
    const size_t floats = udsp_sinc_floats(p->rate, rate, UDSP_SINC_ZEROS);
    x->table = floats ? malloc(floats * sizeof(float)) : NULL;
    x->res[0] = malloc(RES_CHUNK * sizeof(float));
    x->res[1] = malloc(RES_CHUNK * sizeof(float));
    x->frames = malloc(RES_CHUNK * 2 * sizeof(float));
    if (!x->table || !x->res[0] || !x->res[1] || !x->frames ||
        !udsp_sinc_init(&x->sinc, p->rate, rate, UDSP_SINC_ZEROS, x->table)) {
      snprintf(err, errlen, floats ? "out of memory" : "%u Hz: not a rate",
               rate);
      daw_export_close(x);
      return NULL;
    }
  }
  for (size_t k = 0; k < x->n_out && x->passes == 2; k++) {
    udsp_r128_init(x->out[k].loud, (int)rate, 2);
  }
  if (!open_render(x, err, errlen) ||
      (x->passes == 1 && !open_writers(x, err, errlen))) {
    daw_export_close(x);
    return NULL;
  }
  x->end = x->r.end; /* where it stops: no later than the song and tail */
  return x;
}

/* n frames of a file's output (at the export's rate): measured, or
 * written with its gain (dithered) */
static int put(DAW_EXPORT *x, OUT *o, const float *frames, size_t n) {
  const int measuring = x->pass < x->passes - 1;
  if (measuring) {
    for (size_t i = 0; i < n * 2; i++) {
      const float a = fabsf(frames[i]);
      o->peak = a > o->peak ? a : o->peak;
    }
    udsp_r128_add(o->loud, frames, n);
    return 1;
  }
  const float g = powf(10.0f, o->gain_db / 20.0f);
  for (size_t done = 0; done < n;) {
    const size_t k = n - done < CHUNK ? n - done : CHUNK;
    for (size_t i = 0; i < k * 2; i++) {
      x->gained[i] = frames[done * 2 + i] * g;
    }
    if (x->set.dither && x->set.bits < 32) {
      udsp_dither_tpdf(&o->dither, x->gained, k * 2, x->set.bits);
    }
    if (!daw_wav_write(o->w, x->gained, k)) {
      return 0;
    }
    done += k;
  }
  return 1;
}

/* a file's input (at the project's rate), through the resampler when the
 * rates differ; final: the input's end (the last outputs made) */
static int feed(DAW_EXPORT *x, OUT *o, const float *in, size_t n, int final) {
  if (!x->resample) {
    return put(x, o, in, n);
  }
  if (o->hist_n + n > o->hist_cap) {
    const size_t cap = (o->hist_n + n) * 2;
    for (int c = 0; c < 2; c++) {
      float *a = realloc(o->hist[c], cap * sizeof(float));
      if (!a) {
        return 0;
      }
      o->hist[c] = a;
    }
    o->hist_cap = cap;
  }
  for (size_t i = 0; i < n; i++) {
    o->hist[0][o->hist_n + i] = in[2 * i];
    o->hist[1][o->hist_n + i] = in[2 * i + 1];
  }
  o->hist_n += n;
  const int64_t have = o->hist_first + (int64_t)o->hist_n;
  const uint64_t total = udsp_sinc_length(&x->sinc, (uint64_t)have);
  for (;;) {
    size_t k = RES_CHUNK;
    if (final) {
      if (o->out_next >= total) {
        break;
      }
      k = total - o->out_next < k ? (size_t)(total - o->out_next) : k;
    } else {
      int64_t lo, hi;
      udsp_sinc_span(&x->sinc, o->out_next, k, &lo, &hi);
      if (hi > have) {
        break; /* the next outputs read input not here yet */
      }
    }
    for (int c = 0; c < 2; c++) {
      udsp_sinc_run(&x->sinc, o->hist[c], o->hist_first, o->hist_n, o->out_next,
                    x->res[c], k);
    }
    for (size_t i = 0; i < k; i++) {
      x->frames[2 * i] = x->res[0][i];
      x->frames[2 * i + 1] = x->res[1][i];
    }
    if (!put(x, o, x->frames, k)) {
      return 0;
    }
    o->out_next += k;
  }
  /* the input the next outputs no longer read: dropped */
  int64_t lo, hi;
  udsp_sinc_span(&x->sinc, o->out_next, 1, &lo, &hi);
  const int64_t drop = lo - o->hist_first;
  if (drop > 0 && (size_t)drop <= o->hist_n) {
    for (int c = 0; c < 2; c++) {
      memmove(o->hist[c], o->hist[c] + drop,
              (o->hist_n - (size_t)drop) * sizeof(float));
    }
    o->hist_n -= (size_t)drop;
    o->hist_first = lo;
  }
  return 1;
}

/* the measuring pass done: each file's gain */
static void gains(DAW_EXPORT *x) {
  for (size_t k = 0; k < x->n_out; k++) {
    OUT *o = &x->out[k];
    const double peak_db = o->peak > 0.0f ? 20.0 * log10(o->peak) : -HUGE_VAL;
    double g = 0.0;
    if (x->set.norm == DAW_NORM_PEAK && o->peak > 0.0f) {
      g = x->set.target - peak_db;
    } else if (x->set.norm == DAW_NORM_LUFS) {
      const double lufs = udsp_r128_integrated(&o->loud->hist);
      g = isfinite(lufs) ? x->set.target - lufs : 0.0;
      if (o->peak > 0.0f && peak_db + g > 0.0) {
        g = -peak_db; /* held under 0 dBFS */
        o->capped = 1;
      }
    }
    o->gain_db = (float)g;
  }
}

int daw_export_step(DAW_EXPORT *x, size_t frames, char *err, size_t errlen) {
  if (x->done) {
    return 0;
  }
  size_t n = frames < CHUNK ? frames : CHUNK;
  n = daw_render_next_stems(&x->r, x->buf, x->stems, x->n_stems, n);
  for (size_t k = 0; k < x->n_out; k++) {
    OUT *o = &x->out[k];
    if (!feed(x, o, o->track < 0 ? x->buf : x->stems[o->track], n, !n)) {
      snprintf(err, errlen, "%s: write failed", o->path);
      return -1;
    }
  }
  x->pos += (int64_t)n;
  x->in_total += n;
  if (n) {
    return 1;
  }
  /* the pass's end */
  daw_render_close(&x->r);
  x->rendering = 0;
  if (x->pass < x->passes - 1) {
    gains(x);
    x->pass++;
    if (!open_render(x, err, errlen) || !open_writers(x, err, errlen)) {
      return -1;
    }
    return 1;
  }
  /* all closed first: a file that failed leaves every path as it was */
  int ok = 1;
  for (size_t k = 0; k < x->n_out; k++) {
    OUT *o = &x->out[k];
    if (!daw_wav_close(o->w) && ok) {
      snprintf(err, errlen, "%s: write failed", o->path);
      ok = 0;
    }
    o->w = NULL;
  }
  for (size_t k = 0; k < x->n_out; k++) {
    OUT *o = &x->out[k];
    if (!ok) {
      if (strcmp(o->part, o->path)) {
        unlink(o->part);
      }
    } else if (!daw_wav_commit(o->part, o->path, err, errlen)) {
      ok = 0;
    }
  }
  if (!ok) {
    return -1;
  }
  x->done = 1;
  return 0;
}

double daw_export_progress(const DAW_EXPORT *x) {
  if (x->done) {
    return 1.0;
  }
  const double len = (double)(x->end - x->start);
  const double in = len > 0.0 ? (double)(x->pos - x->start) / len : 1.0;
  return (x->pass + (in > 1.0 ? 1.0 : in)) / x->passes;
}

size_t daw_export_count(const DAW_EXPORT *x) { return x->n_out; }

const char *daw_export_file(const DAW_EXPORT *x, size_t n) {
  return n < x->n_out ? x->out[n].path : NULL;
}

float daw_export_gain(const DAW_EXPORT *x, size_t n, int *capped) {
  if (capped) {
    *capped = n < x->n_out && x->out[n].capped;
  }
  return n < x->n_out ? x->out[n].gain_db : 0.0f;
}

static int chain_sends(const DAW_CHAIN *c) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    if (d->type->sends_midi && !d->bypass &&
        (d->port || (d->type->takes_audio && d->audio_in.source))) {
      return 1;
    }
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      if (chain_sends(daw_rack_inner(d, k))) {
        return 1;
      }
    }
  }
  return 0;
}

int daw_export_track_hardware(const DAW_PROJECT *p, size_t i) {
  if (chain_sends(&p->tracks[i]->chain)) {
    return 1;
  }
  for (size_t k = i + 1; k < p->n_tracks; k++) {
    if (p->tracks[k]->parent == (int)i && daw_export_track_hardware(p, k)) {
      return 1;
    }
  }
  return 0;
}

size_t daw_export_hardware(const DAW_PROJECT *p, char *buf, size_t cap) {
  size_t n = 0, at = 0;
  if (cap) {
    buf[0] = '\0';
  }
  for (size_t i = 0; i < p->n_tracks; i++) {
    if (!chain_sends(&p->tracks[i]->chain)) {
      continue;
    }
    const int w = snprintf(buf + at, cap > at ? cap - at : 0, "%s%s",
                           n ? ", " : "", p->tracks[i]->name);
    at += w > 0 ? (size_t)w : 0;
    at = at < cap ? at : cap;
    n++;
  }
  return n;
}
