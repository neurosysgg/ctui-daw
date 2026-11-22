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
static DAW_DEVICE *dev(const SCREEN *s) {
  for (int i = 0; i < s->lo.n_panels; i++) {
    DAW_DEVICE *d = s->lo.panel[i].dev;
    if (d && d->id == s->fm.dev && daw_ui_fm_is(d)) {
      return d;
    }
  }
  return NULL;
}

static int is_op(int target) { return target >= 0 && target < FM_OPS; }

void daw_screen_fm_open(SCREEN *s, const DAW_DEVICE *d, int target, int part) {
  if (!daw_ui_fm_is(d)) {
    return;
  }
  if (s->fm.dev != d->id) {
    s->fm.target = 0;
    s->fm.corner = DAW_UI_FM_PEAK;
    s->fm.partial = 1;
  }
  s->fm.dev = d->id;
  s->fm.target = target >= 0 ? target : s->fm.target;
  s->fm.part = is_op(s->fm.target) ? part : 0;
  s->fm.partial = s->fm.partial < 1 ? 1 : s->fm.partial;
  s->fm.drag = 0;
  s->detail = DETAIL_FM;
  s->pane = PANE_DEVICES;
  snprintf(s->msg, sizeof s->msg,
           "FM: click a box (or 1-6) to pick, drag an envelope's corners "
           "(alt: bend), paint the partials; PgUp PgDn the algorithm; Esc "
           "back.");
}

void daw_screen_fm_open_focused(SCREEN *s) {
  DAW_DEVICE *d = daw_screen_focused(s);
  const int t = d ? daw_ui_fm_target_of(d, s->lo.slot[s->focus].param) : -1;
  daw_screen_fm_open(s, d, t, 0);
}

void daw_screen_fm_check(SCREEN *s) {
  if (s->detail == DETAIL_FM && !dev(s)) {
    s->detail = DETAIL_DEVICES; /* its device gone, or another track's */
    s->fm.drag = 0;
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

static GEO geometry(const SCREEN *s) {
  GEO g;
  memset(&g, 0, sizeof g);
  const int top = s->area_row + 2, h = s->area_h - 3;
  g.algo = (BOX){top, s->area_col + 2, DAW_UI_FM_ALGO_W, h < 0 ? 0 : h};
  g.chips = top + DAW_UI_FM_ALGO_H + 1;
  const int left = g.algo.col + DAW_UI_FM_ALGO_W + 3;
  int pw = 0;
  if (is_op(s->fm.target)) {
    const int room = s->area_col + s->area_w - left - LABEL_W - 24;
    g.half = room < DAW_UI_FM_PARTIALS + 3;
    pw = g.half ? DAW_UI_FM_PARTIALS / 2 : DAW_UI_FM_PARTIALS;
    g.parts = (BOX){top, s->area_col + s->area_w - pw - 1, pw, h};
  }
  const int right = pw ? g.parts.col - 3 : s->area_col + s->area_w - 1;
  g.env = (BOX){top, left + LABEL_W, right - left - LABEL_W, h};
  g.env.w = g.env.w < 4 ? 0 : g.env.w;
  if (h < 2) {
    g.env.w = g.parts.w = 0;
  }
  return g;
}

static int in_box(const BOX *b, int r, int col) {
  return b->w && r >= b->row && r < b->row + b->h && col >= b->col &&
         col < b->col + b->w;
}

/* a row of a graph as a level (0 the bottom, 1 the top) */
static double row_level(const BOX *b, int r) {
  const double v = (double)(b->row + b->h - 1 - r) / (b->h > 1 ? b->h - 1 : 1);
  return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

/* the harmonic under column col */
static int col_partial(const GEO *g, int col) {
  int h = (col - g->parts.col) * (g->half ? 2 : 1) + 1;
  return h < 1 ? 1 : (h > DAW_UI_FM_PARTIALS ? DAW_UI_FM_PARTIALS : h);
}

/* --- drawing ------------------------------------------------------------- */

static const char *const LONG_ALGO[FM_ALGORITHMS] = {
    "D > C > B > A", "C + D > B > A",  "B + (D > C) > A", "B + C + D > A",
    "B > A, D > C",  "D > A, B and C", "C > B > A, D",    "B + C > A, D",
    "B > A, C, D",   "A, B, D > C",    "A, B, C, D"};

static void text_of(const DAW_DEVICE *d, int p, char *buf, size_t cap) {
  daw_param_text(&d->type->params[p], d->params[p], buf, cap);
}

/* the heading: the algorithm, what's picked and its knobs in short */
static void heading(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_DEVICE *d) {
  const int a = (int)d->params[FM_ALGORITHM], t = s->fm.target;
  char head[320], what[200];
  if (is_op(t)) {
    char w[32], ratio[48], lvl[32], fb[32];
    text_of(d, (int)daw_fm_param(t, FM_P_WAVE), w, sizeof w);
    if (d->params[daw_fm_param(t, FM_P_FIXED)] >= 0.5f) {
      text_of(d, (int)daw_fm_param(t, FM_P_FREQ), ratio, sizeof ratio);
    } else {
      char co[16], fi[16];
      text_of(d, (int)daw_fm_param(t, FM_P_COARSE), co, sizeof co);
      text_of(d, (int)daw_fm_param(t, FM_P_FINE), fi, sizeof fi);
      snprintf(ratio, sizeof ratio, "ratio %s fine %s", co, fi);
    }
    text_of(d, (int)daw_fm_param(t, FM_P_LEVEL), lvl, sizeof lvl);
    text_of(d, (int)daw_fm_param(t, FM_P_FEEDBACK), fb, sizeof fb);
    snprintf(what, sizeof what, "%s: %s  %s  level %s  feedback %s",
             daw_ui_fm_target_name(t), w, ratio, lvl, fb);
  } else {
    char amt[32];
    text_of(d, t == DAW_UI_FM_PENV ? FM_PENV_AMOUNT : FM_FILTER_ENV, amt,
            sizeof amt);
    snprintf(what, sizeof what, "%s envelope: %s at its top",
             daw_ui_fm_target_name(t), amt);
  }
  snprintf(head, sizeof head, "Algorithm %d: %s   %s", a + 1, LONG_ALGO[a],
           what);
  daw_screen_fill(s, c, s->area_row, s->area_col, s->area_w, " ", &s->text);
  daw_screen_put_cut(s, c, s->area_row, s->area_col + 1, head, s->area_w - 2,
                     &s->accent);
}

static void algo(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_DEVICE *d,
                 const GEO *g) {
  DAW_UI_FM_ALGO al;
  daw_ui_fm_algo((int)d->params[FM_ALGORITHM], &al);
  const int focus = s->pane == PANE_DEVICES;
  daw_screen_put_cut(s, c, s->area_row + 1, g->algo.col, "Algorithm", g->algo.w,
                     &s->dim);
  const int top = g->algo.row + (DAW_UI_FM_ALGO_H - al.h); /* bottom-aligned */
  for (int r = 0; r < al.h && r < g->algo.h; r++) {
    for (int x = 0; x < DAW_UI_FM_ALGO_W; x++) {
      const char *gl = al.glyph[r][x];
      if (!gl[0]) {
        continue;
      }
      const int op = al.op[r][x];
      const CTUI_CELL *st = &s->frame;
      if (op >= 0) {
        const int off = d->params[daw_fm_param(op, FM_P_LEVEL)] <= -60.0f;
        st = op == s->fm.target ? (focus ? &s->sel : &s->accent)
             : off              ? &s->dim
                                : &s->text;
      } else if (r == al.h - 1) {
        st = &s->dim;
      }
      daw_screen_put(s, c, top + r, g->algo.col + x, gl, st);
    }
  }
  /* the voice's envelopes, picked the same way */
  if (g->chips < s->area_row + s->area_h) {
    for (int k = 0; k < 2; k++) {
      const int t = DAW_UI_FM_FENV + k;
      char chip[16];
      snprintf(chip, sizeof chip, "[%s]", daw_ui_fm_target_name(t));
      daw_screen_put(s, c, g->chips, g->algo.col + k * 9, chip,
                     t == s->fm.target ? (focus ? &s->sel : &s->accent)
                                       : &s->text);
    }
  }
}

/* the corners' names, the ruler's */
static const char *const CORNER[DAW_UI_FM_CORNERS] = {"initial", "peak",
                                                      "sustain", "held", "end"};

static void envelope(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_DEVICE *d,
                     const GEO *g) {
  const BOX *b = &g->env;
  if (!b->w || b->w * b->h > 16384) {
    return;
  }
  const int t = s->fm.target;
  DAW_UI_FM_ENV e;
  daw_ui_fm_env(t, &e);
  DAW_UI_FM_SHAPE sh;
  daw_ui_fm_shape(d, t, b->w, &sh);
  /* its title: the corner at the cursor, its level and the time to it */
  const int k = s->fm.corner, lp = daw_ui_fm_corner_level(t, k),
            tp = daw_ui_fm_corner_time(t, k);
  char title[256], lv[32] = "0 %", tm[48] = "", loop[32];
  if (lp >= 0) {
    text_of(d, lp, lv, sizeof lv);
  }
  if (tp >= 0) {
    char v[24];
    text_of(d, tp, v, sizeof v);
    snprintf(tm, sizeof tm, "  %s %s",
             tp == e.attack ? "attack" : (tp == e.decay ? "decay" : "release"),
             v);
  }
  text_of(d, e.loop, loop, sizeof loop);
  snprintf(title, sizeof title, "%s envelope  ◆ %s %s%s  loop %s",
           daw_ui_fm_target_name(t), CORNER[k], lv, tm, loop);
  const int on = s->pane == PANE_DEVICES && s->fm.part == 0;
  daw_screen_put_cut(s, c, s->area_row + 1, b->col - LABEL_W, title,
                     b->w + LABEL_W, on ? &s->accent : &s->dim);
  daw_screen_put(s, c, b->row, b->col - LABEL_W, e.lo < 0 ? "+100" : " 100",
                 &s->dim);
  daw_screen_put(s, c, b->row + b->h - 1, b->col - LABEL_W,
                 e.lo < 0 ? "-100" : "   0", &s->dim);
  for (int r = 0; r < b->h; r++) {
    daw_screen_fill(s, c, b->row + r, b->col, b->w, " ", &s->text);
  }
  /* the stages' borders dotted */
  for (int q = DAW_UI_FM_PEAK; q < DAW_UI_FM_CORNERS; q++) {
    const int x = (int)sh.x[q];
    for (int r = 0; x < b->w && r < b->h; r++) {
      daw_screen_put(s, c, b->row + r, b->col + x, "┊", &s->frame);
    }
  }
  /* the line: two dots a cell, joined down to the last */
  unsigned char bits[16384];
  memset(bits, 0, (size_t)b->w * (size_t)b->h);
  int prev = -1;
  const int dots = 4 * b->h - 1;
  for (int x = 0; x < 2 * b->w; x++) {
    const double v = daw_ui_fm_shape_at(d, t, &sh, x / 2.0);
    int y = (int)lround((1.0 - v) * dots);
    y = y < 0 ? 0 : (y > dots ? dots : y);
    const int lo = prev < 0 ? y : (prev < y ? prev + 1 : y);
    const int hi = prev < 0 ? y : (prev > y ? prev - 1 : y);
    for (int q = lo; q <= hi; q++) {
      daw_screen_dot(bits, b->w, x, q);
    }
    prev = y;
  }
  for (int r = 0; r < b->h; r++) {
    for (int x = 0; x < b->w; x++) {
      if (bits[r * b->w + x]) {
        char u[4];
        daw_screen_braille(u, bits[r * b->w + x]);
        daw_screen_put(s, c, b->row + r, b->col + x, u, &s->accent);
      }
    }
  }
  /* its corners, the cursor's lit */
  for (int q = 0; q < DAW_UI_FM_CORNERS; q++) {
    const int x = (int)sh.x[q];
    const int r = (int)lround((1.0 - sh.level[q]) * (b->h - 1));
    if (x < b->w) {
      daw_screen_put(s, c, b->row + r, b->col + x, "◆",
                     q == k && on ? &s->sel : &s->text);
    }
  }
  /* the ruler: the stages named where they fit, the cursor under its
   * corner */
  const int ruler = b->row + b->h;
  daw_screen_fill(s, c, ruler, b->col - LABEL_W, b->w + LABEL_W, " ", &s->text);
  static const char *const STAGE[] = {"attack", "decay", "sustain", "release"};
  for (int q = 0; q < 4; q++) {
    const int x0 = (int)sh.x[q], x1 = (int)sh.x[q + 1];
    const int n = (int)strlen(STAGE[q]);
    if (x1 - x0 > n) {
      daw_screen_put(s, c, ruler, b->col + x0 + (x1 - x0 - n) / 2, STAGE[q],
                     &s->dim);
    }
  }
  if ((int)sh.x[k] < b->w) {
    daw_screen_put(s, c, ruler, b->col + (int)sh.x[k], "▲",
                   on ? &s->accent : &s->dim);
  }
}

static void partials(SCREEN *s, CTUI_COMPOSITOR *c, const DAW_DEVICE *d,
                     const GEO *g) {
  const BOX *b = &g->parts;
  if (!b->w) {
    return;
  }
  const int op = s->fm.target, user = daw_ui_fm_user(d, op);
  const int on = s->pane == PANE_DEVICES && s->fm.part == 1;
  char title[200], w[32];
  text_of(d, (int)daw_fm_param(op, FM_P_WAVE), w, sizeof w);
  const int h = s->fm.partial;
  if (user) {
    snprintf(title, sizeof title, "%s partials  user wave  %d: %.2f",
             daw_ui_fm_target_name(op), h, (double)daw_ui_fm_partial(d, op, h));
  } else {
    snprintf(title, sizeof title, "%s partials  %s's (an edit: user wave)",
             daw_ui_fm_target_name(op), w);
  }
  daw_screen_put_cut(s, c, s->area_row + 1, b->col, title, b->w,
                     on ? &s->accent : &s->dim);
  const CTUI_CELL *st = user ? &s->accent : &s->dim;
  static const char *const EIGHTH[] = {"",  "▁", "▂", "▃", "▄",
                                       "▅", "▆", "▇", "█"};
  for (int r = 0; r < b->h; r++) {
    daw_screen_fill(s, c, b->row + r, b->col, b->w, " ", &s->text);
  }
  for (int x = 0; x < b->w; x++) {
    if (g->half) {
      /* two bars a braille cell, four dots a row */
      unsigned char bits[256];
      if (b->h > 256) {
        return;
      }
      memset(bits, 0, (size_t)b->h);
      for (int k = 0; k < 2; k++) {
        const float a = daw_ui_fm_partial(d, op, 2 * x + k + 1);
        const int n = (int)lroundf(a * (float)(4 * b->h));
        for (int q = 0; q < n; q++) {
          daw_screen_dot(bits, 1, k, 4 * b->h - 1 - q);
        }
      }
      for (int r = 0; r < b->h; r++) {
        if (bits[r]) {
          char u[4];
          daw_screen_braille(u, bits[r]);
          daw_screen_put(s, c, b->row + r, b->col + x, u, st);
        }
      }
      continue;
    }
    const float a = daw_ui_fm_partial(d, op, x + 1);
    int n = (int)lroundf(a * (float)(8 * b->h));
    const CTUI_CELL *bs = on && x + 1 == h ? &s->sel : st;
    for (int r = b->h - 1; r >= 0 && n > 0; r--, n -= 8) {
      daw_screen_put(s, c, b->row + r, b->col + x, EIGHTH[n > 8 ? 8 : n], bs);
    }
  }
  /* the ruler: every 16th named, the cursor under its bar */
  const int ruler = b->row + b->h;
  daw_screen_fill(s, c, ruler, b->col, b->w, " ", &s->text);
  static const int MARK[] = {1, 16, 32, 48, 64};
  for (int k = 0; k < 5; k++) {
    char m[8];
    snprintf(m, sizeof m, "%d", MARK[k]);
    const int x = (MARK[k] - 1) / (g->half ? 2 : 1);
    daw_screen_put(s, c, ruler,
                   b->col +
                       (x + (int)strlen(m) > b->w ? b->w - (int)strlen(m) : x),
                   m, &s->dim);
  }
  daw_screen_put(s, c, ruler, b->col + (h - 1) / (g->half ? 2 : 1), "▲",
                 on ? &s->accent : &s->dim);
}

void daw_screen_fm_view(SCREEN *s, CTUI_COMPOSITOR *c) {
  DAW_DEVICE *d = dev(s);
  if (!d || s->area_h < 3 || s->area_w < 20) {
    return;
  }
  const GEO g = geometry(s);
  for (int r = 1; r < s->area_h; r++) {
    daw_screen_fill(s, c, s->area_row + r, s->area_col, s->area_w, " ",
                    &s->text);
  }
  heading(s, c, d);
  algo(s, c, d, &g);
  envelope(s, c, d, &g);
  if (is_op(s->fm.target)) {
    partials(s, c, d, &g);
  }
}

/* --- edits --------------------------------------------------------------- */

static uint64_t drag_key(const SCREEN *s, const DAW_DEVICE *d) {
  return (d->id * 0x9e3779b97f4a7c15u) ^ (s->gesture << 1) ^ 0x464d0000u ^ 1;
}

static void pick(SCREEN *s, int target) {
  if (target < 0 || target >= DAW_UI_FM_TARGETS) {
    return;
  }
  s->fm.target = target;
  s->fm.part = is_op(target) ? s->fm.part : 0;
}

static void set_algo(SCREEN *s, DAW_DEVICE *d, int a) {
  a = a < 0 ? 0 : (a >= FM_ALGORITHMS ? FM_ALGORITHMS - 1 : a);
  if (a == (int)d->params[FM_ALGORITHM]) {
    return;
  }
  daw_screen_params_begin(s, d, "FM algorithm", 0);
  d->params[FM_ALGORITHM] = (float)a;
  daw_screen_params_end(s, d);
}

/* the corner at the cursor moved by the keys: its level by dl (0..1 of
 * the range), its time a knob's step (dir) */
static void nudge(SCREEN *s, DAW_DEVICE *d, double dl, int dir, int fine) {
  const int t = s->fm.target, k = s->fm.corner;
  const int lp = daw_ui_fm_corner_level(t, k), tp = daw_ui_fm_corner_time(t, k);
  if ((dl != 0.0 && lp < 0) || (dir && tp < 0)) {
    return;
  }
  daw_screen_params_begin(s, d, "FM envelope", 0);
  if (dl != 0.0) {
    DAW_UI_FM_ENV e;
    daw_ui_fm_env(t, &e);
    d->params[lp] = daw_param_clamp(
        &d->type->params[lp], d->params[lp] + (float)(dl * (e.hi - e.lo)));
  }
  if (dir) {
    d->params[tp] = daw_ui_step(&d->type->params[tp], d->params[tp], dir, fine);
  }
  daw_screen_params_end(s, d);
}

/* the segment a corner ends (the start: the attack, held: the release) */
static int corner_slope(int target, int k) {
  DAW_UI_FM_ENV e;
  daw_ui_fm_env(target, &e);
  return k <= DAW_UI_FM_PEAK      ? e.a_slope
         : k == DAW_UI_FM_SUSTAIN ? e.d_slope
                                  : e.r_slope;
}

static void bend(SCREEN *s, DAW_DEVICE *d, int p, float to, uint64_t merge) {
  daw_screen_params_begin(s, d, "FM envelope slope", merge);
  d->params[p] = daw_param_clamp(&d->type->params[p], to);
  daw_screen_params_end(s, d);
}

/* partial h to amp (a drag: a line from where it was), the wave made the
 * user one first */
static void paint(SCREEN *s, DAW_DEVICE *d, int h, float amp, int line,
                  uint64_t merge) {
  const int op = s->fm.target;
  daw_screen_params_begin(s, d, "FM partials", merge);
  daw_ui_fm_make_user(d, op);
  if (line) {
    daw_ui_fm_partial_line(d, op, s->fm.h0, s->fm.a0, h, amp);
  } else {
    daw_ui_fm_partial_set(d, op, h, amp);
  }
  daw_screen_params_end(s, d);
  s->fm.h0 = h;
  s->fm.a0 = amp;
  s->fm.partial = h;
}

void daw_screen_fm_act(SCREEN *s, int act, int arg) {
  DAW_DEVICE *d = dev(s);
  if (!d) {
    return;
  }
  switch (act) {
  case DAW_SCREEN_ACT_FM_ALGO:
    set_algo(s, d, arg);
    break;
  case DAW_SCREEN_ACT_FM_PICK:
    pick(s, arg);
    break;
  case DAW_SCREEN_ACT_FM_USER:
  case DAW_SCREEN_ACT_FM_CLEAR:
    if (is_op(s->fm.target)) {
      daw_screen_params_begin(
          s, d,
          act == DAW_SCREEN_ACT_FM_USER ? "FM user wave" : "Clear partials", 0);
      daw_ui_fm_make_user(d, s->fm.target);
      if (act == DAW_SCREEN_ACT_FM_CLEAR) {
        daw_ui_fm_partials_clear(d, s->fm.target);
      }
      daw_screen_params_end(s, d);
      s->fm.part = 1;
    }
    break;
  case DAW_SCREEN_ACT_FM_BACK:
    s->detail = DETAIL_DEVICES;
    break;
  }
}

/* --- keys ---------------------------------------------------------------- */

static int env_key(SCREEN *s, DAW_DEVICE *d, const CTUI_KEYPRESS_EVENT_DATA *k,
                   int alt, int ctrl, int shift) {
  const int dir = k->type == CTUI_KEY_RIGHT || k->type == CTUI_KEY_UP ? 1 : -1;
  switch (k->type) {
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT:
    if (shift) {
      nudge(s, d, 0.0, dir, alt);
      return 1;
    }
    s->fm.corner += dir;
    s->fm.corner = s->fm.corner < 0                    ? 0
                   : s->fm.corner >= DAW_UI_FM_CORNERS ? DAW_UI_FM_CORNERS - 1
                                                       : s->fm.corner;
    if (s->fm.corner == DAW_UI_FM_END &&
        daw_ui_fm_corner_level(s->fm.target, DAW_UI_FM_END) < 0 &&
        daw_ui_fm_corner_time(s->fm.target, DAW_UI_FM_END) < 0) {
      s->fm.corner = DAW_UI_FM_HELD;
    }
    return 1;
  case CTUI_KEY_HOME:
  case CTUI_KEY_END:
    s->fm.corner = k->type == CTUI_KEY_HOME ? 0 : DAW_UI_FM_END;
    return 1;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    if (ctrl) {
      const int p = corner_slope(s->fm.target, s->fm.corner);
      bend(s, d, p, d->params[p] + dir * 0.1f, 0);
      return 1;
    }
    nudge(s, d, dir * (alt ? 0.01 : 0.05), 0, 0);
    return 1;
  default:
    return 0;
  }
}

static int partials_key(SCREEN *s, DAW_DEVICE *d,
                        const CTUI_KEYPRESS_EVENT_DATA *k, int alt) {
  const int op = s->fm.target, h = s->fm.partial;
  switch (k->type) {
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT: {
    const int n = h + (k->type == CTUI_KEY_RIGHT ? 1 : -1);
    s->fm.partial =
        n < 1 ? 1 : (n > DAW_UI_FM_PARTIALS ? DAW_UI_FM_PARTIALS : n);
    return 1;
  }
  case CTUI_KEY_HOME:
  case CTUI_KEY_END:
    s->fm.partial = k->type == CTUI_KEY_HOME ? 1 : DAW_UI_FM_PARTIALS;
    return 1;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN: {
    const float step =
        (alt ? 0.01f : 0.05f) * (k->type == CTUI_KEY_UP ? 1 : -1);
    paint(s, d, h, daw_ui_fm_partial(d, op, h) + step, 0, 0);
    return 1;
  }
  case CTUI_KEY_DELETE:
    paint(s, d, h, 0.0f, 0, 0);
    return 1;
  default:
    return 0;
  }
}

int daw_screen_fm_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  DAW_DEVICE *d = dev(s);
  if (!d) {
    return 0;
  }
  const int alt = (k->mods & CTUI_MOD_ALT) != 0,
            ctrl = (k->mods & CTUI_MOD_CTRL) != 0,
            shift = (k->mods & CTUI_MOD_SHIFT) != 0;
  switch (k->type) {
  case CTUI_KEY_ESC:
    s->detail = DETAIL_DEVICES;
    return 1;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    set_algo(s, d,
             (int)d->params[FM_ALGORITHM] +
                 (k->type == CTUI_KEY_PGDN ? 1 : -1));
    return 1;
  case CTUI_KEY_TAB:
    if (is_op(s->fm.target)) {
      s->fm.part = !s->fm.part;
    }
    return 1;
  case CTUI_KEY_BACKTAB:
    return 0; /* back to the devices: the screen's */
  case CTUI_KEY_CHAR:
    if (k->ch >= '1' && k->ch <= '6' && !s->keys_on) {
      pick(s, k->ch - '1');
      return 1;
    }
    return 0;
  default:
    break;
  }
  return s->fm.part ? partials_key(s, d, k, alt)
                    : env_key(s, d, k, alt, ctrl, shift);
}

/* --- the mouse ----------------------------------------------------------- */

int daw_screen_fm_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                        int col) {
  DAW_DEVICE *d = dev(s);
  if (!d) {
    return 0;
  }
  const GEO g = geometry(s);
  const int alt = (m->mods & CTUI_MOD_ALT) != 0;
  const int wheel =
      m->action == CTUI_MOUSE_SCROLL_UP || m->action == CTUI_MOUSE_SCROLL_DOWN;
  const int up = m->action == CTUI_MOUSE_SCROLL_UP ? 1 : -1;
  s->pane = PANE_DEVICES;
  if (m->action == CTUI_MOUSE_PRESS && m->button == 2) {
    daw_screen_fm_menu(s, m->row, m->col);
    return 1;
  }
  if (!wheel && (m->action != CTUI_MOUSE_PRESS || m->button != 0)) {
    return m->action == CTUI_MOUSE_PRESS;
  }
  s->gesture++;
  /* the algorithm: a box picked, the wheel steps it */
  if (col >= g.algo.col - 1 && col < g.algo.col + DAW_UI_FM_ALGO_W + 1 &&
      r >= g.algo.row && r <= g.chips) {
    if (wheel) {
      set_algo(s, d, (int)d->params[FM_ALGORITHM] - up);
      return 1;
    }
    DAW_UI_FM_ALGO al;
    daw_ui_fm_algo((int)d->params[FM_ALGORITHM], &al);
    const int top = g.algo.row + (DAW_UI_FM_ALGO_H - al.h);
    const int op = daw_ui_fm_algo_at(&al, r - top, col - g.algo.col);
    if (op >= 0) {
      pick(s, op);
    } else if (r == g.chips) {
      const int k = (col - g.algo.col) / 9;
      if (k >= 0 && k < 2 && (col - g.algo.col) % 9 < 8) {
        pick(s, DAW_UI_FM_FENV + k);
      }
    }
    return 1;
  }
  if (in_box(&g.env, r, col)) {
    s->fm.part = 0;
    DAW_UI_FM_SHAPE sh;
    daw_ui_fm_shape(d, s->fm.target, g.env.w, &sh);
    const double x = col - g.env.col + 0.5;
    const int near = daw_ui_fm_corner_near(&sh, x, 1.5);
    if (wheel) {
      if (near >= 0) {
        s->fm.corner = near;
        nudge(s, d, up * 0.05, 0, 0);
      }
      return 1;
    }
    if (alt) {
      const int p = daw_ui_fm_slope_at(s->fm.target, &sh, x);
      if (p >= 0) {
        s->fm.drag = 2;
        s->fm.h0 = p;
        s->fm.c0 = d->params[p];
        s->fm.y0 = r;
        ctui_pointer_shape("ns-resize");
      }
      return 1;
    }
    if (near >= 0) {
      s->fm.corner = near;
      s->fm.drag = 1;
      ctui_pointer_shape("move");
    }
    return 1;
  }
  if (in_box(&g.parts, r, col)) {
    s->fm.part = 1;
    const int h = col_partial(&g, col);
    if (wheel) {
      paint(s, d, h, daw_ui_fm_partial(d, s->fm.target, h) + up * 0.05f, 0, 0);
      return 1;
    }
    paint(s, d, h, (float)row_level(&g.parts, r), 0, drag_key(s, d));
    s->fm.drag = 3;
    ctui_pointer_shape("crosshair");
    return 1;
  }
  return !wheel;
}

int daw_screen_fm_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                       int col) {
  DAW_DEVICE *d = dev(s);
  if (!d || m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
    s->fm.drag = 0;
    s->gesture++;
    ctui_pointer_shape("default");
    return 1;
  }
  if (m->action != CTUI_MOUSE_MOTION) {
    return 1;
  }
  const GEO g = geometry(s);
  switch (s->fm.drag) {
  case 1: {
    DAW_UI_FM_SHAPE sh;
    daw_ui_fm_shape(d, s->fm.target, g.env.w, &sh);
    daw_screen_params_begin(s, d, "FM envelope", drag_key(s, d));
    daw_ui_fm_corner_set(d, s->fm.target, &sh, s->fm.corner,
                         col - g.env.col + 0.5, row_level(&g.env, r));
    daw_screen_params_end(s, d);
    return 1;
  }
  case 2:
    bend(s, d, s->fm.h0, s->fm.c0 + 0.1f * (float)(s->fm.y0 - r),
         drag_key(s, d));
    return 1;
  case 3: {
    int c = col < g.parts.col ? g.parts.col : col;
    c = c >= g.parts.col + g.parts.w ? g.parts.col + g.parts.w - 1 : c;
    const int rr = r < g.parts.row                ? g.parts.row
                   : r >= g.parts.row + g.parts.h ? g.parts.row + g.parts.h - 1
                                                  : r;
    paint(s, d, col_partial(&g, c), (float)row_level(&g.parts, rr), 1,
          drag_key(s, d));
    return 1;
  }
  default:
    return 1;
  }
}

/* --- its menu ------------------------------------------------------------ */

void daw_screen_fm_menu(SCREEN *s, int row, int col) {
  CTUI_POPMENU_ITEM *algos = s->menu_sub[0], *picks = s->menu_sub[1];
  static const char *const ALGO_LABEL[FM_ALGORITHMS] = {
      "&1  D > C > B > A", "&2  C + D > B > A", "&3  B + (D > C) > A",
      "&4  B + C + D > A", "&5  B > A, D > C",  "&6  D > A, B and C",
      "&7  C > B > A, D",  "&8  B + C > A, D",  "&9  B > A, C, D",
      "1&0  A, B, D > C",  "11  A, B, C, D"};
  for (int a = 0; a < FM_ALGORITHMS; a++) {
    algos[a] = (CTUI_POPMENU_ITEM){
        .label = ALGO_LABEL[a], .act = DAW_SCREEN_ACT_FM_ALGO, .arg = a};
  }
  static const char *const PICK[DAW_UI_FM_TARGETS] = {
      "Operator &A", "Operator &B",      "Operator &C",
      "Operator &D", "&Filter envelope", "&Pitch envelope"};
  static const char *const KEYS[DAW_UI_FM_TARGETS] = {"1", "2", "3",
                                                      "4", "5", "6"};
  for (int t = 0; t < DAW_UI_FM_TARGETS; t++) {
    picks[t] = (CTUI_POPMENU_ITEM){.label = PICK[t],
                                   .keys = KEYS[t],
                                   .act = DAW_SCREEN_ACT_FM_PICK,
                                   .arg = t};
  }
  CTUI_POPMENU_ITEM *it = s->menu_items;
  int n = 0;
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "&Algorithm", .sub = algos, .sub_count = FM_ALGORITHMS};
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "&Show", .sub = picks, .sub_count = DAW_UI_FM_TARGETS};
  if (is_op(s->fm.target)) {
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    it[n++] = (CTUI_POPMENU_ITEM){.label = "&User wave from this one",
                                  .act = DAW_SCREEN_ACT_FM_USER};
    it[n++] = (CTUI_POPMENU_ITEM){.label = "&Clear partials",
                                  .act = DAW_SCREEN_ACT_FM_CLEAR};
  }
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "&Back to the devices",
                                .keys = "Esc",
                                .act = DAW_SCREEN_ACT_FM_BACK};
  daw_screen_menu_show(s, n, row, col);
}

/* --- the panel's pictures ------------------------------------------------- */

/* an algorithm in two lines of a slot */
static const char *const MINI[FM_ALGORITHMS][2] = {
    {"D→C→B→A", ""}, {"C+D→B→A", ""}, {"B+(D→C)", "  →A"}, {"B+C+D→A", ""},
    {"B→A", "D→C"},  {"D→A,B,C", ""}, {"C→B→A", "D"},      {"B+C→A", "D"},
    {"B→A", "C D"},  {"D→C", "A B"},  {"A B C D", ""}};

void daw_screen_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[panel];
  const DAW_DEVICE *d = p->dev;
  const DAW_PICTURE *pic = &d->type->pictures[p->views[k].pic];
  if (pic->kind == DAW_PICTURE_MONITOR) {
    daw_screen_monitor_picture(s, c, panel, k);
    return;
  }
  if (pic->kind == DAW_PICTURE_BANDS) {
    daw_screen_bands_picture(s, c, panel, k);
    return;
  }
  if (pic->kind == DAW_PICTURE_CURVE) {
    daw_screen_curve_picture(s, c, panel, k);
    return;
  }
  if (pic->kind == DAW_PICTURE_TRANSFER) {
    daw_screen_transfer_picture(s, c, panel, k);
    return;
  }
  if (pic->kind == DAW_PICTURE_BARS) {
    daw_screen_bars_picture(s, c, panel, k);
    return;
  }
  if (pic->kind == DAW_PICTURE_FILTERBANK) {
    daw_screen_fbank_picture(s, c, panel, k);
    return;
  }
  if (pic->kind == DAW_PICTURE_STEPS) {
    daw_screen_steps_picture(s, c, panel, k);
    return;
  }
  if (pic->kind == DAW_PICTURE_RESPONSE) {
    daw_screen_response_picture(s, c, panel, k);
    return;
  }
  if (pic->kind == DAW_PICTURE_WIDTHS) {
    daw_screen_widths_picture(s, c, panel, k);
    return;
  }
  if (pic->kind == DAW_PICTURE_DECAY) {
    daw_screen_decay_picture(s, c, panel, k);
    return;
  }
  if (pic->kind == DAW_PICTURE_TAPS) {
    daw_screen_taps_picture(s, c, panel, k);
    return;
  }
  if (pic->kind == DAW_PICTURE_TRANSIENT) {
    daw_screen_onset_picture(s, c, panel, k);
    return;
  }
  if (pic->kind == DAW_PICTURE_LEVELS) {
    daw_screen_levels_picture(s, c, panel, k);
    return;
  }
  if (pic->kind == DAW_PICTURE_SHAPER) {
    daw_screen_shaper_picture(s, c, panel, k);
    return;
  }
  if (pic->kind == DAW_PICTURE_SAMPLE) { /* a convolver's (d12), a granular's */
    if (pic->cols) {
      daw_screen_grain_picture(s, c, panel, k);
    } else {
      daw_screen_ir_picture(s, c, panel, k);
    }
    return;
  }
  const int row = p->views[k].row, col = p->views[k].col;
  enum { W = DAW_UI_SLOT_W - 1, DOTS = 2 * W, H = 8 };
  const int t = pic->target;
  const int off =
      d->bypass || (pic->kind != DAW_PICTURE_ALGORITHM && is_op(t) &&
                    d->params[daw_fm_param(t, FM_P_LEVEL)] <= -60.0f);
  const CTUI_CELL *st = off ? &s->dim : &s->text,
                  *line = off ? &s->dim : &s->accent;
  char name[32], what[32];
  if (pic->kind == DAW_PICTURE_ALGORITHM) {
    const int a = (int)d->params[FM_ALGORITHM];
    snprintf(name, sizeof name, "Algo %d", a + 1);
    daw_screen_area_text(s, c, row, col, name, W, st, 0);
    daw_screen_area_text(s, c, row + 1, col, MINI[a][0], W, line, 0);
    daw_screen_area_text(s, c, row + 2, col, MINI[a][1], W, line, 0);
    daw_screen_area_text(s, c, row + 3, col, "▸ view", W, &s->dim, 0);
    return;
  }
  float y[DOTS];
  if (pic->kind == DAW_PICTURE_WAVE) {
    daw_ui_fm_wave(d, t, y, DOTS);
    snprintf(name, sizeof name, "Wave");
    text_of(d, (int)daw_fm_param(t, FM_P_WAVE), what, sizeof what);
  } else {
    DAW_UI_FM_SHAPE sh;
    daw_ui_fm_shape(d, t, DOTS, &sh);
    for (int x = 0; x < DOTS; x++) {
      y[x] = (float)(2.0 * daw_ui_fm_shape_at(d, t, &sh, x) - 1.0);
    }
    DAW_UI_FM_ENV e;
    daw_ui_fm_env(t, &e);
    snprintf(name, sizeof name, "Env");
    text_of(d, e.loop, what, sizeof what);
  }
  daw_screen_area_text(s, c, row, col, name, W, st, 0);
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
      char u[4];
      daw_screen_braille(u, bits[r * W + x]);
      daw_screen_area_text(s, c, row + 1 + r, col + x,
                           bits[r * W + x] ? u : " ", 1, line, 0);
    }
  }
  daw_screen_area_text(s, c, row + 3, col, what, W, &s->dim, 1);
}

void daw_screen_picture_open(SCREEN *s, int panel, int pic) {
  const DAW_DEVICE *d = s->lo.panel[panel].dev;
  if (!d || pic < 0 || pic >= (int)d->type->n_pictures) {
    return;
  }
  const DAW_PICTURE *p = &d->type->pictures[pic];
  if (p->kind == DAW_PICTURE_MONITOR) {
    daw_screen_monitor_click(s, d);
    return;
  }
  if (p->kind == DAW_PICTURE_BANDS || p->kind == DAW_PICTURE_CURVE ||
      p->kind == DAW_PICTURE_TRANSFER || p->kind == DAW_PICTURE_BARS ||
      p->kind == DAW_PICTURE_FILTERBANK || p->kind == DAW_PICTURE_SHAPER ||
      p->kind == DAW_PICTURE_LEVELS || p->kind == DAW_PICTURE_TRANSIENT ||
      p->kind == DAW_PICTURE_TAPS || p->kind == DAW_PICTURE_DECAY ||
      p->kind == DAW_PICTURE_WIDTHS || p->kind == DAW_PICTURE_RESPONSE ||
      p->kind == DAW_PICTURE_STEPS) {
    return; /* (its handles take the clicks) */
  }
  if (p->kind == DAW_PICTURE_SAMPLE) {
    if (p->cols) {
      daw_screen_grain_browse(s, d);
    } else {
      daw_screen_ir_browse(s, d);
    }
    return;
  }
  daw_screen_fm_open(s, d, p->kind == DAW_PICTURE_ALGORITHM ? -1 : p->target,
                     p->kind == DAW_PICTURE_WAVE);
}
