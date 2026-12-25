/* A dynamics device's transfer curve on its panel (ui/transfer.h): the
 * level out against the level in on one dB scale, in braille -- the unity
 * line dim under it --, its thresholds as ▼ over the plot (one acting
 * under it ▲ at its foot, the gate's return ┊ where it closes) and a
 * ceiling ◀ at its end, the zones past them shaded; the level coming in a
 * ● on the curve in its meter zone, the gain it puts on in a meter beside
 * it (down from its head: cut in the squash's colour, a lift in the
 * accent); the handles' values and the gain in figures over it, the scale
 * under it. The handles are the layout's slots (DAW_UI_SLOT_HANDLE), the
 * focused one selected. Under kitty the plot and the meter are an image
 * (ui/transfer.h's paint: to the pixel), as the band display's. */

#include "screen_internal.h"

#include "ui/transfer.h"

/* `device`'s readings as shown, dt on (the slot longest unseen reused) */
static int shown(SCREEN *screen, const DAW_DEVICE *device) {
  const long long tick = ++screen->transfers_tick;
  const long long now = daw_screen_now_ms();
  int at = -1;
  int old = 0;

  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (screen->transfers[i].id == device->id) {
      at = i;
      break;
    }

    old = screen->transfers[i].seen < screen->transfers[old].seen ? i : old;
  }

  if (at < 0) {
    at = old;
    char name[32];

    snprintf(name, sizeof name, "transfer-%d", at);
    daw_screen_img_drop(&screen->transfers[at].img, name);
    memset(&screen->transfers[at], 0, sizeof screen->transfers[at]);
    screen->transfers[at].id = device->id;
    screen->transfers[at].last_ms = now;
  }

  screen->transfers[at].seen = tick;
  double dt = (double)(now - screen->transfers[at].last_ms) / 1000.0;

  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  screen->transfers[at].last_ms = now;
  daw_ui_transfer_update(
      &screen->transfers[at].v, device->type,
      device->bypass ? NULL : daw_screen_instance(screen, device), dt);

  return at;
}

void daw_screen_transfer_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "transfer-%d", i);
    daw_screen_img_drop(&screen->transfers[i].img, name);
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

/* handle `idx`'s mark: a threshold's over the plot (one acting under it at
 * its foot), a ceiling's at its end */
static const char *mark(const DAW_UI_TRANSFER *transfer, int idx) {
  return transfer->kind[idx] == DAW_UI_TRANSFER_CEILING ? "◀"
         : transfer->kind[idx] == DAW_UI_TRANSFER_BELOW ? "▲"
                                                        : "▼";
}

/* the style a handle's way puts it in */
static const CTUI_CELL *way_style(const SCREEN *screen,
                                  const DAW_UI_TRANSFER *transfer, int idx,
                                  int way, int off) {
  if (off) {
    return &screen->dim;
  }

  if (transfer->kind[idx] == DAW_UI_TRANSFER_CEILING) {
    return &screen->zone[2];
  }

  return way > 0 ? &screen->accent : way < 0 ? &screen->warn : &screen->dim;
}

/* the plot and the meter in cells */
static void cells(SCREEN *screen, CTUI_COMPOSITOR *comp,
                  const DAW_DEVICE *device, const DAW_UI_TRANSFER *transfer,
                  const DAW_UI_TRANSFER_GEO *transfer_geo,
                  const DAW_UI_TRANSFER_SHOWN *transfer_shown, const int *focus,
                  const int *way, int row, int col, int off) {
  const int row0 = row + transfer_geo->plot_row;
  const int x0 = col + transfer_geo->plot_col;
  const int w = transfer_geo->plot_w;
  const int h = transfer_geo->plot_h;
  uint32_t curve[128 * 64];
  uint32_t unity[128 * 64];

  if ((size_t)w * (size_t)h > sizeof curve / sizeof *curve) {
    return;
  }

  daw_ui_transfer_braille(device, transfer, 0, w, h, curve);
  daw_ui_transfer_braille(device, transfer, 1, w, h, unity);
  /* each handle's line: a threshold's down the plot, a ceiling's across */
  int line_x[128];
  int line_y[64];

  for (int x = 0; x < w; x++) {
    line_x[x] = -1;
  }

  for (int y = 0; y < h; y++) {
    line_y[y] = -1;
  }

  for (int k = 0; k < transfer->n; k++) {
    const int ceil_k = transfer->kind[k] == DAW_UI_TRANSFER_CEILING;
    const int at = (int)lround(daw_ui_transfer_at(
        transfer, device->params[transfer->param[k]], ceil_k ? h : w));

    if (ceil_k) {
      line_y[h - 1 - at] = k;
    }

    else {
      line_x[at] = k;
    }
  }

  /* the gate's return */
  const int returns =
      transfer->ret != DAW_UI_TRANSFER_NONE
          ? (int)lround(daw_ui_transfer_at(transfer,
                                           device->params[transfer->param[0]] -
                                               device->params[transfer->ret],
                                           w))
          : -1;
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const size_t i = (size_t)y * (size_t)w + (size_t)x;
      char text[5];

      if (curve[i]) {
        utf8(curve[i], text);
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, text, 1,
                             off ? &screen->dim : &screen->text, 0);
      }

      else if (unity[i]) {
        utf8(unity[i], text);
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, text, 1,
                             &screen->dim, 0);
      }

      else if (line_x[x] >= 0) {
        daw_screen_area_text(
            screen, comp, row0 + y, x0 + x, "┊", 1,
            way_style(screen, transfer, line_x[x], way[line_x[x]], off), 0);
      }

      else if (line_y[y] >= 0) {
        daw_screen_area_text(
            screen, comp, row0 + y, x0 + x, "┄", 1,
            way_style(screen, transfer, line_y[y], way[line_y[y]], off), 0);
      }

      else if (x == returns) {
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, "┊", 1,
                             &screen->dim, 0);
      }
    }
  }

  /* the level on the curve */
  if (!off && isfinite(transfer_shown->level) &&
      transfer_shown->level >= transfer->lo_db) {
    const float out = daw_ui_transfer_db(device, transfer_shown->level);
    const int x =
        (int)lround(daw_ui_transfer_at(transfer, transfer_shown->level, w));
    const int y =
        (int)lround(isfinite(out) ? daw_ui_transfer_at(transfer, out, h) : 0.0);

    daw_screen_area_text(
        screen, comp, row0 + h - 1 - y, x0 + x, "●", 1,
        &screen->zone[daw_ui_bands_zone(transfer_shown->level)], 0);
  }

  /* the handles' marks */
  for (int k = 0; k < transfer->n; k++) {
    const CTUI_CELL *style = k == *focus
                                 ? &screen->sel
                                 : way_style(screen, transfer, k, way[k], off);
    if (transfer->kind[k] == DAW_UI_TRANSFER_CEILING) {
      const int y = (int)lround(
          daw_ui_transfer_at(transfer, device->params[transfer->param[k]], h));
      daw_screen_area_text(screen, comp, row0 + h - 1 - y, x0 + w - 1,
                           mark(transfer, k), 1, style, 0);
      continue;
    }

    const int x = (int)lround(
        daw_ui_transfer_at(transfer, device->params[transfer->param[k]], w));
    daw_screen_area_text(
        screen, comp,
        transfer->kind[k] == DAW_UI_TRANSFER_BELOW ? row0 + h - 1 : row0,
        x0 + x, mark(transfer, k), 1, style, 0);
  }

  /* the meter: down from its head */
  if (transfer_geo->meter_col < 0) {
    return;
  }

  static const char *const UPPER[] = {" ", "▔", "▔", "▀", "▀", "▀", "▀", "█"};
  const int e = daw_ui_transfer_meter(transfer_shown->gain, h);
  const CTUI_CELL *bar = off                           ? &screen->dim
                         : transfer_shown->gain > 0.0f ? &screen->accent
                                                       : &screen->warn;

  for (int y = 0; y < h; y++) {
    const int left = e - 8 * y;
    for (int x = 0; x < DAW_UI_TRANSFER_METER_W - 1; x++) {
      daw_screen_area_text(screen, comp, row0 + y,
                           col + transfer_geo->meter_col + x,
                           left >= 8  ? "█"
                           : left > 0 ? UPPER[left]
                                      : "│",
                           1, left > 0 ? bar : &screen->dim, 0);
    }
  }
}

void daw_screen_transfer_picture(SCREEN *screen, CTUI_COMPOSITOR *comp,
                                 int panel, int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  DAW_UI_TRANSFER transfer;

  if (!daw_ui_transfer(device,
                       &device->type->pictures[ui_panel->views[idx].pic],
                       &transfer)) {
    return;
  }

  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  DAW_UI_TRANSFER_GEO transfer_geo;
  daw_ui_transfer_geo(ui_panel->views[idx].w, ui_panel->views[idx].h,
                      &transfer_geo);

  const DAW_TRACK *track = daw_screen_track(screen);
  const int off = device->bypass || (track && track->frozen);
  const int slot = shown(screen, device);
  const DAW_UI_TRANSFER_SHOWN *transfer_shown = &screen->transfers[slot].v;
  int focus = -1;
  int way[DAW_UI_TRANSFER_MAX] = {0};

  for (int j = 0; j < transfer.n; j++) {
    const int i = slot_of(screen, panel, transfer.param[j]);
    focus = i >= 0 && i == screen->focus ? j : focus;
    way[j] = off ? 0 : daw_ui_transfer_way(device, &transfer, j);
  }

  /* the plot and the meter: an image, or cells */
  const int row0 = row + transfer_geo.plot_row;
  const int x0 = col + transfer_geo.plot_col;
  const int plot_w = transfer_geo.meter_col >= 0
                         ? transfer_geo.meter_col + DAW_UI_TRANSFER_METER_W -
                               1 - transfer_geo.plot_col
                         : transfer_geo.plot_w;
  DAW_SCREEN_BAND_IMG *image = &screen->transfers[slot].img;
  int cell_w;
  int ch;
  int drawn = 0;
  unsigned char *px = daw_screen_img_pixels(screen, image, row0, x0, plot_w,
                                            transfer_geo.plot_h, &cell_w, &ch);

  if (px) {
    daw_ui_transfer_paint(device, &transfer, transfer_shown, focus, off,
                          &daw_ui_transfer_colors, transfer_geo.plot_w,
                          transfer_geo.meter_col >= 0
                              ? transfer_geo.meter_col - transfer_geo.plot_col
                              : -1,
                          plot_w, transfer_geo.plot_h, cell_w, ch, px);
    char name[32];

    snprintf(name, sizeof name, "transfer-%d", slot);
    drawn = daw_screen_img_put(screen, comp, image, name, row0, x0, plot_w,
                               transfer_geo.plot_h);
  }

  if (!drawn) {
    cells(screen, comp, device, &transfer, &transfer_geo, transfer_shown,
          &focus, way, row, col, off);
  }

  /* the handles' values, the gain at the end */
  if (transfer_geo.figures >= 0) {
    /* (columns, not bytes: a mark is one) */
    int at = 0;
    for (int j = 0; j < transfer.n; j++) {
      char figure[24];
      snprintf(figure, sizeof figure, "%s%.1f", mark(&transfer, j),
               (double)device->params[transfer.param[j]]);
      const int count = 1 + (int)strlen(figure + strlen(mark(&transfer, j)));

      if (at + count > transfer_geo.plot_w) {
        break;
      }

      daw_screen_area_text(screen, comp, row + transfer_geo.figures, x0 + at,
                           figure, count,
                           j == focus ? &screen->sel : &screen->dim, 0);
      at += count + 1;
    }

    char gain_text[24];
    const int live = !off && transfer_shown->fresh;

    if (live && !isfinite(transfer_shown->gain)) {
      snprintf(gain_text, sizeof gain_text, "-inf dB");
    }

    else if (live && fabsf(transfer_shown->gain) >= 0.05f) {
      snprintf(gain_text, sizeof gain_text, "%+.1f dB",
               (double)transfer_shown->gain);
    }

    else {
      snprintf(gain_text, sizeof gain_text, "%s", live ? "0.0 dB" : "-- dB");
    }

    const int len = (int)strlen(gain_text);
    const int end = transfer_geo.meter_col >= 0 ? transfer_geo.meter_col + 2
                                                : transfer_geo.plot_w;

    if (at + len <= end) {
      daw_screen_area_text(screen, comp, row + transfer_geo.figures,
                           col + end - len, gain_text, len,
                           !live || fabsf(transfer_shown->gain) < 0.05f
                               ? &screen->dim
                           : transfer_shown->gain < 0.0f ? &screen->warn
                                                         : &screen->accent,
                           0);
    }
  }

  if (transfer_geo.axis < 0) {
    return;
  }

  /* the scale: its foot and 0 dB, the meter's name */
  char lo[8];
  snprintf(lo, sizeof lo, "%d", (int)transfer.lo_db);
  daw_screen_area_text(screen, comp, row + transfer_geo.axis, x0, lo,
                       (int)strlen(lo), &screen->dim, 0);
  daw_screen_area_text(screen, comp, row + transfer_geo.axis,
                       x0 + transfer_geo.plot_w - 1, "0", 1, &screen->dim, 0);

  if (transfer_geo.plot_w >= 10) {
    daw_screen_area_text(screen, comp, row + transfer_geo.axis,
                         x0 + transfer_geo.plot_w / 2 - 1, "dB", 2,
                         &screen->dim, 0);
  }

  if (transfer_geo.meter_col >= 0) {
    daw_screen_area_text(screen, comp, row + transfer_geo.axis,
                         col + transfer_geo.meter_col, "GR", 2, &screen->dim,
                         0);
  }
}
