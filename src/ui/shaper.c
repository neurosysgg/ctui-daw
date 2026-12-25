#include "shaper.h"

#include <math.h>
#include <string.h>

#include "bands.h"
#include "engine/effects/effects.h"
#include "pen.h"

/* how fast a level shown falls, and how long readings may stand before
 * they're taken for none (the band display's) */
#define FALL_DB_S 24.0f
#define STILL_S 0.25

int daw_ui_shaper(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                  DAW_UI_SHAPER *out) {
  if (!device || !picture || picture->kind != DAW_PICTURE_SHAPER ||
      device->type != &daw_saturator_type || !picture->handles ||
      picture->n_handles != 2) {
    return 0;
  }

  out->drive = picture->handles[0];
  out->bias = picture->handles[1];
  return 1;
}

void daw_ui_shaper_geo(int w, int h, DAW_UI_SHAPER_GEO *shaper_geo) {
  shaper_geo->axis = h >= 5 ? h - 1 : -1;
  shaper_geo->figures = h >= 7 ? 0 : -1;
  shaper_geo->plot_row = shaper_geo->figures + 1;
  shaper_geo->plot_h =
      (shaper_geo->axis >= 0 ? shaper_geo->axis : h) - shaper_geo->plot_row;
  shaper_geo->plot_h = shaper_geo->plot_h < 1 ? 1 : shaper_geo->plot_h;
  shaper_geo->plot_col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  shaper_geo->plot_w = w - 1 < 2 ? 2 : w - 1;
}

float daw_ui_shaper_out(const DAW_DEVICE *device, float in, int c) {
  return daw_saturator_curve(device->params, in, c);
}

double daw_ui_shaper_at(float value, int count) {
  double t = ((double)value + 1.0) / 2.0;
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (count - 1);
}

const char *daw_ui_shaper_curve_name(const DAW_DEVICE *device) {
  const DAW_PARAM_INFO *param = &device->type->params[SAT_CURVE];
  const int kind = (int)device->params[SAT_CURVE];
  return param->labels && kind >= 0 && kind <= (int)param->max
             ? param->labels[kind]
             : "";
}

int daw_ui_shaper_spread(const DAW_DEVICE *device) {
  return device->params[SAT_SPREAD] != 0.0f;
}

/* the sample at a place across `count` cells (a cell's middle its whole
 * number) */
static float in_at(double x, int count) {
  return (float)(count > 1 ? 2.0 * x / (count - 1) - 1.0 : 0.0);
}

/* a braille cell's dot (dx 0..1 across, dy 0..3 down) */
static uint32_t dot(int dx, int dy) {
  static const uint32_t BITS[2][4] = {{0x01, 0x02, 0x04, 0x40},
                                      {0x08, 0x10, 0x20, 0x80}};
  return BITS[dx][dy];
}

void daw_ui_shaper_braille(const DAW_DEVICE *device, int c, int w, int h,
                           uint32_t *cells) {
  memset(cells, 0, (size_t)w * (size_t)h * sizeof *cells);
  int last = -1;

  for (int j = 0; j < 2 * w; j++) {
    const float in = in_at((j + 0.5) / 2.0 - 0.5, w);
    const float out = c < 0 ? in : daw_ui_shaper_out(device, in, c);
    const double up = isfinite(out) ? daw_ui_shaper_at(out, h) : 0.0;
    /* a cell's middle is its whole number: from the top, in dots */
    int k = (int)floor((h - 0.5 - up) * 4.0);
    k = k < 0 ? 0 : (k > 4 * h - 1 ? 4 * h - 1 : k);
    /* down or up to the last column's: the line unbroken */
    int a = last < 0 ? k : (last < k ? last + 1 : k);
    int b = last < 0 ? k : (last > k ? last - 1 : k);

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

static float db_of(float gain) {
  return gain > 0.0f ? 20.0f * log10f(gain) : -INFINITY;
}

void daw_ui_shaper_update(DAW_UI_SHAPER_SHOWN *shaper_shown, const void *state,
                          double dt) {
  DAW_SAT_READING reading = {0.0f, shaper_shown->blocks};
  if (state) {
    daw_saturator_read(state, &reading);
  }

  const int moved =
      state && (!shaper_shown->live || reading.blocks != shaper_shown->blocks);
  shaper_shown->still = moved ? 0.0 : shaper_shown->still + dt;
  shaper_shown->blocks = reading.blocks;
  const int fresh = state && shaper_shown->still < STILL_S;
  const float fall = (float)(FALL_DB_S * dt);
  const float now = fresh ? db_of(reading.level) : -INFINITY;
  const float held =
      shaper_shown->live ? shaper_shown->level - fall : -INFINITY;

  shaper_shown->level = now > held ? now : held;
  if (shaper_shown->level < -90.0f) {
    shaper_shown->level = -INFINITY;
  }

  shaper_shown->live = 1;
}

float daw_ui_shaper_peak(const DAW_UI_SHAPER_SHOWN *shaper_shown) {
  if (!shaper_shown || !isfinite(shaper_shown->level)) {
    return 0.0f;
  }

  const float p = powf(10.0f, shaper_shown->level / 20.0f);
  return p > 1.0f ? 1.0f : p;
}

DAW_UI_SHAPER_COLORS daw_ui_shaper_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x1e, 0x22, 0x2a},
    .dry = {0x3a, 0x40, 0x4c},
    .line = {0xc8, 0xd0, 0xdc},
    .right = {0x68, 0x70, 0x80},
    .swept = {0x16, 0x1e, 0x1a},
    .handle = {0x30, 0x90, 0xe0},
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

/* a line from (x0, y0) to (x1, y1), `label_w` px thick */
static void line(const PX *pixels, double x0, double y0, double x1, double y1,
                 int label_w, const unsigned char color[3]) {
  const double dx = x1 - x0;
  const double dy = y1 - y0;
  const int count = (int)ceil(fmax(fabs(dx), fabs(dy))) + 1;

  for (int i = 0; i <= count; i++) {
    const double x = x0 + dx * i / count;
    const double y = y0 + dy * i / count;

    for (int a = 0; a < label_w; a++) {
      for (int b = 0; b < label_w; b++) {
        put(pixels, (int)floor(x - label_w / 2.0 + a + 0.5),
            (int)floor(y - label_w / 2.0 + b + 0.5), color);
      }
    }
  }
}

/* channel c's curve a point a px across, anti-aliased; only the px whose
 * input is within +-lim (all: 2) */
static void curve(const PX *pixels, const DAW_DEVICE *device, int c, int w,
                  int h, int cell_w, int ch, int label_w, float lim,
                  const unsigned char col[3]) {
  DAW_UI_PEN pen;
  daw_ui_pen_begin(&pen, pixels->rgba, pixels->w, pixels->h, label_w, col);

  for (int x = 0; x < pixels->w; x++) {
    const float in = in_at((x + 0.5) / cell_w - 0.5, w);
    const float out = daw_ui_shaper_out(device, in, c);
    const double y =
        (h - 0.5 - (isfinite(out) ? daw_ui_shaper_at(out, h) : 0.0)) * ch;

    if (fabsf(in) <= lim) {
      daw_ui_pen_to(&pen, x, y);
    }

    else {
      daw_ui_pen_lift(&pen);
    }
  }

  daw_ui_pen_lift(&pen);
}

void daw_ui_shaper_paint(const DAW_DEVICE *device, const DAW_UI_SHAPER *shaper,
                         const DAW_UI_SHAPER_SHOWN *shaper_shown, int focus,
                         int off, const DAW_UI_SHAPER_COLORS *shaper_colors,
                         int w, int h, int cell_w, int ch,
                         unsigned char *rgba) {
  const PX pixels = {rgba, w * cell_w, h * ch};
#define PX_X(s) ((daw_ui_shaper_at((s), w) + 0.5) * cell_w)
#define PX_Y(s) ((h - 0.5 - daw_ui_shaper_at((s), h)) * ch)
  /* the stretch the input sweeps: its columns tinted */
  const float peak = off ? 0.0f : daw_ui_shaper_peak(shaper_shown);
  const double sx0 = PX_X(-peak);
  const double sx1 = PX_X(peak);

  for (int y = 0; y < pixels.h; y++) {
    for (int x = 0; x < pixels.w; x++) {
      const int in = peak > 0.0f && x + 0.5 >= sx0 && x + 0.5 <= sx1;
      put(&pixels, x, y, in ? shaper_colors->swept : shaper_colors->bg);
    }
  }

  /* the grid: 0 and +-0.5, both ways */
  for (int i = -1; i <= 1; i++) {
    const int gx = (int)lround(PX_X(0.5f * (float)i));
    const int gy = (int)lround(PX_Y(0.5f * (float)i));

    for (int y = 0; y < pixels.h; y++) {
      put(&pixels, gx, y, shaper_colors->grid);
    }

    for (int x = 0; x < pixels.w; x++) {
      put(&pixels, x, gy, shaper_colors->grid);
    }
  }

  daw_ui_pen_line(rgba, pixels.w, pixels.h, PX_X(-1.0f), PX_Y(-1.0f),
                  PX_X(1.0f), PX_Y(1.0f), 1.0, shaper_colors->dry);
  const int label_w = cell_w >= 8 ? 2 : 1;

  if (daw_ui_shaper_spread(device)) {
    curve(&pixels, device, 1, w, h, cell_w, ch, label_w, 2.0f,
          off ? shaper_colors->dry : shaper_colors->right);
  }

  curve(&pixels, device, 0, w, h, cell_w, ch, label_w, 2.0f,
        off ? shaper_colors->dry : shaper_colors->line);
  if (peak > 0.0f) {
    const unsigned char *zc =
        daw_ui_bands_colors.zone[daw_ui_bands_zone(shaper_shown->level)];
    curve(&pixels, device, 0, w, h, cell_w, ch, label_w + 1, peak, zc);
  }

  /* the bias: a line down with a triangle at its head; the drive a
   * triangle at the plot's end, a tick across from it */
  const int thick = ch / 2 > 2 ? ch / 2 : 2;
  const unsigned char *bc = focus == 1 ? shaper_colors->focus
                            : off      ? shaper_colors->dry
                                       : shaper_colors->handle;
  const double bx = PX_X(device->params[shaper->bias]);

  for (int y = 0; y < pixels.h; y += 2) {
    put(&pixels, (int)lround(bx), y, bc);
  }

  for (int thick_at = 0; thick_at < thick; thick_at++) {
    const int half = (thick - thick_at) * cell_w / (2 * thick) + 1;
    for (int dx = -half; dx <= half; dx++) {
      put(&pixels, (int)lround(bx) + dx, thick_at, bc);
    }
  }

  const unsigned char *dc = focus == 0 ? shaper_colors->focus
                            : off      ? shaper_colors->dry
                                       : shaper_colors->handle;
  double pos = ((double)device->params[shaper->drive] - DAW_UI_SHAPER_LO_DB) /
               ((double)DAW_UI_SHAPER_HI_DB - DAW_UI_SHAPER_LO_DB);
  pos = pos < 0.0 ? 0.0 : (pos > 1.0 ? 1.0 : pos);
  const double dy = (h - 0.5 - pos * (h - 1)) * ch;

  line(&pixels, pixels.w - cell_w, dy, pixels.w - 1, dy, 1, dc);
  for (int tt = 0; tt < thick; tt++) {
    const int half = (thick - tt) * ch / (3 * thick) + 1;
    for (int ddy = -half; ddy <= half; ddy++) {
      put(&pixels, pixels.w - 1 - tt, (int)lround(dy) + ddy, dc);
    }
  }
#undef PX_X
#undef PX_Y
}
