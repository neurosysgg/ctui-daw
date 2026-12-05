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
static int64_t now_tick(const SCREEN *s) {
  return s->st.playing ? daw_tempo_map_tick(&s->p->tempo, s->st.frame)
                       : s->cursor;
}

/* the BPM range shown: kept while a point is dragged (the line holds
 * still under the pointer) */
static void range(const SCREEN *s, uint32_t *lo, uint32_t *hi) {
  if (s->tl.on) {
    *lo = s->tl.lo;
    *hi = s->tl.hi;
  } else {
    daw_ui_tempo_range(s->p, lo, hi);
  }
}

/* "128", "97.5": thousandths as a BPM, no trailing zeros */
static void bpm_text(uint32_t milli, char *buf, size_t cap) {
  snprintf(buf, cap, "%.2f", milli / 1000.0);
  char *e = buf + strlen(buf) - 1;
  while (*e == '0') {
    *e-- = '\0';
  }
  if (*e == '.') {
    *e = '\0';
  }
}

void daw_screen_tempo_lane_view(SCREEN *s, CTUI_COMPOSITOR *c, int64_t play) {
  const int top = s->tempo_row, rows = DAW_UI_TEMPO_ROWS, w = s->tl_w;
  if (top < 0 || w <= 0 || w * rows > 8192) {
    return;
  }
  const DAW_ARR_VIEW *v = &s->view;
  uint32_t lo, hi;
  range(s, &lo, &hi);
  /* the header: the tempo now, the range's ends beside its rows */
  const int x = daw_screen_left(s);
  char now[32], label[48], end[32];
  bpm_text(daw_ui_tempo_bpm_at(s->p, now_tick(s)), now, sizeof now);
  snprintf(label, sizeof label, "%s BPM", now);
  daw_screen_put(s, c, top, x + 1, "Tempo", &s->text);
  daw_screen_put(s, c, top, x + TRACKS_W - 1 - ctui_utf8_width(label), label,
                 &s->accent);
  bpm_text(hi, end, sizeof end);
  daw_screen_put(s, c, top + 1, x + TRACKS_W - 1 - ctui_utf8_width(end), end,
                 &s->dim);
  bpm_text(lo, end, sizeof end);
  daw_screen_put(s, c, top + rows - 1, x + TRACKS_W - 1 - ctui_utf8_width(end),
                 end, &s->dim);
  daw_screen_put(s, c, top + rows - 1, x + 1, "alt+T", &s->dim);
  /* the grid's lines behind, as the lanes have them */
  GCELL grid[8192];
  uint8_t lines[1024] = {0};
  daw_screen_grid_lines(s, v, daw_arr_grid(s->p, v), w < 1024 ? w : 1024,
                        lines);
  const CTUI_CELL fine = daw_screen_fine_line(s);
  for (int r = 0; r < rows; r++) {
    for (int i = 0; i < w; i++) {
      const int l = i < 1024 ? lines[i] : 0;
      daw_screen_glyph(&grid[r * w + i], l == 2 ? "┊" : (l ? "╎" : " "),
                       l == 1 ? &fine : &s->frame);
    }
  }
  /* the line: two dots across a cell, the tempo at each half column's
   * middle, joined down to the last so a jump stays whole */
  unsigned char bits[8192];
  memset(bits, 0, (size_t)w * (size_t)rows);
  int prev = -1;
  for (int i = 0; i < 2 * w; i++) {
    const int64_t tick =
        daw_arr_col_tick(v, i / 2) + v->zoom * (2 * (i & 1) + 1) / 4;
    const int y =
        daw_ui_tempo_dot(daw_ui_tempo_bpm_at(s->p, tick), lo, hi, rows);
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
        char u[4];
        daw_screen_braille(u, bits[r * w + i]);
        daw_screen_glyph(&grid[r * w + i], u, &s->accent);
      }
    }
  }
  /* the points where they lie, the one dragged lit */
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  for (const DAW_TEMPO_SEG *g = m->segs; g; g = daw_tempo_map_next(m, g)) {
    const int i = daw_arr_tick_col(v, g->tick);
    const int r = daw_ui_tempo_dot(daw_tempo_bpm_milli(g->rate, s->p->rate), lo,
                                   hi, rows) /
                  4;
    if (i >= 0 && i < w) {
      daw_screen_glyph(&grid[r * w + i], "◆",
                       s->tl.on && g->tick == s->tl.tick ? &s->sel
                                                         : &s->accent);
    }
  }
  /* the playhead down it while it plays */
  const int ph = daw_arr_tick_col(v, play);
  for (int r = 0; s->st.playing && ph >= 0 && ph < w && r < rows; r++) {
    daw_screen_glyph(&grid[r * w + ph], "│", &s->accent);
  }
  for (int r = 0; r < rows; r++) {
    for (int i = 0; i < w; i++) {
      const GCELL *g = &grid[r * w + i];
      daw_screen_put(s, c, top + r, s->tl_col + i, g->g, &g->st);
    }
  }
}

/* --- edits -----------------------------------------------------------------
 */

static void edited(SCREEN *s) {
  daw_screen_clips_changed(s); /* the song in the new time */
}

void daw_screen_tempo_lane_toggle(SCREEN *s) {
  s->p->tempo_lane = !s->p->tempo_lane;
  snprintf(s->msg, sizeof s->msg,
           s->p->tempo_lane ? "The tempo lane: a click makes a point, a "
                              "right click ramps it (alt+T hides it)."
                            : "The tempo lane hidden (alt+T shows it).");
}

void daw_screen_tempo_ramp(SCREEN *s, int64_t tick, int on) {
  daw_screen_edit(s, on ? "Tempo ramp" : "Tempo step");
  const int ok = daw_ui_tempo_ramp(s->h, s->p, tick, on);
  daw_screen_done(s);
  if (ok) {
    edited(s);
  }
}

/* the point at column x (or one beside it), NULL none */
static const DAW_TEMPO_SEG *point_near(const SCREEN *s, int x) {
  const DAW_ARR_VIEW *v = &s->view;
  const DAW_TEMPO_SEG *g =
      daw_ui_tempo_point_at(&s->p->tempo, daw_arr_col_tick(v, x), v->zoom);
  for (int d = -1; !g && d <= 1; d += 2) {
    g = daw_ui_tempo_point_at(&s->p->tempo, daw_arr_col_tick(v, x + d),
                              v->zoom);
  }
  return g;
}

/* how far down the lane the pointer is: 0 its top, 1 its bottom */
static double pointer_y(const SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  int cw = 0, ch = 0; /* none when the terminal gives no pixel size */
  ctui_cell_px(&cw, &ch);
  const int rows = DAW_UI_TEMPO_ROWS;
  if (m->py >= 0 && ch > 0) {
    return (double)(m->py - s->tempo_row * ch) / (double)(rows * ch);
  }
  return ((double)(m->row - DAW_SCREEN_BAR_H - s->tempo_row) + 0.5) / rows;
}

/* where the pointer puts a point: half a column on, on the grid unless
 * alt (the first point stays at 0) */
static int64_t pointer_tick(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  const DAW_ARR_VIEW *v = &s->view;
  int64_t t = daw_arr_col_tick(v, m->col - s->tl_col) + v->zoom / 2;
  if (daw_screen_snaps(s, 0, m->mods)) {
    t = daw_arr_snap(s->p, daw_arr_grid(s->p, v), t, 0);
  }
  return t < 0 ? 0 : t;
}

static void lane_menu(SCREEN *s, int64_t tick, const DAW_TEMPO_SEG *at, int row,
                      int col) {
  s->n_menu_text = 0;
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  const DAW_TEMPO_SEG *g = at ? at : daw_tempo_map_point(m, tick);
  const int has_next = daw_tempo_map_next(m, g) != NULL;
  const int gi = (int)(g - m->segs); /* the ramp's items: gi * 2 + on */
  s->menu_tick = g->tick;
  CTUI_POPMENU_ITEM *it = s->menu_items;
  int n = 0;
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "&Ramp to the next point",
      .act = DAW_SCREEN_ACT_TEMPO_RAMP,
      .arg = gi * 2 + 1,
      .flags = (g->ramp ? CTUI_POPMENU_CHECKED | CTUI_POPMENU_RADIO : 0) |
               (has_next ? 0 : CTUI_POPMENU_OFF)};
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "&Step at the next point",
      .act = DAW_SCREEN_ACT_TEMPO_RAMP,
      .arg = gi * 2,
      .flags = (g->ramp ? 0 : CTUI_POPMENU_CHECKED | CTUI_POPMENU_RADIO) |
               (has_next ? 0 : CTUI_POPMENU_OFF)};
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  if (at) {
    it[n++] = (CTUI_POPMENU_ITEM){.label = "&Tempo and meter here...",
                                  .act = DAW_SCREEN_ACT_TEMPO_AT};
    if (at != m->segs) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Remove the &point",
                                    .act = DAW_SCREEN_ACT_TEMPO_DROP,
                                    .arg = (int)(at - m->segs)};
    }
  } else {
    s->menu_tick = tick;
    it[n++] = (CTUI_POPMENU_ITEM){.label = "&A point here (tempo / meter)...",
                                  .act = DAW_SCREEN_ACT_TEMPO_AT};
  }
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "&Hide the tempo lane",
                                .keys = "Alt+T",
                                .act = DAW_SCREEN_ACT_TEMPO_LANE};
  daw_screen_menu_show(s, n, row, col);
}

/* the last press: when, on which point (-1 none): a second on the same
 * point soon after is a double click */
static long long last_click;
static int64_t last_point = -1;

int daw_screen_tempo_lane_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                                int r, int col) {
  if (s->tempo_row < 0 || r < s->tempo_row ||
      r >= s->tempo_row + DAW_UI_TEMPO_ROWS) {
    return 0;
  }
  DAW_ARR_VIEW *v = &s->view;
  const int x = col - s->tl_col;
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN || m->action == CTUI_MOUSE_SCROLL) {
    /* along the timeline, either way of the wheel (the ruler's way) */
    const int y = m->action == CTUI_MOUSE_SCROLL      ? m->scroll_y
                  : m->action == CTUI_MOUSE_SCROLL_UP ? -CTUI_SCROLL_CLICK
                                                      : CTUI_SCROLL_CLICK;
    const int sx = m->action == CTUI_MOUSE_SCROLL ? m->scroll_x : 0;
    if (m->mods & CTUI_MOD_CTRL) {
      daw_arr_zoom(v, -daw_arr_wheel_clicks(&s->wheel, y), x >= 0 ? x : 0);
      daw_arr_wheel(v, &s->wheel, sx, 0);
    } else {
      daw_arr_wheel(v, &s->wheel, sx + y, 0);
    }
    return 1;
  }
  if (m->action != CTUI_MOUSE_PRESS) {
    return 1;
  }
  s->pane = PANE_ARRANGE;
  if (x < 0) {
    return 1; /* its header */
  }
  const DAW_TEMPO_SEG *at = point_near(s, x);
  if (m->button == 2) {
    lane_menu(s, pointer_tick(s, m), at, m->row + 1, m->col);
    return 1;
  }
  if (m->button != 0) {
    return 1;
  }
  const long long now = daw_screen_now_ms();
  const int twice =
      at && at->tick == last_point && now - last_click < DOUBLE_MS;
  last_click = now;
  last_point = at ? at->tick : -1;
  if (twice) {
    last_click = 0;
    if (at != s->p->tempo.segs) {
      daw_screen_edit(s, "Remove tempo point");
      daw_ui_tempo_remove(s->h, s->p, at->tick);
      daw_screen_done(s);
      edited(s);
    }
    return 1;
  }
  uint32_t lo, hi;
  daw_ui_tempo_range(s->p, &lo, &hi);
  const int fine = (m->mods & CTUI_MOD_SHIFT) != 0;
  int64_t tick;
  if (at) {
    tick = at->tick;
    daw_screen_edit(s, "Move tempo point");
  } else {
    tick = pointer_tick(s, m);
    daw_screen_edit(s, "Add tempo point");
    if (!daw_ui_tempo_add(s->h, s->p, tick,
                          daw_ui_tempo_y_bpm(pointer_y(s, m), lo, hi, fine))) {
      daw_edit_cancel(s->h);
      return 1;
    }
    edited(s);
  }
  s->cursor = tick;
  s->tl.on = 1;
  s->tl.tick = tick;
  s->tl.lo = lo;
  s->tl.hi = hi;
  ctui_pointer_shape("move");
  return 1;
}

int daw_screen_tempo_lane_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
    const int fine = (m->mods & CTUI_MOD_SHIFT) != 0;
    const int64_t to = daw_ui_tempo_move(
        s->h, s->p, s->tl.tick, pointer_tick(s, m),
        daw_ui_tempo_y_bpm(pointer_y(s, m), s->tl.lo, s->tl.hi, fine));
    if (to >= 0) {
      s->tl.tick = to;
      s->cursor = to;
      edited(s);
    }
    return 1;
  }
  if (m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
    s->tl.on = 0;
    daw_screen_done(s);
    ctui_pointer_shape("default");
  }
  return 1;
}
