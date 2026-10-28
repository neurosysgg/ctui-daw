#define _POSIX_C_SOURCE 200809L

/* A device's modulation matrix (the synth's, Serum's way) and the knobs'
 * right-click menu: a source's view drawn in its group (its shape, the
 * handle a drag starts from), dropped on a knob a row onto it; the table
 * of the rows in use; a modulated knob's sweep, an automated one's dot;
 * the menu -- reset, the knob's automation lane, its modulation, a
 * row's source and target picked from lists. */

#include "screen_internal.h"

#include "engine/instruments/synth.h"

/* --- drawing ------------------------------------------------------------- */

/* the lane moving slot's parameter on the track, with points: NULL none */
const DAW_ENVELOPE *daw_screen_slot_env(SCREEN *s, int slot) {
  const DAW_UI_SLOT *sl = &s->lo.slot[slot];
  const DAW_UI_PANEL *p = &s->lo.panel[sl->panel];
  DAW_TRACK *t = daw_screen_track(s);
  const DAW_ENVELOPE *e =
      !t       ? NULL
      : p->dev ? daw_env_find(t, DAW_AUTO_DEVICE, p->dev->id, sl->param)
      : p->mixer == &t->chain.mixer
          ? daw_env_find(t, DAW_AUTO_MIXER, 0, sl->param)
          : NULL;
  return e && e->n_points ? e : NULL;
}

/* a source's view: its name and the handle, its shape (braille: 16 x 8
 * dots), what it is under it */
static void view(SCREEN *s, CTUI_COMPOSITOR *c, int pi, int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[pi];
  const int v = p->views[k].v, row = p->views[k].row, col = p->views[k].col;
  const DAW_DEVICE *d = p->dev;
  const DAW_MOD_MATRIX *m = d->type->matrix;
  const int held = s->mdrag.on && s->mdrag.panel == pi && s->mdrag.v == v;
  const int off = d->bypass;
  const CTUI_CELL *st = held ? &s->sel : (off ? &s->dim : &s->text);
  if (held) {
    for (int r = 0; r < DAW_UI_SLOT_H; r++) {
      for (int x = 0; x < DAW_UI_SLOT_W - 1; x++) {
        daw_screen_area_text(s, c, row + r, col + x, " ", 1, st, 0);
      }
    }
  }
  daw_screen_area_text(s, c, row, col, daw_ui_mod_view_name(d, v),
                       DAW_UI_SLOT_W - 2, st, 0);
  daw_screen_area_text(s, c, row, col + DAW_UI_SLOT_W - 2, "✥", 1,
                       held ? st : (off ? &s->dim : &s->accent), 0);
  enum { W = DAW_UI_SLOT_W - 1, DOTS = 2 * W, H = 8 };
  float y[DOTS];
  daw_ui_mod_shape(d, v, y, DOTS);
  unsigned char bits[W * 2];
  memset(bits, 0, sizeof bits);
  const int lfo = m->sources[v].shape >= 0;
  int prev = -1;
  for (int x = 0; x < DOTS; x++) {
    const double u = lfo ? (1.0 - y[x]) / 2.0 : 1.0 - y[x];
    int dy = (int)lround(u * (H - 1));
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
                           bits[r * W + x] ? u : " ", 1,
                           held ? st : (off ? &s->dim : &s->accent), 0);
    }
  }
  char what[32];
  if (lfo) {
    const DAW_PARAM_INFO *si = &d->type->params[m->sources[v].shape];
    daw_param_text(si, d->params[m->sources[v].shape], what, sizeof what);
  } else {
    snprintf(what, sizeof what, "ADSR");
  }
  daw_screen_area_text(s, c, row + 3, col, what, W, held ? st : &s->dim, 1);
}

/* a rack's modulator's view (d13b), the synth's LFO's way: its name and
 * the handle, its shape, its kind's under it; or the "+ Mod" cell adding
 * one */
static void rack_view(SCREEN *s, CTUI_COMPOSITOR *c, int pi, int k) {
  const DAW_UI_PANEL *p = &s->lo.panel[pi];
  const int m = p->views[k].mod - 1, row = p->views[k].row,
            col = p->views[k].col;
  const DAW_DEVICE *d = p->dev;
  const int off = d->bypass;
  if (p->views[k].add) {
    daw_screen_area_text(s, c, row, col, "+ Mod", DAW_UI_SLOT_W - 1, &s->dim,
                         0);
    daw_screen_area_text(s, c, row + 1, col, "LFO,", DAW_UI_SLOT_W - 1, &s->dim,
                         0);
    daw_screen_area_text(s, c, row + 2, col, "random", DAW_UI_SLOT_W - 1,
                         &s->dim, 0);
    return;
  }
  const int held = s->mdrag.on && s->mdrag.panel == pi && s->mdrag.v == -1 - m;
  const CTUI_CELL *st = held ? &s->sel : (off ? &s->dim : &s->text);
  const CTUI_CELL *ink = held ? st : (off ? &s->dim : &s->accent);
  if (held) {
    for (int r = 0; r < DAW_UI_SLOT_H; r++) {
      for (int x = 0; x < DAW_UI_SLOT_W - 1; x++) {
        daw_screen_area_text(s, c, row + r, col + x, " ", 1, st, 0);
      }
    }
  }
  char name[32];
  daw_ui_rack_mod_name(d, m, name, sizeof name);
  daw_screen_area_text(s, c, row, col, name, DAW_UI_SLOT_W - 2, st, 0);
  daw_screen_area_text(s, c, row, col + DAW_UI_SLOT_W - 2, "✥", 1, ink, 0);
  enum { W = DAW_UI_SLOT_W - 1, DOTS = 2 * W, H = 8 };
  float y[DOTS];
  daw_ui_rack_mod_shape(d, m, y, DOTS);
  const int uni = d->params[DAW_RACK_MOD(m, DAW_MOD_UNIPOLAR)] >= 0.5f;
  unsigned char bits[W * 2];
  memset(bits, 0, sizeof bits);
  int prev = -1;
  for (int x = 0; x < DOTS; x++) {
    const double u = uni ? 1.0 - y[x] : (1.0 - y[x]) / 2.0;
    int dy = (int)lround(u * (H - 1));
    dy = dy < 0 ? 0 : (dy > H - 1 ? H - 1 : dy);
    const int lo = prev < 0 ? dy : (prev < dy ? prev + 1 : dy);
    const int hi = prev < 0 ? dy : (prev > dy ? prev - 1 : dy);
    for (int q = lo; q <= hi; q++) {
      daw_screen_dot(bits, W, x, q);
    }
    prev = dy;
  }
  /* a playing LFO's place in its turn (the plan's): its column lit */
  const int kind = daw_ui_rack_mod_kind(d, m);
  float now, phase;
  int lit = -1;
  if (kind == DAW_MOD_LFO && !held &&
      daw_plan_rack_mod(daw_engine_plan(s->e), d->id, m, &now, &phase)) {
    const double t =
        fmod(phase + d->params[DAW_RACK_MOD(m, DAW_MOD_PHASE)] / 360.0, 1.0);
    lit = (int)(t * W);
    lit = lit < 0 ? 0 : lit >= W ? W - 1 : lit;
  }
  for (int r = 0; r < 2; r++) {
    for (int x = 0; x < W; x++) {
      char u[4];
      daw_screen_braille(u, bits[r * W + x]);
      daw_screen_area_text(s, c, row + 1 + r, col + x,
                           bits[r * W + x] ? u : " ", 1,
                           x == lit ? &s->warn : ink, 0);
    }
  }
  char what[32];
  const uint32_t at = kind == DAW_MOD_LFO ? DAW_RACK_MOD(m, DAW_MOD_SHAPE)
                                          : DAW_RACK_MOD(m, DAW_MOD_SMOOTH);
  const DAW_TRACK *from =
      d->notes_from ? daw_ui_track_by_id(s->p, d->notes_from) : NULL;
  if (kind == DAW_MOD_ENV) { /* d13b: where its notes come from */
    snprintf(what, sizeof what, from ? "← %s" : "ADSR", from ? from->name : "");
  } else if (at == DAW_RACK_MOD(m, DAW_MOD_SHAPE)) {
    daw_param_text(&d->type->params[at], d->params[at], what, sizeof what);
  } else {
    snprintf(what, sizeof what, "%s", d->params[at] > 0.0f ? "glide" : "S&H");
  }
  daw_screen_area_text(s, c, row + 3, col, what, W, held ? st : &s->dim, 1);
}

void daw_screen_mod_views(SCREEN *s, CTUI_COMPOSITOR *c) {
  for (int i = 0; i < s->lo.n_panels; i++) {
    const DAW_UI_PANEL *p = &s->lo.panel[i];
    for (int k = 0; k < p->n_views; k++) {
      if (p->views[k].mod) {
        rack_view(s, c, i, k);
      } else if (p->views[k].pic >= 0) {
        daw_screen_picture(s, c, i, k);
      } else {
        view(s, c, i, k);
      }
    }
    if (p->dev && p->dev->type->matrix) {
      for (int k = 0; k < p->mod_cols; k++) {
        const int col = p->mod_col + k * DAW_UI_MOD_W;
        daw_screen_area_text(s, c, p->mod_row, col + DAW_UI_MOD_SRC_X, "Source",
                             DAW_UI_MOD_SRC_W, &s->dim, 0);
        daw_screen_area_text(s, c, p->mod_row, col + DAW_UI_MOD_DST_X, "Target",
                             DAW_UI_MOD_DST_W, &s->dim, 0);
        daw_screen_area_text(s, c, p->mod_row, col + DAW_UI_MOD_AMT_X, "Amount",
                             DAW_UI_MOD_AMT_W, &s->dim, 0);
      }
    }
  }
}

/* a matrix row's part: its source, its target (after an arrow), its
 * amount (a bipolar bar and the percent); the spare row dim */
void daw_screen_mod_part(SCREEN *s, CTUI_COMPOSITOR *c, int i) {
  const DAW_UI_SLOT *sl = &s->lo.slot[i];
  const DAW_DEVICE *d = s->lo.panel[sl->panel].dev;
  const DAW_PARAM_INFO *pi = &d->type->params[sl->param];
  const int on = daw_ui_mod_on(d, sl->row_of), focus = i == s->focus;
  const int typing = focus && s->typing && s->typing_for == TYPE_VALUE;
  const CTUI_CELL *st = focus ? &s->sel : (d->bypass ? &s->dim : &s->text);
  const int w = daw_ui_slot_w(sl);
  char text[112];
  if (typing) {
    snprintf(text, sizeof text, "%.96s▏", s->text_in);
    daw_screen_area_text(s, c, sl->row, sl->col, text, w, &s->sel, 0);
    return;
  }
  switch (sl->kind) {
  case DAW_UI_SLOT_MOD_SRC:
    if (on) {
      daw_param_text(pi, d->params[sl->param], text, sizeof text);
    } else {
      snprintf(text, sizeof text, "+ add");
    }
    daw_screen_area_text(s, c, sl->row, sl->col, text, w,
                         on || focus ? st : &s->dim, 0);
    return;
  case DAW_UI_SLOT_MOD_DST:
    if (!on && !focus) {
      return;
    }
    daw_param_text(pi, d->params[sl->param], text, sizeof text);
    daw_screen_area_text(s, c, sl->row, sl->col - 2, "→", 1, &s->dim, 0);
    daw_screen_area_text(s, c, sl->row, sl->col, text, w, on ? st : &s->dim, 0);
    return;
  default:
    break;
  }
  if (!on && !focus) {
    return;
  }
  /* the amount: a bar from the middle, the percent after it */
  const float a = d->params[sl->param];
  const int bar_w = 5;
  CTUI_LOOK_CONTROL ctl = {.kind = CTUI_LOOK_CTL_SLIDER,
                           .value = (int)lround((a + 1.0f) * 500.0f),
                           .max = 1000,
                           .flags = (d->bypass ? CTUI_LOOK_CTL_OFF : 0) |
                                    (focus ? CTUI_LOOK_CTL_FOCUSED : 0)};
  int sr, sc;
  if (!daw_screen_area_cell(s, sl->row, sl->col, &sr, &sc) ||
      sc + bar_w > s->area_col + s->area_w ||
      !daw_screen_drawn_put(s, c, sr, sc, &ctl, bar_w, 1)) {
    /* "──●──": the dot where the amount is */
    const int at = (int)lround((a + 1.0f) * 0.5f * (bar_w - 1));
    for (int x = 0; x < bar_w; x++) {
      daw_screen_area_text(s, c, sl->row, sl->col + x, x == at ? "●" : "─", 1,
                           x == at ? (focus ? st : &s->accent) : &s->dim, 0);
    }
  }
  /* the percent right-aligned after a space */
  const int n = snprintf(text, sizeof text, "%+.0f%%", (double)a * 100.0);
  const int room = w - bar_w - 1, pad = room - n > 0 ? room - n : 0;
  daw_screen_area_text(s, c, sl->row, sl->col + bar_w + 1 + pad, text,
                       room - pad, st, 0);
}

/* the knob slot's marks: the sweep its rows give it (0..1000 of its
 * travel, lo == hi none) */
void daw_screen_knob_sweep(SCREEN *s, int i, double norm, int *lo, int *hi) {
  const DAW_UI_SLOT *sl = &s->lo.slot[i];
  const DAW_DEVICE *d = s->lo.panel[sl->panel].dev;
  double a, b;
  *lo = *hi = 0;
  if (sl->kind != DAW_UI_SLOT_KNOB || !d) {
    return;
  }
  if ((d->type->matrix && daw_ui_mod_range(d, sl->param, norm, &a, &b)) ||
      daw_ui_mod_sweep(s->p, d, sl->param, norm, &a, &b)) { /* a rack's */
    *lo = (int)lround(a * 1000);
    *hi = (int)lround(b * 1000);
  }
}

int daw_screen_knob_now(SCREEN *s, int i, int *at) {
  const DAW_UI_SLOT *sl = &s->lo.slot[i];
  const DAW_DEVICE *d = s->lo.panel[sl->panel].dev;
  float v;
  if (sl->kind != DAW_UI_SLOT_KNOB || !d ||
      !daw_plan_mod_now(daw_engine_plan(s->e), d->id, sl->param, &v)) {
    return 0;
  }
  *at = (int)lround(daw_param_to_norm(&d->type->params[sl->param], v) * 1000);
  return 1;
}

/* --- the drag: a source onto a knob ----------------------------------------
 */

/* knob slot i can take panel pi's source v -- a matrix's, or (v < 0) a
 * rack's modulator -1 - v (d13b): a knob inside the rack, or its own */
static int takes(const SCREEN *s, int i, int pi, int v) {
  const DAW_UI_SLOT *sl = &s->lo.slot[i];
  DAW_DEVICE *d = s->lo.panel[pi].dev;
  DAW_DEVICE *to = s->lo.panel[sl->panel].dev;
  if (sl->kind != DAW_UI_SLOT_KNOB || !d || !to) {
    return 0;
  }
  if (v < 0) {
    return daw_ui_mod_reaches(s->p, d, to, sl->param);
  }
  return to == d && d->type->matrix->dst_of(sl->param) >= 0;
}

int daw_screen_mod_target(const SCREEN *s, int i) {
  return s->mdrag.on && takes(s, i, s->mdrag.panel, s->mdrag.v);
}

/* what's dragged: a matrix's source view's name, a rack modulator's */
static const char *drag_name(const SCREEN *s, char *buf, size_t len) {
  const DAW_DEVICE *d = s->lo.panel[s->mdrag.panel].dev;
  if (s->mdrag.v < 0) {
    return daw_ui_rack_mod_name(d, -1 - s->mdrag.v, buf, len);
  }
  return daw_ui_mod_view_name(d, s->mdrag.v);
}

/* the rack's modulator k onto d's knob param, a command (d13b): a new
 * route at the default depth, the song built again */
static void rack_route(SCREEN *s, DAW_DEVICE *rack, int k, DAW_DEVICE *d,
                       uint32_t param) {
  char name[32];
  daw_ui_rack_mod_name(rack, k, name, sizeof name);
  const char *knob = daw_ui_label(&d->type->params[param]);
  const DAW_MOD_ROUTE *had = daw_mod_route_of(rack, (uint32_t)k, d->id, param);
  if (had) {
    snprintf(s->msg, sizeof s->msg, "%s already moves %s (%+.0f %%).", name,
             knob, (double)had->depth * 100.0);
    return;
  }
  daw_screen_edit(s, "Add modulation");
  daw_edit_touch_mappings(s->h);
  const int r = daw_ui_mod_route(s->p, rack, k, d, param, DAW_UI_MOD_DEPTH);
  daw_screen_done(s);
  if (!r) {
    snprintf(s->msg, sizeof s->msg, "%s can't move %s.", name, knob);
    return;
  }
  daw_screen_reinstall(s);
  snprintf(s->msg, sizeof s->msg,
           "%s → %s at %+.0f %% (right-click the knob: its depth).", name, knob,
           (double)DAW_UI_MOD_DEPTH * 100.0);
}

/* the rows' parameters that moved sent live (a row's three) */
static void send_row(SCREEN *s, DAW_DEVICE *d, int r) {
  const uint32_t b = daw_ui_mod_src(d, r);
  for (uint32_t k = 0; k < 3; k++) {
    daw_engine_param(s->e, d->id, b + k, d->params[b + k]);
  }
}

/* source src of d onto its knob param, a command */
static void modulate(SCREEN *s, DAW_DEVICE *d, int src, uint32_t param) {
  const DAW_MOD_MATRIX *m = d->type->matrix;
  daw_screen_edit(s, "Add modulation");
  daw_edit_touch_params(s->h, d);
  int added;
  const int r = daw_ui_mod_add(d, src, param, 0.25f, &added);
  daw_screen_done(s);
  char sname[32];
  daw_param_text(&d->type->params[m->row(0)], (float)src, sname, sizeof sname);
  const char *knob = daw_ui_label(&d->type->params[param]);
  if (r < 0) {
    snprintf(s->msg, sizeof s->msg, "All %u rows of the matrix are taken.",
             m->rows);
    return;
  }
  if (added) {
    send_row(s, d, r);
  }
  /* the row's amount takes the keys: ↑ ↓ set it */
  for (int i = 0; i < s->lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &s->lo.slot[i];
    if (sl->kind == DAW_UI_SLOT_KNOB && s->lo.panel[sl->panel].dev == d &&
        sl->param == param) {
      s->focus = i;
    }
  }
  snprintf(s->msg, sizeof s->msg,
           added
               ? "%s → %s: row %d, its amount in the matrix (drag it, or ↑ ↓)."
               : "%s already moves %s (row %d).",
           sname, knob, r + 1);
}

void daw_screen_mod_drag_start(SCREEN *s, int panel, int v, int row, int col) {
  s->mdrag.on = 1;
  s->mdrag.panel = panel;
  s->mdrag.v = v;
  s->mdrag.row = row;
  s->mdrag.col = col;
  s->mdrag.moved = 0;
  s->mdrag.slot = -1;
  ctui_pointer_shape("grabbing");
}

int daw_screen_mod_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                        int col) {
  const int ar = r - s->area_row, ac = col - s->area_col + s->scroll;
  const int in = ar >= 0 && ar < s->area_h && col >= s->area_col &&
                 col < s->area_col + s->area_w;
  const DAW_UI_HIT hit =
      in ? daw_ui_hit(&s->lo, ar, ac) : (DAW_UI_HIT){DAW_UI_HIT_NONE, -1, -1};
  const int slot = hit.kind == DAW_UI_HIT_SLOT &&
                           takes(s, hit.index, s->mdrag.panel, s->mdrag.v)
                       ? hit.index
                       : -1;
  if (m->action == CTUI_MOUSE_MOTION) {
    s->mdrag.moved |= r != s->mdrag.row || col != s->mdrag.col;
    s->mdrag.row = r;
    s->mdrag.col = col;
    s->mdrag.slot = slot;
    return 1;
  }
  if (m->action != CTUI_MOUSE_RELEASE && m->button >= 0 &&
      m->action != CTUI_MOUSE_PRESS) {
    return 1;
  }
  s->mdrag.on = 0;
  ctui_pointer_shape("default");
  DAW_DEVICE *d = s->lo.panel[s->mdrag.panel].dev;
  if (s->mdrag.v < 0) { /* a rack's modulator (d13b) */
    const int k = -1 - s->mdrag.v;
    if (slot >= 0 && m->action == CTUI_MOUSE_RELEASE) {
      rack_route(s, d, k, s->lo.panel[s->lo.slot[slot].panel].dev,
                 s->lo.slot[slot].param);
    } else if (!s->mdrag.moved) { /* a click: its menu */
      daw_screen_rack_mod_menu(s, s->mdrag.panel, k, 0, r + 1, col);
    }
    return 1;
  }
  const DAW_MOD_MATRIX *mx = d->type->matrix;
  const char *name = daw_ui_mod_view_name(d, s->mdrag.v);
  if (slot >= 0 && m->action == CTUI_MOUSE_RELEASE) {
    modulate(s, d, mx->sources[s->mdrag.v].src, s->lo.slot[slot].param);
  } else if (!s->mdrag.moved && daw_ui_lfo_has(d, s->mdrag.v)) {
    daw_screen_lfo_open(s, d, s->mdrag.v); /* a click: its editor */
  } else if (!s->mdrag.moved && daw_ui_fm_source_target(d, s->mdrag.v) >= 0) {
    daw_screen_fm_open(s, d, daw_ui_fm_source_target(d, s->mdrag.v), 0);
  } else if (!s->mdrag.moved) {
    snprintf(s->msg, sizeof s->msg,
             "Drag %s onto a knob to modulate it (right-click a knob: "
             "Modulate with).",
             name);
  }
  return 1;
}

void daw_screen_mod_ghost(SCREEN *s, CTUI_COMPOSITOR *c) {
  if (!s->mdrag.on || !s->mdrag.moved) {
    return;
  }
  char g[64], name[32];
  snprintf(g, sizeof g, " ✥ %s ", drag_name(s, name, sizeof name));
  daw_screen_put(s, c, s->mdrag.row, s->mdrag.col + 1, g,
                 s->mdrag.slot >= 0 ? &s->sel : &s->accent);
}

/* --- the right-click menu --------------------------------------------------
 */

enum {
  ACT_RESET = 1,
  ACT_LANE_ADD,
  ACT_LANE_SHOW,
  ACT_LANE_DELETE,
  ACT_LANE_ON,
  ACT_MOD_WITH, /* arg: a source */
  ACT_MOD_DROP, /* arg: a row */
  ACT_SET,      /* arg: the parameter's value (a list's) */
  ACT_AMT_FLIP,
  /* a rack's modulators (d13b): arg a rack (mfor.racks) * 8 + a
   * modulator, or a kind */
  ACT_RMOD_WITH,
  ACT_RMOD_NEW,   /* arg: a rack: an LFO added, onto the knob */
  ACT_RMOD_DEPTH, /* the route's depth typed */
  ACT_RMOD_FLIP,
  ACT_RMOD_DROP,
  ACT_RMOD_KIND, /* arg: a kind; mfor.dev the rack, mfor.row the modulator */
  ACT_RMOD_REMOVE,
  ACT_RMOD_DRAW, /* mfor.dev the rack, mfor.row the modulator: its editor */
};

static const char *text_of(SCREEN *s, const char *fmt, const char *a,
                           const char *b) {
  if (s->n_menu_text >= (int)(sizeof s->menu_text / sizeof *s->menu_text)) {
    return "";
  }
  char *t = s->menu_text[s->n_menu_text++];
  snprintf(t, sizeof s->menu_text[0], fmt, a, b ? b : "");
  return t;
}

/* the slot the menu is about, found again (-1: gone) */
static int menu_slot(const SCREEN *s) {
  for (int i = 0; i < s->lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &s->lo.slot[i];
    const DAW_UI_PANEL *p = &s->lo.panel[sl->panel];
    if (sl->param == s->mfor.param && p->dev == s->mfor.dev &&
        (p->dev || p->mixer == s->mfor.mixer)) {
      return i;
    }
  }
  return -1;
}

/* the lane the menu's knob has on the track (made when make), NULL none
 * or not automatable (a rack chain's mixer) */
static DAW_ENVELOPE *menu_env(SCREEN *s, int make) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t) {
    return NULL;
  }
  DAW_AUTO_KIND kind = s->mfor.dev ? DAW_AUTO_DEVICE : DAW_AUTO_MIXER;
  if (!s->mfor.dev && s->mfor.mixer != &t->chain.mixer) {
    return NULL;
  }
  const uint32_t id = s->mfor.dev ? s->mfor.dev->id : 0;
  return make ? daw_env_get(t, kind, id, s->mfor.param)
              : daw_env_find(t, kind, id, s->mfor.param);
}

/* a list parameter's values as radio items into out: how many */
static int list_items(SCREEN *s, CTUI_POPMENU_ITEM *out, int cap,
                      const DAW_PARAM_INFO *pi, float now, int from, int to) {
  int n = 0;
  for (int v = from; v <= to && n < cap; v++) {
    char t[32];
    daw_param_text(pi, (float)v, t, sizeof t);
    out[n++] = (CTUI_POPMENU_ITEM){
        .label = text_of(s, "%s%s", t, NULL),
        .act = ACT_SET,
        .arg = v,
        .flags =
            CTUI_POPMENU_RADIO | ((int)now == v ? CTUI_POPMENU_CHECKED : 0)};
  }
  return n;
}

/* a row's target: the destinations under their knobs' groups, those with
 * no knob (pitch, amp) on top, the rows' amounts in a submenu */
static int target_items(SCREEN *s, const DAW_DEVICE *d, uint32_t param) {
  const DAW_MOD_MATRIX *m = d->type->matrix;
  const DAW_PARAM_INFO *pi = &d->type->params[param];
  const int now = (int)d->params[param], ndst = (int)pi->max + 1;
  int n = 0, used = 0;
  CTUI_POPMENU_ITEM *it = s->menu_items;
  for (int dst = 0; dst < ndst; dst++) {
    if (m->dst_param(dst) < 0 && n < 20) {
      n += list_items(s, &it[n], 1, pi, (float)now, dst, dst);
    }
  }
  for (uint32_t g = 0; g < d->type->n_groups && n < 20; g++) {
    if (g == m->group) {
      continue;
    }
    CTUI_POPMENU_ITEM *sub = &s->menu_sub[0][used];
    int k = 0, checked = 0;
    for (int dst = 0; dst < ndst && used + k < 63; dst++) {
      const int kp = m->dst_param(dst);
      if (kp >= 0 && d->type->params[kp].group == g) {
        list_items(s, &sub[k++], 1, pi, (float)now, dst, dst);
        checked |= dst == now;
      }
    }
    if (k) {
      it[n++] = (CTUI_POPMENU_ITEM){
          .label = text_of(s, "%s", d->type->groups[g], NULL),
          .flags = checked ? CTUI_POPMENU_CHECKED : 0,
          .sub = sub,
          .sub_count = k};
      used += k;
    }
  }
  /* the amounts */
  CTUI_POPMENU_ITEM *sub = &s->menu_sub[1][0];
  int k = 0, checked = 0;
  for (int dst = 0; dst < ndst && k < 32; dst++) {
    const int kp = m->dst_param(dst);
    if (kp >= 0 && d->type->params[kp].group == m->group) {
      list_items(s, &sub[k++], 1, pi, (float)now, dst, dst);
      checked |= dst == now;
    }
  }
  if (k && n < 24) {
    it[n++] = (CTUI_POPMENU_ITEM){.label = "Row amounts",
                                  .flags = checked ? CTUI_POPMENU_CHECKED : 0,
                                  .sub = sub,
                                  .sub_count = k};
  }
  return n;
}

/* the racks' modulators onto d's knob param (d13b): those in use to pick
 * (ticked where routed; an LFO added onto it when there are none), then
 * each route on it -- its depth typed, inverted, taken out; matrix: the
 * device's own "Modulate with" is there already. Items from it[n]; the
 * count after. */
static int rack_items(SCREEN *s, DAW_DEVICE *d, uint32_t param,
                      CTUI_POPMENU_ITEM *it, int n, int matrix) {
  s->mfor.n_racks = daw_ui_mod_racks(s->p, d, param, s->mfor.racks, 4);
  int reach = 0;
  for (int ri = 0; ri < s->mfor.n_racks; ri++) {
    reach |= daw_ui_mod_reaches(s->p, s->mfor.racks[ri], d, param);
  }
  if (!reach || n > 24) {
    return n;
  }
  CTUI_POPMENU_ITEM *sub = s->menu_sub[3];
  int k = 0;
  for (int ri = 0; ri < s->mfor.n_racks; ri++) {
    DAW_DEVICE *r = s->mfor.racks[ri];
    if (!daw_ui_mod_reaches(s->p, r, d, param)) {
      continue;
    }
    int any = 0;
    for (int m = 0; m < DAW_RACK_MODS && k < 60; m++) {
      if (daw_ui_rack_mod_kind(r, m) == DAW_MOD_OFF) {
        continue;
      }
      char name[32];
      daw_ui_rack_mod_name(r, m, name, sizeof name);
      any = 1;
      sub[k++] = (CTUI_POPMENU_ITEM){
          .label = s->mfor.n_racks > 1
                       ? text_of(s, "%s (%s)", name, r->type->name)
                       : text_of(s, "%s", name, NULL),
          .act = ACT_RMOD_WITH,
          .arg = ri * DAW_RACK_MODS + m,
          .flags = daw_mod_route_of(r, (uint32_t)m, d->id, param)
                       ? CTUI_POPMENU_CHECKED
                       : 0};
    }
    if (!any && daw_ui_rack_mod_free(r) >= 0 && k < 60) {
      sub[k++] = (CTUI_POPMENU_ITEM){
          .label = text_of(s, "New LFO in %s", r->type->name, NULL),
          .act = ACT_RMOD_NEW,
          .arg = ri};
    }
  }
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  it[n++] = (CTUI_POPMENU_ITEM){.label = matrix ? "&Rack modulators"
                                                : "Modulate &with",
                                .sub = sub,
                                .sub_count = k};
  /* the routes on it, a submenu each */
  int used = 4;
  for (int ri = 0; ri < s->mfor.n_racks && used < 8; ri++) {
    DAW_DEVICE *r = s->mfor.racks[ri];
    for (size_t j = 0; j < r->n_routes && used < 8 && n < 30; j++) {
      const DAW_MOD_ROUTE *rt = &r->routes[j];
      if (rt->device != d->id || rt->param != param) {
        continue;
      }
      char name[32];
      daw_ui_rack_mod_name(r, (int)rt->mod, name, sizeof name);
      CTUI_POPMENU_ITEM *rs = s->menu_sub[used++];
      const int arg = ri * DAW_RACK_MODS + (int)rt->mod;
      rs[0] = (CTUI_POPMENU_ITEM){
          .label = "Set &depth…", .act = ACT_RMOD_DEPTH, .arg = arg};
      rs[1] = (CTUI_POPMENU_ITEM){
          .label = "&Invert", .act = ACT_RMOD_FLIP, .arg = arg};
      rs[2] = (CTUI_POPMENU_ITEM){
          .label = "&Remove", .act = ACT_RMOD_DROP, .arg = arg};
      char depth[16];
      snprintf(depth, sizeof depth, "%+.0f %%", (double)rt->depth * 100.0);
      it[n++] = (CTUI_POPMENU_ITEM){.label = text_of(s, "%s: %s", name, depth),
                                    .sub = rs,
                                    .sub_count = 3};
    }
  }
  return n;
}

void daw_screen_rack_mod_menu(SCREEN *s, int panel, int k, int add, int row,
                              int col) {
  DAW_DEVICE *rack = s->lo.panel[panel].dev;
  s->mfor.dev = rack;
  s->mfor.mixer = NULL;
  s->mfor.row = k;
  s->n_menu_text = 0;
  CTUI_POPMENU_ITEM *it = s->menu_items;
  const int kind = daw_ui_rack_mod_kind(rack, k);
  int n = 0;
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = add ? "Add an &LFO" : "&LFO",
      .act = ACT_RMOD_KIND,
      .arg = DAW_MOD_LFO,
      .flags = add ? 0
                   : CTUI_POPMENU_RADIO |
                         (kind == DAW_MOD_LFO ? CTUI_POPMENU_CHECKED : 0)};
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = add ? "Add a &random one" : "&Random",
      .act = ACT_RMOD_KIND,
      .arg = DAW_MOD_RANDOM,
      .flags = add ? 0
                   : CTUI_POPMENU_RADIO |
                         (kind == DAW_MOD_RANDOM ? CTUI_POPMENU_CHECKED : 0)};
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = add ? "Add an &envelope" : "&Envelope",
      .act = ACT_RMOD_KIND,
      .arg = DAW_MOD_ENV,
      .flags = add ? 0
                   : CTUI_POPMENU_RADIO |
                         (kind == DAW_MOD_ENV ? CTUI_POPMENU_CHECKED : 0)};
  if (!add) {
    char name[32];
    daw_ui_rack_mod_name(rack, k, name, sizeof name);
    if (kind == DAW_MOD_LFO) { /* its points (the synth's LFO editor) */
      it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
      it[n++] = (CTUI_POPMENU_ITEM){.label = "&Draw its shape…",
                                    .act = ACT_RMOD_DRAW};
    }
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    it[n++] = (CTUI_POPMENU_ITEM){.label = text_of(s, "Re&move %s", name, NULL),
                                  .act = ACT_RMOD_REMOVE};
  }
  s->menu.style = &s->menu_style;
  ctui_popmenu_open(&s->menu, s->menu_items, n, row, col, s->w.h, s->w.w);
}

/* a rack's modulator in use as kind, or (0) taken out with its routes */
static void rack_mod_set(SCREEN *s, DAW_DEVICE *rack, int k, int kind) {
  char name[32];
  daw_screen_edit(s, kind == DAW_MOD_OFF ? "Remove modulator"
                     : daw_ui_rack_mod_kind(rack, k) == DAW_MOD_OFF
                         ? "Add modulator"
                         : "Change modulator");
  daw_edit_touch_params(s->h, rack);
  daw_edit_touch_mappings(s->h);
  const int done = kind == DAW_MOD_OFF ? daw_ui_rack_mod_remove(rack, k)
                                       : daw_ui_rack_mod_add(rack, k, kind);
  daw_screen_done(s);
  if (done) {
    daw_screen_reinstall(s);
    if (kind != DAW_MOD_OFF) {
      snprintf(s->msg, sizeof s->msg,
               "%s: drag its ✥ onto a knob to modulate it.",
               daw_ui_rack_mod_name(rack, k, name, sizeof name));
    }
  }
}

/* the menu's route (arg: a rack * 8 + a modulator): NULL gone */
static DAW_MOD_ROUTE *menu_route(SCREEN *s, int arg, DAW_DEVICE **rack) {
  const int ri = arg / DAW_RACK_MODS, k = arg % DAW_RACK_MODS;
  if (ri >= s->mfor.n_racks || !s->mfor.dev) {
    return NULL;
  }
  *rack = s->mfor.racks[ri];
  return daw_mod_route_of(*rack, (uint32_t)k, s->mfor.dev->id, s->mfor.param);
}

int daw_screen_depth_drag_start(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  const DAW_UI_SLOT *sl = &s->lo.slot[s->focus];
  DAW_DEVICE *d = s->lo.panel[sl->panel].dev, *rack;
  const DAW_MOD_ROUTE *r =
      sl->kind == DAW_UI_SLOT_KNOB && d
          ? daw_ui_mod_route_on(s->p, d, sl->param,
                                s->mroute.dev == d->id &&
                                        s->mroute.param == sl->param
                                    ? s->mroute.rack
                                    : 0,
                                s->mroute.k, &rack)
          : NULL;
  if (!r) {
    return 0;
  }
  s->mroute.rack = rack->id;
  s->mroute.k = (int)r->mod;
  s->mroute.dev = d->id;
  s->mroute.param = sl->param;
  s->drag = 1;
  s->drag_depth = 1;
  s->gesture++; /* a drag of its own: one undo */
  s->drag_slot = s->focus;
  s->drag_px = m->py >= 0;
  s->drag_y0 = s->drag_px ? m->py : m->row;
  s->drag_across = 0;
  s->drag_fine = (m->mods & CTUI_MOD_SHIFT) != 0;
  s->depth0 = r->depth;
  ctui_pointer_shape("ns-resize");
  char name[32];
  daw_ui_rack_mod_name(rack, (int)r->mod, name, sizeof name);
  snprintf(s->msg, sizeof s->msg, "%s → %s: %+.0f %%", name,
           daw_ui_label(&d->type->params[sl->param]), (double)r->depth * 100);
  return 1;
}

void daw_screen_depth_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  DAW_DEVICE *rack = daw_project_device(s->p, s->mroute.rack);
  DAW_DEVICE *d = daw_project_device(s->p, s->mroute.dev);
  DAW_MOD_ROUTE *r = rack && d ? daw_mod_route_of(rack, (uint32_t)s->mroute.k,
                                                  d->id, s->mroute.param)
                               : NULL;
  if (!r) {
    return;
  }
  int dy, cw = 0, ch = 0;
  if (s->drag_px && m->py >= 0) {
    dy = m->py - s->drag_y0;
  } else {
    ctui_cell_px(&cw, &ch);
    dy = (m->row - s->drag_y0) * (ch > 0 ? ch : 10);
  }
  const float depth = daw_ui_depth_drag(s->depth0, dy, DRAG_PX, s->drag_fine);
  if (depth != r->depth) {
    daw_edit_begin(s->h, "Modulation depth",
                   ((uint64_t)(uintptr_t)r << 1) ^ (s->gesture << 1) ^ 1);
    daw_edit_touch_mappings(s->h);
    r->depth = depth;
    daw_screen_done(s);
    daw_screen_reinstall(s);
  }
  char name[32];
  daw_ui_rack_mod_name(rack, s->mroute.k, name, sizeof name);
  snprintf(s->msg, sizeof s->msg, "%s → %s: %+.0f %%", name,
           daw_ui_label(&d->type->params[s->mroute.param]),
           (double)r->depth * 100);
}

void daw_screen_depth_typed(SCREEN *s) {
  DAW_DEVICE *rack = daw_project_device(s->p, s->mroute.rack);
  DAW_MOD_ROUTE *r = rack ? daw_mod_route_of(rack, (uint32_t)s->mroute.k,
                                             s->mroute.dev, s->mroute.param)
                          : NULL;
  float depth;
  if (!r) {
    s->typing = 0;
    return;
  }
  if (!daw_ui_depth_parse(s->text_in, &depth)) {
    snprintf(s->msg, sizeof s->msg, "Not a depth: %.64s (-100 .. 100 %%)",
             s->text_in);
    return;
  }
  s->typing = 0;
  daw_screen_edit(s, "Modulation depth");
  daw_edit_touch_mappings(s->h);
  r->depth = depth;
  daw_screen_done(s);
  daw_screen_reinstall(s);
}

void daw_screen_menu_open(SCREEN *s, int slot, int row, int col) {
  const DAW_UI_SLOT *sl = &s->lo.slot[slot];
  const DAW_UI_PANEL *p = &s->lo.panel[sl->panel];
  DAW_DEVICE *d = p->dev;
  s->mfor.dev = d;
  s->mfor.mixer = p->mixer;
  s->mfor.param = sl->param;
  s->mfor.row = sl->row_of;
  s->n_menu_text = 0;
  s->focus = slot;
  s->typing = 0;
  const DAW_PARAM_INFO *pi = daw_screen_slot_info(s, slot, NULL);
  CTUI_POPMENU_ITEM *it = s->menu_items;
  int n = 0;
  if (sl->kind == DAW_UI_SLOT_MOD_SRC) {
    n = list_items(s, it, 24, pi, d->params[sl->param], (int)pi->min,
                   (int)pi->max);
  } else if (sl->kind == DAW_UI_SLOT_MOD_DST) {
    n = target_items(s, d, sl->param);
  } else {
    it[n++] = (CTUI_POPMENU_ITEM){
        .label = "&Reset to default", .keys = "Del", .act = ACT_RESET};
    if (sl->kind == DAW_UI_SLOT_MOD_AMT) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "&Invert", .act = ACT_AMT_FLIP};
      it[n++] = (CTUI_POPMENU_ITEM){.label = "Remove &modulation",
                                    .act = ACT_MOD_DROP,
                                    .arg = sl->row_of};
    }
    const DAW_ENVELOPE *e = menu_env(s, 0);
    const DAW_TRACK *t = daw_screen_track(s);
    const int automatable = (pi->flags & DAW_PARAM_AUTOMATE) &&
                            (d || (t && p->mixer == &t->chain.mixer));
    it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    if (e && e->n_points) {
      it[n++] = (CTUI_POPMENU_ITEM){.label = "&Show automation lane",
                                    .act = ACT_LANE_SHOW};
      if (e->off) {
        it[n++] = (CTUI_POPMENU_ITEM){
            .label = "Re-&enable automation", .keys = "R", .act = ACT_LANE_ON};
      }
      it[n++] = (CTUI_POPMENU_ITEM){.label = "&Delete automation",
                                    .act = ACT_LANE_DELETE};
    } else {
      it[n++] =
          (CTUI_POPMENU_ITEM){.label = "&Add automation lane",
                              .act = ACT_LANE_ADD,
                              .flags = automatable ? 0 : CTUI_POPMENU_OFF};
    }
    const DAW_MOD_MATRIX *m = d ? d->type->matrix : NULL;
    if (m && sl->kind == DAW_UI_SLOT_KNOB && m->dst_of(sl->param) >= 0) {
      /* sources onto it; the rows already on it to drop */
      const DAW_PARAM_INFO *si = &d->type->params[m->row(0)];
      CTUI_POPMENU_ITEM *sub = s->menu_sub[2];
      int k = 0;
      for (int src = 1; src <= (int)si->max && k < 16; src++) {
        char txt[32];
        daw_param_text(si, (float)src, txt, sizeof txt);
        sub[k++] =
            (CTUI_POPMENU_ITEM){.label = text_of(s, "%s", txt, NULL),
                                .act = ACT_MOD_WITH,
                                .arg = src,
                                .flags = daw_ui_mod_find(d, src, sl->param) >= 0
                                             ? CTUI_POPMENU_CHECKED
                                             : 0};
      }
      it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
      it[n++] = (CTUI_POPMENU_ITEM){
          .label = "Modulate &with", .sub = sub, .sub_count = k};
      int rows[16];
      const int nr = daw_ui_mod_rows_on(d, sl->param, rows, 16);
      for (int j = 0; j < nr && n < 22; j++) {
        char txt[32];
        daw_param_text(si, d->params[daw_ui_mod_src(d, rows[j])], txt,
                       sizeof txt);
        it[n++] = (CTUI_POPMENU_ITEM){
            .label = text_of(s, "Remove %s modulation", txt, NULL),
            .act = ACT_MOD_DROP,
            .arg = rows[j]};
      }
    }
    if (d && sl->kind == DAW_UI_SLOT_KNOB) {
      n = rack_items(s, d, sl->param, it, n, m != NULL);
    }
  }
  if (!n) {
    return;
  }
  s->menu.style = &s->menu_style;
  ctui_popmenu_open(&s->menu, s->menu_items, n, row, col, s->w.h, s->w.w);
}

/* the focused slot's menu by key (shift+F10), under it */
void daw_screen_menu_key_open(SCREEN *s) {
  if (s->focus < 0) {
    snprintf(s->msg, sizeof s->msg, "Focus a knob first (Tab).");
    return;
  }
  const DAW_UI_SLOT *sl = &s->lo.slot[s->focus];
  int r, c;
  if (!daw_screen_area_cell(s, sl->row + (sl->h > 1 ? 1 : 0), sl->col, &r,
                            &c)) {
    r = s->area_row;
    c = s->area_col;
  }
  daw_screen_menu_open(s, s->focus, r + 1, c);
}

static void menu_do(SCREEN *s, const CTUI_POPMENU_ITEM *it) {
  if (daw_screen_menus_do(s, it)) {
    return;
  }
  if (it->act == DAW_SCREEN_ACT_LFO_SHAPE) {
    daw_screen_lfo_shape(s, it->arg);
    return;
  }
  if (it->act == DAW_SCREEN_ACT_LFO_BACK) {
    s->detail = DETAIL_DEVICES;
    return;
  }
  if (it->act >= DAW_SCREEN_ACT_FM_ALGO && it->act <= DAW_SCREEN_ACT_FM_BACK) {
    daw_screen_fm_act(s, it->act, it->arg);
    return;
  }
  if (it->act == ACT_RMOD_DRAW) {
    if (s->mfor.dev) {
      daw_screen_lfo_open(s, s->mfor.dev, s->mfor.row);
    }
    return;
  }
  if (it->act == ACT_RMOD_KIND || it->act == ACT_RMOD_REMOVE) {
    if (s->mfor.dev) {
      rack_mod_set(s, s->mfor.dev, s->mfor.row,
                   it->act == ACT_RMOD_KIND ? it->arg : DAW_MOD_OFF);
    }
    return;
  }
  const int slot = menu_slot(s);
  if (slot < 0) {
    return;
  }
  DAW_DEVICE *d = s->mfor.dev;
  const DAW_PARAM_INFO *pi = daw_screen_slot_info(s, slot, NULL);
  DAW_TRACK *t = daw_screen_track(s);
  switch (it->act) {
  case ACT_RESET:
    daw_screen_set_param(s, slot, pi->def);
    return;
  case ACT_SET:
    daw_screen_set_param(s, slot, (float)it->arg);
    return;
  case ACT_AMT_FLIP:
    daw_screen_set_param(s, slot, -daw_screen_slot_value(s, slot));
    return;
  case ACT_LANE_ADD: {
    DAW_ENVELOPE *e = menu_env(s, 1);
    if (!e) {
      return;
    }
    /* one point at the start, at the value it's set to: it holds there */
    daw_screen_edit(s, "Add automation lane");
    daw_ui_env_add(
        s->h, e, 0,
        (float)daw_param_to_norm(pi, daw_screen_slot_value(s, slot)));
    daw_screen_done(s);
    e->off = 0;
    if (!s->auto_mode) {
      daw_screen_auto_toggle(s);
    }
    daw_ui_env_show(t, e);
    daw_screen_reinstall(s);
    snprintf(s->msg, sizeof s->msg,
             "%s's lane holds it at its value: Enter adds points there "
             "(A: automation mode).",
             daw_ui_label(pi));
    return;
  }
  case ACT_LANE_SHOW: {
    DAW_ENVELOPE *e = menu_env(s, 0);
    if (e) {
      if (!s->auto_mode) {
        daw_screen_auto_toggle(s);
      }
      daw_ui_env_show(t, e);
    }
    return;
  }
  case ACT_LANE_ON: {
    DAW_ENVELOPE *e = menu_env(s, 0);
    if (e && e->off) {
      e->off = 0;
      daw_screen_reinstall(s);
    }
    return;
  }
  case ACT_LANE_DELETE: {
    DAW_ENVELOPE *e = menu_env(s, 0);
    if (e) {
      daw_screen_edit(s, "Delete automation");
      daw_ui_env_clear(s->h, e, INT64_MIN, INT64_MAX);
      daw_screen_done(s);
      e->off = 0;
      daw_screen_reinstall(s);
    }
    return;
  }
  case ACT_MOD_WITH:
    if (d) {
      modulate(s, d, it->arg, s->mfor.param);
    }
    return;
  case ACT_RMOD_WITH:
    if (d && it->arg / DAW_RACK_MODS < s->mfor.n_racks) {
      DAW_DEVICE *rack = s->mfor.racks[it->arg / DAW_RACK_MODS];
      const int k = it->arg % DAW_RACK_MODS;
      if (daw_mod_route_of(rack, (uint32_t)k, d->id, s->mfor.param)) {
        daw_screen_edit(s, "Remove modulation"); /* ticked: off it */
        daw_edit_touch_mappings(s->h);
        daw_mod_unroute(rack, (uint32_t)k, d->id, s->mfor.param);
        daw_screen_done(s);
        daw_screen_reinstall(s);
      } else {
        rack_route(s, rack, k, d, s->mfor.param);
      }
    }
    return;
  case ACT_RMOD_NEW:
    if (d && it->arg < s->mfor.n_racks) {
      DAW_DEVICE *rack = s->mfor.racks[it->arg];
      const int k = daw_ui_rack_mod_free(rack);
      if (k >= 0) {
        daw_screen_edit(s, "Add modulation");
        daw_edit_touch_params(s->h, rack);
        daw_edit_touch_mappings(s->h);
        daw_ui_rack_mod_add(rack, k, DAW_MOD_LFO);
        daw_ui_mod_route(s->p, rack, k, d, s->mfor.param, DAW_UI_MOD_DEPTH);
        daw_screen_done(s);
        daw_screen_reinstall(s);
        char name[32];
        snprintf(s->msg, sizeof s->msg, "%s → %s at %+.0f %%.",
                 daw_ui_rack_mod_name(rack, k, name, sizeof name),
                 daw_ui_label(pi), (double)DAW_UI_MOD_DEPTH * 100.0);
      }
    }
    return;
  case ACT_RMOD_DEPTH:
  case ACT_RMOD_FLIP:
  case ACT_RMOD_DROP: {
    DAW_DEVICE *rack;
    DAW_MOD_ROUTE *r = menu_route(s, it->arg, &rack);
    if (!r) {
      return;
    }
    if (it->act == ACT_RMOD_DEPTH) {
      s->mroute.rack = rack->id;
      s->mroute.k = (int)r->mod;
      s->mroute.dev = r->device;
      s->mroute.param = r->param;
      snprintf(s->text_in, sizeof s->text_in, "%+.0f", (double)r->depth * 100);
      s->typing = 1;
      s->typing_for = TYPE_DEPTH;
      return;
    }
    daw_screen_edit(s, it->act == ACT_RMOD_FLIP ? "Invert modulation"
                                                : "Remove modulation");
    daw_edit_touch_mappings(s->h);
    if (it->act == ACT_RMOD_FLIP) {
      r->depth = -r->depth;
    } else {
      daw_mod_unroute(rack, r->mod, r->device, r->param);
    }
    daw_screen_done(s);
    daw_screen_reinstall(s);
    return;
  }
  case ACT_MOD_DROP:
    if (d) {
      daw_screen_edit(s, "Remove modulation");
      daw_edit_touch_params(s->h, d);
      daw_ui_mod_clear(d, it->arg);
      daw_screen_done(s);
      send_row(s, d, it->arg);
    }
    return;
  default:
    return;
  }
}

int daw_screen_menu_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  if (!ctui_popmenu_is_open(&s->menu)) {
    return 0;
  }
  if (ctui_popmenu_key(&s->menu, k) == CTUI_POPMENU_CHOSEN && s->menu.chosen) {
    menu_do(s, s->menu.chosen);
  }
  return 1;
}

int daw_screen_menu_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  if (!ctui_popmenu_is_open(&s->menu)) {
    return 0;
  }
  if (ctui_popmenu_mouse(&s->menu, m) == CTUI_POPMENU_CHOSEN &&
      s->menu.chosen) {
    menu_do(s, s->menu.chosen);
  }
  return 1;
}

void daw_screen_menu_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols) {
  if (!ctui_popmenu_is_open(&s->menu)) {
    return;
  }
  CTUI_WIDGET w = s->w;
  w.x = w.y = 0;
  w.w = cols;
  w.h = rows;
  w.widget_data = &s->menu;
  ctui_popmenu_render(&w, c);
}

/* its colours: the look's text on the terminal's background, the cursor in
 * the accent, as the rest of the screen; without one the picker's */
void daw_screen_menu_style(SCREEN *s) {
  CTUI_STYLE *st = &s->menu_style;
  *st = ctui_style_default;
  st->fg = CTUI_COLOR_DEFAULT;
  st->bg = CTUI_COLOR_DEFAULT;
  st->sel_fg = CTUI_COLOR_BLACK;
  st->sel_bg = CTUI_COLOR_MAGENTA;
  if (!s->look_on) {
    return;
  }
  const unsigned char *a = s->look.color[CTUI_LOOK_ACCENT],
                      *at = s->look.color[CTUI_LOOK_ACCENT_TEXT],
                      *dis = s->look.color[CTUI_LOOK_DISABLED];
  st->rgb[CTUI_STYLE_SEL_BG] =
      CTUI_STYLE_RGB | (uint32_t)a[0] << 16 | (uint32_t)a[1] << 8 | a[2];
  st->rgb[CTUI_STYLE_SEL_FG] =
      CTUI_STYLE_RGB | (uint32_t)at[0] << 16 | (uint32_t)at[1] << 8 | at[2];
  st->rgb[CTUI_STYLE_DIM] =
      CTUI_STYLE_RGB | (uint32_t)dis[0] << 16 | (uint32_t)dis[1] << 8 | dis[2];
}
