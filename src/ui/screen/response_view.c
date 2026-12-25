/* A device's frequency response on its panel (ui/response.h): the curve
 * in braille, its filter's frequencies ▼ on the row over it with a ┊ line
 * down (dim while the filter's off), its shelves' nodes L and H on it (dim
 * while the EQ's off); the focused handle's value over it (else the
 * filter's kind), the frequencies under it. The handles are the layout's
 * slots (DAW_UI_SLOT_HANDLE), the focused one selected. Under kitty the
 * plot is an image (ui/response.h's paint: to the pixel), as the band
 * display's. */

#include "screen_internal.h"

#include "ui/response.h"

/* `device`'s slot (the one longest unseen reused) */
static int slot(SCREEN *screen, const DAW_DEVICE *device) {
  const long long tick = ++screen->responses_tick;
  int at = -1;
  int old = 0;

  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    if (screen->responses[i].id == device->id) {
      at = i;
      break;
    }

    old = screen->responses[i].seen < screen->responses[old].seen ? i : old;
  }

  if (at < 0) {
    at = old;
    char name[32];

    snprintf(name, sizeof name, "response-%d", at);
    daw_screen_img_drop(&screen->responses[at].img, name);
    memset(&screen->responses[at], 0, sizeof screen->responses[at]);
    screen->responses[at].id = device->id;
  }

  screen->responses[at].seen = tick;
  return at;
}

void daw_screen_response_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_BANDS; i++) {
    char name[32];
    snprintf(name, sizeof name, "response-%d", i);
    daw_screen_img_drop(&screen->responses[i].img, name);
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

/* the plot in cells */
static void cells(SCREEN *screen, CTUI_COMPOSITOR *comp,
                  const DAW_DEVICE *device, const DAW_UI_RESPONSE *response,
                  const DAW_UI_RESPONSE_GEO *response_geo,
                  const DAW_UI_RESPONSE_KEPT *response_kept, int focus, int row,
                  int col, int off) {
  const int w = response_geo->plot_w;
  const int h = response_geo->plot_h;
  const int row0 = row + response_geo->plot_row;
  const int x0 = col + response_geo->plot_col;
  uint32_t cell[128 * 32];

  if ((size_t)w * (size_t)h > sizeof cell / sizeof *cell) {
    return;
  }

  memset(cell, 0, sizeof cell);
  int last = -1;

  for (int j = 0; response_kept && j < 2 * w; j++) {
    const double t = ((j + 0.5) / 2.0 - 0.5) / (w - 1);
    if (t < 0.0 || t > 1.0) {
      continue;
    }

    int i = (int)(t * response_kept->n);
    i = i >= response_kept->n ? response_kept->n - 1 : i;
    const float db = isfinite(response_kept->db[i]) ? response_kept->db[i]
                                                    : -DAW_UI_RESPONSE_DB;
    int k = (int)floor((h - 0.5 - daw_ui_response_y(db, h)) * 4.0);
    k = k < 0 ? 0 : (k > 4 * h - 1 ? 4 * h - 1 : k);
    int a = last < 0 ? k : (last < k ? last + 1 : k);
    int b = last < 0 ? k : (last > k ? last - 1 : k);

    a = a > k ? k : a;
    b = b < k ? k : b;

    for (int y = a; y <= b; y++) {
      cell[(size_t)(y / 4) * (size_t)w + (size_t)(j / 2)] |= dot(j % 2, y % 4);
    }

    last = k;
  }

  int line[128];
  for (int x = 0; x < w; x++) {
    line[x] = 0;
  }

  const int nf = response->bank ? DAW_UI_RESPONSE_FORMANTS : 1;
  for (int j = 0; j < nf; j++) {
    const int x = (int)lround(daw_ui_response_x(
        device->params[response->bank ? response->formant[j] : response->comb],
        w));
    line[x] = 1;
  }

  const int zero = h - 1 - (int)lround(daw_ui_response_y(0.0f, h));
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      const uint32_t bits = cell[(size_t)y * (size_t)w + (size_t)x];
      char glyph[5];

      if (bits) {
        utf8(0x2800 + bits, glyph);
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, glyph, 1,
                             off ? &screen->dim : &screen->text, 0);
      }

      else if (line[x]) {
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, "┊", 1,
                             &screen->dim, 0);
      }

      else if (y == zero) {
        daw_screen_area_text(screen, comp, row0 + y, x0 + x, "┄", 1,
                             &screen->dim, 0);
      }
    }
  }

  /* the shelves' nodes */
  static const char *const NODE[2] = {"L", "H"};
  for (int j = 0; j < 2; j++) {
    const int x =
        (int)lround(daw_ui_response_x(device->params[response->freq[j]], w));
    const int y =
        (int)lround(daw_ui_response_y(device->params[response->gain[j]], h));
    const int fo = focus == 2 * j || focus == 2 * j + 1;

    daw_screen_area_text(screen, comp, row0 + h - 1 - y, x0 + x, NODE[j], 1,
                         fo                        ? &screen->sel
                         : response->eq_on && !off ? &screen->accent
                                                   : &screen->dim,
                         0);
  }
}

void daw_screen_response_picture(SCREEN *screen, CTUI_COMPOSITOR *comp,
                                 int panel, int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  DAW_UI_RESPONSE response;

  if (!daw_ui_response(device,
                       &device->type->pictures[ui_panel->views[idx].pic],
                       &response)) {
    return;
  }

  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  DAW_UI_RESPONSE_GEO response_geo;
  daw_ui_response_geo(ui_panel->views[idx].w, ui_panel->views[idx].h,
                      &response_geo);

  const DAW_TRACK *track = daw_screen_track(screen);
  const int off = device->bypass || (track && track->frozen);
  const int at = slot(screen, device);
  /* the focused handle, by its index in the picture's */
  const DAW_PICTURE *picture =
      &device->type->pictures[ui_panel->views[idx].pic];
  int focus = -1;

  for (uint32_t j = 0; j < picture->n_handles; j++) {
    const int i = slot_of(screen, panel, picture->handles[j]);
    focus = i >= 0 && i == screen->focus ? (int)j : focus;
  }

  /* the plot: an image, or cells */
  const int row0 = row + response_geo.plot_row;
  const int x0 = col + response_geo.plot_col;
  DAW_SCREEN_BAND_IMG *image = &screen->responses[at].img;
  int cell_w;
  int ch;
  int drawn = 0;
  unsigned char *px =
      daw_screen_img_pixels(screen, image, row0, x0, response_geo.plot_w,
                            response_geo.plot_h, &cell_w, &ch);

  if (px) {
    const DAW_UI_RESPONSE_KEPT *response_kept =
        daw_ui_response_kept(&screen->responses[at].r, device, screen->p->rate,
                             response_geo.plot_w * cell_w);
    daw_ui_response_paint(device, &response, response_kept, focus, off,
                          &daw_ui_response_colors, response_geo.plot_w,
                          response_geo.plot_h, cell_w, ch, px);
    char name[32];

    snprintf(name, sizeof name, "response-%d", at);
    drawn = daw_screen_img_put(screen, comp, image, name, row0, x0,
                               response_geo.plot_w, response_geo.plot_h);
  }

  if (!drawn) {
    const DAW_UI_RESPONSE_KEPT *response_kept =
        daw_ui_response_kept(&screen->responses[at].r, device, screen->p->rate,
                             2 * response_geo.plot_w);
    cells(screen, comp, device, &response, &response_geo, response_kept, focus,
          row, col, off);
  }

  /* the filter's frequencies on their row */
  const int nf = response.bank ? DAW_UI_RESPONSE_FORMANTS : 1;
  for (int j = 0; j < nf; j++) {
    const int x = (int)lround(daw_ui_response_x(
        device->params[response.bank ? response.formant[j] : response.comb],
        response_geo.plot_w));
    const int fi = 4 + (response.bank ? 1 + j : 0);

    daw_screen_area_text(screen, comp, row + response_geo.strip, x0 + x, "▼", 1,
                         fi == focus                  ? &screen->sel
                         : response.filter_on && !off ? &screen->accent
                                                      : &screen->dim,
                         0);
  }

  /* the focused handle's value, else the filter's kind */
  if (response_geo.figures >= 0) {
    char file_name[48];
    if (focus >= 0) {
      const uint32_t param = picture->handles[focus];
      const DAW_PARAM_INFO *info = &device->type->params[param];
      const float value = device->params[param];

      if (info->unit && !strcmp(info->unit, "Hz")) {
        snprintf(file_name, sizeof file_name,
                 value >= 1000.0f ? "%s %.2f kHz" : "%s %.0f Hz", info->name,
                 (double)(value >= 1000.0f ? value / 1000.0f : value));
      }

      else {
        snprintf(file_name, sizeof file_name, "%s %+.1f dB", info->name,
                 (double)value);
      }
    }

    else {
      snprintf(file_name, sizeof file_name, "%s%s",
               response.bank ? "formants" : "comb",
               response.filter_on ? "" : " (off)");
    }

    int len = (int)strlen(file_name);
    len = len > response_geo.plot_w ? response_geo.plot_w : len;
    daw_screen_area_text(screen, comp, row + response_geo.figures, x0,
                         file_name, len,
                         focus >= 0 ? &screen->sel : &screen->dim, 0);
  }

  if (response_geo.axis < 0) {
    return;
  }

  static const struct {
    float hz;
    const char *name;
  } F[] = {{100.0f, "100"}, {1000.0f, "1k"}, {10000.0f, "10k"}};
  for (int j = 0; j < 3; j++) {
    const int len = (int)strlen(F[j].name);
    const int x =
        (int)lround(daw_ui_response_x(F[j].hz, response_geo.plot_w)) - len / 2;

    if (x >= 0 && x + len <= response_geo.plot_w) {
      daw_screen_area_text(screen, comp, row + response_geo.axis, x0 + x,
                           F[j].name, len, &screen->dim, 0);
    }
  }
}
