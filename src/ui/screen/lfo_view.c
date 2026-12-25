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
static const char *name_of(const DAW_DEVICE *device, int value) {
  static char buf[32];
  if (device->type->role == DAW_ROLE_RACK) {
    return daw_ui_rack_mod_name(device, value, buf, sizeof buf);
  }

  return daw_ui_mod_view_name(device, value);
}

/* the device the editor shows (the selected track's, by id), NULL gone */
static DAW_DEVICE *dev(const SCREEN *screen) {
  for (int i = 0; i < screen->lo.n_panels; i++) {
    DAW_DEVICE *device = screen->lo.panel[i].dev;
    if (device && device->id == screen->lfo.dev &&
        daw_ui_lfo_has(device, screen->lfo.v)) {
      return device;
    }
  }

  return NULL;
}

void daw_screen_lfo_open(SCREEN *screen, const DAW_DEVICE *device, int value) {
  if (!daw_ui_lfo_has(device, value)) {
    return;
  }

  if (screen->lfo.dev != device->id || screen->lfo.v != value) {
    screen->lfo.cursor = 0.0;
  }

  screen->lfo.dev = device->id;
  screen->lfo.v = value;
  screen->lfo.drag = 0;
  screen->detail = DETAIL_LFO;
  screen->pane = PANE_DEVICES;
  snprintf(screen->msg, sizeof screen->msg,
           "%s: click or Enter a point, drag it (alt: off the grid), "
           "alt+drag bends; 1-6 a shape to start from; Esc back.",
           name_of(device, value));
}

void daw_screen_lfo_open_focused(SCREEN *screen) {
  DAW_DEVICE *device = daw_screen_focused(screen);
  const DAW_MOD_MATRIX *matrix = device ? device->type->matrix : NULL;
  const uint32_t param =
      device && screen->focus >= 0 ? screen->lo.slot[screen->focus].param : 0;
  /* a rack's modulator (d13): the one whose knob it is, an LFO */
  const int idx = device && device->type->role == DAW_ROLE_RACK
                      ? daw_rack_mod_of(param)
                      : -1;

  if (idx >= 0 && daw_ui_lfo_has(device, idx)) {
    daw_screen_lfo_open(screen, device, idx);
    return;
  }

  const uint32_t group = matrix ? device->type->params[param].group : 0;
  for (uint32_t value = 0; matrix && value < matrix->n_sources; value++) {
    if (matrix->sources[value].group == group &&
        daw_ui_lfo_has(device, (int)value)) {
      daw_screen_lfo_open(screen, device, (int)value);
      return;
    }
  }

  snprintf(screen->msg, sizeof screen->msg,
           "e opens an LFO's editor: focus one of its knobs (or click its "
           "view).");
}

void daw_screen_lfo_check(SCREEN *screen) {
  if (screen->detail == DETAIL_LFO && !dev(screen)) {
    screen->detail = DETAIL_DEVICES; /* its device gone, or another track's */
    screen->lfo.drag = 0;
  }
}

/* --- geometry ------------------------------------------------------------ */

/* the graph's cells: under the heading, over the ruler, right of the
 * values' labels */
typedef struct {
  int row, col, w, h;
} GRAPH;

static GRAPH graph(const SCREEN *screen) {
  GRAPH graph = {screen->area_row + 1, screen->area_col + 4, screen->area_w - 5,
                 screen->area_h - 2};
  graph.w = graph.w < 2 ? 0 : graph.w;
  graph.h = graph.h < 2 ? 0 : graph.h;

  return graph;
}

/* x (0..1) to a column of the graph and back */
static int x_col(const GRAPH *graph, double x) {
  return (int)lround(x * (2 * graph->w - 1)) / 2;
}

static double col_x(const GRAPH *graph, int col) {
  const double x = (col - graph->col + 0.5) / graph->w;
  return x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
}

/* y (-1..1) to a dot row (quarter rows) and a row to y */
static int y_dot(const GRAPH *graph, double y) {
  int delta = (int)lround((1.0 - y) / 2.0 * (4 * graph->h - 1));
  return delta < 0 ? 0 : (delta > 4 * graph->h - 1 ? 4 * graph->h - 1 : delta);
}

static double row_y(const GRAPH *graph, int row) {
  const double y =
      1.0 - 2.0 * (row - graph->row) / (graph->h > 1 ? graph->h - 1 : 1);
  return y < -1.0 ? -1.0 : (y > 1.0 ? 1.0 : y);
}

/* the point at the cursor: within half a grid step (a free cursor's:
 * half a column) */
static int at_cursor(const SCREEN *screen, const DAW_DEVICE *device) {
  const GRAPH the_graph = graph(screen);
  const double tolerance =
      0.5 / DAW_UI_LFO_GRID < 0.5 / (the_graph.w ? the_graph.w : 1)
          ? 0.5 / (the_graph.w ? the_graph.w : 1)
          : 0.5 / DAW_UI_LFO_GRID;
  return daw_ui_lfo_near(device, screen->lfo.v, screen->lfo.cursor, tolerance);
}

/* --- drawing ------------------------------------------------------------- */

void daw_screen_lfo_view(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  DAW_DEVICE *device = dev(screen);
  const GRAPH the_graph = graph(screen);

  if (!device || !the_graph.w || !the_graph.h ||
      the_graph.w * the_graph.h > 16384) {
    return;
  }

  const int value = screen->lfo.v;
  const int custom = daw_ui_lfo_custom(device, value);
  const int count = daw_ui_lfo_n(device, value);
  const int sel = at_cursor(screen, device);
  /* the heading: what it is, its points, the cursor's value */
  char head[256];
  char shape[32];
  const uint32_t sp = daw_ui_lfo_shape(device, value);

  daw_param_text(&device->type->params[sp], device->params[sp], shape,
                 sizeof shape);
  if (custom) {
    snprintf(head, sizeof head,
             "%s  drawn: %d of %d points  grid 1/%d  at %.3f: %+.2f",
             name_of(device, value), count, daw_ui_lfo_max(device),
             DAW_UI_LFO_GRID, screen->lfo.cursor,
             (double)daw_ui_lfo_at(device, value, screen->lfo.cursor));
  }

  else {
    snprintf(head, sizeof head,
             "%s  %s (an edit draws it as points: %s)  grid 1/%d",
             name_of(device, value), shape,
             device->type->role == DAW_ROLE_RACK ? "drawn" : "custom",
             DAW_UI_LFO_GRID);
  }

  daw_screen_fill(screen, comp, screen->area_row, screen->area_col,
                  screen->area_w, " ", &screen->text);
  daw_screen_put_cut(screen, comp, screen->area_row, screen->area_col + 1, head,
                     screen->area_w - 2, &screen->accent);
  daw_screen_put(screen, comp, the_graph.row, screen->area_col, "+1",
                 &screen->dim);
  daw_screen_put(screen, comp, the_graph.row + (the_graph.h - 1) / 2,
                 screen->area_col, " 0", &screen->dim);
  daw_screen_put(screen, comp, the_graph.row + the_graph.h - 1,
                 screen->area_col, "-1", &screen->dim);

  /* the grid: sixteenths dotted, quarters solid; the zero line */
  for (int r = 0; r < the_graph.h; r++) {
    daw_screen_fill(screen, comp, the_graph.row + r, the_graph.col, the_graph.w,
                    " ", &screen->text);
    for (int k = 0; k <= DAW_UI_LFO_GRID; k++) {
      daw_screen_put(screen, comp, the_graph.row + r,
                     the_graph.col +
                         x_col(&the_graph, (double)k / DAW_UI_LFO_GRID),
                     k % 4 ? "┊" : "│", &screen->frame);
    }
  }

  if (the_graph.h % 2) {
    daw_screen_fill(screen, comp, the_graph.row + the_graph.h / 2,
                    the_graph.col, the_graph.w, "┈", &screen->frame);
  }

  /* the shape: two dots across a cell, joined down to the last */
  unsigned char bits[16384];
  memset(bits, 0, (size_t)the_graph.w * (size_t)the_graph.h);
  int prev = -1;

  for (int x = 0; x < 2 * the_graph.w; x++) {
    const int y =
        y_dot(&the_graph,
              daw_ui_lfo_at(device, value, (double)x / (2 * the_graph.w - 1)));
    const int lo = prev < 0 ? y : (prev < y ? prev + 1 : y);
    const int hi = prev < 0 ? y : (prev > y ? prev - 1 : y);

    for (int q = lo; q <= hi; q++) {
      daw_screen_dot(bits, the_graph.w, x, q);
    }

    prev = y;
  }

  for (int r = 0; r < the_graph.h; r++) {
    for (int x = 0; x < the_graph.w; x++) {
      if (bits[r * the_graph.w + x]) {
        char glyph[4];
        daw_screen_braille(glyph, bits[r * the_graph.w + x]);
        daw_screen_put(screen, comp, the_graph.row + r, the_graph.col + x,
                       glyph, custom ? &screen->accent : &screen->dim);
      }
    }
  }

  /* its points, the one at the cursor lit */
  for (int i = 0; custom && i < count; i++) {
    float px;
    float py;
    float percent;
    daw_ui_lfo_point(device, value, i, &px, &py, &percent);
    daw_screen_put(screen, comp, the_graph.row + y_dot(&the_graph, py) / 4,
                   the_graph.col + x_col(&the_graph, px), "◆",
                   i == sel ? &screen->sel : &screen->text);
  }

  /* the ruler: the quarters named, the cursor under its column */
  const int ruler = the_graph.row + the_graph.h;
  daw_screen_fill(screen, comp, ruler, screen->area_col, screen->area_w, " ",
                  &screen->text);
  static const char *const Q[] = {"0", "1/4", "1/2", "3/4", "1"};

  for (int k = 0; k <= 4; k++) {
    daw_screen_put(screen, comp, ruler,
                   the_graph.col + x_col(&the_graph, k / 4.0), Q[k],
                   &screen->dim);
  }

  daw_screen_put(screen, comp, ruler,
                 the_graph.col + x_col(&the_graph, screen->lfo.cursor), "▲",
                 screen->pane == PANE_DEVICES ? &screen->accent : &screen->dim);
}

/* --- edits --------------------------------------------------------------- */

void daw_screen_params_begin(SCREEN *screen, DAW_DEVICE *device,
                             const char *label, uint64_t merge) {
  daw_edit_begin(screen->h, label, merge);
  daw_edit_touch_params(screen->h, device);
  const uint32_t n_params = device->type->n_params < DAW_SCREEN_PARAMS_OLD
                                ? device->type->n_params
                                : DAW_SCREEN_PARAMS_OLD;

  memcpy(screen->params_old, device->params, n_params * sizeof(float));
}

void daw_screen_params_end(SCREEN *screen, DAW_DEVICE *device) {
  daw_screen_done(screen);
  const uint32_t n_params = device->type->n_params < DAW_SCREEN_PARAMS_OLD
                                ? device->type->n_params
                                : DAW_SCREEN_PARAMS_OLD;

  for (uint32_t i = 0; i < n_params; i++) {
    if (device->params[i] != screen->params_old[i]) {
      daw_engine_param(screen->e, device->id, i, device->params[i]);
    }
  }
}

/* a command on the device's parameters, its shape made the drawn one
 * first: whether that changed it */
static int begin(SCREEN *screen, DAW_DEVICE *device, const char *label,
                 uint64_t merge) {
  daw_screen_params_begin(screen, device, label, merge);
  return daw_ui_lfo_make_custom(device, screen->lfo.v);
}

/* done: what changed sent live */
static void end(SCREEN *screen, DAW_DEVICE *device) {
  daw_screen_params_end(screen, device);
}

static uint64_t drag_key(const SCREEN *screen, const DAW_DEVICE *device) {
  return (device->id * 0x9e3779b97f4a7c15u) ^ (screen->gesture << 1) ^
         0x4c464f00u ^ 1;
}

/* the point at the cursor in or out (in: at the shape's value there); a
 * list shape made points first is all the first one does where one lands
 * at the cursor */
static void toggle(SCREEN *screen, DAW_DEVICE *device) {
  const int made = begin(screen, device, "LFO point", 0);
  const int i = at_cursor(screen, device);

  if (i >= 0 && !made) {
    daw_ui_lfo_remove(device, screen->lfo.v, i);
  }

  else if (i < 0 &&
           daw_ui_lfo_insert(
               device, screen->lfo.v, (float)screen->lfo.cursor,
               daw_ui_lfo_at(device, screen->lfo.v, screen->lfo.cursor)) < 0) {
    snprintf(screen->msg, sizeof screen->msg, "%d points at most.",
             daw_ui_lfo_max(device));
  }

  end(screen, device);
}

void daw_screen_lfo_shape(SCREEN *screen, int shape) {
  DAW_DEVICE *device = dev(screen);
  if (!device) {
    return;
  }

  begin(screen, device, shape < 0 ? "Clear LFO points" : "LFO shape", 0);
  if (shape < 0) {
    daw_ui_lfo_clear(device, screen->lfo.v);
  }

  else {
    daw_ui_lfo_from_shape(device, screen->lfo.v, shape);
  }

  end(screen, device);
}

int daw_screen_lfo_key(SCREEN *screen,
                       const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  DAW_DEVICE *device = dev(screen);
  if (!device) {
    return 0;
  }

  const int value = screen->lfo.v;
  const int alt = (keypress->mods & CTUI_MOD_ALT) != 0;
  const int ctrl = (keypress->mods & CTUI_MOD_CTRL) != 0;
  const int shift = (keypress->mods & CTUI_MOD_SHIFT) != 0;
  const double step = alt ? 1.0 / 128 : 1.0 / DAW_UI_LFO_GRID;

  switch (keypress->type) {
  case CTUI_KEY_ESC:
    screen->detail = DETAIL_DEVICES;
    return 1;
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT: {
    const int dir = keypress->type == CTUI_KEY_RIGHT ? 1 : -1;
    double x = screen->lfo.cursor + dir * step;

    x = alt ? x : daw_ui_lfo_snap(x, DAW_UI_LFO_GRID);
    x = x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);

    if (shift) {
      /* the point at the cursor along */
      const int i = at_cursor(screen, device);
      if (i < 0) {
        return 1;
      }

      begin(screen, device, "Move LFO point", 0);
      float px;
      float py;
      float percent;
      daw_ui_lfo_point(device, value, i, &px, &py, &percent);
      daw_ui_lfo_move(device, value, i, (float)x, py);
      daw_ui_lfo_point(device, value, i, &px, &py, &percent);
      x = px;
      end(screen, device);
    }

    screen->lfo.cursor = x;
    return 1;
  }

  case CTUI_KEY_HOME:
  case CTUI_KEY_END:
    screen->lfo.cursor = keypress->type == CTUI_KEY_HOME ? 0.0 : 1.0;
    return 1;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN: {
    const int dir = keypress->type == CTUI_KEY_UP ? 1 : -1;
    if (ctrl) {
      /* the segment the cursor's in bent */
      const int i = daw_ui_lfo_segment(device, value, screen->lfo.cursor);
      if (!daw_ui_lfo_custom(device, value) || i < 0) {
        return 1;
      }

      begin(screen, device, "Bend LFO segment", 0);
      float px;
      float py;
      float percent;
      daw_ui_lfo_point(device, value, i, &px, &py, &percent);
      daw_ui_lfo_curve(device, value, i, percent + dir * 0.1f);
      end(screen, device);

      return 1;
    }

    const int i = at_cursor(screen, device);
    if (i < 0 || !daw_ui_lfo_custom(device, value)) {
      snprintf(screen->msg, sizeof screen->msg,
               "No point at the cursor: Enter adds one.");
      return 1;
    }

    begin(screen, device, "Change LFO point", 0);
    float px;
    float py;
    float percent;
    daw_ui_lfo_point(device, value, i, &px, &py, &percent);
    daw_ui_lfo_move(device, value, i, px, py + dir * (shift ? 0.01f : 0.05f));
    end(screen, device);

    return 1;
  }

  case CTUI_KEY_ENTER:
    toggle(screen, device);
    return 1;
  case CTUI_KEY_DELETE:
    if (at_cursor(screen, device) >= 0) {
      toggle(screen, device);
    }

    return 1;
  case CTUI_KEY_TAB:
  case CTUI_KEY_BACKTAB:
    return keypress->type == CTUI_KEY_TAB; /* (shift+Tab: back, the screen's) */
  case CTUI_KEY_CHAR:
    if (keypress->ch >= '1' && keypress->ch <= '6' && !screen->keys_on) {
      daw_screen_lfo_shape(screen, keypress->ch - '1'); /* sine .. random */
      return 1;
    }

    return 0;
  default:
    return 0;
  }
}

/* --- the mouse ----------------------------------------------------------- */

int daw_screen_lfo_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                         int row, int col) {
  DAW_DEVICE *device = dev(screen);
  const GRAPH the_graph = graph(screen);

  if (!device || !the_graph.w || !the_graph.h) {
    return 0;
  }

  const int value = screen->lfo.v;
  const int in = row >= the_graph.row && row < the_graph.row + the_graph.h &&
                 col >= the_graph.col && col < the_graph.col + the_graph.w;
  const int alt = (mouse->mods & CTUI_MOD_ALT) != 0;

  screen->pane = PANE_DEVICES;
  if (!in) {
    return mouse->action == CTUI_MOUSE_PRESS;
  }

  const double x =
      alt ? col_x(&the_graph, col)
          : daw_ui_lfo_snap(col_x(&the_graph, col), DAW_UI_LFO_GRID);
  const int near = daw_ui_lfo_custom(device, value)
                       ? daw_ui_lfo_near(device, value, col_x(&the_graph, col),
                                         1.0 / the_graph.w)
                       : -1;

  if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
      mouse->action == CTUI_MOUSE_SCROLL_DOWN) {
    if (near >= 0) {
      begin(screen, device, "Change LFO point", 0);
      float px;
      float py;
      float percent;
      daw_ui_lfo_point(device, value, near, &px, &py, &percent);
      daw_ui_lfo_move(
          device, value, near, px,
          py + (mouse->action == CTUI_MOUSE_SCROLL_UP ? 0.05f : -0.05f));
      end(screen, device);
    }

    return 1;
  }

  if (mouse->action != CTUI_MOUSE_PRESS) {
    return 0;
  }

  if (mouse->button == 2) {
    daw_screen_lfo_menu(screen, mouse->row, mouse->col);
    return 1;
  }

  if (mouse->button != 0) {
    return 1;
  }

  const long long now = daw_screen_now_ms();
  screen->gesture++;

  if (alt && daw_ui_lfo_custom(device, value)) {
    /* a segment bent by the drag up / down */
    const int i = daw_ui_lfo_segment(device, value, col_x(&the_graph, col));
    if (i >= 0) {
      float px;
      float py;
      float percent;
      daw_ui_lfo_point(device, value, i, &px, &py, &percent);
      screen->lfo.drag = 2;
      screen->lfo.point = i;
      screen->lfo.c0 = percent;
      screen->lfo.y0 = row;
      screen->lfo.cursor = px;
    }

    return 1;
  }

  if (near >= 0) {
    float px;
    float py;
    float percent;
    daw_ui_lfo_point(device, value, near, &px, &py, &percent);
    screen->lfo.cursor = px;

    if (screen->click_slot == -4 && now - screen->click_ms < DOUBLE_MS) {
      begin(screen, device, "Delete LFO point", 0); /* a double click: out */
      daw_ui_lfo_remove(device, value, near);
      end(screen, device);
      screen->click_ms = 0;

      return 1;
    }

    screen->lfo.drag = 1;
    screen->lfo.point = near;
  }

  else {
    /* a new one where pressed, dragged on */
    begin(screen, device, "Add LFO point", drag_key(screen, device));
    const int i = daw_ui_lfo_insert(device, value, (float)x,
                                    (float)row_y(&the_graph, row));

    end(screen, device);
    if (i < 0) {
      snprintf(screen->msg, sizeof screen->msg, "%d points at most.",
               daw_ui_lfo_max(device));
      return 1;
    }

    screen->lfo.drag = 1;
    screen->lfo.point = i;
    screen->lfo.cursor = x;
  }

  screen->click_slot = -4;
  screen->click_ms = now;
  ctui_pointer_shape("move");

  return 1;
}

int daw_screen_lfo_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                        int row, int col) {
  DAW_DEVICE *device = dev(screen);
  const GRAPH the_graph = graph(screen);

  if (!device || mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0) {
    screen->lfo.drag = 0;
    screen->gesture++;
    ctui_pointer_shape("default");

    return 1;
  }

  if (mouse->action != CTUI_MOUSE_MOTION) {
    return 1;
  }

  const int value = screen->lfo.v;
  const int i = screen->lfo.point;

  if (screen->lfo.drag == 2) {
    begin(screen, device, "Bend LFO segment", drag_key(screen, device));
    daw_ui_lfo_curve(device, value, i,
                     screen->lfo.c0 + 0.1f * (float)(screen->lfo.y0 - row));
    end(screen, device);

    return 1;
  }

  const int alt = (mouse->mods & CTUI_MOD_ALT) != 0;
  const double x =
      alt ? col_x(&the_graph, col)
          : daw_ui_lfo_snap(col_x(&the_graph, col), DAW_UI_LFO_GRID);

  begin(screen, device, "Move LFO point", drag_key(screen, device));
  daw_ui_lfo_move(device, value, i, (float)x, (float)row_y(&the_graph, row));
  end(screen, device);
  float px;
  float py;
  float percent;
  daw_ui_lfo_point(device, value, i, &px, &py, &percent);
  screen->lfo.cursor = px;

  return 1;
}

/* --- its menu ------------------------------------------------------------ */

void daw_screen_lfo_menu(SCREEN *screen, int row, int col) {
  static const char *const SHAPE[] = {"&Sine",     "&Triangle", "Saw &up",
                                      "Saw &down", "S&quare",   "&Random"};
  static const char *const KEYS[] = {"1", "2", "3", "4", "5", "6"};
  CTUI_POPMENU_ITEM *sub = screen->menu_sub[0];

  for (int k = 0; k < 6; k++) {
    sub[k] = (CTUI_POPMENU_ITEM){.label = SHAPE[k],
                                 .keys = KEYS[k],
                                 .act = DAW_SCREEN_ACT_LFO_SHAPE,
                                 .arg = k};
  }

  CTUI_POPMENU_ITEM *items = screen->menu_items;
  int count = 0;

  items[count++] =
      (CTUI_POPMENU_ITEM){.label = "Start &from", .sub = sub, .sub_count = 6};
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "&Clear points", .act = DAW_SCREEN_ACT_LFO_SHAPE, .arg = -1};
  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  items[count++] = (CTUI_POPMENU_ITEM){.label = "&Back to the devices",
                                       .keys = "Esc",
                                       .act = DAW_SCREEN_ACT_LFO_BACK};
  daw_screen_menu_show(screen, count, row, col);
}
