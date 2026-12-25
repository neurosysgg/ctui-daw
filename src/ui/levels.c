#include "levels.h"

#include <math.h>
#include <string.h>

#include "bands.h"
#include "engine/effects/utility.h"

/* how fast a level shown falls, and how long readings may stand before
 * they're taken for none (the band display's) */
#define FALL_DB_S 24.0f
#define STILL_S 0.25

int daw_ui_levels(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                  DAW_UI_LEVELS *out) {
  if (!device || !picture || picture->kind != DAW_PICTURE_LEVELS ||
      device->type != &daw_utility_type || !picture->handles ||
      picture->n_handles != 2) {
    return 0;
  }

  out->gain = picture->handles[0];
  out->balance = picture->handles[1];
  out->gain_lo = device->type->params[out->gain].min;
  out->gain_hi = device->type->params[out->gain].max;

  return 1;
}

void daw_ui_levels_geo(int w, int h, DAW_UI_LEVELS_GEO *levels_geo) {
  int row = 0;
  levels_geo->figures = h >= 7 ? row++ : -1;
  levels_geo->bar[0] = h >= 6 ? row++ : -1;
  levels_geo->bar[1] = h >= 6 ? row++ : -1;
  row += h >= 10; /* (a gap between in and out) */
  levels_geo->bar[2] = row++;
  levels_geo->bar[3] = row++;
  levels_geo->scale = h >= 8 ? row++ : -1;
  row += h >= 10;
  levels_geo->gain = row < h ? row++ : -1;
  levels_geo->balance = row < h ? row++ : -1;
  levels_geo->col = DAW_UI_LEVELS_LABEL;
  /* (a column clear at its right: the next group's knobs after it) */
  levels_geo->w = w - 1 - levels_geo->col < 4 ? 4 : w - 1 - levels_geo->col;
}

double daw_ui_levels_x(float db, int count) {
  double t = ((double)db - DAW_UI_LEVELS_LO_DB) /
             ((double)DAW_UI_LEVELS_HI_DB - DAW_UI_LEVELS_LO_DB);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (count - 1);
}

int daw_ui_levels_fill(float db, int count) {
  if (!isfinite(db) || db <= DAW_UI_LEVELS_LO_DB) {
    return 0;
  }

  double t = ((double)db - DAW_UI_LEVELS_LO_DB) /
             ((double)DAW_UI_LEVELS_HI_DB - DAW_UI_LEVELS_LO_DB);
  t = t > 1.0 ? 1.0 : t;
  return (int)lround(t * count * 8);
}

static float db_of(float gain) {
  return gain > 0.0f ? 20.0f * log10f(gain) : -INFINITY;
}

void daw_ui_levels_update(DAW_UI_LEVELS_SHOWN *levels_shown, const void *state,
                          uint32_t rate, double dt) {
  float r[DAW_FX_LEVELS_N] = {0};
  uint32_t blocks = levels_shown->blocks;

  if (state) {
    DAW_FX_LEVELS *levels = daw_utility_levels(state);
    daw_fx_levels_watch(levels, rate / 2);
    daw_fx_levels_read(levels, r, &blocks);
  }

  const int moved =
      state && (!levels_shown->live || blocks != levels_shown->blocks);
  levels_shown->still = moved ? 0.0 : levels_shown->still + dt;
  levels_shown->blocks = blocks;
  const int fresh = state && levels_shown->still < STILL_S;
  const float fall = (float)(FALL_DB_S * dt);

  for (int k = 0; k < 4; k++) {
    /* (the first reading's from whenever it was watched last: not shown) */
    const float now = fresh && levels_shown->live ? db_of(r[k]) : -INFINITY;
    const float held =
        levels_shown->live ? levels_shown->level[k] - fall : -INFINITY;

    levels_shown->level[k] = now > held ? now : held;
    if (levels_shown->level[k] < DAW_UI_LEVELS_LO_DB - 20.0f) {
      levels_shown->level[k] = -INFINITY;
    }
  }

  levels_shown->live = 1;
}

DAW_UI_LEVELS_COLORS daw_ui_levels_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x1e, 0x22, 0x2a},
    .track = {0x1a, 0x1e, 0x26},
    .line = {0x3a, 0x40, 0x4c},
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

void daw_ui_levels_paint(const DAW_UI_LEVELS_SHOWN *levels_shown,
                         const int *rows, int off,
                         const DAW_UI_LEVELS_COLORS *levels_colors, int w,
                         int h, int cell_w, int ch, unsigned char *rgba) {
  const int pw = w * cell_w;
  const int px_h = h * ch;

  for (int y = 0; y < px_h; y++) {
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, px_h, x, y, levels_colors->bg);
    }
  }

  /* the grid: every 12 dB from 0 down (0 brighter), under the bars */
  int grid[64];
  int ng = 0;

  for (int db = 0; db >= (int)DAW_UI_LEVELS_LO_DB && ng < 64; db -= 12) {
    grid[ng++] = (int)lround((daw_ui_levels_x((float)db, w) + 0.5) * cell_w);
    for (int y = 0; y < px_h; y++) {
      put(rgba, pw, px_h, grid[ng - 1], y,
          db == 0 ? levels_colors->line : levels_colors->grid);
    }
  }

  /* each bar: its row less a px or two top and bottom, lit to its level */
  const int inset = ch / 6 > 1 ? ch / 6 : 1;
  for (int band = 0; band < 4; band++) {
    if (rows[band] < 0 || rows[band] >= h) {
      continue;
    }

    const float db = levels_shown ? levels_shown->level[band] : -INFINITY;
    const double lit = isfinite(db) && db > DAW_UI_LEVELS_LO_DB
                           ? (daw_ui_levels_x(db, w) + 0.5) * cell_w
                           : 0.0;

    for (int y = rows[band] * ch + inset; y < (rows[band] + 1) * ch - inset;
         y++) {
      for (int x = 0; x < pw; x++) {
        /* (the level at the px: daw_ui_levels_x's, backwards) */
        const float at =
            (float)(DAW_UI_LEVELS_LO_DB +
                    ((x + 0.5) / cell_w - 0.5) / (w > 1 ? w - 1 : 1) *
                        (DAW_UI_LEVELS_HI_DB - DAW_UI_LEVELS_LO_DB));
        const unsigned char *color =
            x + 0.5 < lit
                ? (off ? levels_colors->line
                       : daw_ui_bands_colors.zone[daw_ui_bands_zone(at)])
                : levels_colors->track;
        int on_grid = 0;

        for (int j = 0; j < ng; j++) {
          on_grid |= x == grid[j];
        }

        if (x + 0.5 < lit || !on_grid) {
          put(rgba, pw, px_h, x, y, color);
        }
      }
    }
  }
}
