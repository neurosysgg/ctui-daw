#include "clips.h"

#include <stdlib.h>
#include <string.h>

#include "dyn.h"

/* slots a track holds at most: what plays, what comes next, the loop's
 * start */
#define CUES 3
/* how far ahead a slot is claimed: well inside a ring (DAW_STREAM_RING),
 * long enough for the reader (it naps 2 ms) */
#define LOOK 16384

typedef struct {
  int slot; /* -1 free */
  const DAW_SAMPLE *sample;
  uint64_t next; /* the next frame the region reads from it */
} CUE;

struct DAW_CLIP_PLAYER {
  DAW_STREAMS *streams;
  CUE cue[CUES];
  float frames[DAW_MAX_BLOCK * 2]; /* a region's piece, its channels */
};

DAW_CLIP_PLAYER *daw_clip_player_new(DAW_STREAMS *streams) {
  DAW_CLIP_PLAYER *pl = calloc(1, sizeof(*pl));
  if (pl) {
    pl->streams = streams;
    for (int i = 0; i < CUES; i++) {
      pl->cue[i].slot = -1;
    }
  }
  return pl;
}

static void cue_free(DAW_CLIP_PLAYER *pl, CUE *c) {
  daw_stream_release(pl->streams, c->slot);
  c->slot = -1;
  c->sample = NULL;
}

void daw_clip_player_free(DAW_CLIP_PLAYER *pl) {
  if (!pl) {
    return;
  }
  for (int i = 0; i < CUES; i++) {
    if (pl->cue[i].slot >= 0) {
      cue_free(pl, &pl->cue[i]);
    }
  }
  free(pl);
}

static int by_start(const void *a, const void *b) {
  const DAW_AUDIO_REGION *x = a, *y = b;
  return x->start < y->start ? -1 : x->start > y->start;
}

int daw_clips_regions(const DAW_TRACK *t, const DAW_TEMPO_MAP *m,
                      int64_t song_end, DAW_AUDIO_REGION **out, size_t *n) {
  *out = NULL;
  *n = 0;
  size_t k = 0;
  for (size_t i = 0; i < t->n_clips; i++) {
    k += t->clips[i]->sample != NULL;
  }
  if (!k) {
    return 1;
  }
  DAW_AUDIO_REGION *r = malloc(k * sizeof(*r));
  if (!r) {
    return 0;
  }
  k = 0;
  for (size_t i = 0; i < t->n_clips; i++) {
    const DAW_CLIP *c = t->clips[i];
    if (!c->sample) {
      continue;
    }
    DAW_AUDIO_REGION *g = &r[k];
    g->start = daw_tempo_map_frame(m, c->start);
    g->end = daw_tempo_map_frame(m, c->start + c->length);
    g->end = g->end < song_end ? g->end : song_end;
    /* past the sample's end it would only be silence */
    if (c->sample->total) {
      int64_t left = (int64_t)c->sample->total - c->offset;
      g->end = g->start + left < g->end ? g->start + left : g->end;
    }
    if (g->end <= g->start) {
      continue;
    }
    g->sample = c->sample;
    g->offset = c->offset;
    g->gain = udsp_gain_from_db(c->gain);
    g->fade_in = c->fade_in;
    g->fade_out = c->fade_out;
    k++;
  }
  qsort(r, k, sizeof(*r), by_start);
  *out = r;
  *n = k;
  return 1;
}

/* --- the slots ahead ------------------------------------------------------ */

typedef struct {
  const DAW_SAMPLE *sample;
  uint64_t frame;
} WANT;

/* the frame where region g's streaming starts when it plays from its
 * frame f on: f itself past the head, else the head's end */
static uint64_t stream_from(const DAW_AUDIO_REGION *g, uint64_t f) {
  const uint64_t head = g->sample->frame_count;
  return f > head ? f : head;
}

/* what playing on from frame p (dist frames away from now) will stream
 * within LOOK: the region there and those after it, up to max wants */
static size_t wants_from(const DAW_AUDIO_REGION *r, size_t n, int64_t p,
                         int64_t dist, WANT *w, size_t max) {
  size_t got = 0;
  for (size_t i = 0; i < n && got < max; i++) {
    const DAW_AUDIO_REGION *g = &r[i];
    if (g->end <= p || !g->sample->streamed) {
      continue;
    }
    const int64_t from = g->start > p ? g->start : p;
    const int64_t away = dist + (from - p);
    if (away >= LOOK) {
      break;
    }
    const uint64_t f = (uint64_t)(g->offset + (from - g->start));
    const uint64_t s = stream_from(g, f);
    /* reached within the look, and inside the region */
    if (away + (int64_t)(s - f) < LOOK &&
        (int64_t)(s - (uint64_t)g->offset) < g->end - g->start) {
      w[got++] = (WANT){g->sample, s};
    }
  }
  return got;
}

static CUE *cue_for(DAW_CLIP_PLAYER *pl, const DAW_SAMPLE *s, uint64_t f) {
  for (int i = 0; i < CUES; i++) {
    CUE *c = &pl->cue[i];
    if (c->slot >= 0 && c->sample == s && c->next == f) {
      return c;
    }
  }
  return NULL;
}

static CUE *cue_claim(DAW_CLIP_PLAYER *pl, const DAW_SAMPLE *s, uint64_t f) {
  for (int i = 0; i < CUES; i++) {
    CUE *c = &pl->cue[i];
    if (c->slot < 0) {
      c->slot = daw_stream_claim(pl->streams, s, f);
      if (c->slot < 0) {
        return NULL;
      }
      c->sample = s;
      c->next = f;
      return c;
    }
  }
  return NULL;
}

/* the slots made to match what's wanted from the block at p on: the
 * others let go, the missing ones claimed */
static void cue_ahead(DAW_CLIP_PLAYER *pl, const DAW_AUDIO_REGION *r, size_t n,
                      const DAW_TRANSPORT *tr) {
  WANT w[CUES];
  size_t k = wants_from(r, n, tr->frame, 0, w, CUES - 1);
  /* at the loop's end itself too: the next block is its start */
  if (tr->playing && tr->looping && tr->loop_end >= tr->frame &&
      tr->loop_end - tr->frame < LOOK) {
    k += wants_from(r, n, tr->loop_start, tr->loop_end - tr->frame, w + k, 1);
  }
  for (int i = 0; i < CUES; i++) {
    CUE *c = &pl->cue[i];
    int wanted = 0;
    for (size_t j = 0; j < k && !wanted; j++) {
      wanted = c->sample == w[j].sample && c->next == w[j].frame;
    }
    if (c->slot >= 0 && !wanted) {
      cue_free(pl, c);
    }
  }
  for (size_t j = 0; j < k; j++) {
    if (!cue_for(pl, w[j].sample, w[j].frame)) {
      cue_claim(pl, w[j].sample, w[j].frame);
    }
  }
}

void daw_clips_cue(DAW_CLIP_PLAYER *pl, const DAW_AUDIO_REGION *r, size_t n,
                   const DAW_TRANSPORT *tr) {
  if (pl->streams) {
    cue_ahead(pl, r, n, tr);
  }
}

/* --- playing ---------------------------------------------------------------- */

/* frames [f, f + len) of region g's sample into pl->frames: the head's
 * from memory, the rest from its slot (claimed now if nothing was ahead:
 * silence until the reader catches up) */
static void fetch(DAW_CLIP_PLAYER *pl, const DAW_SAMPLE *s, uint64_t f,
                  uint32_t len) {
  const uint32_t ch = s->channels;
  uint32_t k = 0;
  if (f < s->frame_count) {
    uint64_t have = s->frame_count - f;
    k = have < len ? (uint32_t)have : len;
    memcpy(pl->frames, s->frames + f * ch, (size_t)k * ch * sizeof(float));
  }
  if (k == len) {
    return;
  }
  float *rest = pl->frames + (size_t)k * ch;
  const uint64_t from = f + k;
  CUE *c = s->streamed && pl->streams ? cue_for(pl, s, from) : NULL;
  if (!c && s->streamed && pl->streams) {
    c = cue_claim(pl, s, from);
  }
  if (!c) {
    memset(rest, 0, (size_t)(len - k) * ch * sizeof(float));
    return;
  }
  daw_stream_fetch(pl->streams, c->slot, from, len - k, rest);
  c->next = from + (len - k);
}

/* the gain at timeline frame t of g: its own and its fades' */
static float gain_at(const DAW_AUDIO_REGION *g, int64_t t) {
  float v = g->gain;
  const int64_t in = t - g->start, out = g->end - t;
  if (in < g->fade_in) {
    v *= (float)in / (float)g->fade_in;
  }
  if (out < g->fade_out) {
    v *= (float)out / (float)g->fade_out;
  }
  return v;
}

void daw_clips_process(DAW_CLIP_PLAYER *pl, const DAW_AUDIO_REGION *r,
                       size_t n, float *out, uint32_t frames,
                       const DAW_TRANSPORT *tr) {
  memset(out, 0, (size_t)frames * 2 * sizeof(float));
  daw_clips_cue(pl, r, n, tr);
  if (!tr->playing) {
    return;
  }
  const int64_t a = tr->frame, b = tr->frame + frames;
  for (size_t i = 0; i < n; i++) {
    const DAW_AUDIO_REGION *g = &r[i];
    if (g->start >= b) {
      break;
    }
    if (g->end <= a) {
      continue;
    }
    const int64_t from = g->start > a ? g->start : a;
    const int64_t to = g->end < b ? g->end : b;
    const uint32_t len = (uint32_t)(to - from);
    const uint32_t ch = g->sample->channels;
    fetch(pl, g->sample, (uint64_t)(g->offset + (from - g->start)), len);
    float *o = out + (size_t)(from - a) * 2;
    for (uint32_t k = 0; k < len; k++) {
      const float v = gain_at(g, from + k);
      const float *x = pl->frames + (size_t)k * ch;
      o[2 * k] += x[0] * v;
      o[2 * k + 1] += x[ch - 1] * v;
    }
  }
  if (pl->streams) {
    /* what this block moved on to: the slots for the next one */
    DAW_TRANSPORT next = *tr;
    next.frame = b;
    cue_ahead(pl, r, n, &next);
  }
}
