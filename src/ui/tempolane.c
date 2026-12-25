#include "tempolane.h"

#include "ui/arrange/arrange.h"

#include <math.h>

static uint32_t bpm_of(const DAW_PROJECT *project, const DAW_TEMPO_SEG *seg) {
  return daw_tempo_bpm_milli(seg->rate, project->rate);
}

static uint32_t clamp_bpm(int64_t value) {
  return (uint32_t)(value < DAW_ARR_BPM_MIN   ? DAW_ARR_BPM_MIN
                    : value > DAW_ARR_BPM_MAX ? DAW_ARR_BPM_MAX
                                              : value);
}

void daw_ui_tempo_range(const DAW_PROJECT *project, uint32_t *lo,
                        uint32_t *hi) {
  const DAW_TEMPO_MAP *tempo_map = &project->tempo;
  int64_t a = INT64_MAX;
  int64_t b = 0;

  for (const DAW_TEMPO_SEG *seg = tempo_map->segs; seg;
       seg = daw_tempo_map_next(tempo_map, seg)) {
    const int64_t value = bpm_of(project, seg);
    a = value < a ? value : a;
    b = value > b ? value : b;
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
  const double value = (double)hi - y * ((double)hi - (double)lo);
  const double step = fine ? 10.0 : 1000.0;

  return clamp_bpm((int64_t)(llround(value / step) * (int64_t)step));
}

uint32_t daw_ui_tempo_bpm_at(const DAW_PROJECT *project, int64_t tick) {
  const DAW_TEMPO_MAP *tempo_map = &project->tempo;
  const DAW_TEMPO_SEG *a = daw_tempo_map_point(tempo_map, tick);
  const DAW_TEMPO_SEG *b = daw_tempo_map_next(tempo_map, a);
  const uint32_t b0 = bpm_of(project, a);

  if (!a->ramp || !b || tick <= a->tick) {
    return b0;
  }

  const double x = (double)(tick - a->tick) / (double)(b->tick - a->tick);
  return (uint32_t)llround(b0 + ((double)bpm_of(project, b) - b0) * x);
}

const DAW_TEMPO_SEG *daw_ui_tempo_point_at(const DAW_TEMPO_MAP *tempo_map,
                                           int64_t tick, int64_t zoom) {
  const DAW_TEMPO_SEG *best = NULL;
  int64_t best_d = 0;
  zoom = zoom > 0 ? zoom : 1;
  const int64_t mid = tick + zoom / 2;

  for (const DAW_TEMPO_SEG *seg = tempo_map->segs; seg;
       seg = daw_tempo_map_next(tempo_map, seg)) {
    if (seg->tick < tick || seg->tick >= tick + zoom) {
      continue;
    }

    const int64_t delta = seg->tick > mid ? seg->tick - mid : mid - seg->tick;
    if (!best || delta < best_d) {
      best = seg;
      best_d = delta;
    }
  }

  return best;
}

/* --- edits --------------------------------------------------------------- */

static void touch(DAW_HISTORY *history, DAW_TEMPO_MAP *tempo_map) {
  daw_edit_touch_array(history, &tempo_map->segs, &tempo_map->n,
                       &tempo_map->cap, sizeof *tempo_map->segs);
}

/* the point starting at tick: its index, -1 none */
static int64_t find(const DAW_TEMPO_MAP *tempo_map, int64_t tick) {
  for (size_t i = 0; i < tempo_map->n; i++) {
    if (!tempo_map->segs[i].step && tempo_map->segs[i].tick == tick) {
      return (int64_t)i;
    }
  }

  return -1;
}

int daw_ui_tempo_add(DAW_HISTORY *history, DAW_PROJECT *project, int64_t tick,
                     uint32_t bpm_milli) {
  DAW_TEMPO_MAP *tempo_map = &project->tempo;
  if (tick < 0) {
    return 0;
  }

  const DAW_TEMPO_SEG was = *daw_tempo_map_point(tempo_map, tick);
  touch(history, tempo_map);
  return daw_tempo_map_set_meter(
      tempo_map, tick, daw_tempo_bpm(clamp_bpm(bpm_milli), project->rate),
      was.beats_per_bar, was.beat_unit);
}

int64_t daw_ui_tempo_move(DAW_HISTORY *history, DAW_PROJECT *project,
                          int64_t from, int64_t to, uint32_t bpm_milli) {
  DAW_TEMPO_MAP *tempo_map = &project->tempo;
  const int64_t i = find(tempo_map, from);

  if (i < 0) {
    return -1;
  }

  const DAW_TEMPO_SEG seg = tempo_map->segs[i];
  if (i == 0) {
    to = 0;
  }

  else {
    const DAW_TEMPO_SEG *prev = daw_tempo_map_point(tempo_map, from - 1);
    const DAW_TEMPO_SEG *next =
        daw_tempo_map_next(tempo_map, &tempo_map->segs[i]);

    to = to <= prev->tick ? prev->tick + 1 : to;
    to = next && to >= next->tick ? next->tick - 1 : to;
  }

  const DAW_TEMPO rate = daw_tempo_bpm(clamp_bpm(bpm_milli), project->rate);
  touch(history, tempo_map);

  if (to != from && !daw_tempo_map_remove(tempo_map, (size_t)i)) {
    return -1;
  }

  if (!daw_tempo_map_set_meter(tempo_map, to, rate, seg.beats_per_bar,
                               seg.beat_unit) ||
      (to != from && seg.ramp && !daw_tempo_map_set_ramp(tempo_map, to, 1))) {
    return -1;
  }

  return to;
}

int daw_ui_tempo_remove(DAW_HISTORY *history, DAW_PROJECT *project,
                        int64_t tick) {
  DAW_TEMPO_MAP *tempo_map = &project->tempo;
  const int64_t i = find(tempo_map, tick);

  if (i <= 0) {
    return 0;
  }

  touch(history, tempo_map);
  return daw_tempo_map_remove(tempo_map, (size_t)i);
}

int daw_ui_tempo_ramp(DAW_HISTORY *history, DAW_PROJECT *project, int64_t tick,
                      int on) {
  DAW_TEMPO_MAP *tempo_map = &project->tempo;
  if (find(tempo_map, tick) < 0) {
    return 0;
  }

  touch(history, tempo_map);
  return daw_tempo_map_set_ramp(tempo_map, tick, on);
}
