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

int daw_screen_roll_panel(const SCREEN *screen) {
  if (!screen->rlane_on) {
    return 1;
  }

  return screen->area_h >= 14 ? 4 : (screen->area_h >= 8 ? 2 : 1);
}

static void lane_changed(SCREEN *screen) {
  daw_screen_reinstall(screen);
  if (screen->p->looping) {
    daw_engine_loop(screen->e, 1, screen->p->loop[0], screen->p->loop[1]);
  }
}

static int is_expr(const SCREEN *screen) {
  return screen->rlane_on && screen->rlane.kind == DAW_EV_EXPR;
}

/* an expression lane's note (roll.h's daw_roll_expr_note), -1 none */
static int expr_note(const SCREEN *screen) {
  return daw_roll_expr_note(screen->roll_clip, &screen->rsel, screen->rpitch,
                            screen->rtick);
}

/* the lane shown as an envelope (its points the caller's); 0 none or out
 * of memory. An expression lane's note is selected alone: an edit keeps
 * to it wherever the cursor goes. */
static int lane_env(SCREEN *screen, DAW_ENVELOPE *env) {
  DAW_CLIP *clip = screen->roll_clip;
  if (!screen->rlane_on || !clip || clip->sample ||
      screen->rlane.kind == DAW_EV_SYSEX) {
    return 0;
  }

  if (!is_expr(screen)) {
    return daw_roll_lane_env(clip, screen->rlane, env);
  }

  const int note = expr_note(screen);
  if (note < 0) {
    snprintf(screen->msg, sizeof screen->msg,
             "No note: select one, or put the cursor on one.");
    return 0;
  }

  if (daw_roll_sel_fit(&screen->rsel, clip->n_notes)) {
    daw_roll_sel_clear(&screen->rsel);
    screen->rsel.on[note] = 1;
  }

  return daw_roll_expr_env(clip, (size_t)note, screen->rlane.number, env);
}

/* `env` stored as the lane, as one command labelled `label`; `env` freed */
static void commit(SCREEN *screen, DAW_ENVELOPE *env, const char *label,
                   uint64_t merge) {
  if (merge) {
    daw_edit_begin(screen->h, label, merge);
  }

  else {
    daw_screen_edit(screen, label);
  }

  const int note = is_expr(screen) ? expr_note(screen) : -1;
  if (is_expr(screen) ? note < 0 || !daw_roll_expr_store(
                                        screen->h, screen->roll_clip,
                                        (size_t)note, screen->rlane.number, env)
                      : !daw_roll_lane_store(screen->h, screen->roll_clip,
                                             screen->rlane, env)) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
  }

  daw_screen_done(screen);
  free(env->points);
  lane_changed(screen);
}

/* the lane's value (0..1) at tick, its rest's when it has no points (an
 * expression lane's of note) */
static double lane_value(const SCREEN *screen, int note, int64_t tick) {
  const DAW_CLIP *clip = screen->roll_clip;
  const DAW_ROLL_LANE lane = screen->rlane;

  if (lane.kind == DAW_EV_EXPR) {
    return note < 0 ? 0.0
                    : daw_roll_expr_at(clip, (size_t)note, lane.number, tick);
  }

  size_t first;
  const size_t len = daw_clip_ctl_lane(clip, lane.kind, lane.number, &first);
  const double value = daw_clip_ctl_at(clip->ctls + first, len, tick);

  return value < 0.0 ? daw_roll_lane_rest(lane) : value;
}

void daw_screen_roll_lane_draw(SCREEN *screen, CTUI_COMPOSITOR *comp, int y) {
  if (daw_screen_roll_sysex_on(screen)) {
    daw_screen_roll_sysex_draw(screen, comp, y);
    return;
  }

  const DAW_CLIP *clip = screen->roll_clip;
  const int h = daw_screen_roll_panel(screen);
  const int w = daw_screen_roll_w(screen);
  const int x0 = daw_screen_roll_col(screen);
  const DAW_ARR_VIEW *view = &screen->roll.time;
  const int expr = is_expr(screen);
  const int note = expr ? expr_note(screen) : -1;
  char name[32];
  char val[16];

  daw_roll_lane_name(screen->rlane, 1, name, sizeof name);
  for (int r = 0; r < h; r++) {
    daw_screen_fill(screen, comp, y + r, screen->area_col, DAW_ROLL_KEYS_W, " ",
                    &screen->text);
    daw_screen_fill(screen, comp, y + r, x0, w, " ", &screen->frame);
  }

  daw_screen_put_cut(screen, comp, y, screen->area_col, name, DAW_ROLL_KEYS_W,
                     screen->rlane_keys ? &screen->sel : &screen->dim);
  if (expr && note < 0) {
    daw_screen_put_cut(screen, comp, y + h / 2, x0 + 1,
                       "no note: select one, or put the cursor on one", w - 1,
                       &screen->dim);
    return;
  }

  if (expr) {
    daw_roll_expr_text(clip, (size_t)note, screen->rlane.number, screen->rtick,
                       val, sizeof val);
  }

  else {
    daw_roll_lane_text(screen->rlane, lane_value(screen, note, screen->rtick),
                       val, sizeof val);
  }

  if (h > 1) {
    daw_screen_put_cut(screen, comp, y + 1, screen->area_col, val,
                       DAW_ROLL_KEYS_W, &screen->text);
  }

  static unsigned char bits[1 << 14];
  DAW_ENVELOPE env;

  if (w <= 0 || w * h > (int)sizeof bits ||
      !(expr ? daw_roll_expr_env(clip, (size_t)note, screen->rlane.number, &env)
             : daw_roll_lane_env(clip, screen->rlane, &env))) {
    return;
  }

  /* an expression's line along its note alone */
  const int64_t lo = expr ? clip->notes[note].start : INT64_MIN;
  const int64_t hi = expr ? lo + clip->notes[note].length : INT64_MAX;
  memset(bits, 0, (size_t)w * (size_t)h);
  /* two dots a cell, joined down to the last so a steep line stays whole */
  int prev = -1;

  for (int x = 0; env.n_points && x < 2 * w; x++) {
    const int64_t tick =
        daw_arr_col_tick(view, x / 2) + view->zoom * (2 * (x & 1) + 1) / 4;
    if (tick < lo || tick >= hi) {
      prev = -1;
      continue;
    }

    const int d = daw_ui_env_dot(lane_value(screen, note, tick), h);
    const int a = prev < 0 ? d : (prev < d ? prev + 1 : d);
    const int b = prev < 0 ? d : (prev > d ? prev - 1 : d);

    for (int k = a; k <= b; k++) {
      daw_screen_dot(bits, w, x, k);
    }

    prev = d;
  }

  for (int r = 0; r < h; r++) {
    for (int x = 0; x < w; x++) {
      const unsigned bit = bits[r * w + x];
      if (bit) {
        char glyph[4];
        daw_screen_braille(glyph, bit);
        daw_screen_put(screen, comp, y + r, x0 + x, glyph, &screen->accent);
      }
    }
  }

  for (size_t i = 0; i < env.n_points; i++) {
    const int x = daw_arr_tick_col(view, env.points[i].tick);
    const int row = daw_ui_env_dot(env.points[i].value, h) / 4;

    if (x >= 0 && x < w && row >= 0 && row < h) {
      daw_screen_put(screen, comp, y + row, x0 + x, "◆", &screen->accent);
    }
  }

  if (!env.n_points) {
    char nm[8];
    if (expr) {
      daw_roll_name(clip->notes[note].pitch, nm, sizeof nm);
    }

    char line[96];
    snprintf(line, sizeof line,
             "%s%sempty: shift+A then Enter, or click to make a point",
             expr ? nm : "", expr ? "'s curve: " : "");
    daw_screen_put_cut(screen, comp, y + h / 2, x0 + 1, line, w - 1,
                       &screen->dim);
  }

  free(env.points);
  const int cc = daw_arr_tick_col(view, screen->rtick);

  if (screen->rlane_keys && screen->pane == PANE_DEVICES && cc >= 0 && cc < w) {
    const int row =
        daw_ui_env_dot(lane_value(screen, note, screen->rtick), h) / 4;
    daw_screen_put(screen, comp, y + (row < h ? row : h - 1), x0 + cc, "▒",
                   &screen->sel);
  }
}

static void show(SCREEN *screen, DAW_ROLL_LANE lane) {
  char name[48];
  screen->rlane_on = 1;
  screen->rlane = lane;
  daw_roll_lane_name(lane, 0, name, sizeof name);
  snprintf(screen->msg, sizeof screen->msg,
           lane.kind == DAW_EV_SYSEX
               ? "%s: shift+A its keys (Enter puts a .syx in), shift+E the "
                 "next."
           : lane.kind == DAW_EV_EXPR
               ? "%s of the note selected (or at the cursor): shift+A its "
                 "keys (Enter a point), shift+E the next."
               : "%s: shift+A its keys (Enter a point), shift+E the next.",
           name);
}

void daw_screen_roll_lane_next(SCREEN *screen, int dir, int row, int col) {
  const DAW_CLIP *clip = screen->roll_clip;
  DAW_ROLL_LANE ls[64];
  const int count = daw_roll_lanes(clip, ls, 64);
  int at = -1; /* the velocities */

  for (int i = 0; screen->rlane_on && i < count; i++) {
    at =
        ls[i].kind == screen->rlane.kind && ls[i].number == screen->rlane.number
            ? i
            : at;
  }

  at += dir;
  if (at >= count || (dir < 0 && at < -1 && count == 0)) {
    daw_screen_roll_lane_menu(screen, row, col); /* past the last: a new one */
    return;
  }

  if (at < -1) {
    at = count - 1;
  }

  if (at < 0) {
    screen->rlane_on = screen->rlane_keys = 0;
    snprintf(screen->msg, sizeof screen->msg, "Velocities.");
    return;
  }

  show(screen, ls[at]);
}

void daw_screen_roll_lane_menu(SCREEN *screen, int row, int col) {
  int count;
  const DAW_ROLL_LANE *ls = daw_roll_lane_menu(&count);
  CTUI_POPMENU_ITEM *items = screen->menu_items;
  screen->n_menu_text = 0;
  int total = 0;

  for (int i = 0; i < count && total < 30; i++) {
    char name[48];
    daw_roll_lane_name(ls[i], 0, name, sizeof name);
    size_t first;
    int has = 0;

    if (ls[i].kind == DAW_EV_SYSEX) {
      has = screen->roll_clip->n_sysex > 0;
    }

    else if (ls[i].kind == DAW_EV_EXPR) {
      for (size_t j = 0; j < screen->roll_clip->n_ex && !has; j++) {
        has = screen->roll_clip->ex[j].dim == ls[i].number;
      }
    }

    else {
      has = daw_clip_ctl_lane(screen->roll_clip, ls[i].kind, ls[i].number,
                              &first) > 0;
    }

    items[total++] =
        (CTUI_POPMENU_ITEM){.label = daw_screen_menu_text(screen, "%s", name),
                            .act = DAW_SCREEN_ACT_ROLL,
                            .arg = DAW_SCREEN_ROLL_LANE + i,
                            .flags = has ? CTUI_POPMENU_CHECKED : 0};
    if (i == 3 || i == 3 + DAW_EXPRS) {
      /* after the SysEx, the curves */
      items[total++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
    }
  }

  items[total++] = (CTUI_POPMENU_ITEM){.label = "CC, RPN or NRPN &number...",
                                       .act = DAW_SCREEN_ACT_ROLL,
                                       .arg = DAW_SCREEN_ROLL_LANE_CC};
  daw_screen_menu_show(screen, total, row, col);
}

void daw_screen_roll_lane_pick(SCREEN *screen, int act) {
  if (act >= DAW_SCREEN_ROLL_SYX) {
    daw_screen_roll_sysex_pick(screen, act); /* the SysEx lane's file */
    return;
  }

  if (act == DAW_SCREEN_ROLL_LANE_CC) {
    screen->text_in[0] = '\0';
    screen->typing = 1;
    screen->typing_for = TYPE_LANE_CC;

    return;
  }

  int count;
  const DAW_ROLL_LANE *ls = daw_roll_lane_menu(&count);
  const int idx = act - DAW_SCREEN_ROLL_LANE;

  if (idx >= 0 && idx < count) {
    show(screen, ls[idx]);
  }
}

void daw_screen_roll_lane_typed(SCREEN *screen) {
  screen->typing = 0;
  DAW_ROLL_LANE lane;

  if (!daw_roll_lane_parse(screen->text_in, &lane)) {
    snprintf(screen->msg, sizeof screen->msg,
             "A CC 0 .. 127, cc14 0 .. 31, rpn or nrpn 0 .. 16383 (or "
             "MSB:LSB).");
    return;
  }

  show(screen, lane);
}

/* a value step: a 7-bit lane's one step (8 coarse), a 14-bit one's 64, an
 * RPN's or NRPN's its data entry's MSB (128) */
static float step_of(const SCREEN *screen, int fine) {
  const int note = is_expr(screen) ? expr_note(screen) : -1;
  if (note >= 0) {
    return daw_roll_expr_step(screen->roll_clip, (size_t)note,
                              screen->rlane.number, fine);
  }

  const uint32_t steps = daw_clip_ctl_steps(screen->rlane.kind);
  const int param =
      screen->rlane.kind == DAW_EV_RPN || screen->rlane.kind == DAW_EV_NRPN;
  const float one = (param         ? 128.0f
                     : steps > 127 ? 64.0f
                                   : 1.0f) /
                    (float)steps;

  return fine ? one : 8.0f * one;
}

int daw_screen_roll_lane_key(SCREEN *screen,
                             const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  const int shift = (keypress->mods & CTUI_MOD_SHIFT) != 0;
  const int alt = (keypress->mods & CTUI_MOD_ALT) != 0;
  const int ctrl = (keypress->mods & CTUI_MOD_CTRL) != 0;

  if (daw_screen_roll_sysex_on(screen)) {
    return daw_screen_roll_sysex_key(screen, keypress);
  }

  DAW_ENVELOPE env;
  if (!screen->rlane_keys) {
    return 0;
  }

  if (!lane_env(screen, &env)) {
    if (!is_expr(screen)) {
      return 0;
    }

    /* a note's lane with none: its keys still its own (lane_env said so),
     * plain arrows the cursor's to go onto one */
    if (keypress->type == CTUI_KEY_ESC) {
      screen->rlane_keys = 0;
      return 1;
    }

    const int arrow =
        keypress->type == CTUI_KEY_LEFT || keypress->type == CTUI_KEY_RIGHT;
    return keypress->type == CTUI_KEY_ENTER ||
           keypress->type == CTUI_KEY_DELETE ||
           (keypress->type == CTUI_KEY_CHAR &&
            (keypress->ch == 'J' || keypress->ch == 0x7f ||
             keypress->ch == 0x08)) ||
           ((keypress->type == CTUI_KEY_UP ||
             keypress->type == CTUI_KEY_DOWN) &&
            alt) ||
           (arrow && shift && !alt && !ctrl);
  }

  const int64_t zoom = screen->roll.time.zoom;
  const int at = daw_ui_env_point_at(&env, screen->rtick, zoom);
  int done = 1;

  if (keypress->type == CTUI_KEY_ENTER && !ctrl) {
    int64_t rtick = screen->rtick;
    const int note = is_expr(screen) ? expr_note(screen) : -1;

    if (note >= 0) {
      /* kept to the note */
      const DAW_NOTE *this_note = &screen->roll_clip->notes[note];
      rtick = rtick < this_note->start
                  ? this_note->start
                  : (rtick > this_note->start + this_note->length
                         ? this_note->start + this_note->length
                         : rtick);
      screen->rtick = rtick;
    }

    daw_ui_env_toggle(NULL, &env, rtick,
                      (float)lane_value(screen, note, rtick));
    commit(screen, &env, "Lane point", 0);
    return 1;
  }

  if ((keypress->type == CTUI_KEY_UP || keypress->type == CTUI_KEY_DOWN) &&
      alt) {
    const int dir = keypress->type == CTUI_KEY_UP ? 1 : -1;
    if (ctrl) {
      const int seg = daw_ui_env_segment(&env, screen->rtick);
      if (seg >= 0) {
        float cv = env.points[seg].curve + 0.1f * (float)dir;
        cv = cv < -1.0f ? -1.0f : (cv > 1.0f ? 1.0f : cv);
        daw_ui_env_curve(NULL, &env, (size_t)seg, cv);
        commit(screen, &env, "Lane curve", 0);

        return 1;
      }
    }

    else if (at >= 0) {
      daw_ui_env_move(NULL, &env, (size_t)at, env.points[at].tick,
                      env.points[at].value +
                          (float)dir * step_of(screen, shift));
      commit(screen, &env, "Lane point value", 0);
      return 1;
    }

    snprintf(screen->msg, sizeof screen->msg, "No point at the cursor.");
  }

  else if ((keypress->type == CTUI_KEY_LEFT ||
            keypress->type == CTUI_KEY_RIGHT) &&
           shift && !alt && !ctrl) {
    if (at >= 0) {
      const int dir = keypress->type == CTUI_KEY_LEFT ? -1 : 1;
      const int64_t to = daw_screen_roll_step(screen, screen->rtick, dir);

      daw_ui_env_move(NULL, &env, (size_t)at, to < 0 ? 0 : to,
                      env.points[at].value);
      screen->rtick = env.points[at].tick;
      commit(screen, &env, "Move lane point", 0);

      return 1;
    }

    snprintf(screen->msg, sizeof screen->msg, "No point at the cursor.");
  }

  else if (keypress->type == CTUI_KEY_DELETE ||
           (keypress->type == CTUI_KEY_CHAR &&
            (keypress->ch == 0x7f || keypress->ch == 0x08))) {
    if (at >= 0) {
      daw_ui_env_remove(NULL, &env, (size_t)at);
      commit(screen, &env, "Delete lane point", 0);
      return 1;
    }

    snprintf(screen->msg, sizeof screen->msg, "No point at the cursor.");
  }

  else if (keypress->type == CTUI_KEY_CHAR && keypress->ch == 'J') {
    const int seg = daw_ui_env_segment(&env, screen->rtick);
    if (seg >= 0) {
      const uint8_t sh =
          (uint8_t)((env.points[seg].shape + 1) % DAW_AUTO_SHAPES);
      daw_ui_env_set_shape(NULL, &env, (size_t)seg, sh);
      snprintf(screen->msg, sizeof screen->msg, "%s.", daw_env_shape_label(sh));
      commit(screen, &env, "Lane curve type", 0);

      return 1;
    }

    snprintf(screen->msg, sizeof screen->msg, "Not between two points.");
  }

  else if (keypress->type == CTUI_KEY_ESC) {
    screen->rlane_keys = 0;
  }

  else {
    done = 0;
  }

  free(env.points);
  return done;
}

/* the value a cell row of the panel stands for (its middle dot) */
static float row_value(const SCREEN *screen, int grid_row) {
  const int h = daw_screen_roll_panel(screen);
  return (float)daw_ui_env_dot_value(grid_row * 4 + 2, h);
}

void daw_screen_roll_lane_press(SCREEN *screen,
                                const CTUI_MOUSE_EVENT_DATA *mouse,
                                int grid_row, int grid_col) {
  if (daw_screen_roll_sysex_on(screen)) {
    daw_screen_roll_sysex_press(screen, mouse, grid_col);
    return;
  }

  DAW_ENVELOPE env;
  if (!lane_env(screen, &env)) {
    return;
  }

  const DAW_ARR_VIEW *view = &screen->roll.time;
  const int64_t col = daw_arr_col_tick(view, grid_col);
  const int at = daw_ui_env_point_at(&env, col, view->zoom);

  if (mouse->button == 2) {
    /* right: the point there out, else a new lane */
    if (at >= 0) {
      daw_ui_env_remove(NULL, &env, (size_t)at);
      commit(screen, &env, "Delete lane point", 0);
    }

    else {
      free(env.points);
      daw_screen_roll_lane_menu(screen, mouse->row, mouse->col);
    }

    return;
  }

  const int64_t tick = daw_screen_snaps(screen, 1, mouse->mods)
                           ? daw_screen_roll_snap(screen, col, -1)
                           : col;
  screen->rtick = tick;
  screen->gesture++;

  if (at >= 0) {
    free(env.points);
    screen->ld.on = 1;
    screen->ld.at = at;
    ctui_pointer_shape("move");

    return;
  }

  const int idx = daw_ui_env_add(NULL, &env, tick, row_value(screen, grid_row));
  commit(screen, &env, "Lane point",
         ((uint64_t)(uintptr_t)screen->roll_clip * 37u) ^
             (screen->gesture << 1));
  screen->ld.on = idx >= 0;
  screen->ld.at = idx;
}

int daw_screen_roll_lane_drag(SCREEN *screen,
                              const CTUI_MOUSE_EVENT_DATA *mouse, int row,
                              int col) {
  daw_screen_roll_check(screen);
  if (daw_screen_roll_sysex_on(screen)) {
    return daw_screen_roll_sysex_drag(screen, mouse, col);
  }

  DAW_ENVELOPE env;
  if (mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0 ||
      !lane_env(screen, &env)) {
    screen->ld.on = 0;
    screen->gesture++;
    ctui_pointer_shape("default");

    return 1;
  }

  if (mouse->action != CTUI_MOUSE_MOTION ||
      screen->ld.at >= (int)env.n_points) {
    free(env.points);
    return 1;
  }

  const int y0 = screen->area_row + 1 + daw_screen_roll_rows(screen);
  const int h = daw_screen_roll_panel(screen);
  int grid_row = row - y0;
  grid_row = grid_row < 0 ? 0 : (grid_row >= h ? h - 1 : grid_row);
  const int64_t tick_at =
      daw_arr_col_tick(&screen->roll.time, col - daw_screen_roll_col(screen));
  const int64_t tick = daw_screen_snaps(screen, 1, mouse->mods)
                           ? daw_screen_roll_snap(screen, tick_at, -1)
                           : tick_at;

  daw_ui_env_move(NULL, &env, (size_t)screen->ld.at, tick < 0 ? 0 : tick,
                  row_value(screen, grid_row));
  screen->rtick = env.points[screen->ld.at].tick;
  commit(screen, &env, "Move lane point",
         ((uint64_t)(uintptr_t)screen->roll_clip * 37u) ^
             (screen->gesture << 1));

  return 1;
}
