#include "fmedit.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "engine/instruments/fm.h"
#include "synth/osc.h"
#include "synth/wtab.h"

int daw_ui_fm_is(const DAW_DEVICE *device) {
  return device && device->type == &daw_fm_type;
}

const char *daw_ui_fm_target_name(int target) {
  static const char *const N[DAW_UI_FM_TARGETS] = {"A", "B",      "C",
                                                   "D", "Filter", "Pitch"};
  return target >= 0 && target < DAW_UI_FM_TARGETS ? N[target] : "?";
}

int daw_ui_fm_target_of(const DAW_DEVICE *device, uint32_t param) {
  if (!daw_ui_fm_is(device)) {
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

int daw_ui_fm_source_target(const DAW_DEVICE *device, int value) {
  const DAW_MOD_MATRIX *matrix =
      daw_ui_fm_is(device) ? device->type->matrix : NULL;
  if (!matrix || value < 0 || value >= (int)matrix->n_sources ||
      matrix->sources[value].shape >= 0) {
    return -1;
  }

  return matrix->sources[value].first == FM_FENV   ? DAW_UI_FM_FENV
         : matrix->sources[value].first == FM_PENV ? DAW_UI_FM_PENV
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

void daw_ui_fm_algo(int algorithm, DAW_UI_FM_ALGO *algo) {
  algorithm = algorithm < 0 ? 0
                            : (algorithm >= FM_ALGORITHMS ? FM_ALGORITHMS - 1
                                                          : algorithm);
  memset(algo, 0, sizeof *algo);
  memset(algo->op, -1, sizeof algo->op);
  uint32_t mods[FM_OPS];
  const uint32_t out = daw_fm_algorithm(algorithm, mods);
  int levels = 0;

  for (int k = 0; k < FM_OPS; k++) {
    levels =
        POS[algorithm].lvl[k] + 1 > levels ? POS[algorithm].lvl[k] + 1 : levels;
  }

  const int bus = 2 * levels - 1;
  algo->h = bus + 2;
  unsigned char bits[DAW_UI_FM_ALGO_H][DAW_UI_FM_ALGO_W];
  memset(bits, 0, sizeof bits);
  int lo = DAW_UI_FM_ALGO_W;
  int hi = -1;

  for (int c = 0; c < FM_OPS; c++) {
    const int xc = POS[algorithm].x[c];
    const int rc = 2 * POS[algorithm].lvl[c];

    for (int count = 0; count < FM_OPS; count++) {
      if (mods[c] & (1u << count) && rc > 0) {
        join(bits, rc - 1, POS[algorithm].x[count], xc);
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
      bits[bus][POS[algorithm].x[c]] |= UP;
    }
  }

  bits[bus][mid] |= DOWN;
  for (int r = 0; r < algo->h; r++) {
    for (int x = 0; x < DAW_UI_FM_ALGO_W; x++) {
      snprintf(algo->glyph[r][x], sizeof algo->glyph[r][x], "%s",
               line_glyph(bits[r][x]));
    }
  }

  snprintf(algo->glyph[bus + 1][mid - 1], 4, "o");
  snprintf(algo->glyph[bus + 1][mid], 4, "u");
  snprintf(algo->glyph[bus + 1][mid + 1], 4, "t");

  for (int k = 0; k < FM_OPS; k++) {
    const int row = 2 * POS[algorithm].lvl[k];
    const int x = POS[algorithm].x[k];

    algo->box_row[k] = row;
    algo->box_col[k] = x;
    snprintf(algo->glyph[row][x - 1], 4, "[");
    snprintf(algo->glyph[row][x], 4, "%c", 'A' + k);
    snprintf(algo->glyph[row][x + 1], 4, "]");
    algo->op[row][x - 1] = algo->op[row][x] = algo->op[row][x + 1] =
        (signed char)k;
  }
}

int daw_ui_fm_algo_at(const DAW_UI_FM_ALGO *algo, int row, int col) {
  if (row < 0 || row >= algo->h || col < 0 || col >= DAW_UI_FM_ALGO_W) {
    return -1;
  }

  return algo->op[row][col];
}

void daw_ui_fm_algo_row(const DAW_UI_FM_ALGO *algo, int row, char *buf,
                        size_t cap) {
  size_t len = 0;
  buf[0] = '\0';

  for (int x = 0; row >= 0 && row < algo->h && x < DAW_UI_FM_ALGO_W; x++) {
    const char *glyph = algo->glyph[row][x][0] ? algo->glyph[row][x] : " ";
    const size_t text_len = strlen(glyph);

    if (len + text_len + 1 > cap) {
      break;
    }

    memcpy(buf + len, glyph, text_len + 1);
    len += text_len;
  }
}

/* --- an envelope --------------------------------------------------------- */

void daw_ui_fm_env(int target, DAW_UI_FM_ENV *env) {
  if (target < FM_OPS) {
    const int base = (int)daw_fm_param(target, 0);
    *env = (DAW_UI_FM_ENV){base + FM_P_ATTACK,
                           base + FM_P_DECAY,
                           base + FM_P_RELEASE,
                           base + FM_P_INITIAL,
                           base + FM_P_PEAK,
                           base + FM_P_SUSTAIN,
                           -1,
                           base + FM_P_A_SLOPE,
                           base + FM_P_D_SLOPE,
                           base + FM_P_R_SLOPE,
                           base + FM_P_LOOP,
                           base + FM_P_LOOP_TIME,
                           base + FM_P_REPEAT,
                           0.0f,
                           100.0f};
    return;
  }

  const int base = target == DAW_UI_FM_PENV ? FM_PENV : FM_FENV;
  *env = (DAW_UI_FM_ENV){base + FM_E_ATTACK,
                         base + FM_E_DECAY,
                         base + FM_E_RELEASE,
                         base + FM_E_INITIAL,
                         base + FM_E_PEAK,
                         base + FM_E_SUSTAIN,
                         base + FM_E_END,
                         base + FM_E_A_SLOPE,
                         base + FM_E_D_SLOPE,
                         base + FM_E_R_SLOPE,
                         base + FM_E_LOOP,
                         base + FM_E_LOOP_TIME,
                         base + FM_E_REPEAT,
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

static double level_of(const DAW_DEVICE *device, const DAW_UI_FM_ENV *env,
                       int param) {
  if (param < 0) {
    return (0.0 - env->lo) / (env->hi - env->lo);
  }

  const double value = (device->params[param] - env->lo) / (env->hi - env->lo);
  return value < 0.0 ? 0.0 : (value > 1.0 ? 1.0 : value);
}

void daw_ui_fm_shape(const DAW_DEVICE *device, int target, int w,
                     DAW_UI_FM_SHAPE *shape) {
  DAW_UI_FM_ENV env;
  daw_ui_fm_env(target, &env);

  const int trigger = (int)device->params[env.loop] == FM_LOOP_TRIGGER;
  const double hold = trigger ? 0.0 : floor(w * DAW_UI_FM_HOLD);

  memset(shape, 0, sizeof *shape);
  shape->w = w;
  shape->seg = (w - 1 - hold) / 3.0;
  shape->seg = shape->seg < 1.0 ? 1.0 : shape->seg;
  shape->x[DAW_UI_FM_START] = 0.0;
  shape->x[DAW_UI_FM_PEAK] = time_frac(device->params[env.attack]) * shape->seg;
  shape->x[DAW_UI_FM_SUSTAIN] =
      shape->x[DAW_UI_FM_PEAK] +
      time_frac(device->params[env.decay]) * shape->seg;
  shape->x[DAW_UI_FM_HELD] = shape->x[DAW_UI_FM_SUSTAIN] + hold;
  shape->x[DAW_UI_FM_END] = shape->x[DAW_UI_FM_HELD] +
                            time_frac(device->params[env.release]) * shape->seg;
  shape->level[DAW_UI_FM_START] = level_of(device, &env, env.initial);
  shape->level[DAW_UI_FM_PEAK] = level_of(device, &env, env.peak);
  shape->level[DAW_UI_FM_SUSTAIN] = shape->level[DAW_UI_FM_HELD] =
      level_of(device, &env, env.sustain);
  shape->level[DAW_UI_FM_END] = level_of(device, &env, env.end);
}

/* openv's bend: u (0..1) of a segment at slope (-1..1) */
static double bend(double u, float slope) {
  const double factor = (double)slope * 6.0; /* UDSP_OPENV_SLOPE_RANGE */
  return factor == 0.0 ? u : (exp2(factor * u) - 1.0) / (exp2(factor) - 1.0);
}

double daw_ui_fm_shape_at(const DAW_DEVICE *device, int target,
                          const DAW_UI_FM_SHAPE *shape, double x) {
  DAW_UI_FM_ENV env;
  daw_ui_fm_env(target, &env);

  static const int FROM[] = {DAW_UI_FM_START, DAW_UI_FM_PEAK, DAW_UI_FM_HELD};
  const int slope[] = {env.a_slope, env.d_slope, env.r_slope};

  if (x <= shape->x[DAW_UI_FM_START]) {
    return shape->level[DAW_UI_FM_START];
  }

  for (int k = 0; k < 3; k++) {
    const int c = FROM[k];
    const double x0 = shape->x[c];
    const double x1 = shape->x[c + 1];

    if (x < x1 && x1 > x0) {
      const double u = bend((x - x0) / (x1 - x0), device->params[slope[k]]);
      return shape->level[c] + (shape->level[c + 1] - shape->level[c]) * u;
    }

    if (k == 1 && x < shape->x[DAW_UI_FM_HELD]) {
      return shape->level[DAW_UI_FM_SUSTAIN];
    }
  }

  return shape->level[DAW_UI_FM_END];
}

int daw_ui_fm_corner_near(const DAW_UI_FM_SHAPE *shape, double x,
                          double tolerance) {
  int best = -1;
  double bd = tolerance;

  /* the later of corners at one column: the one a drag can move on */
  for (int c = 0; c < DAW_UI_FM_CORNERS; c++) {
    const double dx = fabs(shape->x[c] - x);
    if (dx <= bd) {
      best = c;
      bd = dx;
    }
  }

  return best;
}

int daw_ui_fm_slope_at(int target, const DAW_UI_FM_SHAPE *shape, double x) {
  DAW_UI_FM_ENV env;
  daw_ui_fm_env(target, &env);

  if (x >= shape->x[DAW_UI_FM_START] && x < shape->x[DAW_UI_FM_PEAK]) {
    return env.a_slope;
  }

  if (x >= shape->x[DAW_UI_FM_PEAK] && x < shape->x[DAW_UI_FM_SUSTAIN]) {
    return env.d_slope;
  }

  if (x >= shape->x[DAW_UI_FM_HELD] && x < shape->x[DAW_UI_FM_END]) {
    return env.r_slope;
  }

  return -1;
}

int daw_ui_fm_corner_level(int target, int c) {
  DAW_UI_FM_ENV env;
  daw_ui_fm_env(target, &env);

  switch (c) {
  case DAW_UI_FM_START:
    return env.initial;
  case DAW_UI_FM_PEAK:
    return env.peak;
  case DAW_UI_FM_SUSTAIN:
  case DAW_UI_FM_HELD:
    return env.sustain;
  case DAW_UI_FM_END:
    return env.end;
  default:
    return -1;
  }
}

int daw_ui_fm_corner_time(int target, int c) {
  DAW_UI_FM_ENV env;
  daw_ui_fm_env(target, &env);
  return c == DAW_UI_FM_PEAK      ? env.attack
         : c == DAW_UI_FM_SUSTAIN ? env.decay
         : c == DAW_UI_FM_END     ? env.release
                                  : -1;
}

void daw_ui_fm_corner_set(DAW_DEVICE *device, int target,
                          const DAW_UI_FM_SHAPE *shape, int c, double x,
                          double level) {
  if (c < 0 || c >= DAW_UI_FM_CORNERS) {
    return;
  }

  DAW_UI_FM_ENV env;
  daw_ui_fm_env(target, &env);

  const int tp = daw_ui_fm_corner_time(target, c);
  if (tp >= 0) {
    const int prev = c == DAW_UI_FM_END ? DAW_UI_FM_HELD : c - 1;
    double f = (x - shape->x[prev]) / shape->seg;

    f = f < 0.0 ? 0.0 : (f > 1.0 ? 1.0 : f);
    device->params[tp] = daw_param_clamp(&device->type->params[tp],
                                         (float)(T_LO * pow(T_SPAN, f)));
  }

  const int lp = daw_ui_fm_corner_level(target, c);
  if (lp >= 0) {
    level = level < 0.0 ? 0.0 : (level > 1.0 ? 1.0 : level);
    device->params[lp] = daw_param_clamp(
        &device->type->params[lp], (float)(env.lo + level * (env.hi - env.lo)));
  }
}

/* --- partials ------------------------------------------------------------ */

static int wave(const DAW_DEVICE *device, int op) {
  return (int)device->params[daw_fm_param(op, FM_P_WAVE)];
}

int daw_ui_fm_user(const DAW_DEVICE *device, int op) {
  return wave(device, op) == FM_WAVE_USER;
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
  }

  else if (w == FM_WAVE_SAW_D) {
    udsp_wtab_recipe(UDSP_WTAB_SAW, UDSP_WTAB_HARMONICS, amp);
  }

  else if (w >= FM_WAVE_SAW3 && w < FM_WAVE_SQUARE_D) {
    udsp_wtab_recipe(UDSP_WTAB_SAW, HARM[w - FM_WAVE_SAW3], amp);
  }

  else if (w == FM_WAVE_SQUARE_D) {
    udsp_wtab_recipe(UDSP_WTAB_SQUARE, UDSP_WTAB_HARMONICS, amp);
  }

  else if (w >= FM_WAVE_SQUARE3 && w < FM_WAVE_TRIANGLE) {
    udsp_wtab_recipe(UDSP_WTAB_SQUARE, HARM[w - FM_WAVE_SQUARE3], amp);
  }

  else {
    udsp_wtab_recipe(UDSP_WTAB_TRIANGLE, UDSP_WTAB_HARMONICS, amp);
  }

  for (int h = 0; h < UDSP_WTAB_HARMONICS; h++) {
    amp[h] = fabsf(amp[h]); /* the user wave's are amplitudes alone */
  }

  return 1;
}

float daw_ui_fm_partial(const DAW_DEVICE *device, int op, int h) {
  if (h < 1 || h > DAW_UI_FM_PARTIALS) {
    return 0.0f;
  }

  float amp[UDSP_WTAB_HARMONICS];
  if (recipe(wave(device, op), amp)) {
    return amp[h - 1];
  }

  return device->params[daw_fm_partial(op, h)];
}

int daw_ui_fm_make_user(DAW_DEVICE *device, int op) {
  if (daw_ui_fm_user(device, op)) {
    return 0;
  }

  float amp[UDSP_WTAB_HARMONICS];
  if (recipe(wave(device, op), amp)) {
    for (int h = 1; h <= DAW_UI_FM_PARTIALS; h++) {
      device->params[daw_fm_partial(op, h)] = amp[h - 1];
    }
  }

  device->params[daw_fm_param(op, FM_P_WAVE)] = (float)FM_WAVE_USER;
  return 1;
}

void daw_ui_fm_partial_set(DAW_DEVICE *device, int op, int h, float amp) {
  if (h >= 1 && h <= DAW_UI_FM_PARTIALS) {
    device->params[daw_fm_partial(op, h)] =
        amp < 0.0f ? 0.0f : (amp > 1.0f ? 1.0f : amp);
  }
}

void daw_ui_fm_partial_line(DAW_DEVICE *device, int op, int h0, float a0,
                            int h1, float a1) {
  if (h0 > h1) {
    const int thick = h0;
    const float ta = a0;

    h0 = h1;
    a0 = a1;
    h1 = thick;
    a1 = ta;
  }

  for (int h = h0; h <= h1; h++) {
    const float u = h1 > h0 ? (float)(h - h0) / (float)(h1 - h0) : 1.0f;
    daw_ui_fm_partial_set(device, op, h, a0 + (a1 - a0) * u);
  }
}

void daw_ui_fm_partials_clear(DAW_DEVICE *device, int op) {
  for (int h = 1; h <= DAW_UI_FM_PARTIALS; h++) {
    daw_ui_fm_partial_set(device, op, h, h == 1 ? 1.0f : 0.0f);
  }
}

void daw_ui_fm_wave(const DAW_DEVICE *device, int op, float *out, int count) {
  const int w = wave(device, op);
  float amp[UDSP_WTAB_HARMONICS];
  int sum = 0;

  if (w == FM_WAVE_USER) {
    for (int h = 1; h <= DAW_UI_FM_PARTIALS; h++) {
      amp[h - 1] = device->params[daw_fm_partial(op, h)];
    }

    sum = 1;
  }

  else if (w >= FM_WAVE_SAW3 && w != FM_WAVE_SQUARE_D && w != FM_WAVE_NOISE) {
    recipe(w, amp);
    if (w == FM_WAVE_TRIANGLE) {
      /* its phases back */
      udsp_wtab_recipe(UDSP_WTAB_TRIANGLE, UDSP_WTAB_HARMONICS, amp);
    }

    sum = 1;
  }

  float peak = 0.0f;
  uint32_t seed = 0x2545f491u;

  for (int i = 0; i < count; i++) {
    const float t = (float)i / (float)count;
    const float s = udsp_osc_sine(t);
    float value;

    if (sum) {
      value = 0.0f;
      for (int h = 1; h <= DAW_UI_FM_PARTIALS; h++) {
        if (amp[h - 1] != 0.0f) {
          const float th = t * (float)h;
          value += amp[h - 1] * udsp_osc_sine(th - floorf(th));
        }
      }
    }

    else if (w == FM_WAVE_SINE4) {
      value = (float)(int)((s + 1.0f) * 7.5f + 0.5f) / 7.5f - 1.0f;
    }

    else if (w == FM_WAVE_SINE8) {
      value = (float)(int)((s + 1.0f) * 127.5f + 0.5f) / 127.5f - 1.0f;
    }

    else if (w == FM_WAVE_SAW_D) {
      value = 2.0f * t - 1.0f;
    }

    else if (w == FM_WAVE_SQUARE_D) {
      value = t < 0.5f ? 1.0f : -1.0f;
    }

    else if (w == FM_WAVE_NOISE) {
      seed = seed * 1664525u + 1013904223u;
      value = (float)(seed >> 8) / 8388608.0f - 1.0f;
    }

    else {
      value = s;
    }

    out[i] = value;
    peak = fabsf(value) > peak ? fabsf(value) : peak;
  }

  for (int i = 0; sum && peak > 0.0f && i < count; i++) {
    out[i] /= peak;
  }
}
