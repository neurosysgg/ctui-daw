#define _POSIX_C_SOURCE 200809L

/* A time selection in the Arrangement (Ableton's, FL's): ctrl+drag on
 * the lanes selects [a, b) on the tracks dragged across, on the ruler on
 * every track. Its menus (the ruler's: loop, copy, cut, delete over every
 * track; a lane's: the same over the tracks selected, and a clip the
 * selection's size there), its keys (ctrl+C / X / V, Del, ctrl+L, Esc)
 * and its clipboard -- each track's stretch kept (ui/arrange/arrange.h's
 * daw_arr_range_copy), its automation's (ui/timeedit.h's; the ruler's
 * the tempo's too), pasted back over as long a span: what was there and
 * the selection's silence replaced. Cut and delete leave the gap
 * (Ableton's; nothing after moves). The time's edits (Ableton's again:
 * delete, insert silence, cut, paste, duplicate) take every track
 * along, whatever is selected: what's after moves. */

#include "screen_internal.h"

/* --- the selection ------------------------------------------------------- */

void daw_screen_range_clear(SCREEN *s) { s->rs.on = s->rs.drag = 0; }

/* whether track i is one the selection is on: every track for the
 * ruler's (those in folded groups too), else the ones dragged across
 * and shown */
static int in_scope(const SCREEN *s, int i) {
  if (s->rs.all) {
    return 1;
  }
  return i >= s->rs.first && i <= s->rs.last && !daw_arr_hidden(s->p, i);
}

/* whether a track's clips can be selected: a MIDI or an audio track */
static int plays(const DAW_TRACK *t) {
  return t->kind == DAW_TRACK_MIDI || t->kind == DAW_TRACK_AUDIO;
}

int daw_screen_range_has(const SCREEN *s, int track, int64_t tick) {
  return s->rs.on && tick >= s->rs.a && tick < s->rs.b &&
         (track < 0 || in_scope(s, track));
}

/* the grid lines around the press and the pointer (one step at least) */
static void span(SCREEN *s, int64_t tick) {
  const DAW_ARR_GRID g = daw_arr_grid(s->p, &s->view);
  const int64_t lo = tick < s->rs.tick0 ? tick : s->rs.tick0;
  const int64_t hi = tick < s->rs.tick0 ? s->rs.tick0 : tick;
  if (daw_screen_snaps(s, 0, s->rs.mods)) {
    s->rs.a = daw_arr_snap(s->p, g, lo, -1);
    s->rs.b = daw_arr_snap(s->p, g, hi, 1);
    if (s->rs.b <= s->rs.a) {
      s->rs.b = daw_arr_step(s->p, g, s->rs.a, 1);
    }
  } else {
    s->rs.a = lo;
    s->rs.b = hi > lo ? hi : lo + 1;
  }
}

/* the tick under the pointer: its pixel over the lanes in pixels */
static int64_t range_tick(const SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                          int tc) {
  int x, y, cw = 0, ch = 0;
  if (daw_screen_lanes_pointer(s, m, 0, &x, &y) &&
      ctui_drawn_cell_px(&cw, &ch) == 0) {
    const int64_t t = daw_lane_px_tick(&s->view, cw, x);
    return t < 0 ? 0 : t;
  }
  return daw_arr_col_tick(&s->view, tc);
}

int daw_screen_range_press(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                           int col) {
  if (m->action != CTUI_MOUSE_PRESS || m->button != 0 ||
      !(m->mods & CTUI_MOD_CTRL)) {
    return 0;
  }
  const int tc = col - s->tl_col;
  if (tc < 0) {
    return 0; /* the headers' (ctrl+click arms) */
  }
  const int64_t tick = range_tick(s, m, tc);
  if (r == s->ruler_row) {
    s->rs.all = 1;
    s->rs.k0 = -1;
  } else {
    const int k = daw_screen_arr_lane_at(s, r);
    if (k < 0 || s->lanes[k].take >= 0) {
      return 0;
    }
    s->rs.all = 0;
    s->rs.k0 = k;
    s->rs.first = s->rs.last = s->lanes[k].track;
    s->anchor = -1;
    daw_screen_select_track(s, s->lanes[k].track);
    s->lane_take = -1;
  }
  s->pane = PANE_ARRANGE;
  s->rs.drag = 1;
  s->rs.moved = 0;
  s->rs.mods = m->mods & ~CTUI_MOD_CTRL;
  s->rs.tick0 = tick;
  s->rs.col0 = tc;
  span(s, tick);
  s->rs.on = 0; /* until it moves: the old one shown no more */
  return 1;
}

int daw_screen_range_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                          int col) {
  if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
    const int tc = col - s->tl_col;
    s->rs.moved |= tc != s->rs.col0;
    span(s, range_tick(s, m, tc < 0 ? 0 : tc));
    if (!s->rs.all) {
      /* the tracks between the lane pressed and the one under it */
      daw_screen_lanes_make(s);
      int k = daw_screen_arr_lane_at(s, r);
      if (k < 0) {
        k = r < s->lane_row ? 0 : s->n_lanes - 1;
      }
      if (k >= 0 && s->rs.k0 < s->n_lanes) {
        const int t0 = s->lanes[s->rs.k0].track, t1 = s->lanes[k].track;
        s->rs.first = t0 < t1 ? t0 : t1;
        s->rs.last = t0 < t1 ? t1 : t0;
      }
    }
    s->rs.on = s->rs.moved;
    return 1;
  }
  if (m->action != CTUI_MOUSE_RELEASE && m->button >= 0) {
    return 0;
  }
  s->rs.drag = 0;
  s->rs.on = s->rs.moved;
  if (s->rs.on) {
    s->cursor = s->rs.a; /* the insert marker at its start (Ableton's) */
  }
  return 1;
}

/* --- drawing ------------------------------------------------------------- */

/* the selection's band: the accent dimmed under what's there */
static void band(const SCREEN *s, CTUI_CELL *st) {
  if (!s->look_on) {
    *st = s->sel;
    return;
  }
  unsigned char bg[3];
  daw_screen_mix(bg, s->look.color[CTUI_LOOK_GROOVE],
                 s->look.color[CTUI_LOOK_ACCENT], 45);
  if (st->color_mode == CTUI_COLOR_MODE_BASIC ||
      st->color_mode == CTUI_COLOR_MODE_RGB_FG) {
    if (st->color_mode == CTUI_COLOR_MODE_BASIC) {
      const unsigned char *t = s->look.color[CTUI_LOOK_TEXT];
      st->fg_r = t[0];
      st->fg_g = t[1];
      st->fg_b = t[2];
    }
    st->color_mode = CTUI_COLOR_MODE_RGB;
  }
  st->bg_r = bg[0];
  st->bg_g = bg[1];
  st->bg_b = bg[2];
}

/* the columns of [a, b) in view, clipped; 0 none */
static int cols(const SCREEN *s, int *c0, int *c1) {
  *c0 = daw_arr_tick_col(&s->view, s->rs.a);
  *c1 = daw_arr_tick_col(&s->view, s->rs.b - 1);
  *c0 = *c0 < 0 ? 0 : *c0;
  *c1 = *c1 >= s->tl_w ? s->tl_w - 1 : *c1;
  return s->rs.on && *c0 <= *c1;
}

void daw_screen_range_lanes(const SCREEN *s, GCELL *grid, int rows) {
  int c0, c1;
  if (!cols(s, &c0, &c1)) {
    return;
  }
  const DAW_ARR_VIEW *v = &s->view;
  for (int k = 0; k < s->n_lanes; k++) {
    const DAW_ARR_LANE *L = &s->lanes[k];
    if (L->take >= 0 || !in_scope(s, L->track)) {
      continue;
    }
    for (int r = 0; r < L->h; r++) {
      const int y = L->row - v->top + r;
      for (int x = c0; y >= 0 && y < rows && x <= c1; x++) {
        band(s, &grid[y * s->tl_w + x].st);
      }
    }
  }
}

int daw_screen_range_on(const SCREEN *s, int track) {
  return s->rs.on && in_scope(s, track);
}

int daw_screen_range_tint(const SCREEN *s, int track, DAW_LANE_TINT *out) {
  if (!s->rs.on || !in_scope(s, track)) {
    return 0;
  }
  const unsigned char *a = s->look.color[CTUI_LOOK_ACCENT];
  *out = (DAW_LANE_TINT){s->rs.a, s->rs.b, {a[0], a[1], a[2], 70}};
  return 1;
}

int daw_screen_range_ruler(const SCREEN *s, int col, CTUI_CELL *st) {
  int c0, c1;
  if (!s->rs.all || !cols(s, &c0, &c1) || col < c0 || col > c1) {
    return 0;
  }
  band(s, st);
  return 1;
}

/* --- the edits ----------------------------------------------------------- */

static void board_free(SCREEN *s) {
  for (int i = 0; i < s->rb.n; i++) {
    daw_arr_range_free(s->rb.row[i].clips, s->rb.row[i].n);
    daw_time_env_free(s->rb.row[i].envs, s->rb.row[i].n_envs);
  }
  free(s->rb.row);
  s->rb.row = NULL;
  s->rb.n = 0;
  daw_time_tempo_free(&s->rb.tempo);
}

void daw_screen_range_board_free(SCREEN *s) { board_free(s); }

/* whether a frozen track is in the selection (its clips locked, d9e):
 * said, and nothing done */
static int any_frozen(SCREEN *s) {
  for (int i = 0; i < (int)s->p->n_tracks; i++) {
    const DAW_TRACK *t = s->p->tracks[i];
    if (in_scope(s, i) && plays(t) && daw_screen_frozen(s, t)) {
      return 1;
    }
  }
  return 0;
}

/* the same over every track: time moved under a frozen one would leave
 * its render behind */
static int song_frozen(SCREEN *s) {
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    if (daw_screen_frozen(s, s->p->tracks[i])) {
      return 1;
    }
  }
  return 0;
}

/* whether a track has automation to copy */
static int has_lanes(const DAW_TRACK *t) {
  for (size_t i = 0; i < t->n_envs; i++) {
    if (t->envs[i]->n_points) {
      return 1;
    }
  }
  return 0;
}

/* whether the selection takes something of track i: its clips, its
 * lanes */
static int copied(const SCREEN *s, int i) {
  const DAW_TRACK *t = s->p->tracks[i];
  return in_scope(s, i) && (plays(t) || has_lanes(t));
}

static void rows_free(RANGE_ROW *row, int n) {
  for (int j = 0; j < n; j++) {
    daw_arr_range_free(row[j].clips, row[j].n);
    daw_time_env_free(row[j].envs, row[j].n_envs);
  }
  free(row);
}

/* the selection's stretches onto the clipboard -- the clips, the lanes,
 * the ruler's the tempo too (the clip's one goes) */
static int copy(SCREEN *s) {
  int n = 0;
  for (int i = 0; i < (int)s->p->n_tracks; i++) {
    n += copied(s, i);
  }
  RANGE_ROW *row = n ? calloc((size_t)n, sizeof *row) : NULL;
  DAW_TIME_TEMPO tempo = {0};
  if (!n || !row ||
      (s->rs.all && !daw_time_tempo_copy(s->p, s->rs.a, s->rs.b, &tempo))) {
    free(row);
    snprintf(s->msg, sizeof s->msg, "%s",
             n ? "Out of memory." : "No MIDI or audio track selected.");
    return 0;
  }
  int k = 0;
  for (int i = 0; i < (int)s->p->n_tracks; i++) {
    const DAW_TRACK *t = s->p->tracks[i];
    if (!copied(s, i)) {
      continue;
    }
    row[k].track = s->rs.all ? i : i - s->rs.first;
    row[k].kind = t->kind;
    if ((plays(t) && !daw_arr_range_copy(s->p, t, s->rs.a, s->rs.b,
                                         &row[k].clips, &row[k].n)) ||
        !daw_time_env_copy(t, s->rs.a, s->rs.b, &row[k].envs, &row[k].n_envs)) {
      rows_free(row, k + 1);
      daw_time_tempo_free(&tempo);
      snprintf(s->msg, sizeof s->msg, "Out of memory.");
      return 0;
    }
    k++;
  }
  board_free(s);
  daw_clip_free(s->board);
  s->board = NULL;
  s->rb.row = row;
  s->rb.n = n;
  s->rb.all = s->rs.all;
  s->rb.length = s->rs.b - s->rs.a;
  s->rb.tempo = tempo;
  return 1;
}

/* the selection cleared on its tracks -- the clips, the lanes a line
 * across it: the gap left */
static void clear(SCREEN *s, const char *label) {
  daw_screen_edit(s, label);
  for (int i = 0; i < (int)s->p->n_tracks; i++) {
    DAW_TRACK *t = s->p->tracks[i];
    if (in_scope(s, i) &&
        ((plays(t) && !daw_arr_clear(s->h, s->p, t, s->rs.a, s->rs.b, NULL)) ||
         !daw_time_env_clear(s->h, t, s->rs.a, s->rs.b))) {
      daw_edit_cancel(s->h);
      snprintf(s->msg, sizeof s->msg, "Out of memory.");
      return;
    }
  }
  daw_screen_done(s);
  daw_screen_clips_changed(s);
}

/* the track row k of the clipboard goes onto at the cursor: the same
 * one (the ruler's), else so many from the selected one; -1 none (past
 * the last, or of another kind) */
static int row_track(const SCREEN *s, int k) {
  const RANGE_ROW *row = &s->rb.row[k];
  const int i = s->rb.all ? row->track : s->track + row->track;
  return i >= 0 && i < (int)s->p->n_tracks && s->p->tracks[i]->kind == row->kind
             ? i
             : -1;
}

/* the clipboard at at, inside a command: its rows (*first .. *last the
 * tracks they went onto, *skipped those left out), the ruler's tempo; 0
 * out of memory */
static int paste_rows(SCREEN *s, int64_t at, int *first, int *last,
                      int *skipped) {
  *first = (int)s->p->n_tracks;
  *last = -1;
  *skipped = 0;
  for (int k = 0; k < s->rb.n; k++) {
    const RANGE_ROW *row = &s->rb.row[k];
    const int i = row_track(s, k);
    if (i < 0) {
      *skipped += row->n > 0 || row->n_envs > 0;
      continue;
    }
    DAW_TRACK *t = s->p->tracks[i];
    if ((plays(t) && !daw_arr_range_paste(s->h, s->p, t, row->clips, row->n,
                                          s->rb.length, at)) ||
        !daw_time_env_paste(s->h, s->p, t, row->envs, row->n_envs, s->rb.length,
                            at)) {
      return 0;
    }
    *first = i < *first ? i : *first;
    *last = i > *last ? i : *last;
  }
  return !s->rb.all || !s->rb.tempo.n ||
         daw_time_tempo_paste(s->h, s->p, &s->rb.tempo, s->rb.length, at);
}

/* whether a track the clipboard's clips would go onto is frozen (said) */
static int paste_frozen(SCREEN *s) {
  for (int k = 0; k < s->rb.n; k++) {
    const int i = row_track(s, k);
    if (i >= 0 && plays(s->p->tracks[i]) &&
        daw_screen_frozen(s, s->p->tracks[i])) {
      return 1;
    }
  }
  return 0;
}

/* where a paste goes: the cursor's grid line */
static int64_t paste_at(const SCREEN *s) {
  return daw_arr_snap(s->p, daw_arr_grid(s->p, &s->view), s->cursor, -1);
}

/* the pasted stretch selected, the cursor past it (pasting again lays
 * them end to end); a word on what was left out */
static void pasted(SCREEN *s, int64_t at, int first, int last, int skipped) {
  s->rs.on = 1;
  s->rs.all = s->rb.all;
  s->rs.first = first;
  s->rs.last = last;
  s->rs.a = at;
  s->rs.b = at + s->rb.length;
  s->cursor = s->rs.b;
  s->reveal = 1;
  daw_screen_clips_changed(s);
  if (skipped) {
    snprintf(s->msg, sizeof s->msg,
             "%d track%s left out: no track of %s kind there.", skipped,
             skipped > 1 ? "s" : "", skipped > 1 ? "their" : "its");
  }
}

/* ctrl+V with a range copied: at the cursor's grid line, onto the same
 * tracks (the ruler's: every one), else from the selected track down;
 * a track of the other kind left alone */
static void paste(SCREEN *s) {
  const int64_t at = paste_at(s);
  if (paste_frozen(s)) {
    return;
  }
  daw_screen_edit(s, "Paste");
  int first, last, skipped;
  if (!paste_rows(s, at, &first, &last, &skipped)) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  if (last < 0 && !(s->rb.all && s->rb.tempo.n)) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg,
             "No track here takes it (MIDI onto MIDI, audio onto audio).");
    return;
  }
  daw_screen_done(s);
  pasted(s, at, first, last, skipped);
}

/* --- time: every track ---------------------------------------------------- */

/* tick after [a, b) is taken out (d < 0: one in it to a) or d put in at
 * a (b == a) */
static int64_t moved(int64_t tick, int64_t a, int64_t b, int64_t d) {
  if (d < 0 && tick >= a && tick < b) {
    return a;
  }
  return tick >= b ? tick + d : tick;
}

/* the cursor where the time moved it; the loop brace (moved in the
 * command) played */
static void time_moved(SCREEN *s, int64_t a, int64_t b, int64_t d) {
  daw_engine_loop(s->e, s->p->looping, s->p->loop[0], s->p->loop[1]);
  s->cursor = moved(s->cursor, a, b, d);
}

/* the selection's time taken out of the song (Ableton's Delete Time) */
static void delete_time(SCREEN *s, const char *label) {
  const int64_t a = s->rs.a, b = s->rs.b;
  daw_screen_edit(s, label);
  if (!daw_time_delete(s->h, s->p, a, b)) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  daw_screen_done(s);
  daw_screen_range_clear(s);
  time_moved(s, a, b, a - b);
  s->cursor = a;
  daw_screen_clips_changed(s);
}

/* the selection's length of silence at its start (Insert Silence): it
 * stays selected, empty */
static void insert_time(SCREEN *s) {
  const int64_t a = s->rs.a, len = s->rs.b - s->rs.a;
  daw_screen_edit(s, "Insert Silence");
  if (!daw_time_insert(s->h, s->p, a, len)) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  daw_arr_fit(s->h, s->p);
  daw_screen_done(s);
  time_moved(s, a, a, len);
  s->cursor = a;
  daw_screen_clips_changed(s);
}

/* the clipboard at at with as much time put in first (Paste Time); what
 * was there moves on after it */
static void paste_time(SCREEN *s, int64_t at, const char *label) {
  if (paste_frozen(s)) {
    return;
  }
  daw_screen_edit(s, label);
  int first, last, skipped;
  if (!daw_time_insert(s->h, s->p, at, s->rb.length) ||
      !paste_rows(s, at, &first, &last, &skipped)) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  daw_arr_fit(s->h, s->p);
  daw_screen_done(s);
  time_moved(s, at, at, s->rb.length);
  if (last < 0) {
    first = last = s->track; /* the time's in, nothing on it */
  }
  pasted(s, at, first, last, skipped);
}

void daw_screen_range_time(SCREEN *s, int act) {
  if (act == DAW_SCREEN_ARR_TIME_PASTE) {
    if (s->rb.n && !song_frozen(s)) {
      paste_time(s, paste_at(s), "Paste Time");
    }
    return;
  }
  if (!s->rs.on || song_frozen(s)) {
    return;
  }
  switch (act) {
  case DAW_SCREEN_ARR_TIME_DELETE:
    delete_time(s, "Delete Time");
    return;
  case DAW_SCREEN_ARR_TIME_INSERT:
    insert_time(s);
    return;
  case DAW_SCREEN_ARR_TIME_CUT:
    if (copy(s)) {
      delete_time(s, "Cut Time");
    }
    return;
  case DAW_SCREEN_ARR_TIME_DUPLICATE:
    if (copy(s)) {
      paste_time(s, s->rs.b, "Duplicate Time");
    }
    return;
  default:
    return;
  }
}

/* a clip the selection's size on the track selected: a MIDI track's
 * empty, an audio track's a file from the browser, cut to it */
static void new_clip(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t || !plays(t) || !in_scope(s, s->track)) {
    snprintf(s->msg, sizeof s->msg, "Select a MIDI or an audio track.");
    return;
  }
  if (daw_screen_frozen(s, t)) {
    return;
  }
  if (t->kind == DAW_TRACK_AUDIO) {
    s->fill.on = 1;
    s->fill.track = t->id;
    s->fill.a = s->rs.a;
    s->fill.b = s->rs.b;
    s->br_on = s->br_focus = 1;
    snprintf(s->msg, sizeof s->msg,
             "Enter on an audio file puts it in the selection, cut to it.");
    return;
  }
  daw_screen_edit(s, "Insert MIDI clip");
  DAW_CLIP *c = daw_arr_new_clip(s->h, s->p, t, s->rs.a, s->rs.b - s->rs.a);
  if (!c) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  daw_screen_done(s);
  s->cursor = s->rs.a;
  daw_screen_clips_changed(s);
}

int daw_screen_range_fill(SCREEN *s, DAW_TRACK *t, int64_t *at) {
  if (!s->fill.on || t->id != s->fill.track) {
    s->fill.on = 0;
    return 0;
  }
  *at = s->fill.a;
  return 1;
}

void daw_screen_range_filled(SCREEN *s, DAW_TRACK *t, DAW_CLIP *c) {
  if (s->fill.on && t->id == s->fill.track && daw_clip_end(c) > s->fill.b) {
    daw_arr_trim_end(s->h, s->p, t, c, s->fill.b);
  }
  s->fill.on = 0;
}

void daw_screen_range_act(SCREEN *s, int act) {
  if (act >= DAW_SCREEN_ARR_TIME_DELETE) {
    daw_screen_range_time(s, act);
    return;
  }
  if (act == DAW_SCREEN_ARR_RANGE_PASTE) {
    if (s->rb.n) {
      paste(s);
    }
    return;
  }
  if (!s->rs.on) {
    return;
  }
  switch (act) {
  case DAW_SCREEN_ARR_RANGE_LOOP:
    daw_screen_loop_set(s, 1, s->rs.a, s->rs.b);
    return;
  case DAW_SCREEN_ARR_RANGE_COPY:
    copy(s);
    return;
  case DAW_SCREEN_ARR_RANGE_CUT:
    if (!any_frozen(s) && copy(s)) {
      clear(s, "Cut");
    }
    return;
  case DAW_SCREEN_ARR_RANGE_DELETE:
    if (!any_frozen(s)) {
      clear(s, "Delete");
    }
    return;
  case DAW_SCREEN_ARR_RANGE_CLIP:
    new_clip(s);
    return;
  default:
    return;
  }
}

/* --- the menus ----------------------------------------------------------- */

static int item(CTUI_POPMENU_ITEM *it, int n, const char *label,
                const char *keys, int act, unsigned flags) {
  it[n++] = (CTUI_POPMENU_ITEM){.label = label,
                                .keys = keys,
                                .act = DAW_SCREEN_ACT_ARR,
                                .arg = act,
                                .flags = flags};
  return n;
}

/* the time's items (every track's): a selection's, a paste's */
static int time_items(SCREEN *s, CTUI_POPMENU_ITEM *it, int n, int sel) {
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  if (sel) {
    n = item(it, n, "Cut ti&me", "Ctrl+Shift+X", DAW_SCREEN_ARR_TIME_CUT, 0);
    n = item(it, n, "Dupl&icate time", "Ctrl+Shift+D",
             DAW_SCREEN_ARR_TIME_DUPLICATE, 0);
    n = item(it, n, "Delete &time", "Ctrl+Shift+Del",
             DAW_SCREEN_ARR_TIME_DELETE, 0);
    n = item(it, n, "Insert &silence", "Ctrl+I", DAW_SCREEN_ARR_TIME_INSERT, 0);
  }
  return item(it, n, "Paste time", "Ctrl+Shift+V", DAW_SCREEN_ARR_TIME_PASTE,
              s->rb.n ? 0 : CTUI_POPMENU_OFF);
}

int daw_screen_range_ruler_items(SCREEN *s, CTUI_POPMENU_ITEM *it,
                                 int64_t tick) {
  int n = 0;
  if (daw_screen_range_has(s, -1, tick)) {
    s->rs.all = 1; /* the ruler's: over every track */
    n = item(it, n, "Loop the selectio&n", "Ctrl+L", DAW_SCREEN_ARR_RANGE_LOOP,
             0);
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    n = item(it, n, "C&ut", "Ctrl+X", DAW_SCREEN_ARR_RANGE_CUT, 0);
    n = item(it, n, "&Copy", "Ctrl+C", DAW_SCREEN_ARR_RANGE_COPY, 0);
    n = item(it, n, "D&elete", "Del", DAW_SCREEN_ARR_RANGE_DELETE, 0);
    if (s->rb.n && s->rb.all) {
      n = item(it, n, "&Paste", "Ctrl+V", DAW_SCREEN_ARR_RANGE_PASTE, 0);
    }
    n = time_items(s, it, n, 1);
  } else if (s->rb.n && s->rb.all) {
    n = item(it, n, "&Paste", "Ctrl+V", DAW_SCREEN_ARR_RANGE_PASTE, 0);
    n = item(it, n, "Paste time", "Ctrl+Shift+V", DAW_SCREEN_ARR_TIME_PASTE, 0);
  }
  if (n) {
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  }
  return n;
}

void daw_screen_range_lane_menu(SCREEN *s, int row, int col) {
  CTUI_POPMENU_ITEM *it = s->menu_items;
  const DAW_TRACK *t = daw_screen_track(s);
  int n = 0;
  if (s->auto_mode) { /* the lanes' stretch: their shapes */
    for (int k = 0; k < DAW_UI_SHAPES; k++) {
      n = item(it, n, daw_ui_shape_name((DAW_UI_SHAPE)k), NULL,
               DAW_SCREEN_ARR_SHAPE + k, 0);
    }
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  }
  n = item(it, n, "C&ut", "Ctrl+X", DAW_SCREEN_ARR_RANGE_CUT, 0);
  n = item(it, n, "&Copy", "Ctrl+C", DAW_SCREEN_ARR_RANGE_COPY, 0);
  n = item(it, n, "D&elete", "Del", DAW_SCREEN_ARR_RANGE_DELETE, 0);
  n = item(it, n, "&Paste", "Ctrl+V", DAW_SCREEN_ARR_RANGE_PASTE,
           s->rb.n ? 0 : CTUI_POPMENU_OFF);
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  if (t && t->kind == DAW_TRACK_AUDIO) {
    n = item(it, n, "Create an audio clip &here...", NULL,
             DAW_SCREEN_ARR_RANGE_CLIP, 0);
  } else {
    n = item(it, n, "Create a MIDI clip &here", "Ctrl+Shift+M",
             DAW_SCREEN_ARR_RANGE_CLIP,
             t && t->kind == DAW_TRACK_MIDI ? 0 : CTUI_POPMENU_OFF);
  }
  n = item(it, n, "Loop the selectio&n", "Ctrl+L", DAW_SCREEN_ARR_RANGE_LOOP,
           0);
  n = time_items(s, it, n, 1);
  daw_screen_menu_show(s, n, row, col);
}

/* --- the keys ------------------------------------------------------------ */

int daw_screen_range_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  const int shift = (k->mods & CTUI_MOD_SHIFT) != 0;
  if (k->type == CTUI_KEY_CHAR && k->ch == 0x16 && s->rb.n) {
    /* ctrl+V: the range copied last; ctrl+shift+V with its time */
    daw_screen_range_act(s, shift ? DAW_SCREEN_ARR_TIME_PASTE
                                  : DAW_SCREEN_ARR_RANGE_PASTE);
    return 1;
  }
  if (!s->rs.on) {
    return 0;
  }
  const int ctrl = (k->mods & CTUI_MOD_CTRL) != 0;
  if (k->type == CTUI_KEY_ESC) {
    daw_screen_range_clear(s);
    return 1;
  }
  if (k->type == CTUI_KEY_DELETE && (!ctrl || shift)) {
    daw_screen_range_act(s, ctrl ? DAW_SCREEN_ARR_TIME_DELETE
                                 : DAW_SCREEN_ARR_RANGE_DELETE);
    return 1;
  }
  if (k->type != CTUI_KEY_CHAR) {
    return 0;
  }
  switch (k->ch) {
  case 0x7f:
  case 0x08:
    if (ctrl && !shift) {
      return 0; /* ctrl+Backspace: the tracks' */
    }
    daw_screen_range_act(s, ctrl ? DAW_SCREEN_ARR_TIME_DELETE
                                 : DAW_SCREEN_ARR_RANGE_DELETE);
    return 1;
  case 0x03: /* ctrl+C */
    daw_screen_range_act(s, DAW_SCREEN_ARR_RANGE_COPY);
    return 1;
  case 0x18: /* ctrl+X; ctrl+shift+X the time with it */
    daw_screen_range_act(s, shift ? DAW_SCREEN_ARR_TIME_CUT
                                  : DAW_SCREEN_ARR_RANGE_CUT);
    return 1;
  case 0x04: /* ctrl+shift+D: the time duplicated (ctrl+D: the clip's) */
    if (shift) {
      daw_screen_range_act(s, DAW_SCREEN_ARR_TIME_DUPLICATE);
      return 1;
    }
    return 0;
  case 0x09: /* ctrl+I (ctrl+shift+I: the inputs) */
    if (!shift) {
      daw_screen_range_act(s, DAW_SCREEN_ARR_TIME_INSERT);
      return 1;
    }
    return 0;
  case 0x0c: /* ctrl+L: looped, or off when it is */
    if (s->p->looping && s->p->loop[0] == s->rs.a && s->p->loop[1] == s->rs.b) {
      daw_screen_loop_set(s, 0, s->p->loop[0], s->p->loop[1]);
    } else {
      daw_screen_range_act(s, DAW_SCREEN_ARR_RANGE_LOOP);
    }
    return 1;
  case 0x0d: /* ctrl+shift+M */
    if (shift) {
      daw_screen_range_act(s, DAW_SCREEN_ARR_RANGE_CLIP);
      return 1;
    }
    return 0;
  default:
    return 0;
  }
}
