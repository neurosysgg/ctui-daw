#include "widths.h"

#include <math.h>
#include <string.h>

#include "pen.h"

int daw_ui_widths(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                  DAW_UI_WIDTHS *out) {
  if (!device || !picture || picture->kind != DAW_PICTURE_WIDTHS ||
      device->type != &daw_imager_type || !picture->handles ||
      picture->n_handles != 2 * IM_BANDS - 1) {
    return 0;
  }

  int count = (int)lroundf(device->params[IM_N_BANDS]);
  out->n = count < 1 ? 1 : (count > IM_BANDS ? IM_BANDS : count);

  for (int k = 0; k < IM_BANDS - 1; k++) {
    out->split[k] = picture->handles[k];
  }

  for (int k = 0; k < IM_BANDS; k++) {
    out->width[k] = picture->handles[IM_BANDS - 1 + k];
  }

  return 1;
}

void daw_ui_widths_geo(int w, int h, DAW_UI_WIDTHS_GEO *widths_geo) {
  widths_geo->axis = h >= 5 ? h - 1 : -1;
  widths_geo->figures = h >= 7 ? 0 : -1;
  widths_geo->xover = widths_geo->figures + 1;
  widths_geo->plot_row = widths_geo->xover + 1;
  widths_geo->plot_h =
      (widths_geo->axis >= 0 ? widths_geo->axis : h) - widths_geo->plot_row;
  widths_geo->plot_h = widths_geo->plot_h < 1 ? 1 : widths_geo->plot_h;
  widths_geo->plot_col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  widths_geo->plot_w = w - 1 < 4 ? 4 : w - 1;
}

double daw_ui_widths_x(float hz, int count) {
  double t = hz > 0.0f
                 ? log((double)hz / DAW_UI_WIDTHS_LO_HZ) /
                       log((double)DAW_UI_WIDTHS_HI_HZ / DAW_UI_WIDTHS_LO_HZ)
                 : 0.0;
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (count - 1);
}

void daw_ui_widths_band(const DAW_DEVICE *device, const DAW_UI_WIDTHS *widths,
                        int band, int count, int *a, int *bits) {
  /* the splits' places, sorted (crossed ones as the engine takes them:
   * in order) */
  int at[IM_BANDS + 1] = {0};
  at[0] = 0;

  for (int k = 0; k < widths->n - 1; k++) {
    at[k + 1] =
        (int)lround(daw_ui_widths_x(device->params[widths->split[k]], count));
    at[k + 1] = at[k + 1] < at[k] ? at[k] : at[k + 1];
  }

  at[widths->n] = count;
  *a = band ? at[band] : 0;
  *bits = band < widths->n - 1 ? at[band + 1] - 1 : count - 1;
  *bits = *bits < *a ? *a : *bits;
}

DAW_UI_WIDTHS_COLORS daw_ui_widths_colors = {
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

static void put(unsigned char *rgba, int pw, int px_h, int x, int y,
                const unsigned char color[3]) {
  if (x >= 0 && x < pw && y >= 0 && y < px_h) {
    unsigned char *pixel = rgba + 4 * ((size_t)y * (size_t)pw + (size_t)x);
    pixel[0] = color[0];
    pixel[1] = color[1];
    pixel[2] = color[2];
    pixel[3] = 0xff;
  }
}

void daw_ui_widths_paint(const DAW_DEVICE *device, const DAW_UI_WIDTHS *widths,
                         int focus, int off,
                         const DAW_UI_WIDTHS_COLORS *widths_colors, int w,
                         int h, int cell_w, int ch, unsigned char *rgba) {
  const int pw = w * cell_w;
  const int px_h = h * ch;
  const double mid = (h / 2.0) * ch;
  int first[IM_BANDS] = {0};
  int last[IM_BANDS] = {0};

  for (int band = 0; band < widths->n; band++) {
    daw_ui_widths_band(device, widths, band, w, &first[band], &last[band]);
  }

  for (int y = 0; y < px_h; y++) {
    for (int x = 0; x < pw; x++) {
      int band = 0;
      while (band < widths->n - 1 && x >= first[band + 1] * cell_w) {
        band++;
      }

      put(rgba, pw, px_h, x, y,
          band % 2 ? widths_colors->alt : widths_colors->bg);
    }
  }

  static const float GRID[] = {100.0f, 1000.0f, 10000.0f};
  for (int i = 0; i < 3; i++) {
    const int gx = (int)lround((daw_ui_widths_x(GRID[i], w) + 0.5) * cell_w);
    for (int y = 0; y < px_h; y++) {
      put(rgba, pw, px_h, gx, y, widths_colors->grid);
    }
  }

  /* each band's bar from the middle, a cell's margin in from its edges */
  const int handles = IM_BANDS - 1;
  for (int band = 0; band < widths->n; band++) {
    const float value = device->params[widths->width[band]];
    const double top = mid - (double)value / 100.0 * (mid - 1.0);
    const int x0 =
        first[band] * cell_w + (last[band] > first[band] ? cell_w / 2 : 1);
    const int x1 =
        (last[band] + 1) * cell_w - (last[band] > first[band] ? cell_w / 2 : 1);
    const unsigned char *color = off             ? widths_colors->mid
                                 : value >= 0.0f ? widths_colors->wide
                                                 : widths_colors->narrow;

    for (int x = x0; x < x1; x++) {
      for (int y = (int)lround(fmin(top, mid)); y < (int)lround(fmax(top, mid));
           y++) {
        put(rgba, pw, px_h, x, y, color);
      }
    }

    /* the disc at its height in the band's middle */
    const double cx = (first[band] + last[band] + 1) / 2.0 * cell_w;
    const double r = 0.35 * (cell_w < ch ? cell_w : ch) + 1.0;
    const unsigned char *hc = handles + band == focus ? widths_colors->focus
                              : off                   ? widths_colors->mid
                                                      : widths_colors->handle;

    daw_ui_pen_disc(rgba, pw, px_h, cx - 0.5, top - 0.5, r, 0.0, hc);
  }

  for (int x = 0; x < pw; x++) {
    put(rgba, pw, px_h, x, (int)lround(mid), widths_colors->mid);
  }

  /* the splits' lines */
  for (int s = 0; s < widths->n - 1; s++) {
    const int x = (int)lround((first[s + 1] + 0.5) * cell_w);
    for (int y = 0; y < px_h; y++) {
      put(rgba, pw, px_h, x, y,
          s == focus ? widths_colors->focus : widths_colors->line);
    }
  }
}
