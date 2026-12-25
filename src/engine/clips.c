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
  DAW_CLIP_PLAYER *player = calloc(1, sizeof(*player));
  /* the kernel's points, then its rows: slowed clips' weights read
   * straight (c-µdsp's udsp_vsinc_rows, the same bits) */
  const size_t points = udsp_vsinc_floats(UDSP_VSINC_ZEROS);
  float *table = malloc((points + udsp_vsinc_rows_floats(UDSP_VSINC_ZEROS)) *
                        sizeof(float));

  if (!player || !table) {
    free(player);
    free(table);
    return NULL;
  }

  player->streams = streams;
  for (int i = 0; i < CUES; i++) {
    player->cue[i].slot = -1;
  }

  player->vs_table = table;
  udsp_vsinc_init(&player->vs, UDSP_VSINC_ZEROS, table);
  udsp_vsinc_rows(&player->vs, table + points);

  return player;
}

static void cue_free(DAW_CLIP_PLAYER *player, CUE *cue) {
  daw_stream_release(player->streams, cue->slot);
  cue->slot = -1;
  cue->sample = NULL;
}

void daw_clip_player_free(DAW_CLIP_PLAYER *player) {
  if (!player) {
    return;
  }

  for (int i = 0; i < CUES; i++) {
    if (player->cue[i].slot >= 0) {
      cue_free(player, &player->cue[i]);
    }
  }

  free(player->vs_table);
  free(player);
}

static int by_start(const void *a, const void *b) {
  const DAW_AUDIO_REGION *x = a;
  const DAW_AUDIO_REGION *y = b;
  return x->start < y->start ? -1 : x->start > y->start;
}

/* --- warping ------------------------------------------------------------- */

typedef __int128 I128;

static I128 floor_div(I128 a, I128 b) {
  I128 q = a / b;
  return q * b > a ? q - 1 : q;
}

/* a warped clip's frames a tick: rate * 60000 / (bpm_milli * PPQN) */
static void clip_rate(const DAW_CLIP *clip, uint64_t *num, uint64_t *den) {
  *num = (uint64_t)clip->sample->rate * 60000u;
  *den = (uint64_t)clip->bpm_milli * DAW_PPQN;
}

static int warped(const DAW_CLIP *clip) {
  return clip->warp && clip->bpm_milli && clip->sample && clip->sample->rate;
}

uint32_t daw_clip_guess_bpm(uint64_t frames, uint32_t rate) {
  if (!rate || !frames) {
    return 0;
  }

  const double secs = (double)frames / rate;
  if (secs > 32.0 || secs < 0.25) {
    /* a take or a song; a hit */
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

/* `clip`'s map as stretches into w (at most clip->n_markers + 1): its BPM's
 * from its offset, or from the markers -- their BPM's before the first and
 * past the last, the joining speed between two */
static size_t wsegs(const DAW_CLIP *clip, WSEG *w) {
  uint64_t num;
  uint64_t den;
  clip_rate(clip, &num, &den);

  const size_t n_markers = clip->n_markers;
  if (!n_markers) {
    w[0] = (WSEG){INT64_MIN, INT64_MAX, 0, clip->offset, num, den};
    return 1;
  }

  const DAW_WARP_MARKER *marker = clip->markers;
  w[0] = (WSEG){INT64_MIN, marker[0].tick, marker[0].tick, marker[0].frame, num,
                den};

  for (size_t i = 0; i + 1 < n_markers; i++) {
    w[i + 1] = (WSEG){marker[i].tick,
                      marker[i + 1].tick,
                      marker[i].tick,
                      marker[i].frame,
                      (uint64_t)(marker[i + 1].frame - marker[i].frame),
                      (uint64_t)(marker[i + 1].tick - marker[i].tick)};
  }

  w[n_markers] =
      (WSEG){marker[n_markers - 1].tick,  INT64_MAX, marker[n_markers - 1].tick,
             marker[n_markers - 1].frame, num,       den};
  return n_markers + 1;
}

/* the stretch tick u is in */
static const WSEG *wseg_at(const WSEG *w, size_t count, int64_t u) {
  size_t i = 0;
  while (i + 1 < count && u >= w[i].hi) {
    i++;
  }

  return &w[i];
}

#define WSEG_MAX(c) ((c)->n_markers + 1)

float daw_clip_level(const DAW_CLIP *clip) {
  const float gain = udsp_gain_from_db(clip->gain);
  const int norm =
      (clip->fx & DAW_CLIP_NORMALIZE) && clip->sample->peak > 1e-5f;
  return norm ? gain / clip->sample->peak : gain;
}

double daw_clip_source(const DAW_CLIP *clip, const DAW_TEMPO_MAP *tempo_map,
                       int64_t frame) {
  const int64_t start = daw_tempo_map_frame(tempo_map, clip->start);
  if (!warped(clip)) {
    return (double)clip->offset + (double)(frame - start);
  }

  const int64_t tick = daw_tempo_map_tick(tempo_map, frame);
  const DAW_TEMPO_SEG *seg = daw_tempo_map_at(tempo_map, tick);
  /* the frame's exact tick in its segment, then the clip's frames */
  const double t = (double)seg->tick + (double)(frame - seg->frame) *
                                           (double)seg->rate.den /
                                           (double)seg->rate.num;
  WSEG segs[WSEG_MAX(clip)];
  const size_t wanted = wsegs(clip, segs);
  const double u = t - (double)clip->start;
  const WSEG *w = wseg_at(segs, wanted, (int64_t)u);

  return (double)w->f0 + (u - (double)w->u0) * (double)w->num / w->den;
}

int64_t daw_clip_offset_at(const DAW_CLIP *clip, const DAW_TEMPO_MAP *tempo_map,
                           int64_t tick) {
  if (!warped(clip)) {
    return clip->offset + daw_tempo_map_frame(tempo_map, tick) -
           daw_tempo_map_frame(tempo_map, clip->start);
  }

  WSEG segs[WSEG_MAX(clip)];
  const size_t wanted = wsegs(clip, segs);
  const int64_t u = tick - clip->start;
  const WSEG *w = wseg_at(segs, wanted, u);

  return w->f0 + (int64_t)floor_div((I128)(u - w->u0) * w->num, w->den);
}

int64_t daw_clip_tick_of(const DAW_CLIP *clip, const DAW_TEMPO_MAP *tempo_map,
                         int64_t frame) {
  if (!warped(clip)) {
    const int64_t from_frame =
        daw_tempo_map_frame(tempo_map, clip->start) - clip->offset + frame;
    int64_t tick =
        daw_tempo_map_tick(tempo_map, from_frame > 0 ? from_frame : 0);

    if (from_frame < 0) {
      /* before the timeline: by the first segment's rate */
      const DAW_TEMPO tempo = tempo_map->segs[0].rate;
      return -(int64_t)(((I128)(-from_frame) * tempo.den) / tempo.num);
    }

    while (daw_tempo_map_frame(tempo_map, tick) < from_frame) {
      tick++;
    }

    return tick;
  }

  WSEG segs[WSEG_MAX(clip)];
  const size_t wanted = wsegs(clip, segs);
  /* the stretch whose frames hold it (the map rises), then the first
   * tick whose frame reaches it: u0 + ceil((frame - f0) * den / num) */
  size_t i = 0;

  while (i + 1 < wanted && frame >= segs[i + 1].f0) {
    i++;
  }

  const WSEG *w = &segs[i];
  const I128 i128 = (I128)(frame - w->f0) * w->den;
  return clip->start + w->u0 + (int64_t)(-floor_div(-i128, w->num));
}

int64_t daw_clip_sample_end(const DAW_CLIP *clip,
                            const DAW_TEMPO_MAP *tempo_map) {
  if (!clip->sample || !clip->sample->total) {
    return INT64_MAX;
  }

  if (!warped(clip)) {
    return daw_tempo_map_frame(tempo_map, clip->start) +
           (int64_t)clip->sample->total - clip->offset;
  }

  return daw_tempo_map_frame(
      tempo_map,
      daw_clip_tick_of(clip, tempo_map, (int64_t)clip->sample->total));
}

/* clip `clip`'s regions [`clip_start`, `clip_end`) on `tempo_map` -- one per
 * tempo segment and stretch of its map -- into `region` (at most
 * most_regions(`clip`, `tempo_map`)); their number */
static size_t warp_regions(const DAW_CLIP *clip, const DAW_TEMPO_MAP *tempo_map,
                           int64_t clip_start, int64_t clip_end,
                           DAW_AUDIO_REGION *region) {
  WSEG segs[WSEG_MAX(clip)];
  const size_t wanted = wsegs(clip, segs);
  const int64_t total = clip->sample->total ? (int64_t)clip->sample->total : -1;
  size_t idx = 0;

  for (size_t j = 0; j < wanted; j++) {
    const WSEG *w = &segs[j];
    /* the stretch's frames on the timeline */
    const int64_t wf0 =
        w->lo == INT64_MIN
            ? INT64_MIN
            : daw_tempo_map_frame(tempo_map, clip->start + w->lo);
    const int64_t wf1 =
        w->hi == INT64_MAX
            ? INT64_MAX
            : daw_tempo_map_frame(tempo_map, clip->start + w->hi);
    /* only the segments under the clip (a ramp's are many) */
    const size_t from =
        (size_t)(daw_tempo_map_at(tempo_map, clip->start) - tempo_map->segs);

    for (size_t i = from;
         i < tempo_map->n && tempo_map->segs[i].frame < clip_end; i++) {
      const DAW_TEMPO_SEG *seg = &tempo_map->segs[i];
      const int64_t seg_end =
          i + 1 < tempo_map->n ? tempo_map->segs[i + 1].frame : INT64_MAX;
      int64_t f0 = clip_start > seg->frame ? clip_start : seg->frame;
      f0 = f0 > wf0 ? f0 : wf0;
      int64_t frame1 = clip_end < seg_end ? clip_end : seg_end;

      frame1 = frame1 < wf1 ? frame1 : wf1;
      if (frame1 <= f0) {
        continue;
      }

      /* the sample's position at f0, exact: f0' + (u(f0) - u0) * num /
       * den, u(f0) = seg->tick - start + (f0 - seg->frame) * sden / snum */
      const I128 nu = (I128)(seg->tick - clip->start - w->u0) * seg->rate.num +
                      (I128)(f0 - seg->frame) * seg->rate.den;
      const I128 i128 = nu * w->num;
      const I128 other_i128 = (I128)seg->rate.num * w->den;
      const I128 whole = floor_div(i128, other_i128);
      const uint64_t step = (uint64_t)(((I128)w->num * seg->rate.den << 32) /
                                       ((I128)w->den * seg->rate.num));
      DAW_AUDIO_REGION *this_region = &region[idx];

      this_region->offset = w->f0 + (int64_t)whole;
      this_region->frac =
          (uint32_t)(((i128 - whole * other_i128) << 32) / other_i128);
      this_region->step = step ? step : 1;

      if (total >= 0) {
        /* past the sample's end: only silence */
        const I128 left =
            ((I128)(total - this_region->offset) << 32) - this_region->frac;
        const int64_t frames =
            left <= 0
                ? 0
                : (int64_t)((left + this_region->step - 1) / this_region->step);

        frame1 = f0 + frames < frame1 ? f0 + frames : frame1;
      }

      if (this_region->offset < 0 && frame1 > f0) {
        /* before the sample's start: silence until it begins */
        const I128 before =
            ((I128)(-this_region->offset) << 32) - this_region->frac;
        const int64_t skip =
            (int64_t)((before + this_region->step - 1) / this_region->step);

        if (skip >= frame1 - f0) {
          continue;
        }

        const uint64_t at =
            (uint64_t)this_region->frac + (uint64_t)skip * this_region->step;
        this_region->offset += (int64_t)(at >> 32);
        this_region->frac = (uint32_t)at;
        f0 += skip;
      }

      if (frame1 <= f0) {
        continue;
      }

      this_region->start = f0;
      this_region->end = frame1;
      idx++;
    }
  }

  qsort(region, idx, sizeof(*region), by_start);
  return idx;
}

/* a warped clip's regions at most: the tempo segments under it and its
 * stretches -- two cuts of one line make at most that many pieces (a
 * ramp's steps are segments: thousands, not the whole map's per clip) */
static size_t most_regions(const DAW_CLIP *clip,
                           const DAW_TEMPO_MAP *tempo_map) {
  const int64_t end = clip->start + (clip->length > 0 ? clip->length : 1) - 1;
  const size_t segs = (size_t)(daw_tempo_map_at(tempo_map, end) -
                               daw_tempo_map_at(tempo_map, clip->start)) +
                      1;
  return segs + WSEG_MAX(clip);
}

int daw_clips_regions(const DAW_TRACK *track, const DAW_TEMPO_MAP *tempo_map,
                      int64_t song_end, DAW_AUDIO_REGION **out, size_t *count) {
  *out = NULL;
  *count = 0;
  size_t idx = 0;

  for (size_t i = 0; i < track->n_clips; i++) {
    const DAW_CLIP *clip = track->clips[i];
    idx += clip->sample && !clip->sample->loading && !clip->muted
               ? (warped(clip) && !clip->render ? most_regions(clip, tempo_map)
                                                : 1)
               : 0;
  }

  if (!idx) {
    return 1;
  }

  DAW_AUDIO_REGION *region = malloc(idx * sizeof(*region));
  if (!region) {
    return 0;
  }

  idx = 0;
  for (size_t i = 0; i < track->n_clips; i++) {
    const DAW_CLIP *clip = track->clips[i];
    if (!clip->sample || clip->sample->loading || clip->muted ||
        ((clip->fx & DAW_CLIP_REVERSE) && !clip->sample->total)) {
      continue; /* still loading, or deactivated: silent */
    }

    const int64_t frame = daw_tempo_map_frame(tempo_map, clip->start);
    int64_t frame_at =
        daw_tempo_map_frame(tempo_map, clip->start + clip->length);
    frame_at = frame_at < song_end ? frame_at : song_end;
    size_t got;

    if (clip->render) {
      /* its render (tonal.h): the clip's frames from its start, as it
       * sounds -- already reversed */
      DAW_AUDIO_REGION *this_region = &region[idx];
      this_region->start = frame;
      this_region->end = frame + (int64_t)clip->render->total < frame_at
                             ? frame + (int64_t)clip->render->total
                             : frame_at;
      this_region->offset = 0;
      this_region->frac = 0;
      this_region->step = DAW_CLIP_STEP_ONE;
      got = this_region->end > this_region->start;
    }

    else if (warped(clip)) {
      got = warp_regions(clip, tempo_map, frame, frame_at, &region[idx]);
    }

    else {
      DAW_AUDIO_REGION *this_region = &region[idx];
      this_region->start = frame;
      this_region->end = frame_at;

      /* past the sample's end it would only be silence */
      if (clip->sample->total) {
        int64_t left = (int64_t)clip->sample->total - clip->offset;
        this_region->end = this_region->start + left < this_region->end
                               ? this_region->start + left
                               : this_region->end;
      }

      this_region->offset = clip->offset;
      this_region->frac = 0;
      this_region->step = DAW_CLIP_STEP_ONE;
      got = this_region->end > this_region->start;
    }

    /* the fade out ends where the clip's sound does: its end, or its
     * sample's (the last region's end, cut there) */
    const int64_t sounds_to = got ? region[idx + got - 1].end : frame_at;
    for (size_t j = 0; j < got; j++) {
      DAW_AUDIO_REGION *this_region = &region[idx + j];
      this_region->sample = clip->render ? clip->render : clip->sample;
      /* inverted: the sign, so its fades and a toggle stay what they are */
      this_region->gain = (clip->fx & DAW_CLIP_INVERT) ? -daw_clip_level(clip)
                                                       : daw_clip_level(clip);
      this_region->fx =
          clip->render ? clip->fx & ~(uint32_t)DAW_CLIP_REVERSE : clip->fx;
      this_region->fade_in = clip->fade_in;
      this_region->fade_out = clip->fade_out;
      this_region->k_in = daw_clip_fade_k(clip->curve_in);
      this_region->k_out = daw_clip_fade_k(clip->curve_out);
      this_region->clip_start = frame;
      this_region->clip_end = sounds_to;
    }

    idx += got;
  }

  qsort(region, idx, sizeof(*region), by_start);
  *out = region;
  *count = idx;

  return 1;
}

/* --- the slots ahead ------------------------------------------------------ */

typedef struct {
  const DAW_SAMPLE *sample;
  uint64_t frame;
  int back;
} WANT;

static int backward(const DAW_AUDIO_REGION *region) {
  return (region->fx & DAW_CLIP_REVERSE) != 0;
}

/* where a sample's head starts in its mirror: frames from there on are
 * in memory */
static uint64_t mirror_head(const DAW_SAMPLE *sample) {
  return sample->total > sample->frame_count
             ? sample->total - sample->frame_count
             : 0;
}

/* the frame where region `region`'s streaming starts when it plays from its
 * `frame` on: `frame` itself past the head, else the head's end */
static uint64_t stream_from(const DAW_AUDIO_REGION *region, uint64_t frame) {
  const uint64_t head = region->sample->frame_count;
  return frame > head ? frame : head;
}

static int is_warped(const DAW_AUDIO_REGION *region) {
  return region->step != DAW_CLIP_STEP_ONE || region->frac;
}

/* warped region `region`'s position at timeline frame `pos` (inside it) */
static void pos_at(const DAW_AUDIO_REGION *region, int64_t pos, int64_t *frame,
                   uint32_t *frac) {
  const uint64_t at =
      (uint64_t)region->frac + (uint64_t)(pos - region->start) * region->step;
  *frame = region->offset + (int64_t)(at >> 32);
  *frac = (uint32_t)at;
}

/* whether the window goes on to frames from lo: the same sample, lo
 * inside it -- the next frames read past its end */
static int window_goes_on(const DAW_CLIP_PLAYER *player,
                          const DAW_SAMPLE *sample, int back, int64_t lo) {
  return player->win_sample == sample && player->win_back == back &&
         lo >= player->win_lo && lo <= player->win_lo + (int64_t)player->win_n;
}

/* the sample's frame `region` reads next when it plays from `pos` on: at
 * its own speed the frame there, warped where the window's read goes on
 * (or starts) */
static int64_t next_read(const DAW_CLIP_PLAYER *player,
                         const DAW_AUDIO_REGION *region, int64_t pos) {
  if (!is_warped(region)) {
    return region->offset + (pos - region->start);
  }

  int64_t frame;
  int64_t lo;
  int64_t hi;
  uint32_t fr;
  pos_at(region, pos, &frame, &fr);
  udsp_vsinc_span(&player->vs, frame, fr, region->step, 1, &lo, &hi);

  if (window_goes_on(player, region->sample, backward(region), lo)) {
    return player->win_lo + (int64_t)player->win_n;
  }

  return lo < 0 ? 0 : lo;
}

/* what playing on from frame `pos` (dist frames away from now) will stream
 * within LOOK: the region there and those after it, up to max wants */
static size_t wants_from(const DAW_CLIP_PLAYER *player,
                         const DAW_AUDIO_REGION *region, size_t count,
                         int64_t pos, int64_t dist, WANT *w, size_t max) {
  size_t got = 0;
  for (size_t i = 0; i < count && got < max; i++) {
    const DAW_AUDIO_REGION *this_region = &region[i];
    if (this_region->end <= pos || !this_region->sample->streamed) {
      continue;
    }

    const int64_t from = this_region->start > pos ? this_region->start : pos;
    const int64_t away = dist + (from - pos);

    if (away >= LOOK) {
      break;
    }

    const uint64_t frame = (uint64_t)next_read(player, this_region, from);
    /* the mirror streams first and ends in the head */
    const int back = backward(this_region);

    if (back && frame >= mirror_head(this_region->sample)) {
      continue;
    }

    const uint64_t s = back ? frame : stream_from(this_region, frame);
    /* reached within the look, and inside the region (a warped one's
     * last read: its end's position and the kernel's reach) */
    int64_t last =
        this_region->offset + (this_region->end - this_region->start);

    if (is_warped(this_region)) {
      uint32_t fr;
      pos_at(this_region, this_region->end, &last, &fr);
      last += REACH;
    }

    const uint64_t ahead = s > frame ? s - frame : 0;
    if (away + (int64_t)ahead < LOOK && (int64_t)s < last) {
      w[got++] = (WANT){this_region->sample, s, back};
    }
  }

  return got;
}

static CUE *cue_for(DAW_CLIP_PLAYER *player, const DAW_SAMPLE *sample,
                    uint64_t frame, int back) {
  for (int i = 0; i < CUES; i++) {
    CUE *cue = &player->cue[i];
    if (cue->slot >= 0 && cue->sample == sample && cue->next == frame &&
        cue->back == back) {
      return cue;
    }
  }

  return NULL;
}

static CUE *cue_claim(DAW_CLIP_PLAYER *player, const DAW_SAMPLE *sample,
                      uint64_t frame, int back) {
  for (int i = 0; i < CUES; i++) {
    CUE *cue = &player->cue[i];
    if (cue->slot < 0) {
      cue->slot = back ? daw_stream_claim_back(player->streams, sample, frame)
                       : daw_stream_claim(player->streams, sample, frame);
      if (cue->slot < 0) {
        return NULL;
      }

      cue->sample = sample;
      cue->next = frame;
      cue->back = back;

      return cue;
    }
  }

  return NULL;
}

/* the slots made to match what's wanted from the block at p on: the
 * others let go, the missing ones claimed */
static void cue_ahead(DAW_CLIP_PLAYER *player, const DAW_AUDIO_REGION *region,
                      size_t count, const DAW_TRANSPORT *transport) {
  WANT w[CUES];
  size_t part =
      wants_from(player, region, count, transport->frame, 0, w, CUES - 1);

  /* at the loop's end itself too: the next block is its start */
  if (transport->playing && transport->looping &&
      transport->loop_end >= transport->frame &&
      transport->loop_end - transport->frame < LOOK) {
    part += wants_from(player, region, count, transport->loop_start,
                       transport->loop_end - transport->frame, w + part, 1);
  }

  for (int i = 0; i < CUES; i++) {
    CUE *cue = &player->cue[i];
    int wanted = 0;

    for (size_t j = 0; j < part && !wanted; j++) {
      wanted = cue->sample == w[j].sample && cue->next == w[j].frame &&
               cue->back == w[j].back;
    }

    if (cue->slot >= 0 && !wanted) {
      cue_free(player, cue);
    }
  }

  for (size_t j = 0; j < part; j++) {
    if (!cue_for(player, w[j].sample, w[j].frame, w[j].back)) {
      cue_claim(player, w[j].sample, w[j].frame, w[j].back);
    }
  }
}

void daw_clips_cue(DAW_CLIP_PLAYER *player, const DAW_AUDIO_REGION *region,
                   size_t count, const DAW_TRANSPORT *transport) {
  if (player->streams) {
    cue_ahead(player, region, count, transport);
  }
}

/* --- playing ----------------------------------------------------------------
 */

/* frames [`frame`, frame + len) of a sample into dst: the head's from memory,
 * the rest from its slot (claimed now if nothing was ahead: silence until the
 * reader catches up) */
static void fetch(DAW_CLIP_PLAYER *player, const DAW_SAMPLE *sample,
                  uint64_t frame, uint32_t len, float *dst) {
  const uint32_t ch = sample->channels;
  uint32_t idx = 0;

  if (frame < sample->frame_count) {
    uint64_t have = sample->frame_count - frame;
    idx = have < len ? (uint32_t)have : len;
    memcpy(dst, sample->frames + frame * ch, (size_t)idx * ch * sizeof(float));
  }

  if (idx == len) {
    return;
  }

  float *rest = dst + (size_t)idx * ch;
  const uint64_t from = frame + idx;
  CUE *cue = sample->streamed && player->streams
                 ? cue_for(player, sample, from, 0)
                 : NULL;

  if (!cue && sample->streamed && player->streams) {
    cue = cue_claim(player, sample, from, 0);
  }

  if (!cue) {
    memset(rest, 0, (size_t)(len - idx) * ch * sizeof(float));
    return;
  }

  daw_stream_fetch(player->streams, cue->slot, from, len - idx, rest);
  cue->next = from + (len - idx);
}

/* the same in the sample's mirror: its slot first, then the head from
 * memory, backwards */
static void fetch_back(DAW_CLIP_PLAYER *player, const DAW_SAMPLE *sample,
                       uint64_t frame, uint32_t len, float *dst) {
  const uint32_t ch = sample->channels;
  const uint64_t head = mirror_head(sample);
  uint32_t count = 0;

  if (frame < head) {
    count = head - frame < len ? (uint32_t)(head - frame) : len;
    CUE *cue = sample->streamed && player->streams
                   ? cue_for(player, sample, frame, 1)
                   : NULL;

    if (!cue && sample->streamed && player->streams) {
      cue = cue_claim(player, sample, frame, 1);
    }

    if (cue) {
      daw_stream_fetch(player->streams, cue->slot, frame, count, dst);
      cue->next = frame + count;
    }

    else {
      memset(dst, 0, (size_t)count * ch * sizeof(float));
    }
  }

  for (; count < len; count++) {
    const uint64_t at = frame + count;
    float *to = dst + (size_t)count * ch;

    if (at < sample->total) {
      memcpy(to, sample->frames + (sample->total - 1 - at) * ch,
             ch * sizeof(float));
    }

    else {
      memset(to, 0, ch * sizeof(float));
    }
  }
}

/* the sample's frames [lo, hi) in the window (slid on: what's behind
 * dropped, only what's new past its end read); NULL past its room */
static const float *window(DAW_CLIP_PLAYER *player, const DAW_SAMPLE *sample,
                           int back, int64_t lo, int64_t hi) {
  const uint32_t ch = sample->channels;
  if (hi - lo > WINDOW || ch > 2) {
    return NULL;
  }

  if (window_goes_on(player, sample, back, lo)) {
    const uint32_t drop = (uint32_t)(lo - player->win_lo);
    memmove(player->win, player->win + (size_t)drop * ch,
            (size_t)(player->win_n - drop) * ch * sizeof(float));
    player->win_lo = lo;
    player->win_n -= drop;
  }

  else {
    player->win_sample = sample;
    player->win_back = back;
    player->win_lo = lo;
    player->win_n = 0;
  }

  int64_t frame = player->win_lo + player->win_n;
  while (frame < hi) {
    float *dst = player->win + (size_t)player->win_n * ch;
    const int64_t want = hi - frame;

    if (frame < 0) {
      /* before the sample: silence */
      const int64_t z = -frame < want ? -frame : want;
      memset(dst, 0, (size_t)z * ch * sizeof(float));
      player->win_n += (uint32_t)z;
      frame += z;
      continue;
    }

    const uint32_t len = want < DAW_MAX_BLOCK ? (uint32_t)want : DAW_MAX_BLOCK;
    if (back) {
      fetch_back(player, sample, (uint64_t)frame, len, dst);
    }

    else {
      fetch(player, sample, (uint64_t)frame, len, dst);
    }

    player->win_n += len;
    frame += len;
  }

  return player->win;
}

/* the gain at timeline `frame` of `region`: its own and its fades' (from its
 * clip's edges: a warped clip is several regions) */
static float gain_at(const DAW_AUDIO_REGION *region, int64_t frame) {
  float gain = region->gain;
  const int64_t in = frame - region->clip_start;
  const int64_t out = region->clip_end - frame;

  if (in < region->fade_in) {
    gain *= daw_clip_fade((float)in / (float)region->fade_in, region->k_in);
  }

  if (out < region->fade_out) {
    gain *= daw_clip_fade((float)out / (float)region->fade_out, region->k_out);
  }

  return gain;
}

void daw_clips_process(DAW_CLIP_PLAYER *player, const DAW_AUDIO_REGION *region,
                       size_t count, float *out, uint32_t frames,
                       const DAW_TRANSPORT *transport) {
  memset(out, 0, (size_t)frames * 2 * sizeof(float));
  daw_clips_cue(player, region, count, transport);

  if (!transport->playing) {
    return;
  }

  const int64_t a = transport->frame;
  const int64_t b = transport->frame + frames;

  for (size_t i = 0; i < count; i++) {
    const DAW_AUDIO_REGION *this_region = &region[i];
    if (this_region->start >= b) {
      break;
    }

    if (this_region->end <= a) {
      continue;
    }

    const int64_t from = this_region->start > a ? this_region->start : a;
    const int64_t to = this_region->end < b ? this_region->end : b;
    const uint32_t len = (uint32_t)(to - from);
    const uint32_t ch = this_region->sample->channels;
    const float *src = player->frames;

    if (!is_warped(this_region)) {
      const uint64_t at =
          (uint64_t)(this_region->offset + (from - this_region->start));
      if (backward(this_region)) {
        fetch_back(player, this_region->sample, at, len, player->frames);
      }

      else {
        fetch(player, this_region->sample, at, len, player->frames);
      }
    }

    else {
      /* warped: read at its speed through the varispeed sinc */
      int64_t frame;
      int64_t lo;
      int64_t hi;
      uint32_t fr;
      pos_at(this_region, from, &frame, &fr);
      udsp_vsinc_span(&player->vs, frame, fr, this_region->step, len, &lo, &hi);
      const float *w =
          this_region->step <= DAW_CLIP_SPEED_MAX * DAW_CLIP_STEP_ONE
              ? window(player, this_region->sample, backward(this_region), lo,
                       hi)
              : NULL;

      if (!w) {
        continue; /* too fast to read: silent */
      }

      udsp_vsinc_run(&player->vs, w, ch, lo, (size_t)(hi - lo), frame, fr,
                     this_region->step, player->out, ch, len);
      src = player->out;
    }

    float *o = out + (size_t)(from - a) * 2;
    const int swap = (this_region->fx & DAW_CLIP_SWAP) != 0;
    const int mono = (this_region->fx & DAW_CLIP_MONO) != 0;

    for (uint32_t k = 0; k < len; k++) {
      const float gain = gain_at(this_region, from + k);
      const float *x = src + (size_t)k * ch;
      float left = x[swap ? ch - 1 : 0];
      float right = x[swap ? 0 : ch - 1];

      if (mono) {
        left = right = 0.5f * (left + right);
      }

      o[2 * k] += left * gain;
      o[2 * k + 1] += right * gain;
    }
  }

  if (player->streams) {
    /* what this block moved on to: the slots for the next one */
    DAW_TRANSPORT next = *transport;
    next.frame = b;
    cue_ahead(player, region, count, &next);
  }
}
