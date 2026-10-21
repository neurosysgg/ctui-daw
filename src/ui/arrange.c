#include "arrange.h"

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
  v->lane_h = 2;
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

int daw_arr_lanes(const DAW_PROJECT *p, int lane_h, DAW_ARR_LANE *out,
                  int cap) {
  int n = 0;
  for (size_t i = 0; i < p->n_tracks && n < cap; i++) {
    if (!daw_arr_hidden(p, (int)i)) {
      const DAW_TRACK *t = p->tracks[i];
      const int depth = depth_of(p, (int)i);
      out[n] = (DAW_ARR_LANE){(int)i, depth, n * lane_h, -1};
      n++;
      for (size_t k = 0; t->takes_shown && k < t->n_takes && n < cap; k++) {
        out[n] = (DAW_ARR_LANE){(int)i, depth, n * lane_h, (int)k};
        n++;
      }
    }
  }
  return n;
}

int daw_arr_lane_of(const DAW_ARR_LANE *l, int n, int track) {
  return daw_arr_lane_find(l, n, track, -1);
}

int daw_arr_lane_find(const DAW_ARR_LANE *l, int n, int track, int take) {
  for (int i = 0; i < n; i++) {
    if (l[i].track == track && l[i].take == take) {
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
  const int r = row + v->top;
  if (row < 0 || col < 0 || r < 0 || v->lane_h <= 0) {
    return h;
  }
  const int k = r / v->lane_h;
  if (k >= n) {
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

static void touch_clip(DAW_HISTORY *h, DAW_CLIP *c) {
  daw_edit_touch(h, &c->start, 2 * sizeof(int64_t)); /* start, length */
  daw_edit_touch_array(h, &c->notes, &c->n_notes, &c->cap_notes,
                       sizeof(*c->notes));
  if (c->sample) {
    daw_edit_touch(h, &c->offset, sizeof c->offset);
    daw_edit_touch(h, &c->gain, sizeof c->gain);
    daw_edit_touch(h, &c->fade_in, 2 * sizeof(int64_t)); /* in, out */
    daw_edit_touch(h, &c->warp, sizeof c->warp);
    daw_edit_touch(h, &c->bpm_milli, sizeof c->bpm_milli);
    daw_edit_touch_array(h, &c->markers, &c->n_markers, &c->cap_markers,
                         sizeof(*c->markers));
  }
}

/* from's warp markers into to, their ticks shift earlier (to's own
 * dropped first); 0 out of memory */
static int copy_markers(DAW_CLIP *to, const DAW_CLIP *from, int64_t shift) {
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
static int fits(const DAW_TRACK *t, const DAW_CLIP *c) {
  return c->sample ? t->kind == DAW_TRACK_AUDIO : t->kind == DAW_TRACK_MIDI;
}

/* a new clip at t's end, recorded */
static DAW_CLIP *add_clip(DAW_HISTORY *h, DAW_TRACK *t, int64_t start,
                          int64_t length) {
  DAW_CLIP *c = daw_clip_add(t, start, length);
  return c && daw_edit_clip_added(h, t, t->n_clips - 1) ? c : NULL;
}

/* from's notes starting in [lo, hi) into to, shift earlier */
static int copy_notes(DAW_CLIP *to, const DAW_CLIP *from, int64_t lo,
                      int64_t hi, int64_t shift) {
  for (size_t i = 0; i < from->n_notes; i++) {
    const DAW_NOTE *n = &from->notes[i];
    if (n->start >= lo && n->start < hi &&
        !daw_clip_note(to, n->start - shift, n->length, n->pitch,
                       n->velocity)) {
      return 0;
    }
  }
  return 1;
}

/* --- audio clips: a stretch of a sample, its offset in frames --------- */

/* the declick a cut edge gets (Ableton's fades on clip edges) */
static int64_t declick(const DAW_PROJECT *p) {
  return (int64_t)p->rate * DAW_CLIP_FADE_MS / 1000;
}

/* to playing from's audio as it sounds at tick `at` on the timeline:
 * the same sample, gain and fades, its offset there */
static void audio_from(const DAW_PROJECT *p, DAW_CLIP *to, const DAW_CLIP *from,
                       int64_t at) {
  to->sample = from->sample;
  to->gain = from->gain;
  to->fade_in = from->fade_in;
  to->fade_out = from->fade_out;
  to->warp = from->warp;
  to->bpm_milli = from->bpm_milli;
  to->offset = daw_clip_offset_at(from, &p->tempo, at);
  copy_markers(to, from, at - from->start);
}

/* to holds from's insides from tick `at` of the timeline on (from's
 * start: all of it) -- the notes from there, moved as far, or the audio
 * playing there */
static int copy_body(const DAW_PROJECT *p, DAW_CLIP *to, const DAW_CLIP *from,
                     int64_t at, int64_t shift) {
  if (from->sample) {
    audio_from(p, to, from, at);
    return 1;
  }
  /* from its start: every note, the hidden ones before it too */
  return copy_notes(to, from, at == from->start ? INT64_MIN : at - from->start,
                    INT64_MAX, shift);
}

/* the earliest start c's audio can be trimmed out to (its offset 0), and
 * the furthest end (the sample's last frame); a MIDI clip's: none */
static int64_t audio_first(const DAW_PROJECT *p, const DAW_CLIP *c) {
  if (!c->sample) {
    return INT64_MIN;
  }
  const int64_t t = daw_clip_tick_of(c, &p->tempo, 0);
  return t > 0 ? t : 0;
}

static int64_t audio_last(const DAW_PROJECT *p, const DAW_CLIP *c) {
  if (!c->sample || !c->sample->total) {
    return INT64_MAX;
  }
  return daw_clip_tick_of(c, &p->tempo, (int64_t)c->sample->total);
}

/* c keeps the notes starting before `before` (touched first) */
static void keep_before(DAW_HISTORY *h, DAW_CLIP *c, int64_t before) {
  touch_clip(h, c);
  size_t k = 0;
  for (size_t i = 0; i < c->n_notes; i++) {
    if (c->notes[i].start < before) {
      c->notes[k++] = c->notes[i];
    }
  }
  c->n_notes = k;
}

/* c's start to tick, its notes (its audio) where they were on the
 * timeline */
static void shift_start(DAW_HISTORY *h, const DAW_PROJECT *p, DAW_CLIP *c,
                        int64_t tick) {
  touch_clip(h, c);
  const int64_t d = tick - c->start, end = daw_clip_end(c);
  for (size_t i = 0; i < c->n_notes; i++) {
    c->notes[i].start -= d;
  }
  if (c->sample) {
    c->offset = daw_clip_offset_at(c, &p->tempo, tick);
    for (size_t i = 0; i < c->n_markers; i++) {
      c->markers[i].tick -= d; /* where they were on the timeline */
    }
  }
  c->start = tick;
  c->length = end - tick;
}

int daw_arr_clear(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t, int64_t a,
                  int64_t b, const DAW_CLIP *keep) {
  if (b <= a) {
    return 1;
  }
  /* from the end: a clip taken out moves only the ones after it, a tail
   * split off goes after them all */
  for (size_t k = t->n_clips; k-- > 0;) {
    DAW_CLIP *c = t->clips[k];
    const int64_t cs = c->start, ce = daw_clip_end(c);
    if (c == keep || ce <= a || cs >= b) {
      continue;
    }
    if (cs >= a && ce <= b) {
      if (!daw_edit_clip_remove(h, t, k)) {
        return 0;
      }
    } else if (cs < a && ce > b) {
      DAW_CLIP *tail = add_clip(h, t, b, ce - b);
      if (!tail || !copy_body(p, tail, c, b, b - cs)) {
        return 0;
      }
      keep_before(h, c, a - cs);
      c->length = a - cs;
      if (c->sample) {
        c->fade_out = tail->fade_in = declick(p);
      }
    } else if (cs < a) {
      touch_clip(h, c);
      c->length = a - cs;
      c->fade_out = c->sample ? declick(p) : c->fade_out;
    } else {
      shift_start(h, p, c, b);
      c->fade_in = c->sample ? declick(p) : c->fade_in;
    }
  }
  return 1;
}

void daw_arr_fit(DAW_HISTORY *h, DAW_PROJECT *p) {
  int64_t end = p->length;
  for (size_t i = 0; i < p->n_tracks; i++) {
    const DAW_TRACK *t = p->tracks[i];
    for (size_t k = 0; k < t->n_clips; k++) {
      const int64_t e = daw_clip_end(t->clips[k]);
      end = e > end ? e : end;
    }
  }
  if (end != p->length) {
    daw_edit_touch(h, &p->length, sizeof p->length);
    p->length = end;
  }
}

DAW_CLIP *daw_arr_move(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *from,
                       DAW_CLIP *c, DAW_TRACK *to, int64_t start) {
  const int at = daw_arr_clip_index(from, c);
  if (!fits(to, c) || at < 0) {
    return NULL;
  }
  start = start < 0 ? 0 : start;
  DAW_CLIP *now = c;
  if (to == from) {
    touch_clip(h, c);
    c->start = start;
  } else {
    now = add_clip(h, to, start, c->length);
    if (!now || !copy_body(p, now, c, c->start, 0) ||
        !daw_edit_clip_remove(h, from, (size_t)at)) {
      return NULL;
    }
  }
  if (!daw_arr_clear(h, p, to, start, start + now->length, now)) {
    return NULL;
  }
  daw_arr_fit(h, p);
  return now;
}

int daw_arr_trim_start(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                       DAW_CLIP *c, int64_t tick) {
  const int64_t was = c->start, end = daw_clip_end(c);
  const int64_t first = audio_first(p, c);
  tick = tick >= end ? end - 1 : tick;
  tick = tick < first ? first : tick; /* not before the sample's start */
  tick = tick < 0 ? 0 : tick;
  if (tick == was) {
    return 0;
  }
  shift_start(h, p, c, tick);
  return tick > was || daw_arr_clear(h, p, t, tick, was, c);
}

int daw_arr_trim_end(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t, DAW_CLIP *c,
                     int64_t tick) {
  const int64_t was = daw_clip_end(c), last = audio_last(p, c);
  tick = tick > last ? last : tick; /* not past the sample's end */
  tick = tick <= c->start ? c->start + 1 : tick;
  if (tick == was) {
    return 0;
  }
  touch_clip(h, c);
  c->length = tick - c->start;
  if (tick > was && !daw_arr_clear(h, p, t, was, tick, c)) {
    return 0;
  }
  daw_arr_fit(h, p);
  return 1;
}

DAW_CLIP *daw_arr_split(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                        DAW_CLIP *c, int64_t tick) {
  const int64_t end = daw_clip_end(c), rel = tick - c->start;
  if (tick <= c->start || tick >= end) {
    return NULL;
  }
  DAW_CLIP *tail = add_clip(h, t, tick, end - tick);
  if (!tail || !copy_body(p, tail, c, tick, rel)) {
    return NULL;
  }
  keep_before(h, c, rel);
  c->length = rel;
  if (c->sample) {
    c->fade_out = tail->fade_in = declick(p);
  }
  return tail;
}

DAW_CLIP *daw_arr_paste(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                        const DAW_CLIP *src, int64_t start) {
  if (!fits(t, src)) {
    return NULL;
  }
  start = start < 0 ? 0 : start;
  DAW_CLIP *d = add_clip(h, t, start, src->length);
  if (!d || !copy_body(p, d, src, src->start, 0) ||
      !daw_arr_clear(h, p, t, start, start + src->length, d)) {
    return NULL;
  }
  daw_arr_fit(h, p);
  return d;
}

DAW_CLIP *daw_arr_duplicate(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                            DAW_CLIP *c) {
  return daw_arr_paste(h, p, t, c, daw_clip_end(c));
}

DAW_CLIP *daw_arr_clip_copy(const DAW_CLIP *c) {
  DAW_CLIP *d = calloc(1, sizeof(*d));
  if (!d) {
    return NULL;
  }
  d->start = c->start;
  d->length = c->length;
  d->sample = c->sample;
  d->offset = c->offset;
  d->gain = c->gain;
  d->fade_in = c->fade_in;
  d->fade_out = c->fade_out;
  d->warp = c->warp;
  d->bpm_milli = c->bpm_milli;
  if (!copy_notes(d, c, INT64_MIN, INT64_MAX, 0) || !copy_markers(d, c, 0)) {
    daw_clip_free(d);
    return NULL;
  }
  return d;
}

DAW_CLIP *daw_arr_new_clip(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                           int64_t start, int64_t length) {
  if (t->kind != DAW_TRACK_MIDI || length <= 0) {
    return NULL;
  }
  start = start < 0 ? 0 : start;
  DAW_CLIP *c = add_clip(h, t, start, length);
  if (!c || !daw_arr_clear(h, p, t, start, start + length, c)) {
    return NULL;
  }
  daw_arr_fit(h, p);
  return c;
}

DAW_CLIP *daw_arr_new_audio(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                            int64_t start, const DAW_SAMPLE *s) {
  if (t->kind != DAW_TRACK_AUDIO || !s->total) {
    return NULL;
  }
  start = start < 0 ? 0 : start;
  const int64_t f = daw_tempo_map_frame(&p->tempo, start) + (int64_t)s->total;
  int64_t length = daw_tempo_map_tick(&p->tempo, f) - start;
  length = length < 1 ? 1 : length;
  DAW_CLIP *c = add_clip(h, t, start, length);
  if (!c) {
    return NULL;
  }
  c->sample = s;
  c->fade_in = c->fade_out = declick(p);
  /* a loop warped (d7, Ableton's default): its BPM guessed from its
   * length, which then is whole beats of the song's */
  c->bpm_milli = daw_clip_guess_bpm(s->total, s->rate);
  if (c->bpm_milli) {
    c->warp = 1;
    c->length = daw_clip_tick_of(c, &p->tempo, (int64_t)s->total) - start;
    c->length = c->length < 1 ? 1 : c->length;
    length = c->length;
  }
  if (!daw_arr_clear(h, p, t, start, start + length, c)) {
    return NULL;
  }
  daw_arr_fit(h, p);
  return c;
}

DAW_CLIP *daw_arr_new_audio_part(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                                 int64_t start, int64_t length,
                                 const DAW_SAMPLE *s, int64_t offset) {
  if (t->kind != DAW_TRACK_AUDIO || length < 1 || start < 0 || offset < 0) {
    return NULL;
  }
  DAW_CLIP *c = add_clip(h, t, start, length);
  if (!c) {
    return NULL;
  }
  c->sample = s;
  c->offset = offset;
  c->fade_in = c->fade_out = declick(p);
  if (!daw_arr_clear(h, p, t, start, start + length, c)) {
    return NULL;
  }
  daw_arr_fit(h, p);
  return c;
}

/* --- warp markers (d7b) --------------------------------------------------- */

/* c's offset kept as what its markers play at its start */
static void marker_offset(const DAW_PROJECT *p, DAW_CLIP *c) {
  c->offset = daw_clip_offset_at(c, &p->tempo, c->start);
}

int daw_arr_marker_add(DAW_HISTORY *h, const DAW_PROJECT *p, DAW_CLIP *c,
                       int64_t tick) {
  if (!c->sample || !c->warp || !c->bpm_milli) {
    return -1;
  }
  const int64_t frame = daw_clip_offset_at(c, &p->tempo, tick);
  daw_edit_touch_array(h, &c->markers, &c->n_markers, &c->cap_markers,
                       sizeof(*c->markers));
  return daw_clip_marker_add(c, tick - c->start, frame);
}

int64_t daw_arr_marker_move(DAW_HISTORY *h, const DAW_PROJECT *p, DAW_CLIP *c,
                            size_t i, int64_t tick) {
  if (i >= c->n_markers) {
    return INT64_MIN;
  }
  int64_t u = tick - c->start;
  /* between its neighbours, a tick off each */
  if (i > 0 && u <= c->markers[i - 1].tick) {
    u = c->markers[i - 1].tick + 1;
  }
  if (i + 1 < c->n_markers && u >= c->markers[i + 1].tick) {
    u = c->markers[i + 1].tick - 1;
  }
  if (u != c->markers[i].tick) {
    daw_edit_touch_array(h, &c->markers, &c->n_markers, &c->cap_markers,
                         sizeof(*c->markers));
    daw_edit_touch(h, &c->offset, sizeof c->offset);
    c->markers[i].tick = u;
    marker_offset(p, c);
  }
  return c->start + c->markers[i].tick;
}

int daw_arr_marker_delete(DAW_HISTORY *h, const DAW_PROJECT *p, DAW_CLIP *c,
                          size_t i) {
  if (i >= c->n_markers) {
    return 0;
  }
  daw_edit_touch_array(h, &c->markers, &c->n_markers, &c->cap_markers,
                       sizeof(*c->markers));
  daw_edit_touch(h, &c->offset, sizeof c->offset);
  daw_clip_marker_remove(c, i);
  marker_offset(p, c);
  return 1;
}

int daw_arr_delete(DAW_HISTORY *h, DAW_TRACK *t, DAW_CLIP *c) {
  const int at = daw_arr_clip_index(t, c);
  return at >= 0 && daw_edit_clip_remove(h, t, (size_t)at);
}

/* --- take lanes ----------------------------------------------------------- */

DAW_TRACK *daw_arr_take_new(DAW_HISTORY *h, DAW_TRACK *t) {
  int most = 0;
  for (size_t k = 0; k < t->n_takes; k++) {
    int n;
    if (sscanf(t->takes[k]->name, "Take %d", &n) == 1 && n > most) {
      most = n;
    }
  }
  char name[32];
  snprintf(name, sizeof name, "Take %d", most + 1);
  DAW_TRACK *l = daw_take_add(t, name);
  return l && daw_edit_take_added(h, t, t->n_takes - 1) ? l : NULL;
}

int daw_arr_take_delete(DAW_HISTORY *h, DAW_TRACK *t, size_t k) {
  return daw_edit_take_remove(h, t, k);
}

int daw_arr_comp(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                 const DAW_TRACK *lane, int64_t a, int64_t b) {
  if (b <= a) {
    return 1;
  }
  if (!daw_arr_clear(h, p, t, a, b, NULL)) {
    return 0;
  }
  for (size_t i = 0; i < lane->n_clips; i++) {
    const DAW_CLIP *c = lane->clips[i];
    const int64_t cs = c->start, ce = daw_clip_end(c);
    const int64_t x = a > cs ? a : cs, y = b < ce ? b : ce;
    if (y <= x) {
      continue;
    }
    DAW_CLIP *d = add_clip(h, t, x, y - x);
    if (!d) {
      return 0;
    }
    if (c->sample) {
      audio_from(p, d, c, x);
      d->fade_in = x > cs ? declick(p) : d->fade_in;
      d->fade_out = y < ce ? declick(p) : d->fade_out;
    } else if (!copy_notes(d, c, x == cs ? INT64_MIN : x - cs,
                           y == ce ? INT64_MAX : y - cs, x - cs)) {
      return 0;
    }
  }
  daw_arr_fit(h, p);
  return 1;
}

/* --- a time selection's clipboard ---------------------------------------- */

void daw_arr_range_free(DAW_CLIP **clips, size_t n) {
  for (size_t i = 0; i < n; i++) {
    daw_clip_free(clips[i]);
  }
  free(clips);
}

int daw_arr_range_copy(const DAW_PROJECT *p, const DAW_TRACK *t, int64_t a,
                       int64_t b, DAW_CLIP ***out, size_t *n) {
  *out = NULL;
  *n = 0;
  if (b <= a || !t->n_clips) {
    return 1;
  }
  DAW_CLIP **got = calloc(t->n_clips, sizeof *got);
  if (!got) {
    return 0;
  }
  size_t k = 0;
  for (size_t i = 0; i < t->n_clips; i++) {
    const DAW_CLIP *c = t->clips[i];
    const int64_t cs = c->start, ce = daw_clip_end(c);
    const int64_t x = a > cs ? a : cs, y = b < ce ? b : ce;
    if (y <= x) {
      continue;
    }
    /* comp's stretch, starting from a */
    DAW_CLIP *d = calloc(1, sizeof *d);
    got[k] = d;
    if (!d) {
      daw_arr_range_free(got, k);
      return 0;
    }
    k++;
    d->start = x - a;
    d->length = y - x;
    if (c->sample) {
      audio_from(p, d, c, x);
      d->fade_in = x > cs ? declick(p) : d->fade_in;
      d->fade_out = y < ce ? declick(p) : d->fade_out;
    } else if (!copy_notes(d, c, x == cs ? INT64_MIN : x - cs,
                           y == ce ? INT64_MAX : y - cs, x - cs)) {
      daw_arr_range_free(got, k);
      return 0;
    }
  }
  if (!k) {
    free(got);
    return 1;
  }
  *out = got;
  *n = k;
  return 1;
}

int daw_arr_range_paste(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                        DAW_CLIP *const *clips, size_t n, int64_t length,
                        int64_t at) {
  at = at < 0 ? 0 : at;
  if (!daw_arr_clear(h, p, t, at, at + length, NULL)) {
    return 0;
  }
  for (size_t i = 0; i < n; i++) {
    if (fits(t, clips[i]) &&
        !daw_arr_paste(h, p, t, clips[i], at + clips[i]->start)) {
      return 0;
    }
  }
  daw_arr_fit(h, p);
  return 1;
}

/* whether n (of a clip starting at at) sounds at tick */
static int sounds(const DAW_NOTE *n, int64_t at, int64_t tick) {
  return at + n->start <= tick && tick < at + n->start + n->length;
}

/* whether every note of a (at a0) sounding at tick has its double in b
 * (at b0), the same start on the timeline, length and pitch */
static int notes_in(const DAW_CLIP *a, int64_t a0, const DAW_CLIP *b,
                    int64_t b0, int64_t tick) {
  for (size_t i = 0; i < a->n_notes; i++) {
    const DAW_NOTE *n = &a->notes[i];
    if (!sounds(n, a0, tick)) {
      continue;
    }
    int found = 0;
    for (size_t j = 0; b && j < b->n_notes && !found; j++) {
      const DAW_NOTE *m = &b->notes[j];
      found = b0 + m->start == a0 + n->start && m->length == n->length &&
              m->pitch == n->pitch;
    }
    if (!found) {
      return 0;
    }
  }
  return 1;
}

int daw_arr_take_used(const DAW_PROJECT *p, const DAW_TRACK *t,
                      const DAW_CLIP *c, int64_t tick) {
  if (tick < c->start || tick >= daw_clip_end(c)) {
    return 0;
  }
  const int at = daw_arr_clip_at(t, tick);
  const DAW_CLIP *m = at >= 0 ? t->clips[at] : NULL;
  if (c->sample) {
    return m && m->sample == c->sample && m->warp == c->warp &&
           m->bpm_milli == c->bpm_milli &&
           daw_clip_tick_of(m, &p->tempo, 0) ==
               daw_clip_tick_of(c, &p->tempo, 0);
  }
  return m && notes_in(c, c->start, m, m->start, tick) &&
         notes_in(m, m->start, c, c->start, tick);
}

/* --- the tracks' edits --------------------------------------------------- */

/* whether track k is inside track g (at any depth) */
static int inside(const DAW_PROJECT *p, int k, int g) {
  for (int a = p->tracks[k]->parent, n = 0; a >= 0 && n < 64;
       a = p->tracks[a]->parent, n++) {
    if (a == g) {
      return 1;
    }
  }
  return 0;
}

int daw_arr_subtree_end(const DAW_PROJECT *p, int i) {
  int j = i;
  while (j + 1 < (int)p->n_tracks && inside(p, j + 1, i)) {
    j++;
  }
  return j;
}

/* a track just made (daw_track_add's place) moved to index at; 0 if it
 * couldn't be */
static int place(DAW_PROJECT *p, DAW_TRACK *t, size_t at) {
  const size_t from = (size_t)daw_track_index(p, t);
  if (at == from) {
    return 1;
  }
  daw_track_detach(p, from);
  if (!daw_track_attach(p, at, t)) {
    daw_track_free(t);
    return 0;
  }
  return 1;
}

int daw_arr_track_new(DAW_HISTORY *h, DAW_PROJECT *p, int after,
                      DAW_TRACK_KIND kind) {
  const int n = (int)p->n_tracks;
  after = after >= n ? n - 1 : after;
  /* after a return: after the last other track */
  const int first = (int)daw_project_first_return(p);
  after = after >= first ? first - 1 : after;
  const int parent = after >= 0 ? p->tracks[after]->parent : -1;
  const int at = after >= 0 ? daw_arr_subtree_end(p, after) + 1 : 0;
  char name[32];
  snprintf(name, sizeof name, "%d %s", at + 1,
           kind == DAW_TRACK_AUDIO ? "Audio" : "MIDI");
  DAW_TRACK *t = daw_track_add(
      p, name, kind == DAW_TRACK_AUDIO ? DAW_TRACK_AUDIO : DAW_TRACK_MIDI,
      parent);
  if (!t || !place(p, t, (size_t)at) || !daw_edit_track_added(h, (size_t)at)) {
    return -1;
  }
  return at;
}

int daw_arr_group(DAW_HISTORY *h, DAW_PROJECT *p, int first, int last) {
  if (first > last) {
    int x = first;
    first = last;
    last = x;
  }
  if (first < 0 || last >= (int)daw_project_first_return(p)) {
    return -1; /* returns aren't grouped */
  }
  const int parent = p->tracks[first]->parent;
  int end = daw_arr_subtree_end(p, last);
  for (int k = first; k <= end; k++) {
    const int pk = p->tracks[k]->parent;
    if (pk != parent && pk < first) {
      return -1; /* not one group's tracks */
    }
    const int e = daw_arr_subtree_end(p, k);
    end = e > end ? e : end;
  }
  DAW_TRACK *g = daw_track_add(p, "Group", DAW_TRACK_GROUP, parent);
  if (!g || !place(p, g, (size_t)first) ||
      !daw_edit_track_added(h, (size_t)first)) {
    return -1;
  }
  for (int k = first + 1; k <= end + 1; k++) {
    int *pk = &p->tracks[k]->parent;
    if (*pk == parent) {
      daw_edit_touch(h, pk, sizeof *pk);
      *pk = first;
    }
  }
  return first;
}

int daw_arr_track_delete(DAW_HISTORY *h, DAW_PROJECT *p, int first, int last) {
  if (first > last) {
    int x = first;
    first = last;
    last = x;
  }
  if (first < 0 || last >= (int)p->n_tracks) {
    return 0;
  }
  int end = last;
  for (int k = first; k <= end; k++) {
    const int e = daw_arr_subtree_end(p, k);
    end = e > end ? e : end;
  }
  int gone = 0;
  for (int k = end; k >= first; k--) {
    const int r = daw_return_order(p, k);
    if (r >= 0) {
      /* every send after it one return down, its own gone */
      for (size_t i = 0; i < p->n_tracks; i++) {
        float *send = p->tracks[i]->chain.mixer.send;
        daw_edit_touch(h, send, sizeof(float) * DAW_SENDS);
        memmove(&send[r], &send[r + 1],
                sizeof(float) * (size_t)(DAW_SENDS - 1 - r));
        send[DAW_SENDS - 1] = 0.0f;
      }
    }
    gone += daw_edit_track_remove(h, (size_t)k);
  }
  return gone;
}

int daw_arr_return_new(DAW_HISTORY *h, DAW_PROJECT *p) {
  DAW_TRACK *t = daw_track_add(p, "Return", DAW_TRACK_RETURN, -1);
  if (!t) {
    return -1;
  }
  const size_t at = p->n_tracks - 1;
  return daw_edit_track_added(h, at) ? (int)at : -1;
}

/* --- flatten and bounce (d9f) --------------------------------------------- */

#define PART_QUIET 1e-5f
#define PARTS_MAX 4096

typedef struct {
  int64_t a, b; /* ticks */
} SPAN;

static int span_cmp(const void *x, const void *y) {
  const SPAN *a = x, *b = y;
  return a->a < b->a ? -1 : a->a > b->a;
}

/* the frame past the last loud one in [from, to) by s's peaks (to when
 * it has none: kept whole), from when it's all quiet */
static int64_t last_loud(const DAW_SAMPLE *s, int64_t from, int64_t to) {
  if (!s->peaks || !s->peaks->v[0]) {
    return to;
  }
  const float *v = s->peaks->v[0];
  const int64_t n = (int64_t)s->peaks->n[0];
  int64_t k = (to + DAW_PEAK_BASE - 1) / DAW_PEAK_BASE;
  const int64_t k0 = from / DAW_PEAK_BASE;
  k = k > n ? n : k;
  while (k > k0) {
    k--;
    if (v[2 * k] <= -PART_QUIET || v[2 * k + 1] >= PART_QUIET) {
      const int64_t end = (k + 1) * DAW_PEAK_BASE;
      return end < to ? end : to;
    }
  }
  return from;
}

/* the first tick at or after frame f */
static int64_t tick_up(const DAW_TEMPO_MAP *m, int64_t f) {
  int64_t t = daw_tempo_map_tick(m, f);
  while (daw_tempo_map_frame(m, t) < f) {
    t++;
  }
  return t;
}

size_t daw_arr_render_parts(const DAW_PROJECT *p, int i, const DAW_SAMPLE *s,
                            int64_t frames, DAW_ARR_PART *out, size_t cap) {
  const DAW_TEMPO_MAP *m = &p->tempo;
  const int last = daw_arr_subtree_end(p, i);
  size_t n = 0, room = 16;
  SPAN *sp = malloc(room * sizeof *sp);
  for (int k = i; sp && k <= last; k++) {
    const DAW_TRACK *t = p->tracks[k];
    for (size_t c = 0; sp && c < t->n_clips; c++) {
      if (n == room) {
        SPAN *g = realloc(sp, (room *= 2) * sizeof *sp);
        if (!g) {
          free(sp);
          sp = NULL;
          break;
        }
        sp = g;
      }
      sp[n++] = (SPAN){t->clips[c]->start, daw_clip_end(t->clips[c])};
    }
  }
  if (!sp) {
    return 0;
  }
  qsort(sp, n, sizeof *sp, span_cmp);
  size_t runs = 0;
  for (size_t k = 0; k < n; k++) { /* runs: overlapping or touching */
    if (runs && sp[k].a <= sp[runs - 1].b) {
      sp[runs - 1].b = sp[k].b > sp[runs - 1].b ? sp[k].b : sp[runs - 1].b;
    } else {
      sp[runs++] = sp[k];
    }
  }
  if (!runs) { /* nothing played: what's loud in it, from the start */
    const int64_t e = last_loud(s, 0, frames);
    if (e > 0 && cap) {
      out[0] = (DAW_ARR_PART){0, tick_up(m, e), 0};
      free(sp);
      return 1;
    }
  }
  size_t got = 0;
  for (size_t k = 0; k < runs && got < cap; k++) {
    const int64_t a = sp[k].a < 0 ? 0 : sp[k].a;
    const int64_t fa = daw_tempo_map_frame(m, a);
    const int64_t fb = daw_tempo_map_frame(m, sp[k].b);
    if (fa >= frames) {
      break;
    }
    const int64_t limit =
        k + 1 < runs ? daw_tempo_map_frame(m, sp[k + 1].a) : frames;
    int64_t fe = last_loud(s, fb < limit ? fb : limit, limit);
    fe = fe > fb ? fe : fb;
    fe = fe < frames ? fe : frames;
    int64_t te = tick_up(m, fe);
    if (k + 1 < runs && te > sp[k + 1].a) {
      te = sp[k + 1].a;
    }
    if (te > a) {
      out[got++] = (DAW_ARR_PART){a, te - a, fa};
    }
  }
  free(sp);
  return got;
}

int daw_arr_place_parts(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                        const DAW_SAMPLE *s, const DAW_ARR_PART *parts,
                        size_t n) {
  for (size_t k = 0; k < n; k++) {
    DAW_CLIP *c = daw_arr_new_audio_part(h, p, t, parts[k].start,
                                         parts[k].length, s, parts[k].offset);
    if (!c) {
      return 0;
    }
    c->fade_in = c->fade_out = 0; /* the file's frames back to back */
  }
  return 1;
}

int daw_arr_flatten(DAW_HISTORY *h, DAW_PROJECT *p, int i) {
  DAW_TRACK *t = i >= 0 && (size_t)i < p->n_tracks ? p->tracks[i] : NULL;
  if (!t || !t->frozen) {
    return 0;
  }
  DAW_ARR_PART *parts = malloc(PARTS_MAX * sizeof *parts);
  if (!parts) {
    return 0;
  }
  const DAW_SAMPLE *s = t->frozen;
  const size_t n =
      daw_arr_render_parts(p, i, s, t->frozen_frames, parts, PARTS_MAX);
  int ok = 1;
  while (ok && t->n_takes) {
    ok = daw_edit_take_remove(h, t, t->n_takes - 1);
  }
  while (ok && t->n_clips) {
    ok = daw_edit_clip_remove(h, t, t->n_clips - 1);
  }
  while (ok && t->chain.n_devices) {
    ok = daw_edit_remove(h, &t->chain, t->chain.n_devices - 1);
  }
  if (ok) {
    daw_edit_touch(h, &t->kind, sizeof t->kind);
    daw_edit_touch(h, &t->frozen, sizeof t->frozen);
    daw_edit_touch(h, &t->frozen_frames, sizeof t->frozen_frames);
    t->kind = DAW_TRACK_AUDIO;
    t->frozen = NULL;
    t->frozen_frames = 0;
    ok = daw_arr_place_parts(h, p, t, s, parts, n);
  }
  free(parts);
  return ok;
}

int daw_arr_bounce(DAW_HISTORY *h, DAW_PROJECT *p, int i, const DAW_SAMPLE *s,
                   int64_t frames) {
  if (i < 0 || (size_t)i >= p->n_tracks) {
    return -1;
  }
  DAW_ARR_PART *parts = malloc(PARTS_MAX * sizeof *parts);
  if (!parts) {
    return -1;
  }
  const size_t n = daw_arr_render_parts(p, i, s, frames, parts, PARTS_MAX);
  const DAW_TRACK *src = p->tracks[i];
  char name[300];
  snprintf(name, sizeof name, "%s bounce", src->name);
  const DAW_MIXER mix = src->chain.mixer;
  const int at = daw_arr_track_new(h, p, i, DAW_TRACK_AUDIO);
  DAW_TRACK *t = at >= 0 ? p->tracks[at] : NULL;
  int ok = t && daw_edit_name(h, &t->name, name);
  if (ok) {
    t->chain.mixer.volume = mix.volume;
    t->chain.mixer.pan = mix.pan;
    ok = daw_arr_place_parts(h, p, t, s, parts, n);
  }
  free(parts);
  return ok ? at : -1;
}
