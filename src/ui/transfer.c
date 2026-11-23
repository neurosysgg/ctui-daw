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

/* what handle param of t's is */
static DAW_UI_TRANSFER_KIND kind_of(const DAW_DEVICE_TYPE *t, uint32_t param) {
  if ((t == &daw_gate_type && param == GATE_THRESHOLD) ||
      (t == &daw_updown_type && param == UD_LOW)) {
    return DAW_UI_TRANSFER_BELOW;
  }
  if ((t == &daw_limiter_type && param == LIM_CEILING) ||
      (t == &daw_maximizer_type && param == MX_CEILING)) {
    return DAW_UI_TRANSFER_CEILING;
  }
  return DAW_UI_TRANSFER_ABOVE;
}

int daw_ui_transfer(const DAW_DEVICE *d, const DAW_PICTURE *pic,
                    DAW_UI_TRANSFER *out) {
  if (!d || !pic || pic->kind != DAW_PICTURE_TRANSFER ||
      !daw_dynamics_has(d->type) || !pic->handles || !pic->n_handles ||
      pic->n_handles > DAW_UI_TRANSFER_MAX) {
    return 0;
  }
  const DAW_DEVICE_TYPE *t = d->type;
  out->n = (int)pic->n_handles;
  out->ret = t == &daw_gate_type ? (uint32_t)GATE_RETURN : DAW_UI_TRANSFER_NONE;
  /* the thresholds' foot; the limiters' a gain's worth under their
   * ceilings' */
  out->lo_db = t == &daw_gate_type || t == &daw_updown_type         ? -80.0f
               : t == &daw_limiter_type || t == &daw_maximizer_type ? -48.0f
                                                                    : -60.0f;
  for (int k = 0; k < out->n; k++) {
    out->param[k] = pic->handles[k];
    out->kind[k] = kind_of(t, pic->handles[k]);
  }
  return 1;
}

void daw_ui_transfer_geo(int w, int h, DAW_UI_TRANSFER_GEO *g) {
  g->axis = h >= 5 ? h - 1 : -1;
  g->figures = h >= 7 ? 0 : -1;
  g->plot_row = g->figures + 1;
  g->plot_h = (g->axis >= 0 ? g->axis : h) - g->plot_row;
  g->plot_h = g->plot_h < 1 ? 1 : g->plot_h;
  g->plot_col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  if (w >= 12) {
    g->meter_col = w - DAW_UI_TRANSFER_METER_W;
    g->plot_w = w - 1 - DAW_UI_TRANSFER_METER_W;
  } else {
    g->meter_col = -1;
    g->plot_w = w - 1;
  }
  g->plot_w = g->plot_w < 2 ? 2 : g->plot_w;
}

float daw_ui_transfer_db(const DAW_DEVICE *d, float in_db) {
  return daw_dynamics_curve(d->type, d->params, in_db);
}

double daw_ui_transfer_at(const DAW_UI_TRANSFER *tr, float db, int n) {
  double t =
      ((double)db - tr->lo_db) / ((double)DAW_UI_TRANSFER_HI_DB - tr->lo_db);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (n - 1);
}

/* the level at a place across n cells (a cell's middle its whole number) */
static float db_at(const DAW_UI_TRANSFER *tr, double x, int n) {
  const double t = n > 1 ? x / (n - 1) : 0.0;
  return (float)(tr->lo_db + t * ((double)DAW_UI_TRANSFER_HI_DB - tr->lo_db));
}

/* a braille cell's dot (dx 0..1 across, dy 0..3 down) */
static uint32_t dot(int dx, int dy) {
  static const uint32_t BITS[2][4] = {{0x01, 0x02, 0x04, 0x40},
                                      {0x08, 0x10, 0x20, 0x80}};
  return BITS[dx][dy];
}

void daw_ui_transfer_braille(const DAW_DEVICE *d, const DAW_UI_TRANSFER *tr,
                             int unity, int w, int h, uint32_t *cells) {
  memset(cells, 0, (size_t)w * (size_t)h * sizeof *cells);
  int last = -1;
  for (int j = 0; j < 2 * w; j++) {
    const float in = db_at(tr, (j + 0.5) / 2.0 - 0.5, w);
    const float out = unity ? in : daw_ui_transfer_db(d, in);
    const double up = isfinite(out) ? daw_ui_transfer_at(tr, out, h) : 0.0;
    /* a cell's middle is its whole number: from the top, in dots */
    int k = (int)floor((h - 0.5 - up) * 4.0);
    k = k < 0 ? 0 : (k > 4 * h - 1 ? 4 * h - 1 : k);
    /* down or up to the last column's: the line unbroken */
    int a = last < 0 ? k : (last < k ? last + 1 : k),
        b = last < 0 ? k : (last > k ? last - 1 : k);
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

int daw_ui_transfer_way(const DAW_DEVICE *d, const DAW_UI_TRANSFER *tr, int k) {
  if (k < 0 || k >= tr->n) {
    return 0;
  }
  if (tr->kind[k] == DAW_UI_TRANSFER_CEILING) {
    return -1;
  }
  /* the gain 6 dB past it against the gain at it */
  const float at = d->params[tr->param[k]];
  const float past =
      tr->kind[k] == DAW_UI_TRANSFER_ABOVE ? at + 6.0f : at - 6.0f;
  const float moved =
      (daw_ui_transfer_db(d, past) - past) - (daw_ui_transfer_db(d, at) - at);
  return moved < -0.05f ? -1 : moved > 0.05f ? 1 : 0;
}

int daw_ui_transfer_meter(float gain_db, int h) {
  float g = fabsf(gain_db);
  g = g > DAW_UI_TRANSFER_METER_DB ? DAW_UI_TRANSFER_METER_DB : g;
  return isfinite(gain_db) ? (int)lround(g / DAW_UI_TRANSFER_METER_DB * h * 8)
                           : h * 8;
}

static float db_of(float gain) {
  return gain > 0.0f ? 20.0f * log10f(gain) : -INFINITY;
}

void daw_ui_transfer_update(DAW_UI_TRANSFER_SHOWN *v, const DAW_DEVICE_TYPE *t,
                            const void *state, double dt) {
  DAW_DYN_READING r = {0.0f, 1.0f, 0};
  const int n = state && daw_dynamics_read(t, state, &r);
  const int moved = n && (!v->live || r.blocks != v->blocks);
  v->still = moved ? 0.0 : v->still + dt;
  v->blocks = r.blocks;
  const int fresh = n && v->still < STILL_S;
  v->fresh = fresh;
  const float fall = (float)(FALL_DB_S * dt);
  const float now = fresh ? db_of(r.level) : -INFINITY;
  const float held = v->live ? v->level - fall : -INFINITY;
  v->level = now > held ? now : held;
  if (v->level < -120.0f) {
    v->level = -INFINITY;
  }
  /* none: back to no gain at the level's pace */
  const float g = fresh ? db_of(r.gain) : 0.0f;
  if (fresh || !v->live) {
    v->gain = g; /* (-INFINITY: shut, a gate at no floor) */
  } else if (!isfinite(v->gain)) {
    v->gain = -DAW_UI_TRANSFER_METER_DB; /* (falling from the whole meter) */
  } else if (v->gain > 0.0f) {
    v->gain = v->gain - fall > 0.0f ? v->gain - fall : 0.0f;
  } else {
    v->gain = v->gain + fall < 0.0f ? v->gain + fall : 0.0f;
  }
  v->live = 1;
}

const DAW_UI_TRANSFER_COLORS daw_ui_transfer_colors = {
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

static void put(const PX *p, int x, int y, const unsigned char c[3]) {
  if (x >= 0 && x < p->w && y >= 0 && y < p->h) {
    unsigned char *o = p->rgba + 4 * ((size_t)y * (size_t)p->w + (size_t)x);
    o[0] = c[0];
    o[1] = c[1];
    o[2] = c[2];
    o[3] = 0xff;
  }
}

/* a over b, of 100 */
static void blend(unsigned char out[3], const unsigned char a[3],
                  const unsigned char b[3], int pct) {
  for (int k = 0; k < 3; k++) {
    out[k] = (unsigned char)((a[k] * pct + b[k] * (100 - pct)) / 100);
  }
}

/* a line from (x0, y0) to (x1, y1), lw px thick */
static void line(const PX *p, double x0, double y0, double x1, double y1,
                 int lw, const unsigned char c[3]) {
  const double dx = x1 - x0, dy = y1 - y0;
  const int n = (int)ceil(fmax(fabs(dx), fabs(dy))) + 1;
  for (int i = 0; i <= n; i++) {
    const double x = x0 + dx * i / n, y = y0 + dy * i / n;
    for (int a = 0; a < lw; a++) {
      for (int b = 0; b < lw; b++) {
        put(p, (int)floor(x - lw / 2.0 + a + 0.5),
            (int)floor(y - lw / 2.0 + b + 0.5), c);
      }
    }
  }
}

void daw_ui_transfer_paint(const DAW_DEVICE *d, const DAW_UI_TRANSFER *tr,
                           const DAW_UI_TRANSFER_SHOWN *v, int focus, int off,
                           const DAW_UI_TRANSFER_COLORS *k, int plot_w,
                           int meter, int w, int h, int cw, int ch,
                           unsigned char *rgba) {
  const PX p = {rgba, w * cw, h * ch};
  const int pw = plot_w * cw;
  /* a level's px across, and up (from the top) */
#define PX_X(db) ((daw_ui_transfer_at(tr, (db), plot_w) + 0.5) * cw)
#define PX_Y(db) ((h - 0.5 - daw_ui_transfer_at(tr, (db), h)) * ch)
  /* the zones: a column past a threshold tinted the way it moves a level,
   * the rows over a ceiling the limit's */
  unsigned char tint[DAW_UI_TRANSFER_MAX][3];
  double at[DAW_UI_TRANSFER_MAX];
  int way[DAW_UI_TRANSFER_MAX];
  for (int j = 0; j < tr->n; j++) {
    way[j] = off ? 0 : daw_ui_transfer_way(d, tr, j);
    const float x = d->params[tr->param[j]];
    at[j] = tr->kind[j] == DAW_UI_TRANSFER_CEILING ? PX_Y(x) : PX_X(x);
    blend(tint[j],
          tr->kind[j] == DAW_UI_TRANSFER_CEILING ? k->limit
          : way[j] > 0                           ? k->lift
                                                 : k->squash,
          k->bg, 20);
  }
  for (int y = 0; y < p.h; y++) {
    for (int x = 0; x < p.w; x++) {
      const unsigned char *c = k->bg;
      for (int j = 0; x < pw && j < tr->n; j++) {
        const double at_x = x + 0.5, at_y = y + 0.5;
        const int past = tr->kind[j] == DAW_UI_TRANSFER_CEILING ? at_y < at[j]
                         : tr->kind[j] == DAW_UI_TRANSFER_ABOVE ? at_x > at[j]
                                                                : at_x < at[j];
        c = way[j] && past ? tint[j] : c;
      }
      put(&p, x, y, c);
    }
  }
  /* the grid: every 12 dB down from 0, both ways */
  for (int step = 0; DAW_UI_TRANSFER_HI_DB - 12.0f * step >= tr->lo_db;
       step++) {
    const float db = DAW_UI_TRANSFER_HI_DB - 12.0f * (float)step;
    const int gx = (int)lround(PX_X(db)), gy = (int)lround(PX_Y(db));
    for (int y = 0; y < p.h; y++) {
      put(&p, gx, y, k->grid);
    }
    for (int x = 0; x < pw; x++) {
      put(&p, x, gy, k->grid);
    }
  }
  const int lw = cw >= 8 ? 2 : 1;
  daw_ui_pen_line(rgba, p.w, p.h, PX_X(tr->lo_db), PX_Y(tr->lo_db),
                  PX_X(DAW_UI_TRANSFER_HI_DB), PX_Y(DAW_UI_TRANSFER_HI_DB), 1.0,
                  k->unity);
  /* the gate's return: where it closes, dashed */
  if (tr->ret != DAW_UI_TRANSFER_NONE) {
    const double x = PX_X(d->params[tr->param[0]] - d->params[tr->ret]);
    for (int y = 0; y < p.h; y++) {
      if ((y / 3) % 2 == 0) {
        put(&p, (int)lround(x), y, k->unity);
      }
    }
  }
  /* the curve: a point a px across, anti-aliased */
  DAW_UI_PEN pen;
  daw_ui_pen_begin(&pen, rgba, p.w, p.h, lw, off ? k->unity : k->line);
  for (int x = 0; x < pw; x++) {
    const float in = db_at(tr, (x + 0.5) / cw - 0.5, plot_w);
    const float out = daw_ui_transfer_db(d, in);
    daw_ui_pen_to(&pen, x, isfinite(out) ? PX_Y(out) : p.h - 0.5 * ch);
  }
  daw_ui_pen_lift(&pen);
  /* the handles: a threshold a line down with a triangle at its end (the
   * plot's head over it, its foot under), a ceiling one across */
  const int th = ch / 2 > 2 ? ch / 2 : 2;
  for (int j = 0; j < tr->n; j++) {
    const unsigned char *c = j == focus                               ? k->focus
                             : off                                    ? k->unity
                             : tr->kind[j] == DAW_UI_TRANSFER_CEILING ? k->limit
                             : way[j] > 0                             ? k->lift
                             : way[j] < 0 ? k->squash
                                          : k->unity;
    const double x = at[j];
    if (tr->kind[j] == DAW_UI_TRANSFER_CEILING) {
      line(&p, 0, x, pw - 1, x, 1, c);
      for (int t = 0; t < th; t++) {
        const int half = (th - t) * ch / (3 * th) + 1;
        for (int dy = -half; dy <= half; dy++) {
          put(&p, pw - 1 - t, (int)lround(x) + dy, c);
        }
      }
      continue;
    }
    line(&p, x, 0, x, p.h - 1, 1, c);
    const int below = tr->kind[j] == DAW_UI_TRANSFER_BELOW;
    for (int t = 0; t < th; t++) {
      const int half = (th - t) * cw / (2 * th) + 1;
      const int y = below ? p.h - 1 - t : t;
      for (int dx = -half; dx <= half; dx++) {
        put(&p, (int)lround(x) + dx, y, c);
      }
    }
  }
  /* the level: a disc where it meets the curve, in its meter zone */
  if (!off && v && isfinite(v->level) && v->level >= tr->lo_db) {
    const double cx = PX_X(v->level);
    const float out = daw_ui_transfer_db(d, v->level);
    const double cy = isfinite(out) ? PX_Y(out) : p.h - 0.5 * ch;
    const double r = 0.4 * (cw < ch ? cw : ch) + 1.0;
    const unsigned char *zc =
        daw_ui_bands_colors.zone[daw_ui_bands_zone(v->level)];
    for (int y = (int)floor(cy - r); y <= (int)ceil(cy + r); y++) {
      for (int x = (int)floor(cx - r); x <= (int)ceil(cx + r); x++) {
        const double ex = x + 0.5 - cx, ey = y + 0.5 - cy;
        if (ex * ex + ey * ey <= r * r) {
          put(&p, x, y, zc);
        }
      }
    }
  }
  /* the meter: its bar down from its head by the gain, every 6 dB a gap */
  if (meter >= 0 && meter < w) {
    const int x0 = meter * cw + 1, x1 = p.w - 1;
    const int lit =
        v ? (int)lround(daw_ui_transfer_meter(v->gain, h) / 8.0 * ch) : 0;
    const unsigned char *bar = off                   ? k->unity
                               : v && v->gain > 0.0f ? k->lift
                                                     : k->squash;
    for (int y = 0; y < p.h; y++) {
      const double db = (double)y / p.h * DAW_UI_TRANSFER_METER_DB;
      const int tick =
          y > 0 && (int)(db / 6.0) !=
                       (int)((y - 1.0) / p.h * DAW_UI_TRANSFER_METER_DB / 6.0);
      for (int x = x0; x < x1; x++) {
        put(&p, x, y, tick ? k->bg : y < lit ? bar : k->track);
      }
    }
  }
#undef PX_X
#undef PX_Y
}
