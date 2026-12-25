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

/* frames the devices of `chain` say they ring on, summed (a rack's chains'
 * too: never short), into *sum; 0 if one rings on for good */
static int chain_tail(const DAW_PLAN *plan, const DAW_CHAIN *chain,
                      uint64_t *sum) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    const DAW_DEVICE *device = chain->devices[i];
    if (device->bypass) {
      continue;
    }

    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      if (!chain_tail(plan, daw_rack_inner(device, k), sum)) {
        return 0;
      }
    }

    const void *state = daw_plan_state(plan, device->id);
    const uint32_t tail =
        state && device->type->tail ? device->type->tail(state) : 0;

    if (tail == DAW_TAIL_FOREVER) {
      return 0;
    }

    *sum += tail;
  }

  return 1;
}

/* track i's: its devices', a group's longest track's on top (d9f's
 * bounce); 0 if one rings on for good */
static int track_tail(const DAW_PROJECT *project, const DAW_PLAN *plan,
                      size_t i, uint64_t *sum) {
  if (!chain_tail(plan, &project->tracks[i]->chain, sum)) {
    return 0;
  }

  uint64_t inner = 0;
  for (size_t k = i + 1; k < project->n_tracks; k++) {
    if (project->tracks[k]->parent != (int)i) {
      continue;
    }

    uint64_t tail = 0;
    if (!track_tail(project, plan, k, &tail)) {
      return 0;
    }

    inner = tail > inner ? tail : inner;
  }

  *sum += inner;
  return 1;
}

void daw_freeze_close(DAW_FREEZE *freeze) {
  if (!freeze) {
    return;
  }

  if (freeze->w) {
    daw_wav_close(freeze->w);
    if (!freeze->done) {
      unlink(freeze->path); /* an unfinished file: gone */
    }
  }

  daw_render_close(&freeze->r);
  free(freeze->master);
  free(freeze->stem);
  free(freeze->stems);
  free(freeze);
}

DAW_FREEZE *daw_freeze_open(const DAW_PROJECT *project, size_t i,
                            const char *path, const struct DAW_HOST *host,
                            char *err, size_t errlen) {
  DAW_FREEZE *freeze = calloc(1, sizeof *freeze);
  if (!freeze) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }

  freeze->p = project;
  freeze->track = i;
  freeze->quiet_from = -1;
  freeze->quiet_need = project->rate / 10;
  freeze->fixed = project->freeze_tail_ms != 0;
  snprintf(freeze->path, sizeof freeze->path, "%s", path);
  freeze->master = malloc(CHUNK * 2 * sizeof(float));
  freeze->stem = malloc(CHUNK * 2 * sizeof(float));
  freeze->stems = calloc(project->n_tracks, sizeof(float *));

  if (!freeze->master || !freeze->stem || !freeze->stems ||
      i >= project->n_tracks) {
    snprintf(err, errlen,
             i >= project->n_tracks ? "no such track" : "out of memory");
    daw_freeze_close(freeze);
    return NULL;
  }

  freeze->stems[i] = freeze->stem;
  const uint32_t tail_ms =
      freeze->fixed ? project->freeze_tail_ms : DAW_FREEZE_TAIL_MAX;

  if (!daw_render_open_host(&freeze->r, project, tail_ms, host, err, errlen)) {
    daw_freeze_close(freeze);
    return NULL;
  }

  daw_plan_stems_raw(freeze->r.plan, 1);
  freeze->song_end = freeze->r.song_end;
  freeze->limit = freeze->r.end;

  if (!freeze->fixed) {
    /* as long as its devices say, when they all say */
    uint64_t sum = 0;
    if (track_tail(project, freeze->r.plan, i, &sum) &&
        freeze->song_end + (int64_t)sum < freeze->limit) {
      freeze->limit = freeze->song_end + (int64_t)sum;
    }
  }

  freeze->w = daw_wav_create(path, project->rate, DAW_WAV_FLOAT, err, errlen);
  if (!freeze->w) {
    daw_freeze_close(freeze);
    return NULL;
  }

  return freeze;
}

/* past the song's end: where an auto tail goes quiet for good (the
 * frames of this chunk, from pos) -- 1 once it has */
static int quiet(DAW_FREEZE *freeze, const float *samples, size_t count) {
  for (size_t k = 0; k < count; k++) {
    const int64_t at = freeze->pos + (int64_t)k;
    if (at < freeze->song_end) {
      continue;
    }

    if (fabsf(samples[2 * k]) >= QUIET || fabsf(samples[2 * k + 1]) >= QUIET) {
      freeze->quiet_from = -1;
    }

    else if (freeze->quiet_from < 0) {
      freeze->quiet_from = at;
    }

    if (freeze->quiet_from >= 0 &&
        at + 1 - freeze->quiet_from >= freeze->quiet_need) {
      return 1;
    }
  }

  return 0;
}

int daw_freeze_step(DAW_FREEZE *freeze, size_t frames, char *err,
                    size_t errlen) {
  if (freeze->done) {
    return 0;
  }

  while (frames > 0 && freeze->pos < freeze->limit) {
    size_t part = frames < CHUNK ? frames : CHUNK;
    if ((int64_t)part > freeze->limit - freeze->pos) {
      part = (size_t)(freeze->limit - freeze->pos);
    }

    memset(freeze->stem, 0, part * 2 * sizeof(float));
    part = daw_render_next_stems(&freeze->r, freeze->master, freeze->stems,
                                 freeze->p->n_tracks, part);

    if (part == 0) {
      break;
    }

    const int ended = !freeze->fixed && quiet(freeze, freeze->stem, part);
    if (!daw_wav_write(freeze->w, freeze->stem, part)) {
      snprintf(err, errlen, "%s: couldn't write", freeze->path);
      return -1;
    }

    freeze->pos += (int64_t)part;
    frames -= part;

    if (ended) {
      freeze->limit =
          freeze->quiet_from; /* the quiet run's start: where it ends */
      freeze->pos = freeze->limit;
    }
  }

  if (freeze->pos < freeze->limit) {
    return 1;
  }

  freeze->done = 1;
  if (!daw_wav_close(freeze->w)) {
    freeze->w = NULL;
    freeze->done = 0;
    unlink(freeze->path);
    snprintf(err, errlen, "%s: couldn't write", freeze->path);

    return -1;
  }

  freeze->w = NULL;
  return 0;
}

double daw_freeze_progress(const DAW_FREEZE *freeze) {
  return freeze->done || freeze->limit <= 0
             ? 1.0
             : (double)freeze->pos / (double)freeze->limit;
}

int64_t daw_freeze_frames(const DAW_FREEZE *freeze) { return freeze->pos; }

int64_t daw_freeze_tail(const DAW_FREEZE *freeze) {
  return freeze->pos > freeze->song_end ? freeze->pos - freeze->song_end : 0;
}
