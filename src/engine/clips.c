#include "clips.h"

#include <stdlib.h>
#include <string.h>

#include "fx/dyn.h"
#include "offline/sinc.h"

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
  int back;      /* the frames are the mirror's */
} CUE;

/* the frames a warped block reads at most: the block at the fastest,
 * the kernel's widest each side */
#define REACH (UDSP_VSINC_ZEROS * UDSP_VSINC_SPEED_MAX + 2)
#define WINDOW (DAW_MAX_BLOCK * DAW_CLIP_SPEED_MAX + 2 * REACH + 4)

struct DAW_CLIP_PLAYER {
  DAW_STREAMS *streams;
  CUE cue[CUES];
  float frames[DAW_MAX_BLOCK * 2]; /* a region's piece, its channels */
  /* a warped region's read (d7): the sample's frames [win_lo, win_lo +
   * win_n) of win_sample, slid on as it plays -- the kernel reads around
   * each position, so the blocks' frames overlap, while a slot streams
   * each frame once, in order */
  const DAW_SAMPLE *win_sample;
  int win_back;
  int64_t win_lo;
  uint32_t win_n;
  float win[WINDOW * 2];
  float out[DAW_MAX_BLOCK * 2];
  UDSP_VSINC vs;
  float *vs_table;
};

DAW_CLIP_PLAYER *daw_clip_player_new(DAW_STREAMS *streams) {
  DAW_CLIP_PLAYER *pl = calloc(1, sizeof(*pl));
  /* the kernel's points, then its rows: slowed clips' weights read
   * straight (c-µdsp's udsp_vsinc_rows, the same bits) */
  const size_t points = udsp_vsinc_floats(UDSP_VSINC_ZEROS);
  float *t = malloc((points + udsp_vsinc_rows_floats(UDSP_VSINC_ZEROS)) *
                    sizeof(float));
  if (!pl || !t) {
    free(pl);
    free(t);
    return NULL;
  }
  pl->streams = streams;
  for (int i = 0; i < CUES; i++) {
    pl->cue[i].slot = -1;
  }
  pl->vs_table = t;
  udsp_vsinc_init(&pl->vs, UDSP_VSINC_ZEROS, t);
  udsp_vsinc_rows(&pl->vs, t + points);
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
  free(pl->vs_table);
  free(pl);
}

static int by_start(const void *a, const void *b) {
  const DAW_AUDIO_REGION *x = a, *y = b;
  return x->start < y->start ? -1 : x->start > y->start;
}

/* --- warping ------------------------------------------------------------- */

typedef __int128 I128;

static I128 floor_div(I128 a, I128 b) {
  I128 q = a / b;
  return q * b > a ? q - 1 : q;
}

/* a warped clip's frames a tick: rate * 60000 / (bpm_milli * PPQN) */
static void clip_rate(const DAW_CLIP *c, uint64_t *num, uint64_t *den) {
  *num = (uint64_t)c->sample->rate * 60000u;
  *den = (uint64_t)c->bpm_milli * DAW_PPQN;
}

static int warped(const DAW_CLIP *c) {
  return c->warp && c->bpm_milli && c->sample && c->sample->rate;
}

uint32_t daw_clip_guess_bpm(uint64_t frames, uint32_t rate) {
  if (!rate || !frames) {
    return 0;
  }
  const double secs = (double)frames / rate;
  if (secs > 32.0 || secs < 0.25) { /* a take or a song; a hit */
    return 0;
  }
  uint32_t best = 0;
  double off = 0;
  for (uint32_t beats = 1; beats <= 256; beats *= 2) {
    const double bpm = beats * 60.0 / secs;
    const double d = bpm > 120.0 ? bpm / 120.0 : 120.0 / bpm;
    if (bpm >= 60.0 && bpm <= 240.0 && (!best || d < off)) {
      best = (uint32_t)(bpm * 1000.0 + 0.5);
      off = d;
    }
  }
  return best;
}

/* a stretch of a warped clip's map: for its ticks u (from the clip's
 * start) in [lo, hi), the sample's frame f0 + (u - u0) * num / den */
typedef struct {
  int64_t lo, hi, u0, f0;
  uint64_t num, den;
} WSEG;

/* c's map as stretches into w (at most c->n_markers + 1): its BPM's from
 * its offset, or from the markers -- their BPM's before the first and
 * past the last, the joining speed between two */
static size_t wsegs(const DAW_CLIP *c, WSEG *w) {
  uint64_t num, den;
  clip_rate(c, &num, &den);
  const size_t n = c->n_markers;
  if (!n) {
    w[0] = (WSEG){INT64_MIN, INT64_MAX, 0, c->offset, num, den};
    return 1;
  }
  const DAW_WARP_MARKER *mk = c->markers;
  w[0] = (WSEG){INT64_MIN, mk[0].tick, mk[0].tick, mk[0].frame, num, den};
  for (size_t i = 0; i + 1 < n; i++) {
    w[i + 1] = (WSEG){mk[i].tick,
                      mk[i + 1].tick,
                      mk[i].tick,
                      mk[i].frame,
                      (uint64_t)(mk[i + 1].frame - mk[i].frame),
                      (uint64_t)(mk[i + 1].tick - mk[i].tick)};
  }
  w[n] = (WSEG){mk[n - 1].tick,  INT64_MAX, mk[n - 1].tick,
                mk[n - 1].frame, num,       den};
  return n + 1;
}

/* the stretch tick u is in */
static const WSEG *wseg_at(const WSEG *w, size_t n, int64_t u) {
  size_t i = 0;
  while (i + 1 < n && u >= w[i].hi) {
    i++;
  }
  return &w[i];
}

#define WSEG_MAX(c) ((c)->n_markers + 1)

float daw_clip_level(const DAW_CLIP *c) {
  const float g = udsp_gain_from_db(c->gain);
  const int norm = (c->fx & DAW_CLIP_NORMALIZE) && c->sample->peak > 1e-5f;
  return norm ? g / c->sample->peak : g;
}

double daw_clip_source(const DAW_CLIP *c, const DAW_TEMPO_MAP *m, int64_t f) {
  const int64_t start = daw_tempo_map_frame(m, c->start);
  if (!warped(c)) {
    return (double)c->offset + (double)(f - start);
  }
  const int64_t tick = daw_tempo_map_tick(m, f);
  const DAW_TEMPO_SEG *s = daw_tempo_map_at(m, tick);
  /* the frame's exact tick in its segment, then the clip's frames */
  const double t = (double)s->tick + (double)(f - s->frame) *
                                         (double)s->rate.den /
                                         (double)s->rate.num;
  WSEG ws[WSEG_MAX(c)];
  const size_t nw = wsegs(c, ws);
  const double u = t - (double)c->start;
  const WSEG *w = wseg_at(ws, nw, (int64_t)u);
  return (double)w->f0 + (u - (double)w->u0) * (double)w->num / w->den;
}

int64_t daw_clip_offset_at(const DAW_CLIP *c, const DAW_TEMPO_MAP *m,
                           int64_t tick) {
  if (!warped(c)) {
    return c->offset + daw_tempo_map_frame(m, tick) -
           daw_tempo_map_frame(m, c->start);
  }
  WSEG ws[WSEG_MAX(c)];
  const size_t nw = wsegs(c, ws);
  const int64_t u = tick - c->start;
  const WSEG *w = wseg_at(ws, nw, u);
  return w->f0 + (int64_t)floor_div((I128)(u - w->u0) * w->num, w->den);
}

int64_t daw_clip_tick_of(const DAW_CLIP *c, const DAW_TEMPO_MAP *m,
                         int64_t frame) {
  if (!warped(c)) {
    const int64_t f = daw_tempo_map_frame(m, c->start) - c->offset + frame;
    int64_t t = daw_tempo_map_tick(m, f > 0 ? f : 0);
    if (f < 0) { /* before the timeline: by the first segment's rate */
      const DAW_TEMPO r = m->segs[0].rate;
      return -(int64_t)(((I128)(-f) * r.den) / r.num);
    }
    while (daw_tempo_map_frame(m, t) < f) {
      t++;
    }
    return t;
  }
  WSEG ws[WSEG_MAX(c)];
  const size_t nw = wsegs(c, ws);
  /* the stretch whose frames hold it (the map rises), then the first
   * tick whose frame reaches it: u0 + ceil((frame - f0) * den / num) */
  size_t i = 0;
  while (i + 1 < nw && frame >= ws[i + 1].f0) {
    i++;
  }
  const WSEG *w = &ws[i];
  const I128 d = (I128)(frame - w->f0) * w->den;
  return c->start + w->u0 + (int64_t)(-floor_div(-d, w->num));
}

int64_t daw_clip_sample_end(const DAW_CLIP *c, const DAW_TEMPO_MAP *m) {
  if (!c->sample || !c->sample->total) {
    return INT64_MAX;
  }
  if (!warped(c)) {
    return daw_tempo_map_frame(m, c->start) + (int64_t)c->sample->total -
           c->offset;
  }
  return daw_tempo_map_frame(m,
                             daw_clip_tick_of(c, m, (int64_t)c->sample->total));
}

/* clip c's regions [cs, ce) on m -- one per tempo segment and stretch
 * of its map -- into r (at most most_regions(c, m)); their number */
static size_t warp_regions(const DAW_CLIP *c, const DAW_TEMPO_MAP *m,
                           int64_t cs, int64_t ce, DAW_AUDIO_REGION *r) {
  WSEG ws[WSEG_MAX(c)];
  const size_t nw = wsegs(c, ws);
  const int64_t total = c->sample->total ? (int64_t)c->sample->total : -1;
  size_t k = 0;
  for (size_t j = 0; j < nw; j++) {
    const WSEG *w = &ws[j];
    /* the stretch's frames on the timeline */
    const int64_t wf0 = w->lo == INT64_MIN
                            ? INT64_MIN
                            : daw_tempo_map_frame(m, c->start + w->lo);
    const int64_t wf1 = w->hi == INT64_MAX
                            ? INT64_MAX
                            : daw_tempo_map_frame(m, c->start + w->hi);
    /* only the segments under the clip (a ramp's are many) */
    const size_t from = (size_t)(daw_tempo_map_at(m, c->start) - m->segs);
    for (size_t i = from; i < m->n && m->segs[i].frame < ce; i++) {
      const DAW_TEMPO_SEG *s = &m->segs[i];
      const int64_t seg_end = i + 1 < m->n ? m->segs[i + 1].frame : INT64_MAX;
      int64_t f0 = cs > s->frame ? cs : s->frame;
      f0 = f0 > wf0 ? f0 : wf0;
      int64_t f1 = ce < seg_end ? ce : seg_end;
      f1 = f1 < wf1 ? f1 : wf1;
      if (f1 <= f0) {
        continue;
      }
      /* the sample's position at f0, exact: f0' + (u(f0) - u0) * num /
       * den, u(f0) = s->tick - start + (f0 - s->frame) * sden / snum */
      const I128 nu = (I128)(s->tick - c->start - w->u0) * s->rate.num +
                      (I128)(f0 - s->frame) * s->rate.den;
      const I128 n = nu * w->num;
      const I128 d = (I128)s->rate.num * w->den;
      const I128 whole = floor_div(n, d);
      const uint64_t step = (uint64_t)(((I128)w->num * s->rate.den << 32) /
                                       ((I128)w->den * s->rate.num));
      DAW_AUDIO_REGION *g = &r[k];
      g->offset = w->f0 + (int64_t)whole;
      g->frac = (uint32_t)(((n - whole * d) << 32) / d);
      g->step = step ? step : 1;
      if (total >= 0) { /* past the sample's end: only silence */
        const I128 left = ((I128)(total - g->offset) << 32) - g->frac;
        const int64_t frames =
            left <= 0 ? 0 : (int64_t)((left + g->step - 1) / g->step);
        f1 = f0 + frames < f1 ? f0 + frames : f1;
      }
      if (g->offset < 0 && f1 > f0) {
        /* before the sample's start: silence until it begins */
        const I128 before = ((I128)(-g->offset) << 32) - g->frac;
        const int64_t skip = (int64_t)((before + g->step - 1) / g->step);
        if (skip >= f1 - f0) {
          continue;
        }
        const uint64_t at = (uint64_t)g->frac + (uint64_t)skip * g->step;
        g->offset += (int64_t)(at >> 32);
        g->frac = (uint32_t)at;
        f0 += skip;
      }
      if (f1 <= f0) {
        continue;
      }
      g->start = f0;
      g->end = f1;
      k++;
    }
  }
  qsort(r, k, sizeof(*r), by_start);
  return k;
}

/* a warped clip's regions at most: the tempo segments under it and its
 * stretches -- two cuts of one line make at most that many pieces (a
 * ramp's steps are segments: thousands, not the whole map's per clip) */
static size_t most_regions(const DAW_CLIP *c, const DAW_TEMPO_MAP *m) {
  const int64_t end = c->start + (c->length > 0 ? c->length : 1) - 1;
  const size_t segs =
      (size_t)(daw_tempo_map_at(m, end) - daw_tempo_map_at(m, c->start)) + 1;
  return segs + WSEG_MAX(c);
}

int daw_clips_regions(const DAW_TRACK *t, const DAW_TEMPO_MAP *m,
                      int64_t song_end, DAW_AUDIO_REGION **out, size_t *n) {
  *out = NULL;
  *n = 0;
  size_t k = 0;
  for (size_t i = 0; i < t->n_clips; i++) {
    const DAW_CLIP *c = t->clips[i];
    k += c->sample && !c->sample->loading && !c->muted
             ? (warped(c) && !c->render ? most_regions(c, m) : 1)
             : 0;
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
    if (!c->sample || c->sample->loading || c->muted ||
        ((c->fx & DAW_CLIP_REVERSE) && !c->sample->total)) {
      continue; /* still loading, or deactivated: silent */
    }
    const int64_t cs = daw_tempo_map_frame(m, c->start);
    int64_t ce = daw_tempo_map_frame(m, c->start + c->length);
    ce = ce < song_end ? ce : song_end;
    size_t got;
    if (c->render) {
      /* its render (tonal.h): the clip's frames from its start, as it
       * sounds -- already reversed */
      DAW_AUDIO_REGION *g = &r[k];
      g->start = cs;
      g->end = cs + (int64_t)c->render->total < ce
                   ? cs + (int64_t)c->render->total
                   : ce;
      g->offset = 0;
      g->frac = 0;
      g->step = DAW_CLIP_STEP_ONE;
      got = g->end > g->start;
    } else if (warped(c)) {
      got = warp_regions(c, m, cs, ce, &r[k]);
    } else {
      DAW_AUDIO_REGION *g = &r[k];
      g->start = cs;
      g->end = ce;
      /* past the sample's end it would only be silence */
      if (c->sample->total) {
        int64_t left = (int64_t)c->sample->total - c->offset;
        g->end = g->start + left < g->end ? g->start + left : g->end;
      }
      g->offset = c->offset;
      g->frac = 0;
      g->step = DAW_CLIP_STEP_ONE;
      got = g->end > g->start;
    }
    /* the fade out ends where the clip's sound does: its end, or its
     * sample's (the last region's end, cut there) */
    const int64_t sounds_to = got ? r[k + got - 1].end : ce;
    for (size_t j = 0; j < got; j++) {
      DAW_AUDIO_REGION *g = &r[k + j];
      g->sample = c->render ? c->render : c->sample;
      /* inverted: the sign, so its fades and a toggle stay what they are */
      g->gain =
          (c->fx & DAW_CLIP_INVERT) ? -daw_clip_level(c) : daw_clip_level(c);
      g->fx = c->render ? c->fx & ~(uint32_t)DAW_CLIP_REVERSE : c->fx;
      g->fade_in = c->fade_in;
      g->fade_out = c->fade_out;
      g->k_in = daw_clip_fade_k(c->curve_in);
      g->k_out = daw_clip_fade_k(c->curve_out);
      g->clip_start = cs;
      g->clip_end = sounds_to;
    }
    k += got;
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
  int back;
} WANT;

static int backward(const DAW_AUDIO_REGION *g) {
  return (g->fx & DAW_CLIP_REVERSE) != 0;
}

/* where a sample's head starts in its mirror: frames from there on are
 * in memory */
static uint64_t mirror_head(const DAW_SAMPLE *s) {
  return s->total > s->frame_count ? s->total - s->frame_count : 0;
}

/* the frame where region g's streaming starts when it plays from its
 * frame f on: f itself past the head, else the head's end */
static uint64_t stream_from(const DAW_AUDIO_REGION *g, uint64_t f) {
  const uint64_t head = g->sample->frame_count;
  return f > head ? f : head;
}

static int is_warped(const DAW_AUDIO_REGION *g) {
  return g->step != DAW_CLIP_STEP_ONE || g->frac;
}

/* warped region g's position at timeline frame p (inside it) */
static void pos_at(const DAW_AUDIO_REGION *g, int64_t p, int64_t *frame,
                   uint32_t *frac) {
  const uint64_t at = (uint64_t)g->frac + (uint64_t)(p - g->start) * g->step;
  *frame = g->offset + (int64_t)(at >> 32);
  *frac = (uint32_t)at;
}

/* whether the window goes on to frames from lo: the same sample, lo
 * inside it -- the next frames read past its end */
static int window_goes_on(const DAW_CLIP_PLAYER *pl, const DAW_SAMPLE *s,
                          int back, int64_t lo) {
  return pl->win_sample == s && pl->win_back == back && lo >= pl->win_lo &&
         lo <= pl->win_lo + (int64_t)pl->win_n;
}

/* the sample's frame region g reads next when it plays from p on: at
 * its own speed the frame there, warped where the window's read goes on
 * (or starts) */
static int64_t next_read(const DAW_CLIP_PLAYER *pl, const DAW_AUDIO_REGION *g,
                         int64_t p) {
  if (!is_warped(g)) {
    return g->offset + (p - g->start);
  }
  int64_t f, lo, hi;
  uint32_t fr;
  pos_at(g, p, &f, &fr);
  udsp_vsinc_span(&pl->vs, f, fr, g->step, 1, &lo, &hi);
  if (window_goes_on(pl, g->sample, backward(g), lo)) {
    return pl->win_lo + (int64_t)pl->win_n;
  }
  return lo < 0 ? 0 : lo;
}

/* what playing on from frame p (dist frames away from now) will stream
 * within LOOK: the region there and those after it, up to max wants */
static size_t wants_from(const DAW_CLIP_PLAYER *pl, const DAW_AUDIO_REGION *r,
                         size_t n, int64_t p, int64_t dist, WANT *w,
                         size_t max) {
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
    const uint64_t f = (uint64_t)next_read(pl, g, from);
    /* the mirror streams first and ends in the head */
    const int back = backward(g);
    if (back && f >= mirror_head(g->sample)) {
      continue;
    }
    const uint64_t s = back ? f : stream_from(g, f);
    /* reached within the look, and inside the region (a warped one's
     * last read: its end's position and the kernel's reach) */
    int64_t last = g->offset + (g->end - g->start);
    if (is_warped(g)) {
      uint32_t fr;
      pos_at(g, g->end, &last, &fr);
      last += REACH;
    }
    const uint64_t ahead = s > f ? s - f : 0;
    if (away + (int64_t)ahead < LOOK && (int64_t)s < last) {
      w[got++] = (WANT){g->sample, s, back};
    }
  }
  return got;
}

static CUE *cue_for(DAW_CLIP_PLAYER *pl, const DAW_SAMPLE *s, uint64_t f,
                    int back) {
  for (int i = 0; i < CUES; i++) {
    CUE *c = &pl->cue[i];
    if (c->slot >= 0 && c->sample == s && c->next == f && c->back == back) {
      return c;
    }
  }
  return NULL;
}

static CUE *cue_claim(DAW_CLIP_PLAYER *pl, const DAW_SAMPLE *s, uint64_t f,
                      int back) {
  for (int i = 0; i < CUES; i++) {
    CUE *c = &pl->cue[i];
    if (c->slot < 0) {
      c->slot = back ? daw_stream_claim_back(pl->streams, s, f)
                     : daw_stream_claim(pl->streams, s, f);
      if (c->slot < 0) {
        return NULL;
      }
      c->sample = s;
      c->next = f;
      c->back = back;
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
  size_t k = wants_from(pl, r, n, tr->frame, 0, w, CUES - 1);
  /* at the loop's end itself too: the next block is its start */
  if (tr->playing && tr->looping && tr->loop_end >= tr->frame &&
      tr->loop_end - tr->frame < LOOK) {
    k += wants_from(pl, r, n, tr->loop_start, tr->loop_end - tr->frame, w + k,
                    1);
  }
  for (int i = 0; i < CUES; i++) {
    CUE *c = &pl->cue[i];
    int wanted = 0;
    for (size_t j = 0; j < k && !wanted; j++) {
      wanted = c->sample == w[j].sample && c->next == w[j].frame &&
               c->back == w[j].back;
    }
    if (c->slot >= 0 && !wanted) {
      cue_free(pl, c);
    }
  }
  for (size_t j = 0; j < k; j++) {
    if (!cue_for(pl, w[j].sample, w[j].frame, w[j].back)) {
      cue_claim(pl, w[j].sample, w[j].frame, w[j].back);
    }
  }
}

void daw_clips_cue(DAW_CLIP_PLAYER *pl, const DAW_AUDIO_REGION *r, size_t n,
                   const DAW_TRANSPORT *tr) {
  if (pl->streams) {
    cue_ahead(pl, r, n, tr);
  }
}

/* --- playing ----------------------------------------------------------------
 */

/* frames [f, f + len) of a sample into dst: the head's from memory, the
 * rest from its slot (claimed now if nothing was ahead: silence until
 * the reader catches up) */
static void fetch(DAW_CLIP_PLAYER *pl, const DAW_SAMPLE *s, uint64_t f,
                  uint32_t len, float *dst) {
  const uint32_t ch = s->channels;
  uint32_t k = 0;
  if (f < s->frame_count) {
    uint64_t have = s->frame_count - f;
    k = have < len ? (uint32_t)have : len;
    memcpy(dst, s->frames + f * ch, (size_t)k * ch * sizeof(float));
  }
  if (k == len) {
    return;
  }
  float *rest = dst + (size_t)k * ch;
  const uint64_t from = f + k;
  CUE *c = s->streamed && pl->streams ? cue_for(pl, s, from, 0) : NULL;
  if (!c && s->streamed && pl->streams) {
    c = cue_claim(pl, s, from, 0);
  }
  if (!c) {
    memset(rest, 0, (size_t)(len - k) * ch * sizeof(float));
    return;
  }
  daw_stream_fetch(pl->streams, c->slot, from, len - k, rest);
  c->next = from + (len - k);
}

/* the same in the sample's mirror: its slot first, then the head from
 * memory, backwards */
static void fetch_back(DAW_CLIP_PLAYER *pl, const DAW_SAMPLE *s, uint64_t f,
                       uint32_t len, float *dst) {
  const uint32_t ch = s->channels;
  const uint64_t head = mirror_head(s);
  uint32_t k = 0;
  if (f < head) {
    k = head - f < len ? (uint32_t)(head - f) : len;
    CUE *c = s->streamed && pl->streams ? cue_for(pl, s, f, 1) : NULL;
    if (!c && s->streamed && pl->streams) {
      c = cue_claim(pl, s, f, 1);
    }
    if (c) {
      daw_stream_fetch(pl->streams, c->slot, f, k, dst);
      c->next = f + k;
    } else {
      memset(dst, 0, (size_t)k * ch * sizeof(float));
    }
  }
  for (; k < len; k++) {
    const uint64_t m = f + k;
    float *to = dst + (size_t)k * ch;
    if (m < s->total) {
      memcpy(to, s->frames + (s->total - 1 - m) * ch, ch * sizeof(float));
    } else {
      memset(to, 0, ch * sizeof(float));
    }
  }
}

/* the sample's frames [lo, hi) in the window (slid on: what's behind
 * dropped, only what's new past its end read); NULL past its room */
static const float *window(DAW_CLIP_PLAYER *pl, const DAW_SAMPLE *s, int back,
                           int64_t lo, int64_t hi) {
  const uint32_t ch = s->channels;
  if (hi - lo > WINDOW || ch > 2) {
    return NULL;
  }
  if (window_goes_on(pl, s, back, lo)) {
    const uint32_t drop = (uint32_t)(lo - pl->win_lo);
    memmove(pl->win, pl->win + (size_t)drop * ch,
            (size_t)(pl->win_n - drop) * ch * sizeof(float));
    pl->win_lo = lo;
    pl->win_n -= drop;
  } else {
    pl->win_sample = s;
    pl->win_back = back;
    pl->win_lo = lo;
    pl->win_n = 0;
  }
  int64_t f = pl->win_lo + pl->win_n;
  while (f < hi) {
    float *dst = pl->win + (size_t)pl->win_n * ch;
    const int64_t want = hi - f;
    if (f < 0) { /* before the sample: silence */
      const int64_t z = -f < want ? -f : want;
      memset(dst, 0, (size_t)z * ch * sizeof(float));
      pl->win_n += (uint32_t)z;
      f += z;
      continue;
    }
    const uint32_t len = want < DAW_MAX_BLOCK ? (uint32_t)want : DAW_MAX_BLOCK;
    if (back) {
      fetch_back(pl, s, (uint64_t)f, len, dst);
    } else {
      fetch(pl, s, (uint64_t)f, len, dst);
    }
    pl->win_n += len;
    f += len;
  }
  return pl->win;
}

/* the gain at timeline frame t of g: its own and its fades' (from its
 * clip's edges: a warped clip is several regions) */
static float gain_at(const DAW_AUDIO_REGION *g, int64_t t) {
  float v = g->gain;
  const int64_t in = t - g->clip_start, out = g->clip_end - t;
  if (in < g->fade_in) {
    v *= daw_clip_fade((float)in / (float)g->fade_in, g->k_in);
  }
  if (out < g->fade_out) {
    v *= daw_clip_fade((float)out / (float)g->fade_out, g->k_out);
  }
  return v;
}

void daw_clips_process(DAW_CLIP_PLAYER *pl, const DAW_AUDIO_REGION *r, size_t n,
                       float *out, uint32_t frames, const DAW_TRANSPORT *tr) {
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
    const float *src = pl->frames;
    if (!is_warped(g)) {
      const uint64_t at = (uint64_t)(g->offset + (from - g->start));
      if (backward(g)) {
        fetch_back(pl, g->sample, at, len, pl->frames);
      } else {
        fetch(pl, g->sample, at, len, pl->frames);
      }
    } else {
      /* warped: read at its speed through the varispeed sinc */
      int64_t f, lo, hi;
      uint32_t fr;
      pos_at(g, from, &f, &fr);
      udsp_vsinc_span(&pl->vs, f, fr, g->step, len, &lo, &hi);
      const float *w = g->step <= DAW_CLIP_SPEED_MAX * DAW_CLIP_STEP_ONE
                           ? window(pl, g->sample, backward(g), lo, hi)
                           : NULL;
      if (!w) {
        continue; /* too fast to read: silent */
      }
      udsp_vsinc_run(&pl->vs, w, ch, lo, (size_t)(hi - lo), f, fr, g->step,
                     pl->out, ch, len);
      src = pl->out;
    }
    float *o = out + (size_t)(from - a) * 2;
    const int swap = (g->fx & DAW_CLIP_SWAP) != 0;
    const int mono = (g->fx & DAW_CLIP_MONO) != 0;
    for (uint32_t k = 0; k < len; k++) {
      const float v = gain_at(g, from + k);
      const float *x = src + (size_t)k * ch;
      float left = x[swap ? ch - 1 : 0], right = x[swap ? 0 : ch - 1];
      if (mono) {
        left = right = 0.5f * (left + right);
      }
      o[2 * k] += left * v;
      o[2 * k + 1] += right * v;
    }
  }
  if (pl->streams) {
    /* what this block moved on to: the slots for the next one */
    DAW_TRANSPORT next = *tr;
    next.frame = b;
    cue_ahead(pl, r, n, &next);
  }
}
