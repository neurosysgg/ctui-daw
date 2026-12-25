#include "render.h"

#include "stream.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* what a pre-roll renders and drops */
static float drop[DAW_MAX_BLOCK * 2];

/* the next block's frames: to the song's next DAW_MAX_BLOCK, no further
 * than the end */
static uint32_t block_len(const DAW_RENDER *render) {
  const int64_t in = render->pos + render->lat;
  int64_t part = DAW_MAX_BLOCK - in % DAW_MAX_BLOCK;

  if (part > render->end - render->pos) {
    part = render->end - render->pos;
  }

  return (uint32_t)part;
}

/* one block at render->pos into out and the stems (at[i] NULL: none; at
 * NULL: no stems), the frames it took -- the score may cut it short */
static uint32_t block(DAW_RENDER *render, float *out, float *const *at,
                      size_t count, uint32_t cap) {
  const DAW_SCORE *score = render->score;
  /* the frame going in: the output's plus the latency */
  const int64_t in = render->pos + render->lat;
  int64_t seg = block_len(render);
  seg = seg < cap ? seg : cap;
  /* the notes and the controllers inside it at their frames (p5) */
  const size_t to =
      daw_score_take(score, render->next, in, &seg, DAW_PLAN_NOTES_AT);

  for (; render->next < to; render->next++) {
    const DAW_EVENT *event = &score->events[render->next];
    const uint32_t off = event->frame > in ? (uint32_t)(event->frame - in) : 0;

    if (event->ctl) {
      daw_plan_ctl_at(render->plan, event->track, off, &event->c);
      if (render->ahead) {
        daw_plan_ctl_at(render->ahead, event->track, off, &event->c);
      }

      continue;
    }

    daw_plan_note_at(render->plan, event->track, off, &event->ev);
    if (render->ahead) {
      daw_plan_note_at(render->ahead, event->track, off, &event->ev);
    }
  }

  DAW_TRANSPORT transport;
  daw_transport_at(&transport, &score->tempo, render->rate, in, 1);

  if (render->host && render->host->pump) {
    /* the clips' slots for this block claimed, then filled */
    daw_plan_cue(render->plan, &transport);
    if (render->ahead) {
      daw_plan_cue(render->ahead, &transport);
    }

    render->host->pump(render->host->pump_user);
  }

  for (size_t i = 0; at && i < count; i++) {
    if (at[i]) {
      memset(at[i], 0, (size_t)seg * 2 * sizeof(float));
    }
  }

  if (render->ahead) {
    daw_plan_process(render->ahead, drop, (uint32_t)seg, &transport);
    for (size_t k = 0; k < daw_plan_slots(render->ahead); k++) {
      render->slots[k] = daw_plan_slot(render->ahead, k);
    }

    daw_plan_takes(render->plan, render->slots);
  }

  daw_plan_stems(render->plan, at, at ? count : 0);
  daw_plan_process(render->plan, out, (uint32_t)seg, &transport);
  daw_plan_stems(render->plan, NULL, 0);
  render->pos += seg;

  return (uint32_t)seg;
}

/* the blocks wholly before render->from rendered and dropped */
static void skip(DAW_RENDER *render) {
  while (render->pos < render->end &&
         render->pos + block_len(render) <= render->from) {
    block(render, drop, NULL, 0, DAW_MAX_BLOCK);
  }
}

/* the carry's frames handed out, up to max: the number */
static size_t serve(DAW_RENDER *render, float *out, float *const *stems,
                    size_t count, size_t max) {
  size_t part = render->carry_len - render->carry_off;
  part = part < max ? part : max;

  if (!part) {
    return 0;
  }

  memcpy(out, render->carry + render->carry_off * 2, part * 2 * sizeof(float));
  for (size_t i = 0; stems && i < count; i++) {
    if (!stems[i]) {
      continue;
    }

    if (i < render->carry_n) {
      memcpy(stems[i],
             render->carry_stems + i * DAW_MAX_BLOCK * 2 +
                 render->carry_off * 2,
             part * 2 * sizeof(float));
    }

    else {
      memset(stems[i], 0, part * 2 * sizeof(float));
    }
  }

  render->carry_off += (uint32_t)part;
  return part;
}

/* room in the carry for `count` stems: 0 out of memory */
static int carry_room(DAW_RENDER *render, size_t count) {
  if (count <= render->carry_cap) {
    return 1;
  }

  float *samples =
      realloc(render->carry_stems, count * DAW_MAX_BLOCK * 2 * sizeof(float));
  if (!samples) {
    return 0;
  }

  render->carry_stems = samples;
  render->carry_cap = count;
  return 1;
}

int daw_render_open(DAW_RENDER *render, const DAW_PROJECT *project,
                    uint32_t tail_ms, char *err, size_t errlen) {
  return daw_render_open_host(render, project, tail_ms, NULL, err, errlen);
}

static int render_open(DAW_RENDER *render, const DAW_PROJECT *project,
                       uint32_t tail_ms, const struct DAW_HOST *host, int split,
                       char *err, size_t errlen) {
  memset(render, 0, sizeof(*render));
  render->host = host;
  render->score = daw_score_build(project, err, errlen);

  if (!render->score) {
    return 0;
  }

  if (split) {
    uint8_t *ahead = calloc(project->n_tracks ? project->n_tracks : 1, 1);
    if (ahead) {
      daw_plan_ahead_tracks(project, 0, ahead);
      render->ahead = daw_plan_build_ahead(project, NULL, NULL, host, 0, ahead,
                                           err, errlen);
    }

    free(ahead);
    render->plan = render->ahead
                       ? daw_plan_build_around(project, NULL, NULL, host, 0,
                                               render->ahead, err, errlen)
                       : NULL;
    render->slots = render->ahead ? calloc(daw_plan_slots(render->ahead) + 1,
                                           sizeof(*render->slots))
                                  : NULL;

    if (!render->ahead || !render->slots ||
        (host && host->pool && !daw_plan_pool(render->ahead, host->pool))) {
      if (!render->ahead && errlen && !err[0]) {
        snprintf(err, errlen, "out of memory");
      }

      daw_render_close(render);
      return 0;
    }
  }

  else {
    render->plan = daw_plan_build_host(project, NULL, host, err, errlen);
  }

  if (!render->plan) {
    daw_render_close(render);
    return 0;
  }

  if (host && host->pool && !daw_plan_pool(render->plan, host->pool)) {
    snprintf(err, errlen, "out of memory");
    daw_render_close(render);
    return 0;
  }

  render->song_end = render->score->end;
  render->rate = project->rate;
  render->end = render->song_end + (int64_t)tail_ms * project->rate / 1000;
  /* the plan's latency (d9b): its first frames came from before the
   * song, rendered and dropped */
  render->lat = daw_plan_latency(render->plan);
  render->pos = -render->lat;
  render->from = 0;
  skip(render);

  return 1;
}

int daw_render_open_host(DAW_RENDER *render, const DAW_PROJECT *project,
                         uint32_t tail_ms, const struct DAW_HOST *host,
                         char *err, size_t errlen) {
  return render_open(render, project, tail_ms, host, 0, err, errlen);
}

int daw_render_open_split(DAW_RENDER *render, const DAW_PROJECT *project,
                          uint32_t tail_ms, const struct DAW_HOST *host,
                          char *err, size_t errlen) {
  return render_open(render, project, tail_ms, host, 1, err, errlen);
}

void daw_render_close(DAW_RENDER *render) {
  free(render->carry_stems);
  free(render->slots);
  daw_plan_free(render->ahead);
  daw_plan_free(render->plan);
  daw_score_free(render->score);
  memset(render, 0, sizeof(*render));
}

size_t daw_render_next(DAW_RENDER *render, float *out, size_t max) {
  return daw_render_next_stems(render, out, NULL, 0, max);
}

void daw_render_range(DAW_RENDER *render, int64_t start, int64_t end) {
  const int64_t last = end < render->end ? end : render->end;
  /* the pre-roll rendered and dropped, a block at a time */
  render->carry_off = render->carry_len = 0;
  render->from = start < last ? start : last;
  render->end = last;
  skip(render);
}

size_t daw_render_next_stems(DAW_RENDER *render, float *out,
                             float *const *stems, size_t count, size_t max) {
  size_t done = 0;
  count = count < DAW_RENDER_STEMS ? count : DAW_RENDER_STEMS;
  done += serve(render, out, stems, count, max);

  while (done < max && render->pos < render->end) {
    const int64_t pos = render->pos;
    const uint32_t len = block_len(render);

    if (pos >= render->from && (len <= max - done || render->cut)) {
      float *at[DAW_RENDER_STEMS] = {0};
      for (size_t i = 0; stems && i < count; i++) {
        at[i] = stems[i] ? stems[i] + done * 2 : NULL;
      }

      done += block(render, out + done * 2, stems ? at : NULL, count,
                    (uint32_t)(max - done));
      continue;
    }

    /* a block across the frames dropped, or past what's asked: carried */
    if (!carry_room(render, stems ? count : 0)) {
      return done;
    }

    float *at[DAW_RENDER_STEMS] = {0};
    for (size_t i = 0; stems && i < count; i++) {
      at[i] = stems[i] ? render->carry_stems + i * DAW_MAX_BLOCK * 2 : NULL;
    }

    render->carry_len =
        block(render, render->carry, stems ? at : NULL, count, DAW_MAX_BLOCK);
    render->carry_off = pos < render->from ? (uint32_t)(render->from - pos) : 0;
    render->carry_n = stems ? count : 0;
    float *shifted[DAW_RENDER_STEMS] = {0};

    for (size_t i = 0; stems && i < count; i++) {
      shifted[i] = stems[i] ? stems[i] + done * 2 : NULL;
    }

    done += serve(render, out + done * 2, stems ? shifted : NULL, count,
                  max - done);
  }

  return done;
}
