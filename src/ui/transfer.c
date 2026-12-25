#include "transfer.h"

#include <math.h>
#include <string.h>

#include "bands.h"
#include "engine/effects/dynamics.h"
#include "engine/effects/maximizer.h"
#include "engine/effects/updown.h"
#include "pen.h"

/* how fast a level shown falls, and how long readings may stand before
 * they're taken for none (the band display's) */
#define FALL_DB_S 24.0f
#define STILL_S 0.25

/* what handle param of `type`'s is */
static DAW_UI_TRANSFER_KIND kind_of(const DAW_DEVICE_TYPE *type,
                                    uint32_t param) {
  if ((type == &daw_gate_type && param == GATE_THRESHOLD) ||
      (type == &daw_updown_type && param == UD_LOW)) {
    return DAW_UI_TRANSFER_BELOW;
  }

  if ((type == &daw_limiter_type && param == LIM_CEILING) ||
      (type == &daw_maximizer_type && param == MX_CEILING)) {
    return DAW_UI_TRANSFER_CEILING;
  }

  return DAW_UI_TRANSFER_ABOVE;
}

int daw_ui_transfer(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                    DAW_UI_TRANSFER *out) {
  if (!device || !picture || picture->kind != DAW_PICTURE_TRANSFER ||
      !daw_dynamics_has(device->type) || !picture->handles ||
      !picture->n_handles || picture->n_handles > DAW_UI_TRANSFER_MAX) {
    return 0;
  }

  const DAW_DEVICE_TYPE *type = device->type;
  out->n = (int)picture->n_handles;
  out->ret =
      type == &daw_gate_type ? (uint32_t)GATE_RETURN : DAW_UI_TRANSFER_NONE;
  /* the thresholds' foot; the limiters' a gain's worth under their
   * ceilings' */
  out->lo_db = type == &daw_gate_type || type == &daw_updown_type ? -80.0f
               : type == &daw_limiter_type || type == &daw_maximizer_type
                   ? -48.0f
                   : -60.0f;

  for (int k = 0; k < out->n; k++) {
    out->param[k] = picture->handles[k];
    out->kind[k] = kind_of(type, picture->handles[k]);
  }

  return 1;
}

void daw_ui_transfer_geo(int w, int h, DAW_UI_TRANSFER_GEO *transfer_geo) {
  transfer_geo->axis = h >= 5 ? h - 1 : -1;
  transfer_geo->figures = h >= 7 ? 0 : -1;
  transfer_geo->plot_row = transfer_geo->figures + 1;
  transfer_geo->plot_h = (transfer_geo->axis >= 0 ? transfer_geo->axis : h) -
                         transfer_geo->plot_row;
  transfer_geo->plot_h = transfer_geo->plot_h < 1 ? 1 : transfer_geo->plot_h;
  transfer_geo->plot_col = 0;

  /* (a column clear at its right: the next group's knobs after it) */
  if (w >= 12) {
    transfer_geo->meter_col = w - DAW_UI_TRANSFER_METER_W;
    transfer_geo->plot_w = w - 1 - DAW_UI_TRANSFER_METER_W;
  }

  else {
    transfer_geo->meter_col = -1;
    transfer_geo->plot_w = w - 1;
  }

  transfer_geo->plot_w = transfer_geo->plot_w < 2 ? 2 : transfer_geo->plot_w;
}

float daw_ui_transfer_db(const DAW_DEVICE *device, float in_db) {
  return daw_dynamics_curve(device->type, device->params, in_db);
}

double daw_ui_transfer_at(const DAW_UI_TRANSFER *transfer, float db,
                          int count) {
  double t = ((double)db - transfer->lo_db) /
             ((double)DAW_UI_TRANSFER_HI_DB - transfer->lo_db);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (count - 1);
}

/* the level at a place across `count` cells (a cell's middle its whole
 * number) */
static float db_at(const DAW_UI_TRANSFER *transfer, double x, int count) {
  const double t = count > 1 ? x / (count - 1) : 0.0;
  return (float)(transfer->lo_db +
                 t * ((double)DAW_UI_TRANSFER_HI_DB - transfer->lo_db));
}

/* a braille cell's dot (dx 0..1 across, dy 0..3 down) */
static uint32_t dot(int dx, int dy) {
  static const uint32_t BITS[2][4] = {{0x01, 0x02, 0x04, 0x40},
                                      {0x08, 0x10, 0x20, 0x80}};
  return BITS[dx][dy];
}

void daw_ui_transfer_braille(const DAW_DEVICE *device,
                             const DAW_UI_TRANSFER *transfer, int unity, int w,
                             int h, uint32_t *cells) {
  memset(cells, 0, (size_t)w * (size_t)h * sizeof *cells);
  int last = -1;

  for (int j = 0; j < 2 * w; j++) {
    const float in = db_at(transfer, (j + 0.5) / 2.0 - 0.5, w);
    const float out = unity ? in : daw_ui_transfer_db(device, in);
    const double up =
        isfinite(out) ? daw_ui_transfer_at(transfer, out, h) : 0.0;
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

int daw_ui_transfer_way(const DAW_DEVICE *device,
                        const DAW_UI_TRANSFER *transfer, int idx) {
  if (idx < 0 || idx >= transfer->n) {
    return 0;
  }

  if (transfer->kind[idx] == DAW_UI_TRANSFER_CEILING) {
    return -1;
  }

  /* the gain 6 dB past it against the gain at it */
  const float at = device->params[transfer->param[idx]];
  const float past =
      transfer->kind[idx] == DAW_UI_TRANSFER_ABOVE ? at + 6.0f : at - 6.0f;
  const float moved = (daw_ui_transfer_db(device, past) - past) -
                      (daw_ui_transfer_db(device, at) - at);

  return moved < -0.05f ? -1 : moved > 0.05f ? 1 : 0;
}

int daw_ui_transfer_meter(float gain_db, int h) {
  float gain = fabsf(gain_db);
  gain = gain > DAW_UI_TRANSFER_METER_DB ? DAW_UI_TRANSFER_METER_DB : gain;
  return isfinite(gain_db)
             ? (int)lround(gain / DAW_UI_TRANSFER_METER_DB * h * 8)
             : h * 8;
}

static float db_of(float gain) {
  return gain > 0.0f ? 20.0f * log10f(gain) : -INFINITY;
}

void daw_ui_transfer_update(DAW_UI_TRANSFER_SHOWN *transfer_shown,
                            const DAW_DEVICE_TYPE *type, const void *state,
                            double dt) {
  DAW_DYN_READING reading = {0.0f, 1.0f, 0};
  const int count = state && daw_dynamics_read(type, state, &reading);
  const int moved = count && (!transfer_shown->live ||
                              reading.blocks != transfer_shown->blocks);

  transfer_shown->still = moved ? 0.0 : transfer_shown->still + dt;
  transfer_shown->blocks = reading.blocks;
  const int fresh = count && transfer_shown->still < STILL_S;
  transfer_shown->fresh = fresh;
  const float fall = (float)(FALL_DB_S * dt);
  const float now = fresh ? db_of(reading.level) : -INFINITY;
  const float held =
      transfer_shown->live ? transfer_shown->level - fall : -INFINITY;

  transfer_shown->level = now > held ? now : held;
  if (transfer_shown->level < -120.0f) {
    transfer_shown->level = -INFINITY;
  }

  /* none: back to no gain at the level's pace */
  const float db = fresh ? db_of(reading.gain) : 0.0f;
  if (fresh || !transfer_shown->live) {
    transfer_shown->gain = db; /* (-INFINITY: shut, a gate at no floor) */
  }

  else if (!isfinite(transfer_shown->gain)) {
    transfer_shown->gain =
        -DAW_UI_TRANSFER_METER_DB; /* (falling from the whole meter) */
  }

  else if (transfer_shown->gain > 0.0f) {
    transfer_shown->gain =
        transfer_shown->gain - fall > 0.0f ? transfer_shown->gain - fall : 0.0f;
  }

  else {
    transfer_shown->gain =
        transfer_shown->gain + fall < 0.0f ? transfer_shown->gain + fall : 0.0f;
  }

  transfer_shown->live = 1;
}

DAW_UI_TRANSFER_COLORS daw_ui_transfer_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x1e, 0x22, 0x2a},
    .unity = {0x3a, 0x40, 0x4c},
    .line = {0xe8, 0xb0, 0x40},
    .squash = {0xd0, 0x60, 0x40},
    .lift = {0x30, 0x90, 0xe0},
    .limit = {0xe0, 0x38, 0x58},
    .track = {0x2a, 0x2e, 0x38},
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

/* a over b, of 100 */
static void blend(unsigned char out[3], const unsigned char color_a[3],
                  const unsigned char color_b[3], int percent) {
  for (int k = 0; k < 3; k++) {
    out[k] =
        (unsigned char)((color_a[k] * percent + color_b[k] * (100 - percent)) /
                        100);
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

void daw_ui_transfer_paint(const DAW_DEVICE *device,
                           const DAW_UI_TRANSFER *transfer,
                           const DAW_UI_TRANSFER_SHOWN *transfer_shown,
                           int focus, int off,
                           const DAW_UI_TRANSFER_COLORS *transfer_colors,
                           int plot_w, int meter, int w, int h, int cell_w,
                           int ch, unsigned char *rgba) {
  const PX pixels = {rgba, w * cell_w, h * ch};
  const int pw = plot_w * cell_w;
  /* a level's px across, and up (from the top) */
#define PX_X(db) ((daw_ui_transfer_at(transfer, (db), plot_w) + 0.5) * cell_w)
#define PX_Y(db) ((h - 0.5 - daw_ui_transfer_at(transfer, (db), h)) * ch)
  /* the zones: a column past a threshold tinted the way it moves a level,
   * the rows over a ceiling the limit's */
  unsigned char tint[DAW_UI_TRANSFER_MAX][3];
  double at[DAW_UI_TRANSFER_MAX];
  int way[DAW_UI_TRANSFER_MAX];

  for (int j = 0; j < transfer->n; j++) {
    way[j] = off ? 0 : daw_ui_transfer_way(device, transfer, j);
    const float x = device->params[transfer->param[j]];

    at[j] = transfer->kind[j] == DAW_UI_TRANSFER_CEILING ? PX_Y(x) : PX_X(x);
    blend(tint[j],
          transfer->kind[j] == DAW_UI_TRANSFER_CEILING ? transfer_colors->limit
          : way[j] > 0 ? transfer_colors->lift
                       : transfer_colors->squash,
          transfer_colors->bg, 20);
  }

  for (int y = 0; y < pixels.h; y++) {
    for (int x = 0; x < pixels.w; x++) {
      const unsigned char *color = transfer_colors->bg;
      for (int j = 0; x < pw && j < transfer->n; j++) {
        const double at_x = x + 0.5;
        const double at_y = y + 0.5;
        const int past =
            transfer->kind[j] == DAW_UI_TRANSFER_CEILING ? at_y < at[j]
            : transfer->kind[j] == DAW_UI_TRANSFER_ABOVE ? at_x > at[j]
                                                         : at_x < at[j];

        color = way[j] && past ? tint[j] : color;
      }

      put(&pixels, x, y, color);
    }
  }

  /* the grid: every 12 dB down from 0, both ways */
  for (int step = 0; DAW_UI_TRANSFER_HI_DB - 12.0f * step >= transfer->lo_db;
       step++) {
    const float db = DAW_UI_TRANSFER_HI_DB - 12.0f * (float)step;
    const int gx = (int)lround(PX_X(db));
    const int gy = (int)lround(PX_Y(db));

    for (int y = 0; y < pixels.h; y++) {
      put(&pixels, gx, y, transfer_colors->grid);
    }

    for (int x = 0; x < pw; x++) {
      put(&pixels, x, gy, transfer_colors->grid);
    }
  }

  const int label_w = cell_w >= 8 ? 2 : 1;
  daw_ui_pen_line(rgba, pixels.w, pixels.h, PX_X(transfer->lo_db),
                  PX_Y(transfer->lo_db), PX_X(DAW_UI_TRANSFER_HI_DB),
                  PX_Y(DAW_UI_TRANSFER_HI_DB), 1.0, transfer_colors->unity);

  /* the gate's return: where it closes, dashed */
  if (transfer->ret != DAW_UI_TRANSFER_NONE) {
    const double x = PX_X(device->params[transfer->param[0]] -
                          device->params[transfer->ret]);
    for (int y = 0; y < pixels.h; y++) {
      if ((y / 3) % 2 == 0) {
        put(&pixels, (int)lround(x), y, transfer_colors->unity);
      }
    }
  }

  /* the curve: a point a px across, anti-aliased */
  DAW_UI_PEN pen;
  daw_ui_pen_begin(&pen, rgba, pixels.w, pixels.h, label_w,
                   off ? transfer_colors->unity : transfer_colors->line);

  for (int x = 0; x < pw; x++) {
    const float in = db_at(transfer, (x + 0.5) / cell_w - 0.5, plot_w);
    const float out = daw_ui_transfer_db(device, in);

    daw_ui_pen_to(&pen, x, isfinite(out) ? PX_Y(out) : pixels.h - 0.5 * ch);
  }

  daw_ui_pen_lift(&pen);
  /* the handles: a threshold a line down with a triangle at its end (the
   * plot's head over it, its foot under), a ceiling one across */
  const int thick = ch / 2 > 2 ? ch / 2 : 2;

  for (int j = 0; j < transfer->n; j++) {
    const unsigned char *color = j == focus ? transfer_colors->focus
                                 : off      ? transfer_colors->unity
                                 : transfer->kind[j] == DAW_UI_TRANSFER_CEILING
                                     ? transfer_colors->limit
                                 : way[j] > 0 ? transfer_colors->lift
                                 : way[j] < 0 ? transfer_colors->squash
                                              : transfer_colors->unity;
    const double x = at[j];

    if (transfer->kind[j] == DAW_UI_TRANSFER_CEILING) {
      line(&pixels, 0, x, pw - 1, x, 1, color);
      for (int thick_at = 0; thick_at < thick; thick_at++) {
        const int half = (thick - thick_at) * ch / (3 * thick) + 1;
        for (int dy = -half; dy <= half; dy++) {
          put(&pixels, pw - 1 - thick_at, (int)lround(x) + dy, color);
        }
      }

      continue;
    }

    line(&pixels, x, 0, x, pixels.h - 1, 1, color);
    const int below = transfer->kind[j] == DAW_UI_TRANSFER_BELOW;

    for (int thick_at = 0; thick_at < thick; thick_at++) {
      const int half = (thick - thick_at) * cell_w / (2 * thick) + 1;
      const int y = below ? pixels.h - 1 - thick_at : thick_at;

      for (int dx = -half; dx <= half; dx++) {
        put(&pixels, (int)lround(x) + dx, y, color);
      }
    }
  }

  /* the level: a disc where it meets the curve, in its meter zone */
  if (!off && transfer_shown && isfinite(transfer_shown->level) &&
      transfer_shown->level >= transfer->lo_db) {
    const double cx = PX_X(transfer_shown->level);
    const float out = daw_ui_transfer_db(device, transfer_shown->level);
    const double cy = isfinite(out) ? PX_Y(out) : pixels.h - 0.5 * ch;
    const double r = 0.4 * (cell_w < ch ? cell_w : ch) + 1.0;
    const unsigned char *zc =
        daw_ui_bands_colors.zone[daw_ui_bands_zone(transfer_shown->level)];

    daw_ui_pen_disc(rgba, pixels.w, pixels.h, cx - 0.5, cy - 0.5, r, 0.0, zc);
  }

  /* the meter: its bar down from its head by the gain, every 6 dB a gap */
  if (meter >= 0 && meter < w) {
    const int x0 = meter * cell_w + 1;
    const int x1 = pixels.w - 1;
    const int lit =
        transfer_shown
            ? (int)lround(daw_ui_transfer_meter(transfer_shown->gain, h) / 8.0 *
                          ch)
            : 0;
    const unsigned char *bar = off ? transfer_colors->unity
                               : transfer_shown && transfer_shown->gain > 0.0f
                                   ? transfer_colors->lift
                                   : transfer_colors->squash;

    for (int y = 0; y < pixels.h; y++) {
      const double db = (double)y / pixels.h * DAW_UI_TRANSFER_METER_DB;
      const int tick =
          y > 0 && (int)(db / 6.0) != (int)((y - 1.0) / pixels.h *
                                            DAW_UI_TRANSFER_METER_DB / 6.0);

      for (int x = x0; x < x1; x++) {
        put(&pixels, x, y,
            tick      ? transfer_colors->bg
            : y < lit ? bar
                      : transfer_colors->track);
      }
    }
  }
#undef PX_X
#undef PX_Y
}
