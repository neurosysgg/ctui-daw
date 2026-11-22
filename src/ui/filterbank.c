#include "filterbank.h"

#include <math.h>
#include <string.h>

/* how fast a level shown falls, and how long readings may stand before
 * they're taken for none (the band display's) */
#define FALL_DB_S 24.0f
#define STILL_S 0.25

int daw_ui_fbank(const DAW_DEVICE *d, const DAW_PICTURE *pic,
                 DAW_UI_FBANK *out) {
  if (!d || !pic || pic->kind != DAW_PICTURE_FILTERBANK ||
      d->type != &daw_vocoder_type || !pic->handles || pic->n_handles != 3) {
    return 0;
  }
  out->low = pic->handles[0];
  out->high = pic->handles[1];
  out->gate = pic->handles[2];
  return 1;
}

void daw_ui_fbank_geo(int w, int h, DAW_UI_FBANK_GEO *g) {
  g->axis = h >= 5 ? h - 1 : -1;
  g->figures = h >= 7 ? 0 : -1;
  g->plot_row = g->figures + 1;
  g->plot_h = (g->axis >= 0 ? g->axis : h) - g->plot_row;
  g->plot_h = g->plot_h < 1 ? 1 : g->plot_h;
  g->plot_col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  g->plot_w = w - 1 < 2 ? 2 : w - 1;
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

void daw_ui_fbank_update(DAW_UI_FBANK_SHOWN *v, const void *state, double dt) {
  DAW_VOC_READING r;
  r.n = 0;
  r.blocks = v->blocks;
  if (state) {
    daw_vocoder_read(state, &r);
  }
  const int moved = state && (!v->live || r.blocks != v->blocks);
  v->still = moved ? 0.0 : v->still + dt;
  v->blocks = r.blocks;
  const int fresh = state && v->still < STILL_S;
  v->n = fresh ? r.n : v->n;
  const float fall = (float)(FALL_DB_S * dt);
  for (int k = 0; k < DAW_VOCODER_BANDS; k++) {
    const float now = fresh && k < r.n ? db_of(r.level[k]) : -INFINITY;
    const float held = v->live ? v->level[k] - fall : -INFINITY;
    v->level[k] = now > held ? now : held;
    if (v->level[k] < DAW_UI_FBANK_LO_DB - 20.0f) {
      v->level[k] = -INFINITY;
    }
  }
  v->live = 1;
}

void daw_ui_fbank_columns(const DAW_DEVICE *d, const DAW_UI_FBANK_SHOWN *v,
                          int w, float *db, int *band) {
  float hz[DAW_VOCODER_BANDS];
  const int n = daw_vocoder_band_hz(d->params, hz);
  for (int x = 0; x < w; x++) {
    db[x] = -INFINITY;
    band[x] = 0;
  }
  for (int k = 0; k < n; k++) {
    const int x = (int)lround(daw_ui_fbank_x(hz[k], w));
    band[x] = 1;
    const float l = v && k < v->n ? v->level[k] : -INFINITY;
    db[x] = l > db[x] ? l : db[x];
  }
}

const DAW_UI_FBANK_COLORS daw_ui_fbank_colors = {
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

static void put(const PX *p, int x, int y, const unsigned char c[3]) {
  if (x >= 0 && x < p->w && y >= 0 && y < p->h) {
    unsigned char *o = p->rgba + 4 * ((size_t)y * (size_t)p->w + (size_t)x);
    o[0] = c[0];
    o[1] = c[1];
    o[2] = c[2];
    o[3] = 0xff;
  }
}

void daw_ui_fbank_paint(const DAW_DEVICE *d, const DAW_UI_FBANK *fb,
                        const DAW_UI_FBANK_SHOWN *v, int focus, int off,
                        const DAW_UI_FBANK_COLORS *k, int w, int h, int cw,
                        int ch, unsigned char *rgba) {
  const PX p = {rgba, w * cw, h * ch};
#define PX_X(hz) ((daw_ui_fbank_x((hz), w) + 0.5) * cw)
#define PX_Y(db) ((h - 0.5 - daw_ui_fbank_y((db), h)) * ch)
  float lo = d->params[fb->low], hi = d->params[fb->high];
  if (hi < lo) {
    const float t = lo;
    lo = hi;
    hi = t;
  }
  const double xl = PX_X(lo), xh = PX_X(hi);
  for (int y = 0; y < p.h; y++) {
    for (int x = 0; x < p.w; x++) {
      put(&p, x, y, x + 0.5 < xl || x + 0.5 > xh ? k->outside : k->bg);
    }
  }
  static const float GRID[] = {100.0f, 1000.0f, 10000.0f};
  for (int i = 0; i < 3; i++) {
    const int gx = (int)lround(PX_X(GRID[i]));
    for (int y = 0; y < p.h; y++) {
      put(&p, gx, y, k->grid);
    }
  }
  /* the bands: a bar at each centre, as wide as the spacing allows */
  float hz[DAW_VOCODER_BANDS];
  const int n = daw_vocoder_band_hz(d->params, hz);
  const float gate = d->params[fb->gate];
  double bw = n > 1 ? PX_X(hz[1]) - PX_X(hz[0]) - 1.0 : cw;
  bw = bw < 1.0 ? 1.0 : (bw > cw ? cw : bw);
  const double foot = p.h - 1;
  for (int j = 0; j < n; j++) {
    const double cx = PX_X(hz[j]);
    const float l = v && j < v->n ? v->level[j] : -INFINITY;
    const double top = isfinite(l) && !off ? PX_Y(l) : foot;
    const unsigned char *c = off ? k->foot : l < gate ? k->gated : k->bar;
    const int x0 = (int)lround(cx - bw / 2.0), x1 = (int)lround(cx + bw / 2.0);
    for (int x = x0; x < x1 || x == x0; x++) {
      for (int y = (int)lround(top); y < p.h; y++) {
        put(&p, x, y, c);
      }
      put(&p, x, p.h - 1, isfinite(l) && !off ? c : k->foot);
    }
  }
  /* the gate: a line across (none at its bottom: off) */
  const int lw = cw >= 8 ? 2 : 1, th = ch / 2 > 2 ? ch / 2 : 2;
  if (gate > DAW_UI_FBANK_LO_DB) {
    const int gy = (int)lround(PX_Y(gate));
    for (int x = 0; x < p.w; x++) {
      put(&p, x, gy, focus == 2 ? k->focus : off ? k->foot : k->gate);
    }
  }
  /* the range: low and high a line down, a triangle at the head */
  for (int j = 0; j < 2; j++) {
    const double x = j ? xh : xl;
    const unsigned char *c = focus == j ? k->focus : off ? k->foot : k->range;
    for (int y = 0; y < p.h; y++) {
      for (int dx = 0; dx < lw; dx++) {
        put(&p, (int)lround(x - lw / 2.0) + dx, y, c);
      }
    }
    for (int t = 0; t < th; t++) {
      const int half = (th - t) * cw / (2 * th) + 1;
      for (int dx = -half; dx <= half; dx++) {
        put(&p, (int)lround(x) + dx, t, c);
      }
    }
  }
#undef PX_X
#undef PX_Y
}
