/* A monitor's panel (engine/monitors/, ui/monitor.h): its lines as text,
 * its picture as an image in the cells' placeholders (so it scrolls and is
 * covered as cells are, a side scrolled off cropped) -- through a graphics
 * sink the pixels, in a terminal a file per picture, as ctui's live
 * images: two, kitty maybe still reading the last -- or, without images,
 * as half blocks of the same paint. */

#include "screen_internal.h"

#include "os/os.h"
#include <sys/stat.h>
#include <unistd.h>

#define IDLE_TICKS 90 /* off screen this long: its analysis let go */

static void mon_path(int slot, int flip, char *out, size_t cap) {
  snprintf(out, cap, "%s/daw-mon-%d-%d-%d.png", ctui_drawn_dir(), (int)getpid(),
           slot, flip);
}

static void slot_free(DAW_SCREEN_MON *m, int slot) {
  daw_mon_view_free(m->view);
  free(m->rgba);
  free(m->shown);
  for (int f = 0; f < 2; f++) {
    char path[4096];
    mon_path(slot, f, path, sizeof path);
    unlink(path);
  }
  memset(m, 0, sizeof *m);
}

void daw_screen_monitors_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_MONS; i++) {
    if (s->mon[i].view) {
      slot_free(&s->mon[i], i);
    }
  }
}

/* the slot of d, made if there's room; views long off screen go first */
static DAW_SCREEN_MON *slot_of(SCREEN *s, const DAW_DEVICE *d) {
  const long long tick = ++s->mon_tick;
  DAW_SCREEN_MON *free_slot = NULL;
  for (int i = 0; i < DAW_SCREEN_MONS; i++) {
    DAW_SCREEN_MON *m = &s->mon[i];
    if (m->view && m->id != d->id && tick - m->seen > IDLE_TICKS) {
      slot_free(m, i);
    }
    if (m->view && m->id == d->id) {
      m->seen = tick;
      return m;
    }
    free_slot = !m->view && !free_slot ? m : free_slot;
  }
  if (!free_slot || !(free_slot->view = daw_mon_view_new(d->type))) {
    return NULL;
  }
  free_slot->id = d->id;
  free_slot->seen = tick;
  free_slot->last_ms = daw_screen_now_ms();
  return free_slot;
}

const void *daw_screen_instance(SCREEN *s, const DAW_DEVICE *d) {
  const DAW_PLAN *pl = daw_engine_plan(s->e);
  const void *st = pl ? daw_plan_state(pl, d->id) : NULL;
  const DAW_PLAN *with = pl ? daw_plan_with(pl) : NULL;
  return st || !with ? st : daw_plan_state(with, d->id);
}

static void colors(const SCREEN *s, DAW_MON_COLORS *out) {
  *out = daw_mon_colors;
  if (s->look_on) {
    memcpy(out->accent, s->look.color[CTUI_LOOK_ACCENT], 3);
  }
}

/* m's picture over cols x rows cells from (row, col) of the area, in
 * cw x ch px a cell: 1 shown as an image */
static int image(SCREEN *s, CTUI_COMPOSITOR *c, DAW_SCREEN_MON *m,
                 const DAW_DEVICE *d, int row, int col, int cols, int rows,
                 int cw, int ch) {
  const int w = cols * cw, h = rows * ch;
  const size_t bytes = (size_t)w * (size_t)h * 4;
  if (bytes > m->cap) {
    unsigned char *a = realloc(m->rgba, bytes), *b = realloc(m->shown, bytes);
    m->rgba = a ? a : m->rgba;
    m->shown = b ? b : m->shown;
    if (!a || !b) {
      return 0;
    }
    m->cap = bytes;
    m->w = 0;
  }
  DAW_MON_COLORS mc;
  colors(s, &mc);
  daw_mon_view_paint(m->view, d->params, s->p->key_root, s->p->key_scale, &mc,
                     m->rgba, w, h);
  const int slot = (int)(m - s->mon);
  char path[4096];
  unsigned id;
  if (ctui_gfx_sunk()) {
    /* to a graphics sink (a window, ctui-wm): one slot, the pixels sent
     * when they change, no file */
    snprintf(path, sizeof path, "daw-mon-%d-%d", (int)getpid(), slot);
    int fresh;
    id = ctui_icon_slot(path, &fresh);
    if (id && (fresh || m->w != w || m->h != h || m->cols != cols ||
               memcmp(m->rgba, m->shown, bytes))) {
      ctui_gfx_place_rgba(id, m->rgba, w, h, cols, rows);
      s->live_drawn = 1;
      m->w = w;
      m->h = h;
      m->cols = cols;
      memcpy(m->shown, m->rgba, bytes);
    }
    return id ? daw_screen_area_pic(s, c, row, col, id, cols, rows) : 0;
  }
  if (m->w == w && m->h == h && m->cols == cols &&
      !memcmp(m->rgba, m->shown, bytes)) {
    mon_path(slot, m->flip, path, sizeof path);
    id = ctui_icon_id_box(path, cols, rows);
  } else {
    /* the other file: kitty may not have read the last one yet */
    mon_path(slot, !m->flip, path, sizeof path);
    daw_os_mkdir(ctui_drawn_dir(), 0700);
    if (daw_mon_png_write(path, m->rgba, w, h) != 0) {
      return 0;
    }
    m->flip = !m->flip;
    s->live_drawn = 1;
    m->w = w;
    m->h = h;
    m->cols = cols;
    memcpy(m->shown, m->rgba, bytes);
    id = ctui_icon_id_again(path, cols, rows);
  }
  return daw_screen_area_pic(s, c, row, col, id, cols, rows);
}

/* the same as half blocks, clipped to the area: 2 px a cell down */
static void blocks(SCREEN *s, CTUI_COMPOSITOR *c, DAW_SCREEN_MON *m,
                   const DAW_DEVICE *d, int row, int col, int cols, int rows) {
  const int w = cols, h = rows * 2;
  const size_t bytes = (size_t)w * (size_t)h * 4;
  if (bytes > m->cap) {
    unsigned char *a = realloc(m->rgba, bytes), *b = realloc(m->shown, bytes);
    m->rgba = a ? a : m->rgba;
    m->shown = b ? b : m->shown;
    if (!a || !b) {
      return;
    }
    m->cap = bytes;
  }
  m->w = 0; /* the buffer's no image any more */
  DAW_MON_COLORS mc;
  colors(s, &mc);
  daw_mon_view_paint(m->view, d->params, s->p->key_root, s->p->key_scale, &mc,
                     m->rgba, w, h);
  for (int r = 0; r < rows; r++) {
    for (int x = 0; x < cols; x++) {
      int sr, sc;
      if (!daw_screen_area_cell(s, row + r, col + x, &sr, &sc)) {
        continue;
      }
      const unsigned char *t = m->rgba + 4 * ((size_t)(2 * r) * w + (size_t)x);
      const unsigned char *u = t + 4 * (size_t)w;
      const CTUI_CELL st = {.color_mode = CTUI_COLOR_MODE_RGB,
                            .fg_r = t[0],
                            .fg_g = t[1],
                            .fg_b = t[2],
                            .bg_r = u[0],
                            .bg_g = u[1],
                            .bg_b = u[2]};
      daw_screen_put(s, c, sr, sc, "▀", &st);
    }
  }
}

void daw_screen_monitor_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel,
                                int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  const int row = p->views[k].row, col = p->views[k].col, w = p->views[k].w,
            h = p->views[k].h;
  DAW_SCREEN_MON *m = slot_of(s, d);
  if (!m) {
    daw_screen_area_text(s, c, row, col, "(no memory)", w, &s->dim, 0);
    return;
  }
  const long long now = daw_screen_now_ms();
  const double dt = (double)(now - m->last_ms) / 1000.0;
  if (dt * 1000.0 >= daw_screen_frame_ms(s) || !m->last_ms) {
    m->last_ms = now;
    const void *st = d->bypass ? NULL : daw_screen_instance(s, d);
    daw_mon_view_update(m->view, st, d->params, daw_engine_rate(s->e),
                        dt > 1.0 ? 1.0 : dt);
  }
  const DAW_MON_TEXT tx = daw_mon_text(d->type);
  int pic_row = row + tx.top, pic_col = col + tx.left;
  int pic_w = w - tx.left - 1, pic_h = h - tx.top - tx.bottom;
  const CTUI_CELL *ink = d->bypass ? &s->dim : &s->text;
  const int lines = tx.left ? h : tx.top + tx.bottom;
  for (int i = 0; i < lines; i++) {
    char line[256];
    daw_mon_view_line(m->view, d->params, i, w - 1, line, sizeof line);
    const int r = tx.left || i < tx.top ? row + i : row + h - tx.bottom;
    daw_screen_area_text(s, c, r, col, line, tx.left ? tx.left - 1 : w - 1, ink,
                         0);
  }
  if (pic_w < 1 || pic_h < 1) {
    return;
  }
  int cw, ch;
  if (!daw_screen_area_any(s, pic_row, pic_col, pic_w, pic_h)) {
    return;
  }
  if (ctui_icon_enabled() && ctui_drawn_cell_px(&cw, &ch) == 0 &&
      image(s, c, m, d, pic_row, pic_col, pic_w, pic_h, cw, ch)) {
    return;
  }
  blocks(s, c, m, d, pic_row, pic_col, pic_w, pic_h);
}

void daw_screen_monitor_click(SCREEN *s, const DAW_DEVICE *d) {
  if (d->type == &daw_mon_loudness_type) {
    const void *st = daw_screen_instance(s, d);
    if (st) {
      daw_mon_loudness_reset(st);
      snprintf(s->msg, sizeof s->msg, "Loudness measured afresh.");
    }
  }
}
