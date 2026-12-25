#include "decay.h"

#include <math.h>
#include <string.h>

#include "engine/effects/reverb.h"
#include "pen.h"

int daw_ui_decay(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                 DAW_UI_DECAY *out) {
  if (!device || !picture || picture->kind != DAW_PICTURE_DECAY ||
      device->type != &daw_reverb_type || !picture->handles ||
      picture->n_handles != 2) {
    return 0;
  }

  out->predelay = picture->handles[0];
  out->decay = picture->handles[1];
  return 1;
}

void daw_ui_decay_geo(int w, int h, DAW_UI_DECAY_GEO *decay_geo) {
  decay_geo->axis = h >= 5 ? h - 1 : -1;
  decay_geo->figures = h >= 7 ? 0 : -1;
  decay_geo->plot_row = decay_geo->figures + 1;
  decay_geo->plot_h =
      (decay_geo->axis >= 0 ? decay_geo->axis : h) - decay_geo->plot_row;
  decay_geo->plot_h = decay_geo->plot_h < 2 ? 2 : decay_geo->plot_h;
  decay_geo->lane_h = decay_geo->plot_h / 2;
  decay_geo->plot_col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  decay_geo->plot_w = w - 1 < 4 ? 4 : w - 1;
}

double daw_ui_decay_x(float ms, int count) {
  double t = ms > 0.0f
                 ? log((double)ms / DAW_UI_DECAY_LO_MS) /
                       log((double)DAW_UI_DECAY_HI_MS / DAW_UI_DECAY_LO_MS)
                 : 0.0;
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (count - 1);
}

double daw_ui_decay_y(float db, int count) {
  double t = ((double)db - DAW_UI_DECAY_LO_DB) / -DAW_UI_DECAY_LO_DB;
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (count - 1);
}

float daw_ui_decay_ms(int i, int count) {
  return (float)(DAW_UI_DECAY_LO_MS *
                 exp(log((double)DAW_UI_DECAY_HI_MS / DAW_UI_DECAY_LO_MS) *
                     (i + 1.0) / count));
}

const DAW_UI_DECAY_RESPONSE *
daw_ui_decay_response(DAW_UI_DECAY_RESPONSE *decay_response,
                      const DAW_DEVICE *device, uint32_t rate, int count) {
  count = count > DAW_UI_DECAY_MAX ? DAW_UI_DECAY_MAX : count;
  const uint32_t n_params =
      device->type->n_params < 32 ? device->type->n_params : 32;

  if (decay_response->valid && decay_response->n == count &&
      decay_response->rate == rate &&
      !memcmp(decay_response->params, device->params,
              n_params * sizeof *device->params)) {
    return decay_response;
  }

  memcpy(decay_response->params, device->params,
         n_params * sizeof *device->params);
  decay_response->n = count;
  decay_response->rate = rate;
  decay_response->valid = daw_reverb_response(
      device->params, rate ? rate : 48000, count, DAW_UI_DECAY_LO_MS,
      DAW_UI_DECAY_HI_MS, decay_response->whole, decay_response->highs,
      &decay_response->worked);

  if (!decay_response->valid) {
    return NULL;
  }

  /* past what's worked out: on from its last at the decay's slope (60 dB
   * a decay; the highs keeping their distance) */
  int last = -1;
  for (int i = 0; i < count; i++) {
    last = isfinite(decay_response->whole[i]) ? i : last;
  }

  if (last >= 0) {
    const float slope = -60.0f / (device->params[REV_DECAY] * 1000.0f);
    const float t0 = daw_ui_decay_ms(last, count);
    const float gap =
        isfinite(decay_response->highs[last])
            ? decay_response->highs[last] - decay_response->whole[last]
            : -30.0f;

    for (int i = last + 1; i < count; i++) {
      const float db = decay_response->whole[last] +
                       slope * (daw_ui_decay_ms(i, count) - t0);
      decay_response->whole[i] =
          db < DAW_UI_DECAY_LO_DB - 10.0f ? -INFINITY : db;
      decay_response->highs[i] = isfinite(decay_response->whole[i])
                                     ? decay_response->whole[i] + gap
                                     : -INFINITY;
    }
  }

  return decay_response;
}

DAW_UI_DECAY_COLORS daw_ui_decay_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x1e, 0x22, 0x2a},
    .tail = {0x70, 0xa8, 0xe0},
    .highs = {0xe8, 0xb0, 0x40},
    .fill = {0x18, 0x26, 0x38},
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

void daw_ui_decay_paint(const DAW_DEVICE *device, const DAW_UI_DECAY *decay,
                        const DAW_UI_DECAY_RESPONSE *decay_response, int focus,
                        int off, const DAW_UI_DECAY_COLORS *decay_colors, int w,
                        int h, int lane_h, int cell_w, int ch,
                        unsigned char *rgba) {
  const int pw = w * cell_w;
  const int px_h = h * ch;
  const int mid = lane_h * ch;

  for (int y = 0; y < px_h; y++) {
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, px_h, x, y, decay_colors->bg);
    }
  }
#define PX_X(ms) ((daw_ui_decay_x((ms), w) + 0.5) * cell_w)
#define PX_Y(db) ((h - 0.5 - daw_ui_decay_y((db), h)) * ch)
  for (int dec = 1; dec <= 4; dec++) {
    /* 10 ms .. 10 s */
    const int gx = (int)lround(PX_X(powf(10.0f, (float)dec)));
    for (int y = 0; y < px_h; y++) {
      put(rgba, pw, px_h, gx, y, decay_colors->grid);
    }
  }

  for (int db = -24; db > (int)DAW_UI_DECAY_LO_DB; db -= 24) {
    const int gy = (int)lround(PX_Y((float)db));
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, px_h, x, gy, decay_colors->grid);
    }
  }

  /* the handles' lines, under the tail */
  const float at[2] = {device->params[decay->predelay],
                       device->params[decay->decay] * 1000.0f};
  for (int j = 0; j < 2; j++) {
    const int x = (int)lround(PX_X(at[j]));
    for (int y = j ? mid : 0; y < (j ? px_h : mid); y += 2) {
      put(rgba, pw, px_h, x, y,
          j == focus ? decay_colors->focus : decay_colors->line);
    }
  }

  /* the tail: filled under its line, the highs' line over it */
  const int label_w = cell_w >= 8 ? 2 : 1;
  if (decay_response && decay_response->n > 0) {
    /* (a px's centre half a px under its top: its rows from y) */
    DAW_UI_PEN tail;
    DAW_UI_PEN highs;

    daw_ui_pen_begin(&tail, rgba, pw, px_h, label_w,
                     off ? decay_colors->line : decay_colors->tail);
    daw_ui_pen_begin(&highs, rgba, pw, px_h, 1,
                     off ? decay_colors->line : decay_colors->highs);

    for (int x = 0; x < pw; x++) {
      /* (the time at the px: daw_ui_decay_x's, backwards) */
      const double pos = ((x + 0.5) / cell_w - 0.5) / (w - 1);
      /* (the half cells at the ends: the ends' points) */
      int i = (int)((pos < 0.0 ? 0.0 : pos) * decay_response->n);
      i = i >= decay_response->n ? decay_response->n - 1 : i;
      const float ms = daw_ui_decay_ms(i, decay_response->n);
      const int carried = ms > decay_response->worked;

      if (isfinite(decay_response->whole[i]) &&
          decay_response->whole[i] > DAW_UI_DECAY_LO_DB) {
        const double y = PX_Y(decay_response->whole[i]);
        for (int yy = (int)lround(y); yy < px_h; yy++) {
          put(rgba, pw, px_h, x, yy, decay_colors->fill);
        }

        if (carried && x % 3 == 2) {
          daw_ui_pen_lift(&tail); /* (worked out past here: dashed) */
        }

        daw_ui_pen_to(&tail, x, y - 0.5);
      }

      else {
        daw_ui_pen_lift(&tail);
      }

      if (isfinite(decay_response->highs[i]) &&
          decay_response->highs[i] > DAW_UI_DECAY_LO_DB) {
        const double y = PX_Y(decay_response->highs[i]);
        if (carried && x % 3 == 2) {
          daw_ui_pen_lift(&highs);
        }

        daw_ui_pen_to(&highs, x, y - 0.5);
      }

      else {
        daw_ui_pen_lift(&highs);
      }
    }

    daw_ui_pen_lift(&tail);
    daw_ui_pen_lift(&highs);
  }

  /* the handles' triangles: the predelay's at the head, the decay's at
   * the foot */
  const int thick = ch / 2 > 2 ? ch / 2 : 2;
  for (int j = 0; j < 2; j++) {
    const unsigned char *color = j == focus ? decay_colors->focus
                                 : off      ? decay_colors->line
                                            : decay_colors->handle;
    const int x = (int)lround(PX_X(at[j]));

    for (int thick_at = 0; thick_at < thick; thick_at++) {
      const int half = (thick - thick_at) * cell_w / (2 * thick) + 1;
      const int y = j ? px_h - 1 - thick_at : thick_at;

      for (int dx = -half; dx <= half; dx++) {
        put(rgba, pw, px_h, x + dx, y, color);
      }
    }
  }
#undef PX_X
#undef PX_Y
}
