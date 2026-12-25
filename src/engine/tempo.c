#include "tempo.h"

#include <stdlib.h>
#include <string.h>

DAW_TEMPO daw_tempo_bpm(uint32_t bpm_milli, uint32_t rate) {
  DAW_TEMPO tempo = {(uint64_t)rate * 60u * 1000u,
                     (uint64_t)bpm_milli * DAW_PPQN};
  if (bpm_milli == 0 || rate == 0) {
    tempo.num = 0;
    tempo.den = 1;
  }

  return tempo;
}

/* floor of a / b for a signed a, b > 0 */
static int64_t floor_div(__int128 a, __int128 b) {
  __int128 q = a / b;
  if (a % b != 0 && a < 0) {
    q--;
  }

  return (int64_t)q;
}

int64_t daw_tempo_frame(DAW_TEMPO tempo, int64_t tick) {
  return floor_div((__int128)tick * (__int128)tempo.num, (__int128)tempo.den);
}

int64_t daw_tempo_tick(DAW_TEMPO tempo, int64_t frame) {
  if (tempo.num == 0) {
    return 0;
  }

  /* ceil(frame * den / num), then down while the tick before still
   * reaches frame (floor rounding makes the inverse inexact) */
  __int128 a = (__int128)frame * (__int128)tempo.den;
  int64_t tick = -floor_div(-a, (__int128)tempo.num);

  while (daw_tempo_frame(tempo, tick - 1) >= frame) {
    tick--;
  }

  while (daw_tempo_frame(tempo, tick) < frame) {
    tick++;
  }

  return tick;
}

int daw_tempo_meter_ok(uint32_t count, uint32_t d) {
  return count >= 1 && count <= 64 && d >= 1 && d <= 32 && (d & (d - 1)) == 0;
}

uint32_t daw_tempo_bpm_milli(DAW_TEMPO tempo, uint32_t rate) {
  if (!tempo.num || !tempo.den) {
    return 0;
  }

  /* bpm = rate * 60 / (frames a beat) = rate * 60 * den / (num * PPQN) */
  const __int128 a = (__int128)rate * 60000 * tempo.den;
  const __int128 b = (__int128)tempo.num * DAW_PPQN;
  const __int128 q = (a + b / 2) / b;

  return q > UINT32_MAX ? UINT32_MAX : (uint32_t)q;
}

int daw_tempo_map_init(DAW_TEMPO_MAP *tempo_map, DAW_TEMPO tempo) {
  tempo_map->segs = malloc(4 * sizeof(*tempo_map->segs));
  tempo_map->n = tempo_map->segs ? 1 : 0;
  tempo_map->cap = tempo_map->segs ? 4 : 0;

  if (tempo_map->segs) {
    tempo_map->segs[0] = (DAW_TEMPO_SEG){0, 0, tempo, 4, 4, 0, 0};
  }

  return tempo_map->segs != NULL;
}

void daw_tempo_map_fini(DAW_TEMPO_MAP *tempo_map) {
  free(tempo_map->segs);
  memset(tempo_map, 0, sizeof(*tempo_map));
}

int daw_tempo_map_copy(DAW_TEMPO_MAP *dst, const DAW_TEMPO_MAP *src) {
  dst->segs = malloc((src->n ? src->n : 1) * sizeof(*dst->segs));
  if (!dst->segs) {
    dst->n = dst->cap = 0;
    return 0;
  }

  memcpy(dst->segs, src->segs, src->n * sizeof(*dst->segs));
  dst->n = dst->cap = src->n;
  return 1;
}

/* each segment's frame from the one before it; through a ramp with the
 * fraction carried (32 bits of it), so its steps' floors don't add up */
static void reframe(DAW_TEMPO_MAP *tempo_map) {
  __int128 acc = 0; /* the exact frame << 32 */
  for (size_t i = 1; i < tempo_map->n; i++) {
    const DAW_TEMPO_SEG *seg = &tempo_map->segs[i - 1];
    const int64_t len = tempo_map->segs[i].tick - seg->tick;

    if (seg->step || seg->ramp) {
      if (!seg->step) {
        acc = (__int128)seg->frame << 32;
      }

      acc += ((__int128)len * (__int128)seg->rate.num << 32) /
             (__int128)seg->rate.den;
      tempo_map->segs[i].frame = (int64_t)(acc >> 32);
    }

    else {
      tempo_map->segs[i].frame = seg->frame + daw_tempo_frame(seg->rate, len);
    }
  }
}

/* the ramps' steps out: only the points left */
static void strip(DAW_TEMPO_MAP *tempo_map) {
  size_t j = 0;
  for (size_t i = 0; i < tempo_map->n; i++) {
    if (!tempo_map->segs[i].step) {
      tempo_map->segs[j++] = tempo_map->segs[i];
    }
  }

  tempo_map->n = j;
}

/* a ramp of len ticks: its step's length and their number */
static int64_t step_len(int64_t len) {
  const int64_t most = (int64_t)DAW_TEMPO_STEP * DAW_TEMPO_RAMP_STEPS;
  return (int64_t)DAW_TEMPO_STEP * ((len + most - 1) / most);
}

static size_t ramp_steps(const DAW_TEMPO_SEG *a, const DAW_TEMPO_SEG *b) {
  if (!a->ramp || (unsigned __int128)a->rate.num * b->rate.den ==
                      (unsigned __int128)b->rate.num * a->rate.den) {
    return 0; /* a flat ramp: nothing to step */
  }

  const int64_t len = b->tick - a->tick;
  const int64_t len_at = step_len(len);
  /* from half a step in, a step on: the point plays the first half */
  return len > len_at / 2 ? (size_t)((len - len_at / 2 + len_at - 1) / len_at)
                          : 0;
}

typedef unsigned __int128 U128;

static U128 gcd(U128 a, U128 b) {
  while (b) {
    const U128 wide = a % b;
    a = b;
    b = wide;
  }

  return a;
}

/* the rate p/q of the way from a's to b's, linear in BPM (1 / rate):
 * q * an * bn / ((q - p) * ad * bn + p * bd * an), cut to 64 bits */
static DAW_TEMPO between(DAW_TEMPO a, DAW_TEMPO b, int64_t p, int64_t q) {
  while (q >= (int64_t)1 << 24) {
    /* x's precision: 24 bits is plenty */
    p >>= 1;
    q >>= 1;
  }

  U128 an = a.num;
  U128 ad = a.den;
  U128 bn = b.num;
  U128 bd = b.den;

  while ((an | ad | bn | bd) >> 48) {
    /* past any real rate: coarser */
    an = an >> 1 | 1;
    ad = ad >> 1 | 1;
    bn = bn >> 1 | 1;
    bd = bd >> 1 | 1;
  }

  U128 wide = (U128)q * an * bn;
  U128 other_wide = (U128)(q - p) * ad * bn + (U128)p * bd * an;
  const U128 this_wide = gcd(wide, other_wide);

  wide /= this_wide;
  other_wide /= this_wide;

  while ((wide | other_wide) >> 63) {
    wide >>= 1;
    other_wide >>= 1;
  }

  return (DAW_TEMPO){(uint64_t)(wide ? wide : 1),
                     (uint64_t)(other_wide ? other_wide : 1)};
}

/* the steps of the ramps into a stripped map, then the frames; 0 out of
 * memory (the map then plays the points as steps) */
static int expand(DAW_TEMPO_MAP *tempo_map) {
  size_t add = 0;
  for (size_t i = 0; i + 1 < tempo_map->n; i++) {
    add += ramp_steps(&tempo_map->segs[i], &tempo_map->segs[i + 1]);
  }

  if (add) {
    DAW_TEMPO_SEG *segs = malloc((tempo_map->n + add) * sizeof *segs);
    if (!segs) {
      reframe(tempo_map);
      return 0;
    }

    size_t j = 0;
    for (size_t i = 0; i < tempo_map->n; i++) {
      const DAW_TEMPO_SEG *seg = &tempo_map->segs[i];
      segs[j++] = *seg;
      const size_t idx =
          i + 1 < tempo_map->n ? ramp_steps(seg, &tempo_map->segs[i + 1]) : 0;
      const int64_t len = idx ? tempo_map->segs[i + 1].tick - seg->tick : 0;
      const int64_t len_at = idx ? step_len(len) : 0;

      for (size_t x = 0; x < idx; x++) {
        /* each step the line's tempo at its middle */
        const int64_t at = len_at / 2 + (int64_t)x * len_at;
        const int64_t to = at + len_at < len ? at + len_at : len;

        segs[j] = *seg;
        segs[j].tick = seg->tick + at;
        segs[j].rate =
            between(seg->rate, tempo_map->segs[i + 1].rate, at + to, 2 * len);
        segs[j].ramp = 0;
        segs[j++].step = 1;
      }
    }

    free(tempo_map->segs);
    tempo_map->segs = segs;
    tempo_map->n = tempo_map->cap = j;
  }

  reframe(tempo_map);
  return 1;
}

int daw_tempo_map_set(DAW_TEMPO_MAP *tempo_map, int64_t tick, DAW_TEMPO tempo,
                      uint32_t beats_per_bar) {
  return daw_tempo_map_set_meter(tempo_map, tick, tempo, beats_per_bar, 4);
}

int daw_tempo_map_set_meter(DAW_TEMPO_MAP *tempo_map, int64_t tick,
                            DAW_TEMPO tempo, uint32_t beats_per_bar,
                            uint32_t beat_unit) {
  if (tick < 0 || tempo.num == 0 || tempo.den == 0 ||
      !daw_tempo_meter_ok(beats_per_bar, beat_unit)) {
    return 0;
  }

  strip(tempo_map);
  size_t i = 0;

  while (i < tempo_map->n && tempo_map->segs[i].tick < tick) {
    i++;
  }

  uint32_t ramp = 0;
  if (i == tempo_map->n || tempo_map->segs[i].tick != tick) {
    if (tempo_map->n == tempo_map->cap) {
      size_t new_cap = tempo_map->cap ? tempo_map->cap * 2 : 4;
      DAW_TEMPO_SEG *grown = realloc(tempo_map->segs, new_cap * sizeof(*grown));

      if (!grown) {
        expand(tempo_map);
        return 0;
      }

      tempo_map->segs = grown;
      tempo_map->cap = new_cap;
    }

    memmove(&tempo_map->segs[i + 1], &tempo_map->segs[i],
            (tempo_map->n - i) * sizeof(*tempo_map->segs));
    tempo_map->n++;
  }

  else {
    ramp = tempo_map->segs[i].ramp;
  }

  tempo_map->segs[i] =
      (DAW_TEMPO_SEG){tick, 0, tempo, beats_per_bar, beat_unit, ramp, 0};
  return expand(tempo_map);
}

int daw_tempo_map_remove(DAW_TEMPO_MAP *tempo_map, size_t i) {
  if (i == 0 || i >= tempo_map->n || tempo_map->segs[i].step) {
    return 0;
  }

  const int64_t tick = tempo_map->segs[i].tick;
  strip(tempo_map);

  for (i = 1; i < tempo_map->n && tempo_map->segs[i].tick != tick; i++) {
  }

  if (i >= tempo_map->n) {
    expand(tempo_map);
    return 0;
  }

  memmove(&tempo_map->segs[i], &tempo_map->segs[i + 1],
          (tempo_map->n - i - 1) * sizeof(*tempo_map->segs));
  tempo_map->n--;
  expand(tempo_map);

  return 1;
}

int daw_tempo_map_set_ramp(DAW_TEMPO_MAP *tempo_map, int64_t tick, int on) {
  strip(tempo_map);
  int found = 0;

  for (size_t i = 0; i < tempo_map->n; i++) {
    if (tempo_map->segs[i].tick == tick) {
      tempo_map->segs[i].ramp = on != 0;
      found = 1;
    }
  }

  return expand(tempo_map) && found;
}

const DAW_TEMPO_SEG *daw_tempo_map_at(const DAW_TEMPO_MAP *tempo_map,
                                      int64_t tick) {
  size_t lo = 0;
  size_t hi = tempo_map->n;

  while (hi - lo > 1) {
    size_t mid = (lo + hi) / 2;
    if (tempo_map->segs[mid].tick <= tick) {
      lo = mid;
    }

    else {
      hi = mid;
    }
  }

  return &tempo_map->segs[lo];
}

const DAW_TEMPO_SEG *daw_tempo_map_point(const DAW_TEMPO_MAP *tempo_map,
                                         int64_t tick) {
  const DAW_TEMPO_SEG *seg = daw_tempo_map_at(tempo_map, tick);
  while (seg->step && seg > tempo_map->segs) {
    seg--;
  }

  return seg;
}

const DAW_TEMPO_SEG *daw_tempo_map_next(const DAW_TEMPO_MAP *tempo_map,
                                        const DAW_TEMPO_SEG *seg) {
  const DAW_TEMPO_SEG *end = tempo_map->segs + tempo_map->n;
  for (seg++; seg < end && seg->step; seg++) {
  }

  return seg < end ? seg : NULL;
}

int64_t daw_tempo_map_frame(const DAW_TEMPO_MAP *tempo_map, int64_t tick) {
  const DAW_TEMPO_SEG *seg = daw_tempo_map_at(tempo_map, tick);
  return seg->frame + daw_tempo_frame(seg->rate, tick - seg->tick);
}

int64_t daw_tempo_map_tick(const DAW_TEMPO_MAP *tempo_map, int64_t frame) {
  size_t lo = 0;
  size_t hi = tempo_map->n;

  while (hi - lo > 1) {
    size_t mid = (lo + hi) / 2;
    if (tempo_map->segs[mid].frame <= frame) {
      lo = mid;
    }

    else {
      hi = mid;
    }
  }

  const DAW_TEMPO_SEG *seg = &tempo_map->segs[lo];
  int64_t tick = seg->tick + daw_tempo_tick(seg->rate, frame - seg->frame);

  /* a segment so short its next one starts on the same frame */
  if (lo + 1 < tempo_map->n && tick > tempo_map->segs[lo + 1].tick) {
    tick = tempo_map->segs[lo + 1].tick;
  }

  return tick;
}

int64_t daw_tempo_map_beat(const DAW_TEMPO_MAP *tempo_map, int64_t tick,
                           int *bar) {
  const DAW_TEMPO_SEG *seg = daw_tempo_map_point(tempo_map, tick);
  const DAW_TEMPO_SEG *next = daw_tempo_map_next(tempo_map, seg);
  const int64_t len = daw_tempo_seg_beat(seg);
  int64_t rel = tick - seg->tick;
  int64_t beat = rel <= 0 ? 0 : (rel + len - 1) / len;
  int64_t at = seg->tick + beat * len;

  if (next && at >= next->tick) {
    *bar = 1;
    return next->tick;
  }

  *bar = beat % seg->beats_per_bar == 0;
  return at;
}

void daw_tempo_map_bbt(const DAW_TEMPO_MAP *tempo_map, int64_t tick,
                       int64_t *bar, int64_t *beat, int64_t *rest) {
  int64_t bars = 0;
  tick = tick < 0 ? 0 : tick;
  const DAW_TEMPO_SEG *seg = tempo_map->segs;
  const DAW_TEMPO_SEG *next;

  for (; (next = daw_tempo_map_next(tempo_map, seg)) && next->tick <= tick;
       seg = next) {
    const int64_t len = daw_tempo_seg_bar(seg);
    bars += (next->tick - seg->tick + len - 1) / len;
  }

  const int64_t len = daw_tempo_seg_beat(seg);
  int64_t rel = tick - seg->tick;

  *bar = bars + rel / len / seg->beats_per_bar + 1;
  *beat = rel / len % seg->beats_per_bar + 1;
  *rest = rel % len;
}
