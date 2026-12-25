/* A vocoder's filterbank on its panel (ui/filterbank.h): each band a bar
 * at its centre of the modulator's envelope there, live (green; dim under
 * the gate: silenced), a band's foot ▁ while it's quiet; its low and high
 * ▼ over the plot with a line down, its gate ┄ across with ◀ at its end;
 * the range and the gate in figures over it, the frequencies under it.
 * The handles are the layout's slots (DAW_UI_SLOT_HANDLE), the focused
 * one selected. Under kitty the plot is an image (ui/filterbank.h's
 * paint: to the pixel), as the band display's. */

#include "screen_internal.h"

#include "ui/filterbank.h"

/* the eighths of a cell a bar fills from a cell's foot */
static const char *const LOWER[] = {" ", "▁", "▂", "▃", "▄", "▅", "▆", "▇"};

/* `device`'s readings as shown, dt on (the slot longest unseen reused) */
static int shown(SCREEN *screen, const DAW_DEVICE *device) {
  const long long tick = ++screen->fbanks_tick;
  const long long now = daw_screen_now_ms();
  int at = -1;
  int old = 0;

  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (screen->fbanks[i].id == device->id) {
      at = i;
      break;
    }

    old = screen->fbanks[i].seen < screen->fbanks[old].seen ? i : old;
  }

  if (at < 0) {
    at = old;
    char name[32];

    snprintf(name, sizeof name, "fbank-%d", at);
    daw_screen_img_drop(&screen->fbanks[at].img, name);
    memset(&screen->fbanks[at], 0, sizeof screen->fbanks[at]);
    screen->fbanks[at].id = device->id;
    screen->fbanks[at].last_ms = now;
  }

  screen->fbanks[at].seen = tick;
  double dt = (double)(now - screen->fbanks[at].last_ms) / 1000.0;

  dt = dt < 0.0 ? 0.0 : (dt > 1.0 ? 1.0 : dt);
  screen->fbanks[at].last_ms = now;
  daw_ui_fbank_update(
      &screen->fbanks[at].v,
      device->bypass ? NULL : daw_screen_instance(screen, device), dt);

  return at;
}

void daw_screen_fbank_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "fbank-%d", i);
    daw_screen_img_drop(&screen->fbanks[i].img, name);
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

/* the plot in cells */
static void cells(SCREEN *screen, CTUI_COMPOSITOR *comp,
                  const DAW_DEVICE *device, const DAW_UI_FBANK *fbank,
                  const DAW_UI_FBANK_GEO *fbank_geo,
                  const DAW_UI_FBANK_SHOWN *fbank_shown, int focus, int row0,
                  int x0, int off) {
  const int w = fbank_geo->plot_w;
  const int h = fbank_geo->plot_h;
  float db[256];
  int band[256];

  if (w > 256) {
    return;
  }

  daw_ui_fbank_columns(device, off ? NULL : fbank_shown, w, db, band);
  const float gate = device->params[fbank->gate];
  const int xl = (int)lround(daw_ui_fbank_x(device->params[fbank->low], w));
  const int xh = (int)lround(daw_ui_fbank_x(device->params[fbank->high], w));
  const int gy = gate > DAW_UI_FBANK_LO_DB
                     ? h - 1 - (int)lround(daw_ui_fbank_y(gate, h))
                     : -1;

  for (int x = 0; x < w; x++) {
    /* a cell's eighths up from the plot's foot, as the handles' scale
     * puts a level at a row's middle */
    const int eighths =
        isfinite(db[x]) ? (int)lround((daw_ui_fbank_y(db[x], h) + 0.5) * 8) : 0;
    const CTUI_CELL *style =
        off || db[x] < gate ? &screen->dim : &screen->zone[0];

    for (int y = 0; y < h; y++) {
      const int left = eighths - 8 * (h - 1 - y);
      const char *glyph = left >= 8               ? "█"
                          : left > 0              ? LOWER[left]
                          : y == gy               ? "┄"
                          : (x == xl || x == xh)  ? "┊"
                          : y == h - 1 && band[x] ? "▁"
                                                  : NULL;

      if (glyph) {
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, glyph, 1,
                             left > 0 ? style
                             : y == gy
                                 ? (focus == 2 ? &screen->sel : &screen->warn)
                             : (x == xl || x == xh) ? &screen->accent
                                                    : &screen->dim,
                             0);
      }
    }
  }

  daw_screen_area_text(screen, comp, row0, x0 + xl, "▼", 1,
                       focus == 0 ? &screen->sel
                       : off      ? &screen->dim
                                  : &screen->accent,
                       0);
  daw_screen_area_text(screen, comp, row0, x0 + xh, "▼", 1,
                       focus == 1 ? &screen->sel
                       : off      ? &screen->dim
                                  : &screen->accent,
                       0);
  daw_screen_area_text(screen, comp, row0 + (gy >= 0 ? gy : h - 1), x0 + w - 1,
                       "◀", 1,
                       focus == 2 ? &screen->sel
                       : gy < 0   ? &screen->dim
                                  : &screen->warn,
                       0);
}

void daw_screen_fbank_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                              int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  DAW_UI_FBANK fbank;

  if (!daw_ui_fbank(device, &device->type->pictures[ui_panel->views[idx].pic],
                    &fbank)) {
    return;
  }

  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  DAW_UI_FBANK_GEO fbank_geo;
  daw_ui_fbank_geo(ui_panel->views[idx].w, ui_panel->views[idx].h, &fbank_geo);

  const DAW_TRACK *track = daw_screen_track(screen);
  const int off = device->bypass || (track && track->frozen);
  const int slot = shown(screen, device);
  const DAW_UI_FBANK_SHOWN *fbank_shown = &screen->fbanks[slot].v;
  const uint32_t params[3] = {fbank.low, fbank.high, fbank.gate};
  int focus = -1;

  for (int j = 0; j < 3; j++) {
    const int i = slot_of(screen, panel, params[j]);
    focus = i >= 0 && i == screen->focus ? j : focus;
  }

  const int row0 = row + fbank_geo.plot_row;
  const int x0 = col + fbank_geo.plot_col;
  DAW_SCREEN_BAND_IMG *image = &screen->fbanks[slot].img;
  int cell_w;
  int ch;
  int drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(screen, image, row0, x0, fbank_geo.plot_w,
                            fbank_geo.plot_h, &cell_w, &ch);

  if (px) {
    daw_ui_fbank_paint(device, &fbank, fbank_shown, focus, off,
                       &daw_ui_fbank_colors, fbank_geo.plot_w, fbank_geo.plot_h,
                       cell_w, ch, px);
    char name[32];

    snprintf(name, sizeof name, "fbank-%d", slot);
    drawn = daw_screen_img_put(screen, comp, image, name, row0, x0,
                               fbank_geo.plot_w, fbank_geo.plot_h);
  }

  if (!drawn) {
    cells(screen, comp, device, &fbank, &fbank_geo, fbank_shown, focus, row0,
          x0, off);
  }

  /* the range, the gate */
  if (fbank_geo.figures >= 0) {
    char lo[24];
    char hi[24];
    char gate_text[24];
    char figure[64];

    daw_screen_param_text(screen, device, fbank.low, device->params[fbank.low],
                          lo, sizeof lo);
    daw_screen_param_text(screen, device, fbank.high,
                          device->params[fbank.high], hi, sizeof hi);
    snprintf(figure, sizeof figure, "%s - %s", lo, hi);
    daw_screen_area_text(
        screen, comp, row + fbank_geo.figures, x0, figure, fbank_geo.plot_w,
        focus == 0 || focus == 1 ? &screen->sel : &screen->dim, 0);

    if (device->params[fbank.gate] > DAW_UI_FBANK_LO_DB) {
      snprintf(gate_text, sizeof gate_text, "gate %.0f",
               (double)device->params[fbank.gate]);
    }

    else {
      snprintf(gate_text, sizeof gate_text, "gate off");
    }

    const int len = (int)strlen(gate_text);
    if ((int)strlen(figure) + 1 + len <= fbank_geo.plot_w) {
      daw_screen_area_text(screen, comp, row + fbank_geo.figures,
                           x0 + fbank_geo.plot_w - len, gate_text, len,
                           focus == 2 ? &screen->sel : &screen->dim, 0);
    }
  }

  if (fbank_geo.axis < 0) {
    return;
  }

  static const struct {
    float hz;
    const char *s;
  } TICKS[] = {{100.0f, "100"}, {1000.0f, "1k"}, {10000.0f, "10k"}};
  daw_screen_area_text(screen, comp, row + fbank_geo.axis, x0, "Hz", 2,
                       &screen->dim, 0);
  int free = 3;

  for (size_t i = 0; i < sizeof TICKS / sizeof *TICKS; i++) {
    const int len = (int)strlen(TICKS[i].s);
    int x =
        (int)lround(daw_ui_fbank_x(TICKS[i].hz, fbank_geo.plot_w)) - len / 2;

    x = x < free ? free : x;
    if (x + len <= fbank_geo.plot_w) {
      daw_screen_area_text(screen, comp, row + fbank_geo.axis, x0 + x,
                           TICKS[i].s, len, &screen->dim, 0);
    }

    free = x + len + 1;
  }
}
