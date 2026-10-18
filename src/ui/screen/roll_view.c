#define _POSIX_C_SOURCE 200809L

/* The piano roll (d3c; ui/roll.h has its logic): a clip's notes in the
 * part under the Arrangement -- a keyboard down the left, a ruler in the
 * song's bars, the notes as bars in their track's colour (lighter when
 * selected, dim outside the clip), the clip's end, the cursor, the
 * playhead, the velocities along the bottom row; its keys and the
 * mouse, every edit a command. */

#include "screen_internal.h"

/* the part's rows: the ruler, the pitches, the velocities */
static int grid_rows(const SCREEN *s) {
  return s->area_h - 2 > 0 ? s->area_h - 2 : 0;
}

/* the grid's first column on the screen and its width */
static int grid_col(const SCREEN *s) {
  return s->area_col + DAW_ROLL_KEYS_W + 1;
}

static int grid_w(const SCREEN *s) {
  int w = s->area_col + s->area_w - grid_col(s);
  return w > 0 ? w : 0;
}

static DAW_ARR_GRID grid(const SCREEN *s) {
  /* the clip's view's own zoom, the song's bars */
  DAW_ARR_VIEW v = s->roll.time;
  v.left += s->roll_clip ? s->roll_clip->start : 0;
  return daw_arr_grid(s->p, &v);
}

/* tick (from the clip's start) on the song's grid */
static int64_t snap(const SCREEN *s, int64_t tick, int dir) {
  const int64_t at = s->roll_clip->start;
  return daw_arr_snap(s->p, grid(s), at + tick, dir) - at;
}

static int64_t step(const SCREEN *s, int64_t tick, int dir) {
  const int64_t at = s->roll_clip->start;
  return daw_arr_step(s->p, grid(s), at + tick, dir) - at;
}

void daw_screen_roll_open(SCREEN *s, DAW_CLIP *c) {
  if (!c) {
    return;
  }
  if (c != s->roll_clip) {
    s->roll_clip = c;
    s->cv_marker = -1;
    s->cv_mdrag = 0;
    daw_roll_view_init(&s->roll, c, grid_rows(s), grid_w(s));
    daw_roll_sel_fit(&s->rsel, c->n_notes);
    daw_roll_sel_clear(&s->rsel);
    int lo, hi;
    s->rpitch = daw_arr_pitches(c, &lo, &hi) ? hi : 60;
    s->rtick = 0;
  }
  s->detail = DETAIL_CLIP;
  s->pane = PANE_DEVICES;
}

void daw_screen_roll_check(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  if (s->roll_clip && (!t || daw_arr_clip_index(t, s->roll_clip) < 0)) {
    s->roll_clip = NULL; /* never compared again: its address may be reused */
  }
  if (s->detail != DETAIL_CLIP) {
    return;
  }
  if (!t || !s->roll_clip) {
    s->detail = DETAIL_DEVICES; /* gone, or another track's */
    s->roll_clip = NULL;
    s->nd.on = 0;
    return;
  }
  daw_roll_sel_fit(&s->rsel, s->roll_clip->n_notes);
}

/* --- drawing ------------------------------------------------------------ */

typedef struct {
  CTUI_CELL note, sel, out, vel, vel_sel;
} NOTE_STYLE;

static NOTE_STYLE note_style(const SCREEN *s, float velocity) {
  NOTE_STYLE ns;
  if (!s->look_on) {
    const int c = daw_screen_track_ansi(s->track);
    ns.note = (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = c};
    ns.sel = (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = CTUI_COLOR_WHITE};
    ns.out = (CTUI_CELL){.fg = c, .attr = CTUI_ATTR_DIM};
    ns.vel = (CTUI_CELL){.fg = c};
    ns.vel_sel = (CTUI_CELL){.fg = CTUI_COLOR_WHITE};
    return ns;
  }
  static const unsigned char BLACK[3] = {0x10, 0x10, 0x14};
  static const unsigned char WHITE[3] = {0xf4, 0xf4, 0xf4};
  const unsigned char *col = daw_screen_track_rgb(s->track);
  unsigned char body[3], lit[3], dim[3];
  /* quieter notes darker: down to 55 % black at velocity 0 */
  daw_screen_mix(body, col, BLACK, (int)((1.0f - velocity) * 55.0f));
  daw_screen_mix(lit, col, WHITE, 60);
  daw_screen_mix(dim, col, BLACK, 75);
  ns.note = daw_screen_rgb(BLACK, body, 0);
  ns.sel = daw_screen_rgb(BLACK, lit, CTUI_ATTR_BOLD);
  ns.out = daw_screen_rgb(col, dim, 0);
  ns.vel = daw_screen_rgb(col, BLACK, 0);
  ns.vel.color_mode = CTUI_COLOR_MODE_RGB_FG;
  ns.vel_sel = daw_screen_rgb(lit, BLACK, 0);
  ns.vel_sel.color_mode = CTUI_COLOR_MODE_RGB_FG;
  return ns;
}

static void keyboard(SCREEN *s, CTUI_COMPOSITOR *c, int rows) {
  static const unsigned char W[3] = {0xd8, 0xd8, 0xd4},
                             WT[3] = {0x30, 0x30, 0x30};
  static const unsigned char B[3] = {0x2a, 0x2a, 0x30},
                             BT[3] = {0xb0, 0xb0, 0xb0};
  const CTUI_CELL white =
      s->look_on ? daw_screen_rgb(WT, W, 0)
                 : (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = CTUI_COLOR_WHITE};
  const CTUI_CELL black = s->look_on ? daw_screen_rgb(BT, B, 0) : s->text;
  for (int r = 0; r < rows; r++) {
    const int pitch = daw_roll_row_pitch(&s->roll, r);
    const int y = s->area_row + 1 + r;
    if (pitch < 0 || pitch > 127) {
      daw_screen_fill(s, c, y, s->area_col, DAW_ROLL_KEYS_W, " ", &s->text);
      continue;
    }
    const int lit = s->held[pitch] > 0 || s->midi_held[pitch];
    const CTUI_CELL *st = lit ? &s->sel
                          : pitch == s->rpitch && s->pane == PANE_DEVICES
                              ? &s->accent
                          : daw_roll_black(pitch) ? &black
                                                  : &white;
    char name[8] = "";
    if (pitch % 12 == 0 || pitch == s->rpitch) {
      daw_roll_name(pitch, name, sizeof name);
    }
    char cell[16];
    snprintf(cell, sizeof cell, "%-*s", DAW_ROLL_KEYS_W, name);
    daw_screen_put_cut(s, c, y, s->area_col, cell, DAW_ROLL_KEYS_W, st);
    daw_screen_put(s, c, y, s->area_col + DAW_ROLL_KEYS_W, "│", &s->frame);
  }
}

void daw_screen_roll_view(SCREEN *s, CTUI_COMPOSITOR *c) {
  const DAW_CLIP *clip = s->roll_clip;
  if (clip && clip->sample) {
    daw_screen_clip_view(s, c); /* an audio clip: clip_view.c */
    return;
  }
  const int rows = grid_rows(s), w = grid_w(s), x0 = grid_col(s);
  if (!clip || s->area_h < 3 || w <= 0) {
    return;
  }
  const DAW_ARR_VIEW *v = &s->roll.time;
  /* the ruler: the song's bars over the clip */
  DAW_ARR_VIEW song = *v;
  song.left += clip->start;
  char buf[4096];
  uint8_t lines[1024] = {0};
  daw_arr_ruler(s->p, &song, w < 1024 ? w : 1024, buf, sizeof buf, lines);
  char gname[32], head[64];
  daw_arr_grid_name(grid(s), gname, sizeof gname);
  snprintf(head, sizeof head, "%s", gname);
  daw_screen_put_cut(s, c, s->area_row, s->area_col, head, DAW_ROLL_KEYS_W,
                     &s->dim);
  daw_screen_put_cut(s, c, s->area_row, x0, buf, w, &s->dim);
  keyboard(s, c, rows);
  /* the grid: black keys' rows shaded, bar lines, past the clip dim */
  const CTUI_CELL shade =
      s->look_on ? daw_screen_rgb((const unsigned char[3]){0x50, 0x50, 0x58},
                                  (const unsigned char[3]){0x1a, 0x1a, 0x20}, 0)
                 : s->dim;
  const int end_col = daw_arr_tick_col(v, clip->length);
  for (int r = 0; r < rows; r++) {
    const int pitch = daw_roll_row_pitch(&s->roll, r);
    const int y = s->area_row + 1 + r;
    const int black = pitch >= 0 && pitch <= 127 && daw_roll_black(pitch);
    for (int x = 0; x < w; x++) {
      const char *g = x < 1024 && lines[x] ? "┊" : (x > end_col ? "·" : " ");
      daw_screen_put(s, c, y, x0 + x, g, black ? &shade : &s->frame);
    }
    if (end_col >= 0 && end_col < w) {
      daw_screen_put(s, c, y, x0 + end_col, "┃", &s->accent);
    }
  }
  /* the notes, the selection lit (moved by a drag while it goes on) */
  const int64_t dt = s->nd.on && s->nd.moved ? s->nd.dt : 0;
  const int dp = s->nd.on && s->nd.moved ? s->nd.dp : 0;
  const int vrow = s->area_row + 1 + rows;
  daw_screen_fill(s, c, vrow, s->area_col, DAW_ROLL_KEYS_W, " ", &s->text);
  daw_screen_put(s, c, vrow, s->area_col, "vel", &s->dim);
  for (size_t i = 0; i < clip->n_notes; i++) {
    const DAW_NOTE *n = &clip->notes[i];
    const int sel = i < s->rsel.n && s->rsel.on[i];
    /* a drag's ghost: moved, its start trimmed or its end resized */
    int64_t start = n->start, len = n->length;
    if (sel && s->nd.kind == DAW_ROLL_HIT_NOTE_END) {
      len = len + dt < 1 ? 1 : len + dt;
    } else if (sel && s->nd.kind == DAW_ROLL_HIT_NOTE_START) {
      start += dt < len ? dt : len - 1;
      len -= dt < len ? dt : len - 1;
    } else if (sel) {
      start += dt;
    }
    const int pitch = n->pitch + (sel ? dp : 0);
    const int r = daw_roll_pitch_row(&s->roll, pitch);
    int a = daw_arr_tick_col(v, start);
    int b = daw_arr_tick_col(v, start + len - 1);
    if (b < 0 || a >= w) {
      continue;
    }
    const NOTE_STYLE ns = note_style(s, n->velocity);
    const int inside = start >= 0 && start < clip->length;
    const CTUI_CELL *st = sel ? &ns.sel : (inside ? &ns.note : &ns.out);
    const int first = a;
    a = a < 0 ? 0 : a;
    b = b >= w ? w - 1 : b;
    if (r >= 0 && r < rows) {
      for (int x = a; x <= b; x++) {
        daw_screen_put(s, c, s->area_row + 1 + r, x0 + x,
                       x == first ? "▏" : " ", st);
      }
    }
    if (first >= 0) {
      static const char *const BARS[] = {"▁", "▂", "▃", "▄",
                                         "▅", "▆", "▇", "█"};
      int k = (int)(n->velocity * 8.0f);
      k = k > 7 ? 7 : (k < 0 ? 0 : k);
      daw_screen_put(s, c, vrow, x0 + first, BARS[k],
                     sel ? &ns.vel_sel : &ns.vel);
    }
  }
  /* the cursor while the roll has the keys */
  const int cr = daw_roll_pitch_row(&s->roll, s->rpitch);
  const int cc = daw_arr_tick_col(v, s->rtick);
  if (s->pane == PANE_DEVICES && cr >= 0 && cr < rows && cc >= 0 && cc < w) {
    const int at = daw_roll_note_at(clip, s->rpitch, s->rtick);
    daw_screen_put(s, c, s->area_row + 1 + cr, x0 + cc, at >= 0 ? "▒" : " ",
                   &s->sel);
  }
  /* the playhead down the grid while it plays */
  if (s->st.playing) {
    const int64_t play = daw_tempo_map_tick(&s->p->tempo, s->st.frame);
    const int ph = daw_arr_tick_col(v, play - clip->start);
    if (ph >= 0 && ph < w) {
      for (int r = 0; r < rows; r++) {
        daw_screen_put(s, c, s->area_row + 1 + r, x0 + ph, "│", &s->accent);
      }
      daw_screen_put(s, c, s->area_row, x0 + ph, "▼", &s->accent);
    }
  }
  if (s->roll.top < 127) {
    daw_screen_put(s, c, s->area_row + 1, x0 + w - 1, "▲", &s->accent);
  }
  if (s->roll.top - rows + 1 > 0) {
    daw_screen_put(s, c, s->area_row + rows, x0 + w - 1, "▼", &s->accent);
  }
}

/* --- edits -------------------------------------------------------------- */

/* after an edit of the notes: the song again, the selection in step */
static void notes_changed(SCREEN *s) {
  daw_roll_sel_fit(&s->rsel, s->roll_clip->n_notes);
  daw_screen_reinstall(s);
  if (s->looping) {
    daw_engine_loop(s->e, 1, s->loop[0], s->loop[1]);
  }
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
  const DAW_NOTE was = f >= 0 ? c->notes[f] : (DAW_NOTE){0, 0, 0, 0};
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

static void moved(SCREEN *s, int64_t dt, int dp) {
  if (!targets(s)) {
    return;
  }
  daw_screen_edit(s, dp ? "Transpose notes" : "Move notes");
  int did = move_sel(s, dt, dp);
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
    const int64_t a = snap(s, s->rtick, -1);
    const int64_t b = step(s, a, 1);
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
      t->id != s->play_id || s->st.playing || s->rec ||
      daw_arr_clip_index(t, c) < 0) {
    s->step = (DAW_UI_STEP){0};
    return;
  }
  if (on) {
    const int64_t a = snap(s, s->rtick, -1);
    daw_screen_edit(s, "Step input");
    daw_roll_add(s->h, c, &s->rsel, a, step(s, a, 1) - a, pitch, velocity, 0);
    daw_screen_done(s);
    notes_changed(s);
  }
  if (daw_ui_step_input(&s->step, on, pitch)) {
    s->rtick = step(s, snap(s, s->rtick, -1), 1);
    daw_roll_reveal(&s->roll, s->rpitch, s->rtick, grid_rows(s), grid_w(s));
  }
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
  const int rows = grid_rows(s), w = grid_w(s);
  switch (k->type) {
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN: {
    const int dir = k->type == CTUI_KEY_UP ? 1 : -1;
    if (ctrl) {
      velocity(s, dir * 0.1f);
    } else if (shift || alt) {
      moved(s, 0, dir * (alt ? 12 : 1));
    } else {
      s->rpitch += dir;
      s->rpitch = s->rpitch < 0 ? 0 : (s->rpitch > 127 ? 127 : s->rpitch);
      s->gesture++;
    }
    daw_roll_reveal(&s->roll, s->rpitch, s->rtick, rows, w);
    return 1;
  }
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT: {
    const int dir = k->type == CTUI_KEY_LEFT ? -1 : 1;
    if (shift) {
      moved(s, step(s, s->rtick, dir) - s->rtick, 0);
    } else if (alt) {
      const DAW_ARR_GRID g = grid(s);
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
      s->rtick = step(s, s->rtick, dir);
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
  case 0x01: /* ctrl+A */
    daw_roll_sel_fit(&s->rsel, c->n_notes);
    if (s->rsel.n) {
      memset(s->rsel.on, 1, s->rsel.n);
    }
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
    const DAW_ARR_GRID g = grid(s); /* zoomed out to bars: 16ths */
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

/* --- the mouse ---------------------------------------------------------- */

int daw_screen_roll_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                          int col) {
  daw_screen_roll_check(s);
  DAW_CLIP *c = s->detail == DETAIL_CLIP ? s->roll_clip : NULL;
  const int rows = grid_rows(s), w = grid_w(s);
  const int gr = r - s->area_row - 1, gc = col - grid_col(s);
  if (!c) {
    return 0;
  }
  if (c->sample) {
    return daw_screen_clip_mouse(s, m, r, col);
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
  if (m->action != CTUI_MOUSE_PRESS || m->button != 0) {
    return 0;
  }
  s->pane = PANE_DEVICES;
  if (gr < 0 || gr >= rows) {
    return 1; /* the ruler, the velocities */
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
  const int again = now - s->click_ms < DOUBLE_MS && s->click_slot == -2 &&
                    h.pitch == s->rpitch && snap(s, h.tick, -1) == s->rtick;
  s->click_ms = again ? 0 : now;
  s->click_slot = -2; /* the roll's: not a knob's */
  s->rpitch = h.pitch;
  s->rtick = snap(s, h.tick, -1);
  daw_roll_sel_fit(&s->rsel, c->n_notes);
  if (again) {
    /* a double click: a note there, or the one there out */
    toggle_note(s);
    return 1;
  }
  if (h.note < 0) {
    if (!(m->mods & CTUI_MOD_SHIFT)) {
      daw_roll_sel_clear(&s->rsel);
    }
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

int daw_screen_roll_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                         int col) {
  daw_screen_roll_check(s);
  DAW_CLIP *c = s->detail == DETAIL_CLIP ? s->roll_clip : NULL;
  if (!c || c->sample || s->nd.note >= (int)c->n_notes) {
    s->nd.on = 0;
    return 1;
  }
  const DAW_NOTE *n = &c->notes[s->nd.note];
  if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
    const int64_t tick = daw_arr_col_tick(&s->roll.time, col - grid_col(s));
    const int64_t d = tick - s->nd.tick0;
    const int free = (m->mods & CTUI_MOD_ALT) != 0;
    if (s->nd.kind == DAW_ROLL_HIT_NOTE_END) {
      const int64_t end = n->start + n->length;
      s->nd.dt = (free ? end + d : snap(s, end + d, 0)) - end;
    } else {
      s->nd.dt = (free ? n->start + d : snap(s, n->start + d, 0)) - n->start;
    }
    s->nd.dp = s->nd.kind == DAW_ROLL_HIT_NOTE
                   ? s->nd.row0 - (r - s->area_row - 1)
                   : 0;
    const int was = s->nd.moved;
    s->nd.moved = s->nd.dt || s->nd.dp;
    if (s->nd.moved && (s->nd.dp || !was) && s->nd.kind == DAW_ROLL_HIT_NOTE) {
      /* heard at its new pitch */
      const int p = n->pitch + s->nd.dp;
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
    did = move_sel(s, s->nd.dt, s->nd.dp);
    break;
  }
  daw_screen_done(s);
  if (did) {
    notes_changed(s);
  }
  return 1;
}
