#include "widths.h"

#include <math.h>
#include <string.h>

int daw_ui_widths(const DAW_DEVICE *d, const DAW_PICTURE *pic,
                  DAW_UI_WIDTHS *out) {
  if (!d || !pic || pic->kind != DAW_PICTURE_WIDTHS ||
      d->type != &daw_imager_type || !pic->handles ||
      pic->n_handles != 2 * IM_BANDS - 1) {
    return 0;
  }
  int n = (int)lroundf(d->params[IM_N_BANDS]);
  out->n = n < 1 ? 1 : (n > IM_BANDS ? IM_BANDS : n);
  for (int k = 0; k < IM_BANDS - 1; k++) {
    out->split[k] = pic->handles[k];
  }
  for (int k = 0; k < IM_BANDS; k++) {
    out->width[k] = pic->handles[IM_BANDS - 1 + k];
  }
  return 1;
}

void daw_ui_widths_geo(int w, int h, DAW_UI_WIDTHS_GEO *g) {
  g->axis = h >= 5 ? h - 1 : -1;
  g->figures = h >= 7 ? 0 : -1;
  g->xover = g->figures + 1;
  g->plot_row = g->xover + 1;
  g->plot_h = (g->axis >= 0 ? g->axis : h) - g->plot_row;
  g->plot_h = g->plot_h < 1 ? 1 : g->plot_h;
  g->plot_col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  g->plot_w = w - 1 < 4 ? 4 : w - 1;
}

double daw_ui_widths_x(float hz, int n) {
  double t = hz > 0.0f
                 ? log((double)hz / DAW_UI_WIDTHS_LO_HZ) /
                       log((double)DAW_UI_WIDTHS_HI_HZ / DAW_UI_WIDTHS_LO_HZ)
                 : 0.0;
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (n - 1);
}

void daw_ui_widths_band(const DAW_DEVICE *d, const DAW_UI_WIDTHS *wd, int band,
                        int n, int *a, int *b) {
  /* the splits' places, sorted (crossed ones as the engine takes them:
   * in order) */
  int at[IM_BANDS + 1] = {0};
  at[0] = 0;
  for (int k = 0; k < wd->n - 1; k++) {
    at[k + 1] = (int)lround(daw_ui_widths_x(d->params[wd->split[k]], n));
    at[k + 1] = at[k + 1] < at[k] ? at[k] : at[k + 1];
  }
  at[wd->n] = n;
  *a = band ? at[band] : 0;
  *b = band < wd->n - 1 ? at[band + 1] - 1 : n - 1;
  *b = *b < *a ? *a : *b;
}

const DAW_UI_WIDTHS_COLORS daw_ui_widths_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x1e, 0x22, 0x2a},
    .mid = {0x3a, 0x40, 0x4c},
    .alt = {0x11, 0x14, 0x1a},
    .wide = {0x30, 0x90, 0xe0},
    .narrow = {0xd0, 0x60, 0x40},
    .line = {0x50, 0x58, 0x66},
    .handle = {0xe8, 0xb0, 0x40},
    .focus = {0xf4, 0xf4, 0xf4},
};

static void put(unsigned char *rgba, int pw, int ph, int x, int y,
                const unsigned char c[3]) {
  if (x >= 0 && x < pw && y >= 0 && y < ph) {
    unsigned char *o = rgba + 4 * ((size_t)y * (size_t)pw + (size_t)x);
    o[0] = c[0];
    o[1] = c[1];
    o[2] = c[2];
    o[3] = 0xff;
  }
}

void daw_ui_widths_paint(const DAW_DEVICE *d, const DAW_UI_WIDTHS *wd,
                         int focus, int off, const DAW_UI_WIDTHS_COLORS *k,
                         int w, int h, int cw, int ch, unsigned char *rgba) {
  const int pw = w * cw, ph = h * ch;
  const double mid = (h / 2.0) * ch;
  int a[IM_BANDS] = {0}, b[IM_BANDS] = {0};
  for (int band = 0; band < wd->n; band++) {
    daw_ui_widths_band(d, wd, band, w, &a[band], &b[band]);
  }
  for (int y = 0; y < ph; y++) {
    for (int x = 0; x < pw; x++) {
      int band = 0;
      while (band < wd->n - 1 && x >= a[band + 1] * cw) {
        band++;
      }
      put(rgba, pw, ph, x, y, band % 2 ? k->alt : k->bg);
    }
  }
  static const float GRID[] = {100.0f, 1000.0f, 10000.0f};
  for (int i = 0; i < 3; i++) {
    const int gx = (int)lround((daw_ui_widths_x(GRID[i], w) + 0.5) * cw);
    for (int y = 0; y < ph; y++) {
      put(rgba, pw, ph, gx, y, k->grid);
    }
  }
  /* each band's bar from the middle, a cell's margin in from its edges */
  const int handles = IM_BANDS - 1;
  for (int band = 0; band < wd->n; band++) {
    const float v = d->params[wd->width[band]];
    const double top = mid - (double)v / 100.0 * (mid - 1.0);
    const int x0 = a[band] * cw + (b[band] > a[band] ? cw / 2 : 1),
              x1 = (b[band] + 1) * cw - (b[band] > a[band] ? cw / 2 : 1);
    const unsigned char *c = off ? k->mid : v >= 0.0f ? k->wide : k->narrow;
    for (int x = x0; x < x1; x++) {
      for (int y = (int)lround(fmin(top, mid)); y < (int)lround(fmax(top, mid));
           y++) {
        put(rgba, pw, ph, x, y, c);
      }
    }
    /* the disc at its height in the band's middle */
    const double cx = (a[band] + b[band] + 1) / 2.0 * cw;
    const double r = 0.35 * (cw < ch ? cw : ch) + 1.0;
    const unsigned char *hc = handles + band == focus ? k->focus
                              : off                   ? k->mid
                                                      : k->handle;
    for (int y = (int)floor(top - r); y <= (int)ceil(top + r); y++) {
      for (int x = (int)floor(cx - r); x <= (int)ceil(cx + r); x++) {
        const double ex = x + 0.5 - cx, ey = y + 0.5 - top;
        if (ex * ex + ey * ey <= r * r) {
          put(rgba, pw, ph, x, y, hc);
        }
      }
    }
  }
  for (int x = 0; x < pw; x++) {
    put(rgba, pw, ph, x, (int)lround(mid), k->mid);
  }
  /* the splits' lines */
  for (int s = 0; s < wd->n - 1; s++) {
    const int x = (int)lround((a[s + 1] + 0.5) * cw);
    for (int y = 0; y < ph; y++) {
      put(rgba, pw, ph, x, y, s == focus ? k->focus : k->line);
    }
  }
}
