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

void daw_screen_range_clear(SCREEN *screen) {
  screen->rs.on = screen->rs.drag = 0;
}

/* whether track i is one the selection is on: every track for the
 * ruler's (those in folded groups too), else the ones dragged across
 * and shown */
static int in_scope(const SCREEN *screen, int i) {
  if (screen->rs.all) {
    return 1;
  }

  return i >= screen->rs.first && i <= screen->rs.last &&
         !daw_arr_hidden(screen->p, i);
}

/* whether a track's clips can be selected: a MIDI or an audio track */
static int plays(const DAW_TRACK *track) {
  return track->kind == DAW_TRACK_MIDI || track->kind == DAW_TRACK_AUDIO;
}

int daw_screen_range_has(const SCREEN *screen, int track, int64_t tick) {
  return screen->rs.on && tick >= screen->rs.a && tick < screen->rs.b &&
         (track < 0 || in_scope(screen, track));
}

/* the grid lines around the press and the pointer (one step at least) */
static void span(SCREEN *screen, int64_t tick) {
  const DAW_ARR_GRID grid = daw_arr_grid(screen->p, &screen->view);
  const int64_t lo = tick < screen->rs.tick0 ? tick : screen->rs.tick0;
  const int64_t hi = tick < screen->rs.tick0 ? screen->rs.tick0 : tick;

  if (daw_screen_snaps(screen, 0, screen->rs.mods)) {
    screen->rs.a = daw_arr_snap(screen->p, grid, lo, -1);
    screen->rs.b = daw_arr_snap(screen->p, grid, hi, 1);

    if (screen->rs.b <= screen->rs.a) {
      screen->rs.b = daw_arr_step(screen->p, grid, screen->rs.a, 1);
    }
  }

  else {
    screen->rs.a = lo;
    screen->rs.b = hi > lo ? hi : lo + 1;
  }
}

int daw_screen_range_press(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                           int row, int col) {
  if (mouse->action != CTUI_MOUSE_PRESS || mouse->button != 0 ||
      !(mouse->mods & CTUI_MOD_CTRL)) {
    return 0;
  }

  const int time_col = col - screen->tl_col;
  if (time_col < 0) {
    return 0; /* the headers' (ctrl+click arms) */
  }

  const int64_t tick = daw_screen_pointer_tick(screen, mouse, time_col);
  if (row == screen->ruler_row) {
    screen->rs.all = 1;
    screen->rs.k0 = -1;
  }

  else {
    const int at = daw_screen_arr_lane_at(screen, row);
    if (at < 0 || screen->lanes[at].take >= 0) {
      return 0;
    }

    screen->rs.all = 0;
    screen->rs.k0 = at;
    screen->rs.first = screen->rs.last = screen->lanes[at].track;
    daw_screen_tracks_one(screen);
    daw_screen_select_track(screen, screen->lanes[at].track);
    screen->lane_take = -1;
  }

  screen->pane = PANE_ARRANGE;
  screen->rs.drag = 1;
  screen->rs.moved = 0;
  screen->rs.mods = mouse->mods & ~CTUI_MOD_CTRL;
  screen->rs.tick0 = tick;
  screen->rs.col0 = time_col;
  span(screen, tick);
  screen->rs.on = 0; /* until it moves: the old one shown no more */

  return 1;
}

int daw_screen_range_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                          int row, int col) {
  if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0) {
    const int time_col = col - screen->tl_col;
    screen->rs.moved |= time_col != screen->rs.col0;
    span(screen,
         daw_screen_pointer_tick(screen, mouse, time_col < 0 ? 0 : time_col));

    if (!screen->rs.all) {
      /* the tracks between the lane pressed and the one under it */
      daw_screen_lanes_make(screen);
      int at = daw_screen_arr_lane_at(screen, row);

      if (at < 0) {
        at = row < screen->lane_row ? 0 : screen->n_lanes - 1;
      }

      if (at >= 0 && screen->rs.k0 < screen->n_lanes) {
        const int t0 = screen->lanes[screen->rs.k0].track;
        const int t1 = screen->lanes[at].track;

        screen->rs.first = t0 < t1 ? t0 : t1;
        screen->rs.last = t0 < t1 ? t1 : t0;
      }
    }

    screen->rs.on = screen->rs.moved;
    return 1;
  }

  if (mouse->action != CTUI_MOUSE_RELEASE && mouse->button >= 0) {
    return 0;
  }

  screen->rs.drag = 0;
  screen->rs.on = screen->rs.moved;

  if (screen->rs.on) {
    screen->cursor =
        screen->rs.a; /* the insert marker at its start (Ableton's) */
  }

  return 1;
}

/* --- drawing ------------------------------------------------------------- */

/* the selection's band: the accent dimmed under what's there */
static void band(const SCREEN *screen, CTUI_CELL *style) {
  if (!screen->look_on) {
    *style = screen->sel;
    return;
  }

  unsigned char bg[3];
  daw_screen_mix(bg, screen->look.color[CTUI_LOOK_GROOVE],
                 screen->look.color[CTUI_LOOK_ACCENT], 45);

  if (style->color_mode == CTUI_COLOR_MODE_BASIC ||
      style->color_mode == CTUI_COLOR_MODE_RGB_FG) {
    if (style->color_mode == CTUI_COLOR_MODE_BASIC) {
      const unsigned char *bytes = screen->look.color[CTUI_LOOK_TEXT];
      style->fg_r = bytes[0];
      style->fg_g = bytes[1];
      style->fg_b = bytes[2];
    }

    style->color_mode = CTUI_COLOR_MODE_RGB;
  }

  style->bg_r = bg[0];
  style->bg_g = bg[1];
  style->bg_b = bg[2];
}

/* the columns of [a, b) in view, clipped; 0 none */
static int cols(const SCREEN *screen, int *c0, int *c1) {
  *c0 = daw_arr_tick_col(&screen->view, screen->rs.a);
  *c1 = daw_arr_tick_col(&screen->view, screen->rs.b - 1);
  *c0 = *c0 < 0 ? 0 : *c0;
  *c1 = *c1 >= screen->tl_w ? screen->tl_w - 1 : *c1;

  return screen->rs.on && *c0 <= *c1;
}

void daw_screen_range_lanes(const SCREEN *screen, GCELL *grid, int rows) {
  int col0;
  int col1;

  if (!cols(screen, &col0, &col1)) {
    return;
  }

  const DAW_ARR_VIEW *view = &screen->view;
  for (int k = 0; k < screen->n_lanes; k++) {
    const DAW_ARR_LANE *lane = &screen->lanes[k];
    if (lane->take >= 0 || !in_scope(screen, lane->track)) {
      continue;
    }

    for (int r = 0; r < lane->h; r++) {
      const int y = lane->row - view->top + r;
      for (int x = col0; y >= 0 && y < rows && x <= col1; x++) {
        band(screen, &grid[y * screen->tl_w + x].st);
      }
    }
  }
}

int daw_screen_range_on(const SCREEN *screen, int track) {
  return screen->rs.on && in_scope(screen, track);
}

int daw_screen_range_tint(const SCREEN *screen, int track, DAW_LANE_TINT *out) {
  if (!screen->rs.on || !in_scope(screen, track)) {
    return 0;
  }

  const unsigned char *accent = screen->look.color[CTUI_LOOK_ACCENT];
  *out = (DAW_LANE_TINT){
      screen->rs.a, screen->rs.b, {accent[0], accent[1], accent[2], 70}};
  return 1;
}

int daw_screen_range_ruler(const SCREEN *screen, int col, CTUI_CELL *style) {
  int col0;
  int col1;

  if (!screen->rs.all || !cols(screen, &col0, &col1) || col < col0 ||
      col > col1) {
    return 0;
  }

  band(screen, style);
  return 1;
}

/* --- the edits ----------------------------------------------------------- */

static void board_free(SCREEN *screen) {
  for (int i = 0; i < screen->rb.n; i++) {
    daw_arr_range_free(screen->rb.row[i].clips, screen->rb.row[i].n);
    daw_time_env_free(screen->rb.row[i].envs, screen->rb.row[i].n_envs);
  }

  free(screen->rb.row);
  screen->rb.row = NULL;
  screen->rb.n = 0;
  daw_time_tempo_free(&screen->rb.tempo);
}

void daw_screen_range_board_free(SCREEN *screen) { board_free(screen); }

/* whether a frozen track is in the selection (its clips locked, d9e):
 * said, and nothing done */
static int any_frozen(SCREEN *screen) {
  for (int i = 0; i < (int)screen->p->n_tracks; i++) {
    const DAW_TRACK *track = screen->p->tracks[i];
    if (in_scope(screen, i) && plays(track) &&
        daw_screen_frozen(screen, track)) {
      return 1;
    }
  }

  return 0;
}

/* the same over every track: time moved under a frozen one would leave
 * its render behind */
static int song_frozen(SCREEN *screen) {
  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    if (daw_screen_frozen(screen, screen->p->tracks[i])) {
      return 1;
    }
  }

  return 0;
}

/* whether a track has automation to copy */
static int has_lanes(const DAW_TRACK *track) {
  for (size_t i = 0; i < track->n_envs; i++) {
    if (track->envs[i]->n_points) {
      return 1;
    }
  }

  return 0;
}

/* whether the selection takes something of track i: its clips, its
 * lanes */
static int copied(const SCREEN *screen, int i) {
  const DAW_TRACK *track = screen->p->tracks[i];
  return in_scope(screen, i) && (plays(track) || has_lanes(track));
}

static void rows_free(RANGE_ROW *row, int count) {
  for (int j = 0; j < count; j++) {
    daw_arr_range_free(row[j].clips, row[j].n);
    daw_time_env_free(row[j].envs, row[j].n_envs);
  }

  free(row);
}

/* the selection's stretches onto the clipboard -- the clips, the lanes,
 * the ruler's the tempo too (the clip's one goes) */
static int copy(SCREEN *screen) {
  int count = 0;
  for (int i = 0; i < (int)screen->p->n_tracks; i++) {
    count += copied(screen, i);
  }

  RANGE_ROW *row = count ? calloc((size_t)count, sizeof *row) : NULL;
  DAW_TIME_TEMPO tempo = {0};

  if (!count || !row ||
      (screen->rs.all &&
       !daw_time_tempo_copy(screen->p, screen->rs.a, screen->rs.b, &tempo))) {
    free(row);
    snprintf(screen->msg, sizeof screen->msg, "%s",
             count ? "Out of memory." : "No MIDI or audio track selected.");
    return 0;
  }

  int idx = 0;
  for (int i = 0; i < (int)screen->p->n_tracks; i++) {
    const DAW_TRACK *track = screen->p->tracks[i];
    if (!copied(screen, i)) {
      continue;
    }

    row[idx].track = screen->rs.all ? i : i - screen->rs.first;
    row[idx].kind = track->kind;

    if ((plays(track) &&
         !daw_arr_range_copy(screen->p, track, screen->rs.a, screen->rs.b,
                             &row[idx].clips, &row[idx].n)) ||
        !daw_time_env_copy(track, screen->rs.a, screen->rs.b, &row[idx].envs,
                           &row[idx].n_envs)) {
      rows_free(row, idx + 1);
      daw_time_tempo_free(&tempo);
      snprintf(screen->msg, sizeof screen->msg, "Out of memory.");

      return 0;
    }

    idx++;
  }

  board_free(screen);
  daw_clip_free(screen->board);
  screen->board = NULL;
  screen->rb.row = row;
  screen->rb.n = count;
  screen->rb.all = screen->rs.all;
  screen->rb.length = screen->rs.b - screen->rs.a;
  screen->rb.tempo = tempo;

  return 1;
}

/* the selection cleared on its tracks -- the clips, the lanes a line
 * across it: the gap left */
static void clear(SCREEN *screen, const char *label) {
  daw_screen_edit(screen, label);
  for (int i = 0; i < (int)screen->p->n_tracks; i++) {
    DAW_TRACK *track = screen->p->tracks[i];
    if (in_scope(screen, i) &&
        ((plays(track) && !daw_arr_clear(screen->h, screen->p, track,
                                         screen->rs.a, screen->rs.b, NULL)) ||
         !daw_time_env_clear(screen->h, track, screen->rs.a, screen->rs.b))) {
      daw_edit_cancel(screen->h);
      snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
      return;
    }
  }

  daw_screen_done(screen);
  daw_screen_clips_changed(screen);
}

/* the track row `idx` of the clipboard goes onto at the cursor: the same
 * one (the ruler's), else so many from the selected one; -1 none (past
 * the last, or of another kind) */
static int row_track(const SCREEN *screen, int idx) {
  const RANGE_ROW *row = &screen->rb.row[idx];
  const int i = screen->rb.all ? row->track : screen->track + row->track;
  return i >= 0 && i < (int)screen->p->n_tracks &&
                 screen->p->tracks[i]->kind == row->kind
             ? i
             : -1;
}

/* the clipboard at at, inside a command: its rows (*first .. *last the
 * tracks they went onto, *skipped those left out), the ruler's tempo; 0
 * out of memory */
static int paste_rows(SCREEN *screen, int64_t at, int *first, int *last,
                      int *skipped) {
  *first = (int)screen->p->n_tracks;
  *last = -1;
  *skipped = 0;

  for (int k = 0; k < screen->rb.n; k++) {
    const RANGE_ROW *row = &screen->rb.row[k];
    const int i = row_track(screen, k);

    if (i < 0) {
      *skipped += row->n > 0 || row->n_envs > 0;
      continue;
    }

    DAW_TRACK *track = screen->p->tracks[i];
    if ((plays(track) &&
         !daw_arr_range_paste(screen->h, screen->p, track, row->clips, row->n,
                              screen->rb.length, at)) ||
        !daw_time_env_paste(screen->h, screen->p, track, row->envs, row->n_envs,
                            screen->rb.length, at)) {
      return 0;
    }

    *first = i < *first ? i : *first;
    *last = i > *last ? i : *last;
  }

  return !screen->rb.all || !screen->rb.tempo.n ||
         daw_time_tempo_paste(screen->h, screen->p, &screen->rb.tempo,
                              screen->rb.length, at);
}

/* whether a track the clipboard's clips would go onto is frozen (said) */
static int paste_frozen(SCREEN *screen) {
  for (int k = 0; k < screen->rb.n; k++) {
    const int i = row_track(screen, k);
    if (i >= 0 && plays(screen->p->tracks[i]) &&
        daw_screen_frozen(screen, screen->p->tracks[i])) {
      return 1;
    }
  }

  return 0;
}

/* where a paste goes: the cursor's grid line */
static int64_t paste_at(const SCREEN *screen) {
  return daw_arr_snap(screen->p, daw_arr_grid(screen->p, &screen->view),
                      screen->cursor, -1);
}

/* the pasted stretch selected, the cursor past it (pasting again lays
 * them end to end); a word on what was left out */
static void pasted(SCREEN *screen, int64_t at, int first, int last,
                   int skipped) {
  screen->rs.on = 1;
  screen->rs.all = screen->rb.all;
  screen->rs.first = first;
  screen->rs.last = last;
  screen->rs.a = at;
  screen->rs.b = at + screen->rb.length;
  screen->cursor = screen->rs.b;
  screen->reveal = 1;
  daw_screen_clips_changed(screen);

  if (skipped) {
    snprintf(screen->msg, sizeof screen->msg,
             "%d track%s left out: no track of %s kind there.", skipped,
             skipped > 1 ? "s" : "", skipped > 1 ? "their" : "its");
  }
}

/* ctrl+V with a range copied: at the cursor's grid line, onto the same
 * tracks (the ruler's: every one), else from the selected track down;
 * a track of the other kind left alone */
static void paste(SCREEN *screen) {
  const int64_t at = paste_at(screen);
  if (paste_frozen(screen)) {
    return;
  }

  daw_screen_edit(screen, "Paste");
  int first;
  int last;
  int skipped;

  if (!paste_rows(screen, at, &first, &last, &skipped)) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  if (last < 0 && !(screen->rb.all && screen->rb.tempo.n)) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg,
             "No track here takes it (MIDI onto MIDI, audio onto audio).");
    return;
  }

  daw_screen_done(screen);
  pasted(screen, at, first, last, skipped);
}

/* --- time: every track ---------------------------------------------------- */

/* tick after [a, b) is taken out (delta < 0: one in it to a) or `delta` put
 * in at a (b == a) */
static int64_t moved(int64_t tick, int64_t a, int64_t b, int64_t delta) {
  if (delta < 0 && tick >= a && tick < b) {
    return a;
  }

  return tick >= b ? tick + delta : tick;
}

/* the cursor where the time moved it; the loop brace (moved in the
 * command) played */
static void time_moved(SCREEN *screen, int64_t a, int64_t b, int64_t delta) {
  daw_engine_loop(screen->e, screen->p->looping, screen->p->loop[0],
                  screen->p->loop[1]);
  screen->cursor = moved(screen->cursor, a, b, delta);
}

/* the selection's time taken out of the song (Ableton's Delete Time) */
static void delete_time(SCREEN *screen, const char *label) {
  const int64_t a = screen->rs.a;
  const int64_t b = screen->rs.b;

  daw_screen_edit(screen, label);
  if (!daw_time_delete(screen->h, screen->p, a, b)) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  daw_screen_done(screen);
  daw_screen_range_clear(screen);
  time_moved(screen, a, b, a - b);
  screen->cursor = a;
  daw_screen_clips_changed(screen);
}

/* the selection's length of silence at its start (Insert Silence): it
 * stays selected, empty */
static void insert_time(SCREEN *screen) {
  const int64_t a = screen->rs.a;
  const int64_t len = screen->rs.b - screen->rs.a;

  daw_screen_edit(screen, "Insert Silence");
  if (!daw_time_insert(screen->h, screen->p, a, len)) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  daw_arr_fit(screen->h, screen->p);
  daw_screen_done(screen);
  time_moved(screen, a, a, len);
  screen->cursor = a;
  daw_screen_clips_changed(screen);
}

/* the clipboard at at with as much time put in first (Paste Time); what
 * was there moves on after it */
static void paste_time(SCREEN *screen, int64_t at, const char *label) {
  if (paste_frozen(screen)) {
    return;
  }

  daw_screen_edit(screen, label);
  int first;
  int last;
  int skipped;

  if (!daw_time_insert(screen->h, screen->p, at, screen->rb.length) ||
      !paste_rows(screen, at, &first, &last, &skipped)) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  daw_arr_fit(screen->h, screen->p);
  daw_screen_done(screen);
  time_moved(screen, at, at, screen->rb.length);

  if (last < 0) {
    first = last = screen->track; /* the time's in, nothing on it */
  }

  pasted(screen, at, first, last, skipped);
}

void daw_screen_range_time(SCREEN *screen, int act) {
  if (act == DAW_SCREEN_ARR_TIME_PASTE) {
    if (screen->rb.n && !song_frozen(screen)) {
      paste_time(screen, paste_at(screen), "Paste Time");
    }

    return;
  }

  if (!screen->rs.on || song_frozen(screen)) {
    return;
  }

  switch (act) {
  case DAW_SCREEN_ARR_TIME_DELETE:
    delete_time(screen, "Delete Time");
    return;
  case DAW_SCREEN_ARR_TIME_INSERT:
    insert_time(screen);
    return;
  case DAW_SCREEN_ARR_TIME_CUT:
    if (copy(screen)) {
      delete_time(screen, "Cut Time");
    }

    return;
  case DAW_SCREEN_ARR_TIME_DUPLICATE:
    if (copy(screen)) {
      paste_time(screen, screen->rs.b, "Duplicate Time");
    }

    return;
  default:
    return;
  }
}

/* a clip the selection's size on the track selected: a MIDI track's
 * empty, an audio track's a file from the browser, cut to it */
static void new_clip(SCREEN *screen) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track || !plays(track) || !in_scope(screen, screen->track)) {
    snprintf(screen->msg, sizeof screen->msg,
             "Select a MIDI or an audio track.");
    return;
  }

  if (daw_screen_frozen(screen, track)) {
    return;
  }

  if (track->kind == DAW_TRACK_AUDIO) {
    screen->fill.on = 1;
    screen->fill.track = track->id;
    screen->fill.a = screen->rs.a;
    screen->fill.b = screen->rs.b;
    screen->br_on = screen->br_focus = 1;
    snprintf(screen->msg, sizeof screen->msg,
             "Enter on an audio file puts it in the selection, cut to it.");

    return;
  }

  daw_screen_edit(screen, "Insert MIDI clip");
  DAW_CLIP *clip = daw_arr_new_clip(screen->h, screen->p, track, screen->rs.a,
                                    screen->rs.b - screen->rs.a);

  if (!clip) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  daw_screen_done(screen);
  screen->cursor = screen->rs.a;
  daw_screen_clips_changed(screen);
}

int daw_screen_range_fill(SCREEN *screen, DAW_TRACK *track, int64_t *at) {
  if (!screen->fill.on || track->id != screen->fill.track) {
    screen->fill.on = 0;
    return 0;
  }

  *at = screen->fill.a;
  return 1;
}

void daw_screen_range_filled(SCREEN *screen, DAW_TRACK *track, DAW_CLIP *clip) {
  if (screen->fill.on && track->id == screen->fill.track &&
      daw_clip_end(clip) > screen->fill.b) {
    daw_arr_trim_end(screen->h, screen->p, track, clip, screen->fill.b);
  }

  screen->fill.on = 0;
}

void daw_screen_range_act(SCREEN *screen, int act) {
  if (act >= DAW_SCREEN_ARR_TIME_DELETE) {
    daw_screen_range_time(screen, act);
    return;
  }

  if (act == DAW_SCREEN_ARR_RANGE_PASTE) {
    if (screen->rb.n) {
      paste(screen);
    }

    return;
  }

  if (!screen->rs.on) {
    return;
  }

  switch (act) {
  case DAW_SCREEN_ARR_RANGE_LOOP:
    daw_screen_loop_set(screen, 1, screen->rs.a, screen->rs.b);
    return;
  case DAW_SCREEN_ARR_RANGE_COPY:
    copy(screen);
    return;
  case DAW_SCREEN_ARR_RANGE_CUT:
    if (!any_frozen(screen) && copy(screen)) {
      clear(screen, "Cut");
    }

    return;
  case DAW_SCREEN_ARR_RANGE_DELETE:
    if (!any_frozen(screen)) {
      clear(screen, "Delete");
    }

    return;
  case DAW_SCREEN_ARR_RANGE_CLIP:
    new_clip(screen);
    return;
  default:
    return;
  }
}

/* --- the menus ----------------------------------------------------------- */

static int item(CTUI_POPMENU_ITEM *items, int count, const char *label,
                const char *keys, int act, unsigned flags) {
  items[count++] = (CTUI_POPMENU_ITEM){.label = label,
                                       .keys = keys,
                                       .act = DAW_SCREEN_ACT_ARR,
                                       .arg = act,
                                       .flags = flags};
  return count;
}

/* the time's items (every track's): a selection's, a paste's */
static int time_items(SCREEN *screen, CTUI_POPMENU_ITEM *items, int count,
                      int sel) {
  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  if (sel) {
    count = item(items, count, "Cut ti&me", "Ctrl+Alt+X",
                 DAW_SCREEN_ARR_TIME_CUT, 0);
    count = item(items, count, "Dupl&icate time", "Ctrl+Alt+D",
                 DAW_SCREEN_ARR_TIME_DUPLICATE, 0);
    count = item(items, count, "Delete &time", "Ctrl+Shift+Del",
                 DAW_SCREEN_ARR_TIME_DELETE, 0);
    count = item(items, count, "Insert &silence", "Ctrl+I",
                 DAW_SCREEN_ARR_TIME_INSERT, 0);
  }

  return item(items, count, "Paste time", "Ctrl+Alt+V",
              DAW_SCREEN_ARR_TIME_PASTE, screen->rb.n ? 0 : CTUI_POPMENU_OFF);
}

int daw_screen_range_ruler_items(SCREEN *screen, CTUI_POPMENU_ITEM *items,
                                 int64_t tick) {
  int count = 0;
  if (daw_screen_range_has(screen, -1, tick)) {
    screen->rs.all = 1; /* the ruler's: over every track */
    count = item(items, count, "Loop the selectio&n", "Ctrl+L",
                 DAW_SCREEN_ARR_RANGE_LOOP, 0);
    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    count = item(items, count, "C&ut", "Ctrl+X", DAW_SCREEN_ARR_RANGE_CUT, 0);
    count = item(items, count, "&Copy", "Ctrl+C", DAW_SCREEN_ARR_RANGE_COPY, 0);
    count =
        item(items, count, "D&elete", "Del", DAW_SCREEN_ARR_RANGE_DELETE, 0);

    if (screen->rb.n && screen->rb.all) {
      count =
          item(items, count, "&Paste", "Ctrl+V", DAW_SCREEN_ARR_RANGE_PASTE, 0);
    }

    count = time_items(screen, items, count, 1);
  }

  else if (screen->rb.n && screen->rb.all) {
    count =
        item(items, count, "&Paste", "Ctrl+V", DAW_SCREEN_ARR_RANGE_PASTE, 0);
    count = item(items, count, "Paste time", "Ctrl+Alt+V",
                 DAW_SCREEN_ARR_TIME_PASTE, 0);
  }

  if (count) {
    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  }

  return count;
}

void daw_screen_range_lane_menu(SCREEN *screen, int row, int col) {
  CTUI_POPMENU_ITEM *items = screen->menu_items;
  const DAW_TRACK *track = daw_screen_track(screen);
  int count = 0;

  if (screen->auto_mode) {
    /* the lanes' stretch: their shapes */
    for (int k = 0; k < DAW_UI_SHAPES; k++) {
      count = item(items, count, daw_ui_shape_name((DAW_UI_SHAPE)k), NULL,
                   DAW_SCREEN_ARR_SHAPE + k, 0);
    }

    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  }

  count = item(items, count, "C&ut", "Ctrl+X", DAW_SCREEN_ARR_RANGE_CUT, 0);
  count = item(items, count, "&Copy", "Ctrl+C", DAW_SCREEN_ARR_RANGE_COPY, 0);
  count = item(items, count, "D&elete", "Del", DAW_SCREEN_ARR_RANGE_DELETE, 0);
  count = item(items, count, "&Paste", "Ctrl+V", DAW_SCREEN_ARR_RANGE_PASTE,
               screen->rb.n ? 0 : CTUI_POPMENU_OFF);
  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};

  if (track && track->kind == DAW_TRACK_AUDIO) {
    count = item(items, count, "Create an audio clip &here...", NULL,
                 DAW_SCREEN_ARR_RANGE_CLIP, 0);
  }

  else {
    count = item(items, count, "Create a MIDI clip &here", "Ctrl+Shift+M",
                 DAW_SCREEN_ARR_RANGE_CLIP,
                 track && track->kind == DAW_TRACK_MIDI ? 0 : CTUI_POPMENU_OFF);
  }

  count = item(items, count, "Loop the selectio&n", "Ctrl+L",
               DAW_SCREEN_ARR_RANGE_LOOP, 0);
  count = time_items(screen, items, count, 1);
  daw_screen_menu_show(screen, count, row, col);
}

/* --- the keys ------------------------------------------------------------ */

int daw_screen_range_key(SCREEN *screen,
                         const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  const int shift = (keypress->mods & CTUI_MOD_SHIFT) != 0;
  if (keypress->type == CTUI_KEY_CHAR && keypress->ch == 0x16 && screen->rb.n) {
    /* ctrl+V: the range copied last; ctrl+shift+V with its time */
    daw_screen_range_act(screen, shift ? DAW_SCREEN_ARR_TIME_PASTE
                                       : DAW_SCREEN_ARR_RANGE_PASTE);
    return 1;
  }

  if (!screen->rs.on) {
    return 0;
  }

  const int ctrl = (keypress->mods & CTUI_MOD_CTRL) != 0;
  if (keypress->type == CTUI_KEY_ESC) {
    daw_screen_range_clear(screen);
    return 1;
  }

  if (keypress->type == CTUI_KEY_DELETE && (!ctrl || shift)) {
    daw_screen_range_act(screen, ctrl ? DAW_SCREEN_ARR_TIME_DELETE
                                      : DAW_SCREEN_ARR_RANGE_DELETE);
    return 1;
  }

  if (keypress->type != CTUI_KEY_CHAR) {
    return 0;
  }

  switch (keypress->ch) {
  case 0x7f:
  case 0x08:
    if (ctrl && !shift) {
      return 0; /* ctrl+Backspace: the tracks' */
    }

    daw_screen_range_act(screen, ctrl ? DAW_SCREEN_ARR_TIME_DELETE
                                      : DAW_SCREEN_ARR_RANGE_DELETE);
    return 1;
  case 0x03: /* ctrl+C */
    daw_screen_range_act(screen, DAW_SCREEN_ARR_RANGE_COPY);
    return 1;
  case 0x18: /* ctrl+X; ctrl+shift+X the time with it */
    daw_screen_range_act(screen, shift ? DAW_SCREEN_ARR_TIME_CUT
                                       : DAW_SCREEN_ARR_RANGE_CUT);
    return 1;
  case 0x04: /* ctrl+shift+D: the time duplicated (ctrl+D: the clip's) */
    if (shift) {
      daw_screen_range_act(screen, DAW_SCREEN_ARR_TIME_DUPLICATE);
      return 1;
    }

    return 0;
  case 0x09: /* ctrl+I (ctrl+shift+I: the inputs) */
    if (!shift) {
      daw_screen_range_act(screen, DAW_SCREEN_ARR_TIME_INSERT);
      return 1;
    }

    return 0;
  case 0x0c: /* ctrl+L: looped, or off when it is */
    if (screen->p->looping && screen->p->loop[0] == screen->rs.a &&
        screen->p->loop[1] == screen->rs.b) {
      daw_screen_loop_set(screen, 0, screen->p->loop[0], screen->p->loop[1]);
    }

    else {
      daw_screen_range_act(screen, DAW_SCREEN_ARR_RANGE_LOOP);
    }

    return 1;
  case 0x0d: /* ctrl+shift+M */
    if (shift) {
      daw_screen_range_act(screen, DAW_SCREEN_ARR_RANGE_CLIP);
      return 1;
    }

    return 0;
  default:
    return 0;
  }
}
