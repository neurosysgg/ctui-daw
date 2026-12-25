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

static void slot_free(DAW_SCREEN_MON *mon, int slot) {
  daw_mon_view_free(mon->view);
  free(mon->rgba);
  free(mon->shown);

  for (int f = 0; f < 2; f++) {
    char path[4096];
    mon_path(slot, f, path, sizeof path);
    unlink(path);
  }

  memset(mon, 0, sizeof *mon);
}

void daw_screen_monitors_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_MONS; i++) {
    if (screen->mon[i].view) {
      slot_free(&screen->mon[i], i);
    }
  }
}

/* the slot of `device`, made if there's room; views long off screen go first */
static DAW_SCREEN_MON *slot_of(SCREEN *screen, const DAW_DEVICE *device) {
  const long long tick = ++screen->mon_tick;
  DAW_SCREEN_MON *free_slot = NULL;

  for (int i = 0; i < DAW_SCREEN_MONS; i++) {
    DAW_SCREEN_MON *mon = &screen->mon[i];
    if (mon->view && mon->id != device->id && tick - mon->seen > IDLE_TICKS) {
      slot_free(mon, i);
    }

    if (mon->view && mon->id == device->id) {
      mon->seen = tick;
      return mon;
    }

    free_slot = !mon->view && !free_slot ? mon : free_slot;
  }

  if (!free_slot || !(free_slot->view = daw_mon_view_new(device->type))) {
    return NULL;
  }

  free_slot->id = device->id;
  free_slot->seen = tick;
  free_slot->last_ms = daw_screen_now_ms();

  return free_slot;
}

const void *daw_screen_instance(SCREEN *screen, const DAW_DEVICE *device) {
  const DAW_PLAN *plan = daw_engine_plan(screen->e);
  const void *state = plan ? daw_plan_state(plan, device->id) : NULL;
  const DAW_PLAN *with = plan ? daw_plan_with(plan) : NULL;

  return state || !with ? state : daw_plan_state(with, device->id);
}

static void colors(const SCREEN *screen, DAW_MON_COLORS *out) {
  *out = daw_mon_colors;
  if (screen->look_on) {
    memcpy(out->accent, screen->look.color[CTUI_LOOK_ACCENT], 3);
  }
}

/* `mon`'s picture over cols x rows cells from (row, col) of the area, in
 * `cell_w` x ch px a cell: 1 shown as an image */
static int image(SCREEN *screen, CTUI_COMPOSITOR *comp, DAW_SCREEN_MON *mon,
                 const DAW_DEVICE *device, int row, int col, int cols, int rows,
                 int cell_w, int ch) {
  const int w = cols * cell_w;
  const int h = rows * ch;
  const size_t bytes = (size_t)w * (size_t)h * 4;

  if (bytes > mon->cap) {
    unsigned char *a = realloc(mon->rgba, bytes);
    unsigned char *buf = realloc(mon->shown, bytes);

    mon->rgba = a ? a : mon->rgba;
    mon->shown = buf ? buf : mon->shown;

    if (!a || !buf) {
      return 0;
    }

    mon->cap = bytes;
    mon->w = 0;
  }

  DAW_MON_COLORS the_colors;
  colors(screen, &the_colors);
  daw_mon_view_paint(mon->view, device->params, screen->p->key_root,
                     screen->p->key_scale, &the_colors, mon->rgba, w, h);
  const int slot = (int)(mon - screen->mon);
  char path[4096];
  unsigned id;

  if (ctui_gfx_sunk()) {
    /* to a graphics sink (a window, ctui-wm): one slot, the pixels sent
     * when they change, no file */
    snprintf(path, sizeof path, "daw-mon-%d-%d", (int)getpid(), slot);
    int fresh;
    id = ctui_icon_slot(path, &fresh);

    if (id && (fresh || mon->w != w || mon->h != h || mon->cols != cols ||
               memcmp(mon->rgba, mon->shown, bytes))) {
      ctui_gfx_place_rgba(id, mon->rgba, w, h, cols, rows);
      screen->live_drawn = 1;
      mon->w = w;
      mon->h = h;
      mon->cols = cols;
      memcpy(mon->shown, mon->rgba, bytes);
    }

    return id ? daw_screen_area_pic(screen, comp, row, col, id, cols, rows) : 0;
  }

  if (mon->w == w && mon->h == h && mon->cols == cols &&
      !memcmp(mon->rgba, mon->shown, bytes)) {
    mon_path(slot, mon->flip, path, sizeof path);
    id = ctui_icon_id_box(path, cols, rows);
  }

  else {
    /* the other file: kitty may not have read the last one yet */
    mon_path(slot, !mon->flip, path, sizeof path);
    daw_os_mkdir(ctui_drawn_dir(), 0700);

    if (daw_mon_png_write(path, mon->rgba, w, h) != 0) {
      return 0;
    }

    mon->flip = !mon->flip;
    screen->live_drawn = 1;
    mon->w = w;
    mon->h = h;
    mon->cols = cols;
    memcpy(mon->shown, mon->rgba, bytes);
    id = ctui_icon_id_again(path, cols, rows);
  }

  return daw_screen_area_pic(screen, comp, row, col, id, cols, rows);
}

/* the same as half blocks, clipped to the area: 2 px a cell down */
static void blocks(SCREEN *screen, CTUI_COMPOSITOR *comp, DAW_SCREEN_MON *mon,
                   const DAW_DEVICE *device, int row, int col, int cols,
                   int rows) {
  const int w = cols;
  const int h = rows * 2;
  const size_t bytes = (size_t)w * (size_t)h * 4;

  if (bytes > mon->cap) {
    unsigned char *a = realloc(mon->rgba, bytes);
    unsigned char *buf = realloc(mon->shown, bytes);

    mon->rgba = a ? a : mon->rgba;
    mon->shown = buf ? buf : mon->shown;

    if (!a || !buf) {
      return;
    }

    mon->cap = bytes;
  }

  mon->w = 0; /* the buffer's no image any more */
  DAW_MON_COLORS the_colors;
  colors(screen, &the_colors);
  daw_mon_view_paint(mon->view, device->params, screen->p->key_root,
                     screen->p->key_scale, &the_colors, mon->rgba, w, h);

  for (int r = 0; r < rows; r++) {
    for (int x = 0; x < cols; x++) {
      int sr;
      int screen_col;

      if (!daw_screen_area_cell(screen, row + r, col + x, &sr, &screen_col)) {
        continue;
      }

      const unsigned char *pixel =
          mon->rgba + 4 * ((size_t)(2 * r) * w + (size_t)x);
      const unsigned char *u = pixel + 4 * (size_t)w;
      const CTUI_CELL style = {.color_mode = CTUI_COLOR_MODE_RGB,
                               .fg_r = pixel[0],
                               .fg_g = pixel[1],
                               .fg_b = pixel[2],
                               .bg_r = u[0],
                               .bg_g = u[1],
                               .bg_b = u[2]};

      daw_screen_put(screen, comp, sr, screen_col, "▀", &style);
    }
  }
}

void daw_screen_monitor_picture(SCREEN *screen, CTUI_COMPOSITOR *comp,
                                int panel, int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  const int w = ui_panel->views[idx].w;
  const int h = ui_panel->views[idx].h;
  DAW_SCREEN_MON *mon = slot_of(screen, device);

  if (!mon) {
    daw_screen_area_text(screen, comp, row, col, "(no memory)", w, &screen->dim,
                         0);
    return;
  }

  const long long now = daw_screen_now_ms();
  const double dt = (double)(now - mon->last_ms) / 1000.0;

  if (dt * 1000.0 >= daw_screen_frame_ms(screen) || !mon->last_ms) {
    mon->last_ms = now;
    const void *state =
        device->bypass ? NULL : daw_screen_instance(screen, device);

    daw_mon_view_update(mon->view, state, device->params,
                        daw_engine_rate(screen->e), dt > 1.0 ? 1.0 : dt);
  }

  const DAW_MON_TEXT tx = daw_mon_text(device->type);
  int pic_row = row + tx.top;
  int pic_col = col + tx.left;
  int pic_w = w - tx.left - 1;
  int pic_h = h - tx.top - tx.bottom;
  const CTUI_CELL *ink = device->bypass ? &screen->dim : &screen->text;
  const int lines = tx.left ? h : tx.top + tx.bottom;

  for (int i = 0; i < lines; i++) {
    char line[256];
    daw_mon_view_line(mon->view, device->params, i, w - 1, line, sizeof line);
    const int r = tx.left || i < tx.top ? row + i : row + h - tx.bottom;

    daw_screen_area_text(screen, comp, r, col, line,
                         tx.left ? tx.left - 1 : w - 1, ink, 0);
  }

  if (pic_w < 1 || pic_h < 1) {
    return;
  }

  int cell_w;
  int ch;

  if (!daw_screen_area_any(screen, pic_row, pic_col, pic_w, pic_h)) {
    return;
  }

  if (ctui_icon_enabled() && ctui_drawn_cell_px(&cell_w, &ch) == 0 &&
      image(screen, comp, mon, device, pic_row, pic_col, pic_w, pic_h, cell_w,
            ch)) {
    return;
  }

  blocks(screen, comp, mon, device, pic_row, pic_col, pic_w, pic_h);
}

void daw_screen_monitor_click(SCREEN *screen, const DAW_DEVICE *device) {
  if (device->type == &daw_mon_loudness_type) {
    const void *state = daw_screen_instance(screen, device);
    if (state) {
      daw_mon_loudness_reset(state);
      snprintf(screen->msg, sizeof screen->msg, "Loudness measured afresh.");
    }
  }
}
