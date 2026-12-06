#include "curve.h"

#include <math.h>
#include <string.h>

#include "engine/effects/eq8.h"
#include "fx/eq.h"
#include "pen.h"
#include "ui/monitor.h"

int daw_ui_curve(const DAW_DEVICE *d, const DAW_PICTURE *pic,
                 DAW_UI_CURVE *out) {
  if (!d || !pic || pic->kind != DAW_PICTURE_CURVE ||
      d->type != &daw_eq8_type || !pic->handles || pic->n_handles % 2 ||
      pic->n_handles / 2 > DAW_UI_CURVE_MAX) {
    return 0;
  }
  out->n = (int)pic->n_handles / 2;
  for (int b = 0; b < out->n; b++) {
    out->freq[b] = pic->handles[2 * b];
    out->gain[b] = pic->handles[2 * b + 1];
    /* (its band's others, by where its frequency is) */
    const uint32_t first = out->freq[b] - EQ8_FREQ;
    out->on[b] = first + EQ8_ON;
    out->shape[b] = first + EQ8_SHAPE;
    out->q[b] = first + EQ8_Q;
  }
  return 1;
}

int daw_ui_curve_has_gain(const DAW_DEVICE *d, const DAW_UI_CURVE *c, int b) {
  switch ((int)d->params[c->shape[b]]) {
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

void daw_ui_curve_geo(int w, int h, DAW_UI_CURVE_GEO *g) {
  g->axis = h >= 5 ? h - 1 : -1;
  g->figures = h >= 7 ? 0 : -1;
  g->plot_row = g->figures + 1;
  g->plot_h = (g->axis >= 0 ? g->axis : h) - g->plot_row;
  /* odd: 0 dB a row's middle (a row spare over the frequencies) */
  g->plot_h -= g->plot_h > 1 && g->plot_h % 2 == 0;
  g->plot_h = g->plot_h < 1 ? 1 : g->plot_h;
  g->plot_col = DAW_UI_CURVE_LABEL_W;
  /* (a column clear at its right: the next group's knobs after it) */
  g->plot_w = w - DAW_UI_CURVE_LABEL_W - 1;
  g->plot_w = g->plot_w < 2 ? 2 : g->plot_w;
}

float daw_ui_curve_db(const DAW_DEVICE *d, float hz, uint32_t rate) {
  const float g = daw_eq8_curve(d->params, hz, rate);
  return g > 0.0f ? 20.0f * log10f(g) : -INFINITY;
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
  int k = (int)floor((h - 0.5 - up) * 4.0);
  return k < 0 ? 0 : (k > 4 * h - 1 ? 4 * h - 1 : k);
}

void daw_ui_curve_braille(const DAW_DEVICE *d, uint32_t rate, int w, int h,
                          uint32_t *cells) {
  memset(cells, 0, (size_t)w * (size_t)h * sizeof *cells);
  int last = -1;
  for (int j = 0; j < 2 * w; j++) {
    const float db = daw_ui_curve_db(d, hz_at((j + 0.5) / 2.0 - 0.5, w), rate);
    const int k = dot_row(db, h);
    /* down or up to the last column's: the line unbroken */
    int a = last < 0 ? k : (last < k ? last + 1 : k),
        b = last < 0 ? k : (last > k ? last - 1 : k);
    a = a > k ? k : a;
    b = b < k ? k : b;
    for (int y = a; y <= b; y++) {
      cells[(size_t)(y / 4) * (size_t)w + (size_t)(j / 2)] |= dot(j % 2, y % 4);
    }
    last = k;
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

const DAW_UI_CURVE_COLORS daw_ui_curve_colors = {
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
                const unsigned char c[3]) {
  if (x >= 0 && x < w && y >= 0 && y < h) {
    unsigned char *p = rgba + 4 * ((size_t)y * (size_t)w + (size_t)x);
    p[0] = c[0];
    p[1] = c[1];
    p[2] = c[2];
    p[3] = 0xff;
  }
}

/* a over b, of 100 */
static void blend(unsigned char out[3], const unsigned char a[3],
                  const unsigned char b[3], int pct) {
  for (int k = 0; k < 3; k++) {
    out[k] = (unsigned char)((a[k] * pct + b[k] * (100 - pct)) / 100);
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

static void paint(const DAW_DEVICE *d, const DAW_UI_CURVE *c, uint32_t rate,
                  const float *bands, int spec, int selected, int focus,
                  int off, const DAW_UI_CURVE_COLORS *k, int w, int h, int cw,
                  int ch, unsigned char *rgba) {
  const int pw = w * cw, ph = h * ch;
  /* px of a place in cells (a cell's middle its whole number), y up */
  const double zy = ph - (daw_ui_curve_y(0.0f, h) + 0.5) * ch;
  /* the curve's y a column of px */
  for (int x = 0; x < pw; x++) {
    const float db = daw_ui_curve_db(d, hz_at((x + 0.5) / cw - 0.5, w), rate);
    const double up = isfinite(db) ? daw_ui_curve_y(db, h) : 0.0;
    const double y = ph - (up + 0.5) * ch;
    /* (the spectrum's top, the plot's foot its floor) */
    const double sy =
        spec == SPEC_ALL ? -1.0
        : bands ? ph - spectrum_up(bands, (x + 0.5) / cw - 0.5, w, h) * ch
                : ph + 1.0;
    for (int py = 0; py < ph; py++) {
      const int between = (py >= y && py < zy) || (py < y && py >= zy);
      const unsigned char *base = py >= sy ? k->spectrum : k->bg;
      unsigned char tint[3];
      if (between) {
        blend(tint, y < zy ? k->lift : k->cut, base, off ? 0 : 18);
      }
      put(rgba, pw, ph, x, py, between ? tint : base);
    }
  }
  /* the grid: 100 Hz, 1 k, 10 k; every 6 dB, 0 dB brighter */
  static const float HZ[] = {100.0f, 1000.0f, 10000.0f};
  for (int i = 0; i < 3; i++) {
    const int x = (int)lround((daw_ui_curve_x(HZ[i], w) + 0.5) * cw);
    for (int py = 0; py < ph; py++) {
      put(rgba, pw, ph, x, py, k->grid);
    }
  }
  for (int db = -12; db <= 12; db += 6) {
    const int y = (int)lround(ph - (daw_ui_curve_y((float)db, h) + 0.5) * ch);
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, ph, x, y, db ? k->grid : k->zero);
    }
  }
  /* the curve, two px thick where they're more than seven wide,
   * anti-aliased */
  const int lw = cw >= 8 ? 2 : 1;
  DAW_UI_PEN pen;
  daw_ui_pen_begin(&pen, rgba, pw, ph, lw, off ? k->off : k->line);
  for (int x = 0; x < pw; x++) {
    const float db = daw_ui_curve_db(d, hz_at((x + 0.5) / cw - 0.5, w), rate);
    const double up = isfinite(db) ? daw_ui_curve_y(db, h) : 0.0;
    const double y = ph - (up + 0.5) * ch;
    daw_ui_pen_to(&pen, x, y < 0.0 ? 0.0 : (y > ph - 1 ? ph - 1 : y));
  }
  daw_ui_pen_lift(&pen);
  /* the nodes: a disc, its number dark on it; the selected one ringed */
  const int r = (ch < cw * 2 ? ch : cw * 2) * 2 / 5;
  const int scale = r >= 6 ? 2 : 1;
  for (int b = 0; b < c->n; b++) {
    const float hz = d->params[c->freq[b]];
    const float db = daw_ui_curve_has_gain(d, c, b)
                         ? d->params[c->gain[b]]
                         : daw_ui_curve_db(d, hz, rate);
    const double cx = (daw_ui_curve_x(hz, w) + 0.5) * cw,
                 cy = ph -
                      ((isfinite(db) ? daw_ui_curve_y(db, h) : 0.0) + 0.5) * ch;
    const int on = d->params[c->on[b]] >= 0.5f && !off;
    const unsigned char *fill = b == focus ? k->focus : on ? k->node : k->off;
    /* (round the px its number is centred on; anti-aliased, the ring
     * half a px clear of the disc) */
    const double nx = (double)lround(cx), ny = (double)lround(cy);
    daw_ui_pen_disc(rgba, pw, ph, nx, ny, r + 0.5, 0.0, fill);
    if (b == selected) {
      daw_ui_pen_disc(rgba, pw, ph, nx, ny, r + 2.5, r + 1.0, k->ring);
    }
    if (b + 1 <= 8) { /* its number */
      for (int row = 0; row < 5; row++) {
        for (int col = 0; col < 3; col++) {
          if (!(DIGITS[b + 1][row] & (4 >> col))) {
            continue;
          }
          for (int sy = 0; sy < scale; sy++) {
            for (int sx = 0; sx < scale; sx++) {
              put(rgba, pw, ph,
                  (int)lround(cx) + (col - 1) * scale + sx - (scale - 1) / 2,
                  (int)lround(cy) + (row - 2) * scale + sy - (scale - 1) / 2,
                  k->bg);
            }
          }
        }
      }
    }
  }
}

void daw_ui_curve_paint(const DAW_DEVICE *d, const DAW_UI_CURVE *c,
                        uint32_t rate, const float *bands, int selected,
                        int focus, int off, const DAW_UI_CURVE_COLORS *k, int w,
                        int h, int cw, int ch, unsigned char *rgba) {
  paint(d, c, rate, bands, SPEC_BANDS, selected, focus, off, k, w, h, cw, ch,
        rgba);
}

void daw_ui_curve_layers(const DAW_DEVICE *d, const DAW_UI_CURVE *c,
                         uint32_t rate, int selected, int focus, int off,
                         const DAW_UI_CURVE_COLORS *k, int w, int h, int cw,
                         int ch, unsigned char *under, unsigned char *over) {
  paint(d, c, rate, NULL, SPEC_BANDS, selected, focus, off, k, w, h, cw, ch,
        under);
  paint(d, c, rate, NULL, SPEC_ALL, selected, focus, off, k, w, h, cw, ch,
        over);
}

void daw_ui_curve_tops(const float *bands, int w, int h, int cw, int ch,
                       int *top) {
  const int pw = w * cw, ph = h * ch;
  for (int x = 0; x < pw; x++) {
    /* paint()'s test, py >= sy, for whole py */
    const double sy =
        bands ? ph - spectrum_up(bands, (x + 0.5) / cw - 0.5, w, h) * ch
              : ph + 1.0;
    const double t = ceil(sy);
    top[x] = t < 0.0 ? 0 : (t > ph ? ph : (int)t);
  }
}

void daw_ui_curve_compose(const unsigned char *under, const unsigned char *over,
                          int pw, int ph, const int *top, int *was,
                          unsigned char *rgba) {
  for (int x = 0; x < pw; x++) {
    int a = 0, b = ph;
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
