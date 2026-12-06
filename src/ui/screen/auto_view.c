#define _POSIX_C_SOURCE 200809L

/* Automation in the Arrangement (d5c, Ableton's automation mode): A
 * shows each track's envelope over its clips -- a line of braille dots,
 * its points marked -- the header naming it with its value; the keys and
 * the mouse add, move, bend and take out points -- a segment's tension by
 * its handle (FL's pseudo-point, between its points: dragged, double
 * clicked back to none, right clicked for its shape); a hand move of an
 * automated knob overrides its lane until R puts it back. */

#include "screen_internal.h"

/* the playhead while it plays, else the cursor: where a value is read */
static int64_t now_tick(const SCREEN *s) {
  return s->st.playing ? daw_tempo_map_tick(&s->p->tempo, s->st.frame)
                       : s->cursor;
}

/* st's glyph inked in the accent (dim: the disabled role), its
 * background kept */
static CTUI_CELL inked(const SCREEN *s, CTUI_CELL st, int dim) {
  if (s->look_on) {
    const unsigned char *a =
        s->look.color[dim ? CTUI_LOOK_DISABLED : CTUI_LOOK_ACCENT];
    st.fg_r = a[0];
    st.fg_g = a[1];
    st.fg_b = a[2];
    if (st.color_mode == CTUI_COLOR_MODE_BASIC ||
        st.color_mode == CTUI_COLOR_MODE_256) {
      st.color_mode = CTUI_COLOR_MODE_RGB_FG;
    }
    st.attr = dim ? 0 : CTUI_ATTR_BOLD;
  } else {
    st.fg = dim ? CTUI_COLOR_DEFAULT : CTUI_COLOR_MAGENTA;
    st.attr = dim ? CTUI_ATTR_DIM : CTUI_ATTR_BOLD;
  }
  return st;
}

void daw_screen_auto_toggle(SCREEN *s) {
  s->auto_mode = !s->auto_mode;
  for (size_t i = 0; s->auto_mode && i < s->p->n_tracks; i++) {
    daw_ui_env_shown(s->p->tracks[i]);
  }
  snprintf(s->msg, sizeof s->msg,
           s->auto_mode ? "Automation: Enter a point, alt+↑ ↓ its value, "
                          "E the next lane, alt+E or a click on its name "
                          "all of them, A done (? help)."
                        : "Automation hidden.");
}

/* segment at's handle in a lane of h rows drawn in cells: its column (of
 * the timeline) and dot row; 0 none (no segment, or one under 3 columns) */
static int handle_cell(const SCREEN *s, const DAW_ENVELOPE *e, size_t at, int h,
                       int *x, int *dot) {
  const DAW_ARR_VIEW *v = &s->view;
  double along, value;
  if (!daw_ui_env_handle(e, at, &along, &value)) {
    return 0;
  }
  const int64_t a = e->points[at].tick, b = e->points[at + 1].tick;
  if (daw_arr_tick_col(v, b) - daw_arr_tick_col(v, a) < 3) {
    return 0;
  }
  *x = daw_arr_tick_col(v, a + (int64_t)llround((double)(b - a) * along));
  *dot = daw_ui_env_dot(value, h);
  return 1;
}

void daw_screen_auto_lane(SCREEN *s, GCELL *grid, int r0,
                          const DAW_ARR_LANE *L) {
  if (!s->auto_mode || L->take >= 0 || L->slim || daw_screen_lanes_on(s)) {
    return;
  }
  DAW_TRACK *t = s->p->tracks[L->track];
  DAW_ENVELOPE *e = daw_ui_env_shown(t);
  if (!e) {
    return;
  }
  const DAW_ARR_VIEW *v = &s->view;
  const int w = s->tl_w, h = L->h, rows = s->lane_rows;
  static unsigned char bits[1 << 16];
  if (w <= 0 || w * h > (int)sizeof bits) {
    return;
  }
  memset(bits, 0, (size_t)w * (size_t)h);
  /* two dots across a cell: the value at each half column's middle,
   * joined down to the last one so a steep line stays whole */
  int prev = -1;
  for (int x = 0; x < 2 * w; x++) {
    const int64_t tick =
        daw_arr_col_tick(v, x / 2) + v->zoom * (2 * (x & 1) + 1) / 4;
    const int y = daw_ui_env_dot(daw_ui_env_value(s->p, t, e, tick), h);
    const int lo = prev < 0 ? y : (prev < y ? prev + 1 : y);
    const int hi = prev < 0 ? y : (prev > y ? prev - 1 : y);
    for (int d = lo; d <= hi; d++) {
      daw_screen_dot(bits, w, x, d);
    }
    prev = y;
  }
  const int dim = !e->n_points || e->off;
  /* the clips' insides cleared (their colour and titles kept): the line
   * alone over them, as Ableton dims them */
  for (int r = h >= 2 ? 1 : 0; r < h; r++) {
    const int gr = r0 + r;
    for (int x = 0; gr >= 0 && gr < rows && x < w; x++) {
      GCELL *g = &grid[gr * w + x];
      if (strcmp(g->g, "┊") && strcmp(g->g, " ")) {
        snprintf(g->g, sizeof g->g, " ");
      }
    }
  }
  for (int r = 0; r < h; r++) {
    const int gr = r0 + r;
    if (gr < 0 || gr >= rows) {
      continue;
    }
    for (int x = 0; x < w; x++) {
      const unsigned b = bits[r * w + x];
      if (!b) {
        continue;
      }
      GCELL *g = &grid[gr * w + x];
      char u[4];
      daw_screen_braille(u, b);
      const CTUI_CELL st = inked(s, g->st, dim);
      daw_screen_glyph(g, u, &st);
    }
  }
  /* the segments' tension handles, then the points over them */
  for (size_t i = 0; i + 1 < e->n_points; i++) {
    int x, dot;
    if (!handle_cell(s, e, i, h, &x, &dot)) {
      continue;
    }
    const int gr = r0 + dot / 4;
    if (x < 0 || x >= w || gr < 0 || gr >= rows || gr >= r0 + h) {
      continue;
    }
    GCELL *g = &grid[gr * w + x];
    const CTUI_CELL st = inked(s, g->st, e->off);
    daw_screen_glyph(g, "○", &st);
  }
  /* its points, marked where they lie */
  for (size_t i = 0; i < e->n_points; i++) {
    const int x = daw_arr_tick_col(v, e->points[i].tick);
    const int gr = r0 + daw_ui_env_dot(e->points[i].value, h) / 4;
    if (x < 0 || x >= w || gr < 0 || gr >= rows || gr >= r0 + h) {
      continue;
    }
    GCELL *g = &grid[gr * w + x];
    const CTUI_CELL st = inked(s, g->st, e->off);
    daw_screen_glyph(g, "◆", &st);
  }
}

void daw_screen_auto_header(SCREEN *s, CTUI_COMPOSITOR *c, int row, int x0,
                            int w, int i, const CTUI_CELL *st) {
  DAW_TRACK *t = s->p->tracks[i];
  DAW_ENVELOPE *e = daw_ui_env_shown(t);
  if (!e || w <= 0) {
    return;
  }
  char label[160], val[48], line[224];
  daw_ui_env_label(s->p, t, e, label, sizeof label);
  daw_ui_env_text(s->p, t, e, daw_ui_env_value(s->p, t, e, now_tick(s)), val,
                  sizeof val);
  /* the device's name left out where it doesn't fit */
  const char *name = label;
  const char *colon = strstr(label, ": ");
  if (colon && ctui_utf8_width(label) + ctui_utf8_width(val) + 1 > w) {
    name = colon + 2;
  }
  snprintf(line, sizeof line, "%s %s", name, val);
  daw_screen_fill(s, c, row, x0, w, " ", st);
  /* more lanes with points: which this is of them, at the right (E
   * cycles them) */
  int at = 0;
  const int moving = daw_ui_env_moving(t, e, &at);
  char of[24] = "";
  if (moving > 1 || (moving == 1 && !at)) {
    snprintf(of, sizeof of, at ? " %d/%d" : " +%d", at ? at : moving, moving);
  }
  const int of_w = ctui_utf8_width(of);
  daw_screen_put_cut(s, c, row, x0, line, w - of_w,
                     e->off ? &s->warn : (e->n_points ? &s->accent : st));
  if (of_w && of_w < w) {
    daw_screen_put(s, c, row, x0 + w - of_w, of, st == &s->sel ? st : &s->dim);
  }
}

/* --- edits --------------------------------------------------------------- */

/* t's lane shown, NULL (and said why) when it's a frozen track's
 * device's (d9e: in its file, locked; its mixer's lanes are live) */
static DAW_ENVELOPE *editable(SCREEN *s, DAW_TRACK *t) {
  DAW_ENVELOPE *e = daw_ui_env_shown(t);
  if (e && e->kind != DAW_AUTO_MIXER && daw_screen_frozen(s, t)) {
    return NULL;
  }
  return e;
}

/* the selected track's lane, NULL when its own lane isn't the one
 * selected (a take lane) */
static DAW_ENVELOPE *lane_env(SCREEN *s, DAW_TRACK **out) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t || s->lane_take >= 0) {
    return NULL;
  }
  if (out) {
    *out = t;
  }
  return editable(s, t);
}

/* an edit done: one command, the song again (the lanes are the plan's) */
static void edited(SCREEN *s) {
  daw_screen_done(s);
  daw_screen_reinstall(s);
}

/* the point in the cursor's column, -1 none */
static int at_cursor(SCREEN *s, const DAW_ENVELOPE *e) {
  const DAW_ARR_VIEW *v = &s->view;
  return daw_ui_env_point_at(
      e, daw_arr_col_tick(v, daw_arr_tick_col(v, s->cursor)), v->zoom);
}

static void step_value(SCREEN *s, int dir, int fine) {
  DAW_TRACK *t;
  DAW_ENVELOPE *e = lane_env(s, &t);
  if (!e) {
    return;
  }
  daw_edit_begin(s->h, "Change automation",
                 ((uint64_t)(uintptr_t)e << 1) ^ (s->gesture << 1) ^ 1);
  int at = at_cursor(s, e);
  if (at < 0) {
    at = daw_ui_env_add(s->h, e, s->cursor,
                        (float)daw_ui_env_value(s->p, t, e, s->cursor));
  }
  if (at >= 0) {
    const float v = e->points[at].value + dir * (fine ? 0.001f : 0.01f);
    daw_ui_env_move(s->h, e, (size_t)at, e->points[at].tick, v);
  }
  edited(s);
}

static void step_curve(SCREEN *s, int dir) {
  DAW_ENVELOPE *e = lane_env(s, NULL);
  if (!e || e->n_points < 2) {
    return;
  }
  /* the segment the cursor is in: from the last point at or before it */
  size_t at = 0;
  for (size_t i = 0; i < e->n_points; i++) {
    if (e->points[i].tick <= s->cursor) {
      at = i;
    }
  }
  if (at + 1 >= e->n_points) {
    snprintf(s->msg, sizeof s->msg, "No segment after the cursor's point.");
    return;
  }
  /* up: the handle up (a flat curve's: later) */
  const int hd = daw_ui_env_handle_dir(e, at);
  daw_screen_edit(s, "Bend automation");
  daw_ui_env_curve(s->h, e, at,
                   e->points[at].curve + 0.1f * (float)(dir * (hd ? hd : -1)));
  edited(s);
  daw_screen_auto_tension_say(s, e, at);
}

void daw_screen_auto_tension_say(SCREEN *s, const DAW_ENVELOPE *e, size_t at) {
  if (at + 1 >= e->n_points) {
    return;
  }
  const DAW_AUTO_POINT *pt = &e->points[at];
  const int n = daw_env_count(pt->curve);
  switch (pt->shape) {
  case DAW_AUTO_HOLD:
    snprintf(s->msg, sizeof s->msg, "Hold (no tension).");
    break;
  case DAW_AUTO_STAIRS:
  case DAW_AUTO_SMOOTH_STAIRS:
    snprintf(s->msg, sizeof s->msg, "%s: %d steps.",
             daw_env_shape_label(pt->shape),
             pt->shape == DAW_AUTO_STAIRS ? n + 1 : n);
    break;
  case DAW_AUTO_PULSE:
  case DAW_AUTO_WAVE:
    snprintf(s->msg, sizeof s->msg, "%s: %d %s.",
             daw_env_shape_label(pt->shape),
             pt->shape == DAW_AUTO_PULSE ? n : 2 * n - 1,
             pt->shape == DAW_AUTO_PULSE ? "cycles" : "half cycles");
    break;
  default: {
    /* + its handle over the straight line, - under it */
    const int dir = daw_ui_env_handle_dir(e, at);
    snprintf(s->msg, sizeof s->msg,
             "%s: tension %+.0f%% (double click the handle: none).",
             daw_env_shape_label(pt->shape),
             100.0 * pt->curve * (dir ? dir : -1));
    break;
  }
  }
}

/* the segment at the cursor's next shape (shift+J) */
static void next_shape(SCREEN *s) {
  DAW_ENVELOPE *e = lane_env(s, NULL);
  const int at = e ? daw_ui_env_segment(e, s->cursor) : -1;
  if (at < 0) {
    snprintf(s->msg, sizeof s->msg, "No segment at the cursor.");
    return;
  }
  daw_screen_edit(s, "Curve type");
  daw_ui_env_set_shape(s->h, e, (size_t)at,
                       (uint8_t)((e->points[at].shape + 1) % DAW_AUTO_SHAPES));
  edited(s);
  daw_screen_auto_tension_say(s, e, (size_t)at);
}

/* the curve menu's labels (DAW_AUTO_SHAPE's order) */
static const char *const SHAPE_ITEM[DAW_AUTO_SHAPES] = {
    "&Single curve", "&Exponential",   "&Double curve", "&Hold",
    "S&tairs",       "Smooth st&airs", "&Pulse",        "&Wave"};

void daw_screen_auto_curve_act(SCREEN *s, int k) {
  DAW_ENVELOPE *e = lane_env(s, NULL);
  if (k == DAW_SCREEN_CURVE_DELETE) {
    const int pt = s->menu_point;
    if (e && pt >= 0 && (size_t)pt < e->n_points &&
        e->points[pt].tick == s->menu_tick) {
      daw_screen_edit(s, "Delete automation");
      daw_ui_env_remove(s->h, e, (size_t)pt);
      edited(s);
    }
    return;
  }
  const int at = e ? daw_ui_env_segment(e, s->menu_tick) : -1;
  if (at < 0) {
    return;
  }
  if (k == DAW_SCREEN_CURVE_RESET) {
    daw_screen_edit(s, "Reset tension");
    daw_ui_env_curve(s->h, e, (size_t)at, 0.0f);
  } else if (k >= 0 && k < DAW_AUTO_SHAPES) {
    daw_screen_edit(s, "Curve type");
    daw_ui_env_set_shape(s->h, e, (size_t)at, (uint8_t)k);
  } else {
    return;
  }
  edited(s);
  daw_screen_auto_tension_say(s, e, (size_t)at);
}

/* segment at's menu (a right click on its handle or its line; -1 none:
 * a lane's last point), point pt's Delete on top (-1: not on one) */
static void curve_menu(SCREEN *s, const DAW_ENVELOPE *e, int at, int pt,
                       int row, int col) {
  CTUI_POPMENU_ITEM *it = s->menu_items;
  int n = 0;
  s->menu_point = pt;
  if (pt >= 0) {
    it[n++] = (CTUI_POPMENU_ITEM){.label = "De&lete point",
                                  .keys = "Del",
                                  .act = DAW_SCREEN_ACT_ARR,
                                  .arg = DAW_SCREEN_ARR_CURVE +
                                         DAW_SCREEN_CURVE_DELETE};
    s->menu_tick = e->points[pt].tick;
    s->menu_view = 0;
    if (at < 0) {
      daw_screen_menu_show(s, n, row, col);
      return;
    }
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  }
  for (int k = 0; k < DAW_AUTO_SHAPES; k++) {
    it[n++] = (CTUI_POPMENU_ITEM){
        .label = SHAPE_ITEM[k],
        .keys = k == 0 ? "Shift+J" : NULL,
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_CURVE + k,
        .flags = CTUI_POPMENU_RADIO |
                 (e->points[at].shape == k ? CTUI_POPMENU_CHECKED : 0)};
  }
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "&Reset tension",
      .keys = "Dbl-click",
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_CURVE + DAW_SCREEN_CURVE_RESET,
      .flags = e->points[at].curve != 0.0f ? 0 : CTUI_POPMENU_OFF};
  if (pt < 0) {
    s->menu_tick =
        e->points[at].tick + (e->points[at + 1].tick - e->points[at].tick) / 2;
  } /* on a point: its tick, the segment it starts */
  s->menu_view = 0;
  daw_screen_menu_show(s, n, row, col);
}

static void move_point(SCREEN *s, int dir) {
  DAW_ENVELOPE *e = lane_env(s, NULL);
  const int at = e ? at_cursor(s, e) : -1;
  if (at < 0) {
    snprintf(s->msg, sizeof s->msg, "No point at the cursor.");
    return;
  }
  const DAW_ARR_GRID g = daw_arr_grid(s->p, &s->view);
  const int64_t to = daw_arr_snap(
      s->p, g, e->points[at].tick + (dir > 0 ? g.ticks : -1), dir > 0 ? 1 : -1);
  daw_screen_edit(s, "Move automation");
  daw_ui_env_move(s->h, e, (size_t)at, to, e->points[at].value);
  s->cursor = e->points[at].tick;
  edited(s);
}

/* --- the selection on the lanes ------------------------------------------- */

typedef int (*RANGE_EDIT)(SCREEN *s, DAW_TRACK *t, DAW_ENVELOPE *e, void *arg);

/* edit on the shown lane of every track of the selection, one command;
 * the frozen ones' devices left out; how many */
static int on_range(SCREEN *s, const char *label, uint64_t merge,
                    RANGE_EDIT edit, void *arg) {
  int done = 0;
  if (merge) {
    daw_edit_begin(s->h, label, merge);
  } else {
    daw_screen_edit(s, label);
  }
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    DAW_TRACK *t = s->p->tracks[i];
    /* over every track (the ruler's) only the selected one's: a lane's
     * edit isn't the song's */
    if (!daw_screen_range_on(s, (int)i) || (s->rs.all && (int)i != s->track)) {
      continue;
    }
    DAW_ENVELOPE *e = editable(s, t);
    if (e && edit(s, t, e, arg)) {
      done++;
    }
  }
  edited(s);
  return done;
}

static int edit_cut(SCREEN *s, DAW_TRACK *t, DAW_ENVELOPE *e, void *arg) {
  (void)arg;
  return daw_ui_env_cut(s->h, s->p, t, e, s->rs.a, s->rs.b);
}

static int edit_shape(SCREEN *s, DAW_TRACK *t, DAW_ENVELOPE *e, void *arg) {
  return daw_ui_env_shape(s->h, s->p, t, e, s->rs.a, s->rs.b,
                          *(DAW_UI_SHAPE *)arg);
}

static int edit_trim(SCREEN *s, DAW_TRACK *t, DAW_ENVELOPE *e, void *arg) {
  return daw_ui_env_trim(s->h, s->p, t, e, s->rs.a, s->rs.b, *(float *)arg);
}

void daw_screen_auto_shape(SCREEN *s, int k) {
  DAW_UI_SHAPE kind = (DAW_UI_SHAPE)k;
  if (s->rs.on) {
    on_range(s, "Automation shape", 0, edit_shape, &kind);
  }
}

static void range_copy(SCREEN *s, int cut) {
  DAW_TRACK *t;
  DAW_ENVELOPE *e = lane_env(s, &t);
  if (!e) {
    return;
  }
  if (!daw_ui_env_copy(s->p, t, e, s->rs.a, s->rs.b, &s->env_board)) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  snprintf(s->msg, sizeof s->msg, "Automation copied: ctrl+V pastes it.");
  if (cut) {
    on_range(s, "Cut automation", 0, edit_cut, NULL);
  }
}

/* the board at the cursor (a selection's start until it moves), the
 * pasted stretch selected, the cursor past it: pasting again lays them
 * end to end */
static void board_paste(SCREEN *s) {
  DAW_TRACK *t;
  DAW_ENVELOPE *e = lane_env(s, &t);
  if (e) {
    daw_screen_edit(s, "Paste automation");
    const int64_t at = s->cursor;
    if (!daw_ui_env_paste(s->h, s->p, t, e, &s->env_board, at)) {
      snprintf(s->msg, sizeof s->msg, "Out of memory.");
    }
    s->rs.on = 1;
    s->rs.all = 0;
    s->rs.first = s->rs.last = s->track;
    s->rs.a = at;
    s->rs.b = at + s->env_board.length;
    s->cursor = s->rs.b;
    edited(s);
  }
}

/* the keys over a selection: 1 taken */
static int range_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k, int alt,
                     int shift, int ctrl) {
  if (s->rs.on && alt && !ctrl &&
      (k->type == CTUI_KEY_UP || k->type == CTUI_KEY_DOWN)) {
    float d =
        (k->type == CTUI_KEY_UP ? 1.0f : -1.0f) * (shift ? 0.001f : 0.01f);
    on_range(s, "Trim automation", ((uint64_t)s->gesture << 2) ^ 0x7472696dULL,
             edit_trim, &d);
    return 1;
  }
  if (s->rs.on && k->type == CTUI_KEY_DELETE && !ctrl) {
    on_range(s, "Delete automation", 0, edit_cut, NULL);
    return 1;
  }
  if (k->type == CTUI_KEY_CHAR && s->rs.on &&
      (k->ch == 0x03 || k->ch == 0x18)) {
    range_copy(s, k->ch == 0x18);
    return 1;
  }
  if (k->type == CTUI_KEY_CHAR && k->ch == 0x16 && s->env_board.n) {
    board_paste(s);
    return 1;
  }
  return 0;
}

int daw_screen_auto_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  const int shift = (k->mods & CTUI_MOD_SHIFT) != 0;
  const int alt = (k->mods & CTUI_MOD_ALT) != 0;
  const int ctrl = (k->mods & CTUI_MOD_CTRL) != 0;
  DAW_TRACK *t = NULL;
  DAW_ENVELOPE *e = lane_env(s, &t);
  if (range_key(s, k, alt, shift, ctrl)) {
    return 1;
  }
  switch (k->type) {
  case CTUI_KEY_ENTER:
    if (!e || ctrl) {
      return 0;
    }
    daw_screen_edit(s, "Automation point");
    if (daw_ui_env_toggle(s->h, e, s->cursor,
                          (float)daw_ui_env_value(s->p, t, e, s->cursor)) < 0) {
      snprintf(s->msg, sizeof s->msg, "Out of memory.");
    }
    edited(s);
    return 1;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    if (!alt) {
      return 0;
    }
    if (ctrl) {
      step_curve(s, k->type == CTUI_KEY_UP ? 1 : -1);
    } else {
      step_value(s, k->type == CTUI_KEY_UP ? 1 : -1, shift);
    }
    return 1;
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
    if (!shift || alt || ctrl) {
      return 0;
    }
    move_point(s, k->type == CTUI_KEY_LEFT ? -1 : 1);
    return 1;
  case CTUI_KEY_DELETE: {
    if (ctrl || !e) {
      return 0;
    }
    const int at = at_cursor(s, e);
    if (at < 0) {
      snprintf(s->msg, sizeof s->msg, "No point at the cursor.");
      return 1;
    }
    daw_screen_edit(s, "Delete automation");
    daw_ui_env_remove(s->h, e, (size_t)at);
    edited(s);
    return 1;
  }
  case CTUI_KEY_CHAR:
    break;
  default:
    return 0;
  }
  if (k->ch == 'e' && alt && !ctrl && t) {
    daw_screen_auto_lanes_open(s);
    return 1;
  }
  if (k->ch == 'E' && t) {
    daw_ui_env_cycle(s->p, t, 1);
    return 1;
  }
  if (k->ch == 'J' && e) {
    next_shape(s);
    return 1;
  }
  if (k->ch == 'H' && e && !alt) {
    daw_screen_edit(s, "Thin automation");
    const size_t gone = daw_ui_env_thin(s->h, e);
    edited(s);
    snprintf(s->msg, sizeof s->msg, "%zu point%s thinned out.", gone,
             gone == 1 ? "" : "s");
    return 1;
  }
  return 0;
}

/* --- the mouse ----------------------------------------------------------- */

/* the lane at screen row r: its index, the row's place in it */
static int lane_of_row(const SCREEN *s, int r, int *in) {
  const int rr = r - s->lane_row + s->view.top;
  for (int k = 0; k < s->n_lanes; k++) {
    if (!s->lanes[k].slim && rr >= s->lanes[k].row &&
        rr < s->lanes[k].row + s->lanes[k].h) {
      *in = rr - s->lanes[k].row;
      return k;
    }
  }
  return -1;
}

/* the dot row (0 the lane's top) the pointer is on */
static int pointer_dot(const CTUI_MOUSE_EVENT_DATA *m, int lane_top) {
  int cw = 0, ch = 0; /* none when the terminal gives no pixel size */
  ctui_cell_px(&cw, &ch);
  if (m->py >= 0 && ch > 0) {
    return (m->py - lane_top * ch) * 4 / ch;
  }
  return (m->row - DAW_SCREEN_BAR_H - lane_top) * 4 + 2;
}

/* the tick (before any snap) and the value under the pointer in a lane of
 * h rows from lane_top: its pixel in the lanes' image, else its cell's and
 * dot's */
static void pointer_at(const SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                       int lane_top, int h, int64_t *tick, double *value) {
  const DAW_ARR_VIEW *v = &s->view;
  int x, y, cw = 0, ch = 0;
  if (daw_screen_lanes_pointer(s, m, lane_top, &x, &y) &&
      ctui_drawn_cell_px(&cw, &ch) == 0) {
    const int64_t t = daw_lane_px_tick(v, cw, x);
    *tick = t < 0 ? 0 : t;
    *value = daw_lane_y_value(y, h * ch);
    return;
  }
  *tick = daw_arr_col_tick(v, m->col - s->tl_col) + v->zoom / 2;
  *value = daw_ui_env_dot_value(pointer_dot(m, lane_top), h);
}

/* the point the pointer grabs: within a few pixels of its diamond, else
 * in its column or the next ones'; -1 none */
#define GRAB_PX 7
static int grabbed(const SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                   const DAW_ENVELOPE *e, int lane_top, int h, int x) {
  const DAW_ARR_VIEW *v = &s->view;
  int px, py, cw = 0, ch = 0;
  if (daw_screen_lanes_pointer(s, m, lane_top, &px, &py) &&
      ctui_drawn_cell_px(&cw, &ch) == 0) {
    return daw_lane_point_at(e, v, cw, h * ch, px, py, GRAB_PX);
  }
  int at = daw_ui_env_point_at(e, daw_arr_col_tick(v, x), v->zoom);
  for (int d = -1; at < 0 && d <= 1; d += 2) {
    at = daw_ui_env_point_at(e, daw_arr_col_tick(v, x + d), v->zoom);
  }
  return at;
}

/* the tension handle the pointer grabs: its segment's first point, -1
 * none -- within a few pixels of its ring, else in its cell, a few dots
 * from it */
static int handle_grabbed(const SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                          const DAW_ENVELOPE *e, int lane_top, int h, int x) {
  int px, py, cw = 0, ch = 0;
  if (daw_screen_lanes_pointer(s, m, lane_top, &px, &py) &&
      ctui_drawn_cell_px(&cw, &ch) == 0) {
    return daw_lane_handle_at(e, &s->view, cw, h * ch, px, py, GRAB_PX);
  }
  const int pd = pointer_dot(m, lane_top);
  for (size_t i = 0; i + 1 < e->n_points; i++) {
    int hx, hd;
    if (handle_cell(s, e, i, h, &hx, &hd) && hx == x && abs(hd - pd) <= 3) {
      return (int)i;
    }
  }
  return -1;
}

/* whether the pointer is on the line (a few pixels, or dots, from it) */
static int on_line(const SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                   const DAW_TRACK *t, const DAW_ENVELOPE *e, int lane_top,
                   int h, int64_t tick) {
  const double v = daw_ui_env_value(s->p, t, e, tick);
  int px, py, cw = 0, ch = 0;
  if (daw_screen_lanes_pointer(s, m, lane_top, &px, &py) &&
      ctui_drawn_cell_px(&cw, &ch) == 0) {
    return abs(daw_lane_value_y(v, h * ch) - py) <= GRAB_PX;
  }
  return abs(daw_ui_env_dot(v, h) - pointer_dot(m, lane_top)) <= 4;
}

/* a right click on a lane: on a point, its Delete and the curve menu of
 * the segment it starts; on a handle or the line, its segment's (1);
 * else the lane's, as off the mode (0) */
static int right_click(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int k,
                       int lane_top, int col) {
  const int i = s->lanes[k].track, h = s->lanes[k].h;
  DAW_TRACK *t = s->p->tracks[i];
  DAW_ENVELOPE *e = editable(s, t);
  if (!e || !e->n_points ||
      (m->mods & (CTUI_MOD_CTRL | CTUI_MOD_SHIFT | CTUI_MOD_ALT))) {
    return 0;
  }
  const int x = col - s->tl_col;
  int64_t tick;
  double value;
  pointer_at(s, m, lane_top, h, &tick, &value);
  const int pt = grabbed(s, m, e, lane_top, h, x);
  int at = -1;
  if (pt >= 0) {
    at = daw_ui_env_segment(e, e->points[pt].tick);
  } else {
    at = handle_grabbed(s, m, e, lane_top, h, x);
    if (at < 0 && !daw_screen_range_has(s, i, tick) &&
        on_line(s, m, t, e, lane_top, h, tick)) {
      at = daw_ui_env_segment(e, tick);
    }
  }
  if (at < 0 && pt < 0) {
    return 0;
  }
  daw_screen_range_clear(s);
  daw_screen_tracks_one(s);
  daw_screen_select_track(s, i);
  s->lane_take = -1;
  s->pane = PANE_ARRANGE;
  s->n_menu_text = 0;
  curve_menu(s, e, at, pt, m->row, m->col);
  return 1;
}

static long long last_click;

int daw_screen_auto_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                          int col) {
  int in = 0;
  const int k = lane_of_row(s, r, &in);
  if (!s->auto_mode || m->action != CTUI_MOUSE_PRESS || k < 0 ||
      s->lanes[k].take >= 0 || col < s->tl_col) {
    return 0;
  }
  if (m->button == 2) {
    return right_click(s, m, k, r - in, col);
  }
  /* ctrl: a time selection, as off the lanes */
  if (m->button != 0 || (m->mods & CTUI_MOD_CTRL)) {
    return 0;
  }
  const int i = s->lanes[k].track;
  DAW_TRACK *t = s->p->tracks[i];
  DAW_ENVELOPE *e = editable(s, t);
  if (!e) {
    return t->frozen != NULL; /* locked: the click taken */
  }
  const DAW_ARR_VIEW *v = &s->view;
  const int x = col - s->tl_col, h = s->lanes[k].h;
  const int64_t at_tick = daw_arr_col_tick(v, x);
  if ((m->mods & CTUI_MOD_SHIFT) && m->py >= 0 && s->rs.on &&
      daw_screen_range_on(s, i) && at_tick + v->zoom > s->rs.a &&
      at_tick < s->rs.b) {
    /* inside the selection: its stretch moved up and down */
    s->ad.on = s->ad.trim = 1;
    s->ad.track = i;
    s->ad.y0 = m->py;
    s->gesture++;
    ctui_pointer_shape("ns-resize");
    return 1;
  }
  daw_screen_range_clear(s); /* a plain click drops it, as off the mode */
  daw_screen_tracks_one(s);
  daw_screen_select_track(s, i);
  s->lane_take = -1;
  s->pane = PANE_ARRANGE;
  const int lane_top = r - in;
  const int64_t tick0 = daw_arr_col_tick(v, x);
  const int alt = (m->mods & CTUI_MOD_ALT) != 0;
  int64_t free_tick;
  double value;
  pointer_at(s, m, lane_top, h, &free_tick, &value);
  int at = grabbed(s, m, e, lane_top, h, x);
  /* a point first; then a segment's handle */
  const int hs = at < 0 ? handle_grabbed(s, m, e, lane_top, h, x) : -1;
  const long long now = daw_screen_now_ms();
  const int twice = now - last_click < DOUBLE_MS;
  last_click = now;
  if (at >= 0 && twice) {
    daw_screen_edit(s, "Delete automation");
    daw_ui_env_remove(s->h, e, (size_t)at);
    edited(s);
    last_click = 0;
    return 1;
  }
  if (hs >= 0 && twice) {
    daw_screen_edit(s, "Reset tension");
    daw_ui_env_curve(s->h, e, (size_t)hs, 0.0f);
    edited(s);
    daw_screen_auto_tension_say(s, e, (size_t)hs);
    last_click = 0;
    return 1;
  }
  s->cursor = tick0;
  daw_screen_edit(s, (alt && at < 0) || hs >= 0 ? "Bend automation"
                                                : "Move automation");
  if (hs >= 0) {
    at = hs; /* its tension dragged */
    s->ad.curve = 1;
  } else if (alt && at < 0) {
    /* a segment bent: the last point before the pointer's */
    size_t seg = 0;
    for (size_t j = 0; j < e->n_points; j++) {
      if (e->points[j].tick <= free_tick) {
        seg = j;
      }
    }
    if (seg + 1 >= e->n_points) {
      daw_edit_cancel(s->h);
      return 1;
    }
    at = (int)seg;
    s->ad.curve = 1;
  } else {
    s->ad.curve = 0;
    if (at < 0) {
      const DAW_ARR_GRID g = daw_arr_grid(s->p, v);
      const int64_t tick = daw_screen_snaps(s, 0, m->mods)
                               ? daw_arr_snap(s->p, g, free_tick, 0)
                               : free_tick;
      at = daw_ui_env_add(s->h, e, tick, (float)value);
      if (at < 0) {
        daw_edit_cancel(s->h);
        return 1;
      }
    }
  }
  s->ad.on = 1;
  s->ad.track = i;
  s->ad.point = at;
  s->ad.px = m->py >= 0;
  s->ad.y0 = s->ad.px ? m->py : m->row;
  s->ad.c0 = e->points[at].curve;
  daw_screen_reinstall(s);
  ctui_pointer_shape(s->ad.curve ? "ns-resize" : "move");
  return 1;
}

/* the selection's stretch dragged: a lane's height its whole travel */
static int trim_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  int cw = 0, ch = 0;
  if (m->action == CTUI_MOUSE_MOTION && m->button == 0 && m->py >= 0 &&
      ctui_drawn_cell_px(&cw, &ch) == 0 && ch > 0 && s->rs.on) {
    const int k = daw_arr_lane_find(s->lanes, s->n_lanes, s->ad.track, -1);
    float d =
        (float)(s->ad.y0 - m->py) / (float)((k >= 0 ? s->lanes[k].h : 1) * ch);
    s->ad.y0 = m->py;
    if (d != 0.0f) {
      on_range(s, "Trim automation",
               ((uint64_t)s->gesture << 2) ^ 0x7472696dULL, edit_trim, &d);
    }
    return 1;
  }
  if (m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
    s->ad.on = s->ad.trim = 0;
    s->gesture++;
    ctui_pointer_shape("default");
  }
  return 1;
}

int daw_screen_auto_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r) {
  if (s->ad.trim) {
    return trim_drag(s, m);
  }
  if (s->ad.track >= (int)s->p->n_tracks) {
    s->ad.on = 0;
    return 1;
  }
  DAW_TRACK *t = s->p->tracks[s->ad.track];
  DAW_ENVELOPE *e = daw_ui_env_shown(t);
  if (m->action == CTUI_MOUSE_MOTION && m->button == 0 && e &&
      s->ad.point < (int)e->n_points) {
    const DAW_ARR_VIEW *v = &s->view;
    const int k = daw_arr_lane_find(s->lanes, s->n_lanes, s->ad.track, -1);
    if (k < 0) {
      return 1;
    }
    const int lane_top = s->lane_row + s->lanes[k].row - v->top;
    if (s->ad.curve) {
      int cw = 0, ch = 0;
      ctui_cell_px(&cw, &ch);
      const int up = s->ad.px && m->py >= 0
                         ? s->ad.y0 - m->py
                         : (s->ad.y0 - m->row) * (ch > 0 ? ch : 10);
      /* the handle after the pointer, whichever way the segment goes (a
       * flat one's: down bends it later) */
      const int dir = daw_ui_env_handle_dir(e, (size_t)s->ad.point);
      daw_ui_env_curve(s->h, e, (size_t)s->ad.point,
                       s->ad.c0 + (float)(up * (dir ? dir : -1)) /
                                      (float)DRAG_PX * 2.0f);
      daw_screen_auto_tension_say(s, e, (size_t)s->ad.point);
    } else {
      int64_t tick;
      double value;
      pointer_at(s, m, lane_top, s->lanes[k].h, &tick, &value);
      if (daw_screen_snaps(s, 0, m->mods)) {
        tick = daw_arr_snap(s->p, daw_arr_grid(s->p, v), tick, 0);
      }
      s->ad.point =
          daw_ui_env_move(s->h, e, (size_t)s->ad.point, tick, (float)value);
    }
    daw_screen_reinstall(s);
    (void)r;
    return 1;
  }
  if (m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
    s->ad.on = 0;
    daw_screen_done(s);
    ctui_pointer_shape("default");
  }
  return 1;
}

/* --- override ------------------------------------------------------------ */

/* how long a stretch waits for its next write before it ends */
#define REC_PAUSE_MS 400

void daw_screen_auto_arm(SCREEN *s) {
  s->auto_arm = !s->auto_arm;
  snprintf(s->msg, sizeof s->msg,
           s->auto_arm ? "Automation Arm: knobs moved while recording are "
                         "written into their lanes."
                       : "Automation Arm off.");
}

void daw_screen_auto_tick(SCREEN *s) {
  if (s->arec.e && (!(s->rec && s->st.playing) ||
                    daw_screen_now_ms() - s->arec_ms > REC_PAUSE_MS)) {
    daw_ui_env_rec_end(&s->arec);
    daw_screen_reinstall(s); /* the lane plays again */
  }
}

static void override(SCREEN *s, DAW_TRACK *t, DAW_AUTO_KIND kind,
                     uint32_t device, uint32_t param);

void daw_screen_auto_moved(SCREEN *s, DAW_TRACK *t, DAW_AUTO_KIND kind,
                           uint32_t device, uint32_t param, float v) {
  if (!t) {
    return;
  }
  if (!(s->auto_arm && s->rec && s->st.playing)) {
    override(s, t, kind, device, param);
    return;
  }
  DAW_ENVELOPE *e = daw_env_get(t, kind, device, param);
  const DAW_PARAM_INFO *pi = e ? daw_env_info(s->p, t, e, NULL) : NULL;
  if (!pi) {
    return;
  }
  const DAW_ENVELOPE *was = s->arec.e;
  const int64_t tick = daw_tempo_map_tick(&s->p->tempo, s->st.frame);
  if (!daw_ui_env_rec_write(s->h, &s->arec, e, tick,
                            (float)daw_param_to_norm(pi, v))) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
  }
  s->arec_ms = daw_screen_now_ms();
  if (s->arec.e != was) {
    daw_screen_reinstall(s); /* the lane off while the hand moves it */
  }
}

DAW_TRACK *daw_screen_device_track(const SCREEN *s, uint32_t id) {
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    DAW_TRACK *t = s->p->tracks[i];
    for (size_t k = 0; k < t->chain.n_devices; k++) {
      const DAW_DEVICE *d = t->chain.devices[k];
      if (d->id == id ||
          (d->type->role == DAW_ROLE_RACK && daw_rack_holds(d, id))) {
        return t;
      }
    }
  }
  return NULL;
}

void daw_screen_auto_learned(void *user, DAW_DEVICE *d, uint32_t index,
                             float v) {
  SCREEN *s = user;
  /* a command of its own: the controller's moves aren't undo steps, a
   * recorded stretch is (one per stretch) */
  const int writing = s->auto_arm && s->rec && s->st.playing;
  if (writing) {
    daw_edit_begin(s->h, "Record automation",
                   ((uint64_t)d->id << 32 | index) << 1 | 1);
  }
  daw_screen_auto_moved(s, daw_screen_device_track(s, d->id), DAW_AUTO_DEVICE,
                        d->id, index, v);
  if (writing) {
    daw_screen_done(s);
  }
}

static void override(SCREEN *s, DAW_TRACK *t, DAW_AUTO_KIND kind,
                     uint32_t device, uint32_t param) {
  DAW_ENVELOPE *e = t ? daw_env_find(t, kind, device, param) : NULL;
  if (!e || !e->n_points || e->off) {
    return;
  }
  e->off = 1; /* saved with the project, not an undo step (Ableton's) */
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg,
           "Automation overridden: R puts it back (the arrow in the bar).");
}

int daw_screen_auto_any_off(const SCREEN *s) {
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    const DAW_TRACK *t = s->p->tracks[i];
    for (size_t k = 0; k < t->n_envs; k++) {
      if (t->envs[k]->off && t->envs[k]->n_points) {
        return 1;
      }
    }
  }
  return 0;
}

void daw_screen_auto_reenable(SCREEN *s) {
  int any = 0;
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    const DAW_TRACK *t = s->p->tracks[i];
    for (size_t k = 0; k < t->n_envs; k++) {
      any |= t->envs[k]->off;
      t->envs[k]->off = 0;
    }
  }
  if (any) {
    daw_screen_reinstall(s);
  }
  snprintf(s->msg, sizeof s->msg,
           any ? "Automation back on." : "No automation overridden.");
}

float daw_screen_auto_value(const SCREEN *s, const DAW_TRACK *t,
                            DAW_AUTO_KIND kind, uint32_t device, uint32_t param,
                            float v) {
  const DAW_ENVELOPE *e = t ? daw_env_find(t, kind, device, param) : NULL;
  if (!e || !e->n_points || e->off) {
    return v;
  }
  const DAW_PARAM_INFO *pi = daw_env_info(s->p, t, e, NULL);
  const double n = daw_env_at(e, daw_tempo_map_tick(&s->p->tempo, s->st.frame));
  return pi && n >= 0.0 ? daw_param_from_norm(pi, n) : v;
}
