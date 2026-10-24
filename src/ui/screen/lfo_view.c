#define _POSIX_C_SOURCE 200809L

/* An LFO's editor in the part under the Arrangement (the piano roll's
 * place): its cycle across, -1..1 up, the shape a braille line with its
 * points marked, a grid of sixteenths; points made, moved, bent and taken
 * out as an automation lane's (lfoedit.h). A list shape is drawn dim
 * until an edit makes it points (the shape "custom"). */

#include "screen_internal.h"

#include "ui/lfoedit.h"
#include "ui/rackmod.h"

/* what the editor's LFO is called: a matrix's source view's name, a
 * rack's modulator's ("LFO 2") */
static const char *name_of(const DAW_DEVICE *d, int v) {
  static char buf[32];
  if (d->type->role == DAW_ROLE_RACK) {
    return daw_ui_rack_mod_name(d, v, buf, sizeof buf);
  }
  return daw_ui_mod_view_name(d, v);
}

/* the device the editor shows (the selected track's, by id), NULL gone */
static DAW_DEVICE *dev(const SCREEN *s) {
  for (int i = 0; i < s->lo.n_panels; i++) {
    DAW_DEVICE *d = s->lo.panel[i].dev;
    if (d && d->id == s->lfo.dev && daw_ui_lfo_has(d, s->lfo.v)) {
      return d;
    }
  }
  return NULL;
}

void daw_screen_lfo_open(SCREEN *s, const DAW_DEVICE *d, int v) {
  if (!daw_ui_lfo_has(d, v)) {
    return;
  }
  if (s->lfo.dev != d->id || s->lfo.v != v) {
    s->lfo.cursor = 0.0;
  }
  s->lfo.dev = d->id;
  s->lfo.v = v;
  s->lfo.drag = 0;
  s->detail = DETAIL_LFO;
  s->pane = PANE_DEVICES;
  snprintf(s->msg, sizeof s->msg,
           "%s: click or Enter a point, drag it (alt: off the grid), "
           "alt+drag bends; 1-6 a shape to start from; Esc back.",
           name_of(d, v));
}

void daw_screen_lfo_open_focused(SCREEN *s) {
  DAW_DEVICE *d = daw_screen_focused(s);
  const DAW_MOD_MATRIX *m = d ? d->type->matrix : NULL;
  const uint32_t param = d && s->focus >= 0 ? s->lo.slot[s->focus].param : 0;
  /* a rack's modulator (d13): the one whose knob it is, an LFO */
  const int k =
      d && d->type->role == DAW_ROLE_RACK ? daw_rack_mod_of(param) : -1;
  if (k >= 0 && daw_ui_lfo_has(d, k)) {
    daw_screen_lfo_open(s, d, k);
    return;
  }
  const uint32_t g = m ? d->type->params[param].group : 0;
  for (uint32_t v = 0; m && v < m->n_sources; v++) {
    if (m->sources[v].group == g && daw_ui_lfo_has(d, (int)v)) {
      daw_screen_lfo_open(s, d, (int)v);
      return;
    }
  }
  snprintf(s->msg, sizeof s->msg,
           "e opens an LFO's editor: focus one of its knobs (or click its "
           "view).");
}

void daw_screen_lfo_check(SCREEN *s) {
  if (s->detail == DETAIL_LFO && !dev(s)) {
    s->detail = DETAIL_DEVICES; /* its device gone, or another track's */
    s->lfo.drag = 0;
  }
}

/* --- geometry ------------------------------------------------------------ */

/* the graph's cells: under the heading, over the ruler, right of the
 * values' labels */
typedef struct {
  int row, col, w, h;
} GRAPH;

static GRAPH graph(const SCREEN *s) {
  GRAPH g = {s->area_row + 1, s->area_col + 4, s->area_w - 5, s->area_h - 2};
  g.w = g.w < 2 ? 0 : g.w;
  g.h = g.h < 2 ? 0 : g.h;
  return g;
}

/* x (0..1) to a column of the graph and back */
static int x_col(const GRAPH *g, double x) {
  return (int)lround(x * (2 * g->w - 1)) / 2;
}

static double col_x(const GRAPH *g, int col) {
  const double x = (col - g->col + 0.5) / g->w;
  return x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
}

/* y (-1..1) to a dot row (quarter rows) and a row to y */
static int y_dot(const GRAPH *g, double y) {
  int d = (int)lround((1.0 - y) / 2.0 * (4 * g->h - 1));
  return d < 0 ? 0 : (d > 4 * g->h - 1 ? 4 * g->h - 1 : d);
}

static double row_y(const GRAPH *g, int row) {
  const double y = 1.0 - 2.0 * (row - g->row) / (g->h > 1 ? g->h - 1 : 1);
  return y < -1.0 ? -1.0 : (y > 1.0 ? 1.0 : y);
}

/* the point at the cursor: within half a grid step (a free cursor's:
 * half a column) */
static int at_cursor(const SCREEN *s, const DAW_DEVICE *d) {
  const GRAPH g = graph(s);
  const double tol = 0.5 / DAW_UI_LFO_GRID < 0.5 / (g.w ? g.w : 1)
                         ? 0.5 / (g.w ? g.w : 1)
                         : 0.5 / DAW_UI_LFO_GRID;
  return daw_ui_lfo_near(d, s->lfo.v, s->lfo.cursor, tol);
}

/* --- drawing ------------------------------------------------------------- */

void daw_screen_lfo_view(SCREEN *s, CTUI_COMPOSITOR *c) {
  DAW_DEVICE *d = dev(s);
  const GRAPH g = graph(s);
  if (!d || !g.w || !g.h || g.w * g.h > 16384) {
    return;
  }
  const int v = s->lfo.v, custom = daw_ui_lfo_custom(d, v);
  const int n = daw_ui_lfo_n(d, v), sel = at_cursor(s, d);
  /* the heading: what it is, its points, the cursor's value */
  char head[256], shape[32];
  const uint32_t sp = daw_ui_lfo_shape(d, v);
  daw_param_text(&d->type->params[sp], d->params[sp], shape, sizeof shape);
  if (custom) {
    snprintf(head, sizeof head,
             "%s  drawn: %d of %d points  grid 1/%d  at %.3f: %+.2f",
             name_of(d, v), n, daw_ui_lfo_max(d), DAW_UI_LFO_GRID,
             s->lfo.cursor, (double)daw_ui_lfo_at(d, v, s->lfo.cursor));
  } else {
    snprintf(
        head, sizeof head, "%s  %s (an edit draws it as points: %s)  grid 1/%d",
        name_of(d, v), shape,
        d->type->role == DAW_ROLE_RACK ? "drawn" : "custom", DAW_UI_LFO_GRID);
  }
  daw_screen_fill(s, c, s->area_row, s->area_col, s->area_w, " ", &s->text);
  daw_screen_put_cut(s, c, s->area_row, s->area_col + 1, head, s->area_w - 2,
                     &s->accent);
  daw_screen_put(s, c, g.row, s->area_col, "+1", &s->dim);
  daw_screen_put(s, c, g.row + (g.h - 1) / 2, s->area_col, " 0", &s->dim);
  daw_screen_put(s, c, g.row + g.h - 1, s->area_col, "-1", &s->dim);

  /* the grid: sixteenths dotted, quarters solid; the zero line */
  for (int r = 0; r < g.h; r++) {
    daw_screen_fill(s, c, g.row + r, g.col, g.w, " ", &s->text);
    for (int k = 0; k <= DAW_UI_LFO_GRID; k++) {
      daw_screen_put(s, c, g.row + r,
                     g.col + x_col(&g, (double)k / DAW_UI_LFO_GRID),
                     k % 4 ? "┊" : "│", &s->frame);
    }
  }
  if (g.h % 2) {
    daw_screen_fill(s, c, g.row + g.h / 2, g.col, g.w, "┈", &s->frame);
  }
  /* the shape: two dots across a cell, joined down to the last */
  unsigned char bits[16384];
  memset(bits, 0, (size_t)g.w * (size_t)g.h);
  int prev = -1;
  for (int x = 0; x < 2 * g.w; x++) {
    const int y = y_dot(&g, daw_ui_lfo_at(d, v, (double)x / (2 * g.w - 1)));
    const int lo = prev < 0 ? y : (prev < y ? prev + 1 : y);
    const int hi = prev < 0 ? y : (prev > y ? prev - 1 : y);
    for (int q = lo; q <= hi; q++) {
      daw_screen_dot(bits, g.w, x, q);
    }
    prev = y;
  }
  for (int r = 0; r < g.h; r++) {
    for (int x = 0; x < g.w; x++) {
      if (bits[r * g.w + x]) {
        char u[4];
        daw_screen_braille(u, bits[r * g.w + x]);
        daw_screen_put(s, c, g.row + r, g.col + x, u,
                       custom ? &s->accent : &s->dim);
      }
    }
  }
  /* its points, the one at the cursor lit */
  for (int i = 0; custom && i < n; i++) {
    float px, py, pc;
    daw_ui_lfo_point(d, v, i, &px, &py, &pc);
    daw_screen_put(s, c, g.row + y_dot(&g, py) / 4, g.col + x_col(&g, px), "◆",
                   i == sel ? &s->sel : &s->text);
  }
  /* the ruler: the quarters named, the cursor under its column */
  const int ruler = g.row + g.h;
  daw_screen_fill(s, c, ruler, s->area_col, s->area_w, " ", &s->text);
  static const char *const Q[] = {"0", "1/4", "1/2", "3/4", "1"};
  for (int k = 0; k <= 4; k++) {
    daw_screen_put(s, c, ruler, g.col + x_col(&g, k / 4.0), Q[k], &s->dim);
  }
  daw_screen_put(s, c, ruler, g.col + x_col(&g, s->lfo.cursor), "▲",
                 s->pane == PANE_DEVICES ? &s->accent : &s->dim);
}

/* --- edits --------------------------------------------------------------- */

void daw_screen_params_begin(SCREEN *s, DAW_DEVICE *d, const char *label,
                             uint64_t merge) {
  daw_edit_begin(s->h, label, merge);
  daw_edit_touch_params(s->h, d);
  const uint32_t n = d->type->n_params < DAW_SCREEN_PARAMS_OLD
                         ? d->type->n_params
                         : DAW_SCREEN_PARAMS_OLD;
  memcpy(s->params_old, d->params, n * sizeof(float));
}

void daw_screen_params_end(SCREEN *s, DAW_DEVICE *d) {
  daw_screen_done(s);
  const uint32_t n = d->type->n_params < DAW_SCREEN_PARAMS_OLD
                         ? d->type->n_params
                         : DAW_SCREEN_PARAMS_OLD;
  for (uint32_t i = 0; i < n; i++) {
    if (d->params[i] != s->params_old[i]) {
      daw_engine_param(s->e, d->id, i, d->params[i]);
    }
  }
}

/* a command on the device's parameters, its shape made the drawn one
 * first: whether that changed it */
static int begin(SCREEN *s, DAW_DEVICE *d, const char *label, uint64_t merge) {
  daw_screen_params_begin(s, d, label, merge);
  return daw_ui_lfo_make_custom(d, s->lfo.v);
}

/* done: what changed sent live */
static void end(SCREEN *s, DAW_DEVICE *d) { daw_screen_params_end(s, d); }

static uint64_t drag_key(const SCREEN *s, const DAW_DEVICE *d) {
  return (d->id * 0x9e3779b97f4a7c15u) ^ (s->gesture << 1) ^ 0x4c464f00u ^ 1;
}

/* the point at the cursor in or out (in: at the shape's value there); a
 * list shape made points first is all the first one does where one lands
 * at the cursor */
static void toggle(SCREEN *s, DAW_DEVICE *d) {
  const int made = begin(s, d, "LFO point", 0);
  const int i = at_cursor(s, d);
  if (i >= 0 && !made) {
    daw_ui_lfo_remove(d, s->lfo.v, i);
  } else if (i < 0 &&
             daw_ui_lfo_insert(d, s->lfo.v, (float)s->lfo.cursor,
                               daw_ui_lfo_at(d, s->lfo.v, s->lfo.cursor)) < 0) {
    snprintf(s->msg, sizeof s->msg, "%d points at most.", daw_ui_lfo_max(d));
  }
  end(s, d);
}

void daw_screen_lfo_shape(SCREEN *s, int shape) {
  DAW_DEVICE *d = dev(s);
  if (!d) {
    return;
  }
  begin(s, d, shape < 0 ? "Clear LFO points" : "LFO shape", 0);
  if (shape < 0) {
    daw_ui_lfo_clear(d, s->lfo.v);
  } else {
    daw_ui_lfo_from_shape(d, s->lfo.v, shape);
  }
  end(s, d);
}

int daw_screen_lfo_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  DAW_DEVICE *d = dev(s);
  if (!d) {
    return 0;
  }
  const int v = s->lfo.v;
  const int alt = (k->mods & CTUI_MOD_ALT) != 0,
            ctrl = (k->mods & CTUI_MOD_CTRL) != 0,
            shift = (k->mods & CTUI_MOD_SHIFT) != 0;
  const double step = alt ? 1.0 / 128 : 1.0 / DAW_UI_LFO_GRID;
  switch (k->type) {
  case CTUI_KEY_ESC:
    s->detail = DETAIL_DEVICES;
    return 1;
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT: {
    const int dir = k->type == CTUI_KEY_RIGHT ? 1 : -1;
    double x = s->lfo.cursor + dir * step;
    x = alt ? x : daw_ui_lfo_snap(x, DAW_UI_LFO_GRID);
    x = x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
    if (shift) { /* the point at the cursor along */
      const int i = at_cursor(s, d);
      if (i < 0) {
        return 1;
      }
      begin(s, d, "Move LFO point", 0);
      float px, py, pc;
      daw_ui_lfo_point(d, v, i, &px, &py, &pc);
      daw_ui_lfo_move(d, v, i, (float)x, py);
      daw_ui_lfo_point(d, v, i, &px, &py, &pc);
      x = px;
      end(s, d);
    }
    s->lfo.cursor = x;
    return 1;
  }
  case CTUI_KEY_HOME:
  case CTUI_KEY_END:
    s->lfo.cursor = k->type == CTUI_KEY_HOME ? 0.0 : 1.0;
    return 1;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN: {
    const int dir = k->type == CTUI_KEY_UP ? 1 : -1;
    if (ctrl) { /* the segment the cursor's in bent */
      const int i = daw_ui_lfo_segment(d, v, s->lfo.cursor);
      if (!daw_ui_lfo_custom(d, v) || i < 0) {
        return 1;
      }
      begin(s, d, "Bend LFO segment", 0);
      float px, py, pc;
      daw_ui_lfo_point(d, v, i, &px, &py, &pc);
      daw_ui_lfo_curve(d, v, i, pc + dir * 0.1f);
      end(s, d);
      return 1;
    }
    const int i = at_cursor(s, d);
    if (i < 0 || !daw_ui_lfo_custom(d, v)) {
      snprintf(s->msg, sizeof s->msg,
               "No point at the cursor: Enter adds one.");
      return 1;
    }
    begin(s, d, "Change LFO point", 0);
    float px, py, pc;
    daw_ui_lfo_point(d, v, i, &px, &py, &pc);
    daw_ui_lfo_move(d, v, i, px, py + dir * (shift ? 0.01f : 0.05f));
    end(s, d);
    return 1;
  }
  case CTUI_KEY_ENTER:
    toggle(s, d);
    return 1;
  case CTUI_KEY_DELETE:
    if (at_cursor(s, d) >= 0) {
      toggle(s, d);
    }
    return 1;
  case CTUI_KEY_TAB:
  case CTUI_KEY_BACKTAB:
    return k->type == CTUI_KEY_TAB; /* (shift+Tab: back, the screen's) */
  case CTUI_KEY_CHAR:
    if (k->ch >= '1' && k->ch <= '6' && !s->keys_on) {
      daw_screen_lfo_shape(s, k->ch - '1'); /* sine .. random */
      return 1;
    }
    return 0;
  default:
    return 0;
  }
}

/* --- the mouse ----------------------------------------------------------- */

int daw_screen_lfo_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                         int col) {
  DAW_DEVICE *d = dev(s);
  const GRAPH g = graph(s);
  if (!d || !g.w || !g.h) {
    return 0;
  }
  const int v = s->lfo.v;
  const int in =
      r >= g.row && r < g.row + g.h && col >= g.col && col < g.col + g.w;
  const int alt = (m->mods & CTUI_MOD_ALT) != 0;
  s->pane = PANE_DEVICES;
  if (!in) {
    return m->action == CTUI_MOUSE_PRESS;
  }
  const double x =
      alt ? col_x(&g, col) : daw_ui_lfo_snap(col_x(&g, col), DAW_UI_LFO_GRID);
  const int near = daw_ui_lfo_custom(d, v)
                       ? daw_ui_lfo_near(d, v, col_x(&g, col), 1.0 / g.w)
                       : -1;
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    if (near >= 0) {
      begin(s, d, "Change LFO point", 0);
      float px, py, pc;
      daw_ui_lfo_point(d, v, near, &px, &py, &pc);
      daw_ui_lfo_move(d, v, near, px,
                      py +
                          (m->action == CTUI_MOUSE_SCROLL_UP ? 0.05f : -0.05f));
      end(s, d);
    }
    return 1;
  }
  if (m->action != CTUI_MOUSE_PRESS) {
    return 0;
  }
  if (m->button == 2) {
    daw_screen_lfo_menu(s, m->row, m->col);
    return 1;
  }
  if (m->button != 0) {
    return 1;
  }
  const long long now = daw_screen_now_ms();
  s->gesture++;
  if (alt && daw_ui_lfo_custom(d, v)) {
    /* a segment bent by the drag up / down */
    const int i = daw_ui_lfo_segment(d, v, col_x(&g, col));
    if (i >= 0) {
      float px, py, pc;
      daw_ui_lfo_point(d, v, i, &px, &py, &pc);
      s->lfo.drag = 2;
      s->lfo.point = i;
      s->lfo.c0 = pc;
      s->lfo.y0 = r;
      s->lfo.cursor = px;
    }
    return 1;
  }
  if (near >= 0) {
    float px, py, pc;
    daw_ui_lfo_point(d, v, near, &px, &py, &pc);
    s->lfo.cursor = px;
    if (s->click_slot == -4 && now - s->click_ms < DOUBLE_MS) {
      begin(s, d, "Delete LFO point", 0); /* a double click: out */
      daw_ui_lfo_remove(d, v, near);
      end(s, d);
      s->click_ms = 0;
      return 1;
    }
    s->lfo.drag = 1;
    s->lfo.point = near;
  } else {
    /* a new one where pressed, dragged on */
    begin(s, d, "Add LFO point", drag_key(s, d));
    const int i = daw_ui_lfo_insert(d, v, (float)x, (float)row_y(&g, r));
    end(s, d);
    if (i < 0) {
      snprintf(s->msg, sizeof s->msg, "%d points at most.", daw_ui_lfo_max(d));
      return 1;
    }
    s->lfo.drag = 1;
    s->lfo.point = i;
    s->lfo.cursor = x;
  }
  s->click_slot = -4;
  s->click_ms = now;
  ctui_pointer_shape("move");
  return 1;
}

int daw_screen_lfo_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                        int col) {
  DAW_DEVICE *d = dev(s);
  const GRAPH g = graph(s);
  if (!d || m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
    s->lfo.drag = 0;
    s->gesture++;
    ctui_pointer_shape("default");
    return 1;
  }
  if (m->action != CTUI_MOUSE_MOTION) {
    return 1;
  }
  const int v = s->lfo.v, i = s->lfo.point;
  if (s->lfo.drag == 2) {
    begin(s, d, "Bend LFO segment", drag_key(s, d));
    daw_ui_lfo_curve(d, v, i, s->lfo.c0 + 0.1f * (float)(s->lfo.y0 - r));
    end(s, d);
    return 1;
  }
  const int alt = (m->mods & CTUI_MOD_ALT) != 0;
  const double x =
      alt ? col_x(&g, col) : daw_ui_lfo_snap(col_x(&g, col), DAW_UI_LFO_GRID);
  begin(s, d, "Move LFO point", drag_key(s, d));
  daw_ui_lfo_move(d, v, i, (float)x, (float)row_y(&g, r));
  end(s, d);
  float px, py, pc;
  daw_ui_lfo_point(d, v, i, &px, &py, &pc);
  s->lfo.cursor = px;
  return 1;
}

/* --- its menu ------------------------------------------------------------ */

void daw_screen_lfo_menu(SCREEN *s, int row, int col) {
  static const char *const SHAPE[] = {"&Sine",     "&Triangle", "Saw &up",
                                      "Saw &down", "S&quare",   "&Random"};
  static const char *const KEYS[] = {"1", "2", "3", "4", "5", "6"};
  CTUI_POPMENU_ITEM *sub = s->menu_sub[0];
  for (int k = 0; k < 6; k++) {
    sub[k] = (CTUI_POPMENU_ITEM){.label = SHAPE[k],
                                 .keys = KEYS[k],
                                 .act = DAW_SCREEN_ACT_LFO_SHAPE,
                                 .arg = k};
  }
  CTUI_POPMENU_ITEM *it = s->menu_items;
  int n = 0;
  it[n++] =
      (CTUI_POPMENU_ITEM){.label = "Start &from", .sub = sub, .sub_count = 6};
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "&Clear points", .act = DAW_SCREEN_ACT_LFO_SHAPE, .arg = -1};
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "&Back to the devices",
                                .keys = "Esc",
                                .act = DAW_SCREEN_ACT_LFO_BACK};
  s->menu.style = &s->menu_style;
  ctui_popmenu_open(&s->menu, s->menu_items, n, row, col, s->w.h, s->w.w);
}
