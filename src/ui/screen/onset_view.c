/* A transient shaper's picture on its panel (ui/onset.h): what it does to
 * a hit, in braille -- the hit dim, the shaped over it (lit where it's
 * raised, in the warning's colour where it's cut) --, its attack, pump and
 * sustain as ◆ at their heights in their stretches (named under it);
 * under that, live, the gain it's putting on over the last moments, a
 * line about the middle. Their values over it, the gain now at the end.
 * The handles are the layout's slots (DAW_UI_SLOT_HANDLE), the focused one
 * selected. Under kitty the shape and the history are images (ui/onset.h's
 * paints: to the pixel), as the band display's. */

#include "screen_internal.h"

#include "ui/onset.h"

/* `device`'s readings as shown, dt on (the slot longest unseen reused) */
static int shown(SCREEN *screen, const DAW_DEVICE *device) {
  const long long tick = ++screen->onsets_tick;
  const long long now = daw_screen_now_ms();
  int at = -1;
  int old = 0;

  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (screen->onsets[i].id == device->id) {
      at = i;
      break;
    }

    old = screen->onsets[i].seen < screen->onsets[old].seen ? i : old;
  }

  if (at < 0) {
    at = old;
    for (int j = 0; j < 2; j++) {
      char name[32];
      snprintf(name, sizeof name, "onset-%d-%d", at, j);
      daw_screen_img_drop(&screen->onsets[at].img[j], name);
    }

    memset(&screen->onsets[at], 0, sizeof screen->onsets[at]);
    screen->onsets[at].id = device->id;
    screen->onsets[at].last_ms = now;
  }

  screen->onsets[at].seen = tick;
  double dt = (double)(now - screen->onsets[at].last_ms) / 1000.0;

  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  screen->onsets[at].last_ms = now;
  daw_ui_onset_update(&screen->onsets[at].v,
                      device->bypass ? NULL
                                     : daw_screen_instance(screen, device),
                      screen->p->rate, dt);

  return at;
}

void daw_screen_onset_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    for (int j = 0; j < 2; j++) {
      char name[32];
      snprintf(name, sizeof name, "onset-%d-%d", i, j);
      daw_screen_img_drop(&screen->onsets[i].img[j], name);
    }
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

/* a braille cell's dot (dx 0..1 across, dy 0..3 down) */
static uint32_t dot(int dx, int dy) {
  static const uint32_t BITS[2][4] = {{0x01, 0x02, 0x04, 0x40},
                                      {0x08, 0x10, 0x20, 0x80}};
  return BITS[dx][dy];
}

/* a line through 2 w dot columns at dot rows y (from the top, 4 h of
 * them; < 0 none there), unbroken, into w x h cells' bits */
static void line(const int *y, int w, int h, uint32_t *cells) {
  int last = -1;
  for (int j = 0; j < 2 * w; j++) {
    if (y[j] < 0) {
      last = -1;
      continue;
    }

    int part = y[j] > 4 * h - 1 ? 4 * h - 1 : y[j];
    int a = last < 0 ? part : (last < part ? last + 1 : part);
    int b = last < 0 ? part : (last > part ? last - 1 : part);

    a = a > part ? part : a;
    b = b < part ? part : b;

    for (int r = a; r <= b; r++) {
      cells[(size_t)(r / 4) * (size_t)w + (size_t)(j / 2)] |= dot(j % 2, r % 4);
    }

    last = part;
  }
}

/* the shape in cells */
static void shape_cells(SCREEN *screen, CTUI_COMPOSITOR *comp,
                        const DAW_DEVICE *device,
                        const DAW_UI_ONSET_GEO *onset_geo, int row, int col,
                        int off) {
  const int w = onset_geo->w;
  const int h = onset_geo->shape_h;
  uint32_t hc[128 * 32];
  uint32_t screen_col[128 * 32];
  float hit[256];
  float shaped[256];
  int hy[256] = {0};
  int sy[256] = {0};

  if ((size_t)w * (size_t)h > sizeof hc / sizeof *hc || 2 * w > 256 ||
      !daw_ui_onset_response(device, screen->p->rate, 2 * w, hit, shaped)) {
    return;
  }

  for (int j = 0; j < 2 * w; j++) {
    hy[j] = (int)floor((h - 0.5 - daw_ui_onset_y(hit[j], h)) * 4.0);
    sy[j] = isfinite(shaped[j])
                ? (int)floor((h - 0.5 - daw_ui_onset_y(shaped[j], h)) * 4.0)
                : 4 * h - 1;
    hy[j] = hy[j] < 0 ? 0 : hy[j];
    sy[j] = sy[j] < 0 ? 0 : sy[j];
  }

  memset(hc, 0, sizeof hc);
  memset(screen_col, 0, sizeof screen_col);
  line(hy, w, h, hc);
  line(sy, w, h, screen_col);
  const int row0 = row + onset_geo->shape_row;
  const int x0 = col + onset_geo->col;

  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const size_t i = (size_t)y * (size_t)w + (size_t)x;
      char text[5];

      if (screen_col[i]) {
        const float dd =
            (shaped[2 * x] - hit[2 * x]) + (shaped[2 * x + 1] - hit[2 * x + 1]);
        utf8(0x2800 + screen_col[i], text);
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, text, 1,
                             off          ? &screen->dim
                             : dd > 0.1f  ? &screen->accent
                             : dd < -0.1f ? &screen->warn
                                          : &screen->text,
                             0);
      }

      else if (hc[i]) {
        utf8(0x2800 + hc[i], text);
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, text, 1,
                             &screen->dim, 0);
      }
    }
  }
}

/* the history in cells: the gain a line about the middle */
static void hist_cells(SCREEN *screen, CTUI_COMPOSITOR *comp,
                       const DAW_UI_ONSET_SHOWN *onset_shown,
                       const DAW_UI_ONSET_GEO *onset_geo, int row, int col,
                       int off) {
  const int w = onset_geo->w;
  const int h = onset_geo->hist_h;
  uint32_t cells[128 * 16];
  int y[256] = {0};

  if ((size_t)w * (size_t)h > sizeof cells / sizeof *cells || 2 * w > 256) {
    return;
  }

  const double mid = (4 * h - 1) / 2.0;
  for (int j = 0; j < 2 * w; j++) {
    const int e = (int)((long)DAW_TS_TRACE * j / (2 * w));
    double t = onset_shown->live && !off
                   ? onset_shown->gain[e] / DAW_UI_ONSET_GAIN_DB
                   : 0.0;

    t = t < -1.0 ? -1.0 : (t > 1.0 ? 1.0 : t);
    y[j] = (int)lround(mid - t * mid);
  }

  memset(cells, 0, sizeof cells);
  line(y, w, h, cells);
  const float now = daw_ui_onset_gain_now(onset_shown);

  for (int r = 0; r < h; r++) {
    for (int x = 0; x < w; x++) {
      const uint32_t cell = cells[(size_t)r * (size_t)w + (size_t)x];
      if (!cell) {
        continue;
      }

      char glyph[5];
      utf8(0x2800 + cell, glyph);
      daw_screen_area_text(screen, comp, row + onset_geo->hist_row + r,
                           col + onset_geo->col + x, glyph, 1,
                           off || !onset_shown->live ? &screen->dim
                           : now > 0.05f             ? &screen->accent
                           : now < -0.05f            ? &screen->warn
                                                     : &screen->dim,
                           0);
    }
  }
}

void daw_screen_onset_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                              int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  DAW_UI_ONSET onset;

  if (!daw_ui_onset(device, &device->type->pictures[ui_panel->views[idx].pic],
                    &onset)) {
    return;
  }

  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  DAW_UI_ONSET_GEO onset_geo;
  daw_ui_onset_geo(ui_panel->views[idx].w, ui_panel->views[idx].h, &onset_geo);

  const DAW_TRACK *track = daw_screen_track(screen);
  const int off = device->bypass || (track && track->frozen);
  const int slot = shown(screen, device);
  const DAW_UI_ONSET_SHOWN *onset_shown = &screen->onsets[slot].v;
  const uint32_t param[3] = {onset.attack, onset.pump, onset.sustain};
  int focus = -1;

  for (int j = 0; j < 3; j++) {
    const int i = slot_of(screen, panel, param[j]);
    focus = i >= 0 && i == screen->focus ? j : focus;
  }

  const int x0 = col + onset_geo.col;
  /* the shape: an image, or cells */
  int cell_w;
  int ch;
  int drawn = 0;
  char name[32];
  DAW_SCREEN_BAND_IMG *image = &screen->onsets[slot].img[0];
  unsigned char *px =
      daw_screen_img_pixels(screen, image, row + onset_geo.shape_row, x0,
                            onset_geo.w, onset_geo.shape_h, &cell_w, &ch);

  if (px) {
    daw_ui_onset_paint_shape(device, &onset, screen->p->rate, focus, off,
                             &daw_ui_onset_colors, onset_geo.pump_col,
                             onset_geo.sustain_col, onset_geo.w,
                             onset_geo.shape_h, cell_w, ch, px);
    snprintf(name, sizeof name, "onset-%d-0", slot);
    drawn =
        daw_screen_img_put(screen, comp, image, name, row + onset_geo.shape_row,
                           x0, onset_geo.w, onset_geo.shape_h);
  }

  if (!drawn) {
    shape_cells(screen, comp, device, &onset_geo, row, col, off);
    /* the handles: ◆ at their heights in their stretches' middles */
    const int from[3] = {0, onset_geo.pump_col, onset_geo.sustain_col};
    const int to[3] = {onset_geo.pump_col, onset_geo.sustain_col, onset_geo.w};

    for (int j = 0; j < 3; j++) {
      const int i = slot_of(screen, panel, param[j]);
      if (i < 0) {
        continue;
      }

      const DAW_UI_SLOT *ui_slot = &screen->lo.slot[i];
      const int y =
          (int)lround(daw_ui_handle_x(ui_slot, device->params[param[j]]));

      daw_screen_area_text(
          screen, comp, row + onset_geo.shape_row + onset_geo.shape_h - 1 - y,
          x0 + (from[j] + to[j]) / 2, "◆", 1,
          j == focus ? &screen->sel
          : off      ? &screen->dim
                     : &screen->accent,
          0);
    }
  }

  /* the history: an image, or cells */
  if (onset_geo.hist_row >= 0) {
    drawn = 0;
    image = &screen->onsets[slot].img[1];
    px = daw_screen_img_pixels(screen, image, row + onset_geo.hist_row, x0,
                               onset_geo.w, onset_geo.hist_h, &cell_w, &ch);

    if (px) {
      daw_ui_onset_paint_history(onset_shown->live ? onset_shown : NULL, off,
                                 &daw_ui_onset_colors, onset_geo.w,
                                 onset_geo.hist_h, cell_w, ch, px);
      snprintf(name, sizeof name, "onset-%d-1", slot);
      drawn = daw_screen_img_put(screen, comp, image, name,
                                 row + onset_geo.hist_row, x0, onset_geo.w,
                                 onset_geo.hist_h);
    }

    if (!drawn) {
      hist_cells(screen, comp, onset_shown, &onset_geo, row, col, off);
    }
  }

  /* the stretches' names and the span */
  if (onset_geo.axis >= 0) {
    static const char *const NAME[3] = {"atk", "pump", "sustain"};
    const int from[3] = {0, onset_geo.pump_col, onset_geo.sustain_col};
    const int to[3] = {onset_geo.pump_col, onset_geo.sustain_col, onset_geo.w};

    for (int j = 0; j < 3; j++) {
      const int len = (int)strlen(NAME[j]);
      if (len <= to[j] - from[j]) {
        daw_screen_area_text(screen, comp, row + onset_geo.axis, x0 + from[j],
                             NAME[j], len,
                             j == focus ? &screen->sel : &screen->dim, 0);
      }
    }

    char span[16];
    snprintf(span, sizeof span, "%.1f s",
             (double)DAW_UI_ONSET_SPAN_MS / 1000.0);
    const int len = (int)strlen(span);

    if (onset_geo.w - (onset_geo.sustain_col + 8) >= len) {
      daw_screen_area_text(screen, comp, row + onset_geo.axis,
                           x0 + onset_geo.w - len, span, len, &screen->dim, 0);
    }
  }

  /* the three values, the gain now at the end */
  if (onset_geo.figures >= 0) {
    static const char *const TAG[3] = {"atk", "pump", "sus"};
    int at = 0;

    for (int j = 0; j < 3; j++) {
      char figure[24];
      snprintf(figure, sizeof figure, j == 1 ? "%s %.0f" : "%s %+.0f", TAG[j],
               (double)device->params[param[j]]);
      const int len = (int)strlen(figure);

      if (at + len > onset_geo.w) {
        break;
      }

      daw_screen_area_text(screen, comp, row + onset_geo.figures, x0 + at,
                           figure, len,
                           j == focus ? &screen->sel : &screen->dim, 0);
      at += len + 1;
    }

    const float now = daw_ui_onset_gain_now(onset_shown);
    char gain_text[24];
    const int live = !off && onset_shown->live;

    if (live && fabsf(now) >= 0.05f) {
      snprintf(gain_text, sizeof gain_text, "%+.1f dB", (double)now);
    }

    else {
      snprintf(gain_text, sizeof gain_text, "%s", live ? "0.0 dB" : "-- dB");
    }

    const int len = (int)strlen(gain_text);
    if (at + len <= onset_geo.w) {
      daw_screen_area_text(screen, comp, row + onset_geo.figures,
                           x0 + onset_geo.w - len, gain_text, len,
                           !live || fabsf(now) < 0.05f ? &screen->dim
                           : now > 0.0f                ? &screen->accent
                                                       : &screen->warn,
                           0);
    }
  }
}
