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
                      const DAW_PROJECT *project, int i, const char *ext) {
  char base[4096];
  char name[300];
  snprintf(base, sizeof base, "%s", master);
  char *dot = strrchr(base, '.');
  char *slash = strrchr(base, '/');

  if (dot && (!slash || dot > slash)) {
    *dot = '\0';
  }

  const int ret = daw_return_order(project, i);
  if (ret >= 0) {
    snprintf(name, sizeof name, "%c %s", 'A' + ret, project->tracks[i]->name);
  }

  else {
    snprintf(name, sizeof name, "%s", project->tracks[i]->name);
  }

  for (char *c = name; *c; c++) {
    if (*c == '/' || (unsigned char)*c < 0x20) {
      *c = '-';
    }
  }

  snprintf(out, cap, "%s %02d %s%s", base, i + 1, name, ext);
}

static int open_render(DAW_EXPORT *export, char *err, size_t errlen) {
  if (!daw_render_open_host(&export->r, export->p, export->set.tail_ms,
                            export->host, err, errlen)) {
    return 0;
  }

  export->rendering = 1;
  daw_render_range(&export->r, export->start, export->end);
  export->pos = export->start;
  export->in_total = 0;

  for (size_t k = 0; k < export->n_out; k++) {
    OUT *output = &export->out[k];
    output->hist_n = 0;
    output->hist_first = 0;
    output->out_next = 0;
    udsp_dither_init(&output->dither, 0x9e3779b9u + (uint32_t)k);
  }

  return 1;
}

static int open_writers(DAW_EXPORT *export, char *err, size_t errlen) {
  const DAW_WAV_FORMAT fmt = export->set.bits == 32   ? DAW_WAV_FLOAT
                             : export->set.bits == 24 ? DAW_WAV_PCM24
                                                      : DAW_WAV_PCM16;
  const uint32_t rate = export->set.rate ? export->set.rate : export->p->rate;

  for (size_t k = 0; k < export->n_out; k++) {
    OUT *output = &export->out[k];
    daw_wav_part(output->path, output->part, sizeof output->part);
    output->w =
        daw_wav_create_file(output->part, rate, 2, fmt,
                            export->set.file == DAW_EXPORT_FLAC, err, errlen);

    if (!output->w) {
      return 0;
    }

    /* a stem's title its track's name, the rest the song's */
    const DAW_PROJECT *project = export->p;
    if (!daw_wav_tags(output->w, project->info,
                      output->track >= 0 ? project->tracks[output->track]->name
                                         : NULL,
                      "ctui-daw " DAW_VERSION)) {
      snprintf(err, errlen, "%s: the tags refused", output->path);
      return 0;
    }
  }

  return 1;
}

void daw_export_close(DAW_EXPORT *export) {
  if (!export) {
    return;
  }

  for (size_t k = 0; export->out && k < export->n_out; k++) {
    OUT *output = &export->out[k];
    if (output->w) {
      daw_wav_close(output->w);
      output->w = NULL;

      if (strcmp(output->part, output->path)) {
        unlink(
            output->part); /* an unfinished file: gone, what path held stands */
      }
    }

    free(output->loud);
    free(output->hist[0]);
    free(output->hist[1]);
  }

  if (export->rendering) {
    daw_render_close(&export->r);
  }

  for (size_t i = 0; export->stems && i < export->n_stems; i++) {
    free(export->stems[i]);
  }

  free(export->stems);
  free(export->out);
  free(export->buf);
  free(export->table);
  free(export->res[0]);
  free(export->res[1]);
  free(export->frames);
  free(export->gained);
  free(export);
}

int daw_export_taken(const DAW_PROJECT *project, const DAW_EXPORT_SET *set,
                     char *found, size_t cap) {
  struct stat file_info;
  const char *ext = set->file == DAW_EXPORT_FLAC ? ".flac" : ".wav";
  snprintf(found, cap, "%s", set->path);
  int number = !stat(found, &file_info);
  const size_t tracks = project->n_tracks < DAW_RENDER_STEMS ? project->n_tracks
                                                             : DAW_RENDER_STEMS;

  for (size_t i = 0; set->stems && i < tracks; i++) {
    char stem[4400];
    stem_path(stem, sizeof stem, set->path, project, (int)i, ext);

    if (!stat(stem, &file_info)) {
      if (!number) {
        snprintf(found, cap, "%s", stem);
      }

      number++;
    }
  }

  return number;
}

DAW_EXPORT *daw_export_open(const DAW_PROJECT *project,
                            const DAW_EXPORT_SET *set,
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

  DAW_EXPORT *export = calloc(1, sizeof *export);
  if (!export) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }

  export->p = project;
  export->set = *set;
  export->host = host;
  export->passes = set->norm == DAW_NORM_OFF ? 1 : 2;
  export->pass = 0;
  /* the range in frames: the brace's, or the song to its end and tail */
  export->start = set->to > set->from && set->from > 0
                      ? daw_tempo_map_frame(&project->tempo, set->from)
                      : 0;
  export->end = set->to > set->from
                    ? daw_tempo_map_frame(&project->tempo, set->to)
                    : INT64_MAX;
  const char *ext = set->file == DAW_EXPORT_FLAC ? ".flac" : ".wav";
  const size_t tracks = project->n_tracks < DAW_RENDER_STEMS ? project->n_tracks
                                                             : DAW_RENDER_STEMS;

  export->n_out = 1 + (set->stems ? tracks : 0);
  export->out = calloc(export->n_out, sizeof *export->out);
  export->buf = malloc(CHUNK * 2 * sizeof(float));
  export->gained = malloc(CHUNK * 2 * sizeof(float));

  if (!export->out || !export->buf || !export->gained) {
    snprintf(err, errlen, "out of memory");
    daw_export_close(export);
    return NULL;
  }

  export->out[0].track = -1;
  snprintf(export->out[0].path, sizeof export->out[0].path, "%s", set->path);

  if (set->stems) {
    export->n_stems = tracks;
    export->stems = calloc(tracks ? tracks : 1, sizeof *export->stems);

    for (size_t i = 0; export->stems && i < tracks; i++) {
      export->stems[i] = malloc(CHUNK * 2 * sizeof(float));
      export->out[1 + i].track = (int)i;
      stem_path(export->out[1 + i].path, sizeof export->out[1 + i].path,
                set->path, project, (int)i, ext);
    }

    for (size_t i = 0; i < tracks; i++) {
      if (!export->stems || !export->stems[i]) {
        snprintf(err, errlen, "out of memory"); /* the rest freed by close */
        daw_export_close(export);
        return NULL;
      }
    }
  }

  for (size_t k = 0; k < export->n_out && export->passes == 2; k++) {
    export->out[k].loud = malloc(sizeof(UDSP_R128));
    if (!export->out[k].loud) {
      snprintf(err, errlen, "out of memory");
      daw_export_close(export);
      return NULL;
    }
  }

  const uint32_t rate = set->rate ? set->rate : project->rate;
  export->resample = rate != project->rate;

  if (export->resample) {
    const size_t floats =
        udsp_sinc_floats(project->rate, rate, UDSP_SINC_ZEROS);
    export->table = floats ? malloc(floats * sizeof(float)) : NULL;
    export->res[0] = malloc(RES_CHUNK * sizeof(float));
    export->res[1] = malloc(RES_CHUNK * sizeof(float));
    export->frames = malloc(RES_CHUNK * 2 * sizeof(float));

    if (!export->table || !export->res[0] || !export->res[1] ||
        !export->frames ||
        !udsp_sinc_init(&export->sinc, project->rate, rate, UDSP_SINC_ZEROS,
                        export->table)) {
      snprintf(err, errlen, floats ? "out of memory" : "%u Hz: not a rate",
               rate);
      daw_export_close(export);
      return NULL;
    }
  }

  for (size_t k = 0; k < export->n_out && export->passes == 2; k++) {
    udsp_r128_init(export->out[k].loud, (int)rate, 2);
  }

  if (!open_render(export, err, errlen) ||
      (export->passes == 1 && !open_writers(export, err, errlen))) {
    daw_export_close(export);
    return NULL;
  }

  export->end =
      export->r.end; /* where it stops: no later than the song and tail */
  return export;
}

/* `n_frames` frames of a file's output (at the export's rate): measured, or
 * written with its gain (dithered) */
static int put(DAW_EXPORT *export, OUT *output, const float *frames,
               size_t n_frames) {
  const int measuring = export->pass < export->passes - 1;
  if (measuring) {
    for (size_t i = 0; i < n_frames * 2; i++) {
      const float a = fabsf(frames[i]);
      output->peak = a > output->peak ? a : output->peak;
    }

    udsp_r128_add(output->loud, frames, n_frames);
    return 1;
  }

  const float gain = powf(10.0f, output->gain_db / 20.0f);
  for (size_t done = 0; done < n_frames;) {
    const size_t part = n_frames - done < CHUNK ? n_frames - done : CHUNK;
    for (size_t i = 0; i < part * 2; i++) {
      export->gained[i] = frames[done * 2 + i] * gain;
    }

    if (export->set.dither && export->set.bits < 32) {
      udsp_dither_tpdf(&output->dither, export->gained, part * 2,
                       export->set.bits);
    }

    if (!daw_wav_write(output->w, export->gained, part)) {
      return 0;
    }

    done += part;
  }

  return 1;
}

/* a file's input (at the project's rate), through the resampler when the
 * rates differ; final: the input's end (the last outputs made) */
static int feed(DAW_EXPORT *export, OUT *output, const float *in,
                size_t n_frames, int final) {
  if (!export->resample) {
    return put(export, output, in, n_frames);
  }

  if (output->hist_n + n_frames > output->hist_cap) {
    const size_t cap = (output->hist_n + n_frames) * 2;
    for (int c = 0; c < 2; c++) {
      float *a = realloc(output->hist[c], cap * sizeof(float));
      if (!a) {
        return 0;
      }

      output->hist[c] = a;
    }

    output->hist_cap = cap;
  }

  for (size_t i = 0; i < n_frames; i++) {
    output->hist[0][output->hist_n + i] = in[2 * i];
    output->hist[1][output->hist_n + i] = in[2 * i + 1];
  }

  output->hist_n += n_frames;
  const int64_t have = output->hist_first + (int64_t)output->hist_n;
  const uint64_t total = udsp_sinc_length(&export->sinc, (uint64_t)have);

  for (;;) {
    size_t idx = RES_CHUNK;
    if (final) {
      if (output->out_next >= total) {
        break;
      }

      idx = total - output->out_next < idx ? (size_t)(total - output->out_next)
                                           : idx;
    }

    else {
      int64_t lo;
      int64_t hi;
      udsp_sinc_span(&export->sinc, output->out_next, idx, &lo, &hi);

      if (hi > have) {
        break; /* the next outputs read input not here yet */
      }
    }

    for (int c = 0; c < 2; c++) {
      udsp_sinc_run(&export->sinc, output->hist[c], output->hist_first,
                    output->hist_n, output->out_next, export->res[c], idx);
    }

    for (size_t i = 0; i < idx; i++) {
      export->frames[2 * i] = export->res[0][i];
      export->frames[2 * i + 1] = export->res[1][i];
    }

    if (!put(export, output, export->frames, idx)) {
      return 0;
    }

    output->out_next += idx;
  }

  /* the input the next outputs no longer read: dropped */
  int64_t lo;
  int64_t hi;
  udsp_sinc_span(&export->sinc, output->out_next, 1, &lo, &hi);

  const int64_t drop = lo - output->hist_first;
  if (drop > 0 && (size_t)drop <= output->hist_n) {
    for (int c = 0; c < 2; c++) {
      memmove(output->hist[c], output->hist[c] + drop,
              (output->hist_n - (size_t)drop) * sizeof(float));
    }

    output->hist_n -= (size_t)drop;
    output->hist_first = lo;
  }

  return 1;
}

/* the measuring pass done: each file's gain */
static void gains(DAW_EXPORT *export) {
  for (size_t k = 0; k < export->n_out; k++) {
    OUT *output = &export->out[k];
    const double peak_db =
        output->peak > 0.0f ? 20.0 * log10(output->peak) : -HUGE_VAL;
    double gain = 0.0;

    if (export->set.norm == DAW_NORM_PEAK && output->peak > 0.0f) {
      gain = export->set.target - peak_db;
    }

    else if (export->set.norm == DAW_NORM_LUFS) {
      const double lufs = udsp_r128_integrated(&output->loud->hist);
      gain = isfinite(lufs) ? export->set.target - lufs : 0.0;

      if (output->peak > 0.0f && peak_db + gain > 0.0) {
        gain = -peak_db; /* held under 0 dBFS */
        output->capped = 1;
      }
    }

    output->gain_db = (float)gain;
  }
}

int daw_export_step(DAW_EXPORT *export, size_t frames, char *err,
                    size_t errlen) {
  if (export->done) {
    return 0;
  }

  size_t n_frames = frames < CHUNK ? frames : CHUNK;
  n_frames = daw_render_next_stems(&export->r, export->buf, export->stems,
                                   export->n_stems, n_frames);

  for (size_t k = 0; k < export->n_out; k++) {
    OUT *output = &export->out[k];
    if (!feed(export, output,
              output->track < 0 ? export->buf : export->stems[output->track],
              n_frames, !n_frames)) {
      snprintf(err, errlen, "%s: write failed", output->path);
      return -1;
    }
  }

  export->pos += (int64_t)n_frames;
  export->in_total += n_frames;

  if (n_frames) {
    return 1;
  }

  /* the pass's end */
  daw_render_close(&export->r);
  export->rendering = 0;

  if (export->pass < export->passes - 1) {
    gains(export);
    export->pass++;

    if (!open_render(export, err, errlen) ||
        !open_writers(export, err, errlen)) {
      return -1;
    }

    return 1;
  }

  /* all closed first: a file that failed leaves every path as it was */
  int ok = 1;
  for (size_t k = 0; k < export->n_out; k++) {
    OUT *output = &export->out[k];
    if (!daw_wav_close(output->w) && ok) {
      snprintf(err, errlen, "%s: write failed", output->path);
      ok = 0;
    }

    output->w = NULL;
  }

  for (size_t k = 0; k < export->n_out; k++) {
    OUT *output = &export->out[k];
    if (!ok) {
      if (strcmp(output->part, output->path)) {
        unlink(output->part);
      }
    }

    else if (!daw_wav_commit(output->part, output->path, err, errlen)) {
      ok = 0;
    }
  }

  if (!ok) {
    return -1;
  }

  export->done = 1;
  return 0;
}

double daw_export_progress(const DAW_EXPORT *export) {
  if (export->done) {
    return 1.0;
  }

  const double len = (double)(export->end - export->start);
  const double in =
      len > 0.0 ? (double)(export->pos - export->start) / len : 1.0;
  return (export->pass + (in > 1.0 ? 1.0 : in)) / export->passes;
}

size_t daw_export_count(const DAW_EXPORT *export) { return export->n_out; }

const char *daw_export_file(const DAW_EXPORT *export, size_t idx) {
  return idx < export->n_out ? export->out[idx].path : NULL;
}

float daw_export_gain(const DAW_EXPORT *export, size_t idx, int *capped) {
  if (capped) {
    *capped = idx < export->n_out && export->out[idx].capped;
  }

  return idx < export->n_out ? export->out[idx].gain_db : 0.0f;
}

static int chain_sends(const DAW_CHAIN *chain) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    const DAW_DEVICE *device = chain->devices[i];
    if (device->type->sends_midi && !device->bypass &&
        (device->port ||
         (device->type->takes_audio && device->audio_in.source))) {
      return 1;
    }

    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      if (chain_sends(daw_rack_inner(device, k))) {
        return 1;
      }
    }
  }

  return 0;
}

int daw_export_track_hardware(const DAW_PROJECT *project, size_t i) {
  if (chain_sends(&project->tracks[i]->chain)) {
    return 1;
  }

  for (size_t k = i + 1; k < project->n_tracks; k++) {
    if (project->tracks[k]->parent == (int)i &&
        daw_export_track_hardware(project, k)) {
      return 1;
    }
  }

  return 0;
}

size_t daw_export_hardware(const DAW_PROJECT *project, char *buf, size_t cap) {
  size_t count = 0;
  size_t at = 0;

  if (cap) {
    buf[0] = '\0';
  }

  for (size_t i = 0; i < project->n_tracks; i++) {
    if (!chain_sends(&project->tracks[i]->chain)) {
      continue;
    }

    const int w = snprintf(buf + at, cap > at ? cap - at : 0, "%s%s",
                           count ? ", " : "", project->tracks[i]->name);
    at += w > 0 ? (size_t)w : 0;
    at = at < cap ? at : cap;
    count++;
  }

  return count;
}
