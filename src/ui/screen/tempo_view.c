#define _POSIX_C_SOURCE 200809L

/* The tempo lane (ui/tempolane.h: Bitwig's and Logic's global tempo
 * track) under the ruler, alt+T: its header names the tempo where the
 * playhead is (the cursor's while stopped) and the BPM the lane spans;
 * the line in braille dots -- a ramp a slope, a step a jump -- its points
 * ◆. A click makes a point (the line's tempo where the pointer is) and
 * drags it, a double click takes one out, a right click its menu: a ramp
 * to the next point or a step, a tempo / meter typed there. */

#include "screen_internal.h"

/* the playhead while it plays, else the cursor */
static int64_t now_tick(const SCREEN *screen) {
  return screen->st.playing
             ? daw_tempo_map_tick(&screen->p->tempo, screen->st.frame)
             : screen->cursor;
}

/* the BPM range shown: kept while a point is dragged (the line holds
 * still under the pointer) */
static void range(const SCREEN *screen, uint32_t *lo, uint32_t *hi) {
  if (screen->tl.on) {
    *lo = screen->tl.lo;
    *hi = screen->tl.hi;
  }

  else {
    daw_ui_tempo_range(screen->p, lo, hi);
  }
}

/* "128", "97.5": thousandths as a BPM, no trailing zeros */
static void bpm_text(uint32_t milli, char *buf, size_t cap) {
  snprintf(buf, cap, "%.2f", milli / 1000.0);
  char *end = buf + strlen(buf) - 1;

  while (*end == '0') {
    *end-- = '\0';
  }

  if (*end == '.') {
    *end = '\0';
  }
}

void daw_screen_tempo_lane_view(SCREEN *screen, CTUI_COMPOSITOR *comp,
                                int64_t play) {
  const int top = screen->tempo_row;
  const int rows = DAW_UI_TEMPO_ROWS;
  const int w = screen->tl_w;

  if (top < 0 || w <= 0 || w * rows > 8192) {
    return;
  }

  const DAW_ARR_VIEW *view = &screen->view;
  uint32_t lo;
  uint32_t hi;
  range(screen, &lo, &hi);

  /* the header: the tempo now, the range's ends beside its rows */
  const int x = daw_screen_left(screen);
  char now[32];
  char label[48];
  char end[32];

  bpm_text(daw_ui_tempo_bpm_at(screen->p, now_tick(screen)), now, sizeof now);
  snprintf(label, sizeof label, "%s BPM", now);
  daw_screen_put(screen, comp, top, x + 1, "Tempo", &screen->text);
  daw_screen_put(screen, comp, top, x + TRACKS_W - 1 - ctui_utf8_width(label),
                 label, &screen->accent);
  bpm_text(hi, end, sizeof end);
  daw_screen_put(screen, comp, top + 1, x + TRACKS_W - 1 - ctui_utf8_width(end),
                 end, &screen->dim);
  bpm_text(lo, end, sizeof end);
  daw_screen_put(screen, comp, top + rows - 1,
                 x + TRACKS_W - 1 - ctui_utf8_width(end), end, &screen->dim);
  daw_screen_put(screen, comp, top + rows - 1, x + 1, "alt+T", &screen->dim);
  /* the grid's lines behind, as the lanes have them */
  GCELL grid[8192];
  uint8_t lines[1024] = {0};
  daw_screen_grid_lines(screen, view, daw_arr_grid(screen->p, view),
                        w < 1024 ? w : 1024, lines);
  const CTUI_CELL fine = daw_screen_fine_line(screen);

  for (int r = 0; r < rows; r++) {
    for (int i = 0; i < w; i++) {
      const int line = i < 1024 ? lines[i] : 0;
      daw_screen_glyph(&grid[r * w + i], line == 2 ? "┊" : (line ? "╎" : " "),
                       line == 1 ? &fine : &screen->frame);
    }
  }

  /* the line: two dots across a cell, the tempo at each half column's
   * middle, joined down to the last so a jump stays whole */
  unsigned char bits[8192];
  memset(bits, 0, (size_t)w * (size_t)rows);
  int prev = -1;

  for (int i = 0; i < 2 * w; i++) {
    const int64_t tick =
        daw_arr_col_tick(view, i / 2) + view->zoom * (2 * (i & 1) + 1) / 4;
    const int y =
        daw_ui_tempo_dot(daw_ui_tempo_bpm_at(screen->p, tick), lo, hi, rows);
    const int a = prev < 0 ? y : (prev < y ? prev + 1 : y);
    const int b = prev < 0 ? y : (prev > y ? prev - 1 : y);

    for (int d = a; d <= b; d++) {
      daw_screen_dot(bits, w, i, d);
    }

    prev = y;
  }

  for (int r = 0; r < rows; r++) {
    for (int i = 0; i < w; i++) {
      if (bits[r * w + i]) {
        char glyph[4];
        daw_screen_braille(glyph, bits[r * w + i]);
        daw_screen_glyph(&grid[r * w + i], glyph, &screen->accent);
      }
    }
  }

  /* the points where they lie, the one dragged lit */
  const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;
  for (const DAW_TEMPO_SEG *seg = tempo_map->segs; seg;
       seg = daw_tempo_map_next(tempo_map, seg)) {
    const int i = daw_arr_tick_col(view, seg->tick);
    const int row =
        daw_ui_tempo_dot(daw_tempo_bpm_milli(seg->rate, screen->p->rate), lo,
                         hi, rows) /
        4;

    if (i >= 0 && i < w) {
      daw_screen_glyph(&grid[row * w + i], "◆",
                       screen->tl.on && seg->tick == screen->tl.tick
                           ? &screen->sel
                           : &screen->accent);
    }
  }

  /* the playhead down it while it plays */
  const int play_col = daw_arr_tick_col(view, play);
  for (int r = 0;
       screen->st.playing && play_col >= 0 && play_col < w && r < rows; r++) {
    daw_screen_glyph(&grid[r * w + play_col], "│", &screen->accent);
  }

  for (int r = 0; r < rows; r++) {
    for (int i = 0; i < w; i++) {
      const GCELL *cell = &grid[r * w + i];
      daw_screen_put(screen, comp, top + r, screen->tl_col + i, cell->g,
                     &cell->st);
    }
  }
}

/* --- edits -----------------------------------------------------------------
 */

static void edited(SCREEN *screen) {
  daw_screen_clips_changed(screen); /* the song in the new time */
}

void daw_screen_tempo_lane_toggle(SCREEN *screen) {
  screen->p->tempo_lane = !screen->p->tempo_lane;
  snprintf(screen->msg, sizeof screen->msg,
           screen->p->tempo_lane ? "The tempo lane: a click makes a point, a "
                                   "right click ramps it (alt+T hides it)."
                                 : "The tempo lane hidden (alt+T shows it).");
}

void daw_screen_tempo_ramp(SCREEN *screen, int64_t tick, int on) {
  daw_screen_edit(screen, on ? "Tempo ramp" : "Tempo step");
  const int ok = daw_ui_tempo_ramp(screen->h, screen->p, tick, on);

  daw_screen_done(screen);
  if (ok) {
    edited(screen);
  }
}

/* the point at column x (or one beside it), NULL none */
static const DAW_TEMPO_SEG *point_near(const SCREEN *screen, int x) {
  const DAW_ARR_VIEW *view = &screen->view;
  const DAW_TEMPO_SEG *seg = daw_ui_tempo_point_at(
      &screen->p->tempo, daw_arr_col_tick(view, x), view->zoom);

  for (int d = -1; !seg && d <= 1; d += 2) {
    seg = daw_ui_tempo_point_at(&screen->p->tempo,
                                daw_arr_col_tick(view, x + d), view->zoom);
  }

  return seg;
}

/* how far down the lane the pointer is: 0 its top, 1 its bottom */
static double pointer_y(const SCREEN *screen,
                        const CTUI_MOUSE_EVENT_DATA *mouse) {
  /* none when the terminal gives no pixel size */
  int cell_w = 0;
  int ch = 0;
  ctui_cell_px(&cell_w, &ch);
  const int rows = DAW_UI_TEMPO_ROWS;

  if (mouse->py >= 0 && ch > 0) {
    return (double)(mouse->py - screen->tempo_row * ch) / (double)(rows * ch);
  }

  return ((double)(mouse->row - DAW_SCREEN_BAR_H - screen->tempo_row) + 0.5) /
         rows;
}

/* where the pointer puts a point: half a column on, on the grid unless
 * alt (the first point stays at 0) */
static int64_t pointer_tick(SCREEN *screen,
                            const CTUI_MOUSE_EVENT_DATA *mouse) {
  const DAW_ARR_VIEW *view = &screen->view;
  int64_t tick =
      daw_arr_col_tick(view, mouse->col - screen->tl_col) + view->zoom / 2;

  if (daw_screen_snaps(screen, 0, mouse->mods)) {
    tick = daw_arr_snap(screen->p, daw_arr_grid(screen->p, view), tick, 0);
  }

  return tick < 0 ? 0 : tick;
}

static void lane_menu(SCREEN *screen, int64_t tick, const DAW_TEMPO_SEG *at,
                      int row, int col) {
  screen->n_menu_text = 0;
  const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;
  const DAW_TEMPO_SEG *seg = at ? at : daw_tempo_map_point(tempo_map, tick);
  const int has_next = daw_tempo_map_next(tempo_map, seg) != NULL;
  const int gi =
      (int)(seg - tempo_map->segs); /* the ramp's items: gi * 2 + on */
  screen->menu_tick = seg->tick;
  CTUI_POPMENU_ITEM *items = screen->menu_items;
  int count = 0;

  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "&Ramp to the next point",
      .act = DAW_SCREEN_ACT_TEMPO_RAMP,
      .arg = gi * 2 + 1,
      .flags = (seg->ramp ? CTUI_POPMENU_CHECKED | CTUI_POPMENU_RADIO : 0) |
               (has_next ? 0 : CTUI_POPMENU_OFF)};
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "&Step at the next point",
      .act = DAW_SCREEN_ACT_TEMPO_RAMP,
      .arg = gi * 2,
      .flags = (seg->ramp ? 0 : CTUI_POPMENU_CHECKED | CTUI_POPMENU_RADIO) |
               (has_next ? 0 : CTUI_POPMENU_OFF)};
  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};

  if (at) {
    items[count++] = (CTUI_POPMENU_ITEM){.label = "&Tempo and meter here...",
                                         .act = DAW_SCREEN_ACT_TEMPO_AT};
    if (at != tempo_map->segs) {
      items[count++] = (CTUI_POPMENU_ITEM){.label = "Remove the &point",
                                           .act = DAW_SCREEN_ACT_TEMPO_DROP,
                                           .arg = (int)(at - tempo_map->segs)};
    }
  }

  else {
    screen->menu_tick = tick;
    items[count++] =
        (CTUI_POPMENU_ITEM){.label = "&A point here (tempo / meter)...",
                            .act = DAW_SCREEN_ACT_TEMPO_AT};
  }

  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  items[count++] = (CTUI_POPMENU_ITEM){.label = "&Hide the tempo lane",
                                       .keys = "Alt+T",
                                       .act = DAW_SCREEN_ACT_TEMPO_LANE};
  daw_screen_menu_show(screen, count, row, col);
}

/* the last press: when, on which point (-1 none): a second on the same
 * point soon after is a double click */
static long long last_click;
static int64_t last_point = -1;

int daw_screen_tempo_lane_mouse(SCREEN *screen,
                                const CTUI_MOUSE_EVENT_DATA *mouse, int row,
                                int col) {
  if (screen->tempo_row < 0 || row < screen->tempo_row ||
      row >= screen->tempo_row + DAW_UI_TEMPO_ROWS) {
    return 0;
  }

  DAW_ARR_VIEW *view = &screen->view;
  const int x = col - screen->tl_col;

  if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
      mouse->action == CTUI_MOUSE_SCROLL_DOWN ||
      mouse->action == CTUI_MOUSE_SCROLL) {
    /* along the timeline, either way of the wheel (the ruler's way) */
    const int y = mouse->action == CTUI_MOUSE_SCROLL      ? mouse->scroll_y
                  : mouse->action == CTUI_MOUSE_SCROLL_UP ? -CTUI_SCROLL_CLICK
                                                          : CTUI_SCROLL_CLICK;
    const int sx = mouse->action == CTUI_MOUSE_SCROLL ? mouse->scroll_x : 0;

    if (mouse->mods & CTUI_MOD_CTRL) {
      daw_arr_zoom(view, -daw_arr_wheel_clicks(&screen->wheel, y),
                   x >= 0 ? x : 0);
      daw_arr_wheel(view, &screen->wheel, sx, 0);
    }

    else {
      daw_arr_wheel(view, &screen->wheel, sx + y, 0);
    }

    return 1;
  }

  if (mouse->action != CTUI_MOUSE_PRESS) {
    return 1;
  }

  screen->pane = PANE_ARRANGE;
  if (x < 0) {
    return 1; /* its header */
  }

  const DAW_TEMPO_SEG *at = point_near(screen, x);
  if (mouse->button == 2) {
    lane_menu(screen, pointer_tick(screen, mouse), at, mouse->row + 1,
              mouse->col);
    return 1;
  }

  if (mouse->button != 0) {
    return 1;
  }

  const long long now = daw_screen_now_ms();
  const int twice =
      at && at->tick == last_point && now - last_click < DOUBLE_MS;

  last_click = now;
  last_point = at ? at->tick : -1;

  if (twice) {
    last_click = 0;
    if (at != screen->p->tempo.segs) {
      daw_screen_edit(screen, "Remove tempo point");
      daw_ui_tempo_remove(screen->h, screen->p, at->tick);
      daw_screen_done(screen);
      edited(screen);
    }

    return 1;
  }

  uint32_t lo;
  uint32_t hi;
  daw_ui_tempo_range(screen->p, &lo, &hi);

  const int fine = (mouse->mods & CTUI_MOD_SHIFT) != 0;
  int64_t tick;

  if (at) {
    tick = at->tick;
    daw_screen_edit(screen, "Move tempo point");
  }

  else {
    tick = pointer_tick(screen, mouse);
    daw_screen_edit(screen, "Add tempo point");

    if (!daw_ui_tempo_add(
            screen->h, screen->p, tick,
            daw_ui_tempo_y_bpm(pointer_y(screen, mouse), lo, hi, fine))) {
      daw_edit_cancel(screen->h);
      return 1;
    }

    edited(screen);
  }

  screen->cursor = tick;
  screen->tl.on = 1;
  screen->tl.tick = tick;
  screen->tl.lo = lo;
  screen->tl.hi = hi;
  ctui_pointer_shape("move");

  return 1;
}

int daw_screen_tempo_lane_drag(SCREEN *screen,
                               const CTUI_MOUSE_EVENT_DATA *mouse) {
  if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0) {
    const int fine = (mouse->mods & CTUI_MOD_SHIFT) != 0;
    const int64_t to = daw_ui_tempo_move(
        screen->h, screen->p, screen->tl.tick, pointer_tick(screen, mouse),
        daw_ui_tempo_y_bpm(pointer_y(screen, mouse), screen->tl.lo,
                           screen->tl.hi, fine));

    if (to >= 0) {
      screen->tl.tick = to;
      screen->cursor = to;
      edited(screen);
    }

    return 1;
  }

  if (mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0) {
    screen->tl.on = 0;
    daw_screen_done(screen);
    ctui_pointer_shape("default");
  }

  return 1;
}
