#include "bands.h"

#include <math.h>
#include <string.h>

#include "engine/effects/mbdynamics.h"
#include "engine/effects/multiband.h"

/* how fast a level shown falls, and how long readings may stand before
 * they're taken for none (the instance asleep, or not played) */
#define FALL_DB_S 24.0f
#define STILL_S 0.25

int daw_ui_bands(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                 DAW_UI_BANDS *out) {
  if (!picture || picture->kind != DAW_PICTURE_BANDS || !picture->handles ||
      (picture->n_handles + 1) % 3) {
    return 0;
  }

  const int count = (int)(picture->n_handles + 1) / 3;
  if (count < 2 || count > DAW_UI_BANDS_MAX) {
    return 0;
  }

  /* the limiter's a band's second threshold, its count of bands shown */
  const int lp = device && device->type == &daw_mbdynamics_type;
  int total = count;

  if (lp) {
    total = (int)device->params[MBD_N_BANDS];
    total = total < 1 ? 1 : (total > count ? count : total);
  }

  out->n = total;
  for (int k = 0; k < total - 1; k++) {
    out->split[k] = picture->handles[k];
  }

  for (int j = 0; j < count; j++) {
    /* the high band's first */
    const int b = count - 1 - j;
    const uint32_t first = picture->handles[count - 1 + 2 * j];
    const uint32_t second = picture->handles[count - 1 + 2 * j + 1];

    out->above[b] = first;
    out->below[b] = lp ? DAW_UI_BANDS_NONE : second;
    out->lim[b] = lp ? second : DAW_UI_BANDS_NONE;
    out->lim_on[b] =
        lp ? (uint32_t)(MBD_BAND(b) + MBD_LIM_ON) : DAW_UI_BANDS_NONE;
  }

  return 1;
}

/* `device`'s picture naming its bands' groups (a band display, a curve), NULL
 * none; *count the bands shown */
static const DAW_PICTURE *picture(const DAW_DEVICE *device, int *count) {
  for (uint32_t k = 0; device && k < device->type->n_pictures; k++) {
    const DAW_PICTURE *picture = &device->type->pictures[k];
    DAW_UI_BANDS bands;

    if (!picture->n_band_groups) {
      continue;
    }

    if (picture->kind == DAW_PICTURE_BANDS &&
        daw_ui_bands(device, picture, &bands)) {
      *count = bands.n;
      return picture;
    }

    if (picture->kind == DAW_PICTURE_CURVE ||
        picture->kind == DAW_PICTURE_BARS) {
      *count = (int)picture->n_band_groups;
      return picture;
    }
  }

  return NULL;
}

int daw_ui_bands_band_of(const DAW_DEVICE *device, uint32_t i) {
  int count;
  const DAW_PICTURE *the_picture = picture(device, &count);

  if (the_picture && the_picture->kind == DAW_PICTURE_BARS) {
    /* a curve's bands each */
    for (uint32_t j = 0; j < the_picture->n_handles; j++) {
      if (the_picture->handles[j] == i) {
        return (int)(j / (the_picture->n_handles / the_picture->n_band_groups));
      }
    }

    return -1;
  }

  if (the_picture && the_picture->kind == DAW_PICTURE_CURVE) {
    /* its pairs, by band */
    for (uint32_t j = 0; j < the_picture->n_handles; j++) {
      if (the_picture->handles[j] == i) {
        return (int)j / 2;
      }
    }

    return -1;
  }

  DAW_UI_BANDS bands;
  if (!the_picture || !daw_ui_bands(device, the_picture, &bands)) {
    return -1;
  }

  for (int k = 0; k < bands.n; k++) {
    if (bands.above[k] == i || bands.below[k] == i || bands.lim[k] == i) {
      return k;
    }
  }

  return -1;
}

int daw_ui_bands_selected(const DAW_DEVICE *device) {
  int count;
  if (!picture(device, &count)) {
    return -1;
  }

  return device->band < 0 ? 0
                          : (device->band >= count ? count - 1 : device->band);
}

int daw_ui_bands_hidden(const DAW_DEVICE *device, uint32_t g) {
  int count;
  const DAW_PICTURE *the_picture = picture(device, &count);

  if (!the_picture || g < the_picture->band_group ||
      g >= the_picture->band_group + the_picture->n_band_groups) {
    return 0;
  }

  return (int)(g - the_picture->band_group) != daw_ui_bands_selected(device);
}

const char *daw_ui_bands_name(int band, int count) {
  static const char *const THREE[] = {"Low", "Mid", "High"};
  static const char *const FOUR[] = {"Low", "LMid", "HMid", "High"};
  static const char *const TWO[] = {"Low", "High"};

  if (band < 0 || band >= count) {
    return "";
  }

  return count == 1   ? "All"
         : count == 2 ? TWO[band]
         : count == 3 ? THREE[band]
                      : FOUR[band];
}

void daw_ui_bands_geo(int count, int w, int h, DAW_UI_BANDS_GEO *bands_geo) {
  count = count < 1 ? 1 : count;
  bands_geo->xover = 0;

  /* the most a band can take: its track, the level after, its values */
  if (2 + 3 * count + 1 <= h) {
    bands_geo->lines = 3;
  }

  else if (1 + 2 * count <= h) {
    bands_geo->lines = 2;
  }

  else {
    bands_geo->lines = 1;
  }

  bands_geo->labels = 2 + bands_geo->lines * count <= h;
  const int top = 1 + bands_geo->labels;

  for (int j = 0; j < count && j < DAW_UI_BANDS_MAX; j++) {
    bands_geo->band[count - 1 - j] =
        top + j * bands_geo->lines; /* the high band's on top */
  }

  bands_geo->axis =
      top + count * bands_geo->lines < h ? top + count * bands_geo->lines : -1;
  bands_geo->track_col = DAW_UI_BANDS_NAME_W;
  /* (a column clear at its right: the next group's knobs after it) */
  bands_geo->track_w = w - DAW_UI_BANDS_NAME_W - 1;
  bands_geo->track_w = bands_geo->track_w < 2 ? 2 : bands_geo->track_w;
}

static float db_of(float gain) {
  return gain > 0.0f ? 20.0f * log10f(gain) : -INFINITY;
}

void daw_ui_bands_update(DAW_UI_BANDS_SHOWN *bands_shown,
                         const DAW_DEVICE_TYPE *type, const void *state,
                         double dt) {
  /* (low first, either's) */
  struct {
    float level[DAW_UI_BANDS_MAX], gain[DAW_UI_BANDS_MAX];
    uint32_t blocks;
  } r = {0};
  int count = 0;

  if (state && type == &daw_multiband_type) {
    DAW_MB_READING reading;
    daw_multiband_read(state, &reading);
    count = MB_BANDS;
    memcpy(r.level, reading.level, sizeof reading.level);
    memcpy(r.gain, reading.gain, sizeof reading.gain);
    r.blocks = reading.blocks;
  }

  else if (state && type == &daw_mbdynamics_type) {
    DAW_MBD_READING reading;
    daw_mbdynamics_read(state, &reading);
    count = MB_LP_BANDS;
    memcpy(r.level, reading.level, sizeof reading.level);
    memcpy(r.gain, reading.gain, sizeof reading.gain);
    r.blocks = reading.blocks;
  }

  const int moved =
      count && (!bands_shown->live || r.blocks != bands_shown->blocks);
  bands_shown->still = moved ? 0.0 : bands_shown->still + dt;
  bands_shown->blocks = r.blocks;
  const int fresh = count && bands_shown->still < STILL_S;
  const float fall = (float)(FALL_DB_S * dt);

  for (int b = 0; b < DAW_UI_BANDS_MAX; b++) {
    const float now = fresh && b < count ? db_of(r.level[b]) : -INFINITY;
    const float held =
        bands_shown->live ? bands_shown->level[b] - fall : -INFINITY;

    bands_shown->level[b] = now > held ? now : held;
    if (bands_shown->level[b] < DAW_UI_BANDS_LO_DB - 20.0f) {
      bands_shown->level[b] = -INFINITY;
    }

    /* none: back to no gain at the level's pace */
    const float db = fresh && b < count ? db_of(r.gain[b]) : 0.0f;
    if (fresh || !bands_shown->live) {
      bands_shown->gain[b] = isfinite(db) ? db : DAW_UI_BANDS_LO_DB;
    }

    else if (bands_shown->gain[b] > 0.0f) {
      bands_shown->gain[b] = bands_shown->gain[b] - fall > 0.0f
                                 ? bands_shown->gain[b] - fall
                                 : 0.0f;
    }

    else {
      bands_shown->gain[b] = bands_shown->gain[b] + fall < 0.0f
                                 ? bands_shown->gain[b] + fall
                                 : 0.0f;
    }
  }

  bands_shown->live = 1;
}

int daw_ui_bands_zone(float db) {
  return db >= DAW_UI_BANDS_HOT_DB ? 2 : db >= DAW_UI_BANDS_WARM_DB ? 1 : 0;
}

DAW_UI_BANDS_COLORS daw_ui_bands_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .track = {0x3a, 0x40, 0x4c},
    .zone = {{0x48, 0xc0, 0x60}, {0xe8, 0xc0, 0x38}, {0xf0, 0x48, 0x38}},
    .lift = {0x30, 0x90, 0xe0},
    .squash = {0xd0, 0x60, 0x40},
    .limit = {0xe0, 0x38, 0x58},
    .taken = {0x5c, 0x62, 0x70},
    .focus = {0xf4, 0xf4, 0xf4},
};

/* the px along w cells of `cell_w` for dB: a cell's middle where its column's
 * handle sits (layout.c's daw_ui_handle_x) */
static double px_of(float db, int w, int cell_w) {
  double t = ((double)db - DAW_UI_BANDS_LO_DB) /
             ((double)DAW_UI_BANDS_HI_DB - DAW_UI_BANDS_LO_DB);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return (t * (w - 1) + 0.5) * cell_w;
}

static float db_at(double px, int w, int cell_w) {
  double t = w > 1 ? (px / cell_w - 0.5) / (w - 1) : 0.0;
  return (float)(DAW_UI_BANDS_LO_DB +
                 t * ((double)DAW_UI_BANDS_HI_DB - DAW_UI_BANDS_LO_DB));
}

static void put(unsigned char *rgba, int w, int h, int x, int y,
                const unsigned char color[3]) {
  if (x >= 0 && x < w && y >= 0 && y < h) {
    unsigned char *pixel = rgba + 4 * ((size_t)y * (size_t)w + (size_t)x);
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

/* a bar along the row from y0, bh px down: x px in [x0, x1) in col (or,
 * zoned, each px in its level's zone) */
static void span(unsigned char *rgba, int w, int h, int y0, int bh, double x0,
                 double x1, const unsigned char *col,
                 const DAW_UI_BANDS_COLORS *bands_colors, int cols,
                 int cell_w) {
  for (int x = (int)lround(x0); x < (int)lround(x1) && x < w; x++) {
    const unsigned char *key =
        col ? col
            : bands_colors
                  ->zone[daw_ui_bands_zone(db_at(x + 0.5, cols, cell_w))];
    for (int y = y0; y < y0 + bh; y++) {
      put(rgba, w, h, x, y, key);
    }
  }
}

void daw_ui_bands_paint(const DAW_UI_BAND_PAINT *paint,
                        const DAW_UI_BANDS_COLORS *bands_colors, int cols,
                        int rows, int cell_w, int ch, unsigned char *rgba) {
  const int w = cols * cell_w;
  const int h = rows * ch;
  const int has_below = isfinite(paint->below);
  const double xa = px_of(paint->above, cols, cell_w);
  const double xb = has_below ? px_of(paint->below, cols, cell_w) : -1.0;
  const double xlim =
      paint->lim_is == 1 ? px_of(paint->lim, cols, cell_w) : w + 1.0;
  unsigned char lift[3];
  unsigned char squash[3];
  unsigned char limit[3];

  blend(lift, bands_colors->lift, bands_colors->bg, paint->off ? 0 : 22);
  blend(squash, bands_colors->squash, bands_colors->bg, paint->off ? 0 : 22);
  blend(limit, bands_colors->limit, bands_colors->bg, paint->off ? 0 : 34);

  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      put(rgba, w, h, x, y,
          x + 0.5 < xb     ? lift
          : x + 0.5 > xlim ? limit
          : x + 0.5 > xa   ? squash
                           : bands_colors->bg);
    }
  }

  /* each row's bar the middle half of it, the unlit track a line */
  const int bh = ch / 2 > 1 ? ch / 2 : 1;
  const int inset = (ch - bh) / 2;

  for (int r = 0; r < rows; r++) {
    for (int x = 0; x < w; x++) {
      put(rgba, w, h, x, r * ch + ch / 2, bands_colors->track);
    }
  }

  const int on =
      isfinite(paint->level) && paint->level > DAW_UI_BANDS_LO_DB - 20.0f;
  const unsigned char *grey = paint->off ? bands_colors->track : NULL;

  if (on) {
    const double xl = px_of(paint->level, cols, cell_w);
    span(rgba, w, h, inset, bh, 0, xl, grey, bands_colors, cols, cell_w);

    if (rows > 1) {
      const float out = paint->level + paint->gain;
      const double xo = px_of(out, cols, cell_w);
      const int y = ch + inset;

      if (paint->gain < 0.0f) {
        span(rgba, w, h, y, bh, 0, xo, grey, bands_colors, cols, cell_w);
        span(rgba, w, h, y, bh, xo, xl, bands_colors->taken, bands_colors, cols,
             cell_w);
      }

      else {
        span(rgba, w, h, y, bh, 0, xl, grey, bands_colors, cols, cell_w);
        span(rgba, w, h, y, bh, xl, xo,
             paint->off ? bands_colors->track : bands_colors->lift,
             bands_colors, cols, cell_w);
      }
    }
  }

  /* the thresholds: a line down the picture, a triangle on the first row
   * (the above's and the limiter's from its head down, the below's from
   * its foot up); the limiter's while off grey */
  const int label_w = cell_w >= 8 ? 2 : 1;
  const int thick = ch / 3 > 2 ? ch / 3 : 2;

  for (int k = 0; k < 3; k++) {
    if ((k == 1 && !has_below) || (k == 2 && !paint->lim_is)) {
      continue;
    }

    const double x = k == 1   ? xb
                     : k == 2 ? px_of(paint->lim, cols, cell_w)
                              : xa;
    const int unlit = paint->off || (k == 2 && paint->lim_is == 2);
    const unsigned char *col = paint->focus == k + 1 ? bands_colors->focus
                               : unlit               ? bands_colors->track
                               : k == 1              ? bands_colors->lift
                               : k == 2              ? bands_colors->limit
                                                     : bands_colors->squash;
    const int x0 = (int)lround(x - label_w / 2.0);

    for (int y = 0; y < h; y++) {
      for (int dx = 0; dx < label_w; dx++) {
        put(rgba, w, h, x0 + dx, y, col);
      }
    }

    for (int thick_at = 0; thick_at < thick; thick_at++) {
      const int half = (thick - thick_at) * cell_w / (2 * thick) + 1;
      const int y = k == 1 ? ch - 1 - thick_at : thick_at;

      for (int dx = -half; dx <= half; dx++) {
        put(rgba, w, h, (int)lround(x) + dx, y, col);
      }
    }
  }
}
