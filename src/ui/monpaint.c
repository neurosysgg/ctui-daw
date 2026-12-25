/* The monitors' pictures, into an RGBA buffer. Everything from the view
 * and the device's parameters; nothing keeps state here. */

#include "monitor_internal.h"
#include "palette.h"

#include <math.h>
#include <string.h>

#include "engine/scale.h"

typedef struct {
  unsigned char *rgba;
  int w, h;
} CANVAS;

static inline void px(const CANVAS *canvas, int x, int y,
                      const unsigned char *color) {
  if (x >= 0 && x < canvas->w && y >= 0 && y < canvas->h) {
    unsigned char *pixel =
        canvas->rgba + 4 * ((size_t)y * (size_t)canvas->w + (size_t)x);
    pixel[0] = color[0];
    pixel[1] = color[1];
    pixel[2] = color[2];
    pixel[3] = 255;
  }
}

static void mix(unsigned char *out, const unsigned char *bytes,
                const unsigned char *buf, float t) {
  t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
  for (int i = 0; i < 3; i++) {
    out[i] = (unsigned char)((float)bytes[i] +
                             ((float)buf[i] - (float)bytes[i]) * t);
  }
}

static void fill(const CANVAS *canvas, const unsigned char *color) {
  if (canvas->w <= 0 || canvas->h <= 0) {
    return;
  }

  for (int x = 0; x < canvas->w; x++) {
    px(canvas, x, 0, color);
  }

  const size_t row = 4 * (size_t)canvas->w;
  for (int y = 1; y < canvas->h; y++) {
    memcpy(canvas->rgba + (size_t)y * row, canvas->rgba, row);
  }
}

static void vline(const CANVAS *canvas, int x, int y0, int y1,
                  const unsigned char *color) {
  for (int y = y0 < y1 ? y0 : y1; y <= (y0 < y1 ? y1 : y0); y++) {
    px(canvas, x, y, color);
  }
}

static void hline(const CANVAS *canvas, int y, const unsigned char *color) {
  for (int x = 0; x < canvas->w; x++) {
    px(canvas, x, y, color);
  }
}

/* quiet to loud along bg, accent, warm, hot, white */
static void heat(const DAW_MON_COLORS *colors, float t, unsigned char *out) {
  static const unsigned char WHITE[3] = {255, 255, 255};
  const unsigned char *const stops[5] = {colors->bg, colors->accent,
                                         colors->warm, colors->hot, WHITE};
  t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
  const float at = t * 4.0f;
  const int i = at >= 4.0f ? 3 : (int)at;

  mix(out, stops[i], stops[i + 1], at - (float)i);
}

/* --- the keys ------------------------------------------------------------- */

static int black_key(int pc) { return (0x54a >> pc) & 1; }

/* x of note's lower edge across canvas->w */
static int note_x(const CANVAS *canvas, int note) {
  const double hz = daw_mon_note_hz(note) / 1.0293; /* a quarter tone down */
  return (int)floor(log(hz / 20.0) / log(1000.0) * canvas->w);
}

/* a piano along y0..y1 under the frequency axis: each key lit by lit(note)
 * (0..1), what's out of key dimmed */
typedef float (*KEY_LIT)(const void *user, int note);
static void piano(const CANVAS *canvas, int y0, int y1,
                  const DAW_MON_COLORS *colors, int key_root, int key_scale,
                  KEY_LIT lit, const void *user) {
  unsigned char WHITE[3];
  unsigned char BLACK[3];

  daw_ui_pal((const unsigned char[3]){0xe4, 0xe6, 0xea}, WHITE);
  daw_ui_pal((const unsigned char[3]){0x18, 0x1a, 0x20}, BLACK);
  const int mid = y0 + (y1 - y0) * 3 / 5;

  for (int pass = 0; pass < 2; pass++) {
    /* the black keys over the white */
    for (int count = 0; count < 132; count++) {
      const int pc = count % 12;
      if (black_key(pc) != pass) {
        continue;
      }

      const int x0 = note_x(canvas, count);
      const int x1 = note_x(canvas, count + 1);

      if (x1 < 0 || x0 >= canvas->w) {
        continue;
      }

      unsigned char key[3];
      memcpy(key, pass ? BLACK : WHITE, 3);

      if (!daw_scale_in(key_root, key_scale, count)) {
        mix(key, key, colors->bg, 0.45f);
      }

      mix(key, key, pc == key_root && key_scale ? colors->warm : colors->accent,
          lit ? lit(user, count) : 0.0f);
      const int bottom = pass ? mid : y1;

      for (int x = x0; x < x1 || x == x0; x++) {
        vline(canvas, x, y0, bottom, key);
      }

      if (!pass && x1 - x0 > 2) {
        /* the line between white keys */
        vline(canvas, x0, mid, y1, colors->grid);
      }
    }
  }
}

/* --- the spectrum --------------------------------------------------------- */

typedef struct {
  const DAW_MON_VIEW *v;
  float floor_db;
} SPEC_KEYS;

static float spec_lit(const void *user, int note) {
  const SPEC_KEYS *spec_keys = user;
  const double hz = daw_mon_note_hz(note);

  if (hz < 20.0 || hz > 20000.0) {
    return 0.0f;
  }

  const int a = daw_mon_band_at(hz / 1.0293);
  const int b = daw_mon_band_at(hz * 1.0293);
  float top = -200.0f;

  for (int i = a; i <= b; i++) {
    top = spec_keys->v->level[i] > top ? spec_keys->v->level[i] : top;
  }

  const float t = (top - spec_keys->floor_db) / (0.0f - spec_keys->floor_db);
  return t * t;
}

#define MON_ROWS_MAX 4096 /* bars this tall at most (a 4K screen's) */

static void bars(const DAW_MON_VIEW *view, const CANVAS *canvas, int y0, int y1,
                 float floor_db, const DAW_MON_COLORS *colors) {
  const int h = y1 - y0;
  /* a row's colour, the same in every column: once a row */
  static unsigned char rows[MON_ROWS_MAX][3];
  const int y_lo = y0 > y1 - MON_ROWS_MAX ? y0 : y1 - MON_ROWS_MAX;

  for (int y = y_lo; y < y1; y++) {
    heat(colors, 0.2f + 0.8f * (float)(y1 - y) / (float)h, rows[y1 - 1 - y]);
  }

  for (int x = 0; x < canvas->w; x++) {
    const int b = (int)((long long)x * DAW_MON_BANDS / canvas->w);
    const float t = (view->level[b] - floor_db) / (0.0f - floor_db);
    const int top = y1 - (int)(t * (float)h);

    for (int y = top < y_lo ? y_lo : top; y < y1; y++) {
      px(canvas, x, y, rows[y1 - 1 - y]);
    }

    const float p = (view->peak[b] - floor_db) / (0.0f - floor_db);
    if (p > 0.0f) {
      px(canvas, x, y1 - (int)(p * (float)h), colors->text);
    }
  }
}

static void waterfall(const DAW_MON_VIEW *view, const CANVAS *canvas, int y0,
                      int y1, const DAW_MON_COLORS *colors) {
  /* a level's colour: once a level */
  unsigned char lut[256][3];
  for (int i = 0; i < 256; i++) {
    heat(colors, (float)i / 255.0f, lut[i]);
  }

  for (int y = y0; y < y1; y++) {
    /* the newest at the top, a line a row until the history runs out */
    const int age = y - y0;
    if (age >= DAW_MON_LINES) {
      break;
    }

    const unsigned char *line =
        view->fall[(view->line + DAW_MON_LINES - 1 - age) % DAW_MON_LINES];
    for (int x = 0; x < canvas->w; x++) {
      const int band = (int)((long long)x * DAW_MON_BANDS / canvas->w);
      px(canvas, x, y, lut[line[band]]);
    }
  }
}

static void paint_spectrum(const DAW_MON_VIEW *view, const float *params,
                           int key_root, int key_scale,
                           const DAW_MON_COLORS *colors, const CANVAS *canvas) {
  const int keys = params[SP_KEYS] > 0.5f;
  const float floor_db = params[SP_FLOOR];
  int kh = keys ? canvas->h / 7 : 0;
  kh = keys && kh < 4 ? 4 : (kh > 18 ? 18 : kh);
  const int bottom = canvas->h - kh;

  /* the notes or a decade's lines behind it, a tonic's warmer */
  for (int count = 12; count < 132; count++) {
    const int on = key_scale ? (count % 12 == key_root) : count % 12 == 0;
    if (keys && on) {
      vline(canvas, note_x(canvas, count), 0, bottom, colors->grid);
    }
  }

  const int mode = (int)params[SP_MODE];
  if (mode == SP_BARS) {
    bars(view, canvas, 0, bottom, floor_db, colors);
  }

  else if (mode == SP_WATERFALL) {
    waterfall(view, canvas, 0, bottom, colors);
  }

  else {
    bars(view, canvas, 0, bottom / 2, floor_db, colors);
    waterfall(view, canvas, bottom / 2, bottom, colors);
  }

  if (keys) {
    const SPEC_KEYS spec_keys = {view, floor_db};
    piano(canvas, bottom, canvas->h - 1, colors, key_root, key_scale, spec_lit,
          &spec_keys);
  }
}

/* --- notes ---------------------------------------------------------------- */

static float notes_lit(const void *user, int note) {
  const DAW_MON_HEARD *h = user;
  for (int i = 0; i < h->n_notes; i++) {
    if (h->note[i] == note) {
      return 1.0f;
    }
  }

  return 0.0f;
}

static void paint_notes(const DAW_MON_VIEW *view, int key_root, int key_scale,
                        const DAW_MON_COLORS *colors, const CANVAS *canvas) {
  const int kh = canvas->h / 4 < 4 ? 4 : canvas->h / 4;
  const int bottom = canvas->h - kh - 1;
  float top = 1e-6f;

  for (int i = 0; i < 12; i++) {
    top = view->chroma[i] > top ? view->chroma[i] : top;
  }

  for (int i = 0; i < 12; i++) {
    const int x0 = canvas->w * i / 12;
    const int x1 = canvas->w * (i + 1) / 12 - 1;
    const int up = (int)(view->chroma[i] / top * (float)bottom);
    const int is_root = view->heard.root >= 0 && view->heard.root % 12 == i;
    unsigned char col[3];

    mix(col, colors->accent, colors->bg,
        daw_scale_in(key_root, key_scale, i) ? 0.0f : 0.5f);
    for (int x = x0; x < x1; x++) {
      vline(canvas, x, bottom - up, bottom, is_root ? colors->warm : col);
    }

    /* a tick at the song's memory of it: what the key comes from */
    const int mem = (int)(view->memory[i] / top * (float)bottom);
    for (int x = x0; x < x1; x++) {
      px(canvas, x, bottom - (mem > bottom ? bottom : mem), colors->text);
    }
  }

  piano(canvas, bottom + 1, canvas->h - 1, colors, key_root, key_scale,
        notes_lit, &view->heard);
}

/* --- the scope ------------------------------------------------------------ */

static void trace(const float *y, const CANVAS *canvas, float gain,
                  const unsigned char *col) {
  int prev = -1;
  for (int x = 0; x < canvas->w; x++) {
    const float s = y[(long long)x * (MON_POINTS - 1) /
                      (canvas->w > 1 ? canvas->w - 1 : 1)] *
                    gain;
    int at = (int)((0.5f - 0.5f * s) * (float)(canvas->h - 1));

    at = at < 0 ? 0 : (at >= canvas->h ? canvas->h - 1 : at);
    vline(canvas, x, prev < 0 ? at : prev, at, col);
    prev = at;
  }
}

static void paint_scope(const DAW_MON_VIEW *view, const float *params,
                        const DAW_MON_COLORS *colors, const CANVAS *canvas) {
  hline(canvas, canvas->h / 2, colors->grid);
  for (int i = 1; i < 4; i++) {
    hline(canvas, canvas->h * i / 4, colors->grid);
  }

  for (int i = 1; i < 8; i++) {
    vline(canvas, canvas->w * i / 8, 0, canvas->h - 1, colors->grid);
  }

  const float gain = powf(10.0f, params[SC_GAIN] / 20.0f);
  const int both =
      (int)params[SC_MODE] == SC_FREE && (int)params[SC_CHANNEL] == SC_BOTH;

  if (both) {
    trace(view->trace[1], canvas, gain, colors->warm);
  }

  trace(view->trace[0], canvas, gain, colors->accent);
}

/* --- the vectorscope ------------------------------------------------------ */

static void paint_stereo(const DAW_MON_VIEW *view, const DAW_MON_COLORS *colors,
                         const CANVAS *canvas) {
  const int bar = 6;
  const int h = canvas->h - bar - 1 > 0 ? canvas->h - bar - 1 : 1;
  const int side = canvas->w < h ? canvas->w : h;
  const int x0 = (canvas->w - side) / 2;

  for (int i = 0; i < side; i++) {
    /* the axes: L, R, mono, out of phase */
    px(canvas, x0 + i, i, colors->grid);
    px(canvas, x0 + side - 1 - i, i, colors->grid);
    px(canvas, x0 + i, side / 2, colors->grid);
    px(canvas, x0 + side / 2, i, colors->grid);
  }

  for (int y = 0; y < side; y++) {
    for (int x = 0; x < side; x++) {
      const float t = view->phosphor[y * MON_PHOSPHOR / side * MON_PHOSPHOR +
                                     x * MON_PHOSPHOR / side];
      if (t > 0.004f) {
        unsigned char col[3];
        heat(colors, 0.25f + 0.75f * sqrtf(t), col);
        px(canvas, x0 + x, y, col);
      }
    }
  }

  /* correlation, -1 .. +1 */
  const int y0 = canvas->h - bar;
  const int mid = canvas->w / 2;
  const int at =
      mid + (int)(view->stereo.correlation * ((float)canvas->w * 0.5f - 1.0f));

  for (int y = y0; y < canvas->h; y++) {
    for (int x = 0; x < canvas->w; x++) {
      const int lit = at >= mid ? (x >= mid && x <= at) : (x >= at && x <= mid);
      px(canvas, x, y,
         lit ? (at >= mid ? colors->accent : colors->hot) : colors->grid);
    }
  }
}

/* --- the meter ------------------------------------------------------------ */

static int loud_y(const CANVAS *canvas, float lufs) {
  const float t = (lufs + 60.0f) / 60.0f;
  return (int)((1.0f - t) * (float)(canvas->h - 1));
}

/* history y (live reading now) tb tenths of a second back: the points
 * since + 0, since + 1, ... back (since: the tenths since the newest), a
 * straight line between them and from now to the newest -- so the plot
 * slides by the pixel; -inf in a gap */
static float hist_back(const DAW_MON_VIEW *view, const float *y, float now,
                       double tb, double since) {
#define PT(back)                                                               \
  y[(view->hist_at + 2 * DAW_MON_HISTORY - 1 - (back)) % DAW_MON_HISTORY]
  float a;
  float b;
  double f;

  if (tb < since) {
    a = now;
    b = PT(0);
    f = tb / since;
  }

  else {
    const int j = (int)(tb - since);
    a = PT(j);
    b = PT(j + 1);
    f = tb - since - j;
  }
#undef PT
  return isinf(a) || isinf(b) ? (f < 0.5 ? a : b) : a + (b - a) * (float)f;
}

static void paint_loudness(const DAW_MON_VIEW *view, const float *params,
                           const DAW_MON_COLORS *colors, const CANVAS *canvas) {
  for (int db = -48; db < 0; db += 12) {
    hline(canvas, loud_y(canvas, (float)db), colors->grid);
  }

  hline(canvas, loud_y(canvas, params[LM_TARGET]), colors->warm);
  int points = (int)(params[LM_HISTORY] * 10.0f);
  points =
      points > DAW_MON_HISTORY ? DAW_MON_HISTORY : (points < 3 ? 3 : points);
  const double since = view->hist_due / 0.1;

  for (int s = 0; s < 2; s++) {
    const float *y = s ? view->hist_s : view->hist_m;
    const float now = s ? view->loud.shortterm : view->loud.momentary;
    int prev = -1;

    for (int x = 0; x < canvas->w; x++) {
      const double tb = (double)(canvas->w - 1 - x) * (points - 2) /
                        (canvas->w > 1 ? canvas->w - 1 : 1);
      const float l = hist_back(view, y, now, tb, since);

      if (isinf(l) || l < -60.0f) {
        prev = -1;
        continue;
      }

      const int at = loud_y(canvas, l);
      unsigned char col[3];

      mix(col, colors->bg, colors->accent, s ? 1.0f : 0.4f);
      vline(canvas, x, prev < 0 ? at : prev, at, col);
      prev = at;
    }
  }
}

void daw_mon_view_paint(const DAW_MON_VIEW *view, const float *params,
                        int key_root, int key_scale,
                        const DAW_MON_COLORS *colors, unsigned char *rgba,
                        int w, int h) {
  const CANVAS canvas = {rgba, w, h};
  fill(&canvas, colors->bg);

  if (view->type == &daw_mon_spectrum_type) {
    paint_spectrum(view, params, key_root, key_scale, colors, &canvas);
  }

  else if (view->type == &daw_mon_notes_type) {
    paint_notes(view, key_root, key_scale, colors, &canvas);
  }

  else if (view->type == &daw_mon_scope_type) {
    paint_scope(view, params, colors, &canvas);
  }

  else if (view->type == &daw_mon_stereo_type) {
    paint_stereo(view, colors, &canvas);
  }

  else {
    paint_loudness(view, params, colors, &canvas);
  }
}
