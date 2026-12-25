#include "response.h"

#include <math.h>
#include <string.h>

#include "engine/effects/multifx.h"
#include "pen.h"

int daw_ui_response(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                    DAW_UI_RESPONSE *out) {
  if (!device || !picture || picture->kind != DAW_PICTURE_RESPONSE ||
      device->type != &daw_multifx_type || !picture->handles ||
      picture->n_handles != 5 + DAW_UI_RESPONSE_FORMANTS) {
    return 0;
  }

  out->freq[0] = picture->handles[0];
  out->gain[0] = picture->handles[1];
  out->freq[1] = picture->handles[2];
  out->gain[1] = picture->handles[3];
  out->comb = picture->handles[4];

  for (int k = 0; k < DAW_UI_RESPONSE_FORMANTS; k++) {
    out->formant[k] = picture->handles[5 + k];
  }

  out->eq_on = device->params[SFX_EQ_ON] >= 0.5f;
  out->filter_on = device->params[SFX_FIL_ON] >= 0.5f;
  out->bank = (int)device->params[SFX_FIL_TYPE] == SFX_BANK;

  return 1;
}

void daw_ui_response_geo(int w, int h, DAW_UI_RESPONSE_GEO *response_geo) {
  response_geo->axis = h >= 5 ? h - 1 : -1;
  response_geo->figures = h >= 7 ? 0 : -1;
  response_geo->strip = response_geo->figures + 1;
  response_geo->plot_row = response_geo->strip + 1;
  response_geo->plot_h = (response_geo->axis >= 0 ? response_geo->axis : h) -
                         response_geo->plot_row;
  response_geo->plot_h = response_geo->plot_h < 1 ? 1 : response_geo->plot_h;
  response_geo->plot_col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  response_geo->plot_w = w - 1 < 4 ? 4 : w - 1;
}

double daw_ui_response_x(float hz, int count) {
  double t =
      hz > 0.0f ? log((double)hz / DAW_UI_RESPONSE_LO_HZ) /
                      log((double)DAW_UI_RESPONSE_HI_HZ / DAW_UI_RESPONSE_LO_HZ)
                : 0.0;
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (count - 1);
}

double daw_ui_response_y(float db, int count) {
  double t = ((double)db + DAW_UI_RESPONSE_DB) / (2.0 * DAW_UI_RESPONSE_DB);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (count - 1);
}

const DAW_UI_RESPONSE_KEPT *
daw_ui_response_kept(DAW_UI_RESPONSE_KEPT *response_kept,
                     const DAW_DEVICE *device, uint32_t rate, int count) {
  count = count > DAW_UI_RESPONSE_MAX ? DAW_UI_RESPONSE_MAX : count;
  const uint32_t n_params =
      device->type->n_params < 48 ? device->type->n_params : 48;

  if (response_kept->valid && response_kept->n == count &&
      response_kept->rate == rate &&
      !memcmp(response_kept->params, device->params,
              n_params * sizeof *device->params)) {
    return response_kept;
  }

  memcpy(response_kept->params, device->params,
         n_params * sizeof *device->params);
  response_kept->n = count;
  response_kept->rate = rate;
  response_kept->valid = daw_multifx_response(
      device->params, rate ? rate : 48000, count, DAW_UI_RESPONSE_LO_HZ,
      DAW_UI_RESPONSE_HI_HZ, response_kept->db);

  return response_kept->valid ? response_kept : NULL;
}

DAW_UI_RESPONSE_COLORS daw_ui_response_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x1e, 0x22, 0x2a},
    .zero = {0x3a, 0x40, 0x4c},
    .line = {0xe8, 0xb0, 0x40},
    .lift = {0x14, 0x2c, 0x44},
    .cut = {0x3a, 0x1c, 0x16},
    .mark = {0x60, 0x48, 0x90},
    .node = {0x30, 0x90, 0xe0},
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

void daw_ui_response_paint(const DAW_DEVICE *device,
                           const DAW_UI_RESPONSE *response,
                           const DAW_UI_RESPONSE_KEPT *response_kept, int focus,
                           int off,
                           const DAW_UI_RESPONSE_COLORS *response_colors, int w,
                           int h, int cell_w, int ch, unsigned char *rgba) {
  const int pw = w * cell_w;
  const int px_h = h * ch;

  for (int y = 0; y < px_h; y++) {
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, px_h, x, y, response_colors->bg);
    }
  }
#define PX_X(hz) ((daw_ui_response_x((hz), w) + 0.5) * cell_w)
#define PX_Y(db) ((h - 0.5 - daw_ui_response_y((db), h)) * ch)
  static const float GRID[] = {100.0f, 1000.0f, 10000.0f};
  for (int i = 0; i < 3; i++) {
    const int gx = (int)lround(PX_X(GRID[i]));
    for (int y = 0; y < px_h; y++) {
      put(rgba, pw, px_h, gx, y, response_colors->grid);
    }
  }

  for (int db = -12; db <= 12; db += 12) {
    const int gy = (int)lround(PX_Y((float)db));
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, px_h, x, gy,
          db ? response_colors->grid : response_colors->zero);
    }
  }

  /* the filter's frequencies: dotted lines down the plot */
  const int nf = response->bank ? DAW_UI_RESPONSE_FORMANTS : 1;
  for (int j = 0; j < nf; j++) {
    const uint32_t param =
        response->bank ? response->formant[j] : response->comb;
    const int x = (int)lround(PX_X(device->params[param]));
    const int fi = 4 + (response->bank ? 1 + j : 0);

    for (int y = 0; y < px_h; y += 3) {
      put(rgba, pw, px_h, x, y,
          fi == focus                   ? response_colors->focus
          : response->filter_on && !off ? response_colors->mark
                                        : response_colors->grid);
    }
  }

  /* the curve, what's raised and cut tinted to 0 dB */
  const int label_w = cell_w >= 8 ? 2 : 1;
  const double zy = PX_Y(0.0f);

  if (response_kept && response_kept->n > 0) {
    DAW_UI_PEN pen;
    daw_ui_pen_begin(&pen, rgba, pw, px_h, label_w,
                     off ? response_colors->zero : response_colors->line);

    for (int x = 0; x < pw; x++) {
      const double t = ((x + 0.5) / cell_w - 0.5) / (w - 1);
      /* (the half cells at the ends: the ends' points) */
      int i = (int)((t < 0.0 ? 0.0 : t) * response_kept->n);
      i = i >= response_kept->n ? response_kept->n - 1 : i;
      const float db = isfinite(response_kept->db[i]) ? response_kept->db[i]
                                                      : -DAW_UI_RESPONSE_DB;
      const double y = PX_Y(db);

      if (!off) {
        for (int yy = (int)lround(fmin(y, zy)); yy < (int)lround(fmax(y, zy));
             yy++) {
          put(rgba, pw, px_h, x, yy,
              db > 0.0f ? response_colors->lift : response_colors->cut);
        }
      }

      /* (a px's centre half a px under its top: its rows from y) */
      daw_ui_pen_to(&pen, x, y - 0.5);
    }

    daw_ui_pen_lift(&pen);
  }

  /* the shelves' nodes */
  const double rad = 0.4 * (cell_w < ch ? cell_w : ch) + 1.0;
  for (int j = 0; j < 2; j++) {
    const double cx = PX_X(device->params[response->freq[j]]);
    const double cy = PX_Y(device->params[response->gain[j]]);
    const int fo = focus == 2 * j || focus == 2 * j + 1;
    const unsigned char *color = fo ? response_colors->focus
                                 : response->eq_on && !off
                                     ? response_colors->node
                                     : response_colors->zero;

    daw_ui_pen_disc(rgba, pw, px_h, cx - 0.5, cy - 0.5, rad, 0.0, color);
  }
#undef PX_X
#undef PX_Y
}
