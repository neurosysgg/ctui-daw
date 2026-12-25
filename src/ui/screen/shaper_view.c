/* A saturator's curve on its panel (ui/shaper.h): a sample out against in,
 * -1 .. 1 both ways, in braille -- the dry line dim under it, the right's
 * curve dim beside it when a spread parts them --, the stretch the input
 * sweeps lit in its meter zone; its bias ▼ over the plot with a dotted
 * line down, its drive ◀ at the plot's end. The drive, the bias and the
 * input's peak in figures over it, the scale under it. The handles are
 * the layout's slots (DAW_UI_SLOT_HANDLE), the focused one selected.
 * Under kitty the plot is an image (ui/shaper.h's paint: to the pixel),
 * as the band display's. */

#include "screen_internal.h"

#include "ui/shaper.h"

/* `device`'s readings as shown, dt on (the slot longest unseen reused) */
static int shown(SCREEN *screen, const DAW_DEVICE *device) {
  const long long tick = ++screen->shapers_tick;
  const long long now = daw_screen_now_ms();
  int at = -1;
  int old = 0;

  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (screen->shapers[i].id == device->id) {
      at = i;
      break;
    }

    old = screen->shapers[i].seen < screen->shapers[old].seen ? i : old;
  }

  if (at < 0) {
    at = old;
    char name[32];

    snprintf(name, sizeof name, "shaper-%d", at);
    daw_screen_img_drop(&screen->shapers[at].img, name);
    memset(&screen->shapers[at], 0, sizeof screen->shapers[at]);
    screen->shapers[at].id = device->id;
    screen->shapers[at].last_ms = now;
  }

  screen->shapers[at].seen = tick;
  double dt = (double)(now - screen->shapers[at].last_ms) / 1000.0;

  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  screen->shapers[at].last_ms = now;
  daw_ui_shaper_update(
      &screen->shapers[at].v,
      device->bypass ? NULL : daw_screen_instance(screen, device), dt);

  return at;
}

void daw_screen_shaper_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "shaper-%d", i);
    daw_screen_img_drop(&screen->shapers[i].img, name);
  }
}

/* the panel's slot for param, -1 none */
static int slot_of(const SCREEN *screen, int panel, uint32_t param) {
  for (int i = 0; i < screen->lo.n_slots; i++) {
    const DAW_UI_SLOT *slot = &screen->lo.slot[i];
    if (slot->panel == panel && slot->kind == DAW_UI_SLOT_HANDLE &&
        slot->param == param) {
      return i;
    }
  }

  return -1;
}

/* a code point as UTF-8 */
static void utf8(uint32_t code, char out[5]) {
  out[0] = (char)(0xe0 | (code >> 12));
  out[1] = (char)(0x80 | ((code >> 6) & 0x3f));
  out[2] = (char)(0x80 | (code & 0x3f));
  out[3] = 0;
}

/* the plot in cells */
static void cells(SCREEN *screen, CTUI_COMPOSITOR *comp,
                  const DAW_DEVICE *device, const DAW_UI_SHAPER *shaper,
                  const DAW_UI_SHAPER_GEO *shaper_geo,
                  const DAW_UI_SHAPER_SHOWN *shaper_shown, int focus, int row,
                  int col, int off) {
  const int row0 = row + shaper_geo->plot_row;
  const int x0 = col + shaper_geo->plot_col;
  const int w = shaper_geo->plot_w;
  const int h = shaper_geo->plot_h;
  uint32_t left[128 * 64];
  uint32_t right[128 * 64];
  uint32_t dry[128 * 64];

  if ((size_t)w * (size_t)h > sizeof left / sizeof *left) {
    return;
  }

  const int spread = daw_ui_shaper_spread(device);
  daw_ui_shaper_braille(device, 0, w, h, left);
  daw_ui_shaper_braille(device, -1, w, h, dry);

  if (spread) {
    daw_ui_shaper_braille(device, 1, w, h, right);
  }

  /* the stretch the input sweeps: its columns */
  const float peak = off ? 0.0f : daw_ui_shaper_peak(shaper_shown);
  const int s0 = (int)lround(daw_ui_shaper_at(-peak, w));
  const int s1 = (int)lround(daw_ui_shaper_at(peak, w));
  const int bias =
      (int)lround(daw_ui_shaper_at(device->params[shaper->bias], w));

  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const size_t i = (size_t)y * (size_t)w + (size_t)x;
      const int swept = peak > 0.0f && x >= s0 && x <= s1;
      char text[5];

      if (left[i]) {
        utf8(left[i], text);
        daw_screen_area_text(
            screen, comp, row0 + y, x0 + x, text, 1,
            off     ? &screen->dim
            : swept ? &screen->zone[daw_ui_bands_zone(shaper_shown->level)]
                    : &screen->text,
            0);
      }

      else if (spread && right[i]) {
        utf8(right[i], text);
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, text, 1,
                             &screen->dim, 0);
      }

      else if (dry[i]) {
        utf8(dry[i], text);
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, text, 1,
                             &screen->dim, 0);
      }

      else if (x == bias) {
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, "┊", 1,
                             off ? &screen->dim : &screen->accent, 0);
      }
    }
  }

  /* the handles' marks */
  daw_screen_area_text(screen, comp, row0, x0 + bias, "▼", 1,
                       focus == 1 ? &screen->sel
                       : off      ? &screen->dim
                                  : &screen->accent,
                       0);
  double t = ((double)device->params[shaper->drive] - DAW_UI_SHAPER_LO_DB) /
             ((double)DAW_UI_SHAPER_HI_DB - DAW_UI_SHAPER_LO_DB);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  const int dy = (int)lround(t * (h - 1));

  daw_screen_area_text(screen, comp, row0 + h - 1 - dy, x0 + w - 1, "◀", 1,
                       focus == 0 ? &screen->sel
                       : off      ? &screen->dim
                                  : &screen->accent,
                       0);
}

void daw_screen_shaper_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                               int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  DAW_UI_SHAPER shaper;

  if (!daw_ui_shaper(device, &device->type->pictures[ui_panel->views[idx].pic],
                     &shaper)) {
    return;
  }

  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  DAW_UI_SHAPER_GEO shaper_geo;
  daw_ui_shaper_geo(ui_panel->views[idx].w, ui_panel->views[idx].h,
                    &shaper_geo);

  const DAW_TRACK *track = daw_screen_track(screen);
  const int off = device->bypass || (track && track->frozen);
  const int slot = shown(screen, device);
  const DAW_UI_SHAPER_SHOWN *shaper_shown = &screen->shapers[slot].v;
  const int di = slot_of(screen, panel, shaper.drive);
  const int bi = slot_of(screen, panel, shaper.bias);
  const int focus = di >= 0 && di == screen->focus   ? 0
                    : bi >= 0 && bi == screen->focus ? 1
                                                     : -1;
  /* the plot: an image, or cells */
  const int row0 = row + shaper_geo.plot_row;
  const int x0 = col + shaper_geo.plot_col;
  DAW_SCREEN_BAND_IMG *image = &screen->shapers[slot].img;
  int cell_w;
  int ch;
  int drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(screen, image, row0, x0, shaper_geo.plot_w,
                            shaper_geo.plot_h, &cell_w, &ch);

  if (px) {
    daw_ui_shaper_paint(device, &shaper, shaper_shown, focus, off,
                        &daw_ui_shaper_colors, shaper_geo.plot_w,
                        shaper_geo.plot_h, cell_w, ch, px);
    char name[32];

    snprintf(name, sizeof name, "shaper-%d", slot);
    drawn = daw_screen_img_put(screen, comp, image, name, row0, x0,
                               shaper_geo.plot_w, shaper_geo.plot_h);
  }

  if (!drawn) {
    cells(screen, comp, device, &shaper, &shaper_geo, shaper_shown, focus, row,
          col, off);
  }

  /* the drive and the bias, the input's peak at the end */
  if (shaper_geo.figures >= 0) {
    char fd[24];
    char feedback_text[24];

    snprintf(fd, sizeof fd, "◀%+.1f", (double)device->params[shaper.drive]);
    snprintf(feedback_text, sizeof feedback_text, "▼%+.2f",
             (double)device->params[shaper.bias]);
    /* (columns, not bytes: a mark is one) */
    const int device_count = (int)strlen(fd) - 2;
    const int bytes = (int)strlen(feedback_text) - 2;
    int at = 0;

    if (device_count + 1 + bytes <= shaper_geo.plot_w) {
      daw_screen_area_text(screen, comp, row + shaper_geo.figures, x0, fd,
                           device_count,
                           focus == 0 ? &screen->sel : &screen->dim, 0);
      daw_screen_area_text(screen, comp, row + shaper_geo.figures,
                           x0 + device_count + 1, feedback_text, bytes,
                           focus == 1 ? &screen->sel : &screen->dim, 0);
      at = device_count + 1 + bytes;
    }

    char in[24];
    const int live = !off && isfinite(shaper_shown->level);
    snprintf(in, sizeof in, live ? "in %.1f" : "in --",
             (double)shaper_shown->level);
    const int len = (int)strlen(in);

    if (at + 1 + len <= shaper_geo.plot_w) {
      daw_screen_area_text(
          screen, comp, row + shaper_geo.figures, x0 + shaper_geo.plot_w - len,
          in, len,
          live ? &screen->zone[daw_ui_bands_zone(shaper_shown->level)]
               : &screen->dim,
          0);
    }
  }

  if (shaper_geo.axis < 0) {
    return;
  }

  /* the scale: in from -1 to 1, the curve's name */
  daw_screen_area_text(screen, comp, row + shaper_geo.axis, x0, "-1", 2,
                       &screen->dim, 0);
  daw_screen_area_text(screen, comp, row + shaper_geo.axis,
                       x0 + shaper_geo.plot_w - 1, "1", 1, &screen->dim, 0);
  const char *name = daw_ui_shaper_curve_name(device);
  const int nl = (int)strlen(name);

  if (shaper_geo.plot_w >= nl + 6) {
    daw_screen_area_text(screen, comp, row + shaper_geo.axis,
                         x0 + (shaper_geo.plot_w - nl) / 2, name, nl,
                         &screen->dim, 0);
  }
}
