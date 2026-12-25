#include "taps.h"

#include <math.h>
#include <string.h>

#include "engine/effects/effects.h"

int daw_ui_taps(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                DAW_UI_TAPS *out) {
  if (!device || !picture || picture->kind != DAW_PICTURE_TAPS ||
      device->type != &daw_delay_type || !picture->handles ||
      picture->n_handles != 3) {
    return 0;
  }

  out->left = picture->handles[0];
  out->right = picture->handles[1];
  out->feedback = picture->handles[2];
  out->synced = device->params[DLY_SYNC] >= 0.5f;
  out->linked = device->params[DLY_LINK] >= 0.5f;
  out->fb_max = device->type->params[out->feedback].max;

  return 1;
}

void daw_ui_taps_geo(int w, int h, DAW_UI_TAPS_GEO *taps_geo) {
  taps_geo->axis = h >= 5 ? h - 1 : -1;
  taps_geo->figures = h >= 7 ? 0 : -1;
  taps_geo->plot_row = taps_geo->figures + 1;
  taps_geo->plot_h =
      (taps_geo->axis >= 0 ? taps_geo->axis : h) - taps_geo->plot_row;
  taps_geo->plot_h = taps_geo->plot_h < 2 ? 2 : taps_geo->plot_h;
  taps_geo->lane_h = taps_geo->plot_h / 2;
  taps_geo->plot_col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  taps_geo->plot_w = w - 1 < 4 ? 4 : w - 1;
}

double daw_ui_taps_x(float ms, int count) {
  double t = (double)ms / DAW_UI_TAPS_SPAN_MS;
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (count - 1);
}

double daw_ui_taps_height(float peak) {
  if (!(peak > 0.0f)) {
    return 0.0;
  }

  const double t =
      (20.0 * log10(peak) - DAW_UI_TAPS_LO_DB) / -DAW_UI_TAPS_LO_DB;
  return t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
}

const DAW_UI_TAPS_RESPONSE *
daw_ui_taps_response(DAW_UI_TAPS_RESPONSE *taps_response,
                     const DAW_DEVICE *device, uint32_t rate, double bpm,
                     int count) {
  count = count > DAW_UI_TAPS_MAX ? DAW_UI_TAPS_MAX : count;
  const uint32_t n_params =
      device->type->n_params < 32 ? device->type->n_params : 32;

  if (taps_response->valid && taps_response->n == count &&
      taps_response->rate == rate && taps_response->bpm == bpm &&
      !memcmp(taps_response->params, device->params,
              n_params * sizeof *device->params)) {
    return taps_response;
  }

  memcpy(taps_response->params, device->params,
         n_params * sizeof *device->params);
  taps_response->n = count;
  taps_response->rate = rate;
  taps_response->bpm = bpm;
  taps_response->valid = daw_delay_response(
      device->params, rate ? rate : 48000, bpm, count, DAW_UI_TAPS_SPAN_MS,
      taps_response->left, taps_response->right);

  return taps_response->valid ? taps_response : NULL;
}

DAW_UI_TAPS_COLORS daw_ui_taps_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x1e, 0x22, 0x2a},
    .mid = {0x3a, 0x40, 0x4c},
    .tap = {0x48, 0xc0, 0xa0},
    .line = {0x30, 0x60, 0x90},
    .handle = {0x30, 0x90, 0xe0},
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

void daw_ui_taps_paint(const DAW_DEVICE *device, const DAW_UI_TAPS *taps,
                       const DAW_UI_TAPS_RESPONSE *taps_response, int focus,
                       int off, const DAW_UI_TAPS_COLORS *taps_colors, int w,
                       int h, int lane_h, int cell_w, int ch,
                       unsigned char *rgba) {
  const int pw = w * cell_w;
  const int px_h = h * ch;
  const int mid = lane_h * ch;

  for (int y = 0; y < px_h; y++) {
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, px_h, x, y, taps_colors->bg);
    }
  }
#define PX_X(ms) ((daw_ui_taps_x((ms), w) + 0.5) * cell_w)
  for (int ms = 500; ms < (int)DAW_UI_TAPS_SPAN_MS; ms += 500) {
    const int gx = (int)lround(PX_X((float)ms));
    for (int y = 0; y < px_h; y++) {
      put(rgba, pw, px_h, gx, y, taps_colors->grid);
    }
  }

  /* the times' lines down their halves (both while linked), under the
   * repeats */
  for (int j = 0; j < 2 && !taps->synced; j++) {
    if (j == 1 && taps->linked) {
      break;
    }

    const int x =
        (int)lround(PX_X(device->params[j ? taps->right : taps->left]));
    const int y0 = j ? mid : 0;
    const int y1 = j || taps->linked ? px_h : mid;

    for (int y = y0; y < y1; y += 2) {
      put(rgba, pw, px_h, x, y,
          j == focus ? taps_colors->focus : taps_colors->line);
    }
  }

  /* the repeats: a px column each of `taps_response`'s points, up for the
   * left, down for the right */
  /* (heights against the loudest repeat's) */
  float top = 0.0f;
  for (int i = 0; taps_response && i < taps_response->n; i++) {
    top = taps_response->left[i] > top ? taps_response->left[i] : top;
    top = taps_response->right[i] > top ? taps_response->right[i] : top;
  }

  if (taps_response && taps_response->n > 0 && top > 0.0f) {
    for (int x = 0; x < pw; x++) {
      /* the px's points' loudest (the time at the px: daw_ui_taps_x's,
       * backwards) */
      /* (a px either side too: a repeat a sample long three px wide) */
      const double t0 = ((x - 1.0) / cell_w - 0.5) / (w - 1);
      const double t1 = ((x + 2.0) / cell_w - 0.5) / (w - 1);

      if (t1 <= 0.0 || t0 >= 1.0) {
        continue;
      }

      const int i0 = t0 < 0.0 ? 0 : (int)(t0 * taps_response->n);
      int i1 = (int)(t1 * taps_response->n);
      i1 = i1 > taps_response->n ? taps_response->n : (i1 <= i0 ? i0 + 1 : i1);
      float peak_l = 0.0f;
      float peak_r = 0.0f;

      for (int i = i0; i < i1 && i < taps_response->n; i++) {
        peak_l =
            taps_response->left[i] > peak_l ? taps_response->left[i] : peak_l;
        peak_r =
            taps_response->right[i] > peak_r ? taps_response->right[i] : peak_r;
      }

      const int up = (int)lround(daw_ui_taps_height(peak_l / top) * mid);
      const int down =
          (int)lround(daw_ui_taps_height(peak_r / top) * (px_h - mid));

      for (int y = mid - up; y < mid; y++) {
        put(rgba, pw, px_h, x, y, off ? taps_colors->mid : taps_colors->tap);
      }

      for (int y = mid; y < mid + down; y++) {
        put(rgba, pw, px_h, x, y, off ? taps_colors->mid : taps_colors->tap);
      }
    }
  }

  for (int x = 0; x < pw; x++) {
    put(rgba, pw, px_h, x, mid, taps_colors->mid);
  }

  /* the times' triangles at their lines' ends */
  const int thick = ch / 2 > 2 ? ch / 2 : 2;
  for (int j = 0; j < 2 && !taps->synced; j++) {
    if (j == 1 && taps->linked) {
      break;
    }

    const unsigned char *color = j == focus ? taps_colors->focus
                                 : off      ? taps_colors->mid
                                            : taps_colors->handle;
    const int x =
        (int)lround(PX_X(device->params[j ? taps->right : taps->left]));

    for (int thick_at = 0; thick_at < thick; thick_at++) {
      const int half = (thick - thick_at) * cell_w / (2 * thick) + 1;
      const int y = j ? px_h - 1 - thick_at : thick_at;

      for (int dx = -half; dx <= half; dx++) {
        put(rgba, pw, px_h, x + dx, y, color);
      }
    }
  }

  /* the feedback: a triangle at the plot's end, a tick across */
  const unsigned char *color = focus == 2 ? taps_colors->focus
                               : off      ? taps_colors->mid
                                          : taps_colors->handle;
  double t = device->params[taps->feedback] /
             (taps->fb_max > 0.0f ? taps->fb_max : 1.0f);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  const int fy = (int)lround((h - 0.5 - t * (h - 1)) * ch);

  for (int x = pw - cell_w; x < pw; x++) {
    put(rgba, pw, px_h, x, fy, color);
  }

  for (int tt = 0; tt < thick; tt++) {
    const int half = (thick - tt) * ch / (3 * thick) + 1;
    for (int dy = -half; dy <= half; dy++) {
      put(rgba, pw, px_h, pw - 1 - tt, fy + dy, color);
    }
  }
#undef PX_X
}
