/* A graphic EQ's bars on its panel (ui/bars.h): its curves' tabs over
 * them (the shown one lit, the focused band's figures at the row's end),
 * the shown curve's bands as bars up or down from 0 dB -- a lift in the
 * accent, a cut in the warning's colour, the focused band selected --, the
 * other curve's bands dim dots behind, the output's spectrum behind those
 * (its tap, watched while drawn, as the Parametric EQ's), the dB figures
 * before them and the frequencies under them. The bands are the layout's
 * handle slots (.draw: a drag across them draws the curve). Under kitty
 * the bars are an image (ui/bars.h's paint: to the pixel). */

#include "screen_internal.h"

#include "engine/effects/graphiceq.h"
#include "ui/bars.h"

/* the eighths of a cell a bar fills from a cell's foot, and from its head */
static const char *const LOWER[] = {" ", "▁", "▂", "▃", "▄", "▅", "▆", "▇"};
static const char *const UPPER[] = {" ", "▔", "▔", "▔", "▀", "▀", "▀", "▀"};

/* `device`'s slot (the one longest unseen reused) */
static int bars_slot(SCREEN *screen, const DAW_DEVICE *device) {
  const long long tick = ++screen->bars_tick;
  int at = -1;
  int old = 0;

  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (screen->bars[i].id == device->id) {
      at = i;
      break;
    }

    old = screen->bars[i].seen < screen->bars[old].seen ? i : old;
  }

  if (at < 0) {
    at = old;
    char name[32];

    snprintf(name, sizeof name, "bars-%d", at);
    daw_screen_img_drop(&screen->bars[at].img, name);
    daw_mon_view_free(screen->bars[at].spectrum);
    screen->bars[at].spectrum = daw_mon_view_new(&daw_mon_spectrum_type);
    screen->bars[at].id = device->id;
    screen->bars[at].last_ms = daw_screen_now_ms();
  }

  screen->bars[at].seen = tick;
  return at;
}

void daw_screen_bars_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "bars-%d", i);
    daw_screen_img_drop(&screen->bars[i].img, name);
    daw_mon_view_free(screen->bars[i].spectrum);
    screen->bars[i].spectrum = NULL;
  }
}

/* slot's spectrum on: the instance's tap watched for half a second more
 * and read (none playing: silence, what's shown falling away); its bands,
 * NULL none */
static const float *spectrum(SCREEN *screen, int slot, const DAW_DEVICE *device,
                             uint32_t rate) {
  DAW_MON_VIEW *view = screen->bars[slot].spectrum;
  if (!view) {
    return NULL;
  }

  const long long now = daw_screen_now_ms();
  double dt = (double)(now - screen->bars[slot].last_ms) / 1000.0;

  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  screen->bars[slot].last_ms = now;
  const void *state =
      device->bypass ? NULL : daw_screen_instance(screen, device);
  static float x[2 * DAW_MON_TAP_FRAMES];

  if (state) {
    DAW_MON_TAP *tap = daw_graphiceq_tap(state);
    daw_mon_tap_watch(tap, rate / 2);
    daw_mon_tap_read(tap, x, DAW_MON_TAP_FRAMES);
  }

  daw_mon_view_feed(view, state ? x : NULL, DAW_MON_TAP_FRAMES, rate, dt);
  return daw_mon_view_bands(view);
}

/* the picture `idx` of panel's geometry and bars, 0 none */
static int bars_of(const SCREEN *screen, int panel, int idx, DAW_UI_BARS *bars,
                   DAW_UI_BARS_GEO *bars_geo) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;

  if (!device || idx < 0 || idx >= ui_panel->n_views ||
      ui_panel->views[idx].pic < 0 ||
      !daw_ui_bars(device, &device->type->pictures[ui_panel->views[idx].pic],
                   bars)) {
    return 0;
  }

  daw_ui_bars_geo(ui_panel->views[idx].w, ui_panel->views[idx].h, bars->n,
                  bars_geo);
  return 1;
}

int daw_screen_bars_click(SCREEN *screen, int panel, int pic, int row,
                          int col) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  for (int k = 0; k < ui_panel->n_views; k++) {
    DAW_UI_BARS bars;
    DAW_UI_BARS_GEO bars_geo;

    if (ui_panel->views[k].pic != pic ||
        !bars_of(screen, panel, k, &bars, &bars_geo)) {
      continue;
    }

    const int c = daw_ui_bars_tab(&bars_geo, row - ui_panel->views[k].row,
                                  col - ui_panel->views[k].col);
    if (c >= 0) {
      /* (the focus off its bands: a focused one would pick its curve back) */
      ui_panel->dev->band = c;
      screen->focus = -1;
    }

    return 1;
  }

  return 0;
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

/* the bars in cells: the spectrum, the other curve, the shown one */
static void cells(SCREEN *screen, CTUI_COMPOSITOR *comp,
                  const DAW_DEVICE *device, const DAW_UI_BARS *bars,
                  const DAW_UI_BARS_GEO *bars_geo, const float *bands,
                  int focus, int row0, int x0, int off) {
  const int h = bars_geo->plot_h;
  const int half = h / 2;

  if (bands && h <= 64) {
    for (int k = 0; k < bars->n; k++) {
      const float hz = daw_ui_bars_hz(k);
      const float level =
          bands[daw_mon_band_at(hz < 20.0f ? 20.0f : (hz > 2e4f ? 2e4f : hz))];
      double t = (level + 90.0) / 90.0;
      t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
      const int eighths = (int)lround(t * h * 8);

      for (int y = 0; y < h; y++) {
        const int left = eighths - 8 * (h - 1 - y);
        if (left > 0) {
          daw_screen_area_text(screen, comp, row0 + y,
                               x0 + daw_ui_bars_col(bars_geo, bars->n, k),
                               left >= 8 ? "█" : LOWER[left], 1, &screen->spec,
                               0);
        }
      }
    }
  }

  for (int k = 0; k < bars->n; k++) {
    const int x = x0 + daw_ui_bars_col(bars_geo, bars->n, k);
    /* the other curve's band: a dot at its row */
    const double up = (device->params[bars->other[k]] + bars->range) /
                      (2.0 * bars->range) * (h - 1);
    daw_screen_area_text(screen, comp, row0 + h - 1 - (int)lround(up), x, "•",
                         1, &screen->dim, 0);
    const float db = device->params[bars->param[k]];
    const int e = daw_ui_bars_eighths(db, bars->range, h);
    const CTUI_CELL *style = k == focus ? &screen->sel
                             : off      ? &screen->dim
                             : e >= 0   ? &screen->accent
                                        : &screen->warn;

    if (e == 0) {
      daw_screen_area_text(screen, comp, row0 + half - 1, x, "▁", 1,
                           k == focus ? &screen->sel : &screen->dim, 0);
    }

    for (int i = 0; e > 0 && i < half && e - 8 * i > 0; i++) {
      const int left = e - 8 * i;
      daw_screen_area_text(screen, comp, row0 + half - 1 - i, x,
                           left >= 8 ? "█" : LOWER[left], 1, style, 0);
    }

    for (int i = 0; e < 0 && i < h - half && -e - 8 * i > 0; i++) {
      const int left = -e - 8 * i;
      daw_screen_area_text(screen, comp, row0 + half + i, x,
                           left >= 8 ? "█" : UPPER[left], 1, style, 0);
    }
  }
}

void daw_screen_bars_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                             int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  DAW_UI_BARS bars;
  DAW_UI_BARS_GEO bars_geo;

  if (!bars_of(screen, panel, idx, &bars, &bars_geo)) {
    return;
  }

  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  const DAW_TRACK *track = daw_screen_track(screen);
  const int off = device->bypass || (track && track->frozen);
  const int row0 = row + bars_geo.plot_row;
  const int x0 = col + bars_geo.plot_col;
  int focus = -1;

  for (int j = 0; j < bars.n; j++) {
    const int i = slot_of(screen, panel, bars.param[j]);
    focus = i >= 0 && i == screen->focus ? j : focus;
  }

  const int slot = bars_slot(screen, device);
  const float *bands = spectrum(screen, slot, device, screen->p->rate);
  DAW_SCREEN_BAND_IMG *image = &screen->bars[slot].img;
  int cell_w;
  int ch;
  int drawn = 0;
  unsigned char *px = daw_screen_img_pixels(
      screen, image, row0, x0, bars_geo.plot_w, bars_geo.plot_h, &cell_w, &ch);

  if (px) {
    daw_ui_bars_paint(device, &bars, &bars_geo, bands, focus, off,
                      &daw_ui_bars_colors, cell_w, ch, px);
    char name[32];

    snprintf(name, sizeof name, "bars-%d", slot);
    drawn = daw_screen_img_put(screen, comp, image, name, row0, x0,
                               bars_geo.plot_w, bars_geo.plot_h);
  }

  if (!drawn) {
    cells(screen, comp, device, &bars, &bars_geo, bands, focus, row0, x0, off);
  }

  /* the dB figures: the top, 0 dB (the row over it), the foot */
  if (bars_geo.plot_col > 0) {
    char top[8];
    char foot[8];

    snprintf(top, sizeof top, "+%d", (int)bars.range);
    snprintf(foot, sizeof foot, "-%d", (int)bars.range);
    daw_screen_area_text(screen, comp, row0, col, top, DAW_UI_BARS_LABEL_W - 1,
                         &screen->dim, 0);
    daw_screen_area_text(screen, comp,
                         row0 + bars_geo.plot_h / 2 - (bars_geo.plot_h > 2),
                         col, "0", DAW_UI_BARS_LABEL_W - 1, &screen->dim, 0);
    daw_screen_area_text(screen, comp, row0 + bars_geo.plot_h - 1, col, foot,
                         DAW_UI_BARS_LABEL_W - 1, &screen->dim, 0);
  }

  /* the tabs, the focused band's figures */
  if (bars_geo.tabs >= 0) {
    for (int cv = 0; cv < 2; cv++) {
      daw_screen_area_text(
          screen, comp, row + bars_geo.tabs, col + bars_geo.tab_col[cv],
          daw_ui_bars_name(device, cv), bars_geo.tab_w[cv] - 1,
          cv == bars.curve ? (off ? &screen->text : &screen->accent)
                           : &screen->dim,
          0);
    }

    if (focus >= 0) {
      char value[32];
      char figure[64];

      daw_screen_param_text(screen, device, bars.param[focus],
                            device->params[bars.param[focus]], value,
                            sizeof value);
      snprintf(figure, sizeof figure, "%s  %s",
               device->type->params[bars.param[focus]].short_name, value);
      const int len = (int)strlen(figure);
      const int end = bars_geo.plot_col + bars_geo.plot_w;

      if (bars_geo.tab_col[1] + bars_geo.tab_w[1] + len <= end) {
        daw_screen_area_text(screen, comp, row + bars_geo.tabs, col + end - len,
                             figure, len, &screen->sel, 0);
      }
    }
  }

  if (bars_geo.axis < 0) {
    return;
  }

  /* the frequencies: 20, 100, 1k, 10k under their bands */
  static const struct {
    int band;
    const char *s;
  } TICKS[] = {{0, "20"}, {7, "100"}, {17, "1k"}, {27, "10k"}};
  daw_screen_area_text(screen, comp, row + bars_geo.axis, col, "Hz",
                       bars_geo.plot_col, &screen->dim, 0);
  int free = 0;

  for (size_t i = 0; i < sizeof TICKS / sizeof *TICKS; i++) {
    const int len = (int)strlen(TICKS[i].s);
    int x = daw_ui_bars_col(&bars_geo, bars.n, TICKS[i].band);

    x = x < free ? free : x;
    if (x + len <= bars_geo.plot_w) {
      daw_screen_area_text(screen, comp, row + bars_geo.axis, x0 + x,
                           TICKS[i].s, len, &screen->dim, 0);
    }

    free = x + len + 1;
  }
}
