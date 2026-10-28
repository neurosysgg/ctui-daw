#include "tempolane.h"

#include "ui/arrange/arrange.h"

#include <math.h>

static uint32_t bpm_of(const DAW_PROJECT *p, const DAW_TEMPO_SEG *g) {
  return daw_tempo_bpm_milli(g->rate, p->rate);
}

static uint32_t clamp_bpm(int64_t v) {
  return (uint32_t)(v < DAW_ARR_BPM_MIN   ? DAW_ARR_BPM_MIN
                    : v > DAW_ARR_BPM_MAX ? DAW_ARR_BPM_MAX
                                          : v);
}

void daw_ui_tempo_range(const DAW_PROJECT *p, uint32_t *lo, uint32_t *hi) {
  const DAW_TEMPO_MAP *m = &p->tempo;
  int64_t a = INT64_MAX, b = 0;
  for (const DAW_TEMPO_SEG *g = m->segs; g; g = daw_tempo_map_next(m, g)) {
    const int64_t v = bpm_of(p, g);
    a = v < a ? v : a;
    b = v > b ? v : b;
  }
  if (a > b) {
    a = b = 120000;
  }
  int64_t pad = (b - a) / 10;
  if (b - a + 2 * pad < 20000) {
    pad = (20000 - (b - a)) / 2;
  }
  *lo = clamp_bpm(a - pad);
  *hi = clamp_bpm(b + pad);
}

int daw_ui_tempo_dot(uint32_t bpm, uint32_t lo, uint32_t hi, int rows) {
  const int dots = rows * 4;
  if (hi <= lo || dots < 2) {
    return 0;
  }
  const double f = ((double)hi - (double)bpm) / ((double)hi - (double)lo);
  const int y = (int)lround(f * (dots - 1));
  return y < 0 ? 0 : (y >= dots ? dots - 1 : y);
}

uint32_t daw_ui_tempo_y_bpm(double y, uint32_t lo, uint32_t hi, int fine) {
  y = y < 0.0 ? 0.0 : (y > 1.0 ? 1.0 : y);
  const double v = (double)hi - y * ((double)hi - (double)lo);
  const double step = fine ? 10.0 : 1000.0;
  return clamp_bpm((int64_t)(llround(v / step) * (int64_t)step));
}

uint32_t daw_ui_tempo_bpm_at(const DAW_PROJECT *p, int64_t tick) {
  const DAW_TEMPO_MAP *m = &p->tempo;
  const DAW_TEMPO_SEG *a = daw_tempo_map_point(m, tick);
  const DAW_TEMPO_SEG *b = daw_tempo_map_next(m, a);
  const uint32_t b0 = bpm_of(p, a);
  if (!a->ramp || !b || tick <= a->tick) {
    return b0;
  }
  const double x = (double)(tick - a->tick) / (double)(b->tick - a->tick);
  return (uint32_t)llround(b0 + ((double)bpm_of(p, b) - b0) * x);
}

const DAW_TEMPO_SEG *daw_ui_tempo_point_at(const DAW_TEMPO_MAP *m, int64_t tick,
                                           int64_t zoom) {
  const DAW_TEMPO_SEG *best = NULL;
  int64_t best_d = 0;
  zoom = zoom > 0 ? zoom : 1;
  const int64_t mid = tick + zoom / 2;
  for (const DAW_TEMPO_SEG *g = m->segs; g; g = daw_tempo_map_next(m, g)) {
    if (g->tick < tick || g->tick >= tick + zoom) {
      continue;
    }
    const int64_t d = g->tick > mid ? g->tick - mid : mid - g->tick;
    if (!best || d < best_d) {
      best = g;
      best_d = d;
    }
  }
  return best;
}

/* --- edits --------------------------------------------------------------- */

static void touch(DAW_HISTORY *h, DAW_TEMPO_MAP *m) {
  daw_edit_touch_array(h, &m->segs, &m->n, &m->cap, sizeof *m->segs);
}

/* the point starting at tick: its index, -1 none */
static int64_t find(const DAW_TEMPO_MAP *m, int64_t tick) {
  for (size_t i = 0; i < m->n; i++) {
    if (!m->segs[i].step && m->segs[i].tick == tick) {
      return (int64_t)i;
    }
  }
  return -1;
}

int daw_ui_tempo_add(DAW_HISTORY *h, DAW_PROJECT *p, int64_t tick,
                     uint32_t bpm_milli) {
  DAW_TEMPO_MAP *m = &p->tempo;
  if (tick < 0) {
    return 0;
  }
  const DAW_TEMPO_SEG was = *daw_tempo_map_point(m, tick);
  touch(h, m);
  return daw_tempo_map_set_meter(m, tick,
                                 daw_tempo_bpm(clamp_bpm(bpm_milli), p->rate),
                                 was.beats_per_bar, was.beat_unit);
}

int64_t daw_ui_tempo_move(DAW_HISTORY *h, DAW_PROJECT *p, int64_t from,
                          int64_t to, uint32_t bpm_milli) {
  DAW_TEMPO_MAP *m = &p->tempo;
  const int64_t i = find(m, from);
  if (i < 0) {
    return -1;
  }
  const DAW_TEMPO_SEG g = m->segs[i];
  if (i == 0) {
    to = 0;
  } else {
    const DAW_TEMPO_SEG *prev = daw_tempo_map_point(m, from - 1);
    const DAW_TEMPO_SEG *next = daw_tempo_map_next(m, &m->segs[i]);
    to = to <= prev->tick ? prev->tick + 1 : to;
    to = next && to >= next->tick ? next->tick - 1 : to;
  }
  const DAW_TEMPO rate = daw_tempo_bpm(clamp_bpm(bpm_milli), p->rate);
  touch(h, m);
  if (to != from && !daw_tempo_map_remove(m, (size_t)i)) {
    return -1;
  }
  if (!daw_tempo_map_set_meter(m, to, rate, g.beats_per_bar, g.beat_unit) ||
      (to != from && g.ramp && !daw_tempo_map_set_ramp(m, to, 1))) {
    return -1;
  }
  return to;
}

int daw_ui_tempo_remove(DAW_HISTORY *h, DAW_PROJECT *p, int64_t tick) {
  DAW_TEMPO_MAP *m = &p->tempo;
  const int64_t i = find(m, tick);
  if (i <= 0) {
    return 0;
  }
  touch(h, m);
  return daw_tempo_map_remove(m, (size_t)i);
}

int daw_ui_tempo_ramp(DAW_HISTORY *h, DAW_PROJECT *p, int64_t tick, int on) {
  DAW_TEMPO_MAP *m = &p->tempo;
  if (find(m, tick) < 0) {
    return 0;
  }
  touch(h, m);
  return daw_tempo_map_set_ramp(m, tick, on);
}
