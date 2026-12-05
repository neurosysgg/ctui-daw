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
 * scrollbar. */

#include "screen_internal.h"

#include <math.h>

void daw_screen_glide_step(SCREEN *s, CTUI_COMPOSITOR *c) {
  const DAW_ARR_VIEW *v = &s->view;
  int cw = 0, ch = 0;
  const int was = s->glide.live; /* moving at the last frame */
  s->glide.live = 0;
  s->glide.dx = s->glide.dy = 0;
  s->glide.shown = *v;
  if (!c->layers || s->mixer || s->lane_rows <= 0 || s->tl_w <= 0 ||
      v->zoom <= 0 || ctui_drawn_cell_px(&cw, &ch) != 0 || cw <= 0 || ch <= 0) {
    s->glide.on = 0;
    return;
  }
  const double tx = (double)v->left * cw / (double)v->zoom;
  const double ty = (double)v->top * ch;
  const uint64_t now = ctui_glide_now();
  /* two pages or more away, or measured otherwise: there at once */
  if (!s->glide.on || s->glide.land || s->glide.zoom != v->zoom ||
      s->glide.cw != cw || s->glide.ch != ch || s->glide.lane_h != v->lane_h ||
      fabs(tx - s->glide.x) > 2.0 * s->tl_w * cw ||
      fabs(ty - s->glide.y) > 2.0 * s->lane_rows * ch) {
    s->glide.x = tx;
    s->glide.y = ty;
    s->glide.on = 1;
    s->glide.land = 0;
    s->glide.zoom = v->zoom;
    s->glide.cw = cw;
    s->glide.ch = ch;
    s->glide.lane_h = v->lane_h;
    s->glide.at_ns = now;
    return;
  }
  /* starting now: from this frame as it was, not from the last one drawn */
  const uint64_t dt = was && now > s->glide.at_ns ? now - s->glide.at_ns : 0;
  s->glide.at_ns = now;
  s->glide.x = ctui_glide_ease(s->glide.x, tx, dt);
  s->glide.y = ctui_glide_ease(s->glide.y, ty, dt);
  if (s->glide.x == tx && s->glide.y == ty) {
    return;
  }
  daw_arr_view_at(v, s->glide.x, s->glide.y, cw, ch, &s->glide.shown,
                  &s->glide.dx, &s->glide.dy);
  s->glide.live = 1;
  ctui_timer_frame(CTUI_GLIDE_STEP_MS);
}

void daw_screen_glide_land(SCREEN *s) {
  s->glide.land = 1;
  s->cglide.land = 1;
}

void daw_screen_glide_begin(SCREEN *s) {
  if (!s->glide.live || s->glide.ext) {
    return;
  }
  s->glide.keep = s->view;
  s->view = s->glide.shown;
  s->lane_rows++;
  s->tl_w++;
  s->glide.ext = 1;
}

void daw_screen_glide_end(SCREEN *s) {
  if (!s->glide.ext) {
    return;
  }
  s->view = s->glide.keep;
  s->lane_rows--;
  s->tl_w--;
  s->glide.ext = 0;
}

int daw_screen_glide_spill_row(const SCREEN *s, int row) {
  return s->glide.ext && row == s->lane_row + s->lane_rows - 1;
}

int daw_screen_glide_spill_col(const SCREEN *s, int row, int col) {
  return s->cglide.ext && col == s->area_col + s->area_w - 1 &&
         row >= s->area_row && row < s->area_row + s->area_h;
}

void daw_screen_chain_glide_step(SCREEN *s, CTUI_COMPOSITOR *c) {
  int cw = 0, ch = 0;
  const int was = s->cglide.live;
  s->cglide.live = 0;
  s->cglide.dx = 0;
  s->cglide.shown = s->scroll;
  if (!c->layers || s->area_w <= 0 || s->area_h <= 0 ||
      ctui_drawn_cell_px(&cw, &ch) != 0 || cw <= 0) {
    s->cglide.on = 0;
    return;
  }
  const double tx = (double)s->scroll * cw;
  const uint64_t now = ctui_glide_now();
  if (!s->cglide.on || s->cglide.land || s->cglide.cw != cw ||
      s->cglide.track != s->track ||
      fabs(tx - s->cglide.x) > 2.0 * s->area_w * cw) {
    s->cglide.x = tx;
    s->cglide.on = 1;
    s->cglide.land = 0;
    s->cglide.cw = cw;
    s->cglide.track = s->track;
    s->cglide.at_ns = now;
    return;
  }
  const uint64_t dt = was && now > s->cglide.at_ns ? now - s->cglide.at_ns : 0;
  s->cglide.at_ns = now;
  s->cglide.x = ctui_glide_ease(s->cglide.x, tx, dt);
  if (s->cglide.x == tx) {
    return;
  }
  const double col = floor(s->cglide.x / cw);
  s->cglide.shown = col < 0.0 ? 0 : (int)col;
  const int dx = col < 0.0 ? 0 : (int)(s->cglide.x - col * cw);
  s->cglide.dx = dx >= cw ? cw - 1 : dx;
  s->cglide.live = 1;
  ctui_timer_frame(CTUI_GLIDE_STEP_MS);
}

void daw_screen_chain_glide_begin(SCREEN *s) {
  if (!s->cglide.live || s->cglide.ext) {
    return;
  }
  s->cglide.keep = s->scroll;
  s->scroll = s->cglide.shown;
  s->area_w++;
  s->cglide.ext = 1;
}

void daw_screen_chain_glide_end(SCREEN *s) {
  if (!s->cglide.ext) {
    return;
  }
  s->scroll = s->cglide.keep;
  s->area_w--;
  s->cglide.ext = 0;
}

/* the compositor's cell at the screen's (row, col), NULL off it */
static CTUI_CELL *cell_at(const SCREEN *s, CTUI_COMPOSITOR *c, int row,
                          int col) {
  const int r = s->w.y + row, k = s->w.x + col;
  return r >= 0 && r < c->rows && k >= 0 && k < c->cols
             ? &c->cells[(size_t)r * (size_t)c->cols + (size_t)k]
             : NULL;
}

/* the cell at the screen's (row, col) into layer i's spill cell (r, k)
 * (-1: no layer, it just goes), blank where it was: what's there is drawn
 * after it */
static void spill(const SCREEN *s, CTUI_COMPOSITOR *c, int i, int row, int col,
                  int r, int k) {
  CTUI_CELL *from = cell_at(s, c, row, col);
  if (!from) {
    return;
  }
  CTUI_CELL *to = i >= 0 ? ctui_compositor_layer_cell(c, i, r, k) : NULL;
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
static void layer(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col, int rows,
                  int cols, int with_row, int with_col, int dx, int dy) {
  const int i =
      ctui_compositor_layer(c, s->w.y + row, s->w.x + col, rows, cols);
  for (int k = 0; with_row && k <= cols; k++) {
    if (k < cols || with_col) {
      spill(s, c, i, row + rows, col + k, rows, k);
    }
  }
  for (int r = 0; with_col && r < rows; r++) {
    spill(s, c, i, row + r, col + cols, r, cols);
  }
  if (i >= 0) {
    ctui_compositor_layer_offset(c, i, dx, dy);
  }
}

void daw_screen_chain_glide_layer(SCREEN *s, CTUI_COMPOSITOR *c, int rows) {
  if (s->cglide.live && rows > 0) {
    layer(s, c, s->area_row, s->area_col, rows, s->area_w, 0, 1, s->cglide.dx,
          0);
  }
}

void daw_screen_glide_layers(SCREEN *s, CTUI_COMPOSITOR *c) {
  if (!s->glide.live) {
    return;
  }
  const int dx = s->glide.dx, dy = s->glide.dy;
  layer(s, c, s->lane_row, s->tl_col, s->lane_rows, s->tl_w, 1, 1, dx, dy);
  layer(s, c, s->lane_row, daw_screen_left(s), s->lane_rows, TRACKS_W, 1, 0, 0,
        dy);
  if (s->lane_row > s->ruler_row) {
    layer(s, c, s->ruler_row, s->tl_col, s->lane_row - s->ruler_row, s->tl_w, 0,
          1, dx, 0);
  }
}
