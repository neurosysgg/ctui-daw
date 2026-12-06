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
int daw_screen_roll_rows(const SCREEN *s) {
  const int n = s->area_h - 1 - daw_screen_roll_panel(s);
  return n > 0 ? n : 0;
}

/* the grid's first column on the screen and its width */
int daw_screen_roll_col(const SCREEN *s) {
  return s->area_col + DAW_ROLL_KEYS_W + 1;
}

int daw_screen_roll_w(const SCREEN *s) {
  int w = s->area_col + s->area_w - daw_screen_roll_col(s);
  return w > 0 ? w : 0;
}

DAW_ARR_GRID daw_screen_roll_grid(const SCREEN *s) {
  /* the clip's view's own zoom, the song's bars */
  DAW_ARR_VIEW v = s->roll.time;
  v.left += s->roll_clip ? s->roll_clip->start : 0;
  return daw_arr_grid(s->p, &v);
}

/* tick (from the clip's start) on the song's grid */
int64_t daw_screen_roll_snap(const SCREEN *s, int64_t tick, int dir) {
  const int64_t at = s->roll_clip->start;
  return daw_arr_snap(s->p, daw_screen_roll_grid(s), at + tick, dir) - at;
}

int64_t daw_screen_roll_step(const SCREEN *s, int64_t tick, int dir) {
  const int64_t at = s->roll_clip->start;
  return daw_arr_step(s->p, daw_screen_roll_grid(s), at + tick, dir) - at;
}

/* the song's key while it has one (engine/scale.h), locked or not */
int daw_screen_roll_keyed(const SCREEN *s) { return s->p->key_scale > 0; }
int daw_screen_roll_locked(const SCREEN *s) {
  return daw_screen_roll_keyed(s) && s->p->key_lock;
}
static int in_key(const SCREEN *s, int pitch) {
  return daw_scale_in(s->p->key_root, s->p->key_scale, pitch);
}
/* a pitch for a new note: itself, or the nearest in key when locked */
int daw_screen_roll_new_pitch(const SCREEN *s, int pitch) {
  if (!daw_screen_roll_locked(s)) {
    return pitch;
  }
  const int p = daw_scale_snap(s->p->key_root, s->p->key_scale, pitch, 0);
  return p >= 0 ? p : pitch;
}

void daw_screen_roll_open(SCREEN *s, DAW_CLIP *c) {
  if (!c) {
    return;
  }
  if (c != s->roll_clip) {
    s->roll_clip = c;
    s->cv_marker = -1;
    s->cv_mdrag = 0;
    s->cv_whole = 0;
    const DAW_ARR_GRIDSET g = s->roll.time.grid; /* the roll's, kept */
    daw_roll_view_init(&s->roll, c, daw_screen_roll_rows(s),
                       daw_screen_roll_w(s));
    s->roll.time.grid = g;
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
    const int c = daw_screen_track_ansi(s, s->track);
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
  const unsigned char *col = daw_screen_track_rgb(s, s->track);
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
  unsigned char W[3], WT[3], B[3], BT[3];
  daw_ui_pal((const unsigned char[3]){0xd8, 0xd8, 0xd4}, W);
  daw_ui_pal((const unsigned char[3]){0x30, 0x30, 0x30}, WT);
  daw_ui_pal((const unsigned char[3]){0x2a, 0x2a, 0x30}, B);
  daw_ui_pal((const unsigned char[3]){0xb0, 0xb0, 0xb0}, BT);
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
    const int root = daw_screen_roll_keyed(s) ? s->p->key_root : 0;
    if ((pitch - root) % 12 == 0 || pitch == s->rpitch) {
      daw_roll_name(pitch, name, sizeof name);
    }
    char cell[16];
    snprintf(cell, sizeof cell, "%-*s", DAW_ROLL_KEYS_W, name);
    daw_screen_put_cut(s, c, y, s->area_col, cell, DAW_ROLL_KEYS_W, st);
    if (daw_screen_roll_keyed(s) && in_key(s, pitch) &&
        strlen(name) < DAW_ROLL_KEYS_W) {
      daw_screen_put(s, c, y, s->area_col + DAW_ROLL_KEYS_W - 1, "•", st);
    }
    daw_screen_put(s, c, y, s->area_col + DAW_ROLL_KEYS_W, "│", &s->frame);
  }
}

/* the notes' velocities along row y, a bar at each one's start (moved
 * by a drag while it goes on) */
static void velocities(SCREEN *s, CTUI_COMPOSITOR *c, int y, int w,
                       int64_t dt) {
  static const char *const BARS[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
  const DAW_CLIP *clip = s->roll_clip;
  const int x0 = daw_screen_roll_col(s);
  for (size_t i = 0; i < clip->n_notes; i++) {
    const DAW_NOTE *n = &clip->notes[i];
    const int sel = i < s->rsel.n && s->rsel.on[i];
    int64_t start = n->start;
    if (sel && s->nd.kind == DAW_ROLL_HIT_NOTE_START) {
      start += dt < n->length ? dt : n->length - 1;
    } else if (sel && s->nd.kind != DAW_ROLL_HIT_NOTE_END) {
      start += dt;
    }
    const int first = daw_arr_tick_col(&s->roll.time, start);
    if (first < 0 || first >= w) {
      continue;
    }
    const NOTE_STYLE ns = note_style(s, n->velocity);
    int k = (int)(n->velocity * 8.0f);
    k = k > 7 ? 7 : (k < 0 ? 0 : k);
    daw_screen_put(s, c, y, x0 + first, BARS[k], sel ? &ns.vel_sel : &ns.vel);
  }
}

void daw_screen_roll_view(SCREEN *s, CTUI_COMPOSITOR *c) {
  const DAW_CLIP *clip = s->roll_clip;
  if (clip && clip->sample) {
    daw_screen_clip_view(s, c); /* an audio clip: clip_view.c */
    return;
  }
  if (!clip || s->area_h < 3 || daw_screen_roll_w(s) <= 0) {
    return;
  }
  daw_screen_roll_glide_step(s, c);
  daw_screen_roll_glide_begin(s); /* moving: the view on its way, a row
                                   * and a column more (the spills) */
  /* the notes' rows (one more gliding: the panel's first row, moved into
   * the layer's spill before the panel's drawn) */
  const int vrows = daw_screen_roll_rows(s), rows = vrows + s->rglide.ext;
  const int w = daw_screen_roll_w(s), x0 = daw_screen_roll_col(s);
  const DAW_ARR_VIEW *v = &s->roll.time;
  /* the ruler: the song's bars over the clip */
  DAW_ARR_VIEW song = *v;
  song.left += clip->start;
  char buf[4096];
  uint8_t lines[1024] = {0};
  daw_arr_ruler(s->p, &song, w < 1024 ? w : 1024, buf, sizeof buf, NULL);
  char gname[32], head[64];
  daw_arr_grid_name(daw_screen_roll_grid(s), gname, sizeof gname);
  snprintf(head, sizeof head, "%s%s", s->roll_draw ? "✎" : "", gname);
  daw_screen_put_cut(s, c, s->area_row, s->area_col, head, DAW_ROLL_KEYS_W,
                     &s->dim);
  daw_screen_put_cut(s, c, s->area_row, x0, buf, w, &s->dim);
  keyboard(s, c, rows);
  /* the grid: black keys' rows shaded, bar lines, past the clip dim */
  const CTUI_CELL shade =
      s->look_on
          ? daw_screen_rgb(
                daw_ui_pal_c((const unsigned char[3]){0x50, 0x50, 0x58}),
                daw_ui_pal_c((const unsigned char[3]){0x1a, 0x1a, 0x20}), 0)
          : s->dim;
  const int end_col = daw_arr_tick_col(v, clip->length);
  daw_screen_grid_lines(s, &song, daw_screen_roll_grid(s), w < 1024 ? w : 1024,
                        lines);
  const CTUI_CELL fine = daw_screen_fine_line(s);
  for (int r = 0; r < rows; r++) {
    const int pitch = daw_roll_row_pitch(&s->roll, r);
    const int y = s->area_row + 1 + r;
    /* a key's: the rows out of it shaded, else the black keys' */
    const int dark =
        pitch >= 0 && pitch <= 127 &&
        (daw_screen_roll_keyed(s) ? !in_key(s, pitch) : daw_roll_black(pitch));
    for (int x = 0; x < w; x++) {
      const int l = x < 1024 ? lines[x] : 0;
      const char *g = l == 2 ? "┊" : l ? "╎" : (x > end_col ? "·" : " ");
      daw_screen_put(s, c, y, x0 + x, g,
                     dark ? &shade : (l == 1 ? &fine : &s->frame));
    }
    if (end_col >= 0 && end_col < w) {
      daw_screen_put(s, c, y, x0 + end_col, "┃", &s->accent);
    }
  }
  /* the notes, the selection lit (moved by a drag while it goes on) */
  const int64_t dt = s->nd.on && s->nd.moved ? s->nd.dt : 0;
  const int dp = s->nd.on && s->nd.moved ? s->nd.dp : 0;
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
    int pitch = n->pitch + (sel ? dp : 0);
    if (sel && dp && daw_screen_roll_locked(s)) {
      pitch = daw_scale_step(s->p->key_root, s->p->key_scale, n->pitch,
                             s->nd.steps);
      pitch = pitch < 0 ? n->pitch : pitch;
    }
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
      /* a note with curves (m7) marked in its second column */
      const int curved = daw_note_ex_has(clip, n);
      for (int x = a; x <= b; x++) {
        daw_screen_put(
            s, c, s->area_row + 1 + r, x0 + x,
            x == first ? "▏" : (curved && x == first + 1 ? "~" : " "), st);
      }
    }
  }
  /* a rubber band's outline */
  if (s->nd.on && s->band.on) {
    const int x0b =
        daw_arr_tick_col(v, s->band.t0 < s->band.t1 ? s->band.t0 : s->band.t1);
    const int x1b =
        daw_arr_tick_col(v, s->band.t0 < s->band.t1 ? s->band.t1 : s->band.t0);
    int r0 = daw_roll_pitch_row(&s->roll, s->band.p0);
    int r1 = daw_roll_pitch_row(&s->roll, s->band.p1);
    if (r0 > r1) {
      const int k = r0;
      r0 = r1;
      r1 = k;
    }
    for (int r = r0; r <= r1; r++) {
      for (int x = x0b; x <= x1b; x++) {
        if (r < 0 || r >= rows || x < 0 || x >= w ||
            (r != r0 && r != r1 && x != x0b && x != x1b)) {
          continue;
        }
        const char *g =
            (r == r0 || r == r1) && (x == x0b || x == x1b)
                ? (r == r0 ? (x == x0b ? "┌" : "┐") : (x == x0b ? "└" : "┘"))
            : (r == r0 || r == r1) ? "─"
                                   : "│";
        daw_screen_put(s, c, s->area_row + 1 + r, x0 + x, g, &s->accent);
      }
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
  daw_screen_roll_glide_layers(s, c);
  /* the panel: the velocities (or a lane) */
  const int vrow = s->area_row + 1 + vrows;
  if (s->rlane_on) {
    daw_screen_roll_lane_draw(s, c, vrow); /* a lane instead */
  } else {
    daw_screen_fill(s, c, vrow, s->area_col, DAW_ROLL_KEYS_W, " ", &s->text);
    daw_screen_put(s, c, vrow, s->area_col, "vel", &s->dim);
    velocities(s, c, vrow, w, dt);
  }
  daw_screen_roll_glide_panel(s, c, vrow, daw_screen_roll_panel(s));
  daw_screen_roll_glide_end(s);
  const int rw = daw_screen_roll_w(s);
  if (s->roll.top < 127) {
    daw_screen_put(s, c, s->area_row + 1, x0 + rw - 1, "▲", &s->accent);
  }
  if (s->roll.top - vrows + 1 > 0) {
    daw_screen_put(s, c, s->area_row + vrows, x0 + rw - 1, "▼", &s->accent);
  }
}
