/* A reverb's decay on its panel (ui/decay.h): its tail's energy by log
 * time, in braille -- the highs dim beside it --; its predelay ▼ over the
 * upper half and its decay ▲ under the lower, a dotted line each. Their
 * values over it, the decades under it. The handles are the layout's
 * slots (DAW_UI_SLOT_HANDLE), the focused one selected. Under kitty the
 * plot is an image (ui/decay.h's paint: to the pixel), as the band
 * display's. */

#include "screen_internal.h"

#include "ui/decay.h"

/* `device`'s slot (the one longest unseen reused) */
static int slot(SCREEN *screen, const DAW_DEVICE *device) {
  const long long tick = ++screen->decays_tick;
  int at = -1;
  int old = 0;

  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (screen->decays[i].id == device->id) {
      at = i;
      break;
    }

    old = screen->decays[i].seen < screen->decays[old].seen ? i : old;
  }

  if (at < 0) {
    at = old;
    char name[32];

    snprintf(name, sizeof name, "decay-%d", at);
    daw_screen_img_drop(&screen->decays[at].img, name);
    memset(&screen->decays[at], 0, sizeof screen->decays[at]);
    screen->decays[at].id = device->id;
  }

  screen->decays[at].seen = tick;
  return at;
}

void daw_screen_decay_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "decay-%d", i);
    daw_screen_img_drop(&screen->decays[i].img, name);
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

/* a line of `values` (dB; -INFINITY none) at 2 w dot columns into w x h cells'
 * bits, unbroken */
static void line(const float *values, int w, int h, uint32_t *cells) {
  int last = -1;
  for (int j = 0; j < 2 * w; j++) {
    if (!isfinite(values[j]) || values[j] < DAW_UI_DECAY_LO_DB) {
      last = -1;
      continue;
    }

    int k = (int)floor((h - 0.5 - daw_ui_decay_y(values[j], h)) * 4.0);
    k = k < 0 ? 0 : (k > 4 * h - 1 ? 4 * h - 1 : k);
    int a = last < 0 ? k : (last < k ? last + 1 : k);
    int b = last < 0 ? k : (last > k ? last - 1 : k);

    a = a > k ? k : a;
    b = b < k ? k : b;

    for (int r = a; r <= b; r++) {
      cells[(size_t)(r / 4) * (size_t)w + (size_t)(j / 2)] |= dot(j % 2, r % 4);
    }

    last = k;
  }
}

/* the plot in cells */
static void cells(SCREEN *screen, CTUI_COMPOSITOR *comp,
                  const DAW_DEVICE *device, const DAW_UI_DECAY *decay,
                  const DAW_UI_DECAY_GEO *decay_geo,
                  const DAW_UI_DECAY_RESPONSE *decay_response, int focus,
                  int row, int col, int off) {
  const int w = decay_geo->plot_w;
  const int h = decay_geo->plot_h;
  const int row0 = row + decay_geo->plot_row;
  const int x0 = col + decay_geo->plot_col;
  uint32_t tc[128 * 32];
  uint32_t hc[128 * 32];
  float tv[256] = {0};
  float hv[256] = {0};

  if ((size_t)w * (size_t)h > sizeof tc / sizeof *tc || 2 * w > 256) {
    return;
  }

  for (int j = 0; j < 2 * w; j++) {
    tv[j] = hv[j] = -INFINITY;
    if (!decay_response) {
      continue;
    }

    /* (the dot column's time: daw_ui_decay_x's, backwards) */
    const double t = ((j + 0.5) / 2.0 - 0.5) / (w - 1);
    if (t < 0.0 || t > 1.0) {
      continue;
    }

    int i = (int)(t * decay_response->n);
    i = i >= decay_response->n ? decay_response->n - 1 : i;
    tv[j] = decay_response->whole[i];
    hv[j] = decay_response->highs[i];
  }

  memset(tc, 0, sizeof tc);
  memset(hc, 0, sizeof hc);
  line(tv, w, h, tc);
  line(hv, w, h, hc);
  const int xp =
      (int)lround(daw_ui_decay_x(device->params[decay->predelay], w));
  const int xd =
      (int)lround(daw_ui_decay_x(device->params[decay->decay] * 1000.0f, w));

  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const size_t i = (size_t)y * (size_t)w + (size_t)x;
      char text[5];

      if (tc[i]) {
        utf8(0x2800 + tc[i], text);
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, text, 1,
                             off ? &screen->dim : &screen->text, 0);
      }

      else if (hc[i]) {
        utf8(0x2800 + hc[i], text);
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, text, 1,
                             &screen->dim, 0);
      }

      else if ((y < decay_geo->lane_h && x == xp) ||
               (y >= decay_geo->lane_h && x == xd)) {
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, "┊", 1,
                             &screen->dim, 0);
      }
    }
  }

  daw_screen_area_text(screen, comp, row0, x0 + xp, "▼", 1,
                       focus == 0 ? &screen->sel
                       : off      ? &screen->dim
                                  : &screen->accent,
                       0);
  daw_screen_area_text(screen, comp, row0 + h - 1, x0 + xd, "▲", 1,
                       focus == 1 ? &screen->sel
                       : off      ? &screen->dim
                                  : &screen->accent,
                       0);
}

void daw_screen_decay_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                              int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  DAW_UI_DECAY decay;

  if (!daw_ui_decay(device, &device->type->pictures[ui_panel->views[idx].pic],
                    &decay)) {
    return;
  }

  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  DAW_UI_DECAY_GEO decay_geo;
  daw_ui_decay_geo(ui_panel->views[idx].w, ui_panel->views[idx].h, &decay_geo);

  const DAW_TRACK *track = daw_screen_track(screen);
  const int off = device->bypass || (track && track->frozen);
  const int at = slot(screen, device);
  const int param_at = slot_of(screen, panel, decay.predelay);
  const int di = slot_of(screen, panel, decay.decay);
  const int focus = param_at >= 0 && param_at == screen->focus ? 0
                    : di >= 0 && di == screen->focus           ? 1
                                                               : -1;
  /* the plot: an image, or cells */
  const int row0 = row + decay_geo.plot_row;
  const int x0 = col + decay_geo.plot_col;
  DAW_SCREEN_BAND_IMG *image = &screen->decays[at].img;
  int cell_w;
  int ch;
  int drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(screen, image, row0, x0, decay_geo.plot_w,
                            decay_geo.plot_h, &cell_w, &ch);

  if (px) {
    const DAW_UI_DECAY_RESPONSE *decay_response =
        daw_ui_decay_response(&screen->decays[at].r, device, screen->p->rate,
                              decay_geo.plot_w * cell_w);
    daw_ui_decay_paint(device, &decay, decay_response, focus, off,
                       &daw_ui_decay_colors, decay_geo.plot_w, decay_geo.plot_h,
                       decay_geo.lane_h, cell_w, ch, px);
    char name[32];

    snprintf(name, sizeof name, "decay-%d", at);
    drawn = daw_screen_img_put(screen, comp, image, name, row0, x0,
                               decay_geo.plot_w, decay_geo.plot_h);
  }

  if (!drawn) {
    const DAW_UI_DECAY_RESPONSE *decay_response = daw_ui_decay_response(
        &screen->decays[at].r, device, screen->p->rate, 4 * decay_geo.plot_w);
    cells(screen, comp, device, &decay, &decay_geo, decay_response, focus, row,
          col, off);
  }

  /* the predelay and the decay */
  if (decay_geo.figures >= 0) {
    char fp[24];
    char fd[24];
    snprintf(fp, sizeof fp, "▼%.0f ms", (double)device->params[decay.predelay]);
    const float param = device->params[decay.decay];
    snprintf(fd, sizeof fd, param < 10.0f ? "▲%.2f s" : "▲%.1f s",
             (double)param);
    /* (columns, not bytes: a mark is one) */
    const int point_count = (int)strlen(fp) - 2;
    const int device_count = (int)strlen(fd) - 2;

    if (point_count + 1 + device_count <= decay_geo.plot_w) {
      daw_screen_area_text(screen, comp, row + decay_geo.figures, x0, fp,
                           point_count,
                           focus == 0 ? &screen->sel : &screen->dim, 0);
      daw_screen_area_text(screen, comp, row + decay_geo.figures,
                           x0 + point_count + 1, fd, device_count,
                           focus == 1 ? &screen->sel : &screen->dim, 0);
    }
  }

  if (decay_geo.axis < 0) {
    return;
  }

  /* the decades that fit */
  static const struct {
    float ms;
    const char *name;
  } DEC[] = {{1.0f, "1ms"},
             {10.0f, "10ms"},
             {100.0f, ".1s"},
             {1000.0f, "1s"},
             {10000.0f, "10s"}};
  int free_at = 0;

  for (int j = 0; j < 5; j++) {
    const int len = (int)strlen(DEC[j].name);
    int x = (int)lround(daw_ui_decay_x(DEC[j].ms, decay_geo.plot_w)) -
            (j ? len / 2 : 0);

    x = x < 0 ? 0 : x;
    if (x < free_at || x + len > decay_geo.plot_w) {
      continue;
    }

    daw_screen_area_text(screen, comp, row + decay_geo.axis, x0 + x,
                         DEC[j].name, len, &screen->dim, 0);
    free_at = x + len + 1;
  }
}
