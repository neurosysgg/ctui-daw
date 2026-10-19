#include "tempo.h"

#include <stdlib.h>
#include <string.h>

DAW_TEMPO daw_tempo_bpm(uint32_t bpm_milli, uint32_t rate) {
  DAW_TEMPO t = {(uint64_t)rate * 60u * 1000u, (uint64_t)bpm_milli * DAW_PPQN};
  if (bpm_milli == 0 || rate == 0) {
    t.num = 0;
    t.den = 1;
  }
  return t;
}

/* floor of a / b for a signed a, b > 0 */
static int64_t floor_div(__int128 a, __int128 b) {
  __int128 q = a / b;
  if (a % b != 0 && a < 0) {
    q--;
  }
  return (int64_t)q;
}

int64_t daw_tempo_frame(DAW_TEMPO t, int64_t tick) {
  return floor_div((__int128)tick * (__int128)t.num, (__int128)t.den);
}

int64_t daw_tempo_tick(DAW_TEMPO t, int64_t frame) {
  if (t.num == 0) {
    return 0;
  }
  /* ceil(frame * den / num), then down while the tick before still
   * reaches frame (floor rounding makes the inverse inexact) */
  __int128 a = (__int128)frame * (__int128)t.den;
  int64_t tick = -floor_div(-a, (__int128)t.num);
  while (daw_tempo_frame(t, tick - 1) >= frame) {
    tick--;
  }
  while (daw_tempo_frame(t, tick) < frame) {
    tick++;
  }
  return tick;
}

int daw_tempo_meter_ok(uint32_t n, uint32_t d) {
  return n >= 1 && n <= 64 && d >= 1 && d <= 32 && (d & (d - 1)) == 0;
}

uint32_t daw_tempo_bpm_milli(DAW_TEMPO t, uint32_t rate) {
  if (!t.num || !t.den) {
    return 0;
  }
  /* bpm = rate * 60 / (frames a beat) = rate * 60 * den / (num * PPQN) */
  const __int128 a = (__int128)rate * 60000 * t.den;
  const __int128 b = (__int128)t.num * DAW_PPQN;
  const __int128 q = (a + b / 2) / b;
  return q > UINT32_MAX ? UINT32_MAX : (uint32_t)q;
}

int daw_tempo_map_init(DAW_TEMPO_MAP *m, DAW_TEMPO t) {
  m->segs = malloc(4 * sizeof(*m->segs));
  m->n = m->segs ? 1 : 0;
  m->cap = m->segs ? 4 : 0;
  if (m->segs) {
    m->segs[0] = (DAW_TEMPO_SEG){0, 0, t, 4, 4, 0, 0};
  }
  return m->segs != NULL;
}

void daw_tempo_map_fini(DAW_TEMPO_MAP *m) {
  free(m->segs);
  memset(m, 0, sizeof(*m));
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
static void reframe(DAW_TEMPO_MAP *m) {
  __int128 acc = 0; /* the exact frame << 32 */
  for (size_t i = 1; i < m->n; i++) {
    const DAW_TEMPO_SEG *p = &m->segs[i - 1];
    const int64_t len = m->segs[i].tick - p->tick;
    if (p->step || p->ramp) {
      if (!p->step) {
        acc = (__int128)p->frame << 32;
      }
      acc +=
          ((__int128)len * (__int128)p->rate.num << 32) / (__int128)p->rate.den;
      m->segs[i].frame = (int64_t)(acc >> 32);
    } else {
      m->segs[i].frame = p->frame + daw_tempo_frame(p->rate, len);
    }
  }
}

/* the ramps' steps out: only the points left */
static void strip(DAW_TEMPO_MAP *m) {
  size_t j = 0;
  for (size_t i = 0; i < m->n; i++) {
    if (!m->segs[i].step) {
      m->segs[j++] = m->segs[i];
    }
  }
  m->n = j;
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
  const int64_t len = b->tick - a->tick, st = step_len(len);
  /* from half a step in, a step on: the point plays the first half */
  return len > st / 2 ? (size_t)((len - st / 2 + st - 1) / st) : 0;
}

typedef unsigned __int128 U128;

static U128 gcd(U128 a, U128 b) {
  while (b) {
    const U128 t = a % b;
    a = b;
    b = t;
  }
  return a;
}

/* the rate p/q of the way from a's to b's, linear in BPM (1 / rate):
 * q * an * bn / ((q - p) * ad * bn + p * bd * an), cut to 64 bits */
static DAW_TEMPO between(DAW_TEMPO a, DAW_TEMPO b, int64_t p, int64_t q) {
  while (q >= (int64_t)1 << 24) { /* x's precision: 24 bits is plenty */
    p >>= 1;
    q >>= 1;
  }
  U128 an = a.num, ad = a.den, bn = b.num, bd = b.den;
  while ((an | ad | bn | bd) >> 48) { /* past any real rate: coarser */
    an = an >> 1 | 1;
    ad = ad >> 1 | 1;
    bn = bn >> 1 | 1;
    bd = bd >> 1 | 1;
  }
  U128 n = (U128)q * an * bn;
  U128 d = (U128)(q - p) * ad * bn + (U128)p * bd * an;
  const U128 g = gcd(n, d);
  n /= g;
  d /= g;
  while ((n | d) >> 63) {
    n >>= 1;
    d >>= 1;
  }
  return (DAW_TEMPO){(uint64_t)(n ? n : 1), (uint64_t)(d ? d : 1)};
}

/* the steps of the ramps into a stripped map, then the frames; 0 out of
 * memory (the map then plays the points as steps) */
static int expand(DAW_TEMPO_MAP *m) {
  size_t add = 0;
  for (size_t i = 0; i + 1 < m->n; i++) {
    add += ramp_steps(&m->segs[i], &m->segs[i + 1]);
  }
  if (add) {
    DAW_TEMPO_SEG *segs = malloc((m->n + add) * sizeof *segs);
    if (!segs) {
      reframe(m);
      return 0;
    }
    size_t j = 0;
    for (size_t i = 0; i < m->n; i++) {
      const DAW_TEMPO_SEG *a = &m->segs[i];
      segs[j++] = *a;
      const size_t k = i + 1 < m->n ? ramp_steps(a, &m->segs[i + 1]) : 0;
      const int64_t len = k ? m->segs[i + 1].tick - a->tick : 0;
      const int64_t st = k ? step_len(len) : 0;
      for (size_t x = 0; x < k; x++) {
        /* each step the line's tempo at its middle */
        const int64_t at = st / 2 + (int64_t)x * st;
        const int64_t to = at + st < len ? at + st : len;
        segs[j] = *a;
        segs[j].tick = a->tick + at;
        segs[j].rate = between(a->rate, m->segs[i + 1].rate, at + to, 2 * len);
        segs[j].ramp = 0;
        segs[j++].step = 1;
      }
    }
    free(m->segs);
    m->segs = segs;
    m->n = m->cap = j;
  }
  reframe(m);
  return 1;
}

int daw_tempo_map_set(DAW_TEMPO_MAP *m, int64_t tick, DAW_TEMPO t,
                      uint32_t beats_per_bar) {
  return daw_tempo_map_set_meter(m, tick, t, beats_per_bar, 4);
}

int daw_tempo_map_set_meter(DAW_TEMPO_MAP *m, int64_t tick, DAW_TEMPO t,
                            uint32_t beats_per_bar, uint32_t beat_unit) {
  if (tick < 0 || t.num == 0 || t.den == 0 ||
      !daw_tempo_meter_ok(beats_per_bar, beat_unit)) {
    return 0;
  }
  strip(m);
  size_t i = 0;
  while (i < m->n && m->segs[i].tick < tick) {
    i++;
  }
  uint32_t ramp = 0;
  if (i == m->n || m->segs[i].tick != tick) {
    if (m->n == m->cap) {
      size_t c = m->cap ? m->cap * 2 : 4;
      DAW_TEMPO_SEG *s = realloc(m->segs, c * sizeof(*s));
      if (!s) {
        expand(m);
        return 0;
      }
      m->segs = s;
      m->cap = c;
    }
    memmove(&m->segs[i + 1], &m->segs[i], (m->n - i) * sizeof(*m->segs));
    m->n++;
  } else {
    ramp = m->segs[i].ramp;
  }
  m->segs[i] = (DAW_TEMPO_SEG){tick, 0, t, beats_per_bar, beat_unit, ramp, 0};
  return expand(m);
}

int daw_tempo_map_remove(DAW_TEMPO_MAP *m, size_t i) {
  if (i == 0 || i >= m->n || m->segs[i].step) {
    return 0;
  }
  const int64_t tick = m->segs[i].tick;
  strip(m);
  for (i = 1; i < m->n && m->segs[i].tick != tick; i++) {
  }
  if (i >= m->n) {
    expand(m);
    return 0;
  }
  memmove(&m->segs[i], &m->segs[i + 1], (m->n - i - 1) * sizeof(*m->segs));
  m->n--;
  expand(m);
  return 1;
}

int daw_tempo_map_set_ramp(DAW_TEMPO_MAP *m, int64_t tick, int on) {
  strip(m);
  int found = 0;
  for (size_t i = 0; i < m->n; i++) {
    if (m->segs[i].tick == tick) {
      m->segs[i].ramp = on != 0;
      found = 1;
    }
  }
  return expand(m) && found;
}

const DAW_TEMPO_SEG *daw_tempo_map_at(const DAW_TEMPO_MAP *m, int64_t tick) {
  size_t lo = 0, hi = m->n;
  while (hi - lo > 1) {
    size_t mid = (lo + hi) / 2;
    if (m->segs[mid].tick <= tick) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  return &m->segs[lo];
}

const DAW_TEMPO_SEG *daw_tempo_map_point(const DAW_TEMPO_MAP *m, int64_t tick) {
  const DAW_TEMPO_SEG *s = daw_tempo_map_at(m, tick);
  while (s->step && s > m->segs) {
    s--;
  }
  return s;
}

const DAW_TEMPO_SEG *daw_tempo_map_next(const DAW_TEMPO_MAP *m,
                                        const DAW_TEMPO_SEG *s) {
  const DAW_TEMPO_SEG *end = m->segs + m->n;
  for (s++; s < end && s->step; s++) {
  }
  return s < end ? s : NULL;
}

int64_t daw_tempo_map_frame(const DAW_TEMPO_MAP *m, int64_t tick) {
  const DAW_TEMPO_SEG *s = daw_tempo_map_at(m, tick);
  return s->frame + daw_tempo_frame(s->rate, tick - s->tick);
}

int64_t daw_tempo_map_tick(const DAW_TEMPO_MAP *m, int64_t frame) {
  size_t lo = 0, hi = m->n;
  while (hi - lo > 1) {
    size_t mid = (lo + hi) / 2;
    if (m->segs[mid].frame <= frame) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  const DAW_TEMPO_SEG *s = &m->segs[lo];
  int64_t tick = s->tick + daw_tempo_tick(s->rate, frame - s->frame);
  /* a segment so short its next one starts on the same frame */
  if (lo + 1 < m->n && tick > m->segs[lo + 1].tick) {
    tick = m->segs[lo + 1].tick;
  }
  return tick;
}

int64_t daw_tempo_map_beat(const DAW_TEMPO_MAP *m, int64_t tick, int *bar) {
  const DAW_TEMPO_SEG *s = daw_tempo_map_point(m, tick);
  const DAW_TEMPO_SEG *next = daw_tempo_map_next(m, s);
  const int64_t len = daw_tempo_seg_beat(s);
  int64_t rel = tick - s->tick;
  int64_t beat = rel <= 0 ? 0 : (rel + len - 1) / len;
  int64_t at = s->tick + beat * len;
  if (next && at >= next->tick) {
    *bar = 1;
    return next->tick;
  }
  *bar = beat % s->beats_per_bar == 0;
  return at;
}

void daw_tempo_map_bbt(const DAW_TEMPO_MAP *m, int64_t tick, int64_t *bar,
                       int64_t *beat, int64_t *rest) {
  int64_t bars = 0;
  tick = tick < 0 ? 0 : tick;
  const DAW_TEMPO_SEG *s = m->segs, *next;
  for (; (next = daw_tempo_map_next(m, s)) && next->tick <= tick; s = next) {
    const int64_t len = daw_tempo_seg_bar(s);
    bars += (next->tick - s->tick + len - 1) / len;
  }
  const int64_t len = daw_tempo_seg_beat(s);
  int64_t rel = tick - s->tick;
  *bar = bars + rel / len / s->beats_per_bar + 1;
  *beat = rel / len % s->beats_per_bar + 1;
  *rest = rel % len;
}
