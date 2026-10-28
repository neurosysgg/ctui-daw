#include "fmedit.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "engine/instruments/fm.h"
#include "synth/osc.h"
#include "synth/wtab.h"

int daw_ui_fm_is(const DAW_DEVICE *d) { return d && d->type == &daw_fm_type; }

const char *daw_ui_fm_target_name(int target) {
  static const char *const N[DAW_UI_FM_TARGETS] = {"A", "B",      "C",
                                                   "D", "Filter", "Pitch"};
  return target >= 0 && target < DAW_UI_FM_TARGETS ? N[target] : "?";
}

int daw_ui_fm_target_of(const DAW_DEVICE *d, uint32_t param) {
  if (!daw_ui_fm_is(d)) {
    return -1;
  }
  if (param >= FM_OP1 && param < FM_PARTIALS1) {
    return (int)((param - FM_OP1) / FM_P_COUNT);
  }
  if (param >= FM_PARTIALS1 && param < FM_FILTER_ON) {
    return (int)((param - FM_PARTIALS1) / FM_PARTIALS);
  }
  if (param >= FM_FILTER_ON && param < FM_PENV) {
    return DAW_UI_FM_FENV;
  }
  if (param >= FM_PENV && param < FM_LFO_SHAPE) {
    return DAW_UI_FM_PENV;
  }
  return -1;
}

int daw_ui_fm_source_target(const DAW_DEVICE *d, int v) {
  const DAW_MOD_MATRIX *m = daw_ui_fm_is(d) ? d->type->matrix : NULL;
  if (!m || v < 0 || v >= (int)m->n_sources || m->sources[v].shape >= 0) {
    return -1;
  }
  return m->sources[v].first == FM_FENV   ? DAW_UI_FM_FENV
         : m->sources[v].first == FM_PENV ? DAW_UI_FM_PENV
                                          : -1;
}

/* --- the algorithm ------------------------------------------------------- */

/* each algorithm's boxes: their letters' columns and levels (from the
 * top), A B C D; the carriers on the last level, a modulator a level
 * over what it modulates */
static const struct {
  signed char x[FM_OPS], lvl[FM_OPS];
} POS[FM_ALGORITHMS] = {
    {{7, 7, 7, 7}, {3, 2, 1, 0}},   /* D > C > B > A */
    {{7, 7, 5, 9}, {2, 1, 0, 0}},   /* C + D > B > A */
    {{7, 5, 9, 9}, {2, 1, 1, 0}},   /* B + (D > C) > A */
    {{7, 3, 7, 11}, {1, 0, 0, 0}},  /* B + C + D > A */
    {{5, 5, 9, 9}, {1, 0, 1, 0}},   /* B > A, D > C */
    {{3, 7, 11, 7}, {1, 1, 1, 0}},  /* D > A, B and C */
    {{5, 5, 5, 9}, {2, 1, 0, 2}},   /* C > B > A, D */
    {{5, 3, 7, 9}, {1, 0, 0, 1}},   /* B + C > A, D */
    {{3, 3, 7, 11}, {1, 0, 1, 1}},  /* B > A, C, D */
    {{3, 7, 11, 11}, {1, 1, 1, 0}}, /* A, B, D > C */
    {{1, 5, 9, 13}, {0, 0, 0, 0}},  /* A, B, C, D */
};

enum { UP = 1, DOWN = 2, LEFT = 4, RIGHT = 8 };

static const char *line_glyph(unsigned b) {
  static const char *const G[16] = {"",  "│", "│", "│", "─", "┘", "┐", "┤",
                                    "─", "└", "┌", "├", "─", "┴", "┬", "┼"};
  return G[b & 15];
}

/* a line down from (row, x0) into the next row's x1, through row */
static void join(unsigned char bits[][DAW_UI_FM_ALGO_W], int row, int x0,
                 int x1) {
  bits[row][x0] |= UP;
  bits[row][x1] |= DOWN;
  if (x0 == x1) {
    return;
  }
  const int dir = x1 > x0 ? 1 : -1;
  bits[row][x0] |= dir > 0 ? RIGHT : LEFT;
  bits[row][x1] |= dir > 0 ? LEFT : RIGHT;
  for (int x = x0 + dir; x != x1; x += dir) {
    bits[row][x] |= LEFT | RIGHT;
  }
}

void daw_ui_fm_algo(int a, DAW_UI_FM_ALGO *g) {
  a = a < 0 ? 0 : (a >= FM_ALGORITHMS ? FM_ALGORITHMS - 1 : a);
  memset(g, 0, sizeof *g);
  memset(g->op, -1, sizeof g->op);
  uint32_t mods[FM_OPS];
  const uint32_t out = daw_fm_algorithm(a, mods);
  int levels = 0;
  for (int k = 0; k < FM_OPS; k++) {
    levels = POS[a].lvl[k] + 1 > levels ? POS[a].lvl[k] + 1 : levels;
  }
  const int bus = 2 * levels - 1;
  g->h = bus + 2;
  unsigned char bits[DAW_UI_FM_ALGO_H][DAW_UI_FM_ALGO_W];
  memset(bits, 0, sizeof bits);
  int lo = DAW_UI_FM_ALGO_W, hi = -1;
  for (int c = 0; c < FM_OPS; c++) {
    const int xc = POS[a].x[c], rc = 2 * POS[a].lvl[c];
    for (int m = 0; m < FM_OPS; m++) {
      if (mods[c] & (1u << m) && rc > 0) {
        join(bits, rc - 1, POS[a].x[m], xc);
      }
    }
    if (out & (1u << c)) {
      lo = xc < lo ? xc : lo;
      hi = xc > hi ? xc : hi;
    }
  }
  /* the carriers joined to the output under the middle */
  const int mid = DAW_UI_FM_ALGO_W / 2;
  lo = mid < lo ? mid : lo;
  hi = mid > hi ? mid : hi;
  for (int x = lo; x <= hi; x++) {
    bits[bus][x] |= (x > lo ? LEFT : 0) | (x < hi ? RIGHT : 0);
  }
  for (int c = 0; c < FM_OPS; c++) {
    if (out & (1u << c)) {
      bits[bus][POS[a].x[c]] |= UP;
    }
  }
  bits[bus][mid] |= DOWN;
  for (int r = 0; r < g->h; r++) {
    for (int x = 0; x < DAW_UI_FM_ALGO_W; x++) {
      snprintf(g->glyph[r][x], sizeof g->glyph[r][x], "%s",
               line_glyph(bits[r][x]));
    }
  }
  snprintf(g->glyph[bus + 1][mid - 1], 4, "o");
  snprintf(g->glyph[bus + 1][mid], 4, "u");
  snprintf(g->glyph[bus + 1][mid + 1], 4, "t");
  for (int k = 0; k < FM_OPS; k++) {
    const int r = 2 * POS[a].lvl[k], x = POS[a].x[k];
    g->box_row[k] = r;
    g->box_col[k] = x;
    snprintf(g->glyph[r][x - 1], 4, "[");
    snprintf(g->glyph[r][x], 4, "%c", 'A' + k);
    snprintf(g->glyph[r][x + 1], 4, "]");
    g->op[r][x - 1] = g->op[r][x] = g->op[r][x + 1] = (signed char)k;
  }
}

int daw_ui_fm_algo_at(const DAW_UI_FM_ALGO *g, int row, int col) {
  if (row < 0 || row >= g->h || col < 0 || col >= DAW_UI_FM_ALGO_W) {
    return -1;
  }
  return g->op[row][col];
}

void daw_ui_fm_algo_row(const DAW_UI_FM_ALGO *g, int r, char *buf, size_t cap) {
  size_t n = 0;
  buf[0] = '\0';
  for (int x = 0; r >= 0 && r < g->h && x < DAW_UI_FM_ALGO_W; x++) {
    const char *t = g->glyph[r][x][0] ? g->glyph[r][x] : " ";
    const size_t l = strlen(t);
    if (n + l + 1 > cap) {
      break;
    }
    memcpy(buf + n, t, l + 1);
    n += l;
  }
}

/* --- an envelope --------------------------------------------------------- */

void daw_ui_fm_env(int target, DAW_UI_FM_ENV *e) {
  if (target < FM_OPS) {
    const int b = (int)daw_fm_param(target, 0);
    *e = (DAW_UI_FM_ENV){b + FM_P_ATTACK,
                         b + FM_P_DECAY,
                         b + FM_P_RELEASE,
                         b + FM_P_INITIAL,
                         b + FM_P_PEAK,
                         b + FM_P_SUSTAIN,
                         -1,
                         b + FM_P_A_SLOPE,
                         b + FM_P_D_SLOPE,
                         b + FM_P_R_SLOPE,
                         b + FM_P_LOOP,
                         b + FM_P_LOOP_TIME,
                         b + FM_P_REPEAT,
                         0.0f,
                         100.0f};
    return;
  }
  const int b = target == DAW_UI_FM_PENV ? FM_PENV : FM_FENV;
  *e = (DAW_UI_FM_ENV){b + FM_E_ATTACK,
                       b + FM_E_DECAY,
                       b + FM_E_RELEASE,
                       b + FM_E_INITIAL,
                       b + FM_E_PEAK,
                       b + FM_E_SUSTAIN,
                       b + FM_E_END,
                       b + FM_E_A_SLOPE,
                       b + FM_E_D_SLOPE,
                       b + FM_E_R_SLOPE,
                       b + FM_E_LOOP,
                       b + FM_E_LOOP_TIME,
                       b + FM_E_REPEAT,
                       target == DAW_UI_FM_PENV ? -100.0f : 0.0f,
                       100.0f};
}

/* the log scale the segments' widths follow: 0.1 ms .. 20 s */
#define T_LO 0.1
#define T_SPAN 200000.0

static double time_frac(double ms) {
  const double f = log(ms / T_LO) / log(T_SPAN);
  return f < 0.0 ? 0.0 : (f > 1.0 ? 1.0 : f);
}

static double level_of(const DAW_DEVICE *d, const DAW_UI_FM_ENV *e, int p) {
  if (p < 0) {
    return (0.0 - e->lo) / (e->hi - e->lo);
  }
  const double v = (d->params[p] - e->lo) / (e->hi - e->lo);
  return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

void daw_ui_fm_shape(const DAW_DEVICE *d, int target, int w,
                     DAW_UI_FM_SHAPE *s) {
  DAW_UI_FM_ENV e;
  daw_ui_fm_env(target, &e);
  const int trigger = (int)d->params[e.loop] == FM_LOOP_TRIGGER;
  const double hold = trigger ? 0.0 : floor(w * DAW_UI_FM_HOLD);
  memset(s, 0, sizeof *s);
  s->w = w;
  s->seg = (w - 1 - hold) / 3.0;
  s->seg = s->seg < 1.0 ? 1.0 : s->seg;
  s->x[DAW_UI_FM_START] = 0.0;
  s->x[DAW_UI_FM_PEAK] = time_frac(d->params[e.attack]) * s->seg;
  s->x[DAW_UI_FM_SUSTAIN] =
      s->x[DAW_UI_FM_PEAK] + time_frac(d->params[e.decay]) * s->seg;
  s->x[DAW_UI_FM_HELD] = s->x[DAW_UI_FM_SUSTAIN] + hold;
  s->x[DAW_UI_FM_END] =
      s->x[DAW_UI_FM_HELD] + time_frac(d->params[e.release]) * s->seg;
  s->level[DAW_UI_FM_START] = level_of(d, &e, e.initial);
  s->level[DAW_UI_FM_PEAK] = level_of(d, &e, e.peak);
  s->level[DAW_UI_FM_SUSTAIN] = s->level[DAW_UI_FM_HELD] =
      level_of(d, &e, e.sustain);
  s->level[DAW_UI_FM_END] = level_of(d, &e, e.end);
}

/* openv's bend: u (0..1) of a segment at slope (-1..1) */
static double bend(double u, float slope) {
  const double k = (double)slope * 6.0; /* UDSP_OPENV_SLOPE_RANGE */
  return k == 0.0 ? u : (exp2(k * u) - 1.0) / (exp2(k) - 1.0);
}

double daw_ui_fm_shape_at(const DAW_DEVICE *d, int target,
                          const DAW_UI_FM_SHAPE *s, double x) {
  DAW_UI_FM_ENV e;
  daw_ui_fm_env(target, &e);
  static const int FROM[] = {DAW_UI_FM_START, DAW_UI_FM_PEAK, DAW_UI_FM_HELD};
  const int slope[] = {e.a_slope, e.d_slope, e.r_slope};
  if (x <= s->x[DAW_UI_FM_START]) {
    return s->level[DAW_UI_FM_START];
  }
  for (int k = 0; k < 3; k++) {
    const int c = FROM[k];
    const double x0 = s->x[c], x1 = s->x[c + 1];
    if (x < x1 && x1 > x0) {
      const double u = bend((x - x0) / (x1 - x0), d->params[slope[k]]);
      return s->level[c] + (s->level[c + 1] - s->level[c]) * u;
    }
    if (k == 1 && x < s->x[DAW_UI_FM_HELD]) {
      return s->level[DAW_UI_FM_SUSTAIN];
    }
  }
  return s->level[DAW_UI_FM_END];
}

int daw_ui_fm_corner_near(const DAW_UI_FM_SHAPE *s, double x, double tol) {
  int best = -1;
  double bd = tol;
  /* the later of corners at one column: the one a drag can move on */
  for (int c = 0; c < DAW_UI_FM_CORNERS; c++) {
    const double dx = fabs(s->x[c] - x);
    if (dx <= bd) {
      best = c;
      bd = dx;
    }
  }
  return best;
}

int daw_ui_fm_slope_at(int target, const DAW_UI_FM_SHAPE *s, double x) {
  DAW_UI_FM_ENV e;
  daw_ui_fm_env(target, &e);
  if (x >= s->x[DAW_UI_FM_START] && x < s->x[DAW_UI_FM_PEAK]) {
    return e.a_slope;
  }
  if (x >= s->x[DAW_UI_FM_PEAK] && x < s->x[DAW_UI_FM_SUSTAIN]) {
    return e.d_slope;
  }
  if (x >= s->x[DAW_UI_FM_HELD] && x < s->x[DAW_UI_FM_END]) {
    return e.r_slope;
  }
  return -1;
}

int daw_ui_fm_corner_level(int target, int c) {
  DAW_UI_FM_ENV e;
  daw_ui_fm_env(target, &e);
  switch (c) {
  case DAW_UI_FM_START:
    return e.initial;
  case DAW_UI_FM_PEAK:
    return e.peak;
  case DAW_UI_FM_SUSTAIN:
  case DAW_UI_FM_HELD:
    return e.sustain;
  case DAW_UI_FM_END:
    return e.end;
  default:
    return -1;
  }
}

int daw_ui_fm_corner_time(int target, int c) {
  DAW_UI_FM_ENV e;
  daw_ui_fm_env(target, &e);
  return c == DAW_UI_FM_PEAK      ? e.attack
         : c == DAW_UI_FM_SUSTAIN ? e.decay
         : c == DAW_UI_FM_END     ? e.release
                                  : -1;
}

void daw_ui_fm_corner_set(DAW_DEVICE *d, int target, const DAW_UI_FM_SHAPE *s,
                          int c, double x, double level) {
  if (c < 0 || c >= DAW_UI_FM_CORNERS) {
    return;
  }
  DAW_UI_FM_ENV e;
  daw_ui_fm_env(target, &e);
  const int tp = daw_ui_fm_corner_time(target, c);
  if (tp >= 0) {
    const int prev = c == DAW_UI_FM_END ? DAW_UI_FM_HELD : c - 1;
    double f = (x - s->x[prev]) / s->seg;
    f = f < 0.0 ? 0.0 : (f > 1.0 ? 1.0 : f);
    d->params[tp] =
        daw_param_clamp(&d->type->params[tp], (float)(T_LO * pow(T_SPAN, f)));
  }
  const int lp = daw_ui_fm_corner_level(target, c);
  if (lp >= 0) {
    level = level < 0.0 ? 0.0 : (level > 1.0 ? 1.0 : level);
    d->params[lp] = daw_param_clamp(&d->type->params[lp],
                                    (float)(e.lo + level * (e.hi - e.lo)));
  }
}

/* --- partials ------------------------------------------------------------ */

static int wave(const DAW_DEVICE *d, int op) {
  return (int)d->params[daw_fm_param(op, FM_P_WAVE)];
}

int daw_ui_fm_user(const DAW_DEVICE *d, int op) {
  return wave(d, op) == FM_WAVE_USER;
}

/* the wave's recipe into amp (64): 0 when it's the user wave's own (the
 * user wave, noise) */
static int recipe(int w, float *amp) {
  static const size_t HARM[] = {3, 4, 6, 8, 16, 32, 64};
  if (w == FM_WAVE_USER || w == FM_WAVE_NOISE) {
    return 0;
  }
  if (w == FM_WAVE_SINE || w == FM_WAVE_SINE4 || w == FM_WAVE_SINE8) {
    memset(amp, 0, UDSP_WTAB_HARMONICS * sizeof *amp);
    amp[0] = 1.0f;
  } else if (w == FM_WAVE_SAW_D) {
    udsp_wtab_recipe(UDSP_WTAB_SAW, UDSP_WTAB_HARMONICS, amp);
  } else if (w >= FM_WAVE_SAW3 && w < FM_WAVE_SQUARE_D) {
    udsp_wtab_recipe(UDSP_WTAB_SAW, HARM[w - FM_WAVE_SAW3], amp);
  } else if (w == FM_WAVE_SQUARE_D) {
    udsp_wtab_recipe(UDSP_WTAB_SQUARE, UDSP_WTAB_HARMONICS, amp);
  } else if (w >= FM_WAVE_SQUARE3 && w < FM_WAVE_TRIANGLE) {
    udsp_wtab_recipe(UDSP_WTAB_SQUARE, HARM[w - FM_WAVE_SQUARE3], amp);
  } else {
    udsp_wtab_recipe(UDSP_WTAB_TRIANGLE, UDSP_WTAB_HARMONICS, amp);
  }
  for (int h = 0; h < UDSP_WTAB_HARMONICS; h++) {
    amp[h] = fabsf(amp[h]); /* the user wave's are amplitudes alone */
  }
  return 1;
}

float daw_ui_fm_partial(const DAW_DEVICE *d, int op, int h) {
  if (h < 1 || h > DAW_UI_FM_PARTIALS) {
    return 0.0f;
  }
  float amp[UDSP_WTAB_HARMONICS];
  if (recipe(wave(d, op), amp)) {
    return amp[h - 1];
  }
  return d->params[daw_fm_partial(op, h)];
}

int daw_ui_fm_make_user(DAW_DEVICE *d, int op) {
  if (daw_ui_fm_user(d, op)) {
    return 0;
  }
  float amp[UDSP_WTAB_HARMONICS];
  if (recipe(wave(d, op), amp)) {
    for (int h = 1; h <= DAW_UI_FM_PARTIALS; h++) {
      d->params[daw_fm_partial(op, h)] = amp[h - 1];
    }
  }
  d->params[daw_fm_param(op, FM_P_WAVE)] = (float)FM_WAVE_USER;
  return 1;
}

void daw_ui_fm_partial_set(DAW_DEVICE *d, int op, int h, float amp) {
  if (h >= 1 && h <= DAW_UI_FM_PARTIALS) {
    d->params[daw_fm_partial(op, h)] =
        amp < 0.0f ? 0.0f : (amp > 1.0f ? 1.0f : amp);
  }
}

void daw_ui_fm_partial_line(DAW_DEVICE *d, int op, int h0, float a0, int h1,
                            float a1) {
  if (h0 > h1) {
    const int th = h0;
    const float ta = a0;
    h0 = h1;
    a0 = a1;
    h1 = th;
    a1 = ta;
  }
  for (int h = h0; h <= h1; h++) {
    const float u = h1 > h0 ? (float)(h - h0) / (float)(h1 - h0) : 1.0f;
    daw_ui_fm_partial_set(d, op, h, a0 + (a1 - a0) * u);
  }
}

void daw_ui_fm_partials_clear(DAW_DEVICE *d, int op) {
  for (int h = 1; h <= DAW_UI_FM_PARTIALS; h++) {
    daw_ui_fm_partial_set(d, op, h, h == 1 ? 1.0f : 0.0f);
  }
}

void daw_ui_fm_wave(const DAW_DEVICE *d, int op, float *out, int n) {
  const int w = wave(d, op);
  float amp[UDSP_WTAB_HARMONICS];
  int sum = 0;
  if (w == FM_WAVE_USER) {
    for (int h = 1; h <= DAW_UI_FM_PARTIALS; h++) {
      amp[h - 1] = d->params[daw_fm_partial(op, h)];
    }
    sum = 1;
  } else if (w >= FM_WAVE_SAW3 && w != FM_WAVE_SQUARE_D && w != FM_WAVE_NOISE) {
    recipe(w, amp);
    if (w == FM_WAVE_TRIANGLE) { /* its phases back */
      udsp_wtab_recipe(UDSP_WTAB_TRIANGLE, UDSP_WTAB_HARMONICS, amp);
    }
    sum = 1;
  }
  float peak = 0.0f;
  uint32_t seed = 0x2545f491u;
  for (int i = 0; i < n; i++) {
    const float t = (float)i / (float)n;
    const float s = udsp_osc_sine(t);
    float v;
    if (sum) {
      v = 0.0f;
      for (int h = 1; h <= DAW_UI_FM_PARTIALS; h++) {
        if (amp[h - 1] != 0.0f) {
          const float th = t * (float)h;
          v += amp[h - 1] * udsp_osc_sine(th - floorf(th));
        }
      }
    } else if (w == FM_WAVE_SINE4) {
      v = (float)(int)((s + 1.0f) * 7.5f + 0.5f) / 7.5f - 1.0f;
    } else if (w == FM_WAVE_SINE8) {
      v = (float)(int)((s + 1.0f) * 127.5f + 0.5f) / 127.5f - 1.0f;
    } else if (w == FM_WAVE_SAW_D) {
      v = 2.0f * t - 1.0f;
    } else if (w == FM_WAVE_SQUARE_D) {
      v = t < 0.5f ? 1.0f : -1.0f;
    } else if (w == FM_WAVE_NOISE) {
      seed = seed * 1664525u + 1013904223u;
      v = (float)(seed >> 8) / 8388608.0f - 1.0f;
    } else {
      v = s;
    }
    out[i] = v;
    peak = fabsf(v) > peak ? fabsf(v) : peak;
  }
  for (int i = 0; sum && peak > 0.0f && i < n; i++) {
    out[i] /= peak;
  }
}
