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

static inline void px(const CANVAS *g, int x, int y, const unsigned char *c) {
  if (x >= 0 && x < g->w && y >= 0 && y < g->h) {
    unsigned char *p = g->rgba + 4 * ((size_t)y * (size_t)g->w + (size_t)x);
    p[0] = c[0];
    p[1] = c[1];
    p[2] = c[2];
    p[3] = 255;
  }
}

static void mix(unsigned char *out, const unsigned char *a,
                const unsigned char *b, float t) {
  t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
  for (int i = 0; i < 3; i++) {
    out[i] = (unsigned char)((float)a[i] + ((float)b[i] - (float)a[i]) * t);
  }
}

static void fill(const CANVAS *g, const unsigned char *c) {
  if (g->w <= 0 || g->h <= 0) {
    return;
  }
  for (int x = 0; x < g->w; x++) {
    px(g, x, 0, c);
  }
  const size_t row = 4 * (size_t)g->w;
  for (int y = 1; y < g->h; y++) {
    memcpy(g->rgba + (size_t)y * row, g->rgba, row);
  }
}

static void vline(const CANVAS *g, int x, int y0, int y1,
                  const unsigned char *c) {
  for (int y = y0 < y1 ? y0 : y1; y <= (y0 < y1 ? y1 : y0); y++) {
    px(g, x, y, c);
  }
}

static void hline(const CANVAS *g, int y, const unsigned char *c) {
  for (int x = 0; x < g->w; x++) {
    px(g, x, y, c);
  }
}

/* quiet to loud along bg, accent, warm, hot, white */
static void heat(const DAW_MON_COLORS *c, float t, unsigned char *out) {
  static const unsigned char WHITE[3] = {255, 255, 255};
  const unsigned char *const stops[5] = {c->bg, c->accent, c->warm, c->hot,
                                         WHITE};
  t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
  const float at = t * 4.0f;
  const int i = at >= 4.0f ? 3 : (int)at;
  mix(out, stops[i], stops[i + 1], at - (float)i);
}

/* --- the keys ------------------------------------------------------------- */

static int black_key(int pc) { return (0x54a >> pc) & 1; }

/* x of note's lower edge across g->w */
static int note_x(const CANVAS *g, int note) {
  const double hz = daw_mon_note_hz(note) / 1.0293; /* a quarter tone down */
  return (int)floor(log(hz / 20.0) / log(1000.0) * g->w);
}

/* a piano along y0..y1 under the frequency axis: each key lit by lit(note)
 * (0..1), what's out of key dimmed */
typedef float (*KEY_LIT)(const void *user, int note);
static void piano(const CANVAS *g, int y0, int y1, const DAW_MON_COLORS *c,
                  int key_root, int key_scale, KEY_LIT lit, const void *user) {
  unsigned char WHITE[3], BLACK[3];
  daw_ui_pal((const unsigned char[3]){0xe4, 0xe6, 0xea}, WHITE);
  daw_ui_pal((const unsigned char[3]){0x18, 0x1a, 0x20}, BLACK);
  const int mid = y0 + (y1 - y0) * 3 / 5;
  for (int pass = 0; pass < 2; pass++) { /* the black keys over the white */
    for (int n = 0; n < 132; n++) {
      const int pc = n % 12;
      if (black_key(pc) != pass) {
        continue;
      }
      const int x0 = note_x(g, n), x1 = note_x(g, n + 1);
      if (x1 < 0 || x0 >= g->w) {
        continue;
      }
      unsigned char key[3];
      memcpy(key, pass ? BLACK : WHITE, 3);
      if (!daw_scale_in(key_root, key_scale, n)) {
        mix(key, key, c->bg, 0.45f);
      }
      mix(key, key, pc == key_root && key_scale ? c->warm : c->accent,
          lit ? lit(user, n) : 0.0f);
      const int bottom = pass ? mid : y1;
      for (int x = x0; x < x1 || x == x0; x++) {
        vline(g, x, y0, bottom, key);
      }
      if (!pass && x1 - x0 > 2) { /* the line between white keys */
        vline(g, x0, mid, y1, c->grid);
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
  const SPEC_KEYS *k = user;
  const double hz = daw_mon_note_hz(note);
  if (hz < 20.0 || hz > 20000.0) {
    return 0.0f;
  }
  const int a = daw_mon_band_at(hz / 1.0293), b = daw_mon_band_at(hz * 1.0293);
  float m = -200.0f;
  for (int i = a; i <= b; i++) {
    m = k->v->level[i] > m ? k->v->level[i] : m;
  }
  const float t = (m - k->floor_db) / (0.0f - k->floor_db);
  return t * t;
}

#define MON_ROWS_MAX 4096 /* bars this tall at most (a 4K screen's) */

static void bars(const DAW_MON_VIEW *v, const CANVAS *g, int y0, int y1,
                 float floor_db, const DAW_MON_COLORS *c) {
  const int h = y1 - y0;
  /* a row's colour, the same in every column: once a row */
  static unsigned char rows[MON_ROWS_MAX][3];
  const int y_lo = y0 > y1 - MON_ROWS_MAX ? y0 : y1 - MON_ROWS_MAX;
  for (int y = y_lo; y < y1; y++) {
    heat(c, 0.2f + 0.8f * (float)(y1 - y) / (float)h, rows[y1 - 1 - y]);
  }
  for (int x = 0; x < g->w; x++) {
    const int b = (int)((long long)x * DAW_MON_BANDS / g->w);
    const float t = (v->level[b] - floor_db) / (0.0f - floor_db);
    const int top = y1 - (int)(t * (float)h);
    for (int y = top < y_lo ? y_lo : top; y < y1; y++) {
      px(g, x, y, rows[y1 - 1 - y]);
    }
    const float p = (v->peak[b] - floor_db) / (0.0f - floor_db);
    if (p > 0.0f) {
      px(g, x, y1 - (int)(p * (float)h), c->text);
    }
  }
}

static void waterfall(const DAW_MON_VIEW *v, const CANVAS *g, int y0, int y1,
                      const DAW_MON_COLORS *c) {
  /* a level's colour: once a level */
  unsigned char lut[256][3];
  for (int i = 0; i < 256; i++) {
    heat(c, (float)i / 255.0f, lut[i]);
  }
  for (int y = y0; y < y1; y++) {
    /* the newest at the top, a line a row until the history runs out */
    const int age = y - y0;
    if (age >= DAW_MON_LINES) {
      break;
    }
    const unsigned char *line =
        v->fall[(v->line + DAW_MON_LINES - 1 - age) % DAW_MON_LINES];
    for (int x = 0; x < g->w; x++) {
      const int band = (int)((long long)x * DAW_MON_BANDS / g->w);
      px(g, x, y, lut[line[band]]);
    }
  }
}

static void paint_spectrum(const DAW_MON_VIEW *v, const float *params,
                           int key_root, int key_scale, const DAW_MON_COLORS *c,
                           const CANVAS *g) {
  const int keys = params[SP_KEYS] > 0.5f;
  const float floor_db = params[SP_FLOOR];
  int kh = keys ? g->h / 7 : 0;
  kh = keys && kh < 4 ? 4 : (kh > 18 ? 18 : kh);
  const int bottom = g->h - kh;
  /* the notes or a decade's lines behind it, a tonic's warmer */
  for (int n = 12; n < 132; n++) {
    const int on = key_scale ? (n % 12 == key_root) : n % 12 == 0;
    if (keys && on) {
      vline(g, note_x(g, n), 0, bottom, c->grid);
    }
  }
  const int mode = (int)params[SP_MODE];
  if (mode == SP_BARS) {
    bars(v, g, 0, bottom, floor_db, c);
  } else if (mode == SP_WATERFALL) {
    waterfall(v, g, 0, bottom, c);
  } else {
    bars(v, g, 0, bottom / 2, floor_db, c);
    waterfall(v, g, bottom / 2, bottom, c);
  }
  if (keys) {
    const SPEC_KEYS k = {v, floor_db};
    piano(g, bottom, g->h - 1, c, key_root, key_scale, spec_lit, &k);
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

static void paint_notes(const DAW_MON_VIEW *v, int key_root, int key_scale,
                        const DAW_MON_COLORS *c, const CANVAS *g) {
  const int kh = g->h / 4 < 4 ? 4 : g->h / 4;
  const int bottom = g->h - kh - 1;
  float top = 1e-6f;
  for (int i = 0; i < 12; i++) {
    top = v->chroma[i] > top ? v->chroma[i] : top;
  }
  for (int i = 0; i < 12; i++) {
    const int x0 = g->w * i / 12, x1 = g->w * (i + 1) / 12 - 1;
    const int up = (int)(v->chroma[i] / top * (float)bottom);
    const int is_root = v->heard.root >= 0 && v->heard.root % 12 == i;
    unsigned char col[3];
    mix(col, c->accent, c->bg,
        daw_scale_in(key_root, key_scale, i) ? 0.0f : 0.5f);
    for (int x = x0; x < x1; x++) {
      vline(g, x, bottom - up, bottom, is_root ? c->warm : col);
    }
    /* a tick at the song's memory of it: what the key comes from */
    const int mem = (int)(v->memory[i] / top * (float)bottom);
    for (int x = x0; x < x1; x++) {
      px(g, x, bottom - (mem > bottom ? bottom : mem), c->text);
    }
  }
  piano(g, bottom + 1, g->h - 1, c, key_root, key_scale, notes_lit, &v->heard);
}

/* --- the scope ------------------------------------------------------------ */

static void trace(const float *y, const CANVAS *g, float gain,
                  const unsigned char *col) {
  int prev = -1;
  for (int x = 0; x < g->w; x++) {
    const float s =
        y[(long long)x * (MON_POINTS - 1) / (g->w > 1 ? g->w - 1 : 1)] * gain;
    int at = (int)((0.5f - 0.5f * s) * (float)(g->h - 1));
    at = at < 0 ? 0 : (at >= g->h ? g->h - 1 : at);
    vline(g, x, prev < 0 ? at : prev, at, col);
    prev = at;
  }
}

static void paint_scope(const DAW_MON_VIEW *v, const float *params,
                        const DAW_MON_COLORS *c, const CANVAS *g) {
  hline(g, g->h / 2, c->grid);
  for (int i = 1; i < 4; i++) {
    hline(g, g->h * i / 4, c->grid);
  }
  for (int i = 1; i < 8; i++) {
    vline(g, g->w * i / 8, 0, g->h - 1, c->grid);
  }
  const float gain = powf(10.0f, params[SC_GAIN] / 20.0f);
  const int both =
      (int)params[SC_MODE] == SC_FREE && (int)params[SC_CHANNEL] == SC_BOTH;
  if (both) {
    trace(v->trace[1], g, gain, c->warm);
  }
  trace(v->trace[0], g, gain, c->accent);
}

/* --- the vectorscope ------------------------------------------------------ */

static void paint_stereo(const DAW_MON_VIEW *v, const DAW_MON_COLORS *c,
                         const CANVAS *g) {
  const int bar = 6, h = g->h - bar - 1 > 0 ? g->h - bar - 1 : 1;
  const int side = g->w < h ? g->w : h, x0 = (g->w - side) / 2;
  for (int i = 0; i < side; i++) { /* the axes: L, R, mono, out of phase */
    px(g, x0 + i, i, c->grid);
    px(g, x0 + side - 1 - i, i, c->grid);
    px(g, x0 + i, side / 2, c->grid);
    px(g, x0 + side / 2, i, c->grid);
  }
  for (int y = 0; y < side; y++) {
    for (int x = 0; x < side; x++) {
      const float t = v->phosphor[y * MON_PHOSPHOR / side * MON_PHOSPHOR +
                                  x * MON_PHOSPHOR / side];
      if (t > 0.004f) {
        unsigned char col[3];
        heat(c, 0.25f + 0.75f * sqrtf(t), col);
        px(g, x0 + x, y, col);
      }
    }
  }
  /* correlation, -1 .. +1 */
  const int y0 = g->h - bar, mid = g->w / 2;
  const int at =
      mid + (int)(v->stereo.correlation * ((float)g->w * 0.5f - 1.0f));
  for (int y = y0; y < g->h; y++) {
    for (int x = 0; x < g->w; x++) {
      const int lit = at >= mid ? (x >= mid && x <= at) : (x >= at && x <= mid);
      px(g, x, y, lit ? (at >= mid ? c->accent : c->hot) : c->grid);
    }
  }
}

/* --- the meter ------------------------------------------------------------ */

static int loud_y(const CANVAS *g, float lufs) {
  const float t = (lufs + 60.0f) / 60.0f;
  return (int)((1.0f - t) * (float)(g->h - 1));
}

/* history y (live reading now) tb tenths of a second back: the points
 * since + 0, since + 1, ... back (since: the tenths since the newest), a
 * straight line between them and from now to the newest -- so the plot
 * slides by the pixel; -inf in a gap */
static float hist_back(const DAW_MON_VIEW *v, const float *y, float now,
                       double tb, double since) {
#define PT(j) y[(v->hist_at + 2 * DAW_MON_HISTORY - 1 - (j)) % DAW_MON_HISTORY]
  float a, b;
  double f;
  if (tb < since) {
    a = now;
    b = PT(0);
    f = tb / since;
  } else {
    const int j = (int)(tb - since);
    a = PT(j);
    b = PT(j + 1);
    f = tb - since - j;
  }
#undef PT
  return isinf(a) || isinf(b) ? (f < 0.5 ? a : b) : a + (b - a) * (float)f;
}

static void paint_loudness(const DAW_MON_VIEW *v, const float *params,
                           const DAW_MON_COLORS *c, const CANVAS *g) {
  for (int db = -48; db < 0; db += 12) {
    hline(g, loud_y(g, (float)db), c->grid);
  }
  hline(g, loud_y(g, params[LM_TARGET]), c->warm);
  int points = (int)(params[LM_HISTORY] * 10.0f);
  points =
      points > DAW_MON_HISTORY ? DAW_MON_HISTORY : (points < 3 ? 3 : points);
  const double since = v->hist_due / 0.1;
  for (int s = 0; s < 2; s++) {
    const float *y = s ? v->hist_s : v->hist_m;
    const float now = s ? v->loud.shortterm : v->loud.momentary;
    int prev = -1;
    for (int x = 0; x < g->w; x++) {
      const double tb =
          (double)(g->w - 1 - x) * (points - 2) / (g->w > 1 ? g->w - 1 : 1);
      const float l = hist_back(v, y, now, tb, since);
      if (isinf(l) || l < -60.0f) {
        prev = -1;
        continue;
      }
      const int at = loud_y(g, l);
      unsigned char col[3];
      mix(col, c->bg, c->accent, s ? 1.0f : 0.4f);
      vline(g, x, prev < 0 ? at : prev, at, col);
      prev = at;
    }
  }
}

void daw_mon_view_paint(const DAW_MON_VIEW *v, const float *params,
                        int key_root, int key_scale, const DAW_MON_COLORS *c,
                        unsigned char *rgba, int w, int h) {
  const CANVAS g = {rgba, w, h};
  fill(&g, c->bg);
  if (v->type == &daw_mon_spectrum_type) {
    paint_spectrum(v, params, key_root, key_scale, c, &g);
  } else if (v->type == &daw_mon_notes_type) {
    paint_notes(v, key_root, key_scale, c, &g);
  } else if (v->type == &daw_mon_scope_type) {
    paint_scope(v, params, c, &g);
  } else if (v->type == &daw_mon_stereo_type) {
    paint_stereo(v, c, &g);
  } else {
    paint_loudness(v, params, c, &g);
  }
}
