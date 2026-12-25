#define _POSIX_C_SOURCE 200809L

/* The piano roll (d3c; ui/roll.h has its logic): a clip's notes in the
 * part under the Arrangement -- a keyboard down the left, a ruler in the
 * song's bars, the notes as bars in their track's colour (lighter when
 * selected, dim outside the clip), the clip's end, the cursor, the
 * playhead, the velocities along the bottom row. Its keys and the
 * mouse, every edit a command, are roll_edit.c's. */

#include "screen_internal.h"

#include "ui/palette.h"

/* the part's rows: the ruler, the pitches, the panel (the velocities or
 * a lane: roll_lane.c) */
int daw_screen_roll_rows(const SCREEN *screen) {
  const int count = screen->area_h - 1 - daw_screen_roll_panel(screen);
  return count > 0 ? count : 0;
}

/* the grid's first column on the screen and its width */
int daw_screen_roll_col(const SCREEN *screen) {
  return screen->area_col + DAW_ROLL_KEYS_W + 1;
}

int daw_screen_roll_w(const SCREEN *screen) {
  int w = screen->area_col + screen->area_w - daw_screen_roll_col(screen);
  return w > 0 ? w : 0;
}

DAW_ARR_GRID daw_screen_roll_grid(const SCREEN *screen) {
  /* the clip's view's own zoom, the song's bars */
  DAW_ARR_VIEW view = screen->roll.time;
  view.left += screen->roll_clip ? screen->roll_clip->start : 0;
  return daw_arr_grid(screen->p, &view);
}

/* tick (from the clip's start) on the song's grid */
int64_t daw_screen_roll_snap(const SCREEN *screen, int64_t tick, int dir) {
  const int64_t at = screen->roll_clip->start;
  return daw_arr_snap(screen->p, daw_screen_roll_grid(screen), at + tick, dir) -
         at;
}

int64_t daw_screen_roll_step(const SCREEN *screen, int64_t tick, int dir) {
  const int64_t at = screen->roll_clip->start;
  return daw_arr_step(screen->p, daw_screen_roll_grid(screen), at + tick, dir) -
         at;
}

/* the song's key while it has one (engine/scale.h), locked or not */
int daw_screen_roll_keyed(const SCREEN *screen) {
  return screen->p->key_scale > 0;
}
int daw_screen_roll_locked(const SCREEN *screen) {
  return daw_screen_roll_keyed(screen) && screen->p->key_lock;
}
static int in_key(const SCREEN *screen, int pitch) {
  return daw_scale_in(screen->p->key_root, screen->p->key_scale, pitch);
}
/* a pitch for a new note: itself, or the nearest in key when locked */
int daw_screen_roll_new_pitch(const SCREEN *screen, int pitch) {
  if (!daw_screen_roll_locked(screen)) {
    return pitch;
  }

  const int p =
      daw_scale_snap(screen->p->key_root, screen->p->key_scale, pitch, 0);
  return p >= 0 ? p : pitch;
}

void daw_screen_roll_open(SCREEN *screen, DAW_CLIP *clip) {
  if (!clip) {
    return;
  }

  if (clip != screen->roll_clip) {
    screen->roll_clip = clip;
    screen->cv_marker = -1;
    screen->cv_mdrag = 0;
    screen->cv_whole = 0;
    const DAW_ARR_GRIDSET grids = screen->roll.time.grid; /* the roll's, kept */

    daw_roll_view_init(&screen->roll, clip, daw_screen_roll_rows(screen),
                       daw_screen_roll_w(screen));
    screen->roll.time.grid = grids;
    daw_roll_sel_fit(&screen->rsel, clip->n_notes);
    daw_roll_sel_clear(&screen->rsel);
    int lo;
    int hi;
    screen->rpitch = daw_arr_pitches(clip, &lo, &hi) ? hi : 60;
    screen->rtick = 0;
  }

  screen->detail = DETAIL_CLIP;
  screen->pane = PANE_DEVICES;
}

void daw_screen_roll_check(SCREEN *screen) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (screen->roll_clip &&
      (!track || daw_arr_clip_index(track, screen->roll_clip) < 0)) {
    screen->roll_clip =
        NULL; /* never compared again: its address may be reused */
  }

  if (screen->detail != DETAIL_CLIP) {
    return;
  }

  if (!track || !screen->roll_clip) {
    screen->detail = DETAIL_DEVICES; /* gone, or another track's */
    screen->roll_clip = NULL;
    screen->nd.on = 0;

    return;
  }

  daw_roll_sel_fit(&screen->rsel, screen->roll_clip->n_notes);
}

/* --- drawing ------------------------------------------------------------ */

typedef struct {
  CTUI_CELL note, sel, out, vel, vel_sel;
} NOTE_STYLE;

static NOTE_STYLE note_style(const SCREEN *screen, float velocity) {
  NOTE_STYLE ns;
  if (!screen->look_on) {
    const int c = daw_screen_track_ansi(screen, screen->track);
    ns.note = (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = c};
    ns.sel = (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = CTUI_COLOR_WHITE};
    ns.out = (CTUI_CELL){.fg = c, .attr = CTUI_ATTR_DIM};
    ns.vel = (CTUI_CELL){.fg = c};
    ns.vel_sel = (CTUI_CELL){.fg = CTUI_COLOR_WHITE};

    return ns;
  }

  unsigned char BLACK[3];
  daw_ui_pal((const unsigned char[3]){0x10, 0x10, 0x14}, BLACK);
  unsigned char WHITE[3];
  daw_ui_pal((const unsigned char[3]){0xf4, 0xf4, 0xf4}, WHITE);
  const unsigned char *col = daw_screen_track_rgb(screen, screen->track);
  unsigned char body[3];
  unsigned char lit[3];
  unsigned char dim[3];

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

static void keyboard(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows) {
  unsigned char W[3];
  unsigned char WT[3];
  unsigned char B[3];
  unsigned char BT[3];

  daw_ui_pal((const unsigned char[3]){0xd8, 0xd8, 0xd4}, W);
  daw_ui_pal((const unsigned char[3]){0x30, 0x30, 0x30}, WT);
  daw_ui_pal((const unsigned char[3]){0x2a, 0x2a, 0x30}, B);
  daw_ui_pal((const unsigned char[3]){0xb0, 0xb0, 0xb0}, BT);
  const CTUI_CELL white = screen->look_on ? daw_screen_rgb(WT, W, 0)
                                          : (CTUI_CELL){.fg = CTUI_COLOR_BLACK,
                                                        .bg = CTUI_COLOR_WHITE};
  const CTUI_CELL black =
      screen->look_on ? daw_screen_rgb(BT, B, 0) : screen->text;

  for (int r = 0; r < rows; r++) {
    const int pitch = daw_roll_row_pitch(&screen->roll, r);
    const int y = screen->area_row + 1 + r;

    if (pitch < 0 || pitch > 127) {
      daw_screen_fill(screen, comp, y, screen->area_col, DAW_ROLL_KEYS_W, " ",
                      &screen->text);
      continue;
    }

    const int lit = screen->held[pitch] > 0 || screen->midi_held[pitch];
    const CTUI_CELL *style =
        lit ? &screen->sel
        : pitch == screen->rpitch && screen->pane == PANE_DEVICES
            ? &screen->accent
        : daw_roll_black(pitch) ? &black
                                : &white;
    char name[8] = "";
    const int root = daw_screen_roll_keyed(screen) ? screen->p->key_root : 0;

    if ((pitch - root) % 12 == 0 || pitch == screen->rpitch) {
      daw_roll_name(pitch, name, sizeof name);
    }

    char cell[16];
    snprintf(cell, sizeof cell, "%-*s", DAW_ROLL_KEYS_W, name);
    daw_screen_put_cut(screen, comp, y, screen->area_col, cell, DAW_ROLL_KEYS_W,
                       style);

    if (daw_screen_roll_keyed(screen) && in_key(screen, pitch) &&
        strlen(name) < DAW_ROLL_KEYS_W) {
      daw_screen_put(screen, comp, y, screen->area_col + DAW_ROLL_KEYS_W - 1,
                     "•", style);
    }

    daw_screen_put(screen, comp, y, screen->area_col + DAW_ROLL_KEYS_W, "│",
                   &screen->frame);
  }
}

/* the notes' velocities along row y, a bar at each one's start (moved
 * by a drag while it goes on) */
static void velocities(SCREEN *screen, CTUI_COMPOSITOR *comp, int y, int w,
                       int64_t dt) {
  static const char *const BARS[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
  const DAW_CLIP *clip = screen->roll_clip;
  const int x0 = daw_screen_roll_col(screen);

  for (size_t i = 0; i < clip->n_notes; i++) {
    const DAW_NOTE *note = &clip->notes[i];
    const int sel = i < screen->rsel.n && screen->rsel.on[i];
    int64_t start = note->start;

    if (sel && screen->nd.kind == DAW_ROLL_HIT_NOTE_START) {
      start += dt < note->length ? dt : note->length - 1;
    }

    else if (sel && screen->nd.kind != DAW_ROLL_HIT_NOTE_END) {
      start += dt;
    }

    const int first = daw_arr_tick_col(&screen->roll.time, start);
    if (first < 0 || first >= w) {
      continue;
    }

    const NOTE_STYLE ns = note_style(screen, note->velocity);
    int idx = (int)(note->velocity * 8.0f);

    idx = idx > 7 ? 7 : (idx < 0 ? 0 : idx);
    daw_screen_put(screen, comp, y, x0 + first, BARS[idx],
                   sel ? &ns.vel_sel : &ns.vel);
  }
}

void daw_screen_roll_view(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  const DAW_CLIP *clip = screen->roll_clip;
  if (clip && clip->sample) {
    daw_screen_clip_view(screen, comp); /* an audio clip: clip_view.c */
    return;
  }

  if (!clip || screen->area_h < 3 || daw_screen_roll_w(screen) <= 0) {
    return;
  }

  daw_screen_roll_glide_step(screen, comp);
  daw_screen_roll_glide_begin(screen); /* moving: the view on its way, a row
                                   * and a column more (the spills) */
  /* the notes' rows (one more gliding: the panel's first row, moved into
   * the layer's spill before the panel's drawn) */
  const int vrows = daw_screen_roll_rows(screen);
  const int rows = vrows + screen->rglide.ext;
  const int w = daw_screen_roll_w(screen);
  const int x0 = daw_screen_roll_col(screen);
  const DAW_ARR_VIEW *view = &screen->roll.time;
  /* the ruler: the song's bars over the clip */
  DAW_ARR_VIEW song = *view;
  song.left += clip->start;
  char buf[4096];
  uint8_t lines[1024] = {0};
  daw_arr_ruler(screen->p, &song, w < 1024 ? w : 1024, buf, sizeof buf, NULL);
  char gname[32];
  char head[64];

  daw_arr_grid_name(daw_screen_roll_grid(screen), gname, sizeof gname);
  snprintf(head, sizeof head, "%s%s", screen->roll_draw ? "✎" : "", gname);
  daw_screen_put_cut(screen, comp, screen->area_row, screen->area_col, head,
                     DAW_ROLL_KEYS_W, &screen->dim);
  daw_screen_put_cut(screen, comp, screen->area_row, x0, buf, w, &screen->dim);
  keyboard(screen, comp, rows);
  /* the grid: black keys' rows shaded, bar lines, past the clip dim */
  const CTUI_CELL shade =
      screen->look_on
          ? daw_screen_rgb(
                daw_ui_pal_c((const unsigned char[3]){0x50, 0x50, 0x58}),
                daw_ui_pal_c((const unsigned char[3]){0x1a, 0x1a, 0x20}), 0)
          : screen->dim;
  const int end_col = daw_arr_tick_col(view, clip->length);
  daw_screen_grid_lines(screen, &song, daw_screen_roll_grid(screen),
                        w < 1024 ? w : 1024, lines);
  const CTUI_CELL fine = daw_screen_fine_line(screen);

  for (int r = 0; r < rows; r++) {
    const int pitch = daw_roll_row_pitch(&screen->roll, r);
    const int y = screen->area_row + 1 + r;
    /* a key's: the rows out of it shaded, else the black keys' */
    const int dark = pitch >= 0 && pitch <= 127 &&
                     (daw_screen_roll_keyed(screen) ? !in_key(screen, pitch)
                                                    : daw_roll_black(pitch));

    for (int x = 0; x < w; x++) {
      const int line = x < 1024 ? lines[x] : 0;
      const char *group_name = line == 2 ? "┊"
                               : line    ? "╎"
                                         : (x > end_col ? "·" : " ");

      daw_screen_put(screen, comp, y, x0 + x, group_name,
                     dark ? &shade : (line == 1 ? &fine : &screen->frame));
    }

    if (end_col >= 0 && end_col < w) {
      daw_screen_put(screen, comp, y, x0 + end_col, "┃", &screen->accent);
    }
  }

  /* the notes, the selection lit (moved by a drag while it goes on) */
  const int64_t dt = screen->nd.on && screen->nd.moved ? screen->nd.dt : 0;
  const int pitch_delta = screen->nd.on && screen->nd.moved ? screen->nd.dp : 0;

  for (size_t i = 0; i < clip->n_notes; i++) {
    const DAW_NOTE *note = &clip->notes[i];
    const int sel = i < screen->rsel.n && screen->rsel.on[i];
    /* a drag's ghost: moved, its start trimmed or its end resized */
    int64_t start = note->start;
    int64_t len = note->length;

    if (sel && screen->nd.kind == DAW_ROLL_HIT_NOTE_END) {
      len = len + dt < 1 ? 1 : len + dt;
    }

    else if (sel && screen->nd.kind == DAW_ROLL_HIT_NOTE_START) {
      start += dt < len ? dt : len - 1;
      len -= dt < len ? dt : len - 1;
    }

    else if (sel) {
      start += dt;
    }

    int pitch = note->pitch + (sel ? pitch_delta : 0);
    if (sel && pitch_delta && daw_screen_roll_locked(screen)) {
      pitch = daw_scale_step(screen->p->key_root, screen->p->key_scale,
                             note->pitch, screen->nd.steps);
      pitch = pitch < 0 ? note->pitch : pitch;
    }

    const int row = daw_roll_pitch_row(&screen->roll, pitch);
    int a = daw_arr_tick_col(view, start);
    int b = daw_arr_tick_col(view, start + len - 1);

    if (b < 0 || a >= w) {
      continue;
    }

    const NOTE_STYLE ns = note_style(screen, note->velocity);
    const int inside = start >= 0 && start < clip->length;
    const CTUI_CELL *style = sel ? &ns.sel : (inside ? &ns.note : &ns.out);
    const int first = a;

    a = a < 0 ? 0 : a;
    b = b >= w ? w - 1 : b;

    if (row >= 0 && row < rows) {
      /* a note with curves (m7) marked in its second column */
      const int curved = daw_note_ex_has(clip, note);
      for (int x = a; x <= b; x++) {
        daw_screen_put(
            screen, comp, screen->area_row + 1 + row, x0 + x,
            x == first ? "▏" : (curved && x == first + 1 ? "~" : " "), style);
      }
    }
  }

  /* a rubber band's outline */
  if (screen->nd.on && screen->band.on) {
    const int x0b = daw_arr_tick_col(view, screen->band.t0 < screen->band.t1
                                               ? screen->band.t0
                                               : screen->band.t1);
    const int x1b = daw_arr_tick_col(view, screen->band.t0 < screen->band.t1
                                               ? screen->band.t1
                                               : screen->band.t0);
    int row = daw_roll_pitch_row(&screen->roll, screen->band.p0);
    int row_at = daw_roll_pitch_row(&screen->roll, screen->band.p1);

    if (row > row_at) {
      const int idx = row;
      row = row_at;
      row_at = idx;
    }

    for (int r = row; r <= row_at; r++) {
      for (int x = x0b; x <= x1b; x++) {
        if (r < 0 || r >= rows || x < 0 || x >= w ||
            (r != row && r != row_at && x != x0b && x != x1b)) {
          continue;
        }

        const char *group_name =
            (r == row || r == row_at) && (x == x0b || x == x1b)
                ? (r == row ? (x == x0b ? "┌" : "┐") : (x == x0b ? "└" : "┘"))
            : (r == row || r == row_at) ? "─"
                                        : "│";
        daw_screen_put(screen, comp, screen->area_row + 1 + r, x0 + x,
                       group_name, &screen->accent);
      }
    }
  }

  /* the cursor while the roll has the keys */
  const int row = daw_roll_pitch_row(&screen->roll, screen->rpitch);
  const int cc = daw_arr_tick_col(view, screen->rtick);

  if (screen->pane == PANE_DEVICES && row >= 0 && row < rows && cc >= 0 &&
      cc < w) {
    const int at = daw_roll_note_at(clip, screen->rpitch, screen->rtick);
    daw_screen_put(screen, comp, screen->area_row + 1 + row, x0 + cc,
                   at >= 0 ? "▒" : " ", &screen->sel);
  }

  /* the playhead down the grid while it plays */
  if (screen->st.playing) {
    const int64_t play =
        daw_tempo_map_tick(&screen->p->tempo, screen->st.frame);
    const int play_col = daw_arr_tick_col(view, play - clip->start);

    if (play_col >= 0 && play_col < w) {
      for (int r = 0; r < rows; r++) {
        daw_screen_put(screen, comp, screen->area_row + 1 + r, x0 + play_col,
                       "│", &screen->accent);
      }

      daw_screen_put(screen, comp, screen->area_row, x0 + play_col, "▼",
                     &screen->accent);
    }
  }

  daw_screen_roll_glide_layers(screen, comp);
  /* the panel: the velocities (or a lane) */
  const int vrow = screen->area_row + 1 + vrows;

  if (screen->rlane_on) {
    daw_screen_roll_lane_draw(screen, comp, vrow); /* a lane instead */
  }

  else {
    daw_screen_fill(screen, comp, vrow, screen->area_col, DAW_ROLL_KEYS_W, " ",
                    &screen->text);
    daw_screen_put(screen, comp, vrow, screen->area_col, "vel", &screen->dim);
    velocities(screen, comp, vrow, w, dt);
  }

  daw_screen_roll_glide_panel(screen, comp, vrow,
                              daw_screen_roll_panel(screen));
  daw_screen_roll_glide_end(screen);
  const int width = daw_screen_roll_w(screen);

  if (screen->roll.top < 127) {
    daw_screen_put(screen, comp, screen->area_row + 1, x0 + width - 1, "▲",
                   &screen->accent);
  }

  if (screen->roll.top - vrows + 1 > 0) {
    daw_screen_put(screen, comp, screen->area_row + vrows, x0 + width - 1, "▼",
                   &screen->accent);
  }
}
