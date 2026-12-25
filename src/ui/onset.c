#include "onset.h"

#include <math.h>
#include <string.h>

#include "pen.h"

/* how long the history may stand before it's taken for none */
#define STILL_S 0.25

int daw_ui_onset(const DAW_DEVICE *device, const DAW_PICTURE *picture,
                 DAW_UI_ONSET *onset) {
  if (!device || !picture || picture->kind != DAW_PICTURE_TRANSIENT ||
      device->type != &daw_transient_type || !picture->handles ||
      picture->n_handles != 3) {
    return 0;
  }

  onset->attack = picture->handles[0];
  onset->pump = picture->handles[1];
  onset->sustain = picture->handles[2];

  return 1;
}

void daw_ui_onset_geo(int w, int h, DAW_UI_ONSET_GEO *onset_geo) {
  const int big = h >= 7;
  onset_geo->figures = big ? 0 : -1;
  const int top = onset_geo->figures + 1;
  const int avail = h - top - (big ? 1 : 0);

  onset_geo->hist_h = avail >= 3 ? (avail * 2) / 5 : 0;
  onset_geo->shape_h =
      avail - onset_geo->hist_h < 1 ? 1 : avail - onset_geo->hist_h;
  onset_geo->shape_row = top;
  onset_geo->axis = big ? onset_geo->shape_row + onset_geo->shape_h : -1;
  onset_geo->hist_row =
      onset_geo->hist_h
          ? onset_geo->shape_row + onset_geo->shape_h + (big ? 1 : 0)
          : -1;
  onset_geo->col = 0;
  /* (a column clear at its right: the next group's knobs after it) */
  onset_geo->w = w - 1 < 6 ? 6 : w - 1;
  onset_geo->pump_col = onset_geo->w / 5;
  onset_geo->sustain_col = (2 * onset_geo->w) / 5;
}

double daw_ui_onset_y(float db, int h) {
  double t = ((double)db - DAW_UI_ONSET_LO_DB) /
             ((double)DAW_UI_ONSET_HI_DB - DAW_UI_ONSET_LO_DB);
  t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
  return t * (h - 1);
}

int daw_ui_onset_response(const DAW_DEVICE *device, uint32_t rate, int count,
                          float *hit_db, float *shaped_db) {
  return daw_transient_response(device->params, rate ? rate : 48000, count,
                                DAW_UI_ONSET_SPAN_MS, hit_db, shaped_db);
}

void daw_ui_onset_update(DAW_UI_ONSET_SHOWN *onset_shown, const void *state,
                         uint32_t rate, double dt) {
  uint32_t written = onset_shown->written;
  if (state) {
    DAW_TS_TRACE_RING *trace = daw_transient_trace(state);
    daw_transient_watch(trace, rate / 2);
    float level[DAW_TS_TRACE];
    float gain[DAW_TS_TRACE];

    written = daw_transient_trace_read(trace, level, gain, DAW_TS_TRACE);
    if (written != onset_shown->written) {
      memcpy(onset_shown->level, level, sizeof level);
      memcpy(onset_shown->gain, gain, sizeof gain);
    }
  }

  const int moved = state && written != onset_shown->written;
  onset_shown->still = moved ? 0.0 : onset_shown->still + dt;
  onset_shown->written = written;
  onset_shown->live = state && onset_shown->still < STILL_S;

  if (!onset_shown->live && onset_shown->still >= STILL_S) {
    /* none coming: what's shown goes */
    memset(onset_shown->level, 0, sizeof onset_shown->level);
    memset(onset_shown->gain, 0, sizeof onset_shown->gain);
  }
}

float daw_ui_onset_gain_now(const DAW_UI_ONSET_SHOWN *onset_shown) {
  return onset_shown && onset_shown->live ? onset_shown->gain[DAW_TS_TRACE - 1]
                                          : 0.0f;
}

DAW_UI_ONSET_COLORS daw_ui_onset_colors = {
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

static void put(const PX *pixels, int x, int y, const unsigned char color[3]) {
  if (x >= 0 && x < pixels->w && y >= 0 && y < pixels->h) {
    unsigned char *pixel =
        pixels->rgba + 4 * ((size_t)y * (size_t)pixels->w + (size_t)x);
    pixel[0] = color[0];
    pixel[1] = color[1];
    pixel[2] = color[2];
    pixel[3] = 0xff;
  }
}

/* a disc anti-aliased (a px's centre half a px past its corner) */
static void disc(const PX *pixels, double cx, double cy, double r,
                 const unsigned char color[3]) {
  daw_ui_pen_disc(pixels->rgba, pixels->w, pixels->h, cx - 0.5, cy - 0.5, r,
                  0.0, color);
}

void daw_ui_onset_paint_shape(const DAW_DEVICE *device,
                              const DAW_UI_ONSET *onset, uint32_t rate,
                              int focus, int off,
                              const DAW_UI_ONSET_COLORS *onset_colors,
                              int pump_col, int sustain_col, int w, int h,
                              int cell_w, int ch, unsigned char *rgba) {
  const PX pixels = {rgba, w * cell_w, h * ch};
  const int x1 = pump_col * cell_w;
  const int x2 = sustain_col * cell_w;

  for (int y = 0; y < pixels.h; y++) {
    for (int x = 0; x < pixels.w; x++) {
      put(&pixels, x, y,
          x >= x1 && x < x2 ? onset_colors->zone : onset_colors->bg);
    }
  }
#define PX_Y(db) ((h - 0.5 - daw_ui_onset_y((db), h)) * ch)
  for (int db = 12; db >= (int)DAW_UI_ONSET_LO_DB; db -= 12) {
    const int gy = (int)lround(PX_Y((float)db));
    for (int x = 0; x < pixels.w; x++) {
      put(&pixels, x, gy, db == 0 ? onset_colors->hit : onset_colors->grid);
    }
  }

  float hit[1024];
  float shaped[1024];
  const int part = pixels.w > 1024 ? 1024 : pixels.w;
  const int label_w = cell_w >= 8 ? 2 : 1;

  if (daw_ui_onset_response(device, rate, part, hit, shaped)) {
    /* anti-aliased (a px's centre half a px under its top: its rows
     * from y); the shaped line's colour each px's */
    DAW_UI_PEN ph;
    DAW_UI_PEN ps;

    daw_ui_pen_begin(&ph, pixels.rgba, pixels.w, pixels.h, 1,
                     onset_colors->hit);
    daw_ui_pen_begin(&ps, pixels.rgba, pixels.w, pixels.h, label_w,
                     onset_colors->line);

    for (int x = 0; x < part; x++) {
      const double yh = PX_Y(hit[x]);
      const double ys = isfinite(shaped[x]) ? PX_Y(shaped[x]) : pixels.h - 1.0;

      daw_ui_pen_to(&ph, x, yh - 0.5);
      daw_ui_pen_color(&ps, off                          ? onset_colors->hit
                            : shaped[x] > hit[x] + 0.05f ? onset_colors->lift
                            : shaped[x] < hit[x] - 0.05f ? onset_colors->cut
                                                         : onset_colors->line);
      daw_ui_pen_to(&ps, x, ys - 0.5);
    }

    daw_ui_pen_lift(&ph);
    daw_ui_pen_lift(&ps);
  }
#undef PX_Y
  /* the handles: discs at their heights in their stretches' middles */
  const uint32_t param[3] = {onset->attack, onset->pump, onset->sustain};
  const int from[3] = {0, pump_col, sustain_col};
  const int to[3] = {pump_col, sustain_col, w};
  const double r = 0.35 * (cell_w < ch ? cell_w : ch) + 1.0;

  for (int j = 0; j < 3; j++) {
    const DAW_PARAM_INFO *info = &device->type->params[param[j]];
    double t = ((double)device->params[param[j]] - info->min) /
               (info->max - info->min);

    t = j == 1 ? 1.0 - t : t; /* (the pump's down as it deepens) */
    t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
    const double cx = (from[j] + to[j]) / 2.0 * cell_w;
    const double cy = (h - 0.5 - t * (h - 1)) * ch;

    disc(&pixels, cx, cy, r,
         j == focus ? onset_colors->focus
         : off      ? onset_colors->hit
                    : onset_colors->handle);
  }
}

void daw_ui_onset_paint_history(const DAW_UI_ONSET_SHOWN *onset_shown, int off,
                                const DAW_UI_ONSET_COLORS *onset_colors, int w,
                                int h, int cell_w, int ch,
                                unsigned char *rgba) {
  const PX pixels = {rgba, w * cell_w, h * ch};
  for (int y = 0; y < pixels.h; y++) {
    for (int x = 0; x < pixels.w; x++) {
      put(&pixels, x, y, onset_colors->bg);
    }
  }

  const double mid = pixels.h / 2.0;
  for (int x = 0; x < pixels.w; x++) {
    put(&pixels, x, (int)mid, onset_colors->grid);
  }

  if (!onset_shown || off) {
    return;
  }

  /* the whole history across, the newest at the right; its line
   * anti-aliased, each px's colour its gain's */
  const int label_w = ch >= 16 ? 2 : 1;
  DAW_UI_PEN pen;
  daw_ui_pen_begin(&pen, pixels.rgba, pixels.w, pixels.h, label_w,
                   onset_colors->hit);

  for (int x = 0; x < pixels.w; x++) {
    const int e = (int)((long)DAW_TS_TRACE * x / pixels.w);
    const float l = onset_shown->level[e];

    if (l > 0.0f) {
      double t =
          (20.0 * log10(l) - DAW_UI_ONSET_FLOOR_DB) / -DAW_UI_ONSET_FLOOR_DB;
      t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);

      for (int y = pixels.h - (int)lround(t * pixels.h); y < pixels.h; y++) {
        put(&pixels, x, y, onset_colors->level);
      }
    }

    double gain = onset_shown->gain[e] / DAW_UI_ONSET_GAIN_DB;
    gain = gain < -1.0 ? -1.0 : (gain > 1.0 ? 1.0 : gain);
    const double y = mid - gain * (mid - 1.0);

    daw_ui_pen_color(&pen, onset_shown->gain[e] > 0.05f    ? onset_colors->lift
                           : onset_shown->gain[e] < -0.05f ? onset_colors->cut
                                                           : onset_colors->hit);
    daw_ui_pen_to(&pen, x, y - 0.5);
  }

  daw_ui_pen_lift(&pen);
}
