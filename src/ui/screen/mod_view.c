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
const DAW_ENVELOPE *daw_screen_slot_env(SCREEN *screen, int slot) {
  const DAW_UI_SLOT *ui_slot = &screen->lo.slot[slot];
  const DAW_UI_PANEL *panel = &screen->lo.panel[ui_slot->panel];
  DAW_TRACK *track = daw_screen_track(screen);
  const DAW_ENVELOPE *env =
      !track ? NULL
      : panel->dev
          ? daw_env_find(track, DAW_AUTO_DEVICE, panel->dev->id, ui_slot->param)
      : panel->mixer == &track->chain.mixer
          ? daw_env_find(track, DAW_AUTO_MIXER, 0, ui_slot->param)
          : NULL;

  return env && env->n_points ? env : NULL;
}

/* a source's view: its name and the handle, its shape (braille: 16 x 8
 * dots), what it is under it */
static void view(SCREEN *screen, CTUI_COMPOSITOR *comp, int param_at, int idx) {
  const DAW_UI_PANEL *panel = &screen->lo.panel[param_at];
  const int value = panel->views[idx].v;
  const int row = panel->views[idx].row;
  const int col = panel->views[idx].col;
  const DAW_DEVICE *device = panel->dev;
  const DAW_MOD_MATRIX *matrix = device->type->matrix;
  const int held = screen->mdrag.on && screen->mdrag.panel == param_at &&
                   screen->mdrag.v == value;
  const int off = device->bypass;
  const CTUI_CELL *style =
      held ? &screen->sel : (off ? &screen->dim : &screen->text);

  if (held) {
    for (int r = 0; r < DAW_UI_SLOT_H; r++) {
      for (int x = 0; x < DAW_UI_SLOT_W - 1; x++) {
        daw_screen_area_text(screen, comp, row + r, col + x, " ", 1, style, 0);
      }
    }
  }

  daw_screen_area_text(screen, comp, row, col,
                       daw_ui_mod_view_name(device, value), DAW_UI_SLOT_W - 2,
                       style, 0);
  daw_screen_area_text(screen, comp, row, col + DAW_UI_SLOT_W - 2, "✥", 1,
                       held ? style : (off ? &screen->dim : &screen->accent),
                       0);
  enum { W = DAW_UI_SLOT_W - 1, DOTS = 2 * W, H = 8 };
  float y[DOTS];
  daw_ui_mod_shape(device, value, y, DOTS);
  unsigned char bits[W * 2];
  memset(bits, 0, sizeof bits);
  const int lfo = matrix->sources[value].shape >= 0;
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
      char glyph[4];
      daw_screen_braille(glyph, bits[r * W + x]);
      daw_screen_area_text(
          screen, comp, row + 1 + r, col + x, bits[r * W + x] ? glyph : " ", 1,
          held ? style : (off ? &screen->dim : &screen->accent), 0);
    }
  }

  char what[32];
  if (lfo) {
    const DAW_PARAM_INFO *param =
        &device->type->params[matrix->sources[value].shape];
    daw_param_text(param, device->params[matrix->sources[value].shape], what,
                   sizeof what);
  }

  else {
    snprintf(what, sizeof what, "ADSR");
  }

  daw_screen_area_text(screen, comp, row + 3, col, what, W,
                       held ? style : &screen->dim, 1);
}

/* a rack's modulator's view (d13b), the synth's LFO's way: its name and
 * the handle, its shape, its kind's under it; or the "+ Mod" cell adding
 * one */
static void rack_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int param_at,
                      int idx) {
  const DAW_UI_PANEL *panel = &screen->lo.panel[param_at];
  const int count = panel->views[idx].mod - 1;
  const int row = panel->views[idx].row;
  const int col = panel->views[idx].col;
  const DAW_DEVICE *device = panel->dev;
  const int off = device->bypass;

  if (panel->views[idx].add) {
    daw_screen_area_text(screen, comp, row, col, "+ Mod", DAW_UI_SLOT_W - 1,
                         &screen->dim, 0);
    daw_screen_area_text(screen, comp, row + 1, col, "LFO,", DAW_UI_SLOT_W - 1,
                         &screen->dim, 0);
    daw_screen_area_text(screen, comp, row + 2, col, "random",
                         DAW_UI_SLOT_W - 1, &screen->dim, 0);

    return;
  }

  const int held = screen->mdrag.on && screen->mdrag.panel == param_at &&
                   screen->mdrag.v == -1 - count;
  const CTUI_CELL *style =
      held ? &screen->sel : (off ? &screen->dim : &screen->text);
  const CTUI_CELL *ink = held ? style : (off ? &screen->dim : &screen->accent);

  if (held) {
    for (int r = 0; r < DAW_UI_SLOT_H; r++) {
      for (int x = 0; x < DAW_UI_SLOT_W - 1; x++) {
        daw_screen_area_text(screen, comp, row + r, col + x, " ", 1, style, 0);
      }
    }
  }

  char name[32];
  daw_ui_rack_mod_name(device, count, name, sizeof name);
  daw_screen_area_text(screen, comp, row, col, name, DAW_UI_SLOT_W - 2, style,
                       0);
  daw_screen_area_text(screen, comp, row, col + DAW_UI_SLOT_W - 2, "✥", 1, ink,
                       0);
  enum { W = DAW_UI_SLOT_W - 1, DOTS = 2 * W, H = 8 };
  float y[DOTS];
  daw_ui_rack_mod_shape(device, count, y, DOTS);
  const int uni = device->params[DAW_RACK_MOD(count, DAW_MOD_UNIPOLAR)] >= 0.5f;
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
  const int kind = daw_ui_rack_mod_kind(device, count);
  float now;
  float phase;
  int lit = -1;

  if (kind == DAW_MOD_LFO && !held &&
      daw_plan_rack_mod(daw_engine_plan(screen->e), device->id, count, &now,
                        &phase)) {
    const double t =
        fmod(phase + device->params[DAW_RACK_MOD(count, DAW_MOD_PHASE)] / 360.0,
             1.0);
    lit = (int)(t * W);
    lit = lit < 0 ? 0 : lit >= W ? W - 1 : lit;
    screen->live_drawn = 1; /* it moves stopped too */
  }

  for (int r = 0; r < 2; r++) {
    for (int x = 0; x < W; x++) {
      char glyph[4];
      daw_screen_braille(glyph, bits[r * W + x]);
      daw_screen_area_text(screen, comp, row + 1 + r, col + x,
                           bits[r * W + x] ? glyph : " ", 1,
                           x == lit ? &screen->warn : ink, 0);
    }
  }

  char what[32];
  const uint32_t at = kind == DAW_MOD_LFO ? DAW_RACK_MOD(count, DAW_MOD_SHAPE)
                                          : DAW_RACK_MOD(count, DAW_MOD_SMOOTH);
  const DAW_TRACK *from =
      device->notes_from ? daw_ui_track_by_id(screen->p, device->notes_from)
                         : NULL;

  if (kind == DAW_MOD_ENV) {
    /* d13b: where its notes come from */
    snprintf(what, sizeof what, from ? "← %s" : "ADSR", from ? from->name : "");
  }

  else if (at == DAW_RACK_MOD(count, DAW_MOD_SHAPE)) {
    daw_param_text(&device->type->params[at], device->params[at], what,
                   sizeof what);
  }

  else {
    snprintf(what, sizeof what, "%s",
             device->params[at] > 0.0f ? "glide" : "S&H");
  }

  daw_screen_area_text(screen, comp, row + 3, col, what, W,
                       held ? style : &screen->dim, 1);
}

void daw_screen_mod_views(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  for (int i = 0; i < screen->lo.n_panels; i++) {
    const DAW_UI_PANEL *panel = &screen->lo.panel[i];
    for (int k = 0; k < panel->n_views; k++) {
      /* scrolled away: nothing of it to draw or analyse (no size: a slot) */
      const int value_w =
          panel->views[k].w > 0 ? panel->views[k].w : DAW_UI_SLOT_W;
      const int vh = panel->views[k].h > 0 ? panel->views[k].h : DAW_UI_SLOT_H;

      if (!daw_screen_area_any(screen, panel->views[k].row,
                               panel->views[k].col - 1, value_w + 2, vh)) {
        continue;
      }

      if (panel->views[k].mod) {
        rack_view(screen, comp, i, k);
      }

      else if (panel->views[k].pic >= 0) {
        daw_screen_picture(screen, comp, i, k);
      }

      else {
        view(screen, comp, i, k);
      }
    }

    if (panel->dev && panel->dev->type->matrix) {
      for (int k = 0; k < panel->mod_cols; k++) {
        const int col = panel->mod_col + k * DAW_UI_MOD_W;
        daw_screen_area_text(screen, comp, panel->mod_row,
                             col + DAW_UI_MOD_SRC_X, "Source", DAW_UI_MOD_SRC_W,
                             &screen->dim, 0);
        daw_screen_area_text(screen, comp, panel->mod_row,
                             col + DAW_UI_MOD_DST_X, "Target", DAW_UI_MOD_DST_W,
                             &screen->dim, 0);
        daw_screen_area_text(screen, comp, panel->mod_row,
                             col + DAW_UI_MOD_AMT_X, "Amount", DAW_UI_MOD_AMT_W,
                             &screen->dim, 0);
      }
    }
  }
}

/* a matrix row's part: its source, its target (after an arrow), its
 * amount (a bipolar bar and the percent); the spare row dim */
void daw_screen_mod_part(SCREEN *screen, CTUI_COMPOSITOR *comp, int i) {
  const DAW_UI_SLOT *slot = &screen->lo.slot[i];
  const DAW_DEVICE *device = screen->lo.panel[slot->panel].dev;
  const DAW_PARAM_INFO *info = &device->type->params[slot->param];
  const int on = daw_ui_mod_on(device, slot->row_of);
  const int focus = i == screen->focus;
  const int typing =
      focus && screen->typing && screen->typing_for == TYPE_VALUE;
  const CTUI_CELL *style =
      focus ? &screen->sel : (device->bypass ? &screen->dim : &screen->text);
  const int w = daw_ui_slot_w(slot);
  char text[112];

  if (typing) {
    snprintf(text, sizeof text, "%.96s▏", screen->text_in);
    daw_screen_area_text(screen, comp, slot->row, slot->col, text, w,
                         &screen->sel, 0);
    return;
  }

  switch (slot->kind) {
  case DAW_UI_SLOT_MOD_SRC:
    if (on) {
      daw_param_text(info, device->params[slot->param], text, sizeof text);
    }

    else {
      snprintf(text, sizeof text, "+ add");
    }

    daw_screen_area_text(screen, comp, slot->row, slot->col, text, w,
                         on || focus ? style : &screen->dim, 0);
    return;
  case DAW_UI_SLOT_MOD_DST:
    if (!on && !focus) {
      return;
    }

    daw_param_text(info, device->params[slot->param], text, sizeof text);
    daw_screen_area_text(screen, comp, slot->row, slot->col - 2, "→", 1,
                         &screen->dim, 0);
    daw_screen_area_text(screen, comp, slot->row, slot->col, text, w,
                         on ? style : &screen->dim, 0);
    return;
  default:
    break;
  }

  if (!on && !focus) {
    return;
  }

  /* the amount: a bar from the middle, the percent after it */
  const float amount = device->params[slot->param];
  const int bar_w = 5;
  CTUI_LOOK_CONTROL control = {.kind = CTUI_LOOK_CTL_SLIDER,
                               .value = (int)lround((amount + 1.0f) * 500.0f),
                               .max = 1000,
                               .flags =
                                   (device->bypass ? CTUI_LOOK_CTL_OFF : 0) |
                                   (focus ? CTUI_LOOK_CTL_FOCUSED : 0)};

  if (!daw_screen_area_drawn(screen, comp, slot->row, slot->col, &control,
                             bar_w, 1)) {
    /* "──●──": the dot where the amount is */
    const int at = (int)lround((amount + 1.0f) * 0.5f * (bar_w - 1));
    for (int x = 0; x < bar_w; x++) {
      daw_screen_area_text(
          screen, comp, slot->row, slot->col + x, x == at ? "●" : "─", 1,
          x == at ? (focus ? style : &screen->accent) : &screen->dim, 0);
    }
  }

  /* the percent right-aligned after a space */
  const int written =
      snprintf(text, sizeof text, "%+.0f%%", (double)amount * 100.0);
  const int room = w - bar_w - 1;
  const int pad = room - written > 0 ? room - written : 0;

  daw_screen_area_text(screen, comp, slot->row, slot->col + bar_w + 1 + pad,
                       text, room - pad, style, 0);
}

/* the knob slot's marks: the sweep its rows give it (0..1000 of its
 * travel, lo == hi none) */
void daw_screen_knob_sweep(SCREEN *screen, int i, double norm, int *lo,
                           int *hi) {
  const DAW_UI_SLOT *slot = &screen->lo.slot[i];
  const DAW_DEVICE *device = screen->lo.panel[slot->panel].dev;
  double a;
  double b;

  *lo = *hi = 0;
  if (!daw_ui_slot_knob(slot) || !device) {
    return;
  }

  if ((device->type->matrix &&
       daw_ui_mod_range(device, slot->param, norm, &a, &b)) ||
      daw_ui_mod_sweep(screen->p, device, slot->param, norm, &a, &b)) {
    /* a rack's */
    *lo = (int)lround(a * 1000);
    *hi = (int)lround(b * 1000);
  }
}

int daw_screen_knob_now(SCREEN *screen, int i, int *at) {
  const DAW_UI_SLOT *slot = &screen->lo.slot[i];
  const DAW_DEVICE *device = screen->lo.panel[slot->panel].dev;
  float value;

  if (!daw_ui_slot_knob(slot) || !device ||
      !daw_plan_mod_now(daw_engine_plan(screen->e), device->id, slot->param,
                        &value)) {
    return 0;
  }

  *at = (int)lround(
      daw_param_to_norm(&device->type->params[slot->param], value) * 1000);
  screen->live_drawn = 1; /* modulated: it may move stopped too */
  return 1;
}

/* --- the drag: a source onto a knob ----------------------------------------
 */

/* knob slot i can take panel `param_at`'s source `value` -- a matrix's, or
 * (value < 0) a rack's modulator -1 - value (d13b): a knob inside the rack,
 * or its own */
static int takes(const SCREEN *screen, int i, int param_at, int value) {
  const DAW_UI_SLOT *slot = &screen->lo.slot[i];
  DAW_DEVICE *device = screen->lo.panel[param_at].dev;
  DAW_DEVICE *to = screen->lo.panel[slot->panel].dev;

  if (!daw_ui_slot_knob(slot) || !device || !to) {
    return 0;
  }

  if (value < 0) {
    return daw_ui_mod_reaches(screen->p, device, to, slot->param);
  }

  return to == device && device->type->matrix->dst_of(slot->param) >= 0;
}

int daw_screen_mod_target(const SCREEN *screen, int i) {
  return screen->mdrag.on &&
         takes(screen, i, screen->mdrag.panel, screen->mdrag.v);
}

/* what's dragged: a matrix's source view's name, a rack modulator's */
static const char *drag_name(const SCREEN *screen, char *buf, size_t len) {
  const DAW_DEVICE *device = screen->lo.panel[screen->mdrag.panel].dev;
  if (screen->mdrag.v < 0) {
    return daw_ui_rack_mod_name(device, -1 - screen->mdrag.v, buf, len);
  }

  return daw_ui_mod_view_name(device, screen->mdrag.v);
}

/* the rack's modulator `idx` onto `device`'s knob param, a command (d13b): a
 * new route at the default depth, the song built again */
void daw_screen_mod_rack_route(SCREEN *screen, DAW_DEVICE *rack, int idx,
                               DAW_DEVICE *device, uint32_t param) {
  char name[32];
  daw_ui_rack_mod_name(rack, idx, name, sizeof name);
  const char *knob = daw_ui_label(&device->type->params[param]);
  const DAW_MOD_ROUTE *had =
      daw_mod_route_of(rack, (uint32_t)idx, device->id, param);

  if (had) {
    snprintf(screen->msg, sizeof screen->msg, "%s already moves %s (%+.0f %%).",
             name, knob, (double)had->depth * 100.0);
    return;
  }

  daw_screen_edit(screen, "Add modulation");
  daw_edit_touch_mappings(screen->h);
  const int rc =
      daw_ui_mod_route(screen->p, rack, idx, device, param, DAW_UI_MOD_DEPTH);

  daw_screen_done(screen);
  if (!rc) {
    snprintf(screen->msg, sizeof screen->msg, "%s can't move %s.", name, knob);
    return;
  }

  daw_screen_reinstall(screen);
  snprintf(screen->msg, sizeof screen->msg,
           "%s → %s at %+.0f %% (right click the knob: its depth).", name, knob,
           (double)DAW_UI_MOD_DEPTH * 100.0);
}

/* the rows' parameters that moved sent live (a row's three) */
void daw_screen_mod_send_row(SCREEN *screen, DAW_DEVICE *device, int row) {
  const uint32_t b = daw_ui_mod_src(device, row);
  for (uint32_t k = 0; k < 3; k++) {
    daw_engine_param(screen->e, device->id, b + k, device->params[b + k]);
  }
}

/* source src of `device` onto its knob param, a command */
void daw_screen_modulate(SCREEN *screen, DAW_DEVICE *device, int src,
                         uint32_t param) {
  const DAW_MOD_MATRIX *matrix = device->type->matrix;
  daw_screen_edit(screen, "Add modulation");
  daw_edit_touch_params(screen->h, device);
  int added;
  const int rc = daw_ui_mod_add(device, src, param, 0.25f, &added);
  daw_screen_done(screen);
  char sname[32];
  daw_param_text(&device->type->params[matrix->row(0)], (float)src, sname,
                 sizeof sname);
  const char *knob = daw_ui_label(&device->type->params[param]);

  if (rc < 0) {
    snprintf(screen->msg, sizeof screen->msg,
             "All %u rows of the matrix are taken.", matrix->rows);
    return;
  }

  if (added) {
    daw_screen_mod_send_row(screen, device, rc);
  }

  /* the row's amount takes the keys: ↑ ↓ set it */
  for (int i = 0; i < screen->lo.n_slots; i++) {
    const DAW_UI_SLOT *slot = &screen->lo.slot[i];
    if (daw_ui_slot_knob(slot) && screen->lo.panel[slot->panel].dev == device &&
        slot->param == param) {
      screen->focus = i;
    }
  }

  snprintf(screen->msg, sizeof screen->msg,
           added
               ? "%s → %s: row %d, its amount in the matrix (drag it, or ↑ ↓)."
               : "%s already moves %s (row %d).",
           sname, knob, rc + 1);
}

void daw_screen_mod_drag_start(SCREEN *screen, int panel, int value, int row,
                               int col) {
  screen->mdrag.on = 1;
  screen->mdrag.panel = panel;
  screen->mdrag.v = value;
  screen->mdrag.row = row;
  screen->mdrag.col = col;
  screen->mdrag.moved = 0;
  screen->mdrag.slot = -1;
  ctui_pointer_shape("grabbing");
}

int daw_screen_mod_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                        int row, int col) {
  const int ar = row - screen->area_row;
  const int ac = col - screen->area_col + screen->scroll;
  const int in = ar >= 0 && ar < screen->area_h && col >= screen->area_col &&
                 col < screen->area_col + screen->area_w;
  const DAW_UI_HIT hit = in ? daw_ui_hit(&screen->lo, ar, ac)
                            : (DAW_UI_HIT){DAW_UI_HIT_NONE, -1, -1};
  const int slot =
      hit.kind == DAW_UI_HIT_SLOT &&
              takes(screen, hit.index, screen->mdrag.panel, screen->mdrag.v)
          ? hit.index
          : -1;

  if (mouse->action == CTUI_MOUSE_MOTION) {
    screen->mdrag.moved |= row != screen->mdrag.row || col != screen->mdrag.col;
    screen->mdrag.row = row;
    screen->mdrag.col = col;
    screen->mdrag.slot = slot;

    return 1;
  }

  if (mouse->action != CTUI_MOUSE_RELEASE && mouse->button >= 0 &&
      mouse->action != CTUI_MOUSE_PRESS) {
    return 1;
  }

  screen->mdrag.on = 0;
  ctui_pointer_shape("default");
  DAW_DEVICE *device = screen->lo.panel[screen->mdrag.panel].dev;

  if (screen->mdrag.v < 0) {
    /* a rack's modulator (d13b) */
    const int part = -1 - screen->mdrag.v;
    if (slot >= 0 && mouse->action == CTUI_MOUSE_RELEASE) {
      daw_screen_mod_rack_route(
          screen, device, part,
          screen->lo.panel[screen->lo.slot[slot].panel].dev,
          screen->lo.slot[slot].param);
    }

    else if (!screen->mdrag.moved) {
      /* a click: its menu */
      daw_screen_rack_mod_menu(screen, screen->mdrag.panel, part, 0,
                               row + DAW_SCREEN_BAR_H + 1, col);
    }

    return 1;
  }

  const DAW_MOD_MATRIX *matrix = device->type->matrix;
  const char *name = daw_ui_mod_view_name(device, screen->mdrag.v);

  if (slot >= 0 && mouse->action == CTUI_MOUSE_RELEASE) {
    daw_screen_modulate(screen, device, matrix->sources[screen->mdrag.v].src,
                        screen->lo.slot[slot].param);
  }

  else if (!screen->mdrag.moved && daw_ui_lfo_has(device, screen->mdrag.v)) {
    daw_screen_lfo_open(screen, device,
                        screen->mdrag.v); /* a click: its editor */
  }

  else if (!screen->mdrag.moved &&
           daw_ui_fm_source_target(device, screen->mdrag.v) >= 0) {
    daw_screen_fm_open(screen, device,
                       daw_ui_fm_source_target(device, screen->mdrag.v), 0);
  }

  else if (!screen->mdrag.moved) {
    snprintf(screen->msg, sizeof screen->msg,
             "Drag %s onto a knob to modulate it (right click a knob: "
             "Modulate with).",
             name);
  }

  return 1;
}

void daw_screen_mod_ghost(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  if (!screen->mdrag.on || !screen->mdrag.moved) {
    return;
  }

  char text[64];
  char name[32];

  snprintf(text, sizeof text, " ✥ %s ", drag_name(screen, name, sizeof name));
  daw_screen_put(screen, comp, screen->mdrag.row, screen->mdrag.col + 1, text,
                 screen->mdrag.slot >= 0 ? &screen->sel : &screen->accent);
}
