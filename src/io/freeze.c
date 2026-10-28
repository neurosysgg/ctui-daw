#include "freeze.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "engine/plan/plan.h"
#include "engine/render.h"
#include "io/wav.h"

/* frames a step renders at most */
#define CHUNK 4096
/* an auto tail ends where it's this quiet for a tenth of a second */
#define QUIET 1e-5f

struct DAW_FREEZE {
  const DAW_PROJECT *p;
  size_t track;
  char path[4096];
  DAW_RENDER r;
  DAW_WAV_WRITER *w;
  int64_t pos, song_end, limit; /* frames of the song */
  int64_t quiet_from;           /* an auto tail's quiet run's start, -1 */
  int64_t quiet_need;
  int fixed, done;
  float *master, *stem; /* CHUNK frames */
  float **stems;        /* by track: only this one's */
};

/* frames the devices of c say they ring on, summed (a rack's chains'
 * too: never short), into *sum; 0 if one rings on for good */
static int chain_tail(const DAW_PLAN *pl, const DAW_CHAIN *c, uint64_t *sum) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    if (d->bypass) {
      continue;
    }
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      if (!chain_tail(pl, daw_rack_inner(d, k), sum)) {
        return 0;
      }
    }
    const void *st = daw_plan_state(pl, d->id);
    const uint32_t t = st && d->type->tail ? d->type->tail(st) : 0;
    if (t == DAW_TAIL_FOREVER) {
      return 0;
    }
    *sum += t;
  }
  return 1;
}

/* track i's: its devices', a group's longest track's on top (d9f's
 * bounce); 0 if one rings on for good */
static int track_tail(const DAW_PROJECT *p, const DAW_PLAN *pl, size_t i,
                      uint64_t *sum) {
  if (!chain_tail(pl, &p->tracks[i]->chain, sum)) {
    return 0;
  }
  uint64_t inner = 0;
  for (size_t k = i + 1; k < p->n_tracks; k++) {
    if (p->tracks[k]->parent != (int)i) {
      continue;
    }
    uint64_t t = 0;
    if (!track_tail(p, pl, k, &t)) {
      return 0;
    }
    inner = t > inner ? t : inner;
  }
  *sum += inner;
  return 1;
}

void daw_freeze_close(DAW_FREEZE *f) {
  if (!f) {
    return;
  }
  if (f->w) {
    daw_wav_close(f->w);
    if (!f->done) {
      unlink(f->path); /* an unfinished file: gone */
    }
  }
  daw_render_close(&f->r);
  free(f->master);
  free(f->stem);
  free(f->stems);
  free(f);
}

DAW_FREEZE *daw_freeze_open(const DAW_PROJECT *p, size_t i, const char *path,
                            const struct DAW_HOST *host, char *err,
                            size_t errlen) {
  DAW_FREEZE *f = calloc(1, sizeof *f);
  if (!f) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  f->p = p;
  f->track = i;
  f->quiet_from = -1;
  f->quiet_need = p->rate / 10;
  f->fixed = p->freeze_tail_ms != 0;
  snprintf(f->path, sizeof f->path, "%s", path);
  f->master = malloc(CHUNK * 2 * sizeof(float));
  f->stem = malloc(CHUNK * 2 * sizeof(float));
  f->stems = calloc(p->n_tracks, sizeof(float *));
  if (!f->master || !f->stem || !f->stems || i >= p->n_tracks) {
    snprintf(err, errlen, i >= p->n_tracks ? "no such track" : "out of memory");
    daw_freeze_close(f);
    return NULL;
  }
  f->stems[i] = f->stem;
  const uint32_t tail_ms = f->fixed ? p->freeze_tail_ms : DAW_FREEZE_TAIL_MAX;
  if (!daw_render_open_host(&f->r, p, tail_ms, host, err, errlen)) {
    daw_freeze_close(f);
    return NULL;
  }
  daw_plan_stems_raw(f->r.plan, 1);
  f->song_end = f->r.song_end;
  f->limit = f->r.end;
  if (!f->fixed) {
    /* as long as its devices say, when they all say */
    uint64_t sum = 0;
    if (track_tail(p, f->r.plan, i, &sum) &&
        f->song_end + (int64_t)sum < f->limit) {
      f->limit = f->song_end + (int64_t)sum;
    }
  }
  f->w = daw_wav_create(path, p->rate, DAW_WAV_FLOAT, err, errlen);
  if (!f->w) {
    daw_freeze_close(f);
    return NULL;
  }
  return f;
}

/* past the song's end: where an auto tail goes quiet for good (the
 * frames of this chunk, from pos) -- 1 once it has */
static int quiet(DAW_FREEZE *f, const float *s, size_t n) {
  for (size_t k = 0; k < n; k++) {
    const int64_t at = f->pos + (int64_t)k;
    if (at < f->song_end) {
      continue;
    }
    if (fabsf(s[2 * k]) >= QUIET || fabsf(s[2 * k + 1]) >= QUIET) {
      f->quiet_from = -1;
    } else if (f->quiet_from < 0) {
      f->quiet_from = at;
    }
    if (f->quiet_from >= 0 && at + 1 - f->quiet_from >= f->quiet_need) {
      return 1;
    }
  }
  return 0;
}

int daw_freeze_step(DAW_FREEZE *f, size_t frames, char *err, size_t errlen) {
  if (f->done) {
    return 0;
  }
  while (frames > 0 && f->pos < f->limit) {
    size_t n = frames < CHUNK ? frames : CHUNK;
    if ((int64_t)n > f->limit - f->pos) {
      n = (size_t)(f->limit - f->pos);
    }
    memset(f->stem, 0, n * 2 * sizeof(float));
    n = daw_render_next_stems(&f->r, f->master, f->stems, f->p->n_tracks, n);
    if (n == 0) {
      break;
    }
    const int ended = !f->fixed && quiet(f, f->stem, n);
    if (!daw_wav_write(f->w, f->stem, n)) {
      snprintf(err, errlen, "%s: couldn't write", f->path);
      return -1;
    }
    f->pos += (int64_t)n;
    frames -= n;
    if (ended) {
      f->limit = f->quiet_from; /* the quiet run's start: where it ends */
      f->pos = f->limit;
    }
  }
  if (f->pos < f->limit) {
    return 1;
  }
  f->done = 1;
  if (!daw_wav_close(f->w)) {
    f->w = NULL;
    f->done = 0;
    unlink(f->path);
    snprintf(err, errlen, "%s: couldn't write", f->path);
    return -1;
  }
  f->w = NULL;
  return 0;
}

double daw_freeze_progress(const DAW_FREEZE *f) {
  return f->done || f->limit <= 0 ? 1.0 : (double)f->pos / (double)f->limit;
}

int64_t daw_freeze_frames(const DAW_FREEZE *f) { return f->pos; }

int64_t daw_freeze_tail(const DAW_FREEZE *f) {
  return f->pos > f->song_end ? f->pos - f->song_end : 0;
}
