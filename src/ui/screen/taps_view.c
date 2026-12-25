/* A delay's repeats on its panel (ui/taps.h): its response to an impulse,
 * the left's repeats up from the middle and the right's down, in block
 * eighths; its times ▼ over the left's half and ▲ under the right's (one
 * over both while linked, none while synced), its feedback ◀ at the
 * plot's end. Their values over it (the divisions while synced) with its
 * ping pong, the times under it. The handles are the layout's slots
 * (DAW_UI_SLOT_HANDLE), the focused one selected. Under kitty the plot is
 * an image (ui/taps.h's paint: to the pixel), as the band display's. */

#include "screen_internal.h"

#include "engine/effects/effects.h"
#include "ui/taps.h"

/* the eighths of a cell a bar fills from a cell's foot, and from its head */
static const char *const LOWER[] = {" ", "▁", "▂", "▃", "▄", "▅", "▆", "▇"};
static const char *const UPPER[] = {" ", "▔", "▔", "▀", "▀", "▀", "▀", "█"};

/* `device`'s slot (the one longest unseen reused) */
static int slot(SCREEN *screen, const DAW_DEVICE *device) {
  const long long tick = ++screen->taps_tick;
  int at = -1;
  int old = 0;

  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (screen->taps[i].id == device->id) {
      at = i;
      break;
    }

    old = screen->taps[i].seen < screen->taps[old].seen ? i : old;
  }

  if (at < 0) {
    at = old;
    char name[32];

    snprintf(name, sizeof name, "taps-%d", at);
    daw_screen_img_drop(&screen->taps[at].img, name);
    memset(&screen->taps[at], 0, sizeof screen->taps[at]);
    screen->taps[at].id = device->id;
  }

  screen->taps[at].seen = tick;
  return at;
}

void daw_screen_taps_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "taps-%d", i);
    daw_screen_img_drop(&screen->taps[i].img, name);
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
                  const DAW_DEVICE *device, const DAW_UI_TAPS *taps,
                  const DAW_UI_TAPS_GEO *taps_geo,
                  const DAW_UI_TAPS_RESPONSE *taps_response, int focus, int row,
                  int col, int off) {
  const int row0 = row + taps_geo->plot_row;
  const int x0 = col + taps_geo->plot_col;
  const int lane_h = taps_geo->lane_h;
  const int rh = taps_geo->plot_h - taps_geo->lane_h;
  const CTUI_CELL *bar = off ? &screen->dim : &screen->accent;
  int line_l = -1;
  int line_r = -1;

  if (!taps->synced) {
    line_l = (int)lround(
        daw_ui_taps_x(device->params[taps->left], taps_geo->plot_w));
    line_r = taps->linked ? line_l
                          : (int)lround(daw_ui_taps_x(
                                device->params[taps->right], taps_geo->plot_w));
  }

  /* (heights against the loudest repeat's) */
  float top = 0.0f;
  for (int i = 0; taps_response && i < taps_response->n; i++) {
    top = taps_response->left[i] > top ? taps_response->left[i] : top;
    top = taps_response->right[i] > top ? taps_response->right[i] : top;
  }

  top = top > 0.0f ? top : 1.0f;
  for (int x = 0; x < taps_geo->plot_w; x++) {
    float peak_l = 0.0f;
    float peak_r = 0.0f;

    if (taps_response) {
      /* the cell's points' loudest (its middle at daw_ui_taps_x's) */
      const double t0 = (x - 0.5) / (taps_geo->plot_w - 1);
      const double t1 = (x + 0.5) / (taps_geo->plot_w - 1);
      const int a = t0 < 0.0 ? 0 : (int)(t0 * taps_response->n);
      const int b = (int)(t1 * taps_response->n);

      for (int i = a; i < (b > a ? b : a + 1) && i < taps_response->n; i++) {
        peak_l =
            taps_response->left[i] > peak_l ? taps_response->left[i] : peak_l;
        peak_r =
            taps_response->right[i] > peak_r ? taps_response->right[i] : peak_r;
      }
    }

    const int el = (int)lround(daw_ui_taps_height(peak_l / top) * lane_h * 8);
    const int er = (int)lround(daw_ui_taps_height(peak_r / top) * rh * 8);

    for (int y = 0; y < lane_h; y++) {
      const int left = el - 8 * (lane_h - 1 - y);
      if (left > 0) {
        daw_screen_area_text(screen, comp, row0 + y, x0 + x,
                             left >= 8 ? "█" : LOWER[left], 1, bar, 0);
      }

      else if (x == line_l) {
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, "┊", 1,
                             &screen->dim, 0);
      }
    }

    for (int y = 0; y < rh; y++) {
      const int left = er - 8 * y;
      if (left > 0) {
        daw_screen_area_text(screen, comp, row0 + lane_h + y, x0 + x,
                             left >= 8 ? "█" : UPPER[left], 1, bar, 0);
      }

      else if (x == line_r) {
        daw_screen_area_text(screen, comp, row0 + lane_h + y, x0 + x, "┊", 1,
                             &screen->dim, 0);
      }
    }
  }

  /* the handles' marks */
  if (!taps->synced) {
    daw_screen_area_text(screen, comp, row0, x0 + line_l, "▼", 1,
                         focus == 0 ? &screen->sel
                         : off      ? &screen->dim
                                    : &screen->accent,
                         0);
    if (!taps->linked) {
      daw_screen_area_text(screen, comp, row0 + taps_geo->plot_h - 1,
                           x0 + line_r, "▲", 1,
                           focus == 1 ? &screen->sel
                           : off      ? &screen->dim
                                      : &screen->accent,
                           0);
    }
  }

  double t = device->params[taps->feedback] /
             (taps->fb_max > 0.0f ? taps->fb_max : 1.0f);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  const int fy = (int)lround(t * (taps_geo->plot_h - 1));

  daw_screen_area_text(screen, comp, row0 + taps_geo->plot_h - 1 - fy,
                       x0 + taps_geo->plot_w - 1, "◀", 1,
                       focus == 2 ? &screen->sel
                       : off      ? &screen->dim
                                  : &screen->accent,
                       0);
}

void daw_screen_taps_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                             int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  DAW_UI_TAPS taps;

  if (!daw_ui_taps(device, &device->type->pictures[ui_panel->views[idx].pic],
                   &taps)) {
    return;
  }

  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  DAW_UI_TAPS_GEO taps_geo;
  daw_ui_taps_geo(ui_panel->views[idx].w, ui_panel->views[idx].h, &taps_geo);

  const DAW_TRACK *track = daw_screen_track(screen);
  const int off = device->bypass || (track && track->frozen);
  const int at = slot(screen, device);
  const double bpm =
      daw_tempo_bpm_milli(daw_tempo_map_point(&screen->p->tempo, 0)->rate,
                          screen->p->rate) /
      1000.0;
  const uint32_t param[3] = {taps.left, taps.right, taps.feedback};
  int focus = -1;

  for (int j = 0; j < 3; j++) {
    const int i = slot_of(screen, panel, param[j]);
    focus = i >= 0 && i == screen->focus ? j : focus;
  }

  /* the plot: an image, or cells */
  const int row0 = row + taps_geo.plot_row;
  const int x0 = col + taps_geo.plot_col;
  DAW_SCREEN_BAND_IMG *image = &screen->taps[at].img;
  int cell_w;
  int ch;
  int drawn = 0;
  unsigned char *px = daw_screen_img_pixels(
      screen, image, row0, x0, taps_geo.plot_w, taps_geo.plot_h, &cell_w, &ch);

  if (px) {
    const DAW_UI_TAPS_RESPONSE *taps_response =
        daw_ui_taps_response(&screen->taps[at].r, device, screen->p->rate, bpm,
                             taps_geo.plot_w * cell_w);
    daw_ui_taps_paint(device, &taps, taps_response, focus, off,
                      &daw_ui_taps_colors, taps_geo.plot_w, taps_geo.plot_h,
                      taps_geo.lane_h, cell_w, ch, px);
    char name[32];

    snprintf(name, sizeof name, "taps-%d", at);
    drawn = daw_screen_img_put(screen, comp, image, name, row0, x0,
                               taps_geo.plot_w, taps_geo.plot_h);
  }

  if (!drawn) {
    const DAW_UI_TAPS_RESPONSE *taps_response = daw_ui_taps_response(
        &screen->taps[at].r, device, screen->p->rate, bpm, 4 * taps_geo.plot_w);
    cells(screen, comp, device, &taps, &taps_geo, taps_response, focus, row,
          col, off);
  }

  /* the times (the divisions while synced) and the feedback, the ping
   * pong at the end */
  if (taps_geo.figures >= 0) {
    char fl[24];
    char fr[24];
    char ff[24];

    if (taps.synced) {
      snprintf(fl, sizeof fl, "%s",
               daw_delay_divs[(int)device->params[DLY_DIV_L] % DAW_DELAY_DIVS]);
      snprintf(fr, sizeof fr, "%s",
               daw_delay_divs[(int)device->params[taps.linked ? DLY_DIV_L
                                                              : DLY_DIV_R] %
                              DAW_DELAY_DIVS]);
    }

    else {
      snprintf(fl, sizeof fl, "▼%.0f", (double)device->params[taps.left]);
      snprintf(fr, sizeof fr, "▲%.0f",
               (double)device->params[taps.linked ? taps.left : taps.right]);
    }

    snprintf(ff, sizeof ff, "◀%.0f%%", (double)device->params[taps.feedback]);
    /* (columns, not bytes: a mark is one) */
    const char *figs[3] = {fl, fr, ff};
    const int which[3] = {0, taps.linked ? 0 : 1, 2};
    int at_x = 0;

    for (int j = 0; j < 3; j++) {
      const char *fig = figs[j];
      int count = 0;

      for (const char *q = fig; *q; q++) {
        count += ((unsigned char)*q & 0xc0) != 0x80;
      }

      if (j == 1 && taps.linked) {
        continue;
      }

      if (at_x + count > taps_geo.plot_w) {
        break;
      }

      daw_screen_area_text(screen, comp, row + taps_geo.figures, x0 + at_x, fig,
                           count,
                           which[j] == focus ? &screen->sel : &screen->dim, 0);
      at_x += count + 1;
    }

    static const char *const PP[] = {"", "ping pong", "crossed"};
    const int pp = (int)device->params[DLY_PINGPONG];
    const char *ps = pp > 0 && pp < 3 ? PP[pp] : "";
    const int len = (int)strlen(ps);

    if (len && at_x + len <= taps_geo.plot_w) {
      daw_screen_area_text(screen, comp, row + taps_geo.figures,
                           x0 + taps_geo.plot_w - len, ps, len, &screen->dim,
                           0);
    }
  }

  if (taps_geo.axis < 0) {
    return;
  }

  /* the times: 0, a second, two */
  daw_screen_area_text(screen, comp, row + taps_geo.axis, x0, "0", 1,
                       &screen->dim, 0);
  const int one = (int)lround(daw_ui_taps_x(1000.0f, taps_geo.plot_w));

  if (one > 2 && one + 3 < taps_geo.plot_w) {
    daw_screen_area_text(screen, comp, row + taps_geo.axis, x0 + one - 1, "1 s",
                         3, &screen->dim, 0);
  }

  if (taps_geo.plot_w >= 10) {
    daw_screen_area_text(screen, comp, row + taps_geo.axis,
                         x0 + taps_geo.plot_w - 3, "2 s", 3, &screen->dim, 0);
  }
}
