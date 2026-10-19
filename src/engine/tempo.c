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
    m->segs[0] = (DAW_TEMPO_SEG){0, 0, t, 4, 4};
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

/* each segment's frame from the one before it */
static void reframe(DAW_TEMPO_MAP *m) {
  for (size_t i = 1; i < m->n; i++) {
    const DAW_TEMPO_SEG *p = &m->segs[i - 1];
    m->segs[i].frame =
        p->frame + daw_tempo_frame(p->rate, m->segs[i].tick - p->tick);
  }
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
  size_t i = 0;
  while (i < m->n && m->segs[i].tick < tick) {
    i++;
  }
  if (i == m->n || m->segs[i].tick != tick) {
    if (m->n == m->cap) {
      size_t c = m->cap ? m->cap * 2 : 4;
      DAW_TEMPO_SEG *s = realloc(m->segs, c * sizeof(*s));
      if (!s) {
        return 0;
      }
      m->segs = s;
      m->cap = c;
    }
    memmove(&m->segs[i + 1], &m->segs[i], (m->n - i) * sizeof(*m->segs));
    m->n++;
  }
  m->segs[i] = (DAW_TEMPO_SEG){tick, 0, t, beats_per_bar, beat_unit};
  reframe(m);
  return 1;
}

int daw_tempo_map_remove(DAW_TEMPO_MAP *m, size_t i) {
  if (i == 0 || i >= m->n) {
    return 0;
  }
  memmove(&m->segs[i], &m->segs[i + 1], (m->n - i - 1) * sizeof(*m->segs));
  m->n--;
  reframe(m);
  return 1;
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
  const DAW_TEMPO_SEG *s = daw_tempo_map_at(m, tick);
  const int64_t len = daw_tempo_seg_beat(s);
  int64_t rel = tick - s->tick;
  int64_t beat = rel <= 0 ? 0 : (rel + len - 1) / len;
  int64_t at = s->tick + beat * len;
  if (s + 1 < m->segs + m->n && at >= s[1].tick) {
    *bar = 1;
    return s[1].tick;
  }
  *bar = beat % s->beats_per_bar == 0;
  return at;
}

void daw_tempo_map_bbt(const DAW_TEMPO_MAP *m, int64_t tick, int64_t *bar,
                       int64_t *beat, int64_t *rest) {
  int64_t bars = 0;
  tick = tick < 0 ? 0 : tick;
  size_t i = 0;
  for (; i + 1 < m->n && m->segs[i + 1].tick <= tick; i++) {
    const int64_t len = daw_tempo_seg_bar(&m->segs[i]);
    bars += (m->segs[i + 1].tick - m->segs[i].tick + len - 1) / len;
  }
  const DAW_TEMPO_SEG *s = &m->segs[i];
  const int64_t len = daw_tempo_seg_beat(s);
  int64_t rel = tick - s->tick;
  *bar = bars + rel / len / s->beats_per_bar + 1;
  *beat = rel / len % s->beats_per_bar + 1;
  *rest = rel % len;
}
