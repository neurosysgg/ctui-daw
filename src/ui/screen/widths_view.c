/* A stereo imager's bands on its panel (ui/widths.h): its splits ▼ on a
 * row over the bands with a ┊ line down, each band's width a bar from the
 * middle in block eighths (up lit: widened; down in the warning's colour:
 * narrowed) with ◆ at its height; the widths in figures over it (the
 * focused split's frequency instead), the frequencies under it. The
 * handles are the layout's slots (DAW_UI_SLOT_HANDLE), the focused one
 * selected. Under kitty the bands are an image (ui/widths.h's paint: to
 * the pixel), as the band display's. */

#include "screen_internal.h"

#include "ui/widths.h"

/* the eighths of a cell a bar fills from a cell's foot, and from its head */
static const char *const LOWER[] = {" ", "▁", "▂", "▃", "▄", "▅", "▆", "▇"};
static const char *const UPPER[] = {" ", "▔", "▔", "▀", "▀", "▀", "▀", "█"};

/* `device`'s slot (the one longest unseen reused) */
static int slot(SCREEN *screen, const DAW_DEVICE *device) {
  const long long tick = ++screen->widths_tick;
  int at = -1;
  int old = 0;

  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (screen->widths[i].id == device->id) {
      at = i;
      break;
    }

    old = screen->widths[i].seen < screen->widths[old].seen ? i : old;
  }

  if (at < 0) {
    at = old;
    char name[32];

    snprintf(name, sizeof name, "widths-%d", at);
    daw_screen_img_drop(&screen->widths[at].img, name);
    memset(&screen->widths[at], 0, sizeof screen->widths[at]);
    screen->widths[at].id = device->id;
  }

  screen->widths[at].seen = tick;
  return at;
}

void daw_screen_widths_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "widths-%d", i);
    daw_screen_img_drop(&screen->widths[i].img, name);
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

/* the bands in cells */
static void cells(SCREEN *screen, CTUI_COMPOSITOR *comp,
                  const DAW_DEVICE *device, const DAW_UI_WIDTHS *widths,
                  const DAW_UI_WIDTHS_GEO *widths_geo, int focus, int row,
                  int col, int off) {
  const int row0 = row + widths_geo->plot_row;
  const int x0 = col + widths_geo->plot_col;
  const int h = widths_geo->plot_h;
  const int up_h = h / 2;
  const int down_h = h - up_h;
  int first[IM_BANDS] = {0};
  int last[IM_BANDS] = {0};

  for (int band = 0; band < widths->n; band++) {
    daw_ui_widths_band(device, widths, band, widths_geo->plot_w, &first[band],
                       &last[band]);
  }

  for (int band = 0; band < widths->n; band++) {
    const float value = device->params[widths->width[band]];
    const CTUI_CELL *style = off             ? &screen->dim
                             : value >= 0.0f ? &screen->accent
                                             : &screen->warn;
    /* in eighths from the middle: up over up_h rows, down over down_h */
    const int eighths = (int)lround(fabs((double)value) / 100.0 *
                                    (value >= 0.0f ? up_h : down_h) * 8);
    const int from = last[band] > first[band] ? first[band] + 1 : first[band];
    const int to = last[band] > first[band] + 1 ? last[band] - 1 : last[band];

    for (int x = from; x <= to; x++) {
      for (int y = 0; y < (value >= 0.0f ? up_h : down_h); y++) {
        const int left = eighths - 8 * y;
        if (left <= 0) {
          break;
        }

        if (value >= 0.0f) {
          daw_screen_area_text(screen, comp, row0 + up_h - 1 - y, x0 + x,
                               left >= 8 ? "█" : LOWER[left], 1, style, 0);
        }

        else {
          daw_screen_area_text(screen, comp, row0 + up_h + y, x0 + x,
                               left >= 8 ? "█" : UPPER[left], 1, style, 0);
        }
      }
    }

    /* its handle's mark at its height in its middle */
    const double t = ((double)value + 100.0) / 200.0;
    const int y = (int)lround((t < 0.0 ? 0.0 : t > 1.0 ? 1.0 : t) * (h - 1));

    daw_screen_area_text(screen, comp, row0 + h - 1 - y,
                         x0 + (first[band] + last[band]) / 2, "◆", 1,
                         focus == IM_BANDS - 1 + band ? &screen->sel
                         : off                        ? &screen->dim
                                                      : &screen->text,
                         0);
  }

  /* the splits: ┊ down the bands */
  for (int k = 0; k < widths->n - 1; k++) {
    for (int y = 0; y < h; y++) {
      daw_screen_area_text(screen, comp, row0 + y, x0 + first[k + 1], "┊", 1,
                           &screen->dim, 0);
    }
  }
}

void daw_screen_widths_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                               int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  DAW_UI_WIDTHS widths;

  if (!daw_ui_widths(device, &device->type->pictures[ui_panel->views[idx].pic],
                     &widths)) {
    return;
  }

  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  DAW_UI_WIDTHS_GEO widths_geo;
  daw_ui_widths_geo(ui_panel->views[idx].w, ui_panel->views[idx].h,
                    &widths_geo);

  const DAW_TRACK *track = daw_screen_track(screen);
  const int off = device->bypass || (track && track->frozen);
  const int at = slot(screen, device);
  /* the focused handle, by its index in the picture's */
  int focus = -1;

  for (int j = 0; j < 2 * IM_BANDS - 1; j++) {
    const uint32_t param =
        j < IM_BANDS - 1 ? widths.split[j] : widths.width[j - (IM_BANDS - 1)];
    const int i = slot_of(screen, panel, param);

    focus = i >= 0 && i == screen->focus ? j : focus;
  }

  /* the bands: an image, or cells */
  const int row0 = row + widths_geo.plot_row;
  const int x0 = col + widths_geo.plot_col;
  DAW_SCREEN_BAND_IMG *image = &screen->widths[at].img;
  int cell_w;
  int ch;
  int drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(screen, image, row0, x0, widths_geo.plot_w,
                            widths_geo.plot_h, &cell_w, &ch);

  if (px) {
    daw_ui_widths_paint(device, &widths, focus, off, &daw_ui_widths_colors,
                        widths_geo.plot_w, widths_geo.plot_h, cell_w, ch, px);
    char name[32];

    snprintf(name, sizeof name, "widths-%d", at);
    drawn = daw_screen_img_put(screen, comp, image, name, row0, x0,
                               widths_geo.plot_w, widths_geo.plot_h);
  }

  if (!drawn) {
    cells(screen, comp, device, &widths, &widths_geo, focus, row, col, off);
  }

  /* the splits' marks on their row */
  for (int j = 0; j < widths.n - 1; j++) {
    const int x = (int)lround(
        daw_ui_widths_x(device->params[widths.split[j]], widths_geo.plot_w));
    daw_screen_area_text(screen, comp, row + widths_geo.xover, x0 + x, "▼", 1,
                         focus == j ? &screen->sel
                         : off      ? &screen->dim
                                    : &screen->accent,
                         0);
  }

  /* the widths, each over its band (the focused split's frequency instead
   * of the figures) */
  if (widths_geo.figures >= 0) {
    if (focus >= 0 && focus < IM_BANDS - 1) {
      char text[24];
      const float hz = device->params[widths.split[focus]];
      snprintf(text, sizeof text, hz >= 1000.0f ? "▼%.2f kHz" : "▼%.0f Hz",
               (double)(hz >= 1000.0f ? hz / 1000.0f : hz));
      const int count = (int)strlen(text) - 2;

      daw_screen_area_text(screen, comp, row + widths_geo.figures, x0, text,
                           count, &screen->sel, 0);
    }

    else {
      for (int band = 0; band < widths.n; band++) {
        int a0;
        int a1;
        daw_ui_widths_band(device, &widths, band, widths_geo.plot_w, &a0, &a1);

        char text[16];
        snprintf(text, sizeof text, "%+.0f",
                 (double)device->params[widths.width[band]]);
        const int len = (int)strlen(text);

        if (len > a1 - a0 + 1) {
          continue;
        }

        daw_screen_area_text(
            screen, comp, row + widths_geo.figures,
            x0 + (a0 + a1 + 1 - len) / 2, text, len,
            focus == IM_BANDS - 1 + band ? &screen->sel : &screen->dim, 0);
      }
    }
  }

  if (widths_geo.axis < 0) {
    return;
  }

  /* the frequencies that fit */
  static const struct {
    float hz;
    const char *name;
  } F[] = {{100.0f, "100"}, {1000.0f, "1k"}, {10000.0f, "10k"}};
  for (int j = 0; j < 3; j++) {
    const int len = (int)strlen(F[j].name);
    const int x =
        (int)lround(daw_ui_widths_x(F[j].hz, widths_geo.plot_w)) - len / 2;

    if (x >= 0 && x + len <= widths_geo.plot_w) {
      daw_screen_area_text(screen, comp, row + widths_geo.axis, x0 + x,
                           F[j].name, len, &screen->dim, 0);
    }
  }
}
