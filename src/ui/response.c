#include "response.h"

#include <math.h>
#include <string.h>

#include "engine/effects/multifx.h"

int daw_ui_response(const DAW_DEVICE *d, const DAW_PICTURE *pic,
                    DAW_UI_RESPONSE *out) {
  if (!d || !pic || pic->kind != DAW_PICTURE_RESPONSE ||
      d->type != &daw_multifx_type || !pic->handles ||
      pic->n_handles != 5 + DAW_UI_RESPONSE_FORMANTS) {
    return 0;
  }
  out->freq[0] = pic->handles[0];
  out->gain[0] = pic->handles[1];
  out->freq[1] = pic->handles[2];
  out->gain[1] = pic->handles[3];
  out->comb = pic->handles[4];
  for (int k = 0; k < DAW_UI_RESPONSE_FORMANTS; k++) {
    out->formant[k] = pic->handles[5 + k];
  }
  out->eq_on = d->params[SFX_EQ_ON] >= 0.5f;
  out->filter_on = d->params[SFX_FIL_ON] >= 0.5f;
  out->bank = (int)d->params[SFX_FIL_TYPE] == SFX_BANK;
  return 1;
}

void daw_ui_response_geo(int w, int h, DAW_UI_RESPONSE_GEO *g) {
  g->axis = h >= 5 ? h - 1 : -1;
  g->figures = h >= 7 ? 0 : -1;
  g->strip = g->figures + 1;
  g->plot_row = g->strip + 1;
  g->plot_h = (g->axis >= 0 ? g->axis : h) - g->plot_row;
  g->plot_h = g->plot_h < 1 ? 1 : g->plot_h;
  g->plot_col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  g->plot_w = w - 1 < 4 ? 4 : w - 1;
}

double daw_ui_response_x(float hz, int n) {
  double t =
      hz > 0.0f ? log((double)hz / DAW_UI_RESPONSE_LO_HZ) /
                      log((double)DAW_UI_RESPONSE_HI_HZ / DAW_UI_RESPONSE_LO_HZ)
                : 0.0;
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (n - 1);
}

double daw_ui_response_y(float db, int n) {
  double t = ((double)db + DAW_UI_RESPONSE_DB) / (2.0 * DAW_UI_RESPONSE_DB);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (n - 1);
}

const DAW_UI_RESPONSE_KEPT *daw_ui_response_kept(DAW_UI_RESPONSE_KEPT *r,
                                                 const DAW_DEVICE *d,
                                                 uint32_t rate, int n) {
  n = n > DAW_UI_RESPONSE_MAX ? DAW_UI_RESPONSE_MAX : n;
  const uint32_t np = d->type->n_params < 48 ? d->type->n_params : 48;
  if (r->valid && r->n == n && r->rate == rate &&
      !memcmp(r->params, d->params, np * sizeof *d->params)) {
    return r;
  }
  memcpy(r->params, d->params, np * sizeof *d->params);
  r->n = n;
  r->rate = rate;
  r->valid =
      daw_multifx_response(d->params, rate ? rate : 48000, n,
                           DAW_UI_RESPONSE_LO_HZ, DAW_UI_RESPONSE_HI_HZ, r->db);
  return r->valid ? r : NULL;
}

const DAW_UI_RESPONSE_COLORS daw_ui_response_colors = {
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

void daw_ui_response_paint(const DAW_DEVICE *d, const DAW_UI_RESPONSE *rs,
                           const DAW_UI_RESPONSE_KEPT *r, int focus, int off,
                           const DAW_UI_RESPONSE_COLORS *k, int w, int h,
                           int cw, int ch, unsigned char *rgba) {
  const int pw = w * cw, ph = h * ch;
  for (int y = 0; y < ph; y++) {
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, ph, x, y, k->bg);
    }
  }
#define PX_X(hz) ((daw_ui_response_x((hz), w) + 0.5) * cw)
#define PX_Y(db) ((h - 0.5 - daw_ui_response_y((db), h)) * ch)
  static const float GRID[] = {100.0f, 1000.0f, 10000.0f};
  for (int i = 0; i < 3; i++) {
    const int gx = (int)lround(PX_X(GRID[i]));
    for (int y = 0; y < ph; y++) {
      put(rgba, pw, ph, gx, y, k->grid);
    }
  }
  for (int db = -12; db <= 12; db += 12) {
    const int gy = (int)lround(PX_Y((float)db));
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, ph, x, gy, db ? k->grid : k->zero);
    }
  }
  /* the filter's frequencies: dotted lines down the plot */
  const int nf = rs->bank ? DAW_UI_RESPONSE_FORMANTS : 1;
  for (int j = 0; j < nf; j++) {
    const uint32_t param = rs->bank ? rs->formant[j] : rs->comb;
    const int x = (int)lround(PX_X(d->params[param]));
    const int fi = 4 + (rs->bank ? 1 + j : 0);
    for (int y = 0; y < ph; y += 3) {
      put(rgba, pw, ph, x, y,
          fi == focus             ? k->focus
          : rs->filter_on && !off ? k->mark
                                  : k->grid);
    }
  }
  /* the curve, what's raised and cut tinted to 0 dB */
  const int lw = cw >= 8 ? 2 : 1;
  const double zy = PX_Y(0.0f);
  if (r && r->n > 0) {
    double ly = -1.0;
    for (int x = 0; x < pw; x++) {
      const double t = ((x + 0.5) / cw - 0.5) / (w - 1);
      /* (the half cells at the ends: the ends' points) */
      int i = (int)((t < 0.0 ? 0.0 : t) * r->n);
      i = i >= r->n ? r->n - 1 : i;
      const float db = isfinite(r->db[i]) ? r->db[i] : -DAW_UI_RESPONSE_DB;
      const double y = PX_Y(db);
      if (!off) {
        for (int yy = (int)lround(fmin(y, zy)); yy < (int)lround(fmax(y, zy));
             yy++) {
          put(rgba, pw, ph, x, yy, db > 0.0f ? k->lift : k->cut);
        }
      }
      const double a = ly < 0.0 ? y : ly;
      for (int yy = (int)floor(fmin(a, y) - lw / 2.0 + 0.5);
           yy <= (int)floor(fmax(a, y) + lw / 2.0 - 0.5); yy++) {
        put(rgba, pw, ph, x, yy, off ? k->zero : k->line);
      }
      ly = y;
    }
  }
  /* the shelves' nodes */
  const double rad = 0.4 * (cw < ch ? cw : ch) + 1.0;
  for (int j = 0; j < 2; j++) {
    const double cx = PX_X(d->params[rs->freq[j]]),
                 cy = PX_Y(d->params[rs->gain[j]]);
    const int fo = focus == 2 * j || focus == 2 * j + 1;
    const unsigned char *c = fo                  ? k->focus
                             : rs->eq_on && !off ? k->node
                                                 : k->zero;
    for (int y = (int)floor(cy - rad); y <= (int)ceil(cy + rad); y++) {
      for (int x = (int)floor(cx - rad); x <= (int)ceil(cx + rad); x++) {
        const double ex = x + 0.5 - cx, ey = y + 0.5 - cy;
        if (ex * ex + ey * ey <= rad * rad) {
          put(rgba, pw, ph, x, y, c);
        }
      }
    }
  }
#undef PX_X
#undef PX_Y
}
