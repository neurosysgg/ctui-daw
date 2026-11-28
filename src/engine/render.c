#include "render.h"

#include "stream.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* what a pre-roll renders and drops */
static float drop[DAW_MAX_BLOCK * 2];

/* the next block's frames: to the song's next DAW_MAX_BLOCK, no further
 * than the end */
static uint32_t block_len(const DAW_RENDER *r) {
  const int64_t in = r->pos + r->lat;
  int64_t k = DAW_MAX_BLOCK - in % DAW_MAX_BLOCK;
  if (k > r->end - r->pos) {
    k = r->end - r->pos;
  }
  return (uint32_t)k;
}

/* one block at r->pos into out and the stems (at[i] NULL: none; at
 * NULL: no stems), the frames it took -- the score may cut it short */
static uint32_t block(DAW_RENDER *r, float *out, float *const *at, size_t n,
                      uint32_t cap) {
  const DAW_SCORE *s = r->score;
  /* the frame going in: the output's plus the latency */
  const int64_t in = r->pos + r->lat;
  int64_t seg = block_len(r);
  seg = seg < cap ? seg : cap;
  /* the notes and the controllers inside it at their frames (p5) */
  const size_t to = daw_score_take(s, r->next, in, &seg, DAW_PLAN_NOTES_AT);
  for (; r->next < to; r->next++) {
    const DAW_EVENT *e = &s->events[r->next];
    const uint32_t off = e->frame > in ? (uint32_t)(e->frame - in) : 0;
    if (e->ctl) {
      daw_plan_ctl_at(r->plan, e->track, off, &e->c);
      if (r->ahead) {
        daw_plan_ctl_at(r->ahead, e->track, off, &e->c);
      }
      continue;
    }
    daw_plan_note_at(r->plan, e->track, off, &e->ev);
    if (r->ahead) {
      daw_plan_note_at(r->ahead, e->track, off, &e->ev);
    }
  }
  DAW_TRANSPORT tr;
  daw_transport_at(&tr, &s->tempo, r->rate, in, 1);
  if (r->host && r->host->pump) {
    /* the clips' slots for this block claimed, then filled */
    daw_plan_cue(r->plan, &tr);
    if (r->ahead) {
      daw_plan_cue(r->ahead, &tr);
    }
    r->host->pump(r->host->pump_user);
  }
  for (size_t i = 0; at && i < n; i++) {
    if (at[i]) {
      memset(at[i], 0, (size_t)seg * 2 * sizeof(float));
    }
  }
  if (r->ahead) {
    daw_plan_process(r->ahead, drop, (uint32_t)seg, &tr);
    for (size_t k = 0; k < daw_plan_slots(r->ahead); k++) {
      r->slots[k] = daw_plan_slot(r->ahead, k);
    }
    daw_plan_takes(r->plan, r->slots);
  }
  daw_plan_stems(r->plan, at, at ? n : 0);
  daw_plan_process(r->plan, out, (uint32_t)seg, &tr);
  daw_plan_stems(r->plan, NULL, 0);
  r->pos += seg;
  return (uint32_t)seg;
}

/* the blocks wholly before r->from rendered and dropped */
static void skip(DAW_RENDER *r) {
  while (r->pos < r->end && r->pos + block_len(r) <= r->from) {
    block(r, drop, NULL, 0, DAW_MAX_BLOCK);
  }
}

/* the carry's frames handed out, up to max: the number */
static size_t serve(DAW_RENDER *r, float *out, float *const *stems, size_t n,
                    size_t max) {
  size_t k = r->carry_len - r->carry_off;
  k = k < max ? k : max;
  if (!k) {
    return 0;
  }
  memcpy(out, r->carry + r->carry_off * 2, k * 2 * sizeof(float));
  for (size_t i = 0; stems && i < n; i++) {
    if (!stems[i]) {
      continue;
    }
    if (i < r->carry_n) {
      memcpy(stems[i],
             r->carry_stems + i * DAW_MAX_BLOCK * 2 + r->carry_off * 2,
             k * 2 * sizeof(float));
    } else {
      memset(stems[i], 0, k * 2 * sizeof(float));
    }
  }
  r->carry_off += (uint32_t)k;
  return k;
}

/* room in the carry for n stems: 0 out of memory */
static int carry_room(DAW_RENDER *r, size_t n) {
  if (n <= r->carry_cap) {
    return 1;
  }
  float *s = realloc(r->carry_stems, n * DAW_MAX_BLOCK * 2 * sizeof(float));
  if (!s) {
    return 0;
  }
  r->carry_stems = s;
  r->carry_cap = n;
  return 1;
}

int daw_render_open(DAW_RENDER *r, const DAW_PROJECT *p, uint32_t tail_ms,
                    char *err, size_t errlen) {
  return daw_render_open_host(r, p, tail_ms, NULL, err, errlen);
}

static int render_open(DAW_RENDER *r, const DAW_PROJECT *p, uint32_t tail_ms,
                       const struct DAW_HOST *host, int split, char *err,
                       size_t errlen) {
  memset(r, 0, sizeof(*r));
  r->host = host;
  r->score = daw_score_build(p, err, errlen);
  if (!r->score) {
    return 0;
  }
  if (split) {
    uint8_t *ahead = calloc(p->n_tracks ? p->n_tracks : 1, 1);
    if (ahead) {
      daw_plan_ahead_tracks(p, 0, ahead);
      r->ahead =
          daw_plan_build_ahead(p, NULL, NULL, host, 0, ahead, err, errlen);
    }
    free(ahead);
    r->plan = r->ahead ? daw_plan_build_around(p, NULL, NULL, host, 0, r->ahead,
                                               err, errlen)
                       : NULL;
    r->slots = r->ahead
                   ? calloc(daw_plan_slots(r->ahead) + 1, sizeof(*r->slots))
                   : NULL;
    if (!r->ahead || !r->slots ||
        (host && host->pool && !daw_plan_pool(r->ahead, host->pool))) {
      if (!r->ahead && errlen && !err[0]) {
        snprintf(err, errlen, "out of memory");
      }
      daw_render_close(r);
      return 0;
    }
  } else {
    r->plan = daw_plan_build_host(p, NULL, host, err, errlen);
  }
  if (!r->plan) {
    daw_render_close(r);
    return 0;
  }
  if (host && host->pool && !daw_plan_pool(r->plan, host->pool)) {
    snprintf(err, errlen, "out of memory");
    daw_render_close(r);
    return 0;
  }
  r->song_end = r->score->end;
  r->rate = p->rate;
  r->end = r->song_end + (int64_t)tail_ms * p->rate / 1000;
  /* the plan's latency (d9b): its first frames came from before the
   * song, rendered and dropped */
  r->lat = daw_plan_latency(r->plan);
  r->pos = -r->lat;
  r->from = 0;
  skip(r);
  return 1;
}

int daw_render_open_host(DAW_RENDER *r, const DAW_PROJECT *p, uint32_t tail_ms,
                         const struct DAW_HOST *host, char *err,
                         size_t errlen) {
  return render_open(r, p, tail_ms, host, 0, err, errlen);
}

int daw_render_open_split(DAW_RENDER *r, const DAW_PROJECT *p, uint32_t tail_ms,
                          const struct DAW_HOST *host, char *err,
                          size_t errlen) {
  return render_open(r, p, tail_ms, host, 1, err, errlen);
}

void daw_render_close(DAW_RENDER *r) {
  free(r->carry_stems);
  free(r->slots);
  daw_plan_free(r->ahead);
  daw_plan_free(r->plan);
  daw_score_free(r->score);
  memset(r, 0, sizeof(*r));
}

size_t daw_render_next(DAW_RENDER *r, float *out, size_t max) {
  return daw_render_next_stems(r, out, NULL, 0, max);
}

void daw_render_range(DAW_RENDER *r, int64_t start, int64_t end) {
  const int64_t last = end < r->end ? end : r->end;
  /* the pre-roll rendered and dropped, a block at a time */
  r->carry_off = r->carry_len = 0;
  r->from = start < last ? start : last;
  r->end = last;
  skip(r);
}

size_t daw_render_next_stems(DAW_RENDER *r, float *out, float *const *stems,
                             size_t n, size_t max) {
  size_t done = 0;
  n = n < DAW_RENDER_STEMS ? n : DAW_RENDER_STEMS;
  done += serve(r, out, stems, n, max);
  while (done < max && r->pos < r->end) {
    const int64_t pos = r->pos;
    const uint32_t k = block_len(r);
    if (pos >= r->from && (k <= max - done || r->cut)) {
      float *at[DAW_RENDER_STEMS] = {0};
      for (size_t i = 0; stems && i < n; i++) {
        at[i] = stems[i] ? stems[i] + done * 2 : NULL;
      }
      done += block(r, out + done * 2, stems ? at : NULL, n,
                    (uint32_t)(max - done));
      continue;
    }
    /* a block across the frames dropped, or past what's asked: carried */
    if (!carry_room(r, stems ? n : 0)) {
      return done;
    }
    float *at[DAW_RENDER_STEMS] = {0};
    for (size_t i = 0; stems && i < n; i++) {
      at[i] = stems[i] ? r->carry_stems + i * DAW_MAX_BLOCK * 2 : NULL;
    }
    r->carry_len = block(r, r->carry, stems ? at : NULL, n, DAW_MAX_BLOCK);
    r->carry_off = pos < r->from ? (uint32_t)(r->from - pos) : 0;
    r->carry_n = stems ? n : 0;
    float *shifted[DAW_RENDER_STEMS] = {0};
    for (size_t i = 0; stems && i < n; i++) {
      shifted[i] = stems[i] ? stems[i] + done * 2 : NULL;
    }
    done += serve(r, out + done * 2, stems ? shifted : NULL, n, max - done);
  }
  return done;
}
