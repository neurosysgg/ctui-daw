#include "render.h"

#include "stream.h"

#include <stdio.h>
#include <string.h>

/* what a pre-roll renders and drops */
static float drop[DAW_MAX_BLOCK * 2];

int daw_render_open(DAW_RENDER *r, const DAW_PROJECT *p, uint32_t tail_ms,
                    char *err, size_t errlen) {
  return daw_render_open_host(r, p, tail_ms, NULL, err, errlen);
}

int daw_render_open_host(DAW_RENDER *r, const DAW_PROJECT *p, uint32_t tail_ms,
                         const struct DAW_HOST *host, char *err,
                         size_t errlen) {
  memset(r, 0, sizeof(*r));
  r->host = host;
  r->score = daw_score_build(p, err, errlen);
  if (!r->score) {
    return 0;
  }
  r->plan = daw_plan_build_host(p, NULL, host, err, errlen);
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
  const int64_t end = r->end;
  r->end = 0;
  while (daw_render_next(r, drop, DAW_MAX_BLOCK) > 0) {
  }
  r->end = end;
  return 1;
}

void daw_render_close(DAW_RENDER *r) {
  daw_plan_free(r->plan);
  daw_score_free(r->score);
  memset(r, 0, sizeof(*r));
}

size_t daw_render_next(DAW_RENDER *r, float *out, size_t max) {
  return daw_render_next_stems(r, out, NULL, 0, max);
}

void daw_render_range(DAW_RENDER *r, int64_t start, int64_t end) {
  const int64_t last = end < r->end ? end : r->end;
  /* the pre-roll rendered and dropped */
  r->end = start < last ? start : last;
  while (daw_render_next(r, drop, DAW_MAX_BLOCK) > 0) {
  }
  r->end = last;
}

size_t daw_render_next_stems(DAW_RENDER *r, float *out, float *const *stems,
                             size_t n, size_t max) {
  const DAW_SCORE *s = r->score;
  size_t done = 0;
  float *at[DAW_RENDER_STEMS];
  n = n < DAW_RENDER_STEMS ? n : DAW_RENDER_STEMS;
  while (done < max && r->pos < r->end) {
    /* the frame going in: the output's plus the latency */
    const int64_t in = r->pos + r->lat;
    int64_t seg = r->end - r->pos;
    if ((int64_t)(max - done) < seg) {
      seg = (int64_t)(max - done);
    }
    if (seg > DAW_MAX_BLOCK) {
      seg = DAW_MAX_BLOCK;
    }
    /* the notes inside it at their frames (p5) */
    const size_t to = daw_score_take(s, r->next, in, &seg, DAW_PLAN_NOTES_AT);
    for (; r->next < to; r->next++) {
      const DAW_EVENT *e = &s->events[r->next];
      daw_plan_note_at(r->plan, e->track,
                       e->frame > in ? (uint32_t)(e->frame - in) : 0, &e->ev);
    }
    DAW_TRANSPORT tr;
    daw_transport_at(&tr, &s->tempo, r->rate, in, 1);
    if (r->host && r->host->pump) {
      /* the clips' slots for this block claimed, then filled */
      daw_plan_cue(r->plan, &tr);
      r->host->pump(r->host->pump_user);
    }
    for (size_t i = 0; stems && i < n; i++) {
      at[i] = stems[i] ? stems[i] + done * 2 : NULL;
      if (at[i]) {
        memset(at[i], 0, (size_t)seg * 2 * sizeof(float));
      }
    }
    daw_plan_stems(r->plan, stems ? at : NULL, n);
    daw_plan_process(r->plan, out + done * 2, (uint32_t)seg, &tr);
    daw_plan_stems(r->plan, NULL, 0);
    done += (size_t)seg;
    r->pos += seg;
  }
  return done;
}
