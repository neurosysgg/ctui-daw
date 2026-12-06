#include "arrange_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "engine/clips.h"

/* --- the view ------------------------------------------------------------ */

void daw_arr_view_init(DAW_ARR_VIEW *v) {
  v->zoom = DAW_ARR_ZOOM_DEF;
  v->left = 0;
  v->top = 0;
  v->lane_h = DAW_ARR_LANE_DEF;
  v->grid = (DAW_ARR_GRIDSET){.fixed = 0, .width = 2, .triplet = 0, .snap = 1};
}

int64_t daw_arr_col_tick(const DAW_ARR_VIEW *v, int col) {
  return v->left + (int64_t)col * v->zoom;
}

int daw_arr_tick_col(const DAW_ARR_VIEW *v, int64_t tick) {
  int64_t d = tick - v->left;
  int64_t q = d / v->zoom;
  if (d % v->zoom && d < 0) {
    q--; /* floor */
  }
  return q < -1000000 ? -1000000 : (q > 1000000 ? 1000000 : (int)q);
}

void daw_arr_zoom(DAW_ARR_VIEW *v, int in, int col) {
  const int64_t at = daw_arr_col_tick(v, col);
  int64_t z = v->zoom;
  for (; in > 0 && z / 2 >= DAW_ARR_ZOOM_MIN; in--) {
    z /= 2;
  }
  for (; in < 0 && z * 2 <= DAW_ARR_ZOOM_MAX; in++) {
    z *= 2;
  }
  v->zoom = z;
  v->left = at - (int64_t)col * z;
  v->left = v->left < 0 ? 0 : v->left;
}

/* n (in 120ths of a step) added to *rest: the whole steps out, the
 * remainder kept; a turn drops the old way's remainder */
static int64_t wheel_steps(int *rest, int64_t n) {
  if ((n > 0 && *rest < 0) || (n < 0 && *rest > 0)) {
    *rest = 0;
  }
  const int64_t sum = *rest + n;
  const int64_t steps = sum / DAW_ARR_CLICK;
  *rest = (int)(sum - steps * DAW_ARR_CLICK);
  return steps;
}

void daw_arr_wheel(DAW_ARR_VIEW *v, DAW_ARR_WHEEL *w, int v120x, int v120y) {
  if (v120y) {
    v->top += (int)wheel_steps(&w->rows, (int64_t)v120y * v->lane_h);
  }
  if (v120x) {
    v->left +=
        wheel_steps(&w->ticks, (int64_t)v120x * DAW_ARR_WHEEL_COLS * v->zoom);
    if (v->left < 0) {
      v->left = 0;
      w->ticks = 0;
    }
  }
}

void daw_arr_view_at(const DAW_ARR_VIEW *v, double x, double y, int cw, int ch,
                     DAW_ARR_VIEW *out, int *dx, int *dy) {
  *out = *v;
  *dx = *dy = 0;
  if (cw <= 0 || ch <= 0 || v->zoom <= 0) {
    return;
  }
  const double top = floor(y / ch);
  out->top = top < 0.0 ? 0 : (int)top;
  *dy = top < 0.0 ? 0 : (int)(y - top * ch);
  /* whole columns on from v's left, so the ticks' phase in a column stays */
  const double rel = x - (double)v->left * cw / (double)v->zoom;
  const double k = floor(rel / cw);
  out->left = v->left + (int64_t)k * v->zoom;
  double px = rel - k * cw;
  if (out->left < 0) {
    out->left = 0;
    px = x;
  }
  *dx = px < 0.0 ? 0 : (int)px;
  *dx = *dx >= cw ? cw - 1 : *dx;
  *dy = *dy >= ch ? ch - 1 : *dy;
}

int daw_arr_wheel_clicks(DAW_ARR_WHEEL *w, int v120) {
  return (int)wheel_steps(&w->clicks, v120);
}

void daw_arr_follow(DAW_ARR_VIEW *v, int64_t tick, int cols) {
  int c = daw_arr_tick_col(v, tick);
  if (c < 0 || c >= cols) {
    v->left = tick < 0 ? 0 : tick - tick % v->zoom;
  }
}

void daw_arr_reveal(DAW_ARR_VIEW *v, int64_t tick, int cols, int margin) {
  if (cols <= 2 * margin + 1) {
    margin = 0;
  }
  if (cols <= 0) {
    return;
  }
  int c = daw_arr_tick_col(v, tick);
  if (c < margin) {
    v->left = tick - (int64_t)margin * v->zoom;
  } else if (c >= cols - margin) {
    v->left = tick - (int64_t)(cols - margin - 1) * v->zoom;
  }
  v->left = v->left < 0 ? 0 : v->left;
}

/* --- the lanes ----------------------------------------------------------- */

int daw_arr_hidden(const DAW_PROJECT *p, int i) {
  for (int a = p->tracks[i]->parent, n = 0; a >= 0 && n < 64;
       a = p->tracks[a]->parent, n++) {
    if (p->tracks[a]->folded) {
      return 1;
    }
  }
  return 0;
}

static int depth_of(const DAW_PROJECT *p, int i) {
  int d = 0;
  for (int a = p->tracks[i]->parent; a >= 0 && d < 64;
       a = p->tracks[a]->parent) {
    d++;
  }
  return d;
}

int daw_arr_track_rows(const DAW_TRACK *t, int lane_h) {
  if (t->lane_rows <= 0) {
    return lane_h;
  }
  const int r =
      (t->lane_rows * lane_h + DAW_ARR_LANE_DEF / 2) / DAW_ARR_LANE_DEF;
  return r < 1 ? 1 : r;
}

int daw_arr_own_rows(int rows, int lane_h) {
  const int own =
      lane_h > 0 ? (rows * DAW_ARR_LANE_DEF + lane_h / 2) / lane_h : rows;
  return own < 1 ? 1 : (own > DAW_ARR_TRACK_MAX ? DAW_ARR_TRACK_MAX : own);
}

/* the lanes into out (NULL: only counted, no cap); *rows their rows */
static int lanes(const DAW_PROJECT *p, int lane_h, int enlarge,
                 DAW_ARR_LANE *out, int cap, int *rows) {
  int n = 0, row = 0;
#define PUT(...)                                                               \
  do {                                                                         \
    if (out) {                                                                 \
      out[n] = (DAW_ARR_LANE){__VA_ARGS__};                                    \
    }                                                                          \
    n++;                                                                       \
  } while (0)
  for (size_t i = 0; i < p->n_tracks && (!out || n < cap); i++) {
    const DAW_TRACK *t = p->tracks[i];
    const int depth = depth_of(p, (int)i);
    if (daw_arr_hidden(p, (int)i)) {
      PUT((int)i, depth, row, -1, 1, 1);
      row++;
      continue;
    }
    const int h0 = daw_arr_track_rows(t, lane_h);
    const int h =
        (int)i == enlarge && h0 < DAW_ARR_LANE_ZOOM ? DAW_ARR_LANE_ZOOM : h0;
    PUT((int)i, depth, row, -1, h, 0);
    row += h;
    for (size_t k = 0; t->takes_shown && k < t->n_takes && (!out || n < cap);
         k++) {
      PUT((int)i, depth, row, (int)k, h0, 0);
      row += h0;
    }
  }
#undef PUT
  *rows = row;
  return n;
}

int daw_arr_lanes(const DAW_PROJECT *p, int lane_h, int enlarge,
                  DAW_ARR_LANE *out, int cap) {
  int rows;
  return lanes(p, lane_h, enlarge, out, cap, &rows);
}

int daw_arr_lanes_height(const DAW_PROJECT *p, int lane_h, int enlarge) {
  int rows;
  lanes(p, lane_h, enlarge, NULL, 0, &rows);
  return rows;
}

int daw_arr_lane_fit(const DAW_PROJECT *p, int enlarge, int rows) {
  int h = DAW_ARR_LANE_MAX;
  while (h > 1 && daw_arr_lanes_height(p, h, enlarge) > rows) {
    h--;
  }
  return h;
}

int daw_arr_lanes_rows(const DAW_ARR_LANE *l, int n) {
  return n > 0 ? l[n - 1].row + l[n - 1].h : 0;
}

int daw_arr_lane_at(const DAW_PROJECT *p, const DAW_ARR_LANE *l, int n, int r) {
  if (r < 0) {
    return -1;
  }
  /* rows only grow: the last lane starting at or before r */
  int lo = 0, hi = n - 1, k = -1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    if (l[mid].row <= r) {
      k = mid;
      lo = mid + 1;
    } else {
      hi = mid - 1;
    }
  }
  if (k < 0 || r >= l[k].row + l[k].h) {
    return -1;
  }
  return l[k].slim ? daw_arr_lane_of(l, n, daw_arr_shown(p, l[k].track)) : k;
}

int daw_arr_lane_of(const DAW_ARR_LANE *l, int n, int track) {
  return daw_arr_lane_find(l, n, track, -1);
}

int daw_arr_lane_find(const DAW_ARR_LANE *l, int n, int track, int take) {
  for (int i = 0; i < n; i++) {
    if (l[i].track == track && l[i].take == take && !l[i].slim) {
      return i;
    }
  }
  return -1;
}

DAW_TRACK *daw_arr_lane_track(const DAW_PROJECT *p, const DAW_ARR_LANE *l) {
  if (l->track < 0 || l->track >= (int)p->n_tracks) {
    return NULL;
  }
  DAW_TRACK *t = p->tracks[l->track];
  return l->take < 0                    ? t
         : (size_t)l->take < t->n_takes ? t->takes[l->take]
                                        : NULL;
}

int daw_arr_shown(const DAW_PROJECT *p, int i) {
  if (i < 0 || i >= (int)p->n_tracks) {
    return i;
  }
  int r = i;
  for (int a = p->tracks[i]->parent, n = 0; a >= 0 && n < 64;
       a = p->tracks[a]->parent, n++) {
    if (p->tracks[a]->folded) {
      r = a;
    }
  }
  return r;
}

int daw_arr_step_track(const DAW_PROJECT *p, int i, int dir) {
  const int n = (int)p->n_tracks;
  if (!n) {
    return i;
  }
  i = daw_arr_shown(p, i < 0 ? 0 : (i >= n ? n - 1 : i));
  for (int j = i + dir; j >= 0 && j < n; j += dir) {
    if (!daw_arr_hidden(p, j)) {
      return j;
    }
  }
  return i;
}

/* --- the grid ------------------------------------------------------------ */

int64_t daw_arr_bar_ticks(const DAW_PROJECT *p, int64_t tick) {
  return daw_tempo_seg_bar(daw_tempo_map_at(&p->tempo, tick));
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

void daw_arr_grid_narrow(DAW_ARR_GRIDSET *g, int dir) {
  if (!g->fixed) {
    g->width += dir < 0 ? -1 : 1;
    g->width = g->width < 0                 ? 0
               : g->width >= DAW_ARR_WIDTHS ? DAW_ARR_WIDTHS - 1
                                            : g->width;
    return;
  }
  int i = 0;
  while (i < DAW_ARR_FIXED_N - 1 && daw_arr_fixed[i] != g->fixed) {
    i++;
  }
  /* narrower: finer, on in the list */
  i += dir < 0 ? 1 : -1;
  i = i < 0 ? 0 : (i >= DAW_ARR_FIXED_N ? DAW_ARR_FIXED_N - 1 : i);
  g->fixed = daw_arr_fixed[i];
}

DAW_ARR_GRID daw_arr_grid(const DAW_PROJECT *p, const DAW_ARR_VIEW *v) {
  const DAW_ARR_GRIDSET *gs = &v->grid;
  const int64_t whole = DAW_PPQN * 4;
  if (gs->fixed > 0) {
    const int64_t t = whole / gs->fixed;
    return (DAW_ARR_GRID){gs->triplet ? t * 2 / 3 : t, 0};
  }
  if (gs->fixed < 0) {
    return (DAW_ARR_GRID){daw_arr_bar_ticks(p, v->left) * -gs->fixed,
                          -gs->fixed};
  }
  static const int64_t SUB[] = {DAW_PPQN / 8, DAW_PPQN / 4, DAW_PPQN / 2,
                                DAW_PPQN};
  static const int64_t TRI[] = {DAW_PPQN / 12, DAW_PPQN / 6, DAW_PPQN / 3,
                                DAW_PPQN * 2 / 3, DAW_PPQN * 4 / 3};
  const int64_t *sub = gs->triplet ? TRI : SUB;
  const size_t n =
      gs->triplet ? sizeof TRI / sizeof *TRI : sizeof SUB / sizeof *SUB;
  const int64_t need = (int64_t)daw_arr_grid_cols(gs->width) * v->zoom;
  for (size_t i = 0; i < n; i++) {
    if (sub[i] >= need) {
      return (DAW_ARR_GRID){sub[i], 0};
    }
  }
  const int64_t bar = daw_arr_bar_ticks(p, v->left);
  int bars = 1;
  while (bars < 64 && bar * bars < need) {
    bars *= 2;
  }
  return (DAW_ARR_GRID){bar * bars, bars};
}

void daw_arr_grid_name(DAW_ARR_GRID g, char *buf, size_t len) {
  if (g.bars) {
    snprintf(buf, len, "%d Bar%s", g.bars, g.bars > 1 ? "s" : "");
  } else if (g.ticks > 0 && (DAW_PPQN * 4) % g.ticks == 0) {
    snprintf(buf, len, "1/%lld", (long long)(DAW_PPQN * 4 / g.ticks));
  } else {
    snprintf(buf, len, "%lld ticks", (long long)g.ticks);
  }
}

int64_t daw_arr_grid_len(const DAW_PROJECT *p, DAW_ARR_GRID g, int64_t tick) {
  return g.bars ? (int64_t)g.bars * daw_arr_bar_ticks(p, tick) : g.ticks;
}

int64_t daw_arr_snap(const DAW_PROJECT *p, DAW_ARR_GRID g, int64_t tick,
                     int dir) {
  tick = tick < 0 ? 0 : tick;
  const DAW_TEMPO_MAP *m = &p->tempo;
  const DAW_TEMPO_SEG *s = daw_tempo_map_point(m, tick);
  const DAW_TEMPO_SEG *next = daw_tempo_map_next(m, s);
  const int64_t bar = daw_tempo_seg_bar(s);
  const int64_t unit = g.bars ? (int64_t)g.bars * bar : g.ticks;
  if (unit <= 0 || bar <= 0) {
    return tick;
  }
  int64_t base = tick < s->tick ? 0 : s->tick;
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

int64_t daw_arr_step(const DAW_PROJECT *p, DAW_ARR_GRID g, int64_t tick,
                     int dir) {
  if (dir < 0) {
    return tick <= 0 ? 0 : daw_arr_snap(p, g, tick - 1, -1);
  }
  return daw_arr_snap(p, g, tick + 1, 1);
}

void daw_arr_grid_lines(const DAW_PROJECT *p, const DAW_ARR_VIEW *v,
                        DAW_ARR_GRID g, int cols, uint8_t *lines) {
  const DAW_ARR_GRID bar = {daw_arr_bar_ticks(p, v->left), 1};
  for (int c = 0; c < cols; c++) {
    const int64_t a = daw_arr_col_tick(v, c), b = a + v->zoom;
    lines[c] = 0;
    if (b <= 0) {
      continue;
    }
    if (daw_arr_snap(p, bar, a, 1) < b) {
      lines[c] = 2;
    } else if (daw_arr_snap(p, g, a, 1) < b) {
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
    const double v = strtod(q, &end);
    if (end == q) {
      return 0;
    }
    if (*end == '/') {
      char *e2;
      const long d = strtol(end + 1, &e2, 10);
      if (e2 == end + 1 || (got & 2) || v != (double)(long)v || v < 1 ||
          v > 64 || d < 1 || !daw_tempo_meter_ok((uint32_t)v, (uint32_t)d)) {
        return 0;
      }
      *beats = (uint32_t)v;
      *unit = (uint32_t)d;
      got |= 2;
      q = e2;
    } else {
      if (got & 1) {
        return 0;
      }
      const double m = v * 1000.0 + 0.5;
      if (!(m >= DAW_ARR_BPM_MIN && m < DAW_ARR_BPM_MAX + 1)) {
        return 0;
      }
      *bpm_milli = (uint32_t)m;
      got |= 1;
      q = end;
      if (q[0] == 'b' || q[0] == 'B') { /* "128bpm" */
        q += strncasecmp(q, "bpm", 3) == 0 ? 3 : 0;
      }
    }
    if (*q && *q != ' ' && *q != '\t' && *q != ',') {
      return 0;
    }
  }
}

static int digits(int64_t n) {
  int d = 1;
  for (; n >= 10; n /= 10) {
    d++;
  }
  return d;
}

/* every how many bars the ruler names one */
static int64_t label_every(const DAW_PROJECT *p, const DAW_ARR_VIEW *v,
                           int cols) {
  int64_t bar, beat, rest;
  daw_tempo_map_bbt(&p->tempo, daw_arr_col_tick(v, cols), &bar, &beat, &rest);
  const int64_t w = daw_arr_bar_ticks(p, v->left); /* ticks */
  const int64_t need = (int64_t)(digits(bar) + 1) * v->zoom;
  int64_t k = 1;
  while (k < (1 << 20) && w * k < need) {
    k *= 2;
  }
  return k;
}

void daw_arr_ruler(const DAW_PROJECT *p, const DAW_ARR_VIEW *v, int cols,
                   char *buf, size_t cap, uint8_t *lines) {
  /* the row as one byte a cell ('.' a beat's dot), then UTF-8 */
  char row[1024];
  cols =
      cols < 0 ? 0 : (cols > (int)sizeof row - 1 ? (int)sizeof row - 1 : cols);
  memset(row, ' ', (size_t)cols);
  if (lines) {
    memset(lines, 0, (size_t)cols);
  }
  const int64_t every = label_every(p, v, cols);
  const int64_t beat_len =
      daw_tempo_seg_beat(daw_tempo_map_at(&p->tempo, v->left));
  const int dots = beat_len / v->zoom >= 3;
  const int64_t end = daw_arr_col_tick(v, cols);
  int free_from = 0; /* the first cell a label or dot may use */
  int is_bar;
  /* beat by beat while they're a column or more apart, else bar by bar */
  const int by_bar = beat_len < v->zoom;
  int64_t t = daw_tempo_map_beat(&p->tempo, v->left, &is_bar);
  for (int guard = 0; t < end && guard < 1 << 16; guard++) {
    const int col = daw_arr_tick_col(v, t);
    if (is_bar) {
      int64_t bar, beat, rest;
      daw_tempo_map_bbt(&p->tempo, t, &bar, &beat, &rest);
      if ((bar - 1) % every == 0 && col >= free_from) {
        char num[24];
        int n = snprintf(num, sizeof num, "%lld", (long long)bar);
        for (int i = 0; i < n && col + i < cols; i++) {
          row[col + i] = num[i];
        }
        free_from = col + n + 1;
        if (lines && col < cols) {
          lines[col] = 1;
        }
      }
    } else if (dots && col >= free_from && col < cols) {
      row[col] = '.';
      free_from = col + 1;
    }
    if (by_bar) {
      /* on to the next bar's start: the segment's, or the next one's */
      const DAW_TEMPO_SEG *s = daw_tempo_map_point(&p->tempo, t);
      const int64_t bar = daw_tempo_seg_bar(s);
      int64_t nt = s->tick + ((t - s->tick) / bar + 1) * bar;
      t = daw_tempo_map_beat(&p->tempo, nt, &is_bar);
      is_bar = 1;
    } else {
      t = daw_tempo_map_beat(&p->tempo, t + 1, &is_bar);
    }
  }
  size_t o = 0;
  for (int i = 0; i < cols && o + 4 < cap; i++) {
    if (row[i] == '.') {
      memcpy(buf + o, "·", 2);
      o += 2;
    } else {
      buf[o++] = row[i];
    }
  }
  if (cap) {
    buf[o < cap ? o : cap - 1] = '\0';
  }
}

/* --- the clips ----------------------------------------------------------- */

int daw_arr_clip_at(const DAW_TRACK *t, int64_t tick) {
  int best = -1;
  for (size_t i = 0; i < t->n_clips; i++) {
    const DAW_CLIP *c = t->clips[i];
    if (c->start <= tick && tick < daw_clip_end(c) &&
        (best < 0 || c->start > t->clips[best]->start)) {
      best = (int)i;
    }
  }
  return best;
}

int daw_arr_clip_index(const DAW_TRACK *t, const DAW_CLIP *c) {
  for (size_t i = 0; i < t->n_clips; i++) {
    if (t->clips[i] == c) {
      return (int)i;
    }
  }
  return -1;
}

int64_t daw_arr_clip_edge(const DAW_TRACK *t, int64_t tick, int dir) {
  int64_t best = tick;
  for (size_t i = 0; i < t->n_clips; i++) {
    const int64_t e[2] = {t->clips[i]->start, daw_clip_end(t->clips[i])};
    for (int k = 0; k < 2; k++) {
      if (dir > 0 ? e[k] > tick && (best == tick || e[k] < best)
                  : e[k] < tick && (best == tick || e[k] > best)) {
        best = e[k];
      }
    }
  }
  return best;
}

int daw_arr_pitches(const DAW_CLIP *c, int *lo, int *hi) {
  int any = 0;
  for (size_t i = 0; i < c->n_notes; i++) {
    const DAW_NOTE *n = &c->notes[i];
    if (n->start < 0 || n->start >= c->length) {
      continue;
    }
    if (!any || n->pitch < *lo) {
      *lo = n->pitch;
    }
    if (!any || n->pitch > *hi) {
      *hi = n->pitch;
    }
    any = 1;
  }
  return any;
}

DAW_ARR_HIT daw_arr_hit(const DAW_PROJECT *p, const DAW_ARR_VIEW *v,
                        const DAW_ARR_LANE *lanes, int n, int row, int col) {
  DAW_ARR_HIT h = {DAW_ARR_HIT_NONE, -1, -1, -1, -1, daw_arr_col_tick(v, col)};
  if (row < 0 || col < 0) {
    return h;
  }
  const int k = daw_arr_lane_at(p, lanes, n, row + v->top);
  if (k < 0) {
    return h;
  }
  h.kind = DAW_ARR_HIT_LANE;
  h.lane = k;
  h.track = lanes[k].track;
  h.take = lanes[k].take;
  const DAW_TRACK *t = daw_arr_lane_track(p, &lanes[k]);
  if (!t) {
    return h;
  }
  for (size_t i = 0; i < t->n_clips; i++) {
    const DAW_CLIP *c = t->clips[i];
    const int first = daw_arr_tick_col(v, c->start);
    const int last = daw_arr_tick_col(v, daw_clip_end(c) - 1);
    if (col < first || col > last ||
        (h.clip >= 0 && c->start < t->clips[h.clip]->start)) {
      continue;
    }
    const int w = last - first + 1;
    h.clip = (int)i;
    h.kind = w >= 4 && col == first  ? DAW_ARR_HIT_CLIP_START
             : w >= 2 && col == last ? DAW_ARR_HIT_CLIP_END
                                     : DAW_ARR_HIT_CLIP;
  }
  return h;
}

/* --- the clips' edits ---------------------------------------------------- */

void daw_arr_touch_clip(DAW_HISTORY *h, DAW_CLIP *c) {
  daw_edit_touch(h, &c->start, 2 * sizeof(int64_t)); /* start, length */
  daw_edit_touch_array(h, &c->notes, &c->n_notes, &c->cap_notes,
                       sizeof(*c->notes));
  daw_edit_touch_array(h, &c->ctls, &c->n_ctls, &c->cap_ctls, sizeof(*c->ctls));
  daw_edit_touch_array(h, &c->ex, &c->n_ex, &c->cap_ex, sizeof(*c->ex));
  daw_edit_touch_array(h, &c->sysex, &c->n_sysex, &c->cap_sysex,
                       sizeof(*c->sysex));
  daw_edit_touch_array(h, &c->sx_data, &c->n_sx_data, &c->cap_sx_data, 1);
  if (c->sample) {
    daw_edit_touch(h, &c->offset, sizeof c->offset);
    daw_edit_touch(h, &c->gain, sizeof c->gain);
    daw_edit_touch(h, &c->fade_in, 2 * sizeof(int64_t)); /* in, out */
    daw_edit_touch(h, &c->curve_in, 2 * sizeof(float));  /* their curves */
    daw_edit_touch(h, &c->warp, sizeof c->warp);
    daw_edit_touch(h, &c->fx, sizeof c->fx);
    daw_edit_touch(h, &c->tonal, sizeof c->tonal);
    daw_edit_touch(h, &c->transpose, sizeof c->transpose);
    daw_edit_touch(h, &c->formants, sizeof c->formants);
    daw_edit_touch(h, &c->bpm_milli, sizeof c->bpm_milli);
    daw_edit_touch_array(h, &c->markers, &c->n_markers, &c->cap_markers,
                         sizeof(*c->markers));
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

/* whether clip c can go onto track t: MIDI onto a MIDI track, audio
 * onto an audio track */
int daw_arr_fits(const DAW_TRACK *t, const DAW_CLIP *c) {
  return c->sample ? t->kind == DAW_TRACK_AUDIO : t->kind == DAW_TRACK_MIDI;
}

/* a new clip at t's end, recorded */
DAW_CLIP *daw_arr_add_clip(DAW_HISTORY *h, DAW_TRACK *t, int64_t start,
                           int64_t length) {
  DAW_CLIP *c = daw_clip_add(t, start, length);
  return c && daw_edit_clip_added(h, t, t->n_clips - 1) ? c : NULL;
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
    const DAW_NOTE *n = &from->notes[i];
    if (n->start >= lo && n->start < hi &&
        !daw_clip_note_copy(to, from, *n, n->start - shift)) {
      return 0;
    }
  }
  return 1;
}
