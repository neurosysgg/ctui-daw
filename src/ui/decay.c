#include "decay.h"

#include <math.h>
#include <string.h>

#include "engine/effects/reverb.h"

int daw_ui_decay(const DAW_DEVICE *d, const DAW_PICTURE *pic,
                 DAW_UI_DECAY *out) {
  if (!d || !pic || pic->kind != DAW_PICTURE_DECAY ||
      d->type != &daw_reverb_type || !pic->handles || pic->n_handles != 2) {
    return 0;
  }
  out->predelay = pic->handles[0];
  out->decay = pic->handles[1];
  return 1;
}

void daw_ui_decay_geo(int w, int h, DAW_UI_DECAY_GEO *g) {
  g->axis = h >= 5 ? h - 1 : -1;
  g->figures = h >= 7 ? 0 : -1;
  g->plot_row = g->figures + 1;
  g->plot_h = (g->axis >= 0 ? g->axis : h) - g->plot_row;
  g->plot_h = g->plot_h < 2 ? 2 : g->plot_h;
  g->lane_h = g->plot_h / 2;
  g->plot_col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  g->plot_w = w - 1 < 4 ? 4 : w - 1;
}

double daw_ui_decay_x(float ms, int n) {
  double t = ms > 0.0f
                 ? log((double)ms / DAW_UI_DECAY_LO_MS) /
                       log((double)DAW_UI_DECAY_HI_MS / DAW_UI_DECAY_LO_MS)
                 : 0.0;
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (n - 1);
}

double daw_ui_decay_y(float db, int n) {
  double t = ((double)db - DAW_UI_DECAY_LO_DB) / -DAW_UI_DECAY_LO_DB;
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (n - 1);
}

float daw_ui_decay_ms(int i, int n) {
  return (float)(DAW_UI_DECAY_LO_MS *
                 exp(log((double)DAW_UI_DECAY_HI_MS / DAW_UI_DECAY_LO_MS) *
                     (i + 1.0) / n));
}

const DAW_UI_DECAY_RESPONSE *daw_ui_decay_response(DAW_UI_DECAY_RESPONSE *r,
                                                   const DAW_DEVICE *d,
                                                   uint32_t rate, int n) {
  n = n > DAW_UI_DECAY_MAX ? DAW_UI_DECAY_MAX : n;
  const uint32_t np = d->type->n_params < 32 ? d->type->n_params : 32;
  if (r->valid && r->n == n && r->rate == rate &&
      !memcmp(r->params, d->params, np * sizeof *d->params)) {
    return r;
  }
  memcpy(r->params, d->params, np * sizeof *d->params);
  r->n = n;
  r->rate = rate;
  r->valid =
      daw_reverb_response(d->params, rate ? rate : 48000, n, DAW_UI_DECAY_LO_MS,
                          DAW_UI_DECAY_HI_MS, r->whole, r->highs, &r->worked);
  if (!r->valid) {
    return NULL;
  }
  /* past what's worked out: on from its last at the decay's slope (60 dB
   * a decay; the highs keeping their distance) */
  int last = -1;
  for (int i = 0; i < n; i++) {
    last = isfinite(r->whole[i]) ? i : last;
  }
  if (last >= 0) {
    const float slope = -60.0f / (d->params[REV_DECAY] * 1000.0f);
    const float t0 = daw_ui_decay_ms(last, n);
    const float gap =
        isfinite(r->highs[last]) ? r->highs[last] - r->whole[last] : -30.0f;
    for (int i = last + 1; i < n; i++) {
      const float db = r->whole[last] + slope * (daw_ui_decay_ms(i, n) - t0);
      r->whole[i] = db < DAW_UI_DECAY_LO_DB - 10.0f ? -INFINITY : db;
      r->highs[i] = isfinite(r->whole[i]) ? r->whole[i] + gap : -INFINITY;
    }
  }
  return r;
}

const DAW_UI_DECAY_COLORS daw_ui_decay_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x1e, 0x22, 0x2a},
    .tail = {0x70, 0xa8, 0xe0},
    .highs = {0xe8, 0xb0, 0x40},
    .fill = {0x18, 0x26, 0x38},
    .line = {0x30, 0x60, 0x90},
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

/* a vertical run at x from y0 to y1, lw px wide */
static void run(unsigned char *rgba, int pw, int ph, int x, double y0,
                double y1, int lw, const unsigned char c[3]) {
  const int a = (int)floor(fmin(y0, y1) - lw / 2.0 + 0.5),
            b = (int)floor(fmax(y0, y1) + lw / 2.0 - 0.5);
  for (int y = a; y <= b; y++) {
    put(rgba, pw, ph, x, y, c);
  }
}

void daw_ui_decay_paint(const DAW_DEVICE *d, const DAW_UI_DECAY *dc,
                        const DAW_UI_DECAY_RESPONSE *r, int focus, int off,
                        const DAW_UI_DECAY_COLORS *k, int w, int h, int lane_h,
                        int cw, int ch, unsigned char *rgba) {
  const int pw = w * cw, ph = h * ch, mid = lane_h * ch;
  for (int y = 0; y < ph; y++) {
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, ph, x, y, k->bg);
    }
  }
#define PX_X(ms) ((daw_ui_decay_x((ms), w) + 0.5) * cw)
#define PX_Y(db) ((h - 0.5 - daw_ui_decay_y((db), h)) * ch)
  for (int dec = 1; dec <= 4; dec++) { /* 10 ms .. 10 s */
    const int gx = (int)lround(PX_X(powf(10.0f, (float)dec)));
    for (int y = 0; y < ph; y++) {
      put(rgba, pw, ph, gx, y, k->grid);
    }
  }
  for (int db = -24; db > (int)DAW_UI_DECAY_LO_DB; db -= 24) {
    const int gy = (int)lround(PX_Y((float)db));
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, ph, x, gy, k->grid);
    }
  }
  /* the handles' lines, under the tail */
  const float at[2] = {d->params[dc->predelay], d->params[dc->decay] * 1000.0f};
  for (int j = 0; j < 2; j++) {
    const int x = (int)lround(PX_X(at[j]));
    for (int y = j ? mid : 0; y < (j ? ph : mid); y += 2) {
      put(rgba, pw, ph, x, y, j == focus ? k->focus : k->line);
    }
  }
  /* the tail: filled under its line, the highs' line over it */
  const int lw = cw >= 8 ? 2 : 1;
  if (r && r->n > 0) {
    double lt = -1.0, lh = -1.0;
    for (int x = 0; x < pw; x++) {
      /* (the time at the px: daw_ui_decay_x's, backwards) */
      const double t = ((x + 0.5) / cw - 0.5) / (w - 1);
      /* (the half cells at the ends: the ends' points) */
      int i = (int)((t < 0.0 ? 0.0 : t) * r->n);
      i = i >= r->n ? r->n - 1 : i;
      const float ms = daw_ui_decay_ms(i, r->n);
      const int carried = ms > r->worked;
      if (isfinite(r->whole[i]) && r->whole[i] > DAW_UI_DECAY_LO_DB) {
        const double y = PX_Y(r->whole[i]);
        for (int yy = (int)lround(y); yy < ph; yy++) {
          put(rgba, pw, ph, x, yy, k->fill);
        }
        if (!carried || x % 3 != 2) {
          run(rgba, pw, ph, x, lt < 0.0 ? y : lt, y, lw,
              off ? k->line : k->tail);
        }
        lt = y;
      } else {
        lt = -1.0;
      }
      if (isfinite(r->highs[i]) && r->highs[i] > DAW_UI_DECAY_LO_DB) {
        const double y = PX_Y(r->highs[i]);
        if (!carried || x % 3 != 2) {
          run(rgba, pw, ph, x, lh < 0.0 ? y : lh, y, 1,
              off ? k->line : k->highs);
        }
        lh = y;
      } else {
        lh = -1.0;
      }
    }
  }
  /* the handles' triangles: the predelay's at the head, the decay's at
   * the foot */
  const int th = ch / 2 > 2 ? ch / 2 : 2;
  for (int j = 0; j < 2; j++) {
    const unsigned char *c = j == focus ? k->focus : off ? k->line : k->handle;
    const int x = (int)lround(PX_X(at[j]));
    for (int t = 0; t < th; t++) {
      const int half = (th - t) * cw / (2 * th) + 1;
      const int y = j ? ph - 1 - t : t;
      for (int dx = -half; dx <= half; dx++) {
        put(rgba, pw, ph, x + dx, y, c);
      }
    }
  }
#undef PX_X
#undef PX_Y
}
