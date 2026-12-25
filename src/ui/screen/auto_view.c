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
static int64_t now_tick(const SCREEN *screen) {
  return screen->st.playing
             ? daw_tempo_map_tick(&screen->p->tempo, screen->st.frame)
             : screen->cursor;
}

/* `style`'s glyph inked in the accent (dim: the disabled role), its
 * background kept */
static CTUI_CELL inked(const SCREEN *screen, CTUI_CELL style, int dim) {
  if (screen->look_on) {
    const unsigned char *accent =
        screen->look.color[dim ? CTUI_LOOK_DISABLED : CTUI_LOOK_ACCENT];
    style.fg_r = accent[0];
    style.fg_g = accent[1];
    style.fg_b = accent[2];

    if (style.color_mode == CTUI_COLOR_MODE_BASIC ||
        style.color_mode == CTUI_COLOR_MODE_256) {
      style.color_mode = CTUI_COLOR_MODE_RGB_FG;
    }

    style.attr = dim ? 0 : CTUI_ATTR_BOLD;
  }

  else {
    style.fg = dim ? CTUI_COLOR_DEFAULT : CTUI_COLOR_MAGENTA;
    style.attr = dim ? CTUI_ATTR_DIM : CTUI_ATTR_BOLD;
  }

  return style;
}

void daw_screen_auto_toggle(SCREEN *screen) {
  screen->auto_mode = !screen->auto_mode;
  for (size_t i = 0; screen->auto_mode && i < screen->p->n_tracks; i++) {
    daw_ui_env_shown(screen->p->tracks[i]);
  }

  snprintf(screen->msg, sizeof screen->msg,
           screen->auto_mode ? "Automation: Enter a point, alt+↑ ↓ its value, "
                               "E the next lane, alt+E or a click on its name "
                               "all of them, A done (? help)."
                             : "Automation hidden.");
}

/* segment at's handle in a lane of h rows drawn in cells: its column (of
 * the timeline) and dot row; 0 none (no segment, or one under 3 columns) */
static int handle_cell(const SCREEN *screen, const DAW_ENVELOPE *env, size_t at,
                       int h, int *x, int *dot) {
  const DAW_ARR_VIEW *view = &screen->view;
  double along;
  double value;

  if (!daw_ui_env_handle(env, at, &along, &value)) {
    return 0;
  }

  const int64_t a = env->points[at].tick;
  const int64_t b = env->points[at + 1].tick;

  if (daw_arr_tick_col(view, b) - daw_arr_tick_col(view, a) < 3) {
    return 0;
  }

  *x = daw_arr_tick_col(view, a + (int64_t)llround((double)(b - a) * along));
  *dot = daw_ui_env_dot(value, h);
  return 1;
}

void daw_screen_auto_lane(SCREEN *screen, GCELL *grid, int row0,
                          const DAW_ARR_LANE *lane) {
  if (!screen->auto_mode || lane->take >= 0 || lane->slim ||
      daw_screen_lanes_on(screen)) {
    return;
  }

  DAW_TRACK *track = screen->p->tracks[lane->track];
  DAW_ENVELOPE *env = daw_ui_env_shown(track);

  if (!env) {
    return;
  }

  const DAW_ARR_VIEW *view = &screen->view;
  const int w = screen->tl_w;
  const int h = lane->h;
  const int rows = screen->lane_rows;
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
        daw_arr_col_tick(view, x / 2) + view->zoom * (2 * (x & 1) + 1) / 4;
    const int y =
        daw_ui_env_dot(daw_ui_env_value(screen->p, track, env, tick), h);
    const int lo = prev < 0 ? y : (prev < y ? prev + 1 : y);
    const int hi = prev < 0 ? y : (prev > y ? prev - 1 : y);

    for (int d = lo; d <= hi; d++) {
      daw_screen_dot(bits, w, x, d);
    }

    prev = y;
  }

  const int dim = !env->n_points || env->off;
  /* the clips' insides cleared (their colour and titles kept): the line
   * alone over them, as Ableton dims them */
  for (int r = h >= 2 ? 1 : 0; r < h; r++) {
    const int grid_row = row0 + r;
    for (int x = 0; grid_row >= 0 && grid_row < rows && x < w; x++) {
      GCELL *cell = &grid[grid_row * w + x];
      if (strcmp(cell->g, "┊") && strcmp(cell->g, " ")) {
        snprintf(cell->g, sizeof cell->g, " ");
      }
    }
  }

  for (int r = 0; r < h; r++) {
    const int grid_row = row0 + r;
    if (grid_row < 0 || grid_row >= rows) {
      continue;
    }

    for (int x = 0; x < w; x++) {
      const unsigned bit = bits[r * w + x];
      if (!bit) {
        continue;
      }

      GCELL *cell = &grid[grid_row * w + x];
      char glyph[4];
      daw_screen_braille(glyph, bit);
      const CTUI_CELL style = inked(screen, cell->st, dim);

      daw_screen_glyph(cell, glyph, &style);
    }
  }

  /* the segments' tension handles, then the points over them */
  for (size_t i = 0; i + 1 < env->n_points; i++) {
    int x;
    int dot;

    if (!handle_cell(screen, env, i, h, &x, &dot)) {
      continue;
    }

    const int grid_row = row0 + dot / 4;
    if (x < 0 || x >= w || grid_row < 0 || grid_row >= rows ||
        grid_row >= row0 + h) {
      continue;
    }

    GCELL *cell = &grid[grid_row * w + x];
    const CTUI_CELL style = inked(screen, cell->st, env->off);

    daw_screen_glyph(cell, "○", &style);
  }

  /* its points, marked where they lie */
  for (size_t i = 0; i < env->n_points; i++) {
    const int x = daw_arr_tick_col(view, env->points[i].tick);
    const int grid_row = row0 + daw_ui_env_dot(env->points[i].value, h) / 4;

    if (x < 0 || x >= w || grid_row < 0 || grid_row >= rows ||
        grid_row >= row0 + h) {
      continue;
    }

    GCELL *cell = &grid[grid_row * w + x];
    const CTUI_CELL style = inked(screen, cell->st, env->off);

    daw_screen_glyph(cell, "◆", &style);
  }
}

void daw_screen_auto_header(SCREEN *screen, CTUI_COMPOSITOR *comp, int row,
                            int x0, int w, int i, const CTUI_CELL *style) {
  DAW_TRACK *track = screen->p->tracks[i];
  DAW_ENVELOPE *env = daw_ui_env_shown(track);

  if (!env || w <= 0) {
    return;
  }

  char label[160];
  char val[48];
  char line[224];

  daw_ui_env_label(screen->p, track, env, label, sizeof label);
  daw_ui_env_text(screen->p, track, env,
                  daw_ui_env_value(screen->p, track, env, now_tick(screen)),
                  val, sizeof val);
  /* the device's name left out where it doesn't fit */
  const char *name = label;
  const char *colon = strstr(label, ": ");

  if (colon && ctui_utf8_width(label) + ctui_utf8_width(val) + 1 > w) {
    name = colon + 2;
  }

  snprintf(line, sizeof line, "%s %s", name, val);
  daw_screen_fill(screen, comp, row, x0, w, " ", style);
  /* more lanes with points: which this is of them, at the right (E
   * cycles them) */
  int at = 0;
  const int moving = daw_ui_env_moving(track, env, &at);
  char of[24] = "";

  if (moving > 1 || (moving == 1 && !at)) {
    snprintf(of, sizeof of, at ? " %d/%d" : " +%d", at ? at : moving, moving);
  }

  const int of_w = ctui_utf8_width(of);
  daw_screen_put_cut(screen, comp, row, x0, line, w - of_w,
                     env->off ? &screen->warn
                              : (env->n_points ? &screen->accent : style));

  if (of_w && of_w < w) {
    daw_screen_put(screen, comp, row, x0 + w - of_w, of,
                   style == &screen->sel ? style : &screen->dim);
  }
}

/* --- edits --------------------------------------------------------------- */

/* `track`'s lane shown, NULL (and said why) when it's a frozen track's
 * device's (d9e: in its file, locked; its mixer's lanes are live) */
static DAW_ENVELOPE *editable(SCREEN *screen, DAW_TRACK *track) {
  DAW_ENVELOPE *env = daw_ui_env_shown(track);
  if (env && env->kind != DAW_AUTO_MIXER && daw_screen_frozen(screen, track)) {
    return NULL;
  }

  return env;
}

/* the selected track's lane, NULL when its own lane isn't the one
 * selected (a take lane) */
static DAW_ENVELOPE *lane_env(SCREEN *screen, DAW_TRACK **out) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track || screen->lane_take >= 0) {
    return NULL;
  }

  if (out) {
    *out = track;
  }

  return editable(screen, track);
}

/* an edit done: one command, the song again (the lanes are the plan's) */
static void edited(SCREEN *screen) {
  daw_screen_done(screen);
  daw_screen_reinstall(screen);
}

/* the point in the cursor's column, -1 none */
static int at_cursor(SCREEN *screen, const DAW_ENVELOPE *env) {
  const DAW_ARR_VIEW *view = &screen->view;
  return daw_ui_env_point_at(
      env, daw_arr_col_tick(view, daw_arr_tick_col(view, screen->cursor)),
      view->zoom);
}

static void step_value(SCREEN *screen, int dir, int fine) {
  DAW_TRACK *track;
  DAW_ENVELOPE *env = lane_env(screen, &track);

  if (!env) {
    return;
  }

  daw_edit_begin(screen->h, "Change automation",
                 ((uint64_t)(uintptr_t)env << 1) ^ (screen->gesture << 1) ^ 1);
  int at = at_cursor(screen, env);

  if (at < 0) {
    at = daw_ui_env_add(
        screen->h, env, screen->cursor,
        (float)daw_ui_env_value(screen->p, track, env, screen->cursor));
  }

  if (at >= 0) {
    const float value = env->points[at].value + dir * (fine ? 0.001f : 0.01f);
    daw_ui_env_move(screen->h, env, (size_t)at, env->points[at].tick, value);
  }

  edited(screen);
}

static void step_curve(SCREEN *screen, int dir) {
  DAW_ENVELOPE *env = lane_env(screen, NULL);
  if (!env || env->n_points < 2) {
    return;
  }

  /* the segment the cursor is in: from the last point at or before it */
  size_t at = 0;
  for (size_t i = 0; i < env->n_points; i++) {
    if (env->points[i].tick <= screen->cursor) {
      at = i;
    }
  }

  if (at + 1 >= env->n_points) {
    snprintf(screen->msg, sizeof screen->msg,
             "No segment after the cursor's point.");
    return;
  }

  /* up: the handle up (a flat curve's: later) */
  const int hd = daw_ui_env_handle_dir(env, at);
  daw_screen_edit(screen, "Bend automation");
  daw_ui_env_curve(screen->h, env, at,
                   env->points[at].curve +
                       0.1f * (float)(dir * (hd ? hd : -1)));
  edited(screen);
  daw_screen_auto_tension_say(screen, env, at);
}

void daw_screen_auto_tension_say(SCREEN *screen, const DAW_ENVELOPE *env,
                                 size_t at) {
  if (at + 1 >= env->n_points) {
    return;
  }

  const DAW_AUTO_POINT *point = &env->points[at];
  const int count = daw_env_count(point->curve);

  switch (point->shape) {
  case DAW_AUTO_HOLD:
    snprintf(screen->msg, sizeof screen->msg, "Hold (no tension).");
    break;
  case DAW_AUTO_STAIRS:
  case DAW_AUTO_SMOOTH_STAIRS:
    snprintf(screen->msg, sizeof screen->msg, "%s: %d steps.",
             daw_env_shape_label(point->shape),
             point->shape == DAW_AUTO_STAIRS ? count + 1 : count);
    break;
  case DAW_AUTO_PULSE:
  case DAW_AUTO_WAVE:
    snprintf(screen->msg, sizeof screen->msg, "%s: %d %s.",
             daw_env_shape_label(point->shape),
             point->shape == DAW_AUTO_PULSE ? count : 2 * count - 1,
             point->shape == DAW_AUTO_PULSE ? "cycles" : "half cycles");
    break;
  default: {
    /* + its handle over the straight line, - under it */
    const int dir = daw_ui_env_handle_dir(env, at);
    snprintf(screen->msg, sizeof screen->msg,
             "%s: tension %+.0f%% (double click the handle: none).",
             daw_env_shape_label(point->shape),
             100.0 * point->curve * (dir ? dir : -1));
    break;
  }
  }
}

/* the segment at the cursor's next shape (shift+J) */
static void next_shape(SCREEN *screen) {
  DAW_ENVELOPE *env = lane_env(screen, NULL);
  const int at = env ? daw_ui_env_segment(env, screen->cursor) : -1;

  if (at < 0) {
    snprintf(screen->msg, sizeof screen->msg, "No segment at the cursor.");
    return;
  }

  daw_screen_edit(screen, "Curve type");
  daw_ui_env_set_shape(
      screen->h, env, (size_t)at,
      (uint8_t)((env->points[at].shape + 1) % DAW_AUTO_SHAPES));
  edited(screen);
  daw_screen_auto_tension_say(screen, env, (size_t)at);
}

/* the curve menu's labels (DAW_AUTO_SHAPE's order) */
static const char *const SHAPE_ITEM[DAW_AUTO_SHAPES] = {
    "&Single curve", "&Exponential",   "&Double curve", "&Hold",
    "S&tairs",       "Smooth st&airs", "&Pulse",        "&Wave"};

void daw_screen_auto_curve_act(SCREEN *screen, int idx) {
  DAW_ENVELOPE *env = lane_env(screen, NULL);
  if (idx == DAW_SCREEN_CURVE_DELETE) {
    const int menu_point = screen->menu_point;
    if (env && menu_point >= 0 && (size_t)menu_point < env->n_points &&
        env->points[menu_point].tick == screen->menu_tick) {
      daw_screen_edit(screen, "Delete automation");
      daw_ui_env_remove(screen->h, env, (size_t)menu_point);
      edited(screen);
    }

    return;
  }

  const int at = env ? daw_ui_env_segment(env, screen->menu_tick) : -1;
  if (at < 0) {
    return;
  }

  if (idx == DAW_SCREEN_CURVE_RESET) {
    daw_screen_edit(screen, "Reset tension");
    daw_ui_env_curve(screen->h, env, (size_t)at, 0.0f);
  }

  else if (idx >= 0 && idx < DAW_AUTO_SHAPES) {
    daw_screen_edit(screen, "Curve type");
    daw_ui_env_set_shape(screen->h, env, (size_t)at, (uint8_t)idx);
  }

  else {
    return;
  }

  edited(screen);
  daw_screen_auto_tension_say(screen, env, (size_t)at);
}

/* segment at's menu (a right click on its handle or its line; -1 none:
 * a lane's last point), point pt's Delete on top (-1: not on one) */
static void curve_menu(SCREEN *screen, const DAW_ENVELOPE *env, int at, int pt,
                       int row, int col) {
  CTUI_POPMENU_ITEM *items = screen->menu_items;
  int count = 0;

  screen->menu_point = pt;
  if (pt >= 0) {
    items[count++] = (CTUI_POPMENU_ITEM){.label = "De&lete point",
                                         .keys = "Del",
                                         .act = DAW_SCREEN_ACT_ARR,
                                         .arg = DAW_SCREEN_ARR_CURVE +
                                                DAW_SCREEN_CURVE_DELETE};
    screen->menu_tick = env->points[pt].tick;
    screen->menu_view = 0;

    if (at < 0) {
      daw_screen_menu_show(screen, count, row, col);
      return;
    }

    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  }

  for (int k = 0; k < DAW_AUTO_SHAPES; k++) {
    items[count++] = (CTUI_POPMENU_ITEM){
        .label = SHAPE_ITEM[k],
        .keys = k == 0 ? "Shift+J" : NULL,
        .act = DAW_SCREEN_ACT_ARR,
        .arg = DAW_SCREEN_ARR_CURVE + k,
        .flags = CTUI_POPMENU_RADIO |
                 (env->points[at].shape == k ? CTUI_POPMENU_CHECKED : 0)};
  }

  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "&Reset tension",
      .keys = "Dbl-click",
      .act = DAW_SCREEN_ACT_ARR,
      .arg = DAW_SCREEN_ARR_CURVE + DAW_SCREEN_CURVE_RESET,
      .flags = env->points[at].curve != 0.0f ? 0 : CTUI_POPMENU_OFF};

  if (pt < 0) {
    screen->menu_tick = env->points[at].tick +
                        (env->points[at + 1].tick - env->points[at].tick) / 2;
  } /* on a point: its tick, the segment it starts */

  screen->menu_view = 0;
  daw_screen_menu_show(screen, count, row, col);
}

static void move_point(SCREEN *screen, int dir) {
  DAW_ENVELOPE *env = lane_env(screen, NULL);
  const int at = env ? at_cursor(screen, env) : -1;

  if (at < 0) {
    snprintf(screen->msg, sizeof screen->msg, "No point at the cursor.");
    return;
  }

  const DAW_ARR_GRID grid = daw_arr_grid(screen->p, &screen->view);
  const int64_t to = daw_arr_snap(
      screen->p, grid, env->points[at].tick + (dir > 0 ? grid.ticks : -1),
      dir > 0 ? 1 : -1);

  daw_screen_edit(screen, "Move automation");
  daw_ui_env_move(screen->h, env, (size_t)at, to, env->points[at].value);
  screen->cursor = env->points[at].tick;
  edited(screen);
}

/* --- the selection on the lanes ------------------------------------------- */

typedef int (*RANGE_EDIT)(SCREEN *screen, DAW_TRACK *track, DAW_ENVELOPE *env,
                          void *arg);

/* edit on the shown lane of every track of the selection, one command;
 * the frozen ones' devices left out; how many */
static int on_range(SCREEN *screen, const char *label, uint64_t merge,
                    RANGE_EDIT edit, void *arg) {
  int done = 0;
  if (merge) {
    daw_edit_begin(screen->h, label, merge);
  }

  else {
    daw_screen_edit(screen, label);
  }

  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    DAW_TRACK *track = screen->p->tracks[i];
    /* over every track (the ruler's) only the selected one's: a lane's
     * edit isn't the song's */
    if (!daw_screen_range_on(screen, (int)i) ||
        (screen->rs.all && (int)i != screen->track)) {
      continue;
    }

    DAW_ENVELOPE *env = editable(screen, track);
    if (env && edit(screen, track, env, arg)) {
      done++;
    }
  }

  edited(screen);
  return done;
}

static int edit_cut(SCREEN *screen, DAW_TRACK *track, DAW_ENVELOPE *env,
                    void *arg) {
  (void)arg;
  return daw_ui_env_cut(screen->h, screen->p, track, env, screen->rs.a,
                        screen->rs.b);
}

static int edit_shape(SCREEN *screen, DAW_TRACK *track, DAW_ENVELOPE *env,
                      void *arg) {
  return daw_ui_env_shape(screen->h, screen->p, track, env, screen->rs.a,
                          screen->rs.b, *(DAW_UI_SHAPE *)arg);
}

static int edit_trim(SCREEN *screen, DAW_TRACK *track, DAW_ENVELOPE *env,
                     void *arg) {
  return daw_ui_env_trim(screen->h, screen->p, track, env, screen->rs.a,
                         screen->rs.b, *(float *)arg);
}

void daw_screen_auto_shape(SCREEN *screen, int idx) {
  DAW_UI_SHAPE kind = (DAW_UI_SHAPE)idx;
  if (screen->rs.on) {
    on_range(screen, "Automation shape", 0, edit_shape, &kind);
  }
}

static void range_copy(SCREEN *screen, int cut) {
  DAW_TRACK *track;
  DAW_ENVELOPE *env = lane_env(screen, &track);

  if (!env) {
    return;
  }

  if (!daw_ui_env_copy(screen->p, track, env, screen->rs.a, screen->rs.b,
                       &screen->env_board)) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  snprintf(screen->msg, sizeof screen->msg,
           "Automation copied: ctrl+V pastes it.");
  if (cut) {
    on_range(screen, "Cut automation", 0, edit_cut, NULL);
  }
}

/* the board at the cursor (a selection's start until it moves), the
 * pasted stretch selected, the cursor past it: pasting again lays them
 * end to end */
static void board_paste(SCREEN *screen) {
  DAW_TRACK *track;
  DAW_ENVELOPE *env = lane_env(screen, &track);

  if (env) {
    daw_screen_edit(screen, "Paste automation");
    const int64_t at = screen->cursor;

    if (!daw_ui_env_paste(screen->h, screen->p, track, env, &screen->env_board,
                          at)) {
      snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    }

    screen->rs.on = 1;
    screen->rs.all = 0;
    screen->rs.first = screen->rs.last = screen->track;
    screen->rs.a = at;
    screen->rs.b = at + screen->env_board.length;
    screen->cursor = screen->rs.b;
    edited(screen);
  }
}

/* the keys over a selection: 1 taken */
static int range_key(SCREEN *screen, const CTUI_KEYPRESS_EVENT_DATA *keypress,
                     int alt, int shift, int ctrl) {
  if (screen->rs.on && alt && !ctrl &&
      (keypress->type == CTUI_KEY_UP || keypress->type == CTUI_KEY_DOWN)) {
    float depth = (keypress->type == CTUI_KEY_UP ? 1.0f : -1.0f) *
                  (shift ? 0.001f : 0.01f);
    on_range(screen, "Trim automation",
             ((uint64_t)screen->gesture << 2) ^ 0x7472696dULL, edit_trim,
             &depth);
    return 1;
  }

  if (screen->rs.on && keypress->type == CTUI_KEY_DELETE && !ctrl) {
    on_range(screen, "Delete automation", 0, edit_cut, NULL);
    return 1;
  }

  if (keypress->type == CTUI_KEY_CHAR && screen->rs.on &&
      (keypress->ch == 0x03 || keypress->ch == 0x18)) {
    range_copy(screen, keypress->ch == 0x18);
    return 1;
  }

  if (keypress->type == CTUI_KEY_CHAR && keypress->ch == 0x16 &&
      screen->env_board.n) {
    board_paste(screen);
    return 1;
  }

  return 0;
}

int daw_screen_auto_key(SCREEN *screen,
                        const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  const int shift = (keypress->mods & CTUI_MOD_SHIFT) != 0;
  const int alt = (keypress->mods & CTUI_MOD_ALT) != 0;
  const int ctrl = (keypress->mods & CTUI_MOD_CTRL) != 0;
  DAW_TRACK *track = NULL;
  DAW_ENVELOPE *env = lane_env(screen, &track);

  if (range_key(screen, keypress, alt, shift, ctrl)) {
    return 1;
  }

  switch (keypress->type) {
  case CTUI_KEY_ENTER:
    if (!env || ctrl) {
      return 0;
    }

    daw_screen_edit(screen, "Automation point");
    if (daw_ui_env_toggle(screen->h, env, screen->cursor,
                          (float)daw_ui_env_value(screen->p, track, env,
                                                  screen->cursor)) < 0) {
      snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    }

    edited(screen);
    return 1;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    if (!alt) {
      return 0;
    }

    if (ctrl) {
      step_curve(screen, keypress->type == CTUI_KEY_UP ? 1 : -1);
    }

    else {
      step_value(screen, keypress->type == CTUI_KEY_UP ? 1 : -1, shift);
    }

    return 1;
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
    if (!shift || alt || ctrl) {
      return 0;
    }

    move_point(screen, keypress->type == CTUI_KEY_LEFT ? -1 : 1);
    return 1;
  case CTUI_KEY_DELETE: {
    if (ctrl || !env) {
      return 0;
    }

    const int at = at_cursor(screen, env);
    if (at < 0) {
      snprintf(screen->msg, sizeof screen->msg, "No point at the cursor.");
      return 1;
    }

    daw_screen_edit(screen, "Delete automation");
    daw_ui_env_remove(screen->h, env, (size_t)at);
    edited(screen);

    return 1;
  }

  case CTUI_KEY_CHAR:
    break;
  default:
    return 0;
  }

  if (keypress->ch == 'e' && alt && !ctrl && track) {
    daw_screen_auto_lanes_open(screen);
    return 1;
  }

  if (keypress->ch == 'E' && track) {
    daw_ui_env_cycle(screen->p, track, 1);
    return 1;
  }

  if (keypress->ch == 'J' && env) {
    next_shape(screen);
    return 1;
  }

  if (keypress->ch == 'H' && env && !alt) {
    daw_screen_edit(screen, "Thin automation");
    const size_t gone = daw_ui_env_thin(screen->h, env);

    edited(screen);
    snprintf(screen->msg, sizeof screen->msg, "%zu point%s thinned out.", gone,
             gone == 1 ? "" : "s");
    return 1;
  }

  return 0;
}

/* --- the mouse ----------------------------------------------------------- */

/* the lane at screen `row`: its index, the row's place in it */
static int lane_of_row(const SCREEN *screen, int row, int *in) {
  const int rr = row - screen->lane_row + screen->view.top;
  for (int k = 0; k < screen->n_lanes; k++) {
    if (!screen->lanes[k].slim && rr >= screen->lanes[k].row &&
        rr < screen->lanes[k].row + screen->lanes[k].h) {
      *in = rr - screen->lanes[k].row;
      return k;
    }
  }

  return -1;
}

/* the dot row (0 the lane's top) the pointer is on */
static int pointer_dot(const CTUI_MOUSE_EVENT_DATA *mouse, int lane_top) {
  /* none when the terminal gives no pixel size */
  int cell_w = 0;
  int ch = 0;

  ctui_cell_px(&cell_w, &ch);
  if (mouse->py >= 0 && ch > 0) {
    return (mouse->py - lane_top * ch) * 4 / ch;
  }

  return (mouse->row - DAW_SCREEN_BAR_H - lane_top) * 4 + 2;
}

/* the tick (before any snap) and the value under the pointer in a lane of
 * h rows from lane_top: its pixel in the lanes' image, else its cell's and
 * dot's */
static void pointer_at(const SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                       int lane_top, int h, int64_t *tick, double *value) {
  const DAW_ARR_VIEW *view = &screen->view;
  int x;
  int y;
  int cell_w = 0;
  int ch = 0;

  if (daw_screen_lanes_pointer(screen, mouse, lane_top, &x, &y) &&
      ctui_drawn_cell_px(&cell_w, &ch) == 0) {
    const int64_t tick_at = daw_lane_px_tick(view, cell_w, x);
    *tick = tick_at < 0 ? 0 : tick_at;
    *value = daw_lane_y_value(y, h * ch);

    return;
  }

  *tick = daw_arr_col_tick(view, mouse->col - screen->tl_col) + view->zoom / 2;
  *value = daw_ui_env_dot_value(pointer_dot(mouse, lane_top), h);
}

/* the point the pointer grabs: within a few pixels of its diamond, else
 * in its column or the next ones'; -1 none */
#define GRAB_PX 7
static int grabbed(const SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                   const DAW_ENVELOPE *env, int lane_top, int h, int x) {
  const DAW_ARR_VIEW *view = &screen->view;
  int px;
  int py;
  int cell_w = 0;
  int ch = 0;

  if (daw_screen_lanes_pointer(screen, mouse, lane_top, &px, &py) &&
      ctui_drawn_cell_px(&cell_w, &ch) == 0) {
    return daw_lane_point_at(env, view, cell_w, h * ch, px, py, GRAB_PX);
  }

  int at = daw_ui_env_point_at(env, daw_arr_col_tick(view, x), view->zoom);
  for (int d = -1; at < 0 && d <= 1; d += 2) {
    at = daw_ui_env_point_at(env, daw_arr_col_tick(view, x + d), view->zoom);
  }

  return at;
}

/* the tension handle the pointer grabs: its segment's first point, -1
 * none -- within a few pixels of its ring, else in its cell, a few dots
 * from it */
static int handle_grabbed(const SCREEN *screen,
                          const CTUI_MOUSE_EVENT_DATA *mouse,
                          const DAW_ENVELOPE *env, int lane_top, int h, int x) {
  int px;
  int py;
  int cell_w = 0;
  int ch = 0;

  if (daw_screen_lanes_pointer(screen, mouse, lane_top, &px, &py) &&
      ctui_drawn_cell_px(&cell_w, &ch) == 0) {
    return daw_lane_handle_at(env, &screen->view, cell_w, h * ch, px, py,
                              GRAB_PX);
  }

  const int pd = pointer_dot(mouse, lane_top);
  for (size_t i = 0; i + 1 < env->n_points; i++) {
    int hx;
    int hd;

    if (handle_cell(screen, env, i, h, &hx, &hd) && hx == x &&
        abs(hd - pd) <= 3) {
      return (int)i;
    }
  }

  return -1;
}

/* whether the pointer is on the line (a few pixels, or dots, from it) */
static int on_line(const SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                   const DAW_TRACK *track, const DAW_ENVELOPE *env,
                   int lane_top, int h, int64_t tick) {
  const double value = daw_ui_env_value(screen->p, track, env, tick);
  int px;
  int py;
  int cell_w = 0;
  int ch = 0;

  if (daw_screen_lanes_pointer(screen, mouse, lane_top, &px, &py) &&
      ctui_drawn_cell_px(&cell_w, &ch) == 0) {
    return abs(daw_lane_value_y(value, h * ch) - py) <= GRAB_PX;
  }

  return abs(daw_ui_env_dot(value, h) - pointer_dot(mouse, lane_top)) <= 4;
}

/* a right click on a lane: on a point, its Delete and the curve menu of
 * the segment it starts; on a handle or the line, its segment's (1);
 * else the lane's, as off the mode (0) */
static int right_click(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                       int idx, int lane_top, int col) {
  const int i = screen->lanes[idx].track;
  const int h = screen->lanes[idx].h;
  DAW_TRACK *track = screen->p->tracks[i];
  DAW_ENVELOPE *env = editable(screen, track);

  if (!env || !env->n_points ||
      (mouse->mods & (CTUI_MOD_CTRL | CTUI_MOD_SHIFT | CTUI_MOD_ALT))) {
    return 0;
  }

  const int x = col - screen->tl_col;
  int64_t tick;
  double value;
  pointer_at(screen, mouse, lane_top, h, &tick, &value);

  const int pt = grabbed(screen, mouse, env, lane_top, h, x);
  int at = -1;

  if (pt >= 0) {
    at = daw_ui_env_segment(env, env->points[pt].tick);
  }

  else {
    at = handle_grabbed(screen, mouse, env, lane_top, h, x);
    if (at < 0 && !daw_screen_range_has(screen, i, tick) &&
        on_line(screen, mouse, track, env, lane_top, h, tick)) {
      at = daw_ui_env_segment(env, tick);
    }
  }

  if (at < 0 && pt < 0) {
    return 0;
  }

  daw_screen_range_clear(screen);
  daw_screen_tracks_one(screen);
  daw_screen_select_track(screen, i);
  screen->lane_take = -1;
  screen->pane = PANE_ARRANGE;
  screen->n_menu_text = 0;
  curve_menu(screen, env, at, pt, mouse->row, mouse->col);

  return 1;
}

static long long last_click;

int daw_screen_auto_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                          int row, int col) {
  int in = 0;
  const int row_at = lane_of_row(screen, row, &in);

  if (!screen->auto_mode || mouse->action != CTUI_MOUSE_PRESS || row_at < 0 ||
      screen->lanes[row_at].take >= 0 || col < screen->tl_col) {
    return 0;
  }

  if (mouse->button == 2) {
    return right_click(screen, mouse, row_at, row - in, col);
  }

  /* ctrl: a time selection, as off the lanes */
  if (mouse->button != 0 || (mouse->mods & CTUI_MOD_CTRL)) {
    return 0;
  }

  const int i = screen->lanes[row_at].track;
  DAW_TRACK *track = screen->p->tracks[i];
  DAW_ENVELOPE *env = editable(screen, track);

  if (!env) {
    return track->frozen != NULL; /* locked: the click taken */
  }

  const DAW_ARR_VIEW *view = &screen->view;
  const int x = col - screen->tl_col;
  const int h = screen->lanes[row_at].h;
  const int64_t at_tick = daw_arr_col_tick(view, x);

  if ((mouse->mods & CTUI_MOD_SHIFT) && mouse->py >= 0 && screen->rs.on &&
      daw_screen_range_on(screen, i) && at_tick + view->zoom > screen->rs.a &&
      at_tick < screen->rs.b) {
    /* inside the selection: its stretch moved up and down */
    screen->ad.on = screen->ad.trim = 1;
    screen->ad.track = i;
    screen->ad.y0 = mouse->py;
    screen->gesture++;
    ctui_pointer_shape("ns-resize");

    return 1;
  }

  daw_screen_range_clear(screen); /* a plain click drops it, as off the mode */
  daw_screen_tracks_one(screen);
  daw_screen_select_track(screen, i);
  screen->lane_take = -1;
  screen->pane = PANE_ARRANGE;
  const int lane_top = row - in;
  const int64_t tick0 = daw_arr_col_tick(view, x);
  const int alt = (mouse->mods & CTUI_MOD_ALT) != 0;
  int64_t free_tick;
  double value;
  pointer_at(screen, mouse, lane_top, h, &free_tick, &value);

  int at = grabbed(screen, mouse, env, lane_top, h, x);
  /* a point first; then a segment's handle */
  const int hs =
      at < 0 ? handle_grabbed(screen, mouse, env, lane_top, h, x) : -1;
  const long long now = daw_screen_now_ms();
  const int twice = now - last_click < DOUBLE_MS;

  last_click = now;
  if (at >= 0 && twice) {
    daw_screen_edit(screen, "Delete automation");
    daw_ui_env_remove(screen->h, env, (size_t)at);
    edited(screen);
    last_click = 0;

    return 1;
  }

  if (hs >= 0 && twice) {
    daw_screen_edit(screen, "Reset tension");
    daw_ui_env_curve(screen->h, env, (size_t)hs, 0.0f);
    edited(screen);
    daw_screen_auto_tension_say(screen, env, (size_t)hs);
    last_click = 0;

    return 1;
  }

  screen->cursor = tick0;
  daw_screen_edit(screen, (alt && at < 0) || hs >= 0 ? "Bend automation"
                                                     : "Move automation");

  if (hs >= 0) {
    at = hs; /* its tension dragged */
    screen->ad.curve = 1;
  }

  else if (alt && at < 0) {
    /* a segment bent: the last point before the pointer's */
    size_t seg = 0;
    for (size_t j = 0; j < env->n_points; j++) {
      if (env->points[j].tick <= free_tick) {
        seg = j;
      }
    }

    if (seg + 1 >= env->n_points) {
      daw_edit_cancel(screen->h);
      return 1;
    }

    at = (int)seg;
    screen->ad.curve = 1;
  }

  else {
    screen->ad.curve = 0;
    if (at < 0) {
      const DAW_ARR_GRID grid = daw_arr_grid(screen->p, view);
      const int64_t tick = daw_screen_snaps(screen, 0, mouse->mods)
                               ? daw_arr_snap(screen->p, grid, free_tick, 0)
                               : free_tick;

      at = daw_ui_env_add(screen->h, env, tick, (float)value);
      if (at < 0) {
        daw_edit_cancel(screen->h);
        return 1;
      }
    }
  }

  screen->ad.on = 1;
  screen->ad.track = i;
  screen->ad.point = at;
  screen->ad.px = mouse->py >= 0;
  screen->ad.y0 = screen->ad.px ? mouse->py : mouse->row;
  screen->ad.c0 = env->points[at].curve;
  daw_screen_reinstall(screen);
  ctui_pointer_shape(screen->ad.curve ? "ns-resize" : "move");

  return 1;
}

/* the selection's stretch dragged: a lane's height its whole travel */
static int trim_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse) {
  int cell_w = 0;
  int ch = 0;

  if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0 &&
      mouse->py >= 0 && ctui_drawn_cell_px(&cell_w, &ch) == 0 && ch > 0 &&
      screen->rs.on) {
    const int at =
        daw_arr_lane_find(screen->lanes, screen->n_lanes, screen->ad.track, -1);
    float depth = (float)(screen->ad.y0 - mouse->py) /
                  (float)((at >= 0 ? screen->lanes[at].h : 1) * ch);

    screen->ad.y0 = mouse->py;
    if (depth != 0.0f) {
      on_range(screen, "Trim automation",
               ((uint64_t)screen->gesture << 2) ^ 0x7472696dULL, edit_trim,
               &depth);
    }

    return 1;
  }

  if (mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0) {
    screen->ad.on = screen->ad.trim = 0;
    screen->gesture++;
    ctui_pointer_shape("default");
  }

  return 1;
}

int daw_screen_auto_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                         int row) {
  if (screen->ad.trim) {
    return trim_drag(screen, mouse);
  }

  if (screen->ad.track >= (int)screen->p->n_tracks) {
    screen->ad.on = 0;
    return 1;
  }

  DAW_TRACK *track = screen->p->tracks[screen->ad.track];
  DAW_ENVELOPE *env = daw_ui_env_shown(track);

  if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0 && env &&
      screen->ad.point < (int)env->n_points) {
    const DAW_ARR_VIEW *view = &screen->view;
    const int at =
        daw_arr_lane_find(screen->lanes, screen->n_lanes, screen->ad.track, -1);

    if (at < 0) {
      return 1;
    }

    const int lane_top = screen->lane_row + screen->lanes[at].row - view->top;
    if (screen->ad.curve) {
      int cell_w = 0;
      int ch = 0;
      ctui_cell_px(&cell_w, &ch);
      const int up = screen->ad.px && mouse->py >= 0
                         ? screen->ad.y0 - mouse->py
                         : (screen->ad.y0 - mouse->row) * (ch > 0 ? ch : 10);
      /* the handle after the pointer, whichever way the segment goes (a
       * flat one's: down bends it later) */
      const int dir = daw_ui_env_handle_dir(env, (size_t)screen->ad.point);

      daw_ui_env_curve(screen->h, env, (size_t)screen->ad.point,
                       screen->ad.c0 + (float)(up * (dir ? dir : -1)) /
                                           (float)DRAG_PX * 2.0f);
      daw_screen_auto_tension_say(screen, env, (size_t)screen->ad.point);
    }

    else {
      int64_t tick;
      double value;
      pointer_at(screen, mouse, lane_top, screen->lanes[at].h, &tick, &value);

      if (daw_screen_snaps(screen, 0, mouse->mods)) {
        tick = daw_arr_snap(screen->p, daw_arr_grid(screen->p, view), tick, 0);
      }

      screen->ad.point = daw_ui_env_move(
          screen->h, env, (size_t)screen->ad.point, tick, (float)value);
    }

    daw_screen_reinstall(screen);
    (void)row;
    return 1;
  }

  if (mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0) {
    screen->ad.on = 0;
    daw_screen_done(screen);
    ctui_pointer_shape("default");
  }

  return 1;
}

/* --- override ------------------------------------------------------------ */

/* how long a stretch waits for its next write before it ends */
#define REC_PAUSE_MS 400

void daw_screen_auto_arm(SCREEN *screen) {
  screen->auto_arm = !screen->auto_arm;
  snprintf(screen->msg, sizeof screen->msg,
           screen->auto_arm ? "Automation Arm: knobs moved while recording are "
                              "written into their lanes."
                            : "Automation Arm off.");
}

void daw_screen_auto_tick(SCREEN *screen) {
  if (screen->arec.e &&
      (!(screen->rec && screen->st.playing) ||
       daw_screen_now_ms() - screen->arec_ms > REC_PAUSE_MS)) {
    daw_ui_env_rec_end(&screen->arec);
    daw_screen_reinstall(screen); /* the lane plays again */
  }
}

static void override(SCREEN *screen, DAW_TRACK *track, DAW_AUTO_KIND kind,
                     uint32_t device, uint32_t param);

void daw_screen_auto_moved(SCREEN *screen, DAW_TRACK *track, DAW_AUTO_KIND kind,
                           uint32_t device, uint32_t param, float value) {
  if (!track) {
    return;
  }

  if (!(screen->auto_arm && screen->rec && screen->st.playing)) {
    override(screen, track, kind, device, param);
    return;
  }

  DAW_ENVELOPE *env = daw_env_get(track, kind, device, param);
  const DAW_PARAM_INFO *info =
      env ? daw_env_info(screen->p, track, env, NULL) : NULL;

  if (!info) {
    return;
  }

  const DAW_ENVELOPE *was = screen->arec.e;
  const int64_t tick = daw_tempo_map_tick(&screen->p->tempo, screen->st.frame);

  if (!daw_ui_env_rec_write(screen->h, &screen->arec, env, tick,
                            (float)daw_param_to_norm(info, value))) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
  }

  screen->arec_ms = daw_screen_now_ms();
  if (screen->arec.e != was) {
    daw_screen_reinstall(screen); /* the lane off while the hand moves it */
  }
}

DAW_TRACK *daw_screen_device_track(const SCREEN *screen, uint32_t id) {
  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    DAW_TRACK *track = screen->p->tracks[i];
    for (size_t k = 0; k < track->chain.n_devices; k++) {
      const DAW_DEVICE *device = track->chain.devices[k];
      if (device->id == id ||
          (device->type->role == DAW_ROLE_RACK && daw_rack_holds(device, id))) {
        return track;
      }
    }
  }

  return NULL;
}

void daw_screen_auto_learned(void *user, DAW_DEVICE *device, uint32_t index,
                             float value) {
  SCREEN *screen = user;
  /* a command of its own: the controller's moves aren't undo steps, a
   * recorded stretch is (one per stretch) */
  const int writing = screen->auto_arm && screen->rec && screen->st.playing;

  if (writing) {
    daw_edit_begin(screen->h, "Record automation",
                   ((uint64_t)device->id << 32 | index) << 1 | 1);
  }

  daw_screen_auto_moved(screen, daw_screen_device_track(screen, device->id),
                        DAW_AUTO_DEVICE, device->id, index, value);
  if (writing) {
    daw_screen_done(screen);
  }
}

static void override(SCREEN *screen, DAW_TRACK *track, DAW_AUTO_KIND kind,
                     uint32_t device, uint32_t param) {
  DAW_ENVELOPE *env = track ? daw_env_find(track, kind, device, param) : NULL;
  if (!env || !env->n_points || env->off) {
    return;
  }

  env->off = 1; /* saved with the project, not an undo step (Ableton's) */
  daw_screen_reinstall(screen);
  snprintf(screen->msg, sizeof screen->msg,
           "Automation overridden: R puts it back (the arrow in the bar).");
}

int daw_screen_auto_any_off(const SCREEN *screen) {
  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    const DAW_TRACK *track = screen->p->tracks[i];
    for (size_t k = 0; k < track->n_envs; k++) {
      if (track->envs[k]->off && track->envs[k]->n_points) {
        return 1;
      }
    }
  }

  return 0;
}

void daw_screen_auto_reenable(SCREEN *screen) {
  int any = 0;
  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    const DAW_TRACK *track = screen->p->tracks[i];
    for (size_t k = 0; k < track->n_envs; k++) {
      any |= track->envs[k]->off;
      track->envs[k]->off = 0;
    }
  }

  if (any) {
    daw_screen_reinstall(screen);
  }

  snprintf(screen->msg, sizeof screen->msg,
           any ? "Automation back on." : "No automation overridden.");
}

float daw_screen_auto_value(const SCREEN *screen, const DAW_TRACK *track,
                            DAW_AUTO_KIND kind, uint32_t device, uint32_t param,
                            float value) {
  const DAW_ENVELOPE *env =
      track ? daw_env_find(track, kind, device, param) : NULL;
  if (!env || !env->n_points || env->off) {
    return value;
  }

  const DAW_PARAM_INFO *info = daw_env_info(screen->p, track, env, NULL);
  const double n =
      daw_env_at(env, daw_tempo_map_tick(&screen->p->tempo, screen->st.frame));
  return info && n >= 0.0 ? daw_param_from_norm(info, n) : value;
}
