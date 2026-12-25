#include "bars.h"

#include <math.h>
#include <string.h>

#include "engine/effects/graphiceq.h"
#include "pen.h"
#include "ui/monitor.h"

/* the spectrum's scale behind: its foot to 0 dB at the bars' head */
#define FLOOR_DB (-90.0f)

int daw_ui_bars(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                DAW_UI_BARS *out) {
  if (!device || !picture || picture->kind != DAW_PICTURE_BARS ||
      device->type != &daw_graphiceq_type || !picture->handles ||
      picture->n_band_groups != 2 || picture->n_handles % 2 ||
      picture->n_handles / 2 > DAW_UI_BARS_MAX) {
    return 0;
  }

  out->n = (int)picture->n_handles / 2;
  out->curve = device->band == 1;
  out->range = GEQ_RANGE;

  for (int k = 0; k < out->n; k++) {
    out->param[k] = picture->handles[out->curve * out->n + k];
    out->other[k] = picture->handles[(1 - out->curve) * out->n + k];
  }

  return 1;
}

const char *daw_ui_bars_name(const DAW_DEVICE *device, int c) {
  const int ms = device->params[GEQ_MODE] >= 0.5f;
  return c ? (ms ? "Side" : "Right") : (ms ? "Mid" : "Left");
}

float daw_ui_bars_hz(int idx) {
  return 1000.0f * exp2f((float)(idx - 17) / 3.0f);
}

void daw_ui_bars_geo(int w, int h, int count, DAW_UI_BARS_GEO *bars_geo) {
  bars_geo->tabs = h >= 6 ? 0 : -1;
  bars_geo->axis = h >= 5 ? h - 1 : -1;
  bars_geo->plot_row = bars_geo->tabs + 1;
  bars_geo->plot_h =
      (bars_geo->axis >= 0 ? bars_geo->axis : h) - bars_geo->plot_row;
  /* even: 0 dB between two rows (a row spare over the frequencies) */
  bars_geo->plot_h -= bars_geo->plot_h > 1 && bars_geo->plot_h % 2;
  bars_geo->plot_h = bars_geo->plot_h < 1 ? 1 : bars_geo->plot_h;
  /* (a column clear at its right: the next group's knobs after it) */
  bars_geo->plot_col =
      w - 1 >= count + DAW_UI_BARS_LABEL_W ? DAW_UI_BARS_LABEL_W : 0;
  bars_geo->plot_w = w - 1 - bars_geo->plot_col;
  bars_geo->plot_w = bars_geo->plot_w > count
                         ? count
                         : (bars_geo->plot_w < 1 ? 1 : bars_geo->plot_w);
  bars_geo->tab_col[0] = bars_geo->plot_col;
  bars_geo->tab_w[0] = 6; /* "Right " at most, a space after */
  bars_geo->tab_col[1] = bars_geo->tab_col[0] + bars_geo->tab_w[0];
  bars_geo->tab_w[1] = 6;
}

int daw_ui_bars_col(const DAW_UI_BARS_GEO *bars_geo, int count, int idx) {
  return bars_geo->plot_w >= count ? idx : idx * bars_geo->plot_w / count;
}

int daw_ui_bars_tab(const DAW_UI_BARS_GEO *bars_geo, int row, int col) {
  if (bars_geo->tabs < 0 || row != bars_geo->tabs) {
    return -1;
  }

  for (int c = 0; c < 2; c++) {
    if (col >= bars_geo->tab_col[c] &&
        col < bars_geo->tab_col[c] + bars_geo->tab_w[c]) {
      return c;
    }
  }

  return -1;
}

int daw_ui_bars_eighths(float db, float range, int h) {
  float t = db / range;
  t = t < -1.0f ? -1.0f : (t > 1.0f ? 1.0f : t);
  /* the handles' scale: +-range at the top and bottom rows' middles */
  return (int)lroundf(t * (float)(h - 1) * 0.5f * 8.0f);
}

DAW_UI_BARS_COLORS daw_ui_bars_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .spectrum = {0x24, 0x2c, 0x38},
    .grid = {0x1e, 0x22, 0x2a},
    .zero = {0x3a, 0x40, 0x4c},
    .lift = {0x30, 0x90, 0xe0},
    .cut = {0xd0, 0x60, 0x40},
    .other = {0x8a, 0x90, 0x9c},
    .focus = {0xf4, 0xf4, 0xf4},
    .off = {0x4a, 0x50, 0x5c},
};

typedef struct {
  unsigned char *rgba;
  int w, h; /* px */
} PX;

static void put(const PX *pixels, int x, int y, const unsigned char color[3]) {
  if (x >= 0 && x < pixels->w && y >= 0 && y < pixels->h) {
    unsigned char *pixel =
        pixels->rgba + 4 * ((size_t)y * (size_t)pixels->w + (size_t)x);
    pixel[0] = color[0];
    pixel[1] = color[1];
    pixel[2] = color[2];
    pixel[3] = 0xff;
  }
}

/* dB's px down from the top of h rows of ch: the handles' scale */
static double y_of(float db, float range, int h, int ch) {
  double t = ((double)db + range) / (2.0 * range);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return (h - 0.5 - t * (h - 1)) * ch;
}

/* the band (fractional, its centre's whole) at px x of `cell_w` */
static double band_at(const DAW_UI_BARS_GEO *bars_geo, int count, double x,
                      int cell_w) {
  const double c = x / cell_w;
  return bars_geo->plot_w >= count ? c - 0.5
                                   : c * count / bars_geo->plot_w - 0.5;
}

void daw_ui_bars_paint(const DAW_DEVICE *device, const DAW_UI_BARS *bars,
                       const DAW_UI_BARS_GEO *bars_geo, const float *bands,
                       int focus, int off,
                       const DAW_UI_BARS_COLORS *bars_colors, int cell_w,
                       int ch, unsigned char *rgba) {
  const int h = bars_geo->plot_h;
  const PX pixels = {rgba, bars_geo->plot_w * cell_w, h * ch};
  const double zero = y_of(0.0f, bars->range, h, ch);

  for (int x = 0; x < pixels.w; x++) {
    /* the spectrum: a column of px up from the foot */
    int top = pixels.h;
    if (bands) {
      const double at = band_at(bars_geo, bars->n, x + 0.5, cell_w);
      float hz = 1000.0f * exp2f((float)(at - 17.0) / 3.0f);

      /* (the outer bands' halves past the analysis's ends: its last) */
      hz = hz < 20.0f ? 20.0f : (hz > 20000.0f ? 20000.0f : hz);
      {
        double t = (bands[daw_mon_band_at(hz)] - FLOOR_DB) / -FLOOR_DB;
        t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
        top = (int)lround(pixels.h - t * pixels.h);
      }
    }

    for (int y = 0; y < pixels.h; y++) {
      put(&pixels, x, y, y >= top ? bars_colors->spectrum : bars_colors->bg);
    }
  }

  /* the grid: every 8 dB, 0 dB brighter */
  for (int step = 0; -bars->range + 8.0f * (float)step <= bars->range; step++) {
    const float db = -bars->range + 8.0f * (float)step;
    const int y = (int)lround(y_of(db, bars->range, h, ch));

    for (int x = 0; x < pixels.w; x++) {
      put(&pixels, x, y, db == 0.0f ? bars_colors->zero : bars_colors->grid);
    }
  }

  /* the bars: from 0 dB to each band's, a px clear each side */
  for (int j = 0; j < bars->n; j++) {
    const float db = device->params[bars->param[j]];
    const int col_at = daw_ui_bars_col(bars_geo, bars->n, j);
    const double y = y_of(db, bars->range, h, ch);
    const unsigned char *col = j == focus ? bars_colors->focus
                               : off      ? bars_colors->off
                               : db >= 0  ? bars_colors->lift
                                          : bars_colors->cut;
    const int y0 = (int)lround(y < zero ? y : zero);
    const int y1 = (int)lround(y < zero ? zero : y);
    const int count = cell_w >= 6 ? 1 : 0;

    for (int yy = y0; yy <= y1; yy++) {
      for (int x = col_at * cell_w + count; x < (col_at + 1) * cell_w - count;
           x++) {
        put(&pixels, x, yy, col);
      }
    }
  }

  /* the other curve: a line through its bands' centres, anti-aliased */
  DAW_UI_PEN pen;
  daw_ui_pen_begin(&pen, pixels.rgba, pixels.w, pixels.h, 1,
                   off ? bars_colors->off : bars_colors->other);

  for (int j = 0; j < bars->n; j++) {
    daw_ui_pen_to(&pen, (daw_ui_bars_col(bars_geo, bars->n, j) + 0.5) * cell_w,
                  y_of(device->params[bars->other[j]], bars->range, h, ch));
  }

  daw_ui_pen_lift(&pen);
}
