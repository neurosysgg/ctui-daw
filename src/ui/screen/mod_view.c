#define _POSIX_C_SOURCE 200809L

/* A device's modulation matrix (the synth's, Serum's way): a source's
 * view drawn in its group (its shape, the handle a drag starts from),
 * dropped on a knob a row onto it; the table of the rows in use; a
 * modulated knob's sweep, an automated one's dot. The knobs' right-click
 * menu is mod_menu.c's. */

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
    s->live_drawn = 1; /* it moves stopped too */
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
      /* scrolled away: nothing of it to draw or analyse (no size: a slot) */
      const int vw = p->views[k].w > 0 ? p->views[k].w : DAW_UI_SLOT_W,
                vh = p->views[k].h > 0 ? p->views[k].h : DAW_UI_SLOT_H;
      if (!daw_screen_area_any(s, p->views[k].row, p->views[k].col - 1, vw + 2,
                               vh)) {
        continue;
      }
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
  if (!daw_screen_area_drawn(s, c, sl->row, sl->col, &ctl, bar_w, 1)) {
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
  if (!daw_ui_slot_knob(sl) || !d) {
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
  if (!daw_ui_slot_knob(sl) || !d ||
      !daw_plan_mod_now(daw_engine_plan(s->e), d->id, sl->param, &v)) {
    return 0;
  }
  *at = (int)lround(daw_param_to_norm(&d->type->params[sl->param], v) * 1000);
  s->live_drawn = 1; /* modulated: it may move stopped too */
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
  if (!daw_ui_slot_knob(sl) || !d || !to) {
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
void daw_screen_mod_rack_route(SCREEN *s, DAW_DEVICE *rack, int k,
                               DAW_DEVICE *d, uint32_t param) {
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
           "%s → %s at %+.0f %% (right click the knob: its depth).", name, knob,
           (double)DAW_UI_MOD_DEPTH * 100.0);
}

/* the rows' parameters that moved sent live (a row's three) */
void daw_screen_mod_send_row(SCREEN *s, DAW_DEVICE *d, int r) {
  const uint32_t b = daw_ui_mod_src(d, r);
  for (uint32_t k = 0; k < 3; k++) {
    daw_engine_param(s->e, d->id, b + k, d->params[b + k]);
  }
}

/* source src of d onto its knob param, a command */
void daw_screen_modulate(SCREEN *s, DAW_DEVICE *d, int src, uint32_t param) {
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
    daw_screen_mod_send_row(s, d, r);
  }
  /* the row's amount takes the keys: ↑ ↓ set it */
  for (int i = 0; i < s->lo.n_slots; i++) {
    const DAW_UI_SLOT *sl = &s->lo.slot[i];
    if (daw_ui_slot_knob(sl) && s->lo.panel[sl->panel].dev == d &&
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
      daw_screen_mod_rack_route(s, d, k,
                                s->lo.panel[s->lo.slot[slot].panel].dev,
                                s->lo.slot[slot].param);
    } else if (!s->mdrag.moved) { /* a click: its menu */
      daw_screen_rack_mod_menu(s, s->mdrag.panel, k, 0,
                               r + DAW_SCREEN_BAR_H + 1, col);
    }
    return 1;
  }
  const DAW_MOD_MATRIX *mx = d->type->matrix;
  const char *name = daw_ui_mod_view_name(d, s->mdrag.v);
  if (slot >= 0 && m->action == CTUI_MOUSE_RELEASE) {
    daw_screen_modulate(s, d, mx->sources[s->mdrag.v].src,
                        s->lo.slot[slot].param);
  } else if (!s->mdrag.moved && daw_ui_lfo_has(d, s->mdrag.v)) {
    daw_screen_lfo_open(s, d, s->mdrag.v); /* a click: its editor */
  } else if (!s->mdrag.moved && daw_ui_fm_source_target(d, s->mdrag.v) >= 0) {
    daw_screen_fm_open(s, d, daw_ui_fm_source_target(d, s->mdrag.v), 0);
  } else if (!s->mdrag.moved) {
    snprintf(s->msg, sizeof s->msg,
             "Drag %s onto a knob to modulate it (right click a knob: "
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
