#include "levels.h"

#include <math.h>
#include <string.h>

#include "bands.h"
#include "engine/effects/utility.h"

/* how fast a level shown falls, and how long readings may stand before
 * they're taken for none (the band display's) */
#define FALL_DB_S 24.0f
#define STILL_S 0.25

int daw_ui_levels(const DAW_DEVICE *d, const DAW_PICTURE *pic,
                  DAW_UI_LEVELS *out) {
  if (!d || !pic || pic->kind != DAW_PICTURE_LEVELS ||
      d->type != &daw_utility_type || !pic->handles || pic->n_handles != 2) {
    return 0;
  }
  out->gain = pic->handles[0];
  out->balance = pic->handles[1];
  out->gain_lo = d->type->params[out->gain].min;
  out->gain_hi = d->type->params[out->gain].max;
  return 1;
}

void daw_ui_levels_geo(int w, int h, DAW_UI_LEVELS_GEO *g) {
  int r = 0;
  g->figures = h >= 7 ? r++ : -1;
  g->bar[0] = h >= 6 ? r++ : -1;
  g->bar[1] = h >= 6 ? r++ : -1;
  r += h >= 10; /* (a gap between in and out) */
  g->bar[2] = r++;
  g->bar[3] = r++;
  g->scale = h >= 8 ? r++ : -1;
  r += h >= 10;
  g->gain = r < h ? r++ : -1;
  g->balance = r < h ? r++ : -1;
  g->col = DAW_UI_LEVELS_LABEL;
  /* (a column clear at its right: the next group's knobs after it) */
  g->w = w - 1 - g->col < 4 ? 4 : w - 1 - g->col;
}

double daw_ui_levels_x(float db, int n) {
  double t = ((double)db - DAW_UI_LEVELS_LO_DB) /
             ((double)DAW_UI_LEVELS_HI_DB - DAW_UI_LEVELS_LO_DB);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (n - 1);
}

int daw_ui_levels_fill(float db, int n) {
  if (!isfinite(db) || db <= DAW_UI_LEVELS_LO_DB) {
    return 0;
  }
  double t = ((double)db - DAW_UI_LEVELS_LO_DB) /
             ((double)DAW_UI_LEVELS_HI_DB - DAW_UI_LEVELS_LO_DB);
  t = t > 1.0 ? 1.0 : t;
  return (int)lround(t * n * 8);
}

static float db_of(float gain) {
  return gain > 0.0f ? 20.0f * log10f(gain) : -INFINITY;
}

void daw_ui_levels_update(DAW_UI_LEVELS_SHOWN *v, const void *state,
                          uint32_t rate, double dt) {
  float r[DAW_FX_LEVELS_N] = {0};
  uint32_t blocks = v->blocks;
  if (state) {
    DAW_FX_LEVELS *m = daw_utility_levels(state);
    daw_fx_levels_watch(m, rate / 2);
    daw_fx_levels_read(m, r, &blocks);
  }
  const int moved = state && (!v->live || blocks != v->blocks);
  v->still = moved ? 0.0 : v->still + dt;
  v->blocks = blocks;
  const int fresh = state && v->still < STILL_S;
  const float fall = (float)(FALL_DB_S * dt);
  for (int k = 0; k < 4; k++) {
    /* (the first reading's from whenever it was watched last: not shown) */
    const float now = fresh && v->live ? db_of(r[k]) : -INFINITY;
    const float held = v->live ? v->level[k] - fall : -INFINITY;
    v->level[k] = now > held ? now : held;
    if (v->level[k] < DAW_UI_LEVELS_LO_DB - 20.0f) {
      v->level[k] = -INFINITY;
    }
  }
  v->live = 1;
}

const DAW_UI_LEVELS_COLORS daw_ui_levels_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x1e, 0x22, 0x2a},
    .track = {0x1a, 0x1e, 0x26},
    .line = {0x3a, 0x40, 0x4c},
    .handle = {0x30, 0x90, 0xe0},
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

void daw_ui_levels_paint(const DAW_UI_LEVELS_SHOWN *v, const int *rows, int off,
                         const DAW_UI_LEVELS_COLORS *k, int w, int h, int cw,
                         int ch, unsigned char *rgba) {
  const int pw = w * cw, ph = h * ch;
  for (int y = 0; y < ph; y++) {
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, ph, x, y, k->bg);
    }
  }
  /* the grid: every 12 dB from 0 down (0 brighter), under the bars */
  int grid[64], ng = 0;
  for (int db = 0; db >= (int)DAW_UI_LEVELS_LO_DB && ng < 64; db -= 12) {
    grid[ng++] = (int)lround((daw_ui_levels_x((float)db, w) + 0.5) * cw);
    for (int y = 0; y < ph; y++) {
      put(rgba, pw, ph, grid[ng - 1], y, db == 0 ? k->line : k->grid);
    }
  }
  /* each bar: its row less a px or two top and bottom, lit to its level */
  const int inset = ch / 6 > 1 ? ch / 6 : 1;
  for (int b = 0; b < 4; b++) {
    if (rows[b] < 0 || rows[b] >= h) {
      continue;
    }
    const float db = v ? v->level[b] : -INFINITY;
    const double lit = isfinite(db) && db > DAW_UI_LEVELS_LO_DB
                           ? (daw_ui_levels_x(db, w) + 0.5) * cw
                           : 0.0;
    for (int y = rows[b] * ch + inset; y < (rows[b] + 1) * ch - inset; y++) {
      for (int x = 0; x < pw; x++) {
        /* (the level at the px: daw_ui_levels_x's, backwards) */
        const float at =
            (float)(DAW_UI_LEVELS_LO_DB +
                    ((x + 0.5) / cw - 0.5) / (w > 1 ? w - 1 : 1) *
                        (DAW_UI_LEVELS_HI_DB - DAW_UI_LEVELS_LO_DB));
        const unsigned char *c =
            x + 0.5 < lit
                ? (off ? k->line
                       : daw_ui_bands_colors.zone[daw_ui_bands_zone(at)])
                : k->track;
        int on_grid = 0;
        for (int j = 0; j < ng; j++) {
          on_grid |= x == grid[j];
        }
        if (x + 0.5 < lit || !on_grid) {
          put(rgba, pw, ph, x, y, c);
        }
      }
    }
  }
}
