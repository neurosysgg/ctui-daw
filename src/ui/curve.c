#include "curve.h"

#include <math.h>
#include <string.h>

#include "engine/effects/eq8.h"
#include "fx/eq.h"
#include "pen.h"
#include "ui/monitor.h"

int daw_ui_curve(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                 DAW_UI_CURVE *out) {
  if (!device || !picture || picture->kind != DAW_PICTURE_CURVE ||
      device->type != &daw_eq8_type || !picture->handles ||
      picture->n_handles % 2 || picture->n_handles / 2 > DAW_UI_CURVE_MAX) {
    return 0;
  }

  out->n = (int)picture->n_handles / 2;
  for (int band = 0; band < out->n; band++) {
    out->freq[band] = picture->handles[2 * band];
    out->gain[band] = picture->handles[2 * band + 1];
    /* (its band's others, by where its frequency is) */
    const uint32_t first = out->freq[band] - EQ8_FREQ;

    out->on[band] = first + EQ8_ON;
    out->shape[band] = first + EQ8_SHAPE;
    out->q[band] = first + EQ8_Q;
  }

  return 1;
}

int daw_ui_curve_has_gain(const DAW_DEVICE *device, const DAW_UI_CURVE *curve,
                          int b) {
  switch ((int)device->params[curve->shape[b]]) {
  case UDSP_EQ_LOW_SHELF:
  case UDSP_EQ_BELL:
  case UDSP_EQ_HIGH_SHELF:
  case UDSP_EQ_BELL_MATCHED:
  case UDSP_EQ_LOW_SHELF_MATCHED:
  case UDSP_EQ_HIGH_SHELF_MATCHED:
  case UDSP_EQ_LOW_SHELF_6:
  case UDSP_EQ_HIGH_SHELF_6:
    return 1;
  default:
    return 0;
  }
}

void daw_ui_curve_geo(int w, int h, DAW_UI_CURVE_GEO *curve_geo) {
  curve_geo->axis = h >= 5 ? h - 1 : -1;
  curve_geo->figures = h >= 7 ? 0 : -1;
  curve_geo->plot_row = curve_geo->figures + 1;
  curve_geo->plot_h =
      (curve_geo->axis >= 0 ? curve_geo->axis : h) - curve_geo->plot_row;
  /* odd: 0 dB a row's middle (a row spare over the frequencies) */
  curve_geo->plot_h -= curve_geo->plot_h > 1 && curve_geo->plot_h % 2 == 0;
  curve_geo->plot_h = curve_geo->plot_h < 1 ? 1 : curve_geo->plot_h;
  curve_geo->plot_col = DAW_UI_CURVE_LABEL_W;
  /* (a column clear at its right: the next group's knobs after it) */
  curve_geo->plot_w = w - DAW_UI_CURVE_LABEL_W - 1;
  curve_geo->plot_w = curve_geo->plot_w < 2 ? 2 : curve_geo->plot_w;
}

float daw_ui_curve_db(const DAW_DEVICE *device, float hz, uint32_t rate) {
  const float gain = daw_eq8_curve(device->params, hz, rate);
  return gain > 0.0f ? 20.0f * log10f(gain) : -INFINITY;
}

double daw_ui_curve_x(float hz, int w) {
  double t = log((double)hz / DAW_UI_CURVE_LO_HZ) /
             log((double)DAW_UI_CURVE_HI_HZ / DAW_UI_CURVE_LO_HZ);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (w - 1);
}

double daw_ui_curve_y(float db, int h) {
  double t = ((double)db + DAW_UI_CURVE_DB) / (2.0 * DAW_UI_CURVE_DB);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (h - 1);
}

/* the frequency at a place across w cells (a cell's middle its whole
 * number) */
static float hz_at(double x, int w) {
  const double t = w > 1 ? x / (w - 1) : 0.0;
  return (float)(DAW_UI_CURVE_LO_HZ *
                 pow((double)DAW_UI_CURVE_HI_HZ / DAW_UI_CURVE_LO_HZ, t));
}

/* a braille cell's dot (dx 0..1 across, dy 0..3 down) */
static uint32_t dot(int dx, int dy) {
  static const uint32_t BITS[2][4] = {{0x01, 0x02, 0x04, 0x40},
                                      {0x08, 0x10, 0x20, 0x80}};
  return BITS[dx][dy];
}

/* the dot row (from the top, 0 .. 4 h - 1) of dB on h cells */
static int dot_row(float db, int h) {
  const double up = isfinite(db) ? daw_ui_curve_y(db, h)
                    : db > 0.0f  ? h - 1
                                 : 0.0;
  /* a cell's middle is its whole number: from the top, in dots */
  int dot = (int)floor((h - 0.5 - up) * 4.0);
  return dot < 0 ? 0 : (dot > 4 * h - 1 ? 4 * h - 1 : dot);
}

void daw_ui_curve_braille(const DAW_DEVICE *device, uint32_t rate, int w, int h,
                          uint32_t *cells) {
  memset(cells, 0, (size_t)w * (size_t)h * sizeof *cells);
  int last = -1;

  for (int j = 0; j < 2 * w; j++) {
    const float db =
        daw_ui_curve_db(device, hz_at((j + 0.5) / 2.0 - 0.5, w), rate);
    const int row = dot_row(db, h);
    /* down or up to the last column's: the line unbroken */
    int a = last < 0 ? row : (last < row ? last + 1 : row);
    int b = last < 0 ? row : (last > row ? last - 1 : row);

    a = a > row ? row : a;
    b = b < row ? row : b;

    for (int y = a; y <= b; y++) {
      cells[(size_t)(y / 4) * (size_t)w + (size_t)(j / 2)] |= dot(j % 2, y % 4);
    }

    last = row;
  }

  for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
    cells[i] = cells[i] ? 0x2800 + cells[i] : 0;
  }
}

/* the spectrum's level at a place across w cells, as high as h cells go
 * (0 its foot, h its head) */
static double spectrum_up(const float *bands, double x, int w, int h) {
  const float hz = hz_at(x, w);
  if (hz < 20.0f || hz > 20000.0f) {
    return 0.0;
  }

  const float db = bands[daw_mon_band_at(hz)];
  const double t = (db - DAW_UI_CURVE_FLOOR_DB) / -DAW_UI_CURVE_FLOOR_DB;
  return (t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t)) * h;
}

void daw_ui_curve_spectrum(const float *bands, int w, int h, int *eighths) {
  for (int x = 0; x < w; x++) {
    eighths[x] = (int)lround(spectrum_up(bands, x, w, h) * 8.0);
  }
}

DAW_UI_CURVE_COLORS daw_ui_curve_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .spectrum = {0x1c, 0x2a, 0x3a},
    .grid = {0x1e, 0x22, 0x2a},
    .zero = {0x3a, 0x40, 0x4c},
    .line = {0xe8, 0xa0, 0x48},
    .lift = {0xe8, 0xa0, 0x48},
    .cut = {0x30, 0x90, 0xe0},
    .node = {0xe8, 0xa0, 0x48},
    .off = {0x5c, 0x62, 0x70},
    .ring = {0xf4, 0xf4, 0xf4},
    .focus = {0xf4, 0xf4, 0xf4},
};

static void put(unsigned char *rgba, int w, int h, int x, int y,
                const unsigned char color[3]) {
  if (x >= 0 && x < w && y >= 0 && y < h) {
    unsigned char *pixel = rgba + 4 * ((size_t)y * (size_t)w + (size_t)x);
    pixel[0] = color[0];
    pixel[1] = color[1];
    pixel[2] = color[2];
    pixel[3] = 0xff;
  }
}

/* a over b, of 100 */
static void blend(unsigned char out[3], const unsigned char color_a[3],
                  const unsigned char color_b[3], int percent) {
  for (int k = 0; k < 3; k++) {
    out[k] =
        (unsigned char)((color_a[k] * percent + color_b[k] * (100 - percent)) /
                        100);
  }
}

/* a digit 1..8 in 3 x 5, a row of three bits each from the top */
static const unsigned char DIGITS[9][5] = {{0}, /* (none) */
                                           {2, 6, 2, 2, 7},
                                           {6, 1, 2, 4, 7},
                                           {6, 1, 2, 1, 6},
                                           {5, 5, 7, 1, 1},
                                           {7, 4, 6, 1, 6},
                                           {3, 4, 6, 5, 2},
                                           {7, 1, 2, 2, 2},
                                           {2, 5, 2, 5, 2}};

/* the spectrum painted under the curve: per bands, none, or everywhere
 * (daw_ui_curve_layers()'s over) */
enum { SPEC_BANDS, SPEC_ALL };

static void paint(const DAW_DEVICE *device, const DAW_UI_CURVE *curve,
                  uint32_t rate, const float *bands, int spec, int selected,
                  int focus, int off, const DAW_UI_CURVE_COLORS *curve_colors,
                  int w, int h, int cell_w, int ch, unsigned char *rgba) {
  const int pw = w * cell_w;
  const int px_h = h * ch;
  /* px of a place in cells (a cell's middle its whole number), y up */
  const double zy = px_h - (daw_ui_curve_y(0.0f, h) + 0.5) * ch;

  /* the curve's y a column of px */
  for (int x = 0; x < pw; x++) {
    const float db =
        daw_ui_curve_db(device, hz_at((x + 0.5) / cell_w - 0.5, w), rate);
    const double up = isfinite(db) ? daw_ui_curve_y(db, h) : 0.0;
    const double y = px_h - (up + 0.5) * ch;
    /* (the spectrum's top, the plot's foot its floor) */
    const double sy =
        spec == SPEC_ALL ? -1.0
        : bands ? px_h - spectrum_up(bands, (x + 0.5) / cell_w - 0.5, w, h) * ch
                : px_h + 1.0;

    for (int py = 0; py < px_h; py++) {
      const int between = (py >= y && py < zy) || (py < y && py >= zy);
      const unsigned char *base =
          py >= sy ? curve_colors->spectrum : curve_colors->bg;
      unsigned char tint[3];

      if (between) {
        blend(tint, y < zy ? curve_colors->lift : curve_colors->cut, base,
              off ? 0 : 18);
      }

      put(rgba, pw, px_h, x, py, between ? tint : base);
    }
  }

  /* the grid: 100 Hz, 1 k, 10 k; every 6 dB, 0 dB brighter */
  static const float HZ[] = {100.0f, 1000.0f, 10000.0f};
  for (int i = 0; i < 3; i++) {
    const int x = (int)lround((daw_ui_curve_x(HZ[i], w) + 0.5) * cell_w);
    for (int py = 0; py < px_h; py++) {
      put(rgba, pw, px_h, x, py, curve_colors->grid);
    }
  }

  for (int db = -12; db <= 12; db += 6) {
    const int y = (int)lround(px_h - (daw_ui_curve_y((float)db, h) + 0.5) * ch);
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, px_h, x, y, db ? curve_colors->grid : curve_colors->zero);
    }
  }

  /* the curve, two px thick where they're more than seven wide,
   * anti-aliased */
  const int label_w = cell_w >= 8 ? 2 : 1;
  DAW_UI_PEN pen;
  daw_ui_pen_begin(&pen, rgba, pw, px_h, label_w,
                   off ? curve_colors->off : curve_colors->line);

  for (int x = 0; x < pw; x++) {
    const float db =
        daw_ui_curve_db(device, hz_at((x + 0.5) / cell_w - 0.5, w), rate);
    const double up = isfinite(db) ? daw_ui_curve_y(db, h) : 0.0;
    const double y = px_h - (up + 0.5) * ch;

    daw_ui_pen_to(&pen, x, y < 0.0 ? 0.0 : (y > px_h - 1 ? px_h - 1 : y));
  }

  daw_ui_pen_lift(&pen);
  /* the nodes: a disc, its number dark on it; the selected one ringed */
  const int r = (ch < cell_w * 2 ? ch : cell_w * 2) * 2 / 5;
  const int scale = r >= 6 ? 2 : 1;

  for (int b = 0; b < curve->n; b++) {
    const float hz = device->params[curve->freq[b]];
    const float db = daw_ui_curve_has_gain(device, curve, b)
                         ? device->params[curve->gain[b]]
                         : daw_ui_curve_db(device, hz, rate);
    const double cx = (daw_ui_curve_x(hz, w) + 0.5) * cell_w;
    const double cy =
        px_h - ((isfinite(db) ? daw_ui_curve_y(db, h) : 0.0) + 0.5) * ch;
    const int on = device->params[curve->on[b]] >= 0.5f && !off;
    const unsigned char *fill = b == focus ? curve_colors->focus
                                : on       ? curve_colors->node
                                           : curve_colors->off;
    /* (round the px its number is centred on; anti-aliased, the ring
     * half a px clear of the disc) */
    const double nx = (double)lround(cx);
    const double ny = (double)lround(cy);

    daw_ui_pen_disc(rgba, pw, px_h, nx, ny, r + 0.5, 0.0, fill);
    if (b == selected) {
      daw_ui_pen_disc(rgba, pw, px_h, nx, ny, r + 2.5, r + 1.0,
                      curve_colors->ring);
    }

    if (b + 1 <= 8) {
      /* its number */
      for (int row = 0; row < 5; row++) {
        for (int col = 0; col < 3; col++) {
          if (!(DIGITS[b + 1][row] & (4 >> col))) {
            continue;
          }

          for (int sy = 0; sy < scale; sy++) {
            for (int sx = 0; sx < scale; sx++) {
              put(rgba, pw, px_h,
                  (int)lround(cx) + (col - 1) * scale + sx - (scale - 1) / 2,
                  (int)lround(cy) + (row - 2) * scale + sy - (scale - 1) / 2,
                  curve_colors->bg);
            }
          }
        }
      }
    }
  }
}

void daw_ui_curve_paint(const DAW_DEVICE *device, const DAW_UI_CURVE *curve,
                        uint32_t rate, const float *bands, int selected,
                        int focus, int off,
                        const DAW_UI_CURVE_COLORS *curve_colors, int w, int h,
                        int cell_w, int ch, unsigned char *rgba) {
  paint(device, curve, rate, bands, SPEC_BANDS, selected, focus, off,
        curve_colors, w, h, cell_w, ch, rgba);
}

void daw_ui_curve_layers(const DAW_DEVICE *device, const DAW_UI_CURVE *curve,
                         uint32_t rate, int selected, int focus, int off,
                         const DAW_UI_CURVE_COLORS *curve_colors, int w, int h,
                         int cell_w, int ch, unsigned char *under,
                         unsigned char *over) {
  paint(device, curve, rate, NULL, SPEC_BANDS, selected, focus, off,
        curve_colors, w, h, cell_w, ch, under);
  paint(device, curve, rate, NULL, SPEC_ALL, selected, focus, off, curve_colors,
        w, h, cell_w, ch, over);
}

void daw_ui_curve_tops(const float *bands, int w, int h, int cell_w, int ch,
                       int *top) {
  const int pw = w * cell_w;
  const int px_h = h * ch;

  for (int x = 0; x < pw; x++) {
    /* paint()'s test, py >= sy, for whole py */
    const double sy =
        bands ? px_h - spectrum_up(bands, (x + 0.5) / cell_w - 0.5, w, h) * ch
              : px_h + 1.0;
    const double t = ceil(sy);

    top[x] = t < 0.0 ? 0 : (t > px_h ? px_h : (int)t);
  }
}

void daw_ui_curve_compose(const unsigned char *under, const unsigned char *over,
                          int pw, int px_h, const int *top, int *was,
                          unsigned char *rgba) {
  for (int x = 0; x < pw; x++) {
    int a = 0;
    int b = px_h;

    if (was && was[x] >= 0) {
      a = was[x] < top[x] ? was[x] : top[x];
      b = was[x] < top[x] ? top[x] : was[x];
    }

    for (int y = a; y < b; y++) {
      const size_t i = 4 * ((size_t)y * (size_t)pw + (size_t)x);
      memcpy(rgba + i, (y < top[x] ? under : over) + i, 4);
    }

    if (was) {
      was[x] = top[x];
    }
  }
}
