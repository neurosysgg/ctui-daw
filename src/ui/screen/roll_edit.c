#define _POSIX_C_SOURCE 200809L

/* The piano roll's edits (roll_view.c draws it): its keys, the menus'
 * actions and the mouse, every edit a command. */

#include "screen_internal.h"

/* --- edits -------------------------------------------------------------- */

/* after an edit of the notes: the song again, the selection in step */
static void notes_changed(SCREEN *screen) {
  daw_roll_sel_fit(&screen->rsel, screen->roll_clip->n_notes);
  daw_screen_reinstall(screen);

  if (screen->p->looping) {
    daw_engine_loop(screen->e, 1, screen->p->loop[0], screen->p->loop[1]);
  }
}

/* the rubber band's and the notes' clipboard's memory, the program's end */
void daw_screen_roll_free(SCREEN *screen) {
  daw_roll_sel_free(&screen->band.base);
  daw_clip_free(screen->notes_board);
  screen->notes_board = NULL;
}

/* the notes an edit takes: the selected, else the one at the cursor
 * (selected for it); 0 if there's none */
static int targets(SCREEN *screen) {
  DAW_CLIP *clip = screen->roll_clip;
  daw_roll_sel_fit(&screen->rsel, clip->n_notes);

  if (daw_roll_sel_count(&screen->rsel)) {
    return 1;
  }

  const int at = daw_roll_note_at(clip, screen->rpitch, screen->rtick);
  if (at < 0) {
    snprintf(screen->msg, sizeof screen->msg,
             "No note at the cursor (Enter makes one; ctrl+A selects all).");
    return 0;
  }

  screen->rsel.on[at] = 1;
  return 1;
}

/* one note of the selection heard (the lowest), as Ableton previews */
static void hear(SCREEN *screen) {
  const DAW_CLIP *clip = screen->roll_clip;
  int lo = 128;

  for (size_t i = 0; i < clip->n_notes && i < screen->rsel.n; i++) {
    if (screen->rsel.on[i] && clip->notes[i].pitch < lo) {
      lo = clip->notes[i].pitch;
    }
  }

  if (lo <= 127) {
    daw_screen_preview(screen, (uint8_t)lo);
  }
}

/* the first selected note, -1 none: a move keeps the selected notes in
 * order and takes none out, so it's the same note before and after */
static int first_sel(const SCREEN *screen) {
  for (size_t i = 0; i < screen->rsel.n && i < screen->roll_clip->n_notes;
       i++) {
    if (screen->rsel.on[i]) {
      return (int)i;
    }
  }

  return -1;
}

/* the notes selected moved by (dt, `pitch_delta`), the cursor by what they did
 * (the move clamps them as a block) */
static int move_sel(SCREEN *screen, int64_t dt, int pitch_delta) {
  const DAW_CLIP *clip = screen->roll_clip;
  const int first = first_sel(screen);
  const DAW_NOTE was = first >= 0 ? clip->notes[first] : (DAW_NOTE){0};
  int did = daw_roll_move(screen->h, screen->roll_clip, &screen->rsel, dt,
                          pitch_delta);
  const int g = first_sel(screen);

  if (did && first >= 0 && g >= 0) {
    screen->rtick += clip->notes[g].start - was.start;
    screen->rpitch += (int)clip->notes[g].pitch - (int)was.pitch;
  }

  screen->rtick = screen->rtick < 0 ? 0 : screen->rtick;
  screen->rpitch =
      screen->rpitch < 0 ? 0 : (screen->rpitch > 127 ? 127 : screen->rpitch);
  return did;
}

/* the same by degrees of the song's key (locked: an octave stays one) */
static int move_sel_key(SCREEN *screen, int64_t dt, int steps) {
  const DAW_CLIP *clip = screen->roll_clip;
  const int first = first_sel(screen);
  const DAW_NOTE was = first >= 0 ? clip->notes[first] : (DAW_NOTE){0};
  int did = daw_roll_move_key(screen->h, screen->roll_clip, &screen->rsel, dt,
                              steps, screen->p->key_root, screen->p->key_scale);
  const int g = first_sel(screen);

  if (did && first >= 0 && g >= 0) {
    screen->rtick += clip->notes[g].start - was.start;
    screen->rpitch += (int)clip->notes[g].pitch - (int)was.pitch;
  }

  screen->rtick = screen->rtick < 0 ? 0 : screen->rtick;
  screen->rpitch =
      screen->rpitch < 0 ? 0 : (screen->rpitch > 127 ? 127 : screen->rpitch);
  return did;
}

static void moved(SCREEN *screen, int64_t dt, int pitch_delta) {
  if (!targets(screen)) {
    return;
  }

  daw_screen_edit(screen, pitch_delta ? "Transpose notes" : "Move notes");
  const int by_key =
      daw_screen_roll_locked(screen) && pitch_delta && pitch_delta % 12;
  int did = by_key ? move_sel_key(screen, dt, pitch_delta)
                   : move_sel(screen, dt, pitch_delta);

  daw_screen_done(screen);
  if (did) {
    notes_changed(screen);
    if (pitch_delta) {
      hear(screen);
    }
  }
}

static void sized(SCREEN *screen, int64_t delta) {
  if (!targets(screen)) {
    return;
  }

  daw_screen_edit(screen, "Resize notes");
  int did = daw_roll_resize(screen->h, screen->roll_clip, &screen->rsel, delta,
                            DAW_PPQN / 16 > 0 ? DAW_PPQN / 16 : 1);

  daw_screen_done(screen);
  if (did) {
    notes_changed(screen);
  }
}

/* Enter: a note at the cursor a grid step long, or the one there out */
static void toggle_note(SCREEN *screen) {
  DAW_CLIP *clip = screen->roll_clip;
  const int at = daw_roll_note_at(clip, screen->rpitch, screen->rtick);

  if (at >= 0) {
    daw_roll_sel_fit(&screen->rsel, clip->n_notes);
    daw_roll_sel_clear(&screen->rsel);
    screen->rsel.on[at] = 1;
    daw_screen_edit(screen, "Delete note");
    daw_roll_remove(screen->h, clip, &screen->rsel);
  }

  else {
    const int64_t a = daw_screen_roll_snap(screen, screen->rtick, -1);
    const int64_t b = daw_screen_roll_step(screen, a, 1);

    screen->rpitch = daw_screen_roll_new_pitch(screen, screen->rpitch);
    daw_screen_edit(screen, "Add note");
    daw_roll_add(screen->h, clip, &screen->rsel, a, b - a, screen->rpitch,
                 screen->keys.velocity / 127.0f, 1);
    daw_screen_preview(screen, (uint8_t)screen->rpitch);
  }

  daw_screen_done(screen);
  notes_changed(screen);
}

static void remove_notes(SCREEN *screen) {
  if (!targets(screen)) {
    return;
  }

  daw_screen_edit(screen, "Delete notes");
  daw_roll_remove(screen->h, screen->roll_clip, &screen->rsel);
  daw_screen_done(screen);
  notes_changed(screen);
}

static void velocity(SCREEN *screen, float depth) {
  if (!targets(screen)) {
    return;
  }

  /* a run of steps one undo */
  daw_edit_begin(screen->h, "Note velocity",
                 ((uint64_t)(uintptr_t)screen->roll_clip * 31u) ^
                     (screen->gesture << 1) ^ 0x5u);
  daw_roll_velocity(screen->h, screen->roll_clip, &screen->rsel, depth, 1);
  daw_screen_done(screen);
  notes_changed(screen);
}

/* step input (d4c, Ableton's): a note played -- the keyboard or MIDI in
 * -- while the roll shows a MIDI clip of an armed track, stopped, goes
 * in at the cursor a grid step long; the cursor steps on once the chord
 * is let go */
void daw_screen_step_note(SCREEN *screen, int on, uint8_t pitch,
                          float velocity) {
  DAW_TRACK *track = daw_screen_track(screen);
  DAW_CLIP *clip = screen->roll_clip;

  if (screen->detail != DETAIL_CLIP || !clip || clip->sample || !track ||
      !track->arm || !daw_screen_listens(screen, track->id) ||
      screen->st.playing || screen->rec ||
      daw_arr_clip_index(track, clip) < 0) {
    screen->step = (DAW_UI_STEP){0};
    return;
  }

  if (on) {
    const int64_t a = daw_screen_roll_snap(screen, screen->rtick, -1);
    daw_screen_edit(screen, "Step input");
    daw_roll_add(screen->h, clip, &screen->rsel, a,
                 daw_screen_roll_step(screen, a, 1) - a, pitch, velocity, 0);
    daw_screen_done(screen);
    notes_changed(screen);
  }

  if (daw_ui_step_input(&screen->step, on, pitch)) {
    screen->rtick = daw_screen_roll_step(
        screen, daw_screen_roll_snap(screen, screen->rtick, -1), 1);
    daw_roll_reveal(&screen->roll, screen->rpitch, screen->rtick,
                    daw_screen_roll_rows(screen), daw_screen_roll_w(screen));
  }
}

/* the selected (or the one at the cursor) kept as the notes' clipboard,
 * apart from the clips' so a paste lands in any clip; cut: taken out */
static void copy_notes(SCREEN *screen, int cut) {
  DAW_CLIP *clip = screen->roll_clip;
  if (!targets(screen)) {
    return;
  }

  DAW_CLIP *board = daw_roll_copy(clip, &screen->rsel);
  if (!board) {
    return;
  }

  daw_clip_free(screen->notes_board);
  screen->notes_board = board;
  const size_t n_notes = board->n_notes;

  if (cut) {
    remove_notes(screen);
  }

  snprintf(screen->msg, sizeof screen->msg, "%zu note%s %s.", n_notes,
           n_notes == 1 ? "" : "s", cut ? "cut" : "copied");
}

/* at the cursor, the copies selected */
static void paste_notes(SCREEN *screen) {
  if (!screen->notes_board) {
    snprintf(screen->msg, sizeof screen->msg, "No notes copied.");
    return;
  }

  daw_screen_edit(screen, "Paste notes");
  daw_roll_paste(screen->h, screen->roll_clip, &screen->rsel,
                 screen->notes_board, screen->rtick);
  daw_screen_done(screen);
  notes_changed(screen);
}

/* --- keys --------------------------------------------------------------- */

int daw_screen_roll_key(SCREEN *screen,
                        const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  daw_screen_roll_check(screen); /* the clip may have gone since the frame */
  DAW_CLIP *clip = screen->detail == DETAIL_CLIP ? screen->roll_clip : NULL;

  if (!clip) {
    return 0;
  }

  if (clip->sample) {
    return daw_screen_clip_key(screen, keypress);
  }

  const int shift = (keypress->mods & CTUI_MOD_SHIFT) != 0;
  const int alt = (keypress->mods & CTUI_MOD_ALT) != 0;
  const int ctrl = (keypress->mods & CTUI_MOD_CTRL) != 0;
  const int rows = daw_screen_roll_rows(screen);
  const int w = daw_screen_roll_w(screen);

  if (daw_screen_roll_lane_key(screen, keypress)) {
    return 1; /* the lane's, while it has the keys */
  }

  if (daw_screen_grid_key(screen, 1, keypress)) {
    return 1;
  }

  switch (keypress->type) {
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN: {
    const int dir = keypress->type == CTUI_KEY_UP ? 1 : -1;
    if (ctrl) {
      velocity(screen, dir * 0.1f);
    }

    else if (shift || alt) {
      moved(screen, 0, dir * (alt ? 12 : 1));
    }

    else {
      /* locked: through the pitches in key */
      const int to =
          daw_screen_roll_locked(screen)
              ? daw_scale_step(screen->p->key_root, screen->p->key_scale,
                               screen->rpitch, dir)
              : screen->rpitch + dir;
      screen->rpitch = to < 0 ? screen->rpitch : (to > 127 ? 127 : to);
      screen->gesture++;
    }

    daw_roll_reveal(&screen->roll, screen->rpitch, screen->rtick, rows, w);
    return 1;
  }

  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT: {
    const int dir = keypress->type == CTUI_KEY_LEFT ? -1 : 1;
    if (shift) {
      moved(screen,
            daw_screen_roll_step(screen, screen->rtick, dir) - screen->rtick,
            0);
    }

    else if (alt) {
      const DAW_ARR_GRID grid = daw_screen_roll_grid(screen);
      sized(screen,
            dir * (grid.bars
                       ? daw_arr_bar_ticks(screen->p, clip->start) * grid.bars
                       : grid.ticks));
    }

    else if (ctrl) {
      /* to the next / previous note's start */
      int64_t best = screen->rtick;
      for (size_t i = 0; i < clip->n_notes; i++) {
        const int64_t start = clip->notes[i].start;
        if (dir > 0 ? start > screen->rtick &&
                          (best == screen->rtick || start < best)
                    : start < screen->rtick &&
                          (best == screen->rtick || start > best)) {
          best = start;
        }
      }

      screen->rtick = best;
    }

    else {
      screen->rtick = daw_screen_roll_step(screen, screen->rtick, dir);
    }

    screen->rtick = screen->rtick < 0 ? 0 : screen->rtick;
    screen->gesture++;
    daw_roll_reveal(&screen->roll, screen->rpitch, screen->rtick, rows, w);

    return 1;
  }

  case CTUI_KEY_HOME:
    screen->rtick = 0;
    daw_roll_reveal(&screen->roll, screen->rpitch, screen->rtick, rows, w);
    return 1;
  case CTUI_KEY_END:
    screen->rtick = clip->length;
    daw_roll_reveal(&screen->roll, screen->rpitch, screen->rtick, rows, w);
    return 1;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    screen->rpitch += keypress->type == CTUI_KEY_PGUP ? 12 : -12;
    screen->rpitch =
        screen->rpitch < 0 ? 0 : (screen->rpitch > 127 ? 127 : screen->rpitch);
    daw_roll_reveal(&screen->roll, screen->rpitch, screen->rtick, rows, w);
    return 1;
  case CTUI_KEY_ENTER:
    toggle_note(screen);
    return 1;
  case CTUI_KEY_DELETE:
    remove_notes(screen);
    return 1;
  case CTUI_KEY_ESC:
    if (daw_roll_sel_count(&screen->rsel)) {
      daw_roll_sel_clear(&screen->rsel);
    }

    else {
      screen->pane = PANE_ARRANGE;
    }

    return 1;
  case CTUI_KEY_TAB:
    screen->pane = PANE_ARRANGE;
    return 1;
  case CTUI_KEY_CHAR:
    break;
  default:
    return 0;
  }

  switch (keypress->ch) {
  case 0x7f:
  case 0x08:
    remove_notes(screen);
    return 1;
  case 'b': /* draw mode (Ableton's B) */
    daw_screen_roll_act(screen, DAW_SCREEN_ROLL_DRAW);
    return 1;
  case 'E': /* the panel's next lane (m2) */
    daw_screen_roll_lane_next(screen, 1, screen->area_row + 1 + rows,
                              daw_screen_roll_col(screen));
    return 1;
  case 'A': /* the keys to the lane shown / the notes */
    if (!screen->rlane_on) {
      snprintf(screen->msg, sizeof screen->msg,
               "The velocities: shift+E shows a lane first.");
    }

    else {
      screen->rlane_keys = !screen->rlane_keys;
      snprintf(screen->msg, sizeof screen->msg,
               screen->rlane_keys
                   ? "The lane's keys: Enter a point, alt+↑ ↓ its "
                     "value, shift+J its curve, Esc the notes."
                   : "The notes' keys.");
    }

    return 1;
  case 0x01: /* ctrl+A */
    daw_roll_sel_fit(&screen->rsel, clip->n_notes);
    if (screen->rsel.n) {
      memset(screen->rsel.on, 1, screen->rsel.n);
    }

    return 1;
  case 0x03: /* ctrl+C */
    copy_notes(screen, 0);
    return 1;
  case 0x18: /* ctrl+X */
    copy_notes(screen, 1);
    return 1;
  case 0x16: /* ctrl+V */
    paste_notes(screen);
    return 1;
  case 0x04: /* ctrl+D */
    if (targets(screen)) {
      daw_screen_edit(screen, "Duplicate notes");
      daw_roll_duplicate(screen->h, clip, &screen->rsel);
      daw_screen_done(screen);
      notes_changed(screen);
    }

    return 1;
  case 0x15: /* ctrl+U */
    daw_roll_sel_fit(&screen->rsel, clip->n_notes);
    if (!daw_roll_sel_count(&screen->rsel) && screen->rsel.n) {
      memset(screen->rsel.on, 1, screen->rsel.n); /* none selected: all */
    }

    daw_screen_edit(screen, "Quantize");
    const DAW_ARR_GRID grid =
        daw_screen_roll_grid(screen); /* zoomed out to bars: 16ths */

    if (daw_roll_quantize(screen->h, clip, &screen->rsel,
                          grid.bars ? DAW_PPQN / 4 : grid.ticks)) {
      daw_screen_done(screen);
      notes_changed(screen);
    }

    else {
      daw_screen_done(screen);
    }

    return 1;
  case '-':
  case '_':
  case '=':
  case '+': {
    int col = daw_arr_tick_col(&screen->roll.time, screen->rtick);
    col = col < 0 || col >= w ? w / 2 : col;
    daw_arr_zoom(&screen->roll.time,
                 keypress->ch == '=' || keypress->ch == '+' ? 1 : -1, col);

    return 1;
  }

  default:
    return 0;
  }
}

/* --- the menus' actions --------------------------------------------------- */

/* the grid's step (a bar's length where the clip starts) */
static int64_t grid_len(const SCREEN *screen) {
  return daw_arr_grid_len(screen->p, daw_screen_roll_grid(screen),
                          screen->roll_clip->start);
}

/* the degrees of the key from pitch `from` to `to` (in key): signed */
static int degrees(const SCREEN *screen, int from, int to) {
  int count = 0;
  const int dir = to > from ? 1 : -1;

  for (int p = from; p != to && count < 128 && count > -128;) {
    const int q =
        daw_scale_step(screen->p->key_root, screen->p->key_scale, p, dir);
    if (q < 0 || (dir > 0 ? q > to : q < to)) {
      break;
    }

    p = q;
    count += dir;
  }

  return count;
}

void daw_screen_roll_act(SCREEN *screen, int act) {
  daw_screen_roll_check(screen);
  DAW_CLIP *clip = screen->detail == DETAIL_CLIP ? screen->roll_clip : NULL;

  if (!clip || clip->sample) {
    return;
  }

  if (act >= DAW_SCREEN_ROLL_LANE_CC) {
    daw_screen_roll_lane_pick(screen, act); /* the new-lane menu's */
    return;
  }

  daw_roll_sel_fit(&screen->rsel, clip->n_notes);
  if (act >= DAW_SCREEN_ROLL_VEL) {
    if (targets(screen)) {
      daw_screen_edit(screen, "Note velocity");
      daw_roll_velocity(screen->h, clip, &screen->rsel,
                        (float)(act - DAW_SCREEN_ROLL_VEL) / 8.0f, 0);
      daw_screen_done(screen);
      notes_changed(screen);
    }

    return;
  }

  switch (act) {
  case DAW_SCREEN_ROLL_ADD:
    if (daw_roll_note_at(clip, screen->rpitch, screen->rtick) < 0) {
      toggle_note(screen);
    }

    return;
  case DAW_SCREEN_ROLL_DELETE:
    remove_notes(screen);
    return;
  case DAW_SCREEN_ROLL_COPY:
    copy_notes(screen, 0);
    return;
  case DAW_SCREEN_ROLL_CUT:
    copy_notes(screen, 1);
    return;
  case DAW_SCREEN_ROLL_PASTE:
    paste_notes(screen);
    return;
  case DAW_SCREEN_ROLL_DUPLICATE:
    if (targets(screen)) {
      daw_screen_edit(screen, "Duplicate notes");
      daw_roll_duplicate(screen->h, clip, &screen->rsel);
      daw_screen_done(screen);
      notes_changed(screen);
    }

    return;
  case DAW_SCREEN_ROLL_QUANTIZE: {
    if (!daw_roll_sel_count(&screen->rsel) && screen->rsel.n) {
      memset(screen->rsel.on, 1, screen->rsel.n); /* none selected: all */
    }

    const DAW_ARR_GRID grid =
        daw_screen_roll_grid(screen); /* zoomed out to bars: 16ths */
    daw_screen_edit(screen, "Quantize");
    const int did = daw_roll_quantize(screen->h, clip, &screen->rsel,
                                      grid.bars ? DAW_PPQN / 4 : grid.ticks);

    daw_screen_done(screen);
    if (did) {
      notes_changed(screen);
    }

    return;
  }

  case DAW_SCREEN_ROLL_ALL:
    if (screen->rsel.n) {
      memset(screen->rsel.on, 1, screen->rsel.n);
    }

    return;
  case DAW_SCREEN_ROLL_NONE:
    daw_roll_sel_clear(&screen->rsel);
    return;
  case DAW_SCREEN_ROLL_UP:
  case DAW_SCREEN_ROLL_DOWN:
  case DAW_SCREEN_ROLL_OCT_UP:
  case DAW_SCREEN_ROLL_OCT_DOWN: {
    const int up = act == DAW_SCREEN_ROLL_UP || act == DAW_SCREEN_ROLL_OCT_UP;
    const int octave = act >= DAW_SCREEN_ROLL_OCT_UP;

    moved(screen, 0, (up ? 1 : -1) * (octave ? 12 : 1));
    return;
  }

  case DAW_SCREEN_ROLL_DRAW:
    screen->roll_draw = !screen->roll_draw;
    snprintf(screen->msg, sizeof screen->msg, "%s",
             screen->roll_draw
                 ? "Draw mode: a press draws a note (drag: longer), "
                   "a press on one takes it out (b: off)"
                 : "Draw mode off.");
    return;
  case DAW_SCREEN_ROLL_FIT: {
    if (!daw_screen_roll_keyed(screen)) {
      return;
    }

    if (!daw_roll_sel_count(&screen->rsel) && screen->rsel.n) {
      memset(screen->rsel.on, 1, screen->rsel.n); /* none selected: all */
    }

    daw_screen_edit(screen, "Fit to key");
    const int count =
        daw_roll_fit_key(screen->h, clip, &screen->rsel, screen->p->key_root,
                         screen->p->key_scale);

    daw_screen_done(screen);
    if (count) {
      notes_changed(screen);
    }

    snprintf(screen->msg, sizeof screen->msg, "%d note%s moved into %s %s.",
             count, count == 1 ? "" : "s", daw_key_name(screen->p->key_root),
             daw_scales[screen->p->key_scale].name);
    return;
  }

  default:
    return;
  }
}

/* a right click: on a note (selected for it unless it is already), on
 * an empty cell (the cursor there), on the keys */
static void roll_menu(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                      int grid_row, int grid_col) {
  DAW_CLIP *clip = screen->roll_clip;
  screen->n_menu_text = 0;
  screen->menu_view = 1;
  daw_roll_sel_fit(&screen->rsel, clip->n_notes);
  const int rows = daw_screen_roll_rows(screen);

  if (grid_row >= 0 && grid_row < rows && grid_col >= 0 &&
      grid_col < daw_screen_roll_w(screen)) {
    const DAW_ROLL_HIT hit =
        daw_roll_hit(clip, &screen->roll, grid_row, grid_col);
    screen->rpitch = hit.pitch;
    screen->rtick = daw_screen_snaps(screen, 1, mouse->mods)
                        ? daw_screen_roll_snap(screen, hit.tick, -1)
                        : hit.tick;

    if (hit.note >= 0 && !screen->rsel.on[hit.note]) {
      daw_roll_sel_clear(&screen->rsel);
      screen->rsel.on[hit.note] = 1;
    }
  }

  const int sel = (int)daw_roll_sel_count(&screen->rsel);
  const int at = daw_roll_note_at(clip, screen->rpitch, screen->rtick);
  const unsigned some = sel || at >= 0 ? 0 : CTUI_POPMENU_OFF;
  CTUI_POPMENU_ITEM *items = screen->menu_items;
  int count = 0;

  if (at < 0 && !sel) {
    char name[8];
    daw_roll_name(daw_screen_roll_new_pitch(screen, screen->rpitch), name,
                  sizeof name);
    items[count++] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(screen, "&Add a note (%s)", name),
        .keys = "Enter",
        .act = DAW_SCREEN_ACT_ROLL,
        .arg = DAW_SCREEN_ROLL_ADD};
  }

  items[count++] = (CTUI_POPMENU_ITEM){.label = sel > 1 ? "&Delete the notes"
                                                        : "&Delete the note",
                                       .keys = "Del",
                                       .act = DAW_SCREEN_ACT_ROLL,
                                       .arg = DAW_SCREEN_ROLL_DELETE,
                                       .flags = some};
  items[count++] = (CTUI_POPMENU_ITEM){.label = "D&uplicate",
                                       .keys = "Ctrl+D",
                                       .act = DAW_SCREEN_ACT_ROLL,
                                       .arg = DAW_SCREEN_ROLL_DUPLICATE,
                                       .flags = some};
  items[count++] = (CTUI_POPMENU_ITEM){.label = "&Copy",
                                       .keys = "Ctrl+C",
                                       .act = DAW_SCREEN_ACT_ROLL,
                                       .arg = DAW_SCREEN_ROLL_COPY,
                                       .flags = some};
  items[count++] = (CTUI_POPMENU_ITEM){.label = "Cu&t",
                                       .keys = "Ctrl+X",
                                       .act = DAW_SCREEN_ACT_ROLL,
                                       .arg = DAW_SCREEN_ROLL_CUT,
                                       .flags = some};
  items[count++] =
      (CTUI_POPMENU_ITEM){.label = "&Paste",
                          .keys = "Ctrl+V",
                          .act = DAW_SCREEN_ACT_ROLL,
                          .arg = DAW_SCREEN_ROLL_PASTE,
                          .flags = screen->notes_board ? 0 : CTUI_POPMENU_OFF};
  CTUI_POPMENU_ITEM *menu_sub = screen->menu_sub[2];
  const int lk = daw_screen_roll_locked(screen);

  menu_sub[0] =
      (CTUI_POPMENU_ITEM){.label = lk ? "&Up a degree" : "&Up a semitone",
                          .keys = "Shift+Up",
                          .act = DAW_SCREEN_ACT_ROLL,
                          .arg = DAW_SCREEN_ROLL_UP};
  menu_sub[1] =
      (CTUI_POPMENU_ITEM){.label = lk ? "&Down a degree" : "&Down a semitone",
                          .keys = "Shift+Down",
                          .act = DAW_SCREEN_ACT_ROLL,
                          .arg = DAW_SCREEN_ROLL_DOWN};
  menu_sub[2] = (CTUI_POPMENU_ITEM){.label = "Up an &octave",
                                    .keys = "Alt+Up",
                                    .act = DAW_SCREEN_ACT_ROLL,
                                    .arg = DAW_SCREEN_ROLL_OCT_UP};
  menu_sub[3] = (CTUI_POPMENU_ITEM){.label = "Down an o&ctave",
                                    .keys = "Alt+Down",
                                    .act = DAW_SCREEN_ACT_ROLL,
                                    .arg = DAW_SCREEN_ROLL_OCT_DOWN};
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "&Transpose", .sub = menu_sub, .sub_count = 4, .flags = some};
  CTUI_POPMENU_ITEM *vel = screen->menu_sub[1];

  for (int k = 0; k < 8; k++) {
    vel[k] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(screen, "%d (%d %%)", (k + 1) * 127 / 8,
                                      (k + 1) * 100 / 8),
        .act = DAW_SCREEN_ACT_ROLL,
        .arg = DAW_SCREEN_ROLL_VEL + k + 1};
  }

  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "&Velocity", .sub = vel, .sub_count = 8, .flags = some};
  items[count++] = (CTUI_POPMENU_ITEM){.label = sel ? "&Quantize the notes"
                                                    : "&Quantize all",
                                       .keys = "Ctrl+U",
                                       .act = DAW_SCREEN_ACT_ROLL,
                                       .arg = DAW_SCREEN_ROLL_QUANTIZE};
  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  items[count++] = (CTUI_POPMENU_ITEM){.label = "Select a&ll",
                                       .keys = "Ctrl+A",
                                       .act = DAW_SCREEN_ACT_ROLL,
                                       .arg = DAW_SCREEN_ROLL_ALL};
  items[count++] = (CTUI_POPMENU_ITEM){.label = "Select &none",
                                       .keys = "Esc",
                                       .act = DAW_SCREEN_ACT_ROLL,
                                       .arg = DAW_SCREEN_ROLL_NONE,
                                       .flags = sel ? 0 : CTUI_POPMENU_OFF};
  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "Dra&w mode",
      .keys = "b",
      .act = DAW_SCREEN_ACT_ROLL,
      .arg = DAW_SCREEN_ROLL_DRAW,
      .flags = screen->roll_draw ? CTUI_POPMENU_CHECKED : 0};
  items[count++] = (CTUI_POPMENU_ITEM){.flags = CTUI_POPMENU_SEP};
  const int kn = daw_screen_key_items(screen, screen->menu_sub[5], 1);
  items[count++] = (CTUI_POPMENU_ITEM){
      .label =
          daw_screen_roll_keyed(screen)
              ? daw_screen_menu_text(screen, "&Key: %s %s%s",
                                     daw_key_name(screen->p->key_root),
                                     daw_scales[screen->p->key_scale].name,
                                     screen->p->key_lock ? " (locked)" : "")
              : "&Key: none",
      .sub = screen->menu_sub[5],
      .sub_count = kn};
  const int gn = daw_screen_grid_items(screen, 1, screen->menu_sub[4]);

  items[count++] = (CTUI_POPMENU_ITEM){
      .label = "&Grid", .sub = screen->menu_sub[4], .sub_count = gn};
  daw_screen_menu_show(screen, count, mouse->row, mouse->col);
}

/* a press in the velocities' row: the note starting in that column (and
 * the selection with it) dragged up / down */
static void vel_press(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                      int row, int grid_col) {
  DAW_CLIP *clip = screen->roll_clip;
  const DAW_ARR_VIEW *view = &screen->roll.time;
  int best = -1;

  for (size_t i = 0; i < clip->n_notes; i++) {
    if (daw_arr_tick_col(view, clip->notes[i].start) == grid_col &&
        (best < 0 || (i < screen->rsel.n && screen->rsel.on[i]))) {
      best = (int)i; /* a selected one first: the column's notes alike */
    }
  }

  if (best < 0) {
    return;
  }

  daw_roll_sel_fit(&screen->rsel, clip->n_notes);
  if (!screen->rsel.on[best]) {
    daw_roll_sel_clear(&screen->rsel);
    screen->rsel.on[best] = 1;
  }

  screen->gesture++;
  screen->vd.on = 1;
  screen->vd.note = best;
  screen->vd.px = mouse->py >= 0;
  screen->vd.y0 = screen->vd.px ? mouse->py : row;
  screen->vd.v0 = clip->notes[best].velocity;
  ctui_pointer_shape("ns-resize");
}

int daw_screen_roll_vel_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                             int row) {
  daw_screen_roll_check(screen);
  DAW_CLIP *clip = screen->detail == DETAIL_CLIP ? screen->roll_clip : NULL;

  if (!clip || clip->sample || screen->vd.note >= (int)clip->n_notes ||
      mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0) {
    screen->vd.on = 0;
    screen->gesture++;
    ctui_pointer_shape("default");

    return 1;
  }

  if (mouse->action != CTUI_MOUSE_MOTION) {
    return 1;
  }

  /* DRAG_PX of travel (rows: a 20th each) from 0 to full */
  const double d = screen->vd.px ? (double)(screen->vd.y0 - mouse->py) / DRAG_PX
                                 : (double)(screen->vd.y0 - row) / 20.0;
  float value = screen->vd.v0 + (float)d;
  value = value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
  const float dv = value - clip->notes[screen->vd.note].velocity;

  if (dv == 0.0f) {
    return 1;
  }

  daw_edit_begin(screen->h, "Note velocity",
                 ((uint64_t)(uintptr_t)clip * 31u) ^ (screen->gesture << 1) ^
                     0x9u);
  daw_roll_velocity(screen->h, clip, &screen->rsel, dv, 1);
  daw_screen_done(screen);
  notes_changed(screen);

  return 1;
}

/* --- the mouse ---------------------------------------------------------- */

int daw_screen_roll_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                          int row, int col) {
  daw_screen_roll_check(screen);
  DAW_CLIP *clip = screen->detail == DETAIL_CLIP ? screen->roll_clip : NULL;
  const int rows = daw_screen_roll_rows(screen);
  const int w = daw_screen_roll_w(screen);
  const int grid_row = row - screen->area_row - 1;
  const int grid_col = col - daw_screen_roll_col(screen);

  if (!clip) {
    return 0;
  }

  if (clip->sample) {
    return daw_screen_clip_mouse(screen, mouse, row, col);
  }

  if (mouse->action == CTUI_MOUSE_SCROLL) {
    /* sideways (a tilt): along, as shift+wheel; finer amounts their share */
    daw_arr_wheel(&screen->roll.time, &screen->wheel, mouse->scroll_x, 0);
    return 1;
  }

  if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
      mouse->action == CTUI_MOUSE_SCROLL_DOWN) {
    const int dir = mouse->action == CTUI_MOUSE_SCROLL_UP ? 1 : -1;
    if (mouse->mods & CTUI_MOD_CTRL) {
      daw_arr_zoom(&screen->roll.time, dir, grid_col >= 0 ? grid_col : 0);
    }

    else if (mouse->mods & CTUI_MOD_SHIFT) {
      screen->roll.time.left -= (int64_t)dir * 8 * screen->roll.time.zoom;
      screen->roll.time.left =
          screen->roll.time.left < 0 ? 0 : screen->roll.time.left;
    }

    else {
      screen->roll.top += dir * 3;
      screen->roll.top = screen->roll.top > 127 ? 127 : screen->roll.top;
      screen->roll.top =
          screen->roll.top < rows - 1 ? rows - 1 : screen->roll.top;
    }

    return 1;
  }

  const int in_panel = grid_row >= rows &&
                       grid_row < rows + daw_screen_roll_panel(screen) &&
                       grid_col >= 0 && grid_col < w;
  if (mouse->action == CTUI_MOUSE_PRESS && in_panel && screen->rlane_on &&
      (mouse->button == 0 || mouse->button == 2)) {
    screen->pane = PANE_DEVICES;
    daw_screen_roll_lane_press(screen, mouse, grid_row - rows,
                               grid_col); /* the lane's */
    return 1;
  }

  if (mouse->action == CTUI_MOUSE_PRESS && mouse->button == 2) {
    screen->pane = PANE_DEVICES;
    roll_menu(screen, mouse, grid_row, grid_col);
    return 1;
  }

  if (mouse->action != CTUI_MOUSE_PRESS || mouse->button != 0) {
    return 0;
  }

  screen->pane = PANE_DEVICES;
  if (grid_row < 0 && grid_col < 0) {
    /* the corner's grid name: the grid's menu */
    screen->n_menu_text = 0;
    const int count = daw_screen_grid_items(screen, 1, screen->menu_items);

    daw_screen_menu_show(screen, count, mouse->row + 1, mouse->col);
    return 1;
  }

  if (grid_row == rows && grid_col >= 0 && grid_col < w) {
    vel_press(screen, mouse, row, grid_col); /* the velocities' row */
    return 1;
  }

  if (grid_row < 0 || grid_row >= rows) {
    return 1; /* the ruler */
  }

  const int pitch = daw_roll_row_pitch(&screen->roll, grid_row);
  if (grid_col < 0) {
    /* the keyboard: the key heard */
    if (pitch >= 0 && pitch <= 127) {
      screen->rpitch = pitch;
      daw_screen_preview(screen, (uint8_t)pitch);
    }

    return 1;
  }

  if (grid_col >= w) {
    return 1;
  }

  DAW_ROLL_HIT hit = daw_roll_hit(clip, &screen->roll, grid_row, grid_col);
  if (hit.kind == DAW_ROLL_HIT_NONE) {
    return 1;
  }

  const long long now = daw_screen_now_ms();
  const int snaps = daw_screen_snaps(screen, 1, mouse->mods);
  const int64_t at =
      snaps ? daw_screen_roll_snap(screen, hit.tick, -1) : hit.tick;
  const int again = now - screen->click_ms < DOUBLE_MS &&
                    screen->click_slot == -2 && hit.pitch == screen->rpitch &&
                    at == screen->rtick;

  screen->click_ms = again ? 0 : now;
  screen->click_slot = -2; /* the roll's: not a knob's */
  screen->rpitch = hit.pitch;
  screen->rtick = at;
  daw_roll_sel_fit(&screen->rsel, clip->n_notes);

  if (screen->roll_draw) {
    /* draw mode: a note out, or one in, its end dragged on */
    if (hit.note >= 0) {
      toggle_note(screen);
      return 1;
    }

    screen->rpitch = daw_screen_roll_new_pitch(screen, hit.pitch);
    const int64_t b =
        snaps ? daw_screen_roll_step(screen, at, 1) : at + grid_len(screen);
    daw_screen_edit(screen, "Draw note");
    const int i =
        daw_roll_add(screen->h, clip, &screen->rsel, at, b - at, screen->rpitch,
                     screen->keys.velocity / 127.0f, 1);

    daw_screen_done(screen);
    notes_changed(screen);
    daw_screen_preview(screen, (uint8_t)screen->rpitch);

    if (i < 0) {
      return 1;
    }

    screen->nd = (__typeof__(screen->nd)){.on = 1,
                                          .kind = DAW_ROLL_HIT_NOTE_END,
                                          .note = i,
                                          .row0 = grid_row,
                                          .tick0 = hit.tick};
    screen->click_ms = 0;
    ctui_pointer_shape("ew-resize");

    return 1;
  }

  if (again) {
    /* a double click: a note there, or the one there out */
    toggle_note(screen);
    return 1;
  }

  if (hit.note < 0) {
    if (!(mouse->mods & CTUI_MOD_SHIFT)) {
      daw_roll_sel_clear(&screen->rsel);
    }

    /* dragged on, a rubber band; shift: over what's selected */
    daw_roll_sel_fit(&screen->band.base, screen->rsel.n);
    if (screen->rsel.n && screen->band.base.n) {
      memcpy(screen->band.base.on, screen->rsel.on, screen->rsel.n);
    }

    screen->band.on = 0;
    screen->band.t0 = screen->band.t1 = hit.tick;
    screen->band.p0 = screen->band.p1 = hit.pitch;
    screen->nd = (__typeof__(screen->nd)){.on = 1, .kind = DAW_ROLL_HIT_EMPTY};

    return 1;
  }

  if (mouse->mods & CTUI_MOD_SHIFT) {
    screen->rsel.on[hit.note] = !screen->rsel.on[hit.note];
    return 1;
  }

  if (!screen->rsel.on[hit.note]) {
    daw_roll_sel_clear(&screen->rsel);
    screen->rsel.on[hit.note] = 1;
  }

  daw_screen_preview(screen, (uint8_t)hit.pitch);
  screen->nd.on = 1;
  screen->nd.kind = hit.kind;
  screen->nd.note = hit.note;
  screen->nd.moved = 0;
  screen->nd.row0 = grid_row;
  screen->nd.tick0 = hit.tick;
  screen->nd.dt = 0;
  screen->nd.dp = 0;
  ctui_pointer_shape(hit.kind == DAW_ROLL_HIT_NOTE ? "grabbing" : "ew-resize");

  return 1;
}

/* the rubber band follows the pointer, the notes in it lit as it goes */
static int band_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                     const DAW_CLIP *clip, int row, int col) {
  if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0) {
    const int rows = daw_screen_roll_rows(screen);
    int grid_row = row - screen->area_row - 1;

    grid_row = grid_row < 0 ? 0 : (grid_row >= rows ? rows - 1 : grid_row);
    screen->band.on = 1;
    screen->band.t1 =
        daw_arr_col_tick(&screen->roll.time, col - daw_screen_roll_col(screen));
    screen->band.p1 = daw_roll_row_pitch(&screen->roll, grid_row);
    const int64_t a =
        screen->band.t0 < screen->band.t1 ? screen->band.t0 : screen->band.t1;
    const int64_t b =
        screen->band.t0 < screen->band.t1 ? screen->band.t1 : screen->band.t0;

    daw_roll_band(clip, &screen->rsel, &screen->band.base, a,
                  b + screen->roll.time.zoom, screen->band.p0, screen->band.p1);
    return 1;
  }

  if (mouse->action != CTUI_MOUSE_RELEASE && mouse->button >= 0) {
    return 0;
  }

  screen->nd.on = screen->band.on = 0;
  return 1;
}

int daw_screen_roll_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                         int row, int col) {
  daw_screen_roll_check(screen);
  DAW_CLIP *clip = screen->detail == DETAIL_CLIP ? screen->roll_clip : NULL;

  if (!clip || clip->sample || screen->nd.note >= (int)clip->n_notes) {
    screen->nd.on = 0;
    return 1;
  }

  if (screen->nd.kind == DAW_ROLL_HIT_EMPTY) {
    return band_drag(screen, mouse, clip, row, col);
  }

  const DAW_NOTE *note = &clip->notes[screen->nd.note];
  if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0) {
    const int64_t tick =
        daw_arr_col_tick(&screen->roll.time, col - daw_screen_roll_col(screen));
    const int64_t delta = tick - screen->nd.tick0;
    const int free = !daw_screen_snaps(screen, 1, mouse->mods);

    if (screen->nd.kind == DAW_ROLL_HIT_NOTE_END) {
      const int64_t end = note->start + note->length;
      screen->nd.dt =
          (free ? end + delta : daw_screen_roll_snap(screen, end + delta, 0)) -
          end;
    }

    else {
      screen->nd.dt =
          (free ? note->start + delta
                : daw_screen_roll_snap(screen, note->start + delta, 0)) -
          note->start;
    }

    screen->nd.dp = screen->nd.kind == DAW_ROLL_HIT_NOTE
                        ? screen->nd.row0 - (row - screen->area_row - 1)
                        : 0;
    screen->nd.steps = screen->nd.dp && daw_screen_roll_locked(screen)
                           ? degrees(screen, note->pitch,
                                     daw_screen_roll_new_pitch(
                                         screen, note->pitch + screen->nd.dp))
                           : 0;
    const int was = screen->nd.moved;

    screen->nd.moved = screen->nd.dt || screen->nd.dp;
    if (screen->nd.moved && (screen->nd.dp || !was) &&
        screen->nd.kind == DAW_ROLL_HIT_NOTE) {
      /* heard at its new pitch */
      int pitch = note->pitch + screen->nd.dp;
      if (daw_screen_roll_locked(screen) && screen->nd.dp) {
        pitch = daw_scale_step(screen->p->key_root, screen->p->key_scale,
                               note->pitch, screen->nd.steps);
      }

      if (pitch >= 0 && pitch <= 127) {
        daw_screen_preview(screen, (uint8_t)pitch);
      }
    }

    return 1;
  }

  if (mouse->action != CTUI_MOUSE_RELEASE && mouse->button >= 0) {
    return 0;
  }

  screen->nd.on = 0;
  ctui_pointer_shape("default");

  if (!screen->nd.moved) {
    return 1;
  }

  const int64_t min = DAW_PPQN / 16;
  int did = 0;

  switch (screen->nd.kind) {
  case DAW_ROLL_HIT_NOTE_START:
    daw_screen_edit(screen, "Trim notes");
    did = daw_roll_trim(screen->h, clip, &screen->rsel, screen->nd.dt, min);
    break;
  case DAW_ROLL_HIT_NOTE_END:
    daw_screen_edit(screen, "Resize notes");
    did = daw_roll_resize(screen->h, clip, &screen->rsel, screen->nd.dt, min);
    break;
  default:
    daw_screen_edit(screen, "Move notes");
    did = daw_screen_roll_locked(screen) && screen->nd.dp
              ? move_sel_key(screen, screen->nd.dt, screen->nd.steps)
              : move_sel(screen, screen->nd.dt, screen->nd.dp);
    break;
  }

  daw_screen_done(screen);
  if (did) {
    notes_changed(screen);
  }

  return 1;
}
