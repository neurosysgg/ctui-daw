#define _POSIX_C_SOURCE 200809L

/* The piano roll's edits (roll_view.c draws it): its keys, the menus'
 * actions and the mouse, every edit a command. */

#include "screen_internal.h"

/* --- edits -------------------------------------------------------------- */

/* after an edit of the notes: the song again, the selection in step */
static void notes_changed(SCREEN *s) {
  daw_roll_sel_fit(&s->rsel, s->roll_clip->n_notes);
  daw_screen_reinstall(s);
  if (s->p->looping) {
    daw_engine_loop(s->e, 1, s->p->loop[0], s->p->loop[1]);
  }
}

/* the rubber band's and the notes' clipboard's memory, the program's end */
void daw_screen_roll_free(SCREEN *s) {
  daw_roll_sel_free(&s->band.base);
  daw_clip_free(s->notes_board);
  s->notes_board = NULL;
}

/* the notes an edit takes: the selected, else the one at the cursor
 * (selected for it); 0 if there's none */
static int targets(SCREEN *s) {
  DAW_CLIP *c = s->roll_clip;
  daw_roll_sel_fit(&s->rsel, c->n_notes);
  if (daw_roll_sel_count(&s->rsel)) {
    return 1;
  }
  const int at = daw_roll_note_at(c, s->rpitch, s->rtick);
  if (at < 0) {
    snprintf(s->msg, sizeof s->msg,
             "No note at the cursor (Enter makes one; ctrl+A selects all).");
    return 0;
  }
  s->rsel.on[at] = 1;
  return 1;
}

/* one note of the selection heard (the lowest), as Ableton previews */
static void hear(SCREEN *s) {
  const DAW_CLIP *c = s->roll_clip;
  int lo = 128;
  for (size_t i = 0; i < c->n_notes && i < s->rsel.n; i++) {
    if (s->rsel.on[i] && c->notes[i].pitch < lo) {
      lo = c->notes[i].pitch;
    }
  }
  if (lo <= 127) {
    daw_screen_preview(s, (uint8_t)lo);
  }
}

/* the first selected note, -1 none: a move keeps the selected notes in
 * order and takes none out, so it's the same note before and after */
static int first_sel(const SCREEN *s) {
  for (size_t i = 0; i < s->rsel.n && i < s->roll_clip->n_notes; i++) {
    if (s->rsel.on[i]) {
      return (int)i;
    }
  }
  return -1;
}

/* the notes selected moved by (dt, dp), the cursor by what they did
 * (the move clamps them as a block) */
static int move_sel(SCREEN *s, int64_t dt, int dp) {
  const DAW_CLIP *c = s->roll_clip;
  const int f = first_sel(s);
  const DAW_NOTE was = f >= 0 ? c->notes[f] : (DAW_NOTE){0};
  int did = daw_roll_move(s->h, s->roll_clip, &s->rsel, dt, dp);
  const int g = first_sel(s);
  if (did && f >= 0 && g >= 0) {
    s->rtick += c->notes[g].start - was.start;
    s->rpitch += (int)c->notes[g].pitch - (int)was.pitch;
  }
  s->rtick = s->rtick < 0 ? 0 : s->rtick;
  s->rpitch = s->rpitch < 0 ? 0 : (s->rpitch > 127 ? 127 : s->rpitch);
  return did;
}

/* the same by degrees of the song's key (locked: an octave stays one) */
static int move_sel_key(SCREEN *s, int64_t dt, int steps) {
  const DAW_CLIP *c = s->roll_clip;
  const int f = first_sel(s);
  const DAW_NOTE was = f >= 0 ? c->notes[f] : (DAW_NOTE){0};
  int did = daw_roll_move_key(s->h, s->roll_clip, &s->rsel, dt, steps,
                              s->p->key_root, s->p->key_scale);
  const int g = first_sel(s);
  if (did && f >= 0 && g >= 0) {
    s->rtick += c->notes[g].start - was.start;
    s->rpitch += (int)c->notes[g].pitch - (int)was.pitch;
  }
  s->rtick = s->rtick < 0 ? 0 : s->rtick;
  s->rpitch = s->rpitch < 0 ? 0 : (s->rpitch > 127 ? 127 : s->rpitch);
  return did;
}

static void moved(SCREEN *s, int64_t dt, int dp) {
  if (!targets(s)) {
    return;
  }
  daw_screen_edit(s, dp ? "Transpose notes" : "Move notes");
  const int by_key = daw_screen_roll_locked(s) && dp && dp % 12;
  int did = by_key ? move_sel_key(s, dt, dp) : move_sel(s, dt, dp);
  daw_screen_done(s);
  if (did) {
    notes_changed(s);
    if (dp) {
      hear(s);
    }
  }
}

static void sized(SCREEN *s, int64_t d) {
  if (!targets(s)) {
    return;
  }
  daw_screen_edit(s, "Resize notes");
  int did = daw_roll_resize(s->h, s->roll_clip, &s->rsel, d,
                            DAW_PPQN / 16 > 0 ? DAW_PPQN / 16 : 1);
  daw_screen_done(s);
  if (did) {
    notes_changed(s);
  }
}

/* Enter: a note at the cursor a grid step long, or the one there out */
static void toggle_note(SCREEN *s) {
  DAW_CLIP *c = s->roll_clip;
  const int at = daw_roll_note_at(c, s->rpitch, s->rtick);
  if (at >= 0) {
    daw_roll_sel_fit(&s->rsel, c->n_notes);
    daw_roll_sel_clear(&s->rsel);
    s->rsel.on[at] = 1;
    daw_screen_edit(s, "Delete note");
    daw_roll_remove(s->h, c, &s->rsel);
  } else {
    const int64_t a = daw_screen_roll_snap(s, s->rtick, -1);
    const int64_t b = daw_screen_roll_step(s, a, 1);
    s->rpitch = daw_screen_roll_new_pitch(s, s->rpitch);
    daw_screen_edit(s, "Add note");
    daw_roll_add(s->h, c, &s->rsel, a, b - a, s->rpitch,
                 s->keys.velocity / 127.0f, 1);
    daw_screen_preview(s, (uint8_t)s->rpitch);
  }
  daw_screen_done(s);
  notes_changed(s);
}

static void remove_notes(SCREEN *s) {
  if (!targets(s)) {
    return;
  }
  daw_screen_edit(s, "Delete notes");
  daw_roll_remove(s->h, s->roll_clip, &s->rsel);
  daw_screen_done(s);
  notes_changed(s);
}

static void velocity(SCREEN *s, float d) {
  if (!targets(s)) {
    return;
  }
  /* a run of steps one undo */
  daw_edit_begin(s->h, "Note velocity",
                 ((uint64_t)(uintptr_t)s->roll_clip * 31u) ^ (s->gesture << 1) ^
                     0x5u);
  daw_roll_velocity(s->h, s->roll_clip, &s->rsel, d, 1);
  daw_screen_done(s);
  notes_changed(s);
}

/* step input (d4c, Ableton's): a note played -- the keyboard or MIDI in
 * -- while the roll shows a MIDI clip of an armed track, stopped, goes
 * in at the cursor a grid step long; the cursor steps on once the chord
 * is let go */
void daw_screen_step_note(SCREEN *s, int on, uint8_t pitch, float velocity) {
  DAW_TRACK *t = daw_screen_track(s);
  DAW_CLIP *c = s->roll_clip;
  if (s->detail != DETAIL_CLIP || !c || c->sample || !t || !t->arm ||
      !daw_screen_listens(s, t->id) || s->st.playing || s->rec ||
      daw_arr_clip_index(t, c) < 0) {
    s->step = (DAW_UI_STEP){0};
    return;
  }
  if (on) {
    const int64_t a = daw_screen_roll_snap(s, s->rtick, -1);
    daw_screen_edit(s, "Step input");
    daw_roll_add(s->h, c, &s->rsel, a, daw_screen_roll_step(s, a, 1) - a, pitch,
                 velocity, 0);
    daw_screen_done(s);
    notes_changed(s);
  }
  if (daw_ui_step_input(&s->step, on, pitch)) {
    s->rtick =
        daw_screen_roll_step(s, daw_screen_roll_snap(s, s->rtick, -1), 1);
    daw_roll_reveal(&s->roll, s->rpitch, s->rtick, daw_screen_roll_rows(s),
                    daw_screen_roll_w(s));
  }
}

/* the selected (or the one at the cursor) kept as the notes' clipboard,
 * apart from the clips' so a paste lands in any clip; cut: taken out */
static void copy_notes(SCREEN *s, int cut) {
  DAW_CLIP *c = s->roll_clip;
  if (!targets(s)) {
    return;
  }
  DAW_CLIP *board = daw_roll_copy(c, &s->rsel);
  if (!board) {
    return;
  }
  daw_clip_free(s->notes_board);
  s->notes_board = board;
  const size_t n = board->n_notes;
  if (cut) {
    remove_notes(s);
  }
  snprintf(s->msg, sizeof s->msg, "%zu note%s %s.", n, n == 1 ? "" : "s",
           cut ? "cut" : "copied");
}

/* at the cursor, the copies selected */
static void paste_notes(SCREEN *s) {
  if (!s->notes_board) {
    snprintf(s->msg, sizeof s->msg, "No notes copied.");
    return;
  }
  daw_screen_edit(s, "Paste notes");
  daw_roll_paste(s->h, s->roll_clip, &s->rsel, s->notes_board, s->rtick);
  daw_screen_done(s);
  notes_changed(s);
}

/* --- keys --------------------------------------------------------------- */

int daw_screen_roll_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  daw_screen_roll_check(s); /* the clip may have gone since the frame */
  DAW_CLIP *c = s->detail == DETAIL_CLIP ? s->roll_clip : NULL;
  if (!c) {
    return 0;
  }
  if (c->sample) {
    return daw_screen_clip_key(s, k);
  }
  const int shift = (k->mods & CTUI_MOD_SHIFT) != 0;
  const int alt = (k->mods & CTUI_MOD_ALT) != 0;
  const int ctrl = (k->mods & CTUI_MOD_CTRL) != 0;
  const int rows = daw_screen_roll_rows(s), w = daw_screen_roll_w(s);
  if (daw_screen_roll_lane_key(s, k)) {
    return 1; /* the lane's, while it has the keys */
  }
  if (daw_screen_grid_key(s, 1, k)) {
    return 1;
  }
  switch (k->type) {
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN: {
    const int dir = k->type == CTUI_KEY_UP ? 1 : -1;
    if (ctrl) {
      velocity(s, dir * 0.1f);
    } else if (shift || alt) {
      moved(s, 0, dir * (alt ? 12 : 1));
    } else {
      /* locked: through the pitches in key */
      const int to =
          daw_screen_roll_locked(s)
              ? daw_scale_step(s->p->key_root, s->p->key_scale, s->rpitch, dir)
              : s->rpitch + dir;
      s->rpitch = to < 0 ? s->rpitch : (to > 127 ? 127 : to);
      s->gesture++;
    }
    daw_roll_reveal(&s->roll, s->rpitch, s->rtick, rows, w);
    return 1;
  }
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT: {
    const int dir = k->type == CTUI_KEY_LEFT ? -1 : 1;
    if (shift) {
      moved(s, daw_screen_roll_step(s, s->rtick, dir) - s->rtick, 0);
    } else if (alt) {
      const DAW_ARR_GRID g = daw_screen_roll_grid(s);
      sized(s, dir * (g.bars ? daw_arr_bar_ticks(s->p, c->start) * g.bars
                             : g.ticks));
    } else if (ctrl) {
      /* to the next / previous note's start */
      int64_t best = s->rtick;
      for (size_t i = 0; i < c->n_notes; i++) {
        const int64_t t = c->notes[i].start;
        if (dir > 0 ? t > s->rtick && (best == s->rtick || t < best)
                    : t < s->rtick && (best == s->rtick || t > best)) {
          best = t;
        }
      }
      s->rtick = best;
    } else {
      s->rtick = daw_screen_roll_step(s, s->rtick, dir);
    }
    s->rtick = s->rtick < 0 ? 0 : s->rtick;
    s->gesture++;
    daw_roll_reveal(&s->roll, s->rpitch, s->rtick, rows, w);
    return 1;
  }
  case CTUI_KEY_HOME:
    s->rtick = 0;
    daw_roll_reveal(&s->roll, s->rpitch, s->rtick, rows, w);
    return 1;
  case CTUI_KEY_END:
    s->rtick = c->length;
    daw_roll_reveal(&s->roll, s->rpitch, s->rtick, rows, w);
    return 1;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    s->rpitch += k->type == CTUI_KEY_PGUP ? 12 : -12;
    s->rpitch = s->rpitch < 0 ? 0 : (s->rpitch > 127 ? 127 : s->rpitch);
    daw_roll_reveal(&s->roll, s->rpitch, s->rtick, rows, w);
    return 1;
  case CTUI_KEY_ENTER:
    toggle_note(s);
    return 1;
  case CTUI_KEY_DELETE:
    remove_notes(s);
    return 1;
  case CTUI_KEY_ESC:
    if (daw_roll_sel_count(&s->rsel)) {
      daw_roll_sel_clear(&s->rsel);
    } else {
      s->pane = PANE_ARRANGE;
    }
    return 1;
  case CTUI_KEY_TAB:
    s->pane = PANE_ARRANGE;
    return 1;
  case CTUI_KEY_CHAR:
    break;
  default:
    return 0;
  }
  switch (k->ch) {
  case 0x7f:
  case 0x08:
    remove_notes(s);
    return 1;
  case 'b': /* draw mode (Ableton's B) */
    daw_screen_roll_act(s, DAW_SCREEN_ROLL_DRAW);
    return 1;
  case 'E': /* the panel's next lane (m2) */
    daw_screen_roll_lane_next(s, 1, s->area_row + 1 + rows,
                              daw_screen_roll_col(s));
    return 1;
  case 'A': /* the keys to the lane shown / the notes */
    if (!s->rlane_on) {
      snprintf(s->msg, sizeof s->msg,
               "The velocities: shift+E shows a lane first.");
    } else {
      s->rlane_keys = !s->rlane_keys;
      snprintf(s->msg, sizeof s->msg,
               s->rlane_keys ? "The lane's keys: Enter a point, alt+↑ ↓ its "
                               "value, shift+J its curve, Esc the notes."
                             : "The notes' keys.");
    }
    return 1;
  case 0x01: /* ctrl+A */
    daw_roll_sel_fit(&s->rsel, c->n_notes);
    if (s->rsel.n) {
      memset(s->rsel.on, 1, s->rsel.n);
    }
    return 1;
  case 0x03: /* ctrl+C */
    copy_notes(s, 0);
    return 1;
  case 0x18: /* ctrl+X */
    copy_notes(s, 1);
    return 1;
  case 0x16: /* ctrl+V */
    paste_notes(s);
    return 1;
  case 0x04: /* ctrl+D */
    if (targets(s)) {
      daw_screen_edit(s, "Duplicate notes");
      daw_roll_duplicate(s->h, c, &s->rsel);
      daw_screen_done(s);
      notes_changed(s);
    }
    return 1;
  case 0x15: /* ctrl+U */
    daw_roll_sel_fit(&s->rsel, c->n_notes);
    if (!daw_roll_sel_count(&s->rsel) && s->rsel.n) {
      memset(s->rsel.on, 1, s->rsel.n); /* none selected: all */
    }
    daw_screen_edit(s, "Quantize");
    const DAW_ARR_GRID g =
        daw_screen_roll_grid(s); /* zoomed out to bars: 16ths */
    if (daw_roll_quantize(s->h, c, &s->rsel, g.bars ? DAW_PPQN / 4 : g.ticks)) {
      daw_screen_done(s);
      notes_changed(s);
    } else {
      daw_screen_done(s);
    }
    return 1;
  case '-':
  case '_':
  case '=':
  case '+': {
    int col = daw_arr_tick_col(&s->roll.time, s->rtick);
    col = col < 0 || col >= w ? w / 2 : col;
    daw_arr_zoom(&s->roll.time, k->ch == '=' || k->ch == '+' ? 1 : -1, col);
    return 1;
  }
  default:
    return 0;
  }
}

/* --- the menus' actions --------------------------------------------------- */

/* the grid's step (a bar's length where the clip starts) */
static int64_t grid_len(const SCREEN *s) {
  return daw_arr_grid_len(s->p, daw_screen_roll_grid(s), s->roll_clip->start);
}

/* the degrees of the key from pitch `from` to `to` (in key): signed */
static int degrees(const SCREEN *s, int from, int to) {
  int n = 0;
  const int dir = to > from ? 1 : -1;
  for (int p = from; p != to && n < 128 && n > -128;) {
    const int q = daw_scale_step(s->p->key_root, s->p->key_scale, p, dir);
    if (q < 0 || (dir > 0 ? q > to : q < to)) {
      break;
    }
    p = q;
    n += dir;
  }
  return n;
}

void daw_screen_roll_act(SCREEN *s, int act) {
  daw_screen_roll_check(s);
  DAW_CLIP *c = s->detail == DETAIL_CLIP ? s->roll_clip : NULL;
  if (!c || c->sample) {
    return;
  }
  if (act >= DAW_SCREEN_ROLL_LANE_CC) {
    daw_screen_roll_lane_pick(s, act); /* the new-lane menu's */
    return;
  }
  daw_roll_sel_fit(&s->rsel, c->n_notes);
  if (act >= DAW_SCREEN_ROLL_VEL) {
    if (targets(s)) {
      daw_screen_edit(s, "Note velocity");
      daw_roll_velocity(s->h, c, &s->rsel,
                        (float)(act - DAW_SCREEN_ROLL_VEL) / 8.0f, 0);
      daw_screen_done(s);
      notes_changed(s);
    }
    return;
  }
  switch (act) {
  case DAW_SCREEN_ROLL_ADD:
    if (daw_roll_note_at(c, s->rpitch, s->rtick) < 0) {
      toggle_note(s);
    }
    return;
  case DAW_SCREEN_ROLL_DELETE:
    remove_notes(s);
    return;
  case DAW_SCREEN_ROLL_COPY:
    copy_notes(s, 0);
    return;
  case DAW_SCREEN_ROLL_CUT:
    copy_notes(s, 1);
    return;
  case DAW_SCREEN_ROLL_PASTE:
    paste_notes(s);
    return;
  case DAW_SCREEN_ROLL_DUPLICATE:
    if (targets(s)) {
      daw_screen_edit(s, "Duplicate notes");
      daw_roll_duplicate(s->h, c, &s->rsel);
      daw_screen_done(s);
      notes_changed(s);
    }
    return;
  case DAW_SCREEN_ROLL_QUANTIZE: {
    if (!daw_roll_sel_count(&s->rsel) && s->rsel.n) {
      memset(s->rsel.on, 1, s->rsel.n); /* none selected: all */
    }
    const DAW_ARR_GRID g =
        daw_screen_roll_grid(s); /* zoomed out to bars: 16ths */
    daw_screen_edit(s, "Quantize");
    const int did =
        daw_roll_quantize(s->h, c, &s->rsel, g.bars ? DAW_PPQN / 4 : g.ticks);
    daw_screen_done(s);
    if (did) {
      notes_changed(s);
    }
    return;
  }
  case DAW_SCREEN_ROLL_ALL:
    if (s->rsel.n) {
      memset(s->rsel.on, 1, s->rsel.n);
    }
    return;
  case DAW_SCREEN_ROLL_NONE:
    daw_roll_sel_clear(&s->rsel);
    return;
  case DAW_SCREEN_ROLL_UP:
  case DAW_SCREEN_ROLL_DOWN:
  case DAW_SCREEN_ROLL_OCT_UP:
  case DAW_SCREEN_ROLL_OCT_DOWN: {
    const int up = act == DAW_SCREEN_ROLL_UP || act == DAW_SCREEN_ROLL_OCT_UP;
    const int oct = act >= DAW_SCREEN_ROLL_OCT_UP;
    moved(s, 0, (up ? 1 : -1) * (oct ? 12 : 1));
    return;
  }
  case DAW_SCREEN_ROLL_DRAW:
    s->roll_draw = !s->roll_draw;
    snprintf(s->msg, sizeof s->msg, "%s",
             s->roll_draw ? "Draw mode: a press draws a note (drag: longer), "
                            "a press on one takes it out (b: off)"
                          : "Draw mode off.");
    return;
  case DAW_SCREEN_ROLL_FIT: {
    if (!daw_screen_roll_keyed(s)) {
      return;
    }
    if (!daw_roll_sel_count(&s->rsel) && s->rsel.n) {
      memset(s->rsel.on, 1, s->rsel.n); /* none selected: all */
    }
    daw_screen_edit(s, "Fit to key");
    const int n =
        daw_roll_fit_key(s->h, c, &s->rsel, s->p->key_root, s->p->key_scale);
    daw_screen_done(s);
    if (n) {
      notes_changed(s);
    }
    snprintf(s->msg, sizeof s->msg, "%d note%s moved into %s %s.", n,
             n == 1 ? "" : "s", daw_key_name(s->p->key_root),
             daw_scales[s->p->key_scale].name);
    return;
  }
  default:
    return;
  }
}

/* a right click: on a note (selected for it unless it is already), on
 * an empty cell (the cursor there), on the keys */
static void roll_menu(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int gr,
                      int gc) {
  DAW_CLIP *c = s->roll_clip;
  s->n_menu_text = 0;
  s->menu_view = 1;
  daw_roll_sel_fit(&s->rsel, c->n_notes);
  const int rows = daw_screen_roll_rows(s);
  if (gr >= 0 && gr < rows && gc >= 0 && gc < daw_screen_roll_w(s)) {
    const DAW_ROLL_HIT h = daw_roll_hit(c, &s->roll, gr, gc);
    s->rpitch = h.pitch;
    s->rtick = daw_screen_snaps(s, 1, m->mods)
                   ? daw_screen_roll_snap(s, h.tick, -1)
                   : h.tick;
    if (h.note >= 0 && !s->rsel.on[h.note]) {
      daw_roll_sel_clear(&s->rsel);
      s->rsel.on[h.note] = 1;
    }
  }
  const int sel = (int)daw_roll_sel_count(&s->rsel);
  const int at = daw_roll_note_at(c, s->rpitch, s->rtick);
  const unsigned some = sel || at >= 0 ? 0 : CTUI_POPMENU_OFF;
  CTUI_POPMENU_ITEM *it = s->menu_items;
  int n = 0;
  if (at < 0 && !sel) {
    char name[8];
    daw_roll_name(daw_screen_roll_new_pitch(s, s->rpitch), name, sizeof name);
    it[n++] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(s, "&Add a note (%s)", name),
        .keys = "Enter",
        .act = DAW_SCREEN_ACT_ROLL,
        .arg = DAW_SCREEN_ROLL_ADD};
  }
  it[n++] = (CTUI_POPMENU_ITEM){.label = sel > 1 ? "&Delete the notes"
                                                 : "&Delete the note",
                                .keys = "Del",
                                .act = DAW_SCREEN_ACT_ROLL,
                                .arg = DAW_SCREEN_ROLL_DELETE,
                                .flags = some};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "D&uplicate",
                                .keys = "Ctrl+D",
                                .act = DAW_SCREEN_ACT_ROLL,
                                .arg = DAW_SCREEN_ROLL_DUPLICATE,
                                .flags = some};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "&Copy",
                                .keys = "Ctrl+C",
                                .act = DAW_SCREEN_ACT_ROLL,
                                .arg = DAW_SCREEN_ROLL_COPY,
                                .flags = some};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "Cu&t",
                                .keys = "Ctrl+X",
                                .act = DAW_SCREEN_ACT_ROLL,
                                .arg = DAW_SCREEN_ROLL_CUT,
                                .flags = some};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "&Paste",
                                .keys = "Ctrl+V",
                                .act = DAW_SCREEN_ACT_ROLL,
                                .arg = DAW_SCREEN_ROLL_PASTE,
                                .flags = s->notes_board ? 0 : CTUI_POPMENU_OFF};
  CTUI_POPMENU_ITEM *tr = s->menu_sub[2];
  const int lk = daw_screen_roll_locked(s);
  tr[0] = (CTUI_POPMENU_ITEM){.label = lk ? "&Up a degree" : "&Up a semitone",
                              .keys = "Shift+Up",
                              .act = DAW_SCREEN_ACT_ROLL,
                              .arg = DAW_SCREEN_ROLL_UP};
  tr[1] =
      (CTUI_POPMENU_ITEM){.label = lk ? "&Down a degree" : "&Down a semitone",
                          .keys = "Shift+Down",
                          .act = DAW_SCREEN_ACT_ROLL,
                          .arg = DAW_SCREEN_ROLL_DOWN};
  tr[2] = (CTUI_POPMENU_ITEM){.label = "Up an &octave",
                              .keys = "Alt+Up",
                              .act = DAW_SCREEN_ACT_ROLL,
                              .arg = DAW_SCREEN_ROLL_OCT_UP};
  tr[3] = (CTUI_POPMENU_ITEM){.label = "Down an o&ctave",
                              .keys = "Alt+Down",
                              .act = DAW_SCREEN_ACT_ROLL,
                              .arg = DAW_SCREEN_ROLL_OCT_DOWN};
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "&Transpose", .sub = tr, .sub_count = 4, .flags = some};
  CTUI_POPMENU_ITEM *vel = s->menu_sub[1];
  for (int k = 0; k < 8; k++) {
    vel[k] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(s, "%d (%d %%)", (k + 1) * 127 / 8,
                                      (k + 1) * 100 / 8),
        .act = DAW_SCREEN_ACT_ROLL,
        .arg = DAW_SCREEN_ROLL_VEL + k + 1};
  }
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "&Velocity", .sub = vel, .sub_count = 8, .flags = some};
  it[n++] = (CTUI_POPMENU_ITEM){.label = sel ? "&Quantize the notes"
                                             : "&Quantize all",
                                .keys = "Ctrl+U",
                                .act = DAW_SCREEN_ACT_ROLL,
                                .arg = DAW_SCREEN_ROLL_QUANTIZE};
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "Select a&ll",
                                .keys = "Ctrl+A",
                                .act = DAW_SCREEN_ACT_ROLL,
                                .arg = DAW_SCREEN_ROLL_ALL};
  it[n++] = (CTUI_POPMENU_ITEM){.label = "Select &none",
                                .keys = "Esc",
                                .act = DAW_SCREEN_ACT_ROLL,
                                .arg = DAW_SCREEN_ROLL_NONE,
                                .flags = sel ? 0 : CTUI_POPMENU_OFF};
  it[n++] =
      (CTUI_POPMENU_ITEM){.label = "Dra&w mode",
                          .keys = "b",
                          .act = DAW_SCREEN_ACT_ROLL,
                          .arg = DAW_SCREEN_ROLL_DRAW,
                          .flags = s->roll_draw ? CTUI_POPMENU_CHECKED : 0};
  it[n++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  const int kn = daw_screen_key_items(s, s->menu_sub[5], 1);
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = daw_screen_roll_keyed(s)
                   ? daw_screen_menu_text(s, "&Key: %s %s%s",
                                          daw_key_name(s->p->key_root),
                                          daw_scales[s->p->key_scale].name,
                                          s->p->key_lock ? " (locked)" : "")
                   : "&Key: none",
      .sub = s->menu_sub[5],
      .sub_count = kn};
  const int gn = daw_screen_grid_items(s, 1, s->menu_sub[4]);
  it[n++] = (CTUI_POPMENU_ITEM){
      .label = "&Grid", .sub = s->menu_sub[4], .sub_count = gn};
  daw_screen_menu_show(s, n, m->row, m->col);
}

/* a press in the velocities' row: the note starting in that column (and
 * the selection with it) dragged up / down */
static void vel_press(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                      int gc) {
  DAW_CLIP *c = s->roll_clip;
  const DAW_ARR_VIEW *v = &s->roll.time;
  int best = -1;
  for (size_t i = 0; i < c->n_notes; i++) {
    if (daw_arr_tick_col(v, c->notes[i].start) == gc &&
        (best < 0 || (i < s->rsel.n && s->rsel.on[i]))) {
      best = (int)i; /* a selected one first: the column's notes alike */
    }
  }
  if (best < 0) {
    return;
  }
  daw_roll_sel_fit(&s->rsel, c->n_notes);
  if (!s->rsel.on[best]) {
    daw_roll_sel_clear(&s->rsel);
    s->rsel.on[best] = 1;
  }
  s->gesture++;
  s->vd.on = 1;
  s->vd.note = best;
  s->vd.px = m->py >= 0;
  s->vd.y0 = s->vd.px ? m->py : r;
  s->vd.v0 = c->notes[best].velocity;
  ctui_pointer_shape("ns-resize");
}

int daw_screen_roll_vel_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r) {
  daw_screen_roll_check(s);
  DAW_CLIP *c = s->detail == DETAIL_CLIP ? s->roll_clip : NULL;
  if (!c || c->sample || s->vd.note >= (int)c->n_notes ||
      m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
    s->vd.on = 0;
    s->gesture++;
    ctui_pointer_shape("default");
    return 1;
  }
  if (m->action != CTUI_MOUSE_MOTION) {
    return 1;
  }
  /* DRAG_PX of travel (rows: a 20th each) from 0 to full */
  const double d = s->vd.px ? (double)(s->vd.y0 - m->py) / DRAG_PX
                            : (double)(s->vd.y0 - r) / 20.0;
  float v = s->vd.v0 + (float)d;
  v = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
  const float dv = v - c->notes[s->vd.note].velocity;
  if (dv == 0.0f) {
    return 1;
  }
  daw_edit_begin(s->h, "Note velocity",
                 ((uint64_t)(uintptr_t)c * 31u) ^ (s->gesture << 1) ^ 0x9u);
  daw_roll_velocity(s->h, c, &s->rsel, dv, 1);
  daw_screen_done(s);
  notes_changed(s);
  return 1;
}

/* --- the mouse ---------------------------------------------------------- */

int daw_screen_roll_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                          int col) {
  daw_screen_roll_check(s);
  DAW_CLIP *c = s->detail == DETAIL_CLIP ? s->roll_clip : NULL;
  const int rows = daw_screen_roll_rows(s), w = daw_screen_roll_w(s);
  const int gr = r - s->area_row - 1, gc = col - daw_screen_roll_col(s);
  if (!c) {
    return 0;
  }
  if (c->sample) {
    return daw_screen_clip_mouse(s, m, r, col);
  }
  if (m->action == CTUI_MOUSE_SCROLL) {
    /* sideways (a tilt): along, as shift+wheel; finer amounts their share */
    daw_arr_wheel(&s->roll.time, &s->wheel, m->scroll_x, 0);
    return 1;
  }
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    const int dir = m->action == CTUI_MOUSE_SCROLL_UP ? 1 : -1;
    if (m->mods & CTUI_MOD_CTRL) {
      daw_arr_zoom(&s->roll.time, dir, gc >= 0 ? gc : 0);
    } else if (m->mods & CTUI_MOD_SHIFT) {
      s->roll.time.left -= (int64_t)dir * 8 * s->roll.time.zoom;
      s->roll.time.left = s->roll.time.left < 0 ? 0 : s->roll.time.left;
    } else {
      s->roll.top += dir * 3;
      s->roll.top = s->roll.top > 127 ? 127 : s->roll.top;
      s->roll.top = s->roll.top < rows - 1 ? rows - 1 : s->roll.top;
    }
    return 1;
  }
  const int in_panel =
      gr >= rows && gr < rows + daw_screen_roll_panel(s) && gc >= 0 && gc < w;
  if (m->action == CTUI_MOUSE_PRESS && in_panel && s->rlane_on &&
      (m->button == 0 || m->button == 2)) {
    s->pane = PANE_DEVICES;
    daw_screen_roll_lane_press(s, m, gr - rows, gc); /* the lane's */
    return 1;
  }
  if (m->action == CTUI_MOUSE_PRESS && m->button == 2) {
    s->pane = PANE_DEVICES;
    roll_menu(s, m, gr, gc);
    return 1;
  }
  if (m->action != CTUI_MOUSE_PRESS || m->button != 0) {
    return 0;
  }
  s->pane = PANE_DEVICES;
  if (gr < 0 && gc < 0) {
    /* the corner's grid name: the grid's menu */
    s->n_menu_text = 0;
    const int n = daw_screen_grid_items(s, 1, s->menu_items);
    daw_screen_menu_show(s, n, m->row + 1, m->col);
    return 1;
  }
  if (gr == rows && gc >= 0 && gc < w) {
    vel_press(s, m, r, gc); /* the velocities' row */
    return 1;
  }
  if (gr < 0 || gr >= rows) {
    return 1; /* the ruler */
  }
  const int pitch = daw_roll_row_pitch(&s->roll, gr);
  if (gc < 0) {
    /* the keyboard: the key heard */
    if (pitch >= 0 && pitch <= 127) {
      s->rpitch = pitch;
      daw_screen_preview(s, (uint8_t)pitch);
    }
    return 1;
  }
  if (gc >= w) {
    return 1;
  }
  DAW_ROLL_HIT h = daw_roll_hit(c, &s->roll, gr, gc);
  if (h.kind == DAW_ROLL_HIT_NONE) {
    return 1;
  }
  const long long now = daw_screen_now_ms();
  const int snaps = daw_screen_snaps(s, 1, m->mods);
  const int64_t at = snaps ? daw_screen_roll_snap(s, h.tick, -1) : h.tick;
  const int again = now - s->click_ms < DOUBLE_MS && s->click_slot == -2 &&
                    h.pitch == s->rpitch && at == s->rtick;
  s->click_ms = again ? 0 : now;
  s->click_slot = -2; /* the roll's: not a knob's */
  s->rpitch = h.pitch;
  s->rtick = at;
  daw_roll_sel_fit(&s->rsel, c->n_notes);
  if (s->roll_draw) {
    /* draw mode: a note out, or one in, its end dragged on */
    if (h.note >= 0) {
      toggle_note(s);
      return 1;
    }
    s->rpitch = daw_screen_roll_new_pitch(s, h.pitch);
    const int64_t b = snaps ? daw_screen_roll_step(s, at, 1) : at + grid_len(s);
    daw_screen_edit(s, "Draw note");
    const int i = daw_roll_add(s->h, c, &s->rsel, at, b - at, s->rpitch,
                               s->keys.velocity / 127.0f, 1);
    daw_screen_done(s);
    notes_changed(s);
    daw_screen_preview(s, (uint8_t)s->rpitch);
    if (i < 0) {
      return 1;
    }
    s->nd = (__typeof__(s->nd)){.on = 1,
                                .kind = DAW_ROLL_HIT_NOTE_END,
                                .note = i,
                                .row0 = gr,
                                .tick0 = h.tick};
    s->click_ms = 0;
    ctui_pointer_shape("ew-resize");
    return 1;
  }
  if (again) {
    /* a double click: a note there, or the one there out */
    toggle_note(s);
    return 1;
  }
  if (h.note < 0) {
    if (!(m->mods & CTUI_MOD_SHIFT)) {
      daw_roll_sel_clear(&s->rsel);
    }
    /* dragged on, a rubber band; shift: over what's selected */
    daw_roll_sel_fit(&s->band.base, s->rsel.n);
    if (s->rsel.n && s->band.base.n) {
      memcpy(s->band.base.on, s->rsel.on, s->rsel.n);
    }
    s->band.on = 0;
    s->band.t0 = s->band.t1 = h.tick;
    s->band.p0 = s->band.p1 = h.pitch;
    s->nd = (__typeof__(s->nd)){.on = 1, .kind = DAW_ROLL_HIT_EMPTY};
    return 1;
  }
  if (m->mods & CTUI_MOD_SHIFT) {
    s->rsel.on[h.note] = !s->rsel.on[h.note];
    return 1;
  }
  if (!s->rsel.on[h.note]) {
    daw_roll_sel_clear(&s->rsel);
    s->rsel.on[h.note] = 1;
  }
  daw_screen_preview(s, (uint8_t)h.pitch);
  s->nd.on = 1;
  s->nd.kind = h.kind;
  s->nd.note = h.note;
  s->nd.moved = 0;
  s->nd.row0 = gr;
  s->nd.tick0 = h.tick;
  s->nd.dt = 0;
  s->nd.dp = 0;
  ctui_pointer_shape(h.kind == DAW_ROLL_HIT_NOTE ? "grabbing" : "ew-resize");
  return 1;
}

/* the rubber band follows the pointer, the notes in it lit as it goes */
static int band_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                     const DAW_CLIP *c, int r, int col) {
  if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
    const int rows = daw_screen_roll_rows(s);
    int gr = r - s->area_row - 1;
    gr = gr < 0 ? 0 : (gr >= rows ? rows - 1 : gr);
    s->band.on = 1;
    s->band.t1 = daw_arr_col_tick(&s->roll.time, col - daw_screen_roll_col(s));
    s->band.p1 = daw_roll_row_pitch(&s->roll, gr);
    const int64_t a = s->band.t0 < s->band.t1 ? s->band.t0 : s->band.t1;
    const int64_t b = s->band.t0 < s->band.t1 ? s->band.t1 : s->band.t0;
    daw_roll_band(c, &s->rsel, &s->band.base, a, b + s->roll.time.zoom,
                  s->band.p0, s->band.p1);
    return 1;
  }
  if (m->action != CTUI_MOUSE_RELEASE && m->button >= 0) {
    return 0;
  }
  s->nd.on = s->band.on = 0;
  return 1;
}

int daw_screen_roll_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                         int col) {
  daw_screen_roll_check(s);
  DAW_CLIP *c = s->detail == DETAIL_CLIP ? s->roll_clip : NULL;
  if (!c || c->sample || s->nd.note >= (int)c->n_notes) {
    s->nd.on = 0;
    return 1;
  }
  if (s->nd.kind == DAW_ROLL_HIT_EMPTY) {
    return band_drag(s, m, c, r, col);
  }
  const DAW_NOTE *n = &c->notes[s->nd.note];
  if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
    const int64_t tick =
        daw_arr_col_tick(&s->roll.time, col - daw_screen_roll_col(s));
    const int64_t d = tick - s->nd.tick0;
    const int free = !daw_screen_snaps(s, 1, m->mods);
    if (s->nd.kind == DAW_ROLL_HIT_NOTE_END) {
      const int64_t end = n->start + n->length;
      s->nd.dt = (free ? end + d : daw_screen_roll_snap(s, end + d, 0)) - end;
    } else {
      s->nd.dt =
          (free ? n->start + d : daw_screen_roll_snap(s, n->start + d, 0)) -
          n->start;
    }
    s->nd.dp = s->nd.kind == DAW_ROLL_HIT_NOTE
                   ? s->nd.row0 - (r - s->area_row - 1)
                   : 0;
    s->nd.steps =
        s->nd.dp && daw_screen_roll_locked(s)
            ? degrees(s, n->pitch,
                      daw_screen_roll_new_pitch(s, n->pitch + s->nd.dp))
            : 0;
    const int was = s->nd.moved;
    s->nd.moved = s->nd.dt || s->nd.dp;
    if (s->nd.moved && (s->nd.dp || !was) && s->nd.kind == DAW_ROLL_HIT_NOTE) {
      /* heard at its new pitch */
      int p = n->pitch + s->nd.dp;
      if (daw_screen_roll_locked(s) && s->nd.dp) {
        p = daw_scale_step(s->p->key_root, s->p->key_scale, n->pitch,
                           s->nd.steps);
      }
      if (p >= 0 && p <= 127) {
        daw_screen_preview(s, (uint8_t)p);
      }
    }
    return 1;
  }
  if (m->action != CTUI_MOUSE_RELEASE && m->button >= 0) {
    return 0;
  }
  s->nd.on = 0;
  ctui_pointer_shape("default");
  if (!s->nd.moved) {
    return 1;
  }
  const int64_t min = DAW_PPQN / 16;
  int did = 0;
  switch (s->nd.kind) {
  case DAW_ROLL_HIT_NOTE_START:
    daw_screen_edit(s, "Trim notes");
    did = daw_roll_trim(s->h, c, &s->rsel, s->nd.dt, min);
    break;
  case DAW_ROLL_HIT_NOTE_END:
    daw_screen_edit(s, "Resize notes");
    did = daw_roll_resize(s->h, c, &s->rsel, s->nd.dt, min);
    break;
  default:
    daw_screen_edit(s, "Move notes");
    did = daw_screen_roll_locked(s) && s->nd.dp
              ? move_sel_key(s, s->nd.dt, s->nd.steps)
              : move_sel(s, s->nd.dt, s->nd.dp);
    break;
  }
  daw_screen_done(s);
  if (did) {
    notes_changed(s);
  }
  return 1;
}
