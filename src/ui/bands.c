#include "bands.h"

#include <math.h>
#include <string.h>

#include "engine/effects/mbdynamics.h"
#include "engine/effects/multiband.h"

/* how fast a level shown falls, and how long readings may stand before
 * they're taken for none (the instance asleep, or not played) */
#define FALL_DB_S 24.0f
#define STILL_S 0.25

int daw_ui_bands(const DAW_DEVICE *d, const DAW_PICTURE *pic,
                 DAW_UI_BANDS *out) {
  if (!pic || pic->kind != DAW_PICTURE_BANDS || !pic->handles ||
      (pic->n_handles + 1) % 3) {
    return 0;
  }
  const int m = (int)(pic->n_handles + 1) / 3;
  if (m < 2 || m > DAW_UI_BANDS_MAX) {
    return 0;
  }
  /* the limiter's a band's second threshold, its count of bands shown */
  const int lp = d && d->type == &daw_mbdynamics_type;
  int n = m;
  if (lp) {
    n = (int)d->params[MBD_N_BANDS];
    n = n < 1 ? 1 : (n > m ? m : n);
  }
  out->n = n;
  for (int k = 0; k < n - 1; k++) {
    out->split[k] = pic->handles[k];
  }
  for (int j = 0; j < m; j++) { /* the high band's first */
    const int b = m - 1 - j;
    const uint32_t first = pic->handles[m - 1 + 2 * j],
                   second = pic->handles[m - 1 + 2 * j + 1];
    out->above[b] = first;
    out->below[b] = lp ? DAW_UI_BANDS_NONE : second;
    out->lim[b] = lp ? second : DAW_UI_BANDS_NONE;
    out->lim_on[b] =
        lp ? (uint32_t)(MBD_BAND(b) + MBD_LIM_ON) : DAW_UI_BANDS_NONE;
  }
  return 1;
}

/* d's picture naming its bands' groups (a band display, a curve), NULL
 * none; *n the bands shown */
static const DAW_PICTURE *picture(const DAW_DEVICE *d, int *n) {
  for (uint32_t k = 0; d && k < d->type->n_pictures; k++) {
    const DAW_PICTURE *pic = &d->type->pictures[k];
    DAW_UI_BANDS b;
    if (!pic->n_band_groups) {
      continue;
    }
    if (pic->kind == DAW_PICTURE_BANDS && daw_ui_bands(d, pic, &b)) {
      *n = b.n;
      return pic;
    }
    if (pic->kind == DAW_PICTURE_CURVE || pic->kind == DAW_PICTURE_BARS) {
      *n = (int)pic->n_band_groups;
      return pic;
    }
  }
  return NULL;
}

int daw_ui_bands_band_of(const DAW_DEVICE *d, uint32_t i) {
  int n;
  const DAW_PICTURE *pic = picture(d, &n);
  if (pic && pic->kind == DAW_PICTURE_BARS) { /* a curve's bands each */
    for (uint32_t j = 0; j < pic->n_handles; j++) {
      if (pic->handles[j] == i) {
        return (int)(j / (pic->n_handles / pic->n_band_groups));
      }
    }
    return -1;
  }
  if (pic && pic->kind == DAW_PICTURE_CURVE) { /* its pairs, by band */
    for (uint32_t j = 0; j < pic->n_handles; j++) {
      if (pic->handles[j] == i) {
        return (int)j / 2;
      }
    }
    return -1;
  }
  DAW_UI_BANDS b;
  if (!pic || !daw_ui_bands(d, pic, &b)) {
    return -1;
  }
  for (int k = 0; k < b.n; k++) {
    if (b.above[k] == i || b.below[k] == i || b.lim[k] == i) {
      return k;
    }
  }
  return -1;
}

int daw_ui_bands_selected(const DAW_DEVICE *d) {
  int n;
  if (!picture(d, &n)) {
    return -1;
  }
  return d->band < 0 ? 0 : (d->band >= n ? n - 1 : d->band);
}

int daw_ui_bands_hidden(const DAW_DEVICE *d, uint32_t g) {
  int n;
  const DAW_PICTURE *pic = picture(d, &n);
  if (!pic || g < pic->band_group ||
      g >= pic->band_group + pic->n_band_groups) {
    return 0;
  }
  return (int)(g - pic->band_group) != daw_ui_bands_selected(d);
}

const char *daw_ui_bands_name(int band, int n) {
  static const char *const THREE[] = {"Low", "Mid", "High"},
                           *const FOUR[] = {"Low", "LMid", "HMid", "High"},
                           *const TWO[] = {"Low", "High"};
  if (band < 0 || band >= n) {
    return "";
  }
  return n == 1   ? "All"
         : n == 2 ? TWO[band]
         : n == 3 ? THREE[band]
                  : FOUR[band];
}

void daw_ui_bands_geo(int n, int w, int h, DAW_UI_BANDS_GEO *g) {
  n = n < 1 ? 1 : n;
  g->xover = 0;
  /* the most a band can take: its track, the level after, its values */
  if (2 + 3 * n + 1 <= h) {
    g->lines = 3;
  } else if (1 + 2 * n <= h) {
    g->lines = 2;
  } else {
    g->lines = 1;
  }
  g->labels = 2 + g->lines * n <= h;
  const int top = 1 + g->labels;
  for (int j = 0; j < n && j < DAW_UI_BANDS_MAX; j++) {
    g->band[n - 1 - j] = top + j * g->lines; /* the high band's on top */
  }
  g->axis = top + n * g->lines < h ? top + n * g->lines : -1;
  g->track_col = DAW_UI_BANDS_NAME_W;
  /* (a column clear at its right: the next group's knobs after it) */
  g->track_w = w - DAW_UI_BANDS_NAME_W - 1;
  g->track_w = g->track_w < 2 ? 2 : g->track_w;
}

static float db_of(float gain) {
  return gain > 0.0f ? 20.0f * log10f(gain) : -INFINITY;
}

void daw_ui_bands_update(DAW_UI_BANDS_SHOWN *v, const DAW_DEVICE_TYPE *t,
                         const void *state, double dt) {
  /* (low first, either's) */
  struct {
    float level[DAW_UI_BANDS_MAX], gain[DAW_UI_BANDS_MAX];
    uint32_t blocks;
  } r = {0};
  int n = 0;
  if (state && t == &daw_multiband_type) {
    DAW_MB_READING m;
    daw_multiband_read(state, &m);
    n = MB_BANDS;
    memcpy(r.level, m.level, sizeof m.level);
    memcpy(r.gain, m.gain, sizeof m.gain);
    r.blocks = m.blocks;
  } else if (state && t == &daw_mbdynamics_type) {
    DAW_MBD_READING m;
    daw_mbdynamics_read(state, &m);
    n = MB_LP_BANDS;
    memcpy(r.level, m.level, sizeof m.level);
    memcpy(r.gain, m.gain, sizeof m.gain);
    r.blocks = m.blocks;
  }
  const int moved = n && (!v->live || r.blocks != v->blocks);
  v->still = moved ? 0.0 : v->still + dt;
  v->blocks = r.blocks;
  const int fresh = n && v->still < STILL_S;
  const float fall = (float)(FALL_DB_S * dt);
  for (int b = 0; b < DAW_UI_BANDS_MAX; b++) {
    const float now = fresh && b < n ? db_of(r.level[b]) : -INFINITY;
    const float held = v->live ? v->level[b] - fall : -INFINITY;
    v->level[b] = now > held ? now : held;
    if (v->level[b] < DAW_UI_BANDS_LO_DB - 20.0f) {
      v->level[b] = -INFINITY;
    }
    /* none: back to no gain at the level's pace */
    const float g = fresh && b < n ? db_of(r.gain[b]) : 0.0f;
    if (fresh || !v->live) {
      v->gain[b] = isfinite(g) ? g : DAW_UI_BANDS_LO_DB;
    } else if (v->gain[b] > 0.0f) {
      v->gain[b] = v->gain[b] - fall > 0.0f ? v->gain[b] - fall : 0.0f;
    } else {
      v->gain[b] = v->gain[b] + fall < 0.0f ? v->gain[b] + fall : 0.0f;
    }
  }
  v->live = 1;
}

int daw_ui_bands_zone(float db) {
  return db >= DAW_UI_BANDS_HOT_DB ? 2 : db >= DAW_UI_BANDS_WARM_DB ? 1 : 0;
}

const DAW_UI_BANDS_COLORS daw_ui_bands_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .track = {0x3a, 0x40, 0x4c},
    .zone = {{0x48, 0xc0, 0x60}, {0xe8, 0xc0, 0x38}, {0xf0, 0x48, 0x38}},
    .lift = {0x30, 0x90, 0xe0},
    .squash = {0xd0, 0x60, 0x40},
    .limit = {0xe0, 0x38, 0x58},
    .taken = {0x5c, 0x62, 0x70},
    .focus = {0xf4, 0xf4, 0xf4},
};

/* the px along w cells of cw for dB: a cell's middle where its column's
 * handle sits (layout.c's daw_ui_handle_x) */
static double px_of(float db, int w, int cw) {
  double t = ((double)db - DAW_UI_BANDS_LO_DB) /
             ((double)DAW_UI_BANDS_HI_DB - DAW_UI_BANDS_LO_DB);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return (t * (w - 1) + 0.5) * cw;
}

static float db_at(double px, int w, int cw) {
  double t = w > 1 ? (px / cw - 0.5) / (w - 1) : 0.0;
  return (float)(DAW_UI_BANDS_LO_DB +
                 t * ((double)DAW_UI_BANDS_HI_DB - DAW_UI_BANDS_LO_DB));
}

static void put(unsigned char *rgba, int w, int h, int x, int y,
                const unsigned char c[3]) {
  if (x >= 0 && x < w && y >= 0 && y < h) {
    unsigned char *p = rgba + 4 * ((size_t)y * (size_t)w + (size_t)x);
    p[0] = c[0];
    p[1] = c[1];
    p[2] = c[2];
    p[3] = 0xff;
  }
}

/* a over b, of 100 */
static void blend(unsigned char out[3], const unsigned char a[3],
                  const unsigned char b[3], int pct) {
  for (int k = 0; k < 3; k++) {
    out[k] = (unsigned char)((a[k] * pct + b[k] * (100 - pct)) / 100);
  }
}

/* a bar along the row from y0, bh px down: x px in [x0, x1) in col (or,
 * zoned, each px in its level's zone) */
static void span(unsigned char *rgba, int w, int h, int y0, int bh, double x0,
                 double x1, const unsigned char *col,
                 const DAW_UI_BANDS_COLORS *c, int cols, int cw) {
  for (int x = (int)lround(x0); x < (int)lround(x1) && x < w; x++) {
    const unsigned char *k =
        col ? col : c->zone[daw_ui_bands_zone(db_at(x + 0.5, cols, cw))];
    for (int y = y0; y < y0 + bh; y++) {
      put(rgba, w, h, x, y, k);
    }
  }
}

void daw_ui_bands_paint(const DAW_UI_BAND_PAINT *b,
                        const DAW_UI_BANDS_COLORS *c, int cols, int rows,
                        int cw, int ch, unsigned char *rgba) {
  const int w = cols * cw, h = rows * ch;
  const int has_below = isfinite(b->below);
  const double xa = px_of(b->above, cols, cw),
               xb = has_below ? px_of(b->below, cols, cw) : -1.0,
               xlim = b->lim_is == 1 ? px_of(b->lim, cols, cw) : w + 1.0;
  unsigned char lift[3], squash[3], limit[3];
  blend(lift, c->lift, c->bg, b->off ? 0 : 22);
  blend(squash, c->squash, c->bg, b->off ? 0 : 22);
  blend(limit, c->limit, c->bg, b->off ? 0 : 34);
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      put(rgba, w, h, x, y,
          x + 0.5 < xb     ? lift
          : x + 0.5 > xlim ? limit
          : x + 0.5 > xa   ? squash
                           : c->bg);
    }
  }
  /* each row's bar the middle half of it, the unlit track a line */
  const int bh = ch / 2 > 1 ? ch / 2 : 1, inset = (ch - bh) / 2;
  for (int r = 0; r < rows; r++) {
    for (int x = 0; x < w; x++) {
      put(rgba, w, h, x, r * ch + ch / 2, c->track);
    }
  }
  const int on = isfinite(b->level) && b->level > DAW_UI_BANDS_LO_DB - 20.0f;
  const unsigned char *grey = b->off ? c->track : NULL;
  if (on) {
    const double xl = px_of(b->level, cols, cw);
    span(rgba, w, h, inset, bh, 0, xl, grey, c, cols, cw);
    if (rows > 1) {
      const float out = b->level + b->gain;
      const double xo = px_of(out, cols, cw);
      const int y = ch + inset;
      if (b->gain < 0.0f) {
        span(rgba, w, h, y, bh, 0, xo, grey, c, cols, cw);
        span(rgba, w, h, y, bh, xo, xl, c->taken, c, cols, cw);
      } else {
        span(rgba, w, h, y, bh, 0, xl, grey, c, cols, cw);
        span(rgba, w, h, y, bh, xl, xo, b->off ? c->track : c->lift, c, cols,
             cw);
      }
    }
  }
  /* the thresholds: a line down the picture, a triangle on the first row
   * (the above's and the limiter's from its head down, the below's from
   * its foot up); the limiter's while off grey */
  const int lw = cw >= 8 ? 2 : 1, th = ch / 3 > 2 ? ch / 3 : 2;
  for (int k = 0; k < 3; k++) {
    if ((k == 1 && !has_below) || (k == 2 && !b->lim_is)) {
      continue;
    }
    const double x = k == 1 ? xb : k == 2 ? px_of(b->lim, cols, cw) : xa;
    const int unlit = b->off || (k == 2 && b->lim_is == 2);
    const unsigned char *col = b->focus == k + 1 ? c->focus
                               : unlit           ? c->track
                               : k == 1          ? c->lift
                               : k == 2          ? c->limit
                                                 : c->squash;
    const int x0 = (int)lround(x - lw / 2.0);
    for (int y = 0; y < h; y++) {
      for (int dx = 0; dx < lw; dx++) {
        put(rgba, w, h, x0 + dx, y, col);
      }
    }
    for (int t = 0; t < th; t++) {
      const int half = (th - t) * cw / (2 * th) + 1;
      const int y = k == 1 ? ch - 1 - t : t;
      for (int dx = -half; dx <= half; dx++) {
        put(rgba, w, h, (int)lround(x) + dx, y, col);
      }
    }
  }
}
