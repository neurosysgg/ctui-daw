#define _POSIX_C_SOURCE 200809L

/* FM's own view in the part under the Arrangement (d8d, Operator's
 * display): the algorithm drawn left, its boxes picked by a click or
 * 1-4 (5, 6 the filter's and the pitch envelope); the picked one's
 * envelope in the middle, its corners dragged (alt: a segment bent);
 * an operator's partials right, 64 bars painted with the mouse -- a wave
 * other than the user one drawn dim from its recipe until an edit makes
 * it the user wave. And the panel's pictures (device.h's DAW_PICTURE):
 * the algorithm, a wave, an envelope, small, a click opening the view.
 * The geometry and the edits are fmedit.h's. */

#include "screen_internal.h"

#include "engine/instruments/fm.h"

/* the device the view shows (the selected track's, by id), NULL gone */
static DAW_DEVICE *dev(const SCREEN *screen) {
  for (int i = 0; i < screen->lo.n_panels; i++) {
    DAW_DEVICE *device = screen->lo.panel[i].dev;
    if (device && device->id == screen->fm.dev && daw_ui_fm_is(device)) {
      return device;
    }
  }

  return NULL;
}

static int is_op(int target) { return target >= 0 && target < FM_OPS; }

void daw_screen_fm_open(SCREEN *screen, const DAW_DEVICE *device, int target,
                        int part) {
  if (!daw_ui_fm_is(device)) {
    return;
  }

  if (screen->fm.dev != device->id) {
    screen->fm.target = 0;
    screen->fm.corner = DAW_UI_FM_PEAK;
    screen->fm.partial = 1;
  }

  screen->fm.dev = device->id;
  screen->fm.target = target >= 0 ? target : screen->fm.target;
  screen->fm.part = is_op(screen->fm.target) ? part : 0;
  screen->fm.partial = screen->fm.partial < 1 ? 1 : screen->fm.partial;
  screen->fm.drag = 0;
  screen->detail = DETAIL_FM;
  screen->pane = PANE_DEVICES;
  snprintf(screen->msg, sizeof screen->msg,
           "FM: click a box (or 1-6) to pick, drag an envelope's corners "
           "(alt: bend), paint the partials; PgUp PgDn the algorithm; Esc "
           "back.");
}

void daw_screen_fm_open_focused(SCREEN *screen) {
  DAW_DEVICE *device = daw_screen_focused(screen);
  const int target =
      device ? daw_ui_fm_target_of(device, screen->lo.slot[screen->focus].param)
             : -1;

  daw_screen_fm_open(screen, device, target, 0);
}

void daw_screen_fm_check(SCREEN *screen) {
  if (screen->detail == DETAIL_FM && !dev(screen)) {
    screen->detail = DETAIL_DEVICES; /* its device gone, or another track's */
    screen->fm.drag = 0;
  }
}

/* --- geometry ------------------------------------------------------------ */

typedef struct {
  int row, col, w, h;
} BOX;

/* the parts' cells: under the heading line, each with its title line --
 * the algorithm's diagram, the envelope's graph (its level labels left,
 * its ruler under), the partials' bars (64 a column each, or two a
 * braille cell when narrow; none for an envelope) */
typedef struct {
  BOX algo, env, parts;
  int chips; /* the row of the envelopes' names, under the diagram */
  int half;  /* the partials two a cell */
} GEO;

#define LABEL_W 5

static GEO geometry(const SCREEN *screen) {
  GEO geo;
  memset(&geo, 0, sizeof geo);

  const int top = screen->area_row + 2;
  const int h = screen->area_h - 3;

  geo.algo = (BOX){top, screen->area_col + 2, DAW_UI_FM_ALGO_W, h < 0 ? 0 : h};
  geo.chips = top + DAW_UI_FM_ALGO_H + 1;
  const int left = geo.algo.col + DAW_UI_FM_ALGO_W + 3;
  int pw = 0;

  if (is_op(screen->fm.target)) {
    const int room = screen->area_col + screen->area_w - left - LABEL_W - 24;
    geo.half = room < DAW_UI_FM_PARTIALS + 3;
    pw = geo.half ? DAW_UI_FM_PARTIALS / 2 : DAW_UI_FM_PARTIALS;
    geo.parts = (BOX){top, screen->area_col + screen->area_w - pw - 1, pw, h};
  }

  const int right =
      pw ? geo.parts.col - 3 : screen->area_col + screen->area_w - 1;
  geo.env = (BOX){top, left + LABEL_W, right - left - LABEL_W, h};
  geo.env.w = geo.env.w < 4 ? 0 : geo.env.w;

  if (h < 2) {
    geo.env.w = geo.parts.w = 0;
  }

  return geo;
}

static int in_box(const BOX *box, int row, int col) {
  return box->w && row >= box->row && row < box->row + box->h &&
         col >= box->col && col < box->col + box->w;
}

/* a row of a graph as a level (0 the bottom, 1 the top) */
static double row_level(const BOX *box, int row) {
  const double value =
      (double)(box->row + box->h - 1 - row) / (box->h > 1 ? box->h - 1 : 1);
  return value < 0.0 ? 0.0 : (value > 1.0 ? 1.0 : value);
}

/* the harmonic under column col */
static int col_partial(const GEO *geo, int col) {
  int h = (col - geo->parts.col) * (geo->half ? 2 : 1) + 1;
  return h < 1 ? 1 : (h > DAW_UI_FM_PARTIALS ? DAW_UI_FM_PARTIALS : h);
}

/* --- drawing ------------------------------------------------------------- */

static const char *const LONG_ALGO[FM_ALGORITHMS] = {
    "D > C > B > A", "C + D > B > A",  "B + (D > C) > A", "B + C + D > A",
    "B > A, D > C",  "D > A, B and C", "C > B > A, D",    "B + C > A, D",
    "B > A, C, D",   "A, B, D > C",    "A, B, C, D"};

static void text_of(const DAW_DEVICE *device, int param, char *buf,
                    size_t cap) {
  daw_param_text(&device->type->params[param], device->params[param], buf, cap);
}

/* the heading: the algorithm, what's picked and its knobs in short */
static void heading(SCREEN *screen, CTUI_COMPOSITOR *comp,
                    const DAW_DEVICE *device) {
  const int algorithm = (int)device->params[FM_ALGORITHM];
  const int target = screen->fm.target;
  char head[320];
  char what[200];

  if (is_op(target)) {
    char w[32];
    char ratio[48];
    char lvl[32];
    char feedback_text[32];

    text_of(device, (int)daw_fm_param(target, FM_P_WAVE), w, sizeof w);
    if (device->params[daw_fm_param(target, FM_P_FIXED)] >= 0.5f) {
      text_of(device, (int)daw_fm_param(target, FM_P_FREQ), ratio,
              sizeof ratio);
    }

    else {
      char co[16];
      char fi[16];

      text_of(device, (int)daw_fm_param(target, FM_P_COARSE), co, sizeof co);
      text_of(device, (int)daw_fm_param(target, FM_P_FINE), fi, sizeof fi);
      snprintf(ratio, sizeof ratio, "ratio %s fine %s", co, fi);
    }

    text_of(device, (int)daw_fm_param(target, FM_P_LEVEL), lvl, sizeof lvl);
    text_of(device, (int)daw_fm_param(target, FM_P_FEEDBACK), feedback_text,
            sizeof feedback_text);
    snprintf(what, sizeof what, "%s: %s  %s  level %s  feedback %s",
             daw_ui_fm_target_name(target), w, ratio, lvl, feedback_text);
  }

  else {
    char amt[32];
    text_of(device, target == DAW_UI_FM_PENV ? FM_PENV_AMOUNT : FM_FILTER_ENV,
            amt, sizeof amt);
    snprintf(what, sizeof what, "%s envelope: %s at its top",
             daw_ui_fm_target_name(target), amt);
  }

  snprintf(head, sizeof head, "Algorithm %d: %s   %s", algorithm + 1,
           LONG_ALGO[algorithm], what);
  daw_screen_fill(screen, comp, screen->area_row, screen->area_col,
                  screen->area_w, " ", &screen->text);
  daw_screen_put_cut(screen, comp, screen->area_row, screen->area_col + 1, head,
                     screen->area_w - 2, &screen->accent);
}

static void algo(SCREEN *screen, CTUI_COMPOSITOR *comp,
                 const DAW_DEVICE *device, const GEO *geo) {
  DAW_UI_FM_ALGO algo;
  daw_ui_fm_algo((int)device->params[FM_ALGORITHM], &algo);

  const int focus = screen->pane == PANE_DEVICES;
  daw_screen_put_cut(screen, comp, screen->area_row + 1, geo->algo.col,
                     "Algorithm", geo->algo.w, &screen->dim);
  const int top =
      geo->algo.row + (DAW_UI_FM_ALGO_H - algo.h); /* bottom-aligned */

  for (int r = 0; r < algo.h && r < geo->algo.h; r++) {
    for (int x = 0; x < DAW_UI_FM_ALGO_W; x++) {
      const char *glyph = algo.glyph[r][x];
      if (!glyph[0]) {
        continue;
      }

      const int op = algo.op[r][x];
      const CTUI_CELL *style = &screen->frame;

      if (op >= 0) {
        const int off = device->params[daw_fm_param(op, FM_P_LEVEL)] <= -60.0f;
        style = op == screen->fm.target
                    ? (focus ? &screen->sel : &screen->accent)
                : off ? &screen->dim
                      : &screen->text;
      }

      else if (r == algo.h - 1) {
        style = &screen->dim;
      }

      daw_screen_put(screen, comp, top + r, geo->algo.col + x, glyph, style);
    }
  }

  /* the voice's envelopes, picked the same way */
  if (geo->chips < screen->area_row + screen->area_h) {
    for (int k = 0; k < 2; k++) {
      const int target = DAW_UI_FM_FENV + k;
      char chip[16];

      snprintf(chip, sizeof chip, "[%s]", daw_ui_fm_target_name(target));
      daw_screen_put(screen, comp, geo->chips, geo->algo.col + k * 9, chip,
                     target == screen->fm.target
                         ? (focus ? &screen->sel : &screen->accent)
                         : &screen->text);
    }
  }
}

/* the corners' names, the ruler's */
static const char *const CORNER[DAW_UI_FM_CORNERS] = {"initial", "peak",
                                                      "sustain", "held", "end"};

static void envelope(SCREEN *screen, CTUI_COMPOSITOR *comp,
                     const DAW_DEVICE *device, const GEO *geo) {
  const BOX *box = &geo->env;
  if (!box->w || box->w * box->h > 16384) {
    return;
  }

  const int target = screen->fm.target;
  DAW_UI_FM_ENV env;
  daw_ui_fm_env(target, &env);

  DAW_UI_FM_SHAPE shape;
  daw_ui_fm_shape(device, target, box->w, &shape);

  /* its title: the corner at the cursor, its level and the time to it */
  const int corner = screen->fm.corner;
  const int lp = daw_ui_fm_corner_level(target, corner);
  const int tp = daw_ui_fm_corner_time(target, corner);
  char title[256];
  char level_text[32] = "0 %";
  char tm[48] = "";
  char loop[32];

  if (lp >= 0) {
    text_of(device, lp, level_text, sizeof level_text);
  }

  if (tp >= 0) {
    char value[24];
    text_of(device, tp, value, sizeof value);
    snprintf(tm, sizeof tm, "  %s %s",
             tp == env.attack ? "attack"
                              : (tp == env.decay ? "decay" : "release"),
             value);
  }

  text_of(device, env.loop, loop, sizeof loop);
  snprintf(title, sizeof title, "%s envelope  ◆ %s %s%s  loop %s",
           daw_ui_fm_target_name(target), CORNER[corner], level_text, tm, loop);
  const int on = screen->pane == PANE_DEVICES && screen->fm.part == 0;

  daw_screen_put_cut(screen, comp, screen->area_row + 1, box->col - LABEL_W,
                     title, box->w + LABEL_W,
                     on ? &screen->accent : &screen->dim);
  daw_screen_put(screen, comp, box->row, box->col - LABEL_W,
                 env.lo < 0 ? "+100" : " 100", &screen->dim);
  daw_screen_put(screen, comp, box->row + box->h - 1, box->col - LABEL_W,
                 env.lo < 0 ? "-100" : "   0", &screen->dim);

  for (int r = 0; r < box->h; r++) {
    daw_screen_fill(screen, comp, box->row + r, box->col, box->w, " ",
                    &screen->text);
  }

  /* the stages' borders dotted */
  for (int q = DAW_UI_FM_PEAK; q < DAW_UI_FM_CORNERS; q++) {
    const int x = (int)shape.x[q];
    for (int r = 0; x < box->w && r < box->h; r++) {
      daw_screen_put(screen, comp, box->row + r, box->col + x, "┊",
                     &screen->frame);
    }
  }

  /* the line: two dots a cell, joined down to the last */
  unsigned char bits[16384];
  memset(bits, 0, (size_t)box->w * (size_t)box->h);
  int prev = -1;
  const int dots = 4 * box->h - 1;

  for (int x = 0; x < 2 * box->w; x++) {
    const double value = daw_ui_fm_shape_at(device, target, &shape, x / 2.0);
    int y = (int)lround((1.0 - value) * dots);
    y = y < 0 ? 0 : (y > dots ? dots : y);
    const int lo = prev < 0 ? y : (prev < y ? prev + 1 : y);
    const int hi = prev < 0 ? y : (prev > y ? prev - 1 : y);

    for (int q = lo; q <= hi; q++) {
      daw_screen_dot(bits, box->w, x, q);
    }

    prev = y;
  }

  for (int r = 0; r < box->h; r++) {
    for (int x = 0; x < box->w; x++) {
      if (bits[r * box->w + x]) {
        char glyph[4];
        daw_screen_braille(glyph, bits[r * box->w + x]);
        daw_screen_put(screen, comp, box->row + r, box->col + x, glyph,
                       &screen->accent);
      }
    }
  }

  /* its corners, the cursor's lit */
  for (int q = 0; q < DAW_UI_FM_CORNERS; q++) {
    const int x = (int)shape.x[q];
    const int row = (int)lround((1.0 - shape.level[q]) * (box->h - 1));

    if (x < box->w) {
      daw_screen_put(screen, comp, box->row + row, box->col + x, "◆",
                     q == corner && on ? &screen->sel : &screen->text);
    }
  }

  /* the ruler: the stages named where they fit, the cursor under its
   * corner */
  const int ruler = box->row + box->h;
  daw_screen_fill(screen, comp, ruler, box->col - LABEL_W, box->w + LABEL_W,
                  " ", &screen->text);
  static const char *const STAGE[] = {"attack", "decay", "sustain", "release"};

  for (int q = 0; q < 4; q++) {
    const int x0 = (int)shape.x[q];
    const int x1 = (int)shape.x[q + 1];
    const int len = (int)strlen(STAGE[q]);

    if (x1 - x0 > len) {
      daw_screen_put(screen, comp, ruler, box->col + x0 + (x1 - x0 - len) / 2,
                     STAGE[q], &screen->dim);
    }
  }

  if ((int)shape.x[corner] < box->w) {
    daw_screen_put(screen, comp, ruler, box->col + (int)shape.x[corner], "▲",
                   on ? &screen->accent : &screen->dim);
  }
}

static void partials(SCREEN *screen, CTUI_COMPOSITOR *comp,
                     const DAW_DEVICE *device, const GEO *geo) {
  const BOX *box = &geo->parts;
  if (!box->w) {
    return;
  }

  const int target = screen->fm.target;
  const int user = daw_ui_fm_user(device, target);
  const int on = screen->pane == PANE_DEVICES && screen->fm.part == 1;
  char title[200];
  char w[32];
  text_of(device, (int)daw_fm_param(target, FM_P_WAVE), w, sizeof w);
  const int h = screen->fm.partial;

  if (user) {
    snprintf(title, sizeof title, "%s partials  user wave  %d: %.2f",
             daw_ui_fm_target_name(target), h,
             (double)daw_ui_fm_partial(device, target, h));
  }

  else {
    snprintf(title, sizeof title, "%s partials  %s's (an edit: user wave)",
             daw_ui_fm_target_name(target), w);
  }

  daw_screen_put_cut(screen, comp, screen->area_row + 1, box->col, title,
                     box->w, on ? &screen->accent : &screen->dim);
  const CTUI_CELL *style = user ? &screen->accent : &screen->dim;
  static const char *const EIGHTH[] = {"",  "▁", "▂", "▃", "▄",
                                       "▅", "▆", "▇", "█"};

  for (int r = 0; r < box->h; r++) {
    daw_screen_fill(screen, comp, box->row + r, box->col, box->w, " ",
                    &screen->text);
  }

  for (int x = 0; x < box->w; x++) {
    if (geo->half) {
      /* two bars a braille cell, four dots a row */
      unsigned char bits[256];
      if (box->h > 256) {
        return;
      }

      memset(bits, 0, (size_t)box->h);
      for (int k = 0; k < 2; k++) {
        const float a = daw_ui_fm_partial(device, target, 2 * x + k + 1);
        const int count = (int)lroundf(a * (float)(4 * box->h));

        for (int q = 0; q < count; q++) {
          daw_screen_dot(bits, 1, k, 4 * box->h - 1 - q);
        }
      }

      for (int r = 0; r < box->h; r++) {
        if (bits[r]) {
          char glyph[4];
          daw_screen_braille(glyph, bits[r]);
          daw_screen_put(screen, comp, box->row + r, box->col + x, glyph,
                         style);
        }
      }

      continue;
    }

    const float a = daw_ui_fm_partial(device, target, x + 1);
    int count = (int)lroundf(a * (float)(8 * box->h));
    const CTUI_CELL *bs = on && x + 1 == h ? &screen->sel : style;

    for (int r = box->h - 1; r >= 0 && count > 0; r--, count -= 8) {
      daw_screen_put(screen, comp, box->row + r, box->col + x,
                     EIGHTH[count > 8 ? 8 : count], bs);
    }
  }

  /* the ruler: every 16th named, the cursor under its bar */
  const int ruler = box->row + box->h;
  daw_screen_fill(screen, comp, ruler, box->col, box->w, " ", &screen->text);
  static const int MARK[] = {1, 16, 32, 48, 64};

  for (int k = 0; k < 5; k++) {
    char text[8];
    snprintf(text, sizeof text, "%d", MARK[k]);
    const int x = (MARK[k] - 1) / (geo->half ? 2 : 1);

    daw_screen_put(screen, comp, ruler,
                   box->col + (x + (int)strlen(text) > box->w
                                   ? box->w - (int)strlen(text)
                                   : x),
                   text, &screen->dim);
  }

  daw_screen_put(screen, comp, ruler, box->col + (h - 1) / (geo->half ? 2 : 1),
                 "▲", on ? &screen->accent : &screen->dim);
}

void daw_screen_fm_view(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  DAW_DEVICE *device = dev(screen);
  if (!device || screen->area_h < 3 || screen->area_w < 20) {
    return;
  }

  const GEO geo = geometry(screen);
  for (int r = 1; r < screen->area_h; r++) {
    daw_screen_fill(screen, comp, screen->area_row + r, screen->area_col,
                    screen->area_w, " ", &screen->text);
  }

  heading(screen, comp, device);
  algo(screen, comp, device, &geo);
  envelope(screen, comp, device, &geo);

  if (is_op(screen->fm.target)) {
    partials(screen, comp, device, &geo);
  }
}

/* --- edits --------------------------------------------------------------- */

static uint64_t drag_key(const SCREEN *screen, const DAW_DEVICE *device) {
  return (device->id * 0x9e3779b97f4a7c15u) ^ (screen->gesture << 1) ^
         0x464d0000u ^ 1;
}

static void pick(SCREEN *screen, int target) {
  if (target < 0 || target >= DAW_UI_FM_TARGETS) {
    return;
  }

  screen->fm.target = target;
  screen->fm.part = is_op(target) ? screen->fm.part : 0;
}

static void set_algo(SCREEN *screen, DAW_DEVICE *device, int algorithm) {
  algorithm = algorithm < 0 ? 0
                            : (algorithm >= FM_ALGORITHMS ? FM_ALGORITHMS - 1
                                                          : algorithm);
  if (algorithm == (int)device->params[FM_ALGORITHM]) {
    return;
  }

  daw_screen_params_begin(screen, device, "FM algorithm", 0);
  device->params[FM_ALGORITHM] = (float)algorithm;
  daw_screen_params_end(screen, device);
}

/* the corner at the cursor moved by the keys: its level by dl (0..1 of
 * the range), its time a knob's step (dir) */
static void nudge(SCREEN *screen, DAW_DEVICE *device, double dl, int dir,
                  int fine) {
  const int target = screen->fm.target;
  const int corner = screen->fm.corner;
  const int lp = daw_ui_fm_corner_level(target, corner);
  const int tp = daw_ui_fm_corner_time(target, corner);

  if ((dl != 0.0 && lp < 0) || (dir && tp < 0)) {
    return;
  }

  daw_screen_params_begin(screen, device, "FM envelope", 0);
  if (dl != 0.0) {
    DAW_UI_FM_ENV env;
    daw_ui_fm_env(target, &env);
    device->params[lp] =
        daw_param_clamp(&device->type->params[lp],
                        device->params[lp] + (float)(dl * (env.hi - env.lo)));
  }

  if (dir) {
    device->params[tp] =
        daw_ui_step(&device->type->params[tp], device->params[tp], dir, fine);
  }

  daw_screen_params_end(screen, device);
}

/* the segment a corner ends (the start: the attack, held: the release) */
static int corner_slope(int target, int idx) {
  DAW_UI_FM_ENV env;
  daw_ui_fm_env(target, &env);
  return idx <= DAW_UI_FM_PEAK      ? env.a_slope
         : idx == DAW_UI_FM_SUSTAIN ? env.d_slope
                                    : env.r_slope;
}

static void bend(SCREEN *screen, DAW_DEVICE *device, int param, float to,
                 uint64_t merge) {
  daw_screen_params_begin(screen, device, "FM envelope slope", merge);
  device->params[param] = daw_param_clamp(&device->type->params[param], to);
  daw_screen_params_end(screen, device);
}

/* partial h to amp (a drag: a line from where it was), the wave made the
 * user one first */
static void paint(SCREEN *screen, DAW_DEVICE *device, int h, float amp,
                  int line, uint64_t merge) {
  const int target = screen->fm.target;
  daw_screen_params_begin(screen, device, "FM partials", merge);
  daw_ui_fm_make_user(device, target);

  if (line) {
    daw_ui_fm_partial_line(device, target, screen->fm.h0, screen->fm.a0, h,
                           amp);
  }

  else {
    daw_ui_fm_partial_set(device, target, h, amp);
  }

  daw_screen_params_end(screen, device);
  screen->fm.h0 = h;
  screen->fm.a0 = amp;
  screen->fm.partial = h;
}

void daw_screen_fm_act(SCREEN *screen, int act, int arg) {
  DAW_DEVICE *device = dev(screen);
  if (!device) {
    return;
  }

  switch (act) {
  case DAW_SCREEN_ACT_FM_ALGO:
    set_algo(screen, device, arg);
    break;
  case DAW_SCREEN_ACT_FM_PICK:
    pick(screen, arg);
    break;
  case DAW_SCREEN_ACT_FM_USER:
  case DAW_SCREEN_ACT_FM_CLEAR:
    if (is_op(screen->fm.target)) {
      daw_screen_params_begin(
          screen, device,
          act == DAW_SCREEN_ACT_FM_USER ? "FM user wave" : "Clear partials", 0);
      daw_ui_fm_make_user(device, screen->fm.target);

      if (act == DAW_SCREEN_ACT_FM_CLEAR) {
        daw_ui_fm_partials_clear(device, screen->fm.target);
      }

      daw_screen_params_end(screen, device);
      screen->fm.part = 1;
    }

    break;
  case DAW_SCREEN_ACT_FM_BACK:
    screen->detail = DETAIL_DEVICES;
    break;
  }
}

/* --- keys ---------------------------------------------------------------- */

static int env_key(SCREEN *screen, DAW_DEVICE *device,
                   const CTUI_KEYPRESS_EVENT_DATA *keypress, int alt, int ctrl,
                   int shift) {
  const int dir =
      keypress->type == CTUI_KEY_RIGHT || keypress->type == CTUI_KEY_UP ? 1
                                                                        : -1;
  switch (keypress->type) {
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
    if (shift) {
      nudge(screen, device, 0.0, dir, alt);
      return 1;
    }

    screen->fm.corner += dir;
    screen->fm.corner = screen->fm.corner < 0 ? 0
                        : screen->fm.corner >= DAW_UI_FM_CORNERS
                            ? DAW_UI_FM_CORNERS - 1
                            : screen->fm.corner;

    if (screen->fm.corner == DAW_UI_FM_END &&
        daw_ui_fm_corner_level(screen->fm.target, DAW_UI_FM_END) < 0 &&
        daw_ui_fm_corner_time(screen->fm.target, DAW_UI_FM_END) < 0) {
      screen->fm.corner = DAW_UI_FM_HELD;
    }

    return 1;
  case CTUI_KEY_HOME:
  case CTUI_KEY_END:
    screen->fm.corner = keypress->type == CTUI_KEY_HOME ? 0 : DAW_UI_FM_END;
    return 1;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    if (ctrl) {
      const int param = corner_slope(screen->fm.target, screen->fm.corner);
      bend(screen, device, param, device->params[param] + dir * 0.1f, 0);
      return 1;
    }

    nudge(screen, device, dir * (alt ? 0.01 : 0.05), 0, 0);
    return 1;
  default:
    return 0;
  }
}

static int partials_key(SCREEN *screen, DAW_DEVICE *device,
                        const CTUI_KEYPRESS_EVENT_DATA *keypress, int alt) {
  const int target = screen->fm.target;
  const int h = screen->fm.partial;

  switch (keypress->type) {
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT: {
    const int count = h + (keypress->type == CTUI_KEY_RIGHT ? 1 : -1);
    screen->fm.partial =
        count < 1 ? 1
                  : (count > DAW_UI_FM_PARTIALS ? DAW_UI_FM_PARTIALS : count);
    return 1;
  }

  case CTUI_KEY_HOME:
  case CTUI_KEY_END:
    screen->fm.partial =
        keypress->type == CTUI_KEY_HOME ? 1 : DAW_UI_FM_PARTIALS;
    return 1;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN: {
    const float step =
        (alt ? 0.01f : 0.05f) * (keypress->type == CTUI_KEY_UP ? 1 : -1);
    paint(screen, device, h, daw_ui_fm_partial(device, target, h) + step, 0, 0);
    return 1;
  }

  case CTUI_KEY_DELETE:
    paint(screen, device, h, 0.0f, 0, 0);
    return 1;
  default:
    return 0;
  }
}

int daw_screen_fm_key(SCREEN *screen,
                      const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  DAW_DEVICE *device = dev(screen);
  if (!device) {
    return 0;
  }

  const int alt = (keypress->mods & CTUI_MOD_ALT) != 0;
  const int ctrl = (keypress->mods & CTUI_MOD_CTRL) != 0;
  const int shift = (keypress->mods & CTUI_MOD_SHIFT) != 0;

  switch (keypress->type) {
  case CTUI_KEY_ESC:
    screen->detail = DETAIL_DEVICES;
    return 1;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    set_algo(screen, device,
             (int)device->params[FM_ALGORITHM] +
                 (keypress->type == CTUI_KEY_PGDN ? 1 : -1));
    return 1;
  case CTUI_KEY_TAB:
    if (is_op(screen->fm.target)) {
      screen->fm.part = !screen->fm.part;
    }

    return 1;
  case CTUI_KEY_BACKTAB:
    return 0; /* back to the devices: the screen's */
  case CTUI_KEY_CHAR:
    if (keypress->ch >= '1' && keypress->ch <= '6' && !screen->keys_on) {
      pick(screen, keypress->ch - '1');
      return 1;
    }

    return 0;
  default:
    break;
  }

  return screen->fm.part ? partials_key(screen, device, keypress, alt)
                         : env_key(screen, device, keypress, alt, ctrl, shift);
}

/* --- the mouse ----------------------------------------------------------- */

int daw_screen_fm_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                        int row, int col) {
  DAW_DEVICE *device = dev(screen);
  if (!device) {
    return 0;
  }

  const GEO geo = geometry(screen);
  const int alt = (mouse->mods & CTUI_MOD_ALT) != 0;
  const int wheel = mouse->action == CTUI_MOUSE_SCROLL_UP ||
                    mouse->action == CTUI_MOUSE_SCROLL_DOWN;
  const int up = mouse->action == CTUI_MOUSE_SCROLL_UP ? 1 : -1;

  screen->pane = PANE_DEVICES;
  if (mouse->action == CTUI_MOUSE_PRESS && mouse->button == 2) {
    daw_screen_fm_menu(screen, mouse->row, mouse->col);
    return 1;
  }

  if (!wheel && (mouse->action != CTUI_MOUSE_PRESS || mouse->button != 0)) {
    return mouse->action == CTUI_MOUSE_PRESS;
  }

  screen->gesture++;
  /* the algorithm: a box picked, the wheel steps it */
  if (col >= geo.algo.col - 1 && col < geo.algo.col + DAW_UI_FM_ALGO_W + 1 &&
      row >= geo.algo.row && row <= geo.chips) {
    if (wheel) {
      set_algo(screen, device, (int)device->params[FM_ALGORITHM] - up);
      return 1;
    }

    DAW_UI_FM_ALGO algo;
    daw_ui_fm_algo((int)device->params[FM_ALGORITHM], &algo);

    const int top = geo.algo.row + (DAW_UI_FM_ALGO_H - algo.h);
    const int at = daw_ui_fm_algo_at(&algo, row - top, col - geo.algo.col);

    if (at >= 0) {
      pick(screen, at);
    }

    else if (row == geo.chips) {
      const int part = (col - geo.algo.col) / 9;
      if (part >= 0 && part < 2 && (col - geo.algo.col) % 9 < 8) {
        pick(screen, DAW_UI_FM_FENV + part);
      }
    }

    return 1;
  }

  if (in_box(&geo.env, row, col)) {
    screen->fm.part = 0;
    DAW_UI_FM_SHAPE shape;
    daw_ui_fm_shape(device, screen->fm.target, geo.env.w, &shape);

    const double x = col - geo.env.col + 0.5;
    const int near = daw_ui_fm_corner_near(&shape, x, 1.5);

    if (wheel) {
      if (near >= 0) {
        screen->fm.corner = near;
        nudge(screen, device, up * 0.05, 0, 0);
      }

      return 1;
    }

    if (alt) {
      const int at = daw_ui_fm_slope_at(screen->fm.target, &shape, x);
      if (at >= 0) {
        screen->fm.drag = 2;
        screen->fm.h0 = at;
        screen->fm.c0 = device->params[at];
        screen->fm.y0 = row;
        ctui_pointer_shape("ns-resize");
      }

      return 1;
    }

    if (near >= 0) {
      screen->fm.corner = near;
      screen->fm.drag = 1;
      ctui_pointer_shape("move");
    }

    return 1;
  }

  if (in_box(&geo.parts, row, col)) {
    screen->fm.part = 1;
    const int h = col_partial(&geo, col);

    if (wheel) {
      paint(screen, device, h,
            daw_ui_fm_partial(device, screen->fm.target, h) + up * 0.05f, 0, 0);
      return 1;
    }

    paint(screen, device, h, (float)row_level(&geo.parts, row), 0,
          drag_key(screen, device));
    screen->fm.drag = 3;
    ctui_pointer_shape("crosshair");

    return 1;
  }

  return !wheel;
}

int daw_screen_fm_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                       int row, int col) {
  DAW_DEVICE *device = dev(screen);
  if (!device || mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0) {
    screen->fm.drag = 0;
    screen->gesture++;
    ctui_pointer_shape("default");

    return 1;
  }

  if (mouse->action != CTUI_MOUSE_MOTION) {
    return 1;
  }

  const GEO geo = geometry(screen);
  switch (screen->fm.drag) {
  case 1: {
    DAW_UI_FM_SHAPE shape;
    daw_ui_fm_shape(device, screen->fm.target, geo.env.w, &shape);
    daw_screen_params_begin(screen, device, "FM envelope",
                            drag_key(screen, device));
    daw_ui_fm_corner_set(device, screen->fm.target, &shape, screen->fm.corner,
                         col - geo.env.col + 0.5, row_level(&geo.env, row));
    daw_screen_params_end(screen, device);

    return 1;
  }

  case 2:
    bend(screen, device, screen->fm.h0,
         screen->fm.c0 + 0.1f * (float)(screen->fm.y0 - row),
         drag_key(screen, device));
    return 1;
  case 3: {
    int part = col < geo.parts.col ? geo.parts.col : col;
    part = part >= geo.parts.col + geo.parts.w ? geo.parts.col + geo.parts.w - 1
                                               : part;
    const int rr = row < geo.parts.row ? geo.parts.row
                   : row >= geo.parts.row + geo.parts.h
                       ? geo.parts.row + geo.parts.h - 1
                       : row;

    paint(screen, device, col_partial(&geo, part),
          (float)row_level(&geo.parts, rr), 1, drag_key(screen, device));
    return 1;
  }

  default:
    return 1;
  }
}

/* --- its menu ------------------------------------------------------------ */

void daw_screen_fm_menu(SCREEN *screen, int row, int col) {
  CTUI_POPMENU_ITEM *algos = screen->menu_sub[0];
  CTUI_POPMENU_ITEM *picks = screen->menu_sub[1];
  static const char *const ALGO_LABEL[FM_ALGORITHMS] = {
      "&1  D > C > B > A", "&2  C + D > B > A", "&3  B + (D > C) > A",
      "&4  B + C + D > A", "&5  B > A, D > C",  "&6  D > A, B and C",
      "&7  C > B > A, D",  "&8  B + C > A, D",  "&9  B > A, C, D",
      "1&0  A, B, D > C",  "11  A, B, C, D"};

  for (int at = 0; at < FM_ALGORITHMS; at++) {
    algos[at] = (CTUI_POPMENU_ITEM){
        .label = ALGO_LABEL[at], .act = DAW_SCREEN_ACT_FM_ALGO, .arg = at};
  }

  static const char *const PICK[DAW_UI_FM_TARGETS] = {
      "Operator &A", "Operator &B",      "Operator &C",
      "Operator &D", "&Filter envelope", "&Pitch envelope"};
  static const char *const KEYS[DAW_UI_FM_TARGETS] = {"1", "2", "3",
                                                      "4", "5", "6"};

  for (int target = 0; target < DAW_UI_FM_TARGETS; target++) {
    picks[target] = (CTUI_POPMENU_ITEM){.label = PICK[target],
                                        .keys = KEYS[target],
                                        .act = DAW_SCREEN_ACT_FM_PICK,
                                        .arg = target};
  }

  CTUI_POPMENU_ITEM *items = screen->menu_items;
  int count = 0;

  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "&Algorithm", .sub = algos, .sub_count = FM_ALGORITHMS};
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "&Show", .sub = picks, .sub_count = DAW_UI_FM_TARGETS};

  if (is_op(screen->fm.target)) {
    items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    items[count++] = (CTUI_POPMENU_ITEM){.label = "&User wave from this one",
                                         .act = DAW_SCREEN_ACT_FM_USER};
    items[count++] = (CTUI_POPMENU_ITEM){.label = "&Clear partials",
                                         .act = DAW_SCREEN_ACT_FM_CLEAR};
  }

  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  items[count++] = (CTUI_POPMENU_ITEM){.label = "&Back to the devices",
                                       .keys = "Esc",
                                       .act = DAW_SCREEN_ACT_FM_BACK};
  daw_screen_menu_show(screen, count, row, col);
}

/* --- the panel's pictures ------------------------------------------------- */

/* an algorithm in two lines of a slot */
static const char *const MINI[FM_ALGORITHMS][2] = {
    {"D→C→B→A", ""}, {"C+D→B→A", ""}, {"B+(D→C)", "  →A"}, {"B+C+D→A", ""},
    {"B→A", "D→C"},  {"D→A,B,C", ""}, {"C→B→A", "D"},      {"B+C→A", "D"},
    {"B→A", "C D"},  {"D→C", "A B"},  {"A B C D", ""}};

void daw_screen_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                        int idx) {
  const DAW_UI_PANEL *ui_panel = &screen->lo.panel[panel];
  const DAW_DEVICE *device = ui_panel->dev;
  const DAW_PICTURE *picture =
      &device->type->pictures[ui_panel->views[idx].pic];

  if (picture->kind == DAW_PICTURE_MONITOR) {
    daw_screen_monitor_picture(screen, comp, panel, idx);
    return;
  }

  if (picture->kind == DAW_PICTURE_BANDS) {
    daw_screen_bands_picture(screen, comp, panel, idx);
    return;
  }

  if (picture->kind == DAW_PICTURE_CURVE) {
    daw_screen_curve_picture(screen, comp, panel, idx);
    return;
  }

  if (picture->kind == DAW_PICTURE_TRANSFER) {
    daw_screen_transfer_picture(screen, comp, panel, idx);
    return;
  }

  if (picture->kind == DAW_PICTURE_BARS) {
    daw_screen_bars_picture(screen, comp, panel, idx);
    return;
  }

  if (picture->kind == DAW_PICTURE_FILTERBANK) {
    daw_screen_fbank_picture(screen, comp, panel, idx);
    return;
  }

  if (picture->kind == DAW_PICTURE_STEPS) {
    daw_screen_steps_picture(screen, comp, panel, idx);
    return;
  }

  if (picture->kind == DAW_PICTURE_RESPONSE) {
    daw_screen_response_picture(screen, comp, panel, idx);
    return;
  }

  if (picture->kind == DAW_PICTURE_WIDTHS) {
    daw_screen_widths_picture(screen, comp, panel, idx);
    return;
  }

  if (picture->kind == DAW_PICTURE_DECAY) {
    daw_screen_decay_picture(screen, comp, panel, idx);
    return;
  }

  if (picture->kind == DAW_PICTURE_TAPS) {
    daw_screen_taps_picture(screen, comp, panel, idx);
    return;
  }

  if (picture->kind == DAW_PICTURE_TRANSIENT) {
    daw_screen_onset_picture(screen, comp, panel, idx);
    return;
  }

  if (picture->kind == DAW_PICTURE_LEVELS) {
    daw_screen_levels_picture(screen, comp, panel, idx);
    return;
  }

  if (picture->kind == DAW_PICTURE_SHAPER) {
    daw_screen_shaper_picture(screen, comp, panel, idx);
    return;
  }

  if (picture->kind == DAW_PICTURE_SAMPLE) {
    /* a convolver's (d12), a granular's */
    if (picture->cols) {
      daw_screen_grain_picture(screen, comp, panel, idx);
    }

    else {
      daw_screen_ir_picture(screen, comp, panel, idx);
    }

    return;
  }

  const int row = ui_panel->views[idx].row;
  const int col = ui_panel->views[idx].col;
  enum { W = DAW_UI_SLOT_W - 1, DOTS = 2 * W, H = 8 };
  const int target = picture->target;
  const int off = device->bypass ||
                  (picture->kind != DAW_PICTURE_ALGORITHM && is_op(target) &&
                   device->params[daw_fm_param(target, FM_P_LEVEL)] <= -60.0f);
  const CTUI_CELL *style = off ? &screen->dim : &screen->text;
  const CTUI_CELL *line = off ? &screen->dim : &screen->accent;
  char name[32];
  char what[32];

  if (picture->kind == DAW_PICTURE_ALGORITHM) {
    const int algorithm = (int)device->params[FM_ALGORITHM];
    snprintf(name, sizeof name, "Algo %d", algorithm + 1);
    daw_screen_area_text(screen, comp, row, col, name, W, style, 0);
    daw_screen_area_text(screen, comp, row + 1, col, MINI[algorithm][0], W,
                         line, 0);
    daw_screen_area_text(screen, comp, row + 2, col, MINI[algorithm][1], W,
                         line, 0);
    daw_screen_area_text(screen, comp, row + 3, col, "▸ view", W, &screen->dim,
                         0);

    return;
  }

  float y[DOTS];
  if (picture->kind == DAW_PICTURE_WAVE) {
    daw_ui_fm_wave(device, target, y, DOTS);
    snprintf(name, sizeof name, "Wave");
    text_of(device, (int)daw_fm_param(target, FM_P_WAVE), what, sizeof what);
  }

  else {
    DAW_UI_FM_SHAPE shape;
    daw_ui_fm_shape(device, target, DOTS, &shape);

    for (int x = 0; x < DOTS; x++) {
      y[x] = (float)(2.0 * daw_ui_fm_shape_at(device, target, &shape, x) - 1.0);
    }

    DAW_UI_FM_ENV env;
    daw_ui_fm_env(target, &env);
    snprintf(name, sizeof name, "Env");
    text_of(device, env.loop, what, sizeof what);
  }

  daw_screen_area_text(screen, comp, row, col, name, W, style, 0);
  unsigned char bits[W * 2];
  memset(bits, 0, sizeof bits);
  int prev = -1;

  for (int x = 0; x < DOTS; x++) {
    int dy = (int)lround((1.0 - y[x]) / 2.0 * (H - 1));
    dy = dy < 0 ? 0 : (dy > H - 1 ? H - 1 : dy);
    const int lo = prev < 0 ? dy : (prev < dy ? prev + 1 : dy);
    const int hi = prev < 0 ? dy : (prev > dy ? prev - 1 : dy);

    for (int q = lo; q <= hi; q++) {
      daw_screen_dot(bits, W, x, q);
    }

    prev = dy;
  }

  for (int r = 0; r < 2; r++) {
    for (int x = 0; x < W; x++) {
      char glyph[4];
      daw_screen_braille(glyph, bits[r * W + x]);
      daw_screen_area_text(screen, comp, row + 1 + r, col + x,
                           bits[r * W + x] ? glyph : " ", 1, line, 0);
    }
  }

  daw_screen_area_text(screen, comp, row + 3, col, what, W, &screen->dim, 1);
}

void daw_screen_picture_open(SCREEN *screen, int panel, int pic) {
  const DAW_DEVICE *device = screen->lo.panel[panel].dev;
  if (!device || pic < 0 || pic >= (int)device->type->n_pictures) {
    return;
  }

  const DAW_PICTURE *picture = &device->type->pictures[pic];
  if (picture->kind == DAW_PICTURE_MONITOR) {
    daw_screen_monitor_click(screen, device);
    return;
  }

  if (picture->kind == DAW_PICTURE_BANDS ||
      picture->kind == DAW_PICTURE_CURVE ||
      picture->kind == DAW_PICTURE_TRANSFER ||
      picture->kind == DAW_PICTURE_BARS ||
      picture->kind == DAW_PICTURE_FILTERBANK ||
      picture->kind == DAW_PICTURE_SHAPER ||
      picture->kind == DAW_PICTURE_LEVELS ||
      picture->kind == DAW_PICTURE_TRANSIENT ||
      picture->kind == DAW_PICTURE_TAPS || picture->kind == DAW_PICTURE_DECAY ||
      picture->kind == DAW_PICTURE_WIDTHS ||
      picture->kind == DAW_PICTURE_RESPONSE ||
      picture->kind == DAW_PICTURE_STEPS) {
    return; /* (its handles take the clicks) */
  }

  if (picture->kind == DAW_PICTURE_SAMPLE) {
    if (picture->cols) {
      daw_screen_grain_browse(screen, device);
    }

    else {
      daw_screen_ir_browse(screen, device);
    }

    return;
  }

  daw_screen_fm_open(screen, device,
                     picture->kind == DAW_PICTURE_ALGORITHM ? -1
                                                            : picture->target,
                     picture->kind == DAW_PICTURE_WAVE);
}
