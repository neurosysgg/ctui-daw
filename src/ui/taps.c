#include "taps.h"

#include <math.h>
#include <string.h>

#include "engine/effects/effects.h"

int daw_ui_taps(const DAW_DEVICE *d, const DAW_PICTURE *pic, DAW_UI_TAPS *out) {
  if (!d || !pic || pic->kind != DAW_PICTURE_TAPS ||
      d->type != &daw_delay_type || !pic->handles || pic->n_handles != 3) {
    return 0;
  }
  out->left = pic->handles[0];
  out->right = pic->handles[1];
  out->feedback = pic->handles[2];
  out->synced = d->params[DLY_SYNC] >= 0.5f;
  out->linked = d->params[DLY_LINK] >= 0.5f;
  out->fb_max = d->type->params[out->feedback].max;
  return 1;
}

void daw_ui_taps_geo(int w, int h, DAW_UI_TAPS_GEO *g) {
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

double daw_ui_taps_x(float ms, int n) {
  double t = (double)ms / DAW_UI_TAPS_SPAN_MS;
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (n - 1);
}

double daw_ui_taps_height(float peak) {
  if (!(peak > 0.0f)) {
    return 0.0;
  }
  const double t =
      (20.0 * log10(peak) - DAW_UI_TAPS_LO_DB) / -DAW_UI_TAPS_LO_DB;
  return t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
}

const DAW_UI_TAPS_RESPONSE *daw_ui_taps_response(DAW_UI_TAPS_RESPONSE *r,
                                                 const DAW_DEVICE *d,
                                                 uint32_t rate, double bpm,
                                                 int n) {
  n = n > DAW_UI_TAPS_MAX ? DAW_UI_TAPS_MAX : n;
  const uint32_t np = d->type->n_params < 32 ? d->type->n_params : 32;
  if (r->valid && r->n == n && r->rate == rate && r->bpm == bpm &&
      !memcmp(r->params, d->params, np * sizeof *d->params)) {
    return r;
  }
  memcpy(r->params, d->params, np * sizeof *d->params);
  r->n = n;
  r->rate = rate;
  r->bpm = bpm;
  r->valid = daw_delay_response(d->params, rate ? rate : 48000, bpm, n,
                                DAW_UI_TAPS_SPAN_MS, r->left, r->right);
  return r->valid ? r : NULL;
}

const DAW_UI_TAPS_COLORS daw_ui_taps_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x1e, 0x22, 0x2a},
    .mid = {0x3a, 0x40, 0x4c},
    .tap = {0x48, 0xc0, 0xa0},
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

void daw_ui_taps_paint(const DAW_DEVICE *d, const DAW_UI_TAPS *tp,
                       const DAW_UI_TAPS_RESPONSE *r, int focus, int off,
                       const DAW_UI_TAPS_COLORS *k, int w, int h, int lane_h,
                       int cw, int ch, unsigned char *rgba) {
  const int pw = w * cw, ph = h * ch, mid = lane_h * ch;
  for (int y = 0; y < ph; y++) {
    for (int x = 0; x < pw; x++) {
      put(rgba, pw, ph, x, y, k->bg);
    }
  }
#define PX_X(ms) ((daw_ui_taps_x((ms), w) + 0.5) * cw)
  for (int ms = 500; ms < (int)DAW_UI_TAPS_SPAN_MS; ms += 500) {
    const int gx = (int)lround(PX_X((float)ms));
    for (int y = 0; y < ph; y++) {
      put(rgba, pw, ph, gx, y, k->grid);
    }
  }
  /* the times' lines down their halves (both while linked), under the
   * repeats */
  for (int j = 0; j < 2 && !tp->synced; j++) {
    if (j == 1 && tp->linked) {
      break;
    }
    const int x = (int)lround(PX_X(d->params[j ? tp->right : tp->left]));
    const int y0 = j ? mid : 0, y1 = j || tp->linked ? ph : mid;
    for (int y = y0; y < y1; y += 2) {
      put(rgba, pw, ph, x, y, j == focus ? k->focus : k->line);
    }
  }
  /* the repeats: a px column each of r's points, up for the left, down
   * for the right */
  /* (heights against the loudest repeat's) */
  float top = 0.0f;
  for (int i = 0; r && i < r->n; i++) {
    top = r->left[i] > top ? r->left[i] : top;
    top = r->right[i] > top ? r->right[i] : top;
  }
  if (r && r->n > 0 && top > 0.0f) {
    for (int x = 0; x < pw; x++) {
      /* the px's points' loudest (the time at the px: daw_ui_taps_x's,
       * backwards) */
      /* (a px either side too: a repeat a sample long three px wide) */
      const double t0 = ((x - 1.0) / cw - 0.5) / (w - 1),
                   t1 = ((x + 2.0) / cw - 0.5) / (w - 1);
      if (t1 <= 0.0 || t0 >= 1.0) {
        continue;
      }
      const int i0 = t0 < 0.0 ? 0 : (int)(t0 * r->n);
      int i1 = (int)(t1 * r->n);
      i1 = i1 > r->n ? r->n : (i1 <= i0 ? i0 + 1 : i1);
      float pl = 0.0f, pr = 0.0f;
      for (int i = i0; i < i1 && i < r->n; i++) {
        pl = r->left[i] > pl ? r->left[i] : pl;
        pr = r->right[i] > pr ? r->right[i] : pr;
      }
      const int up = (int)lround(daw_ui_taps_height(pl / top) * mid);
      const int down = (int)lround(daw_ui_taps_height(pr / top) * (ph - mid));
      for (int y = mid - up; y < mid; y++) {
        put(rgba, pw, ph, x, y, off ? k->mid : k->tap);
      }
      for (int y = mid; y < mid + down; y++) {
        put(rgba, pw, ph, x, y, off ? k->mid : k->tap);
      }
    }
  }
  for (int x = 0; x < pw; x++) {
    put(rgba, pw, ph, x, mid, k->mid);
  }
  /* the times' triangles at their lines' ends */
  const int th = ch / 2 > 2 ? ch / 2 : 2;
  for (int j = 0; j < 2 && !tp->synced; j++) {
    if (j == 1 && tp->linked) {
      break;
    }
    const unsigned char *c = j == focus ? k->focus : off ? k->mid : k->handle;
    const int x = (int)lround(PX_X(d->params[j ? tp->right : tp->left]));
    for (int t = 0; t < th; t++) {
      const int half = (th - t) * cw / (2 * th) + 1;
      const int y = j ? ph - 1 - t : t;
      for (int dx = -half; dx <= half; dx++) {
        put(rgba, pw, ph, x + dx, y, c);
      }
    }
  }
  /* the feedback: a triangle at the plot's end, a tick across */
  const unsigned char *c = focus == 2 ? k->focus : off ? k->mid : k->handle;
  double t = d->params[tp->feedback] / (tp->fb_max > 0.0f ? tp->fb_max : 1.0f);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  const int fy = (int)lround((h - 0.5 - t * (h - 1)) * ch);
  for (int x = pw - cw; x < pw; x++) {
    put(rgba, pw, ph, x, fy, c);
  }
  for (int tt = 0; tt < th; tt++) {
    const int half = (th - tt) * ch / (3 * th) + 1;
    for (int dy = -half; dy <= half; dy++) {
      put(rgba, pw, ph, pw - 1 - tt, fy + dy, c);
    }
  }
#undef PX_X
}
