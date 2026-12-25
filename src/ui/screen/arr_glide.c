/* The Arrangement gliding (ctui-wm's notes/mouse.md, s6): the view (a
 * key, the wheel, a scrollbar, the playhead followed) jumps as ever, and
 * the screen draws it from a position easing after it, in pixels, on
 * ctui's scroll layers -- the lanes both ways, their headers down, the
 * ruler and the tempo lane across. While it moves the frame is drawn from
 * the view at that position (whole rows and columns, daw_arr_view_at())
 * a row and a column wider, and the edge past each part moved into its
 * layer's spill: the row and the column coming in as it's drawn up and
 * left by the rest. Settled, it's the view itself, no layers: the frame
 * as ever. Where the screen draws no layers (a terminal) nothing glides.
 * A press lands it first, so what a click hits is what's there. The
 * devices' row glides the same way across: its columns (s->scroll) eased,
 * the area a column wider while it's drawn, one layer over it above its
 * scrollbar. A wheel's rest short of a row shows as pixels too, until it
 * rounds off. The piano roll glides both ways as the Arrangement does
 * (the notes, the keyboard down, the ruler and the panel across), and
 * the lists the DAW draws itself down, on ctui's CTUI_GLIDE as its
 * tables (daw_screen_list_glide()). */

#include "screen_internal.h"

#include <math.h>

/* the wheel's rest short of a row onto the nearest: the view a row on
 * past half of one */
static void rest_round(SCREEN *screen) {
  const int rows = screen->wheel.rows;
  screen->view.top += rows >= DAW_ARR_CLICK / 2    ? 1
                      : rows <= -DAW_ARR_CLICK / 2 ? -1
                                                   : 0;
  screen->view.top = screen->view.top < 0 ? 0 : screen->view.top;
  screen->wheel.rows = 0;
}

void daw_screen_glide_step(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  const DAW_ARR_VIEW *view = &screen->view;
  int cell_w = 0;
  int ch = 0;
  const int was = screen->glide.moving; /* moving at the last frame */

  screen->glide.moving = 0;
  screen->glide.live = 0;
  screen->glide.dx = screen->glide.dy = 0;
  screen->glide.shown = *view;

  if (!comp->layers || screen->mixer || screen->lane_rows <= 0 ||
      screen->tl_w <= 0 || view->zoom <= 0 ||
      ctui_drawn_cell_px(&cell_w, &ch) != 0 || cell_w <= 0 || ch <= 0) {
    screen->glide.on = 0;
    return;
  }

  const uint64_t now = ctui_glide_now();
  /* a wheel's rest: drawn as its share of a row, rounded off once the
   * wheel's still */
  const uint64_t rest_ns = (uint64_t)DAW_SCREEN_REST_MS * 1000000u;

  if (screen->wheel.rows && now - screen->wheel_at >= rest_ns) {
    rest_round(screen);
  }

  const int rest = screen->wheel.rows;
  const double tx = (double)view->left * cell_w / (double)view->zoom;
  const double ty = (double)view->top * ch + (double)rest * ch / DAW_ARR_CLICK;

  /* two pages or more away, or measured otherwise: there at once */
  if (!screen->glide.on || screen->glide.land ||
      screen->glide.zoom != view->zoom || screen->glide.cw != cell_w ||
      screen->glide.ch != ch || screen->glide.lane_h != view->lane_h ||
      fabs(tx - screen->glide.x) > 2.0 * screen->tl_w * cell_w ||
      fabs(ty - screen->glide.y) > 2.0 * screen->lane_rows * ch) {
    screen->glide.x = tx;
    screen->glide.y = ty;
    screen->glide.on = 1;
    screen->glide.land = 0;
    screen->glide.zoom = view->zoom;
    screen->glide.cw = cell_w;
    screen->glide.ch = ch;
    screen->glide.lane_h = view->lane_h;
    screen->glide.at_ns = now;

    if (!rest) {
      return;
    }
  }

  /* starting now: from this frame as it was, not from the last one drawn */
  const uint64_t dt =
      was && now > screen->glide.at_ns ? now - screen->glide.at_ns : 0;
  screen->glide.at_ns = now;
  screen->glide.x = ctui_glide_ease(screen->glide.x, tx, dt);
  screen->glide.y = ctui_glide_ease(screen->glide.y, ty, dt);
  const int there = screen->glide.x == tx && screen->glide.y == ty;

  if (there && !rest) {
    return;
  }

  daw_arr_view_at(view, screen->glide.x, screen->glide.y, cell_w, ch,
                  &screen->glide.shown, &screen->glide.dx, &screen->glide.dy);
  screen->glide.live = 1;

  if (!there) {
    screen->glide.moving = 1;
    ctui_timer_frame(CTUI_GLIDE_STEP_MS);
  }

  else {
    /* still, short of a row: a frame when it's to round off */
    const uint64_t left = screen->wheel_at + rest_ns - now;
    ctui_timer_frame((int)(left / 1000000u) + 1);
  }
}

void daw_screen_glide_land(SCREEN *screen) {
  if (screen->glide.on && screen->wheel.rows) {
    rest_round(screen); /* what's hit is the row mostly shown */
  }

  screen->glide.land = 1;
  screen->cglide.land = 1;
  screen->rglide.land = 1;
  screen->list_land++;
}

void daw_screen_glide_begin(SCREEN *screen) {
  if (!screen->glide.live || screen->glide.ext) {
    return;
  }

  screen->glide.keep = screen->view;
  screen->view = screen->glide.shown;
  screen->lane_rows++;
  screen->tl_w++;
  screen->glide.ext = 1;
}

void daw_screen_glide_end(SCREEN *screen) {
  if (!screen->glide.ext) {
    return;
  }

  screen->view = screen->glide.keep;
  screen->lane_rows--;
  screen->tl_w--;
  screen->glide.ext = 0;
}

int daw_screen_glide_spill_row(const SCREEN *screen, int row) {
  return screen->glide.ext && row == screen->lane_row + screen->lane_rows - 1;
}

int daw_screen_glide_spill_col(const SCREEN *screen, int row, int col) {
  if (screen->glide.ext && col == screen->tl_col + screen->tl_w - 1 &&
      row >= screen->ruler_row && row < screen->lane_row + screen->lane_rows) {
    return 1; /* the lanes' and the ruler's layers' */
  }

  /* the devices' layer's, above the scrollbar (chain_view.c's rows) */
  const int h = screen->area_h > 1 && screen->lo.w > screen->area_w - 1
                    ? screen->area_h - 1
                    : screen->area_h;
  return screen->cglide.ext && col == screen->area_col + screen->area_w - 1 &&
         row >= screen->area_row && row < screen->area_row + h;
}

void daw_screen_chain_glide_step(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  int cell_w = 0;
  int ch = 0;
  const int was = screen->cglide.live;

  screen->cglide.live = 0;
  screen->cglide.dx = 0;
  screen->cglide.shown = screen->scroll;

  if (!comp->layers || screen->area_w <= 0 || screen->area_h <= 0 ||
      ctui_drawn_cell_px(&cell_w, &ch) != 0 || cell_w <= 0) {
    screen->cglide.on = 0;
    return;
  }

  const double tx = (double)screen->scroll * cell_w;
  const uint64_t now = ctui_glide_now();

  if (!screen->cglide.on || screen->cglide.land ||
      screen->cglide.cw != cell_w || screen->cglide.track != screen->track ||
      fabs(tx - screen->cglide.x) > 2.0 * screen->area_w * cell_w) {
    screen->cglide.x = tx;
    screen->cglide.on = 1;
    screen->cglide.land = 0;
    screen->cglide.cw = cell_w;
    screen->cglide.track = screen->track;
    screen->cglide.at_ns = now;

    return;
  }

  const uint64_t dt =
      was && now > screen->cglide.at_ns ? now - screen->cglide.at_ns : 0;
  screen->cglide.at_ns = now;
  screen->cglide.x = ctui_glide_ease(screen->cglide.x, tx, dt);

  if (screen->cglide.x == tx) {
    return;
  }

  const double col = floor(screen->cglide.x / cell_w);
  screen->cglide.shown = col < 0.0 ? 0 : (int)col;
  const int dx = col < 0.0 ? 0 : (int)(screen->cglide.x - col * cell_w);

  screen->cglide.dx = dx >= cell_w ? cell_w - 1 : dx;
  screen->cglide.live = 1;
  ctui_timer_frame(CTUI_GLIDE_STEP_MS);
}

void daw_screen_chain_glide_begin(SCREEN *screen) {
  if (!screen->cglide.live || screen->cglide.ext) {
    return;
  }

  screen->cglide.keep = screen->scroll;
  screen->scroll = screen->cglide.shown;
  screen->area_w++;
  screen->cglide.ext = 1;
}

void daw_screen_chain_glide_end(SCREEN *screen) {
  if (!screen->cglide.ext) {
    return;
  }

  screen->scroll = screen->cglide.keep;
  screen->area_w--;
  screen->cglide.ext = 0;
}

/* the compositor's cell at the screen's (row, col), NULL off it */
static CTUI_CELL *cell_at(const SCREEN *screen, CTUI_COMPOSITOR *comp, int row,
                          int col) {
  const int r = screen->w.y + row;
  const int idx = screen->w.x + col;
  return r >= 0 && r < comp->rows && idx >= 0 && idx < comp->cols
             ? &comp->cells[(size_t)r * (size_t)comp->cols + (size_t)idx]
             : NULL;
}

/* the cell at the screen's (row, col) into layer i's spill cell (r, `idx`)
 * (-1: no layer, it just goes), blank where it was: what's there is drawn
 * after it */
static void spill(const SCREEN *screen, CTUI_COMPOSITOR *comp, int i, int row,
                  int col, int r, int idx) {
  CTUI_CELL *from = cell_at(screen, comp, row, col);
  if (!from) {
    return;
  }

  CTUI_CELL *to = i >= 0 ? ctui_compositor_layer_cell(comp, i, r, idx) : NULL;
  if (to) {
    *to = *from;
  }

  memset(from, 0, sizeof *from);
  from->ch = ' ';
  from->fg = CTUI_COLOR_DEFAULT;
  from->bg = CTUI_COLOR_DEFAULT;
}

/* a layer over rows x cols of the screen from (row, col), the row under
 * it (with_row) and the column right of it (with_col) into its spill,
 * drawn dx, dy px left and up */
static void layer(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                  int rows, int cols, int with_row, int with_col, int dx,
                  int dy) {
  const int i = ctui_compositor_layer(comp, screen->w.y + row,
                                      screen->w.x + col, rows, cols);
  for (int k = 0; with_row && k <= cols; k++) {
    if (k < cols || with_col) {
      spill(screen, comp, i, row + rows, col + k, rows, k);
    }
  }

  for (int r = 0; with_col && r < rows; r++) {
    spill(screen, comp, i, row + r, col + cols, r, cols);
  }

  if (i >= 0) {
    ctui_compositor_layer_offset(comp, i, dx, dy);
  }
}

void daw_screen_chain_glide_layer(SCREEN *screen, CTUI_COMPOSITOR *comp,
                                  int rows) {
  if (screen->cglide.live && rows > 0) {
    layer(screen, comp, screen->area_row, screen->area_col, rows,
          screen->area_w, 0, 1, screen->cglide.dx, 0);
  }
}

void daw_screen_glide_layers(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  if (!screen->glide.live) {
    return;
  }

  const int dx = screen->glide.dx;
  const int dy = screen->glide.dy;

  layer(screen, comp, screen->lane_row, screen->tl_col, screen->lane_rows,
        screen->tl_w, 1, 1, dx, dy);
  layer(screen, comp, screen->lane_row, daw_screen_left(screen),
        screen->lane_rows, TRACKS_W, 1, 0, 0, dy);

  if (screen->lane_row > screen->ruler_row) {
    layer(screen, comp, screen->ruler_row, screen->tl_col,
          screen->lane_row - screen->ruler_row, screen->tl_w, 0, 1, dx, 0);
  }
}

void daw_screen_roll_glide_step(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  const DAW_ROLL_VIEW *view = &screen->roll;
  int cell_w = 0;
  int ch = 0;
  const int was = screen->rglide.live;

  screen->rglide.live = 0;
  screen->rglide.dx = screen->rglide.dy = 0;
  screen->rglide.shown = *view;

  if (!comp->layers || !screen->roll_clip || view->time.zoom <= 0 ||
      daw_screen_roll_rows(screen) <= 0 || daw_screen_roll_w(screen) <= 0 ||
      ctui_drawn_cell_px(&cell_w, &ch) != 0 || cell_w <= 0 || ch <= 0) {
    screen->rglide.on = 0;
    return;
  }

  const double tx = (double)view->time.left * cell_w / (double)view->time.zoom;
  const double ty = (double)(127 - view->top) * ch;
  const uint64_t now = ctui_glide_now();

  if (!screen->rglide.on || screen->rglide.land ||
      screen->rglide.clip != screen->roll_clip ||
      screen->rglide.zoom != view->time.zoom || screen->rglide.cw != cell_w ||
      screen->rglide.ch != ch ||
      fabs(tx - screen->rglide.x) > 2.0 * daw_screen_roll_w(screen) * cell_w ||
      fabs(ty - screen->rglide.y) > 2.0 * daw_screen_roll_rows(screen) * ch) {
    screen->rglide.x = tx;
    screen->rglide.y = ty;
    screen->rglide.on = 1;
    screen->rglide.land = 0;
    screen->rglide.clip = screen->roll_clip;
    screen->rglide.zoom = view->time.zoom;
    screen->rglide.cw = cell_w;
    screen->rglide.ch = ch;
    screen->rglide.at_ns = now;

    return;
  }

  const uint64_t dt =
      was && now > screen->rglide.at_ns ? now - screen->rglide.at_ns : 0;
  screen->rglide.at_ns = now;
  screen->rglide.x = ctui_glide_ease(screen->rglide.x, tx, dt);
  screen->rglide.y = ctui_glide_ease(screen->rglide.y, ty, dt);

  if (screen->rglide.x == tx && screen->rglide.y == ty) {
    return;
  }

  /* the Arrangement's walk: the rows down from 127 as its top */
  DAW_ARR_VIEW other_view = view->time;
  DAW_ARR_VIEW out;

  other_view.top = 127 - view->top;
  daw_arr_view_at(&other_view, screen->rglide.x, screen->rglide.y, cell_w, ch,
                  &out, &screen->rglide.dx, &screen->rglide.dy);
  screen->rglide.shown.time.left = out.left;
  screen->rglide.shown.top = 127 - out.top;
  screen->rglide.live = 1;
  ctui_timer_frame(CTUI_GLIDE_STEP_MS);
}

void daw_screen_roll_glide_begin(SCREEN *screen) {
  if (!screen->rglide.live || screen->rglide.ext) {
    return;
  }

  screen->rglide.keep = screen->roll;
  screen->roll = screen->rglide.shown;
  screen->area_w++;
  screen->rglide.ext = 1;
}

void daw_screen_roll_glide_end(SCREEN *screen) {
  if (!screen->rglide.ext) {
    return;
  }

  screen->roll = screen->rglide.keep;
  screen->area_w--;
  screen->rglide.ext = 0;
}

void daw_screen_roll_glide_layers(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  if (!screen->rglide.ext) {
    return;
  }

  const int rows = daw_screen_roll_rows(screen);
  const int w = daw_screen_roll_w(screen) - 1;
  const int x0 = daw_screen_roll_col(screen);
  const int dx = screen->rglide.dx;
  const int dy = screen->rglide.dy;

  layer(screen, comp, screen->area_row + 1, x0, rows, w, 1, 1, dx,
        dy); /* the notes */
  layer(screen, comp, screen->area_row + 1, screen->area_col, rows,
        DAW_ROLL_KEYS_W + 1, 1, 0, 0, dy); /* the keyboard */
  layer(screen, comp, screen->area_row, x0, 1, w, 0, 1, dx, 0); /* the ruler */
}

void daw_screen_roll_glide_panel(SCREEN *screen, CTUI_COMPOSITOR *comp, int y,
                                 int h) {
  if (screen->rglide.ext && h > 0) {
    layer(screen, comp, y, daw_screen_roll_col(screen), h,
          daw_screen_roll_w(screen) - 1, 0, 1, screen->rglide.dx, 0);
  }
}

int daw_screen_list_glide(SCREEN *screen, CTUI_COMPOSITOR *comp,
                          DAW_SCREEN_LGLIDE *glide, int scroll, int row,
                          int col, int rows, int cols, int count, int *first) {
  int cell_w = 0;
  int ch = 0;

  *first = scroll;
  glide->live = 0;
  glide->dy = 0;
  const int on = comp->layers && rows > 0 && cols > 0 &&
                 cols <= DAW_SCREEN_LIST_W &&
                 ctui_drawn_cell_px(&cell_w, &ch) == 0 && ch > 0;

  if (!on || count != glide->n || glide->land != screen->list_land) {
    ctui_glide_reset(&glide->g);
    glide->n = count;
    glide->land = screen->list_land;
  }

  if (!on) {
    return rows;
  }

  int at = scroll;
  int dy = 0;

  ctui_glide_follow(&glide->g, scroll, ch, rows, &at, &dy);
  if (at == scroll && !dy) {
    return rows;
  }

  for (int k = 0; k < cols; k++) {
    const CTUI_CELL *cell = cell_at(screen, comp, row + rows, col + k);
    if (!cell) {
      return rows; /* no row under it on the screen: whole rows */
    }

    glide->under[k] = *cell;
  }

  *first = at;
  glide->dy = dy;
  glide->live = 1;
  glide->row = row;
  glide->col = col;
  glide->rows = rows;
  glide->cols = cols;

  return rows + 1;
}

void daw_screen_list_layer(SCREEN *screen, CTUI_COMPOSITOR *comp,
                           const DAW_SCREEN_LGLIDE *glide) {
  if (!glide->live) {
    return;
  }

  layer(screen, comp, glide->row, glide->col, glide->rows, glide->cols, 1, 0, 0,
        glide->dy);
  for (int k = 0; k < glide->cols; k++) {
    CTUI_CELL *cell =
        cell_at(screen, comp, glide->row + glide->rows, glide->col + k);
    if (cell) {
      *cell = glide->under[k];
    }
  }
}
