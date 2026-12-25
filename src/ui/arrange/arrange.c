#include "arrange_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "engine/clips.h"

/* --- the view ------------------------------------------------------------ */

void daw_arr_view_init(DAW_ARR_VIEW *view) {
  view->zoom = DAW_ARR_ZOOM_DEF;
  view->left = 0;
  view->top = 0;
  view->lane_h = DAW_ARR_LANE_DEF;
  view->grid =
      (DAW_ARR_GRIDSET){.fixed = 0, .width = 2, .triplet = 0, .snap = 1};
}

int64_t daw_arr_col_tick(const DAW_ARR_VIEW *view, int col) {
  return view->left + (int64_t)col * view->zoom;
}

int daw_arr_tick_col(const DAW_ARR_VIEW *view, int64_t tick) {
  int64_t delta = tick - view->left;
  int64_t q = delta / view->zoom;

  if (delta % view->zoom && delta < 0) {
    q--; /* floor */
  }

  return q < -1000000 ? -1000000 : (q > 1000000 ? 1000000 : (int)q);
}

void daw_arr_zoom(DAW_ARR_VIEW *view, int in, int col) {
  const int64_t at = daw_arr_col_tick(view, col);
  int64_t zoom = view->zoom;

  for (; in > 0 && zoom / 2 >= DAW_ARR_ZOOM_MIN; in--) {
    zoom /= 2;
  }

  for (; in < 0 && zoom * 2 <= DAW_ARR_ZOOM_MAX; in++) {
    zoom *= 2;
  }

  view->zoom = zoom;
  view->left = at - (int64_t)col * zoom;
  view->left = view->left < 0 ? 0 : view->left;
}

/* `count` (in 120ths of a step) added to *rest: the whole steps out, the
 * remainder kept; a turn drops the old way's remainder */
static int64_t wheel_steps(int *rest, int64_t count) {
  if ((count > 0 && *rest < 0) || (count < 0 && *rest > 0)) {
    *rest = 0;
  }

  const int64_t sum = *rest + count;
  const int64_t steps = sum / DAW_ARR_CLICK;

  *rest = (int)(sum - steps * DAW_ARR_CLICK);
  return steps;
}

void daw_arr_wheel(DAW_ARR_VIEW *view, DAW_ARR_WHEEL *w, int v120x, int v120y) {
  if (v120y) {
    view->top += (int)wheel_steps(&w->rows, (int64_t)v120y * view->lane_h);
  }

  if (v120x) {
    view->left += wheel_steps(&w->ticks,
                              (int64_t)v120x * DAW_ARR_WHEEL_COLS * view->zoom);
    if (view->left < 0) {
      view->left = 0;
      w->ticks = 0;
    }
  }
}

void daw_arr_view_at(const DAW_ARR_VIEW *view, double x, double y, int cell_w,
                     int ch, DAW_ARR_VIEW *out, int *dx, int *dy) {
  *out = *view;
  *dx = *dy = 0;

  if (cell_w <= 0 || ch <= 0 || view->zoom <= 0) {
    return;
  }

  const double top = floor(y / ch);
  out->top = top < 0.0 ? 0 : (int)top;
  *dy = top < 0.0 ? 0 : (int)(y - top * ch);
  /* whole columns on from `view`'s left, so the ticks' phase in a column
   * stays */
  const double rel = x - (double)view->left * cell_w / (double)view->zoom;
  const double cells = floor(rel / cell_w);
  out->left = view->left + (int64_t)cells * view->zoom;
  double px = rel - cells * cell_w;

  if (out->left < 0) {
    out->left = 0;
    px = x;
  }

  *dx = px < 0.0 ? 0 : (int)px;
  *dx = *dx >= cell_w ? cell_w - 1 : *dx;
  *dy = *dy >= ch ? ch - 1 : *dy;
}

int daw_arr_wheel_clicks(DAW_ARR_WHEEL *w, int v120) {
  return (int)wheel_steps(&w->clicks, v120);
}

void daw_arr_follow(DAW_ARR_VIEW *view, int64_t tick, int cols) {
  int col = daw_arr_tick_col(view, tick);
  if (col < 0 || col >= cols) {
    view->left = tick < 0 ? 0 : tick - tick % view->zoom;
  }
}

void daw_arr_reveal(DAW_ARR_VIEW *view, int64_t tick, int cols, int margin) {
  if (cols <= 2 * margin + 1) {
    margin = 0;
  }

  if (cols <= 0) {
    return;
  }

  int col = daw_arr_tick_col(view, tick);
  if (col < margin) {
    view->left = tick - (int64_t)margin * view->zoom;
  }

  else if (col >= cols - margin) {
    view->left = tick - (int64_t)(cols - margin - 1) * view->zoom;
  }

  view->left = view->left < 0 ? 0 : view->left;
}

/* --- the lanes ----------------------------------------------------------- */

int daw_arr_hidden(const DAW_PROJECT *project, int i) {
  for (int parent = project->tracks[i]->parent, count = 0;
       parent >= 0 && count < 64;
       parent = project->tracks[parent]->parent, count++) {
    if (project->tracks[parent]->folded) {
      return 1;
    }
  }

  return 0;
}

static int depth_of(const DAW_PROJECT *project, int i) {
  int d = 0;
  for (int parent = project->tracks[i]->parent; parent >= 0 && d < 64;
       parent = project->tracks[parent]->parent) {
    d++;
  }

  return d;
}

int daw_arr_track_rows(const DAW_TRACK *track, int lane_h) {
  if (track->lane_rows <= 0) {
    return lane_h;
  }

  const int row =
      (track->lane_rows * lane_h + DAW_ARR_LANE_DEF / 2) / DAW_ARR_LANE_DEF;
  return row < 1 ? 1 : row;
}

int daw_arr_own_rows(int rows, int lane_h) {
  const int own =
      lane_h > 0 ? (rows * DAW_ARR_LANE_DEF + lane_h / 2) / lane_h : rows;
  return own < 1 ? 1 : (own > DAW_ARR_TRACK_MAX ? DAW_ARR_TRACK_MAX : own);
}

/* the lanes into out (NULL: only counted, no cap); *rows their rows */
static int lanes(const DAW_PROJECT *project, int lane_h, int enlarge,
                 DAW_ARR_LANE *out, int cap, int *rows) {
  int count = 0;
  int row = 0;
#define PUT(...)                                                               \
  do {                                                                         \
    if (out) {                                                                 \
      out[count] = (DAW_ARR_LANE){__VA_ARGS__};                                \
    }                                                                          \
    count++;                                                                   \
  } while (0)
  for (size_t i = 0; i < project->n_tracks && (!out || count < cap); i++) {
    const DAW_TRACK *track = project->tracks[i];
    const int depth = depth_of(project, (int)i);

    if (daw_arr_hidden(project, (int)i)) {
      PUT((int)i, depth, row, -1, 1, 1);
      row++;
      continue;
    }

    const int rows_at = daw_arr_track_rows(track, lane_h);
    const int h = (int)i == enlarge && rows_at < DAW_ARR_LANE_ZOOM
                      ? DAW_ARR_LANE_ZOOM
                      : rows_at;

    PUT((int)i, depth, row, -1, h, 0);
    row += h;

    for (size_t k = 0;
         track->takes_shown && k < track->n_takes && (!out || count < cap);
         k++) {
      PUT((int)i, depth, row, (int)k, rows_at, 0);
      row += rows_at;
    }
  }
#undef PUT
  *rows = row;
  return count;
}

int daw_arr_lanes(const DAW_PROJECT *project, int lane_h, int enlarge,
                  DAW_ARR_LANE *out, int cap) {
  int rows;
  return lanes(project, lane_h, enlarge, out, cap, &rows);
}

int daw_arr_lanes_height(const DAW_PROJECT *project, int lane_h, int enlarge) {
  int rows;
  lanes(project, lane_h, enlarge, NULL, 0, &rows);
  return rows;
}

int daw_arr_lane_fit(const DAW_PROJECT *project, int enlarge, int rows) {
  int h = DAW_ARR_LANE_MAX;
  while (h > 1 && daw_arr_lanes_height(project, h, enlarge) > rows) {
    h--;
  }

  return h;
}

int daw_arr_lanes_rows(const DAW_ARR_LANE *lane, int count) {
  return count > 0 ? lane[count - 1].row + lane[count - 1].h : 0;
}

int daw_arr_lane_at(const DAW_PROJECT *project, const DAW_ARR_LANE *lane,
                    int count, int row) {
  if (row < 0) {
    return -1;
  }

  /* rows only grow: the last lane starting at or before `row` */
  int lo = 0;
  int hi = count - 1;
  int idx = -1;

  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    if (lane[mid].row <= row) {
      idx = mid;
      lo = mid + 1;
    }

    else {
      hi = mid - 1;
    }
  }

  if (idx < 0 || row >= lane[idx].row + lane[idx].h) {
    return -1;
  }

  return lane[idx].slim
             ? daw_arr_lane_of(lane, count,
                               daw_arr_shown(project, lane[idx].track))
             : idx;
}

int daw_arr_lane_of(const DAW_ARR_LANE *lane, int count, int track) {
  return daw_arr_lane_find(lane, count, track, -1);
}

int daw_arr_lane_find(const DAW_ARR_LANE *lane, int count, int track,
                      int take) {
  for (int i = 0; i < count; i++) {
    if (lane[i].track == track && lane[i].take == take && !lane[i].slim) {
      return i;
    }
  }

  return -1;
}

DAW_TRACK *daw_arr_lane_track(const DAW_PROJECT *project,
                              const DAW_ARR_LANE *lane) {
  if (lane->track < 0 || lane->track >= (int)project->n_tracks) {
    return NULL;
  }

  DAW_TRACK *track = project->tracks[lane->track];
  return lane->take < 0                        ? track
         : (size_t)lane->take < track->n_takes ? track->takes[lane->take]
                                               : NULL;
}

int daw_arr_shown(const DAW_PROJECT *project, int i) {
  if (i < 0 || i >= (int)project->n_tracks) {
    return i;
  }

  int shown = i;
  for (int parent = project->tracks[i]->parent, count = 0;
       parent >= 0 && count < 64;
       parent = project->tracks[parent]->parent, count++) {
    if (project->tracks[parent]->folded) {
      shown = parent;
    }
  }

  return shown;
}

int daw_arr_step_track(const DAW_PROJECT *project, int i, int dir) {
  const int n_tracks = (int)project->n_tracks;
  if (!n_tracks) {
    return i;
  }

  i = daw_arr_shown(project, i < 0 ? 0 : (i >= n_tracks ? n_tracks - 1 : i));
  for (int j = i + dir; j >= 0 && j < n_tracks; j += dir) {
    if (!daw_arr_hidden(project, j)) {
      return j;
    }
  }

  return i;
}

/* --- the grid ------------------------------------------------------------ */

int64_t daw_arr_bar_ticks(const DAW_PROJECT *project, int64_t tick) {
  return daw_tempo_seg_bar(daw_tempo_map_at(&project->tempo, tick));
}

const int daw_arr_fixed[DAW_ARR_FIXED_N] = {-8, -4, -2, -1, 2, 4, 8, 16, 32};

int daw_arr_grid_cols(int width) {
  static const int COLS[DAW_ARR_WIDTHS] = {1, 2, DAW_ARR_GRID_COLS, 6, 12};
  width =
      width < 0 ? 0 : (width >= DAW_ARR_WIDTHS ? DAW_ARR_WIDTHS - 1 : width);
  return COLS[width];
}

const char *daw_arr_width_name(int width) {
  static const char *const NAME[DAW_ARR_WIDTHS] = {"Narrowest", "Narrow",
                                                   "Medium", "Wide", "Widest"};
  width =
      width < 0 ? 0 : (width >= DAW_ARR_WIDTHS ? DAW_ARR_WIDTHS - 1 : width);
  return NAME[width];
}

void daw_arr_grid_narrow(DAW_ARR_GRIDSET *grids, int dir) {
  if (!grids->fixed) {
    grids->width += dir < 0 ? -1 : 1;
    grids->width = grids->width < 0                 ? 0
                   : grids->width >= DAW_ARR_WIDTHS ? DAW_ARR_WIDTHS - 1
                                                    : grids->width;
    return;
  }

  int i = 0;
  while (i < DAW_ARR_FIXED_N - 1 && daw_arr_fixed[i] != grids->fixed) {
    i++;
  }

  /* narrower: finer, on in the list */
  i += dir < 0 ? 1 : -1;
  i = i < 0 ? 0 : (i >= DAW_ARR_FIXED_N ? DAW_ARR_FIXED_N - 1 : i);
  grids->fixed = daw_arr_fixed[i];
}

DAW_ARR_GRID daw_arr_grid(const DAW_PROJECT *project,
                          const DAW_ARR_VIEW *view) {
  const DAW_ARR_GRIDSET *grids = &view->grid;
  const int64_t whole = DAW_PPQN * 4;

  if (grids->fixed > 0) {
    const int64_t step = whole / grids->fixed;
    return (DAW_ARR_GRID){grids->triplet ? step * 2 / 3 : step, 0};
  }

  if (grids->fixed < 0) {
    return (DAW_ARR_GRID){
        daw_arr_bar_ticks(project, view->left) * -grids->fixed, -grids->fixed};
  }

  static const int64_t SUB[] = {DAW_PPQN / 8, DAW_PPQN / 4, DAW_PPQN / 2,
                                DAW_PPQN};
  static const int64_t TRI[] = {DAW_PPQN / 12, DAW_PPQN / 6, DAW_PPQN / 3,
                                DAW_PPQN * 2 / 3, DAW_PPQN * 4 / 3};
  const int64_t *sub = grids->triplet ? TRI : SUB;
  const size_t count =
      grids->triplet ? sizeof TRI / sizeof *TRI : sizeof SUB / sizeof *SUB;
  const int64_t need = (int64_t)daw_arr_grid_cols(grids->width) * view->zoom;

  for (size_t i = 0; i < count; i++) {
    if (sub[i] >= need) {
      return (DAW_ARR_GRID){sub[i], 0};
    }
  }

  const int64_t bar = daw_arr_bar_ticks(project, view->left);
  int bars = 1;

  while (bars < 64 && bar * bars < need) {
    bars *= 2;
  }

  return (DAW_ARR_GRID){bar * bars, bars};
}

void daw_arr_grid_name(DAW_ARR_GRID grid, char *buf, size_t len) {
  if (grid.bars) {
    snprintf(buf, len, "%d Bar%s", grid.bars, grid.bars > 1 ? "s" : "");
  }

  else if (grid.ticks > 0 && (DAW_PPQN * 4) % grid.ticks == 0) {
    snprintf(buf, len, "1/%lld", (long long)(DAW_PPQN * 4 / grid.ticks));
  }

  else {
    snprintf(buf, len, "%lld ticks", (long long)grid.ticks);
  }
}

int64_t daw_arr_grid_len(const DAW_PROJECT *project, DAW_ARR_GRID grid,
                         int64_t tick) {
  return grid.bars ? (int64_t)grid.bars * daw_arr_bar_ticks(project, tick)
                   : grid.ticks;
}

int64_t daw_arr_snap(const DAW_PROJECT *project, DAW_ARR_GRID grid,
                     int64_t tick, int dir) {
  tick = tick < 0 ? 0 : tick;
  const DAW_TEMPO_MAP *tempo_map = &project->tempo;
  const DAW_TEMPO_SEG *seg = daw_tempo_map_point(tempo_map, tick);
  const DAW_TEMPO_SEG *next = daw_tempo_map_next(tempo_map, seg);
  const int64_t bar = daw_tempo_seg_bar(seg);
  const int64_t unit = grid.bars ? (int64_t)grid.bars * bar : grid.ticks;

  if (unit <= 0 || bar <= 0) {
    return tick;
  }

  int64_t base = tick < seg->tick ? 0 : seg->tick;
  int64_t limit = INT64_MAX;

  if (unit < bar) {
    /* a step inside a bar: they start again at each bar's line */
    base += (tick - base) / bar * bar;
    limit = base + bar;
  }

  const int64_t lo = base + (tick - base) / unit * unit;
  int64_t hi = lo + unit;

  hi = hi > limit ? limit : hi;
  if (next && hi > next->tick) {
    hi = next->tick; /* a point starts a bar: a line */
  }

  if (dir < 0 || tick == lo) {
    return lo;
  }

  if (dir > 0) {
    return hi;
  }

  return tick - lo <= hi - tick ? lo : hi;
}

int64_t daw_arr_step(const DAW_PROJECT *project, DAW_ARR_GRID grid,
                     int64_t tick, int dir) {
  if (dir < 0) {
    return tick <= 0 ? 0 : daw_arr_snap(project, grid, tick - 1, -1);
  }

  return daw_arr_snap(project, grid, tick + 1, 1);
}

void daw_arr_grid_lines(const DAW_PROJECT *project, const DAW_ARR_VIEW *view,
                        DAW_ARR_GRID grid, int cols, uint8_t *lines) {
  const DAW_ARR_GRID bar = {daw_arr_bar_ticks(project, view->left), 1};
  for (int c = 0; c < cols; c++) {
    const int64_t a = daw_arr_col_tick(view, c);
    const int64_t b = a + view->zoom;

    lines[c] = 0;
    if (b <= 0) {
      continue;
    }

    if (daw_arr_snap(project, bar, a, 1) < b) {
      lines[c] = 2;
    }

    else if (daw_arr_snap(project, grid, a, 1) < b) {
      lines[c] = 1;
    }
  }
}

int daw_arr_tempo_parse(const char *text, uint32_t *bpm_milli, uint32_t *beats,
                        uint32_t *unit) {
  int got = 0;
  const char *q = text;

  for (;;) {
    while (*q == ' ' || *q == '\t' || *q == ',') {
      q++;
    }

    if (!*q) {
      return got;
    }

    char *end;
    const double value = strtod(q, &end);

    if (end == q) {
      return 0;
    }

    if (*end == '/') {
      char *e2;
      const long number = strtol(end + 1, &e2, 10);

      if (e2 == end + 1 || (got & 2) || value != (double)(long)value ||
          value < 1 || value > 64 || number < 1 ||
          !daw_tempo_meter_ok((uint32_t)value, (uint32_t)number)) {
        return 0;
      }

      *beats = (uint32_t)value;
      *unit = (uint32_t)number;
      got |= 2;
      q = e2;
    }

    else {
      if (got & 1) {
        return 0;
      }

      const double m = value * 1000.0 + 0.5;
      if (!(m >= DAW_ARR_BPM_MIN && m < DAW_ARR_BPM_MAX + 1)) {
        return 0;
      }

      *bpm_milli = (uint32_t)m;
      got |= 1;
      q = end;

      if (q[0] == 'b' || q[0] == 'B') {
        /* "128bpm" */
        q += strncasecmp(q, "bpm", 3) == 0 ? 3 : 0;
      }
    }

    if (*q && *q != ' ' && *q != '\t' && *q != ',') {
      return 0;
    }
  }
}

static int digits(int64_t count) {
  int d = 1;
  for (; count >= 10; count /= 10) {
    d++;
  }

  return d;
}

/* every how many bars the ruler names one */
static int64_t label_every(const DAW_PROJECT *project, const DAW_ARR_VIEW *view,
                           int cols) {
  int64_t bar;
  int64_t beat;
  int64_t rest;
  daw_tempo_map_bbt(&project->tempo, daw_arr_col_tick(view, cols), &bar, &beat,
                    &rest);

  const int64_t w = daw_arr_bar_ticks(project, view->left); /* ticks */
  const int64_t need = (int64_t)(digits(bar) + 1) * view->zoom;
  int64_t idx = 1;

  while (idx < (1 << 20) && w * idx < need) {
    idx *= 2;
  }

  return idx;
}

void daw_arr_ruler(const DAW_PROJECT *project, const DAW_ARR_VIEW *view,
                   int cols, char *buf, size_t cap, uint8_t *lines) {
  /* the row as one byte a cell ('.' a beat's dot), then UTF-8 */
  char row[1024];
  cols =
      cols < 0 ? 0 : (cols > (int)sizeof row - 1 ? (int)sizeof row - 1 : cols);
  memset(row, ' ', (size_t)cols);

  if (lines) {
    memset(lines, 0, (size_t)cols);
  }

  const int64_t every = label_every(project, view, cols);
  const int64_t beat_len =
      daw_tempo_seg_beat(daw_tempo_map_at(&project->tempo, view->left));
  const int dots = beat_len / view->zoom >= 3;
  const int64_t end = daw_arr_col_tick(view, cols);
  int free_from = 0; /* the first cell a label or dot may use */
  int is_bar;
  /* beat by beat while they're a column or more apart, else bar by bar */
  const int by_bar = beat_len < view->zoom;
  int64_t beat_at = daw_tempo_map_beat(&project->tempo, view->left, &is_bar);

  for (int guard = 0; beat_at < end && guard < 1 << 16; guard++) {
    const int col = daw_arr_tick_col(view, beat_at);
    if (is_bar) {
      int64_t bar;
      int64_t beat;
      int64_t rest;
      daw_tempo_map_bbt(&project->tempo, beat_at, &bar, &beat, &rest);

      if ((bar - 1) % every == 0 && col >= free_from) {
        char num[24];
        int written = snprintf(num, sizeof num, "%lld", (long long)bar);

        for (int i = 0; i < written && col + i < cols; i++) {
          row[col + i] = num[i];
        }

        free_from = col + written + 1;
        if (lines && col < cols) {
          lines[col] = 1;
        }
      }
    }

    else if (dots && col >= free_from && col < cols) {
      row[col] = '.';
      free_from = col + 1;
    }

    if (by_bar) {
      /* on to the next bar's start: the segment's, or the next one's */
      const DAW_TEMPO_SEG *seg = daw_tempo_map_point(&project->tempo, beat_at);
      const int64_t bar = daw_tempo_seg_bar(seg);
      int64_t track_count = seg->tick + ((beat_at - seg->tick) / bar + 1) * bar;

      beat_at = daw_tempo_map_beat(&project->tempo, track_count, &is_bar);
      is_bar = 1;
    }

    else {
      beat_at = daw_tempo_map_beat(&project->tempo, beat_at + 1, &is_bar);
    }
  }

  size_t off = 0;
  for (int i = 0; i < cols && off + 4 < cap; i++) {
    if (row[i] == '.') {
      memcpy(buf + off, "·", 2);
      off += 2;
    }

    else {
      buf[off++] = row[i];
    }
  }

  if (cap) {
    buf[off < cap ? off : cap - 1] = '\0';
  }
}

/* --- the clips ----------------------------------------------------------- */

int daw_arr_clip_at(const DAW_TRACK *track, int64_t tick) {
  int best = -1;
  for (size_t i = 0; i < track->n_clips; i++) {
    const DAW_CLIP *clip = track->clips[i];
    if (clip->start <= tick && tick < daw_clip_end(clip) &&
        (best < 0 || clip->start > track->clips[best]->start)) {
      best = (int)i;
    }
  }

  return best;
}

int daw_arr_clip_index(const DAW_TRACK *track, const DAW_CLIP *clip) {
  for (size_t i = 0; i < track->n_clips; i++) {
    if (track->clips[i] == clip) {
      return (int)i;
    }
  }

  return -1;
}

int64_t daw_arr_clip_edge(const DAW_TRACK *track, int64_t tick, int dir) {
  int64_t best = tick;
  for (size_t i = 0; i < track->n_clips; i++) {
    const int64_t end[2] = {track->clips[i]->start,
                            daw_clip_end(track->clips[i])};
    for (int k = 0; k < 2; k++) {
      if (dir > 0 ? end[k] > tick && (best == tick || end[k] < best)
                  : end[k] < tick && (best == tick || end[k] > best)) {
        best = end[k];
      }
    }
  }

  return best;
}

int daw_arr_pitches(const DAW_CLIP *clip, int *lo, int *hi) {
  int any = 0;
  for (size_t i = 0; i < clip->n_notes; i++) {
    const DAW_NOTE *note = &clip->notes[i];
    if (note->start < 0 || note->start >= clip->length) {
      continue;
    }

    if (!any || note->pitch < *lo) {
      *lo = note->pitch;
    }

    if (!any || note->pitch > *hi) {
      *hi = note->pitch;
    }

    any = 1;
  }

  return any;
}

DAW_ARR_HIT daw_arr_hit(const DAW_PROJECT *project, const DAW_ARR_VIEW *view,
                        const DAW_ARR_LANE *lanes, int count, int row,
                        int col) {
  DAW_ARR_HIT hit = {DAW_ARR_HIT_NONE,           -1, -1, -1, -1,
                     daw_arr_col_tick(view, col)};
  if (row < 0 || col < 0) {
    return hit;
  }

  const int at = daw_arr_lane_at(project, lanes, count, row + view->top);
  if (at < 0) {
    return hit;
  }

  hit.kind = DAW_ARR_HIT_LANE;
  hit.lane = at;
  hit.track = lanes[at].track;
  hit.take = lanes[at].take;
  const DAW_TRACK *track = daw_arr_lane_track(project, &lanes[at]);

  if (!track) {
    return hit;
  }

  for (size_t i = 0; i < track->n_clips; i++) {
    const DAW_CLIP *clip = track->clips[i];
    const int first = daw_arr_tick_col(view, clip->start);
    const int last = daw_arr_tick_col(view, daw_clip_end(clip) - 1);

    if (col < first || col > last ||
        (hit.clip >= 0 && clip->start < track->clips[hit.clip]->start)) {
      continue;
    }

    const int w = last - first + 1;
    hit.clip = (int)i;
    hit.kind = w >= 4 && col == first  ? DAW_ARR_HIT_CLIP_START
               : w >= 2 && col == last ? DAW_ARR_HIT_CLIP_END
                                       : DAW_ARR_HIT_CLIP;
  }

  return hit;
}

/* --- the clips' edits ---------------------------------------------------- */

void daw_arr_touch_clip(DAW_HISTORY *history, DAW_CLIP *clip) {
  daw_edit_touch(history, &clip->start,
                 2 * sizeof(int64_t)); /* start, length */
  daw_edit_touch_array(history, &clip->notes, &clip->n_notes, &clip->cap_notes,
                       sizeof(*clip->notes));
  daw_edit_touch_array(history, &clip->ctls, &clip->n_ctls, &clip->cap_ctls,
                       sizeof(*clip->ctls));
  daw_edit_touch_array(history, &clip->ex, &clip->n_ex, &clip->cap_ex,
                       sizeof(*clip->ex));
  daw_edit_touch_array(history, &clip->sysex, &clip->n_sysex, &clip->cap_sysex,
                       sizeof(*clip->sysex));
  daw_edit_touch_array(history, &clip->sx_data, &clip->n_sx_data,
                       &clip->cap_sx_data, 1);

  if (clip->sample) {
    daw_edit_touch(history, &clip->offset, sizeof clip->offset);
    daw_edit_touch(history, &clip->gain, sizeof clip->gain);
    daw_edit_touch(history, &clip->fade_in, 2 * sizeof(int64_t)); /* in, out */
    daw_edit_touch(history, &clip->curve_in,
                   2 * sizeof(float)); /* their curves */
    daw_edit_touch(history, &clip->warp, sizeof clip->warp);
    daw_edit_touch(history, &clip->fx, sizeof clip->fx);
    daw_edit_touch(history, &clip->tonal, sizeof clip->tonal);
    daw_edit_touch(history, &clip->transpose, sizeof clip->transpose);
    daw_edit_touch(history, &clip->formants, sizeof clip->formants);
    daw_edit_touch(history, &clip->bpm_milli, sizeof clip->bpm_milli);
    daw_edit_touch_array(history, &clip->markers, &clip->n_markers,
                         &clip->cap_markers, sizeof(*clip->markers));
  }
}

/* from's warp markers into to, their ticks shift earlier (to's own
 * dropped first); 0 out of memory */
int daw_arr_copy_markers(DAW_CLIP *to, const DAW_CLIP *from, int64_t shift) {
  to->n_markers = 0;
  for (size_t i = 0; i < from->n_markers; i++) {
    if (daw_clip_marker_add(to, from->markers[i].tick - shift,
                            from->markers[i].frame) < 0) {
      return 0;
    }
  }

  return 1;
}

/* whether `clip` can go onto `track`: MIDI onto a MIDI track, audio
 * onto an audio track */
int daw_arr_fits(const DAW_TRACK *track, const DAW_CLIP *clip) {
  return clip->sample ? track->kind == DAW_TRACK_AUDIO
                      : track->kind == DAW_TRACK_MIDI;
}

/* a new clip at `track`'s end, recorded */
DAW_CLIP *daw_arr_add_clip(DAW_HISTORY *history, DAW_TRACK *track,
                           int64_t start, int64_t length) {
  DAW_CLIP *clip = daw_clip_add(track, start, length);
  return clip && daw_edit_clip_added(history, track, track->n_clips - 1) ? clip
                                                                         : NULL;
}

/* from's notes (with their expressions) and SysEx starting in [lo, hi)
 * into to, shift earlier, and its controller lanes over [lo, hi)
 * (model.h's daw_clip_ctl_copy) */
int daw_arr_copy_midi(DAW_CLIP *to, const DAW_CLIP *from, int64_t lo,
                      int64_t hi, int64_t shift) {
  if (!daw_clip_ctl_copy(to, from, lo, hi, shift) ||
      !daw_clip_sysex_copy(to, from, lo, hi, shift)) {
    return 0;
  }

  for (size_t i = 0; i < from->n_notes; i++) {
    const DAW_NOTE *note = &from->notes[i];
    if (note->start >= lo && note->start < hi &&
        !daw_clip_note_copy(to, from, *note, note->start - shift)) {
      return 0;
    }
  }

  return 1;
}
