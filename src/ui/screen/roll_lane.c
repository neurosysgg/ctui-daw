#define _POSIX_C_SOURCE 200809L

/* The piano roll's panel under the notes (the MIDI update's m2): the
 * velocities, or one of the clip's controller lanes (ui/roll.h's last
 * section) as automation's line -- braille dots, its points marked, its
 * name and the value at the cursor in the keyboard's column. shift+E goes
 * through them (past the last: a menu of new lanes), shift+A gives the
 * lane the keys (automation's: Enter, alt+arrows, shift+J, Del), the mouse
 * makes and drags points. Every edit one command: the lane edited as an
 * envelope, stored back into the clip. */

#include <stdlib.h>

#include "screen_internal.h"

int daw_screen_roll_panel(const SCREEN *s) {
  if (!s->rlane_on) {
    return 1;
  }
  return s->area_h >= 14 ? 4 : (s->area_h >= 8 ? 2 : 1);
}

static void lane_changed(SCREEN *s) {
  daw_screen_reinstall(s);
  if (s->p->looping) {
    daw_engine_loop(s->e, 1, s->p->loop[0], s->p->loop[1]);
  }
}

static int is_expr(const SCREEN *s) {
  return s->rlane_on && s->rlane.kind == DAW_EV_EXPR;
}

/* an expression lane's note (roll.h's daw_roll_expr_note), -1 none */
static int expr_note(const SCREEN *s) {
  return daw_roll_expr_note(s->roll_clip, &s->rsel, s->rpitch, s->rtick);
}

/* the lane shown as an envelope (its points the caller's); 0 none or out
 * of memory. An expression lane's note is selected alone: an edit keeps
 * to it wherever the cursor goes. */
static int lane_env(SCREEN *s, DAW_ENVELOPE *e) {
  DAW_CLIP *c = s->roll_clip;
  if (!s->rlane_on || !c || c->sample || s->rlane.kind == DAW_EV_SYSEX) {
    return 0;
  }
  if (!is_expr(s)) {
    return daw_roll_lane_env(c, s->rlane, e);
  }
  const int note = expr_note(s);
  if (note < 0) {
    snprintf(s->msg, sizeof s->msg,
             "No note: select one, or put the cursor on one.");
    return 0;
  }
  if (daw_roll_sel_fit(&s->rsel, c->n_notes)) {
    daw_roll_sel_clear(&s->rsel);
    s->rsel.on[note] = 1;
  }
  return daw_roll_expr_env(c, (size_t)note, s->rlane.number, e);
}

/* e stored as the lane, as one command labelled `label`; e freed */
static void commit(SCREEN *s, DAW_ENVELOPE *e, const char *label,
                   uint64_t merge) {
  if (merge) {
    daw_edit_begin(s->h, label, merge);
  } else {
    daw_screen_edit(s, label);
  }
  const int note = is_expr(s) ? expr_note(s) : -1;
  if (is_expr(s)
          ? note < 0 || !daw_roll_expr_store(s->h, s->roll_clip, (size_t)note,
                                             s->rlane.number, e)
          : !daw_roll_lane_store(s->h, s->roll_clip, s->rlane, e)) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
  }
  daw_screen_done(s);
  free(e->points);
  lane_changed(s);
}

/* the lane's value (0..1) at tick, its rest's when it has no points (an
 * expression lane's of note) */
static double lane_value(const SCREEN *s, int note, int64_t tick) {
  const DAW_CLIP *c = s->roll_clip;
  const DAW_ROLL_LANE l = s->rlane;
  if (l.kind == DAW_EV_EXPR) {
    return note < 0 ? 0.0 : daw_roll_expr_at(c, (size_t)note, l.number, tick);
  }
  size_t first;
  const size_t n = daw_clip_ctl_lane(c, l.kind, l.number, &first);
  const double v = daw_clip_ctl_at(c->ctls + first, n, tick);
  return v < 0.0 ? daw_roll_lane_rest(l) : v;
}

void daw_screen_roll_lane_draw(SCREEN *s, CTUI_COMPOSITOR *c, int y) {
  if (daw_screen_roll_sysex_on(s)) {
    daw_screen_roll_sysex_draw(s, c, y);
    return;
  }
  const DAW_CLIP *clip = s->roll_clip;
  const int h = daw_screen_roll_panel(s), w = daw_screen_roll_w(s),
            x0 = daw_screen_roll_col(s);
  const DAW_ARR_VIEW *v = &s->roll.time;
  const int expr = is_expr(s), note = expr ? expr_note(s) : -1;
  char name[32], val[16];
  daw_roll_lane_name(s->rlane, 1, name, sizeof name);
  for (int r = 0; r < h; r++) {
    daw_screen_fill(s, c, y + r, s->area_col, DAW_ROLL_KEYS_W, " ", &s->text);
    daw_screen_fill(s, c, y + r, x0, w, " ", &s->frame);
  }
  daw_screen_put_cut(s, c, y, s->area_col, name, DAW_ROLL_KEYS_W,
                     s->rlane_keys ? &s->sel : &s->dim);
  if (expr && note < 0) {
    daw_screen_put_cut(s, c, y + h / 2, x0 + 1,
                       "no note: select one, or put the cursor on one", w - 1,
                       &s->dim);
    return;
  }
  if (expr) {
    daw_roll_expr_text(clip, (size_t)note, s->rlane.number, s->rtick, val,
                       sizeof val);
  } else {
    daw_roll_lane_text(s->rlane, lane_value(s, note, s->rtick), val,
                       sizeof val);
  }
  if (h > 1) {
    daw_screen_put_cut(s, c, y + 1, s->area_col, val, DAW_ROLL_KEYS_W,
                       &s->text);
  }
  static unsigned char bits[1 << 14];
  DAW_ENVELOPE e;
  if (w <= 0 || w * h > (int)sizeof bits ||
      !(expr ? daw_roll_expr_env(clip, (size_t)note, s->rlane.number, &e)
             : daw_roll_lane_env(clip, s->rlane, &e))) {
    return;
  }
  /* an expression's line along its note alone */
  const int64_t lo = expr ? clip->notes[note].start : INT64_MIN;
  const int64_t hi = expr ? lo + clip->notes[note].length : INT64_MAX;
  memset(bits, 0, (size_t)w * (size_t)h);
  /* two dots a cell, joined down to the last so a steep line stays whole */
  int prev = -1;
  for (int x = 0; e.n_points && x < 2 * w; x++) {
    const int64_t tick =
        daw_arr_col_tick(v, x / 2) + v->zoom * (2 * (x & 1) + 1) / 4;
    if (tick < lo || tick >= hi) {
      prev = -1;
      continue;
    }
    const int d = daw_ui_env_dot(lane_value(s, note, tick), h);
    const int a = prev < 0 ? d : (prev < d ? prev + 1 : d);
    const int b = prev < 0 ? d : (prev > d ? prev - 1 : d);
    for (int k = a; k <= b; k++) {
      daw_screen_dot(bits, w, x, k);
    }
    prev = d;
  }
  for (int r = 0; r < h; r++) {
    for (int x = 0; x < w; x++) {
      const unsigned bb = bits[r * w + x];
      if (bb) {
        char u[4];
        daw_screen_braille(u, bb);
        daw_screen_put(s, c, y + r, x0 + x, u, &s->accent);
      }
    }
  }
  for (size_t i = 0; i < e.n_points; i++) {
    const int x = daw_arr_tick_col(v, e.points[i].tick);
    const int r = daw_ui_env_dot(e.points[i].value, h) / 4;
    if (x >= 0 && x < w && r >= 0 && r < h) {
      daw_screen_put(s, c, y + r, x0 + x, "◆", &s->accent);
    }
  }
  if (!e.n_points) {
    char nm[8];
    if (expr) {
      daw_roll_name(clip->notes[note].pitch, nm, sizeof nm);
    }
    char line[96];
    snprintf(line, sizeof line,
             "%s%sempty: shift+A then Enter, or click to make a point",
             expr ? nm : "", expr ? "'s curve: " : "");
    daw_screen_put_cut(s, c, y + h / 2, x0 + 1, line, w - 1, &s->dim);
  }
  free(e.points);
  const int cc = daw_arr_tick_col(v, s->rtick);
  if (s->rlane_keys && s->pane == PANE_DEVICES && cc >= 0 && cc < w) {
    const int r = daw_ui_env_dot(lane_value(s, note, s->rtick), h) / 4;
    daw_screen_put(s, c, y + (r < h ? r : h - 1), x0 + cc, "▒", &s->sel);
  }
}

static void show(SCREEN *s, DAW_ROLL_LANE l) {
  char name[48];
  s->rlane_on = 1;
  s->rlane = l;
  daw_roll_lane_name(l, 0, name, sizeof name);
  snprintf(s->msg, sizeof s->msg,
           l.kind == DAW_EV_SYSEX
               ? "%s: shift+A its keys (Enter puts a .syx in), shift+E the "
                 "next."
           : l.kind == DAW_EV_EXPR
               ? "%s of the note selected (or at the cursor): shift+A its "
                 "keys (Enter a point), shift+E the next."
               : "%s: shift+A its keys (Enter a point), shift+E the next.",
           name);
}

void daw_screen_roll_lane_next(SCREEN *s, int dir, int row, int col) {
  const DAW_CLIP *c = s->roll_clip;
  DAW_ROLL_LANE ls[64];
  const int n = daw_roll_lanes(c, ls, 64);
  int at = -1; /* the velocities */
  for (int i = 0; s->rlane_on && i < n; i++) {
    at =
        ls[i].kind == s->rlane.kind && ls[i].number == s->rlane.number ? i : at;
  }
  at += dir;
  if (at >= n || (dir < 0 && at < -1 && n == 0)) {
    daw_screen_roll_lane_menu(s, row, col); /* past the last: a new one */
    return;
  }
  if (at < -1) {
    at = n - 1;
  }
  if (at < 0) {
    s->rlane_on = s->rlane_keys = 0;
    snprintf(s->msg, sizeof s->msg, "Velocities.");
    return;
  }
  show(s, ls[at]);
}

void daw_screen_roll_lane_menu(SCREEN *s, int row, int col) {
  int n;
  const DAW_ROLL_LANE *ls = daw_roll_lane_menu(&n);
  CTUI_POPMENU_ITEM *it = s->menu_items;
  s->n_menu_text = 0;
  int k = 0;
  for (int i = 0; i < n && k < 30; i++) {
    char name[48];
    daw_roll_lane_name(ls[i], 0, name, sizeof name);
    size_t first;
    int has = 0;
    if (ls[i].kind == DAW_EV_SYSEX) {
      has = s->roll_clip->n_sysex > 0;
    } else if (ls[i].kind == DAW_EV_EXPR) {
      for (size_t j = 0; j < s->roll_clip->n_ex && !has; j++) {
        has = s->roll_clip->ex[j].dim == ls[i].number;
      }
    } else {
      has =
          daw_clip_ctl_lane(s->roll_clip, ls[i].kind, ls[i].number, &first) > 0;
    }
    it[k++] = (CTUI_POPMENU_ITEM){.label = daw_screen_menu_text(s, "%s", name),
                                  .act = DAW_SCREEN_ACT_ROLL,
                                  .arg = DAW_SCREEN_ROLL_LANE + i,
                                  .flags = has ? CTUI_POPMENU_CHECKED : 0};
    if (i == 3 || i == 3 + DAW_EXPRS) { /* after the SysEx, the curves */
      it[k++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    }
  }
  it[k++] = (CTUI_POPMENU_ITEM){.label = "CC, RPN or NRPN &number...",
                                .act = DAW_SCREEN_ACT_ROLL,
                                .arg = DAW_SCREEN_ROLL_LANE_CC};
  daw_screen_menu_show(s, k, row, col);
}

void daw_screen_roll_lane_pick(SCREEN *s, int act) {
  if (act >= DAW_SCREEN_ROLL_SYX) {
    daw_screen_roll_sysex_pick(s, act); /* the SysEx lane's file */
    return;
  }
  if (act == DAW_SCREEN_ROLL_LANE_CC) {
    s->text_in[0] = '\0';
    s->typing = 1;
    s->typing_for = TYPE_LANE_CC;
    return;
  }
  int n;
  const DAW_ROLL_LANE *ls = daw_roll_lane_menu(&n);
  const int k = act - DAW_SCREEN_ROLL_LANE;
  if (k >= 0 && k < n) {
    show(s, ls[k]);
  }
}

void daw_screen_roll_lane_typed(SCREEN *s) {
  s->typing = 0;
  DAW_ROLL_LANE l;
  if (!daw_roll_lane_parse(s->text_in, &l)) {
    snprintf(s->msg, sizeof s->msg,
             "A CC 0 .. 127, cc14 0 .. 31, rpn or nrpn 0 .. 16383 (or "
             "MSB:LSB).");
    return;
  }
  show(s, l);
}

/* a value step: a 7-bit lane's one step (8 coarse), a 14-bit one's 64, an
 * RPN's or NRPN's its data entry's MSB (128) */
static float step_of(const SCREEN *s, int fine) {
  const int note = is_expr(s) ? expr_note(s) : -1;
  if (note >= 0) {
    return daw_roll_expr_step(s->roll_clip, (size_t)note, s->rlane.number,
                              fine);
  }
  const uint32_t steps = daw_clip_ctl_steps(s->rlane.kind);
  const int param = s->rlane.kind == DAW_EV_RPN || s->rlane.kind == DAW_EV_NRPN;
  const float one = (param         ? 128.0f
                     : steps > 127 ? 64.0f
                                   : 1.0f) /
                    (float)steps;
  return fine ? one : 8.0f * one;
}

int daw_screen_roll_lane_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  const int shift = (k->mods & CTUI_MOD_SHIFT) != 0;
  const int alt = (k->mods & CTUI_MOD_ALT) != 0;
  const int ctrl = (k->mods & CTUI_MOD_CTRL) != 0;
  if (daw_screen_roll_sysex_on(s)) {
    return daw_screen_roll_sysex_key(s, k);
  }
  DAW_ENVELOPE e;
  if (!s->rlane_keys) {
    return 0;
  }
  if (!lane_env(s, &e)) {
    if (!is_expr(s)) {
      return 0;
    }
    /* a note's lane with none: its keys still its own (lane_env said so),
     * plain arrows the cursor's to go onto one */
    if (k->type == CTUI_KEY_ESC) {
      s->rlane_keys = 0;
      return 1;
    }
    const int arrow = k->type == CTUI_KEY_LEFT || k->type == CTUI_KEY_RIGHT;
    return k->type == CTUI_KEY_ENTER || k->type == CTUI_KEY_DELETE ||
           (k->type == CTUI_KEY_CHAR &&
            (k->ch == 'J' || k->ch == 0x7f || k->ch == 0x08)) ||
           ((k->type == CTUI_KEY_UP || k->type == CTUI_KEY_DOWN) && alt) ||
           (arrow && shift && !alt && !ctrl);
  }
  const int64_t zoom = s->roll.time.zoom;
  const int at = daw_ui_env_point_at(&e, s->rtick, zoom);
  int done = 1;
  if (k->type == CTUI_KEY_ENTER && !ctrl) {
    int64_t t = s->rtick;
    const int note = is_expr(s) ? expr_note(s) : -1;
    if (note >= 0) { /* kept to the note */
      const DAW_NOTE *n = &s->roll_clip->notes[note];
      t = t < n->start ? n->start
                       : (t > n->start + n->length ? n->start + n->length : t);
      s->rtick = t;
    }
    daw_ui_env_toggle(NULL, &e, t, (float)lane_value(s, note, t));
    commit(s, &e, "Lane point", 0);
    return 1;
  }
  if ((k->type == CTUI_KEY_UP || k->type == CTUI_KEY_DOWN) && alt) {
    const int dir = k->type == CTUI_KEY_UP ? 1 : -1;
    if (ctrl) {
      const int seg = daw_ui_env_segment(&e, s->rtick);
      if (seg >= 0) {
        float cv = e.points[seg].curve + 0.1f * (float)dir;
        cv = cv < -1.0f ? -1.0f : (cv > 1.0f ? 1.0f : cv);
        daw_ui_env_curve(NULL, &e, (size_t)seg, cv);
        commit(s, &e, "Lane curve", 0);
        return 1;
      }
    } else if (at >= 0) {
      daw_ui_env_move(NULL, &e, (size_t)at, e.points[at].tick,
                      e.points[at].value + (float)dir * step_of(s, shift));
      commit(s, &e, "Lane point value", 0);
      return 1;
    }
    snprintf(s->msg, sizeof s->msg, "No point at the cursor.");
  } else if ((k->type == CTUI_KEY_LEFT || k->type == CTUI_KEY_RIGHT) && shift &&
             !alt && !ctrl) {
    if (at >= 0) {
      const int dir = k->type == CTUI_KEY_LEFT ? -1 : 1;
      const int64_t to = daw_screen_roll_step(s, s->rtick, dir);
      daw_ui_env_move(NULL, &e, (size_t)at, to < 0 ? 0 : to,
                      e.points[at].value);
      s->rtick = e.points[at].tick;
      commit(s, &e, "Move lane point", 0);
      return 1;
    }
    snprintf(s->msg, sizeof s->msg, "No point at the cursor.");
  } else if (k->type == CTUI_KEY_DELETE ||
             (k->type == CTUI_KEY_CHAR && (k->ch == 0x7f || k->ch == 0x08))) {
    if (at >= 0) {
      daw_ui_env_remove(NULL, &e, (size_t)at);
      commit(s, &e, "Delete lane point", 0);
      return 1;
    }
    snprintf(s->msg, sizeof s->msg, "No point at the cursor.");
  } else if (k->type == CTUI_KEY_CHAR && k->ch == 'J') {
    const int seg = daw_ui_env_segment(&e, s->rtick);
    if (seg >= 0) {
      const uint8_t sh = (uint8_t)((e.points[seg].shape + 1) % DAW_AUTO_SHAPES);
      daw_ui_env_set_shape(NULL, &e, (size_t)seg, sh);
      snprintf(s->msg, sizeof s->msg, "%s.", daw_env_shape_label(sh));
      commit(s, &e, "Lane curve type", 0);
      return 1;
    }
    snprintf(s->msg, sizeof s->msg, "Not between two points.");
  } else if (k->type == CTUI_KEY_ESC) {
    s->rlane_keys = 0;
  } else {
    done = 0;
  }
  free(e.points);
  return done;
}

/* the value a cell row of the panel stands for (its middle dot) */
static float row_value(const SCREEN *s, int gr) {
  const int h = daw_screen_roll_panel(s);
  return (float)daw_ui_env_dot_value(gr * 4 + 2, h);
}

void daw_screen_roll_lane_press(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                                int gr, int gc) {
  if (daw_screen_roll_sysex_on(s)) {
    daw_screen_roll_sysex_press(s, m, gc);
    return;
  }
  DAW_ENVELOPE e;
  if (!lane_env(s, &e)) {
    return;
  }
  const DAW_ARR_VIEW *v = &s->roll.time;
  const int64_t col = daw_arr_col_tick(v, gc);
  const int at = daw_ui_env_point_at(&e, col, v->zoom);
  if (m->button == 2) { /* right: the point there out, else a new lane */
    if (at >= 0) {
      daw_ui_env_remove(NULL, &e, (size_t)at);
      commit(s, &e, "Delete lane point", 0);
    } else {
      free(e.points);
      daw_screen_roll_lane_menu(s, m->row, m->col);
    }
    return;
  }
  const int64_t tick =
      daw_screen_snaps(s, 1, m->mods) ? daw_screen_roll_snap(s, col, -1) : col;
  s->rtick = tick;
  s->gesture++;
  if (at >= 0) {
    free(e.points);
    s->ld.on = 1;
    s->ld.at = at;
    ctui_pointer_shape("move");
    return;
  }
  const int k = daw_ui_env_add(NULL, &e, tick, row_value(s, gr));
  commit(s, &e, "Lane point",
         ((uint64_t)(uintptr_t)s->roll_clip * 37u) ^ (s->gesture << 1));
  s->ld.on = k >= 0;
  s->ld.at = k;
}

int daw_screen_roll_lane_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                              int col) {
  daw_screen_roll_check(s);
  if (daw_screen_roll_sysex_on(s)) {
    return daw_screen_roll_sysex_drag(s, m, col);
  }
  DAW_ENVELOPE e;
  if (m->action == CTUI_MOUSE_RELEASE || m->button < 0 || !lane_env(s, &e)) {
    s->ld.on = 0;
    s->gesture++;
    ctui_pointer_shape("default");
    return 1;
  }
  if (m->action != CTUI_MOUSE_MOTION || s->ld.at >= (int)e.n_points) {
    free(e.points);
    return 1;
  }
  const int y0 = s->area_row + 1 + daw_screen_roll_rows(s);
  const int h = daw_screen_roll_panel(s);
  int gr = r - y0;
  gr = gr < 0 ? 0 : (gr >= h ? h - 1 : gr);
  const int64_t t =
      daw_arr_col_tick(&s->roll.time, col - daw_screen_roll_col(s));
  const int64_t tick =
      daw_screen_snaps(s, 1, m->mods) ? daw_screen_roll_snap(s, t, -1) : t;
  daw_ui_env_move(NULL, &e, (size_t)s->ld.at, tick < 0 ? 0 : tick,
                  row_value(s, gr));
  s->rtick = e.points[s->ld.at].tick;
  commit(s, &e, "Move lane point",
         ((uint64_t)(uintptr_t)s->roll_clip * 37u) ^ (s->gesture << 1));
  return 1;
}
