#include "filterbank.h"

#include <math.h>
#include <string.h>

/* how fast a level shown falls, and how long readings may stand before
 * they're taken for none (the band display's) */
#define FALL_DB_S 24.0f
#define STILL_S 0.25

int daw_ui_fbank(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                 DAW_UI_FBANK *out) {
  if (!device || !picture || picture->kind != DAW_PICTURE_FILTERBANK ||
      device->type != &daw_vocoder_type || !picture->handles ||
      picture->n_handles != 3) {
    return 0;
  }

  out->low = picture->handles[0];
  out->high = picture->handles[1];
  out->gate = picture->handles[2];

  return 1;
}

void daw_ui_fbank_geo(int w, int h, DAW_UI_FBANK_GEO *fbank_geo) {
  fbank_geo->axis = h >= 5 ? h - 1 : -1;
  fbank_geo->figures = h >= 7 ? 0 : -1;
  fbank_geo->plot_row = fbank_geo->figures + 1;
  fbank_geo->plot_h =
      (fbank_geo->axis >= 0 ? fbank_geo->axis : h) - fbank_geo->plot_row;
  fbank_geo->plot_h = fbank_geo->plot_h < 1 ? 1 : fbank_geo->plot_h;
  fbank_geo->plot_col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  fbank_geo->plot_w = w - 1 < 2 ? 2 : w - 1;
}

double daw_ui_fbank_x(float hz, int w) {
  double t = log((double)hz / DAW_UI_FBANK_LO_HZ) /
             log((double)DAW_UI_FBANK_HI_HZ / DAW_UI_FBANK_LO_HZ);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (w - 1);
}

double daw_ui_fbank_y(float db, int h) {
  double t = ((double)db - DAW_UI_FBANK_LO_DB) /
             ((double)DAW_UI_FBANK_HI_DB - DAW_UI_FBANK_LO_DB);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (h - 1);
}

static float db_of(float gain) {
  return gain > 0.0f ? 20.0f * log10f(gain) : -INFINITY;
}

void daw_ui_fbank_update(DAW_UI_FBANK_SHOWN *fbank_shown, const void *state,
                         double dt) {
  DAW_VOC_READING reading;
  reading.n = 0;
  reading.blocks = fbank_shown->blocks;

  if (state) {
    daw_vocoder_read(state, &reading);
  }

  const int moved =
      state && (!fbank_shown->live || reading.blocks != fbank_shown->blocks);
  fbank_shown->still = moved ? 0.0 : fbank_shown->still + dt;
  fbank_shown->blocks = reading.blocks;
  const int fresh = state && fbank_shown->still < STILL_S;
  fbank_shown->n = fresh ? reading.n : fbank_shown->n;
  const float fall = (float)(FALL_DB_S * dt);

  for (int k = 0; k < DAW_VOCODER_BANDS; k++) {
    const float now =
        fresh && k < reading.n ? db_of(reading.level[k]) : -INFINITY;
    const float held =
        fbank_shown->live ? fbank_shown->level[k] - fall : -INFINITY;

    fbank_shown->level[k] = now > held ? now : held;
    if (fbank_shown->level[k] < DAW_UI_FBANK_LO_DB - 20.0f) {
      fbank_shown->level[k] = -INFINITY;
    }
  }

  fbank_shown->live = 1;
}

void daw_ui_fbank_columns(const DAW_DEVICE *device,
                          const DAW_UI_FBANK_SHOWN *fbank_shown, int w,
                          float *db, int *band) {
  float hz[DAW_VOCODER_BANDS];
  const int bands = daw_vocoder_band_hz(device->params, hz);

  for (int x = 0; x < w; x++) {
    db[x] = -INFINITY;
    band[x] = 0;
  }

  for (int k = 0; k < bands; k++) {
    const int x = (int)lround(daw_ui_fbank_x(hz[k], w));
    band[x] = 1;
    const float l =
        fbank_shown && k < fbank_shown->n ? fbank_shown->level[k] : -INFINITY;

    db[x] = l > db[x] ? l : db[x];
  }
}

DAW_UI_FBANK_COLORS daw_ui_fbank_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x1e, 0x22, 0x2a},
    .foot = {0x3a, 0x40, 0x4c},
    .bar = {0x48, 0xc0, 0x60},
    .gated = {0x3a, 0x50, 0x40},
    .gate = {0xe8, 0xc0, 0x38},
    .range = {0x30, 0x90, 0xe0},
    .outside = {0x08, 0x09, 0x0c},
    .focus = {0xf4, 0xf4, 0xf4},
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

void daw_ui_fbank_paint(const DAW_DEVICE *device, const DAW_UI_FBANK *fbank,
                        const DAW_UI_FBANK_SHOWN *fbank_shown, int focus,
                        int off, const DAW_UI_FBANK_COLORS *fbank_colors, int w,
                        int h, int cell_w, int ch, unsigned char *rgba) {
  const PX pixels = {rgba, w * cell_w, h * ch};
#define PX_X(hz) ((daw_ui_fbank_x((hz), w) + 0.5) * cell_w)
#define PX_Y(db) ((h - 0.5 - daw_ui_fbank_y((db), h)) * ch)
  float lo = device->params[fbank->low];
  float hi = device->params[fbank->high];

  if (hi < lo) {
    const float swapped = lo;
    lo = hi;
    hi = swapped;
  }

  const double xl = PX_X(lo);
  const double xh = PX_X(hi);

  for (int y = 0; y < pixels.h; y++) {
    for (int x = 0; x < pixels.w; x++) {
      put(&pixels, x, y,
          x + 0.5 < xl || x + 0.5 > xh ? fbank_colors->outside
                                       : fbank_colors->bg);
    }
  }

  static const float GRID[] = {100.0f, 1000.0f, 10000.0f};
  for (int i = 0; i < 3; i++) {
    const int gx = (int)lround(PX_X(GRID[i]));
    for (int y = 0; y < pixels.h; y++) {
      put(&pixels, gx, y, fbank_colors->grid);
    }
  }

  /* the bands: a bar at each centre, as wide as the spacing allows */
  float hz[DAW_VOCODER_BANDS];
  const int bands = daw_vocoder_band_hz(device->params, hz);
  const float gate = device->params[fbank->gate];
  double bw = bands > 1 ? PX_X(hz[1]) - PX_X(hz[0]) - 1.0 : cell_w;
  bw = bw < 1.0 ? 1.0 : (bw > cell_w ? cell_w : bw);
  const double foot = pixels.h - 1;

  for (int j = 0; j < bands; j++) {
    const double cx = PX_X(hz[j]);
    const float l =
        fbank_shown && j < fbank_shown->n ? fbank_shown->level[j] : -INFINITY;
    const double top = isfinite(l) && !off ? PX_Y(l) : foot;
    const unsigned char *color = off        ? fbank_colors->foot
                                 : l < gate ? fbank_colors->gated
                                            : fbank_colors->bar;
    const int x0 = (int)lround(cx - bw / 2.0);
    const int x1 = (int)lround(cx + bw / 2.0);

    for (int x = x0; x < x1 || x == x0; x++) {
      for (int y = (int)lround(top); y < pixels.h; y++) {
        put(&pixels, x, y, color);
      }

      put(&pixels, x, pixels.h - 1,
          isfinite(l) && !off ? color : fbank_colors->foot);
    }
  }

  /* the gate: a line across (none at its bottom: off) */
  const int label_w = cell_w >= 8 ? 2 : 1;
  const int thick = ch / 2 > 2 ? ch / 2 : 2;

  if (gate > DAW_UI_FBANK_LO_DB) {
    const int gy = (int)lround(PX_Y(gate));
    for (int x = 0; x < pixels.w; x++) {
      put(&pixels, x, gy,
          focus == 2 ? fbank_colors->focus
          : off      ? fbank_colors->foot
                     : fbank_colors->gate);
    }
  }

  /* the range: low and high a line down, a triangle at the head */
  for (int j = 0; j < 2; j++) {
    const double x = j ? xh : xl;
    const unsigned char *color = focus == j ? fbank_colors->focus
                                 : off      ? fbank_colors->foot
                                            : fbank_colors->range;

    for (int y = 0; y < pixels.h; y++) {
      for (int dx = 0; dx < label_w; dx++) {
        put(&pixels, (int)lround(x - label_w / 2.0) + dx, y, color);
      }
    }

    for (int thick_at = 0; thick_at < thick; thick_at++) {
      const int half = (thick - thick_at) * cell_w / (2 * thick) + 1;
      for (int dx = -half; dx <= half; dx++) {
        put(&pixels, (int)lround(x) + dx, thick_at, color);
      }
    }
  }
#undef PX_X
#undef PX_Y
}
