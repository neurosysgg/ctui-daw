#include "onset.h"

#include <math.h>
#include <string.h>

#include "pen.h"

/* how long the history may stand before it's taken for none */
#define STILL_S 0.25

int daw_ui_onset(const DAW_DEVICE *d, const DAW_PICTURE *pic,
                 DAW_UI_ONSET *out) {
  if (!d || !pic || pic->kind != DAW_PICTURE_TRANSIENT ||
      d->type != &daw_transient_type || !pic->handles || pic->n_handles != 3) {
    return 0;
  }
  out->attack = pic->handles[0];
  out->pump = pic->handles[1];
  out->sustain = pic->handles[2];
  return 1;
}

void daw_ui_onset_geo(int w, int h, DAW_UI_ONSET_GEO *g) {
  const int big = h >= 7;
  g->figures = big ? 0 : -1;
  const int top = g->figures + 1;
  const int avail = h - top - (big ? 1 : 0);
  g->hist_h = avail >= 3 ? (avail * 2) / 5 : 0;
  g->shape_h = avail - g->hist_h < 1 ? 1 : avail - g->hist_h;
  g->shape_row = top;
  g->axis = big ? g->shape_row + g->shape_h : -1;
  g->hist_row = g->hist_h ? g->shape_row + g->shape_h + (big ? 1 : 0) : -1;
  g->col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  g->w = w - 1 < 6 ? 6 : w - 1;
  g->pump_col = g->w / 5;
  g->sustain_col = (2 * g->w) / 5;
}

double daw_ui_onset_y(float db, int h) {
  double t = ((double)db - DAW_UI_ONSET_LO_DB) /
             ((double)DAW_UI_ONSET_HI_DB - DAW_UI_ONSET_LO_DB);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (h - 1);
}

int daw_ui_onset_response(const DAW_DEVICE *d, uint32_t rate, int n,
                          float *hit_db, float *shaped_db) {
  return daw_transient_response(d->params, rate ? rate : 48000, n,
                                DAW_UI_ONSET_SPAN_MS, hit_db, shaped_db);
}

void daw_ui_onset_update(DAW_UI_ONSET_SHOWN *v, const void *state,
                         uint32_t rate, double dt) {
  uint32_t written = v->written;
  if (state) {
    DAW_TS_TRACE_RING *r = daw_transient_trace(state);
    daw_transient_watch(r, rate / 2);
    float level[DAW_TS_TRACE], gain[DAW_TS_TRACE];
    written = daw_transient_trace_read(r, level, gain, DAW_TS_TRACE);
    if (written != v->written) {
      memcpy(v->level, level, sizeof level);
      memcpy(v->gain, gain, sizeof gain);
    }
  }
  const int moved = state && written != v->written;
  v->still = moved ? 0.0 : v->still + dt;
  v->written = written;
  v->live = state && v->still < STILL_S;
  if (!v->live && v->still >= STILL_S) {
    /* none coming: what's shown goes */
    memset(v->level, 0, sizeof v->level);
    memset(v->gain, 0, sizeof v->gain);
  }
}

float daw_ui_onset_gain_now(const DAW_UI_ONSET_SHOWN *v) {
  return v && v->live ? v->gain[DAW_TS_TRACE - 1] : 0.0f;
}

const DAW_UI_ONSET_COLORS daw_ui_onset_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x1e, 0x22, 0x2a},
    .hit = {0x4a, 0x52, 0x60},
    .line = {0xc8, 0xd0, 0xdc},
    .lift = {0x30, 0x90, 0xe0},
    .cut = {0xd0, 0x60, 0x40},
    .level = {0x22, 0x30, 0x28},
    .zone = {0x12, 0x15, 0x1c},
    .handle = {0xe8, 0xb0, 0x40},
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

static void disc(const PX *p, double cx, double cy, double r,
                 const unsigned char c[3]) {
  for (int y = (int)floor(cy - r); y <= (int)ceil(cy + r); y++) {
    for (int x = (int)floor(cx - r); x <= (int)ceil(cx + r); x++) {
      const double ex = x + 0.5 - cx, ey = y + 0.5 - cy;
      if (ex * ex + ey * ey <= r * r) {
        put(p, x, y, c);
      }
    }
  }
}

void daw_ui_onset_paint_shape(const DAW_DEVICE *d, const DAW_UI_ONSET *on,
                              uint32_t rate, int focus, int off,
                              const DAW_UI_ONSET_COLORS *k, int pump_col,
                              int sustain_col, int w, int h, int cw, int ch,
                              unsigned char *rgba) {
  const PX p = {rgba, w * cw, h * ch};
  const int x1 = pump_col * cw, x2 = sustain_col * cw;
  for (int y = 0; y < p.h; y++) {
    for (int x = 0; x < p.w; x++) {
      put(&p, x, y, x >= x1 && x < x2 ? k->zone : k->bg);
    }
  }
#define PX_Y(db) ((h - 0.5 - daw_ui_onset_y((db), h)) * ch)
  for (int db = 12; db >= (int)DAW_UI_ONSET_LO_DB; db -= 12) {
    const int gy = (int)lround(PX_Y((float)db));
    for (int x = 0; x < p.w; x++) {
      put(&p, x, gy, db == 0 ? k->hit : k->grid);
    }
  }
  float hit[1024], shaped[1024];
  const int n = p.w > 1024 ? 1024 : p.w;
  const int lw = cw >= 8 ? 2 : 1;
  if (daw_ui_onset_response(d, rate, n, hit, shaped)) {
    /* anti-aliased (a px's centre half a px under its top: its rows
     * from y); the shaped line's colour each px's */
    DAW_UI_PEN ph, ps;
    daw_ui_pen_begin(&ph, p.rgba, p.w, p.h, 1, k->hit);
    daw_ui_pen_begin(&ps, p.rgba, p.w, p.h, lw, k->line);
    for (int x = 0; x < n; x++) {
      const double yh = PX_Y(hit[x]),
                   ys = isfinite(shaped[x]) ? PX_Y(shaped[x]) : p.h - 1.0;
      daw_ui_pen_to(&ph, x, yh - 0.5);
      daw_ui_pen_color(&ps, off                          ? k->hit
                            : shaped[x] > hit[x] + 0.05f ? k->lift
                            : shaped[x] < hit[x] - 0.05f ? k->cut
                                                         : k->line);
      daw_ui_pen_to(&ps, x, ys - 0.5);
    }
    daw_ui_pen_lift(&ph);
    daw_ui_pen_lift(&ps);
  }
#undef PX_Y
  /* the handles: discs at their heights in their stretches' middles */
  const uint32_t param[3] = {on->attack, on->pump, on->sustain};
  const int from[3] = {0, pump_col, sustain_col},
            to[3] = {pump_col, sustain_col, w};
  const double r = 0.35 * (cw < ch ? cw : ch) + 1.0;
  for (int j = 0; j < 3; j++) {
    const DAW_PARAM_INFO *pi = &d->type->params[param[j]];
    double t = ((double)d->params[param[j]] - pi->min) / (pi->max - pi->min);
    t = j == 1 ? 1.0 - t : t; /* (the pump's down as it deepens) */
    t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
    const double cx = (from[j] + to[j]) / 2.0 * cw;
    const double cy = (h - 0.5 - t * (h - 1)) * ch;
    disc(&p, cx, cy, r, j == focus ? k->focus : off ? k->hit : k->handle);
  }
}

void daw_ui_onset_paint_history(const DAW_UI_ONSET_SHOWN *v, int off,
                                const DAW_UI_ONSET_COLORS *k, int w, int h,
                                int cw, int ch, unsigned char *rgba) {
  const PX p = {rgba, w * cw, h * ch};
  for (int y = 0; y < p.h; y++) {
    for (int x = 0; x < p.w; x++) {
      put(&p, x, y, k->bg);
    }
  }
  const double mid = p.h / 2.0;
  for (int x = 0; x < p.w; x++) {
    put(&p, x, (int)mid, k->grid);
  }
  if (!v || off) {
    return;
  }
  /* the whole history across, the newest at the right; its line
   * anti-aliased, each px's colour its gain's */
  const int lw = ch >= 16 ? 2 : 1;
  DAW_UI_PEN pen;
  daw_ui_pen_begin(&pen, p.rgba, p.w, p.h, lw, k->hit);
  for (int x = 0; x < p.w; x++) {
    const int e = (int)((long)DAW_TS_TRACE * x / p.w);
    const float l = v->level[e];
    if (l > 0.0f) {
      double t =
          (20.0 * log10(l) - DAW_UI_ONSET_FLOOR_DB) / -DAW_UI_ONSET_FLOOR_DB;
      t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
      for (int y = p.h - (int)lround(t * p.h); y < p.h; y++) {
        put(&p, x, y, k->level);
      }
    }
    double g = v->gain[e] / DAW_UI_ONSET_GAIN_DB;
    g = g < -1.0 ? -1.0 : (g > 1.0 ? 1.0 : g);
    const double y = mid - g * (mid - 1.0);
    daw_ui_pen_color(&pen, v->gain[e] > 0.05f    ? k->lift
                           : v->gain[e] < -0.05f ? k->cut
                                                 : k->hit);
    daw_ui_pen_to(&pen, x, y - 0.5);
  }
  daw_ui_pen_lift(&pen);
}
