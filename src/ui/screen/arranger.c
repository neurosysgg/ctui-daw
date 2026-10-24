#define _POSIX_C_SOURCE 200809L

/* The Arrangement view (d3b; ui/arrange.h has its logic): the track
 * headers down the left, the ruler and the lanes across, clips drawn as
 * their notes (braille, a dot a 32nd of a row), the playhead, the
 * cursor (the insert marker), the loop; its keys and the mouse --
 * clips moved, trimmed, split, duplicated, made and deleted, tracks
 * added, grouped, folded, renamed and deleted, every edit a command. */

#include "screen_internal.h"

#include "fx/dyn.h"

/* a clip's colour by its track (Ableton gives tracks theirs) */
static const unsigned char PALETTE[][3] = {
    {0xe0, 0x8a, 0x4f}, {0xd9, 0xb8, 0x4a}, {0x8d, 0xc2, 0x5a},
    {0x4f, 0xb8, 0xa8}, {0x5a, 0x9b, 0xd8}, {0x9b, 0x7f, 0xd8},
    {0xd8, 0x6f, 0xa8}, {0xb5, 0x8f, 0x6c},
};
#define N_PALETTE (sizeof PALETTE / sizeof *PALETTE)
static const int ANSI[] = {CTUI_COLOR_YELLOW,  CTUI_COLOR_GREEN,
                           CTUI_COLOR_CYAN,    CTUI_COLOR_BLUE,
                           CTUI_COLOR_MAGENTA, CTUI_COLOR_RED};

/* --- styles ------------------------------------------------------------- */

CTUI_CELL daw_screen_rgb(const unsigned char fg[3], const unsigned char bg[3],
                         unsigned attr) {
  CTUI_CELL c = {0};
  c.color_mode = CTUI_COLOR_MODE_RGB;
  c.fg_r = fg[0];
  c.fg_g = fg[1];
  c.fg_b = fg[2];
  c.bg_r = bg[0];
  c.bg_g = bg[1];
  c.bg_b = bg[2];
  c.attr = (unsigned char)attr;
  return c;
}

void daw_screen_mix(unsigned char out[3], const unsigned char a[3],
                    const unsigned char b[3], int pct_b) {
  for (int i = 0; i < 3; i++) {
    out[i] = (unsigned char)((a[i] * (100 - pct_b) + b[i] * pct_b) / 100);
  }
}

const unsigned char *daw_screen_track_rgb(int i) {
  return PALETTE[(size_t)(i < 0 ? 0 : i) % N_PALETTE];
}

int daw_screen_track_ansi(int i) {
  return ANSI[(size_t)(i < 0 ? 0 : i) % (sizeof ANSI / sizeof *ANSI)];
}

/* track i's clips: their title row, their body (dots in the colour on a
 * dark of it), each lit when it's the clip selected */
typedef struct {
  CTUI_CELL title, body, title_sel, body_sel, mark;
} CLIP_STYLE;

/* a frozen track's clips (d9e, Ableton's): icy */
static const unsigned char ICE[3] = {0xa8, 0xd8, 0xf0};

static CLIP_STYLE clip_style(const SCREEN *s, int i) {
  CLIP_STYLE cs;
  const int ice = i >= 0 && (size_t)i < s->p->n_tracks && s->p->tracks[i]->frozen;
  if (!s->look_on) {
    const int c =
        ice ? CTUI_COLOR_CYAN : ANSI[(size_t)i % (sizeof ANSI / sizeof *ANSI)];
    cs.title = (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = c};
    cs.body = (CTUI_CELL){.fg = c, .bg = CTUI_COLOR_BLACK};
    cs.title_sel = (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = CTUI_COLOR_WHITE};
    cs.body_sel = (CTUI_CELL){.fg = CTUI_COLOR_WHITE, .bg = c};
    cs.mark = (CTUI_CELL){.fg = c};
    return cs;
  }
  static const unsigned char BLACK[3] = {0x10, 0x10, 0x14};
  static const unsigned char WHITE[3] = {0xf4, 0xf4, 0xf4};
  const unsigned char *col = ice ? ICE : PALETTE[(size_t)i % N_PALETTE];
  unsigned char dark[3], lit[3], lit_dark[3];
  daw_screen_mix(dark, col, BLACK, 72);
  daw_screen_mix(lit, col, WHITE, 55);
  daw_screen_mix(lit_dark, col, BLACK, 45);
  cs.title = daw_screen_rgb(BLACK, col, 0);
  cs.body = daw_screen_rgb(col, dark, 0);
  cs.title_sel = daw_screen_rgb(BLACK, lit, CTUI_ATTR_BOLD);
  cs.body_sel = daw_screen_rgb(lit, lit_dark, 0);
  cs.mark = daw_screen_rgb(col, BLACK, 0);
  cs.mark.color_mode = CTUI_COLOR_MODE_RGB_FG;
  return cs;
}

/* --- the model's side --------------------------------------------------- */

static DAW_TRACK *sel_take(SCREEN *s);

DAW_CLIP *daw_screen_clip(SCREEN *s) {
  DAW_TRACK *t = s->lane_take < 0 ? daw_screen_track(s) : NULL;
  int k = t ? daw_arr_clip_at(t, s->cursor) : -1;
  return k >= 0 ? t->clips[k] : NULL;
}

static DAW_ARR_GRID grid(const SCREEN *s) {
  return daw_arr_grid(s->p, &s->view);
}

/* the lines a view's lanes show (arrange.h's: 2 a bar, 1 the grid's) --
 * the grid's only while they're two columns apart, the bars only while
 * they are (else the ruler's numbered ones) */
void daw_screen_grid_lines(SCREEN *s, const DAW_ARR_VIEW *v, DAW_ARR_GRID g,
                           int cols, uint8_t *lines) {
  if (daw_arr_bar_ticks(s->p, v->left) < 2 * v->zoom) {
    char dummy[4096];
    daw_arr_ruler(s->p, v, cols, dummy, sizeof dummy, lines);
    for (int x = 0; x < cols; x++) {
      lines[x] = lines[x] ? 2 : 0;
    }
    return;
  }
  daw_arr_grid_lines(s->p, v, g, cols, lines);
  if (daw_arr_grid_len(s->p, g, v->left) < 2 * v->zoom) {
    for (int x = 0; x < cols; x++) {
      lines[x] = lines[x] == 2 ? 2 : 0;
    }
  }
}

/* the grid's lines between the bars': fainter than the frame */
CTUI_CELL daw_screen_fine_line(const SCREEN *s) {
  if (!s->look_on) {
    return s->frame;
  }
  CTUI_CELL c = s->frame;
  c.color_mode = CTUI_COLOR_MODE_RGB_FG;
  c.fg_r = c.fg_g = 0x3c;
  c.fg_b = 0x46;
  c.attr = 0;
  return c;
}

/* the tracks selected, first..last */
void daw_screen_arr_range(const SCREEN *s, int *first, int *last) {
  int a =
      s->anchor >= 0 && s->anchor < (int)s->p->n_tracks ? s->anchor : s->track;
  *first = a < s->track ? a : s->track;
  *last = a < s->track ? s->track : a;
}

/* the take lane selected, NULL on the track's own (or one gone) */
static DAW_TRACK *sel_take(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  return t && s->lane_take >= 0 && (size_t)s->lane_take < t->n_takes &&
                 t->takes_shown
             ? t->takes[s->lane_take]
             : NULL;
}

/* the take clip at the cursor on the take lane selected, NULL none */
static DAW_CLIP *take_clip(SCREEN *s) {
  DAW_TRACK *l = sel_take(s);
  const int k = l ? daw_arr_clip_at(l, s->cursor) : -1;
  return k >= 0 ? l->clips[k] : NULL;
}

void daw_screen_arranger_layout(SCREEN *s) {
  DAW_ARR_VIEW *v = &s->view;
  s->n_lanes = daw_arr_lanes(s->p, v->lane_h, s->lanes, DAW_SCREEN_LANES);
  if (s->p->n_tracks && daw_arr_hidden(s->p, s->track)) {
    daw_screen_select_track(s, daw_arr_shown(s->p, s->track));
  }
  if (!sel_take(s)) {
    s->lane_take = -1; /* gone, or folded away */
  }
  const int total = s->n_lanes * v->lane_h;
  /* the selected lane in view after a key moved it */
  const int k = daw_arr_lane_find(s->lanes, s->n_lanes, s->track, s->lane_take);
  if (s->reveal && k >= 0 && s->lane_rows > 0) {
    const int r = s->lanes[k].row;
    if (r < v->top) {
      v->top = r;
    } else if (r + v->lane_h > v->top + s->lane_rows) {
      v->top = r + v->lane_h - s->lane_rows;
    }
    daw_arr_reveal(v, s->cursor, s->tl_w, 4);
  }
  s->reveal = 0;
  /* the notes shown follow the cursor onto another clip */
  DAW_CLIP *at = daw_screen_clip(s);
  if (s->detail == DETAIL_CLIP && s->pane == PANE_ARRANGE && at &&
      at != s->roll_clip) {
    daw_screen_roll_open(s, at);
    s->pane = PANE_ARRANGE;
  }
  const int most = total - s->lane_rows;
  v->top = v->top > most ? most : v->top;
  v->top = v->top < 0 ? 0 : v->top;
  if (s->follow && s->st.playing) {
    daw_arr_follow(v, daw_tempo_map_tick(&s->p->tempo, s->st.frame), s->tl_w);
  }
}

/* --- drawing ------------------------------------------------------------ */

/* a braille field (w cells by body_rows) onto the grid at column c0, row
 * body0 (rows outside the grid left out) */
static void put_dots(GCELL *grid, int stride, int grid_rows, int body0,
                     int body_rows, int c0, int w, const unsigned char *bits,
                     const CTUI_CELL *st) {
  for (int r = 0; r < body_rows; r++) {
    const int gr = body0 + r;
    if (gr < 0 || gr >= grid_rows) {
      continue;
    }
    for (int x = 0; x < w; x++) {
      GCELL *g = &grid[gr * stride + c0 + x];
      const unsigned b = bits[r * w + x];
      char u[4] = " ";
      if (b) {
        daw_screen_braille(u, b);
      }
      daw_screen_glyph(g, u, st);
    }
  }
}

/* a clip's body: rows of the grid (stride cells wide, grid_rows high)
 * from body0, body_rows of them (those outside the grid left out), its
 * notes as dots -- two across a cell, four down, pitches spread over
 * them -- between columns c0 and c1 */
static void clip_notes(const DAW_ARR_VIEW *v, GCELL *grid, int stride,
                       int grid_rows, int body0, int body_rows,
                       const DAW_CLIP *c, int c0, int c1, const CTUI_CELL *st) {
  const int w = c1 - c0 + 1, dots_h = body_rows * 4;
  unsigned char bits[4096];
  if (w <= 0 || w * body_rows > (int)sizeof bits) {
    return;
  }
  memset(bits, 0, (size_t)(w * body_rows));
  int lo = 0, hi = 0;
  if (daw_arr_pitches(c, &lo, &hi)) {
    const int span = hi - lo + 1;
    const int64_t base = daw_arr_col_tick(v, c0);
    for (size_t i = 0; i < c->n_notes; i++) {
      const DAW_NOTE *n = &c->notes[i];
      if (n->start < 0 || n->start >= c->length) {
        continue;
      }
      const int y = span <= dots_h ? (dots_h - span) / 2 + (hi - n->pitch)
                                   : (hi - n->pitch) * (dots_h - 1) / (hi - lo);
      const int64_t on = c->start + n->start;
      const int64_t off =
          on +
          (n->length < c->length - n->start ? n->length : c->length - n->start);
      /* half columns from c0's left edge */
      int64_t x0 = (on - base) * 2 / v->zoom;
      int64_t x1 = (off - base) * 2 / v->zoom - 1;
      x1 = x1 < x0 ? x0 : x1;
      x0 = x0 < 0 ? 0 : x0;
      x1 = x1 > 2 * w - 1 ? 2 * w - 1 : x1;
      for (int64_t x = x0; x <= x1; x++) {
        daw_screen_dot(bits, w, (int)x, y);
      }
    }
  }
  put_dots(grid, stride, grid_rows, body0, body_rows, c0, w, bits, st);
}

int daw_screen_peak_range(const DAW_SAMPLE *smp, int64_t f0, int64_t f1,
                          float *lo, float *hi) {
  const DAW_PEAKS *pk = smp->peaks;
  if (!pk || f0 < 0 || (uint64_t)f0 >= smp->total || f1 <= f0) {
    return 0;
  }
  int k = 0;
  while (k + 1 < DAW_PEAK_LEVELS &&
         ((int64_t)DAW_PEAK_BASE << (DAW_PEAK_STEP * (k + 1))) <= f1 - f0) {
    k++;
  }
  const int64_t bin = (int64_t)DAW_PEAK_BASE << (DAW_PEAK_STEP * k);
  const int64_t last = (int64_t)pk->n[k] - 1;
  int64_t b1 = (f1 - 1) / bin;
  b1 = b1 > last ? last : b1;
  *lo = 1.0f;
  *hi = -1.0f;
  for (int64_t b = f0 / bin; b <= b1; b++) {
    *lo = pk->v[k][2 * b] < *lo ? pk->v[k][2 * b] : *lo;
    *hi = pk->v[k][2 * b + 1] > *hi ? pk->v[k][2 * b + 1] : *hi;
  }
  return *hi >= *lo;
}

/* an audio clip's body as clip_notes' is: its waveform -- each half
 * column the lowest and highest sample under it (from the peaks' level
 * that fits so many frames), times the clip's gain, as a bar of dots
 * through the middle */
static void clip_wave(const SCREEN *s, GCELL *grid, int grid_rows, int body0,
                      int body_rows, const DAW_CLIP *c, int c0, int c1,
                      const CTUI_CELL *st) {
  const DAW_ARR_VIEW *v = &s->view;
  const int w = c1 - c0 + 1, dots_h = body_rows * 4;
  unsigned char bits[4096];
  if (w <= 0 || w * body_rows > (int)sizeof bits) {
    return;
  }
  memset(bits, 0, (size_t)(w * body_rows));
  const DAW_SAMPLE *smp = c->sample;
  const DAW_PEAKS *pk = smp->peaks;
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  const int64_t end = daw_clip_end(c);
  const float g = udsp_gain_from_db(c->gain);
  const int64_t base = daw_arr_col_tick(v, c0);
  for (int x = 0; pk && x < 2 * w; x++) {
    int64_t t0 = base + x * v->zoom / 2, t1 = base + (x + 1) * v->zoom / 2;
    t0 = t0 < c->start ? c->start : t0;
    t1 = t1 > end ? end : t1;
    if (t1 <= t0) {
      continue;
    }
    /* the sample's frames there (a warped clip's at its speed) */
    const int64_t f0 = daw_clip_offset_at(c, m, t0);
    int64_t f1 = daw_clip_offset_at(c, m, t1);
    f1 = f1 <= f0 ? f0 + 1 : f1;
    float lo, hi;
    if (!daw_screen_peak_range(smp, f0, f1, &lo, &hi)) {
      continue;
    }
    lo *= g;
    hi *= g;
    lo = lo < -1.0f ? -1.0f : lo;
    hi = hi > 1.0f ? 1.0f : hi;
    const float mid = (float)(dots_h - 1) * 0.5f;
    int y0 = (int)lroundf(mid - hi * mid), y1 = (int)lroundf(mid - lo * mid);
    for (int y = y0; y <= y1; y++) {
      daw_screen_dot(bits, w, x, y);
    }
  }
  put_dots(grid, s->tl_w, grid_rows, body0, body_rows, c0, w, bits, st);
}

/* a take lane's clip dimmed where the track doesn't play it (d4d: the
 * comp shows on its takes) */
static void take_dim(SCREEN *s, GCELL *grid, int r0, const DAW_TRACK *owner,
                     const DAW_CLIP *c, int c0, int c1) {
  const DAW_ARR_VIEW *v = &s->view;
  for (int x = c0; x <= c1; x++) {
    const int64_t a = daw_arr_col_tick(v, x), b = daw_arr_col_tick(v, x + 1);
    int64_t at = a < c->start ? c->start : a;
    if (at >= b || daw_arr_take_used(s->p, owner, c, at)) {
      continue;
    }
    for (int r = 0; r < v->lane_h; r++) {
      const int y = r0 + r;
      if (y >= 0 && y < s->lane_rows) {
        CTUI_CELL st = s->dim;
        st.bg = grid[y * s->tl_w + x].st.bg; /* the clip's ground kept */
        grid[y * s->tl_w + x].st = r == 0 && v->lane_h >= 2 ? s->dim : st;
      }
    }
  }
}

/* lane L into the grid: its rows from r0 (clipped to the grid) */
static void lane(SCREEN *s, GCELL *grid, int r0, const DAW_ARR_LANE *L) {
  const DAW_ARR_VIEW *v = &s->view;
  const int track = L->track;
  const DAW_TRACK *t = daw_arr_lane_track(s->p, L);
  if (!t) {
    return;
  }
  const int rows = s->lane_rows, h = v->lane_h;
  const CLIP_STYLE cs = clip_style(s, track);
  DAW_CLIP *sel = track != s->track         ? NULL
                  : L->take != s->lane_take ? NULL
                  : L->take < 0             ? daw_screen_clip(s)
                                            : take_clip(s);
  if (t->kind == DAW_TRACK_GROUP) {
    /* what's inside it: its tracks' clips as bars along its top row */
    const int end = daw_arr_subtree_end(s->p, track);
    if (r0 < 0 || r0 >= rows) {
      return;
    }
    for (int k = track + 1; k <= end; k++) {
      const DAW_TRACK *in = s->p->tracks[k];
      const CLIP_STYLE ks = clip_style(s, k);
      for (size_t i = 0; i < in->n_clips; i++) {
        int c0 = daw_arr_tick_col(v, in->clips[i]->start);
        int c1 = daw_arr_tick_col(v, daw_clip_end(in->clips[i]) - 1);
        c0 = c0 < 0 ? 0 : c0;
        c1 = c1 >= s->tl_w ? s->tl_w - 1 : c1;
        for (int x = c0; x <= c1; x++) {
          daw_screen_glyph(&grid[r0 * s->tl_w + x], "▬", &ks.mark);
        }
      }
    }
    return;
  }
  for (size_t i = 0; i < t->n_clips; i++) {
    const DAW_CLIP *c = t->clips[i];
    int c0 = daw_arr_tick_col(v, c->start);
    int c1 = daw_arr_tick_col(v, daw_clip_end(c) - 1);
    if (c1 < 0 || c0 >= s->tl_w) {
      continue;
    }
    const int first = c0; /* where its title starts, maybe left of view */
    c0 = c0 < 0 ? 0 : c0;
    c1 = c1 >= s->tl_w ? s->tl_w - 1 : c1;
    const int lit = c == sel;
    int body0 = r0, body_rows = h;
    if (h >= 2) {
      body0++;
      body_rows--;
      if (r0 >= 0 && r0 < rows) {
        for (int x = c0; x <= c1; x++) {
          daw_screen_glyph(&grid[r0 * s->tl_w + x], " ",
                           lit ? &cs.title_sel : &cs.title);
        }
        /* the track's name from its start, if that's in view; a sample
         * still read behind says so (u1b) */
        char title[320];
        const char *name = t->name;
        if (c->sample && c->sample->loading) {
          snprintf(title, sizeof title, "%s (loading)", t->name);
          name = title;
        }
        int x = first + 1;
        for (const char *q = name; *q && x <= c1;) {
          int n = 1;
          while ((q[n] & 0xc0) == 0x80) {
            n++;
          }
          if (x >= c0) {
            GCELL *g = &grid[r0 * s->tl_w + x];
            snprintf(g->g, sizeof g->g, "%.*s", n, q);
          }
          q += n;
          x++;
        }
      }
    }
    if (c->sample) {
      clip_wave(s, grid, rows, body0, body_rows, c, c0, c1,
                lit ? &cs.body_sel : &cs.body);
    } else {
      clip_notes(v, grid, s->tl_w, rows, body0, body_rows, c, c0, c1,
                 lit ? &cs.body_sel : &cs.body);
    }
    if (L->take >= 0 && !lit) {
      take_dim(s, grid, r0, s->p->tracks[track], c, c0, c1);
    }
  }
}

static void header(SCREEN *s, CTUI_COMPOSITOR *c, int row, int lane_k) {
  const int x = daw_screen_left(s);
  const int i = s->lanes[lane_k].track;
  const DAW_TRACK *t = s->p->tracks[i];
  int first, last;
  daw_screen_arr_range(s, &first, &last);
  const int take = s->lanes[lane_k].take;
  const int sel = take >= 0 ? i == s->track && take == s->lane_take
                            : (i == s->track && s->lane_take < 0) ||
                                  (s->anchor >= 0 && i >= first && i <= last);
  const CTUI_CELL *st = sel ? &s->sel : &s->text;
  if (take >= 0) {
    /* a take lane: its name under the track's, a rule before it */
    for (int r = 0; r < s->view.lane_h; r++) {
      const int y = row + r;
      if (y >= s->lane_row && y < s->lane_row + s->lane_rows) {
        daw_screen_fill(s, c, y, x, TRACKS_W, " ", st);
      }
    }
    if (row >= s->lane_row && row < s->lane_row + s->lane_rows &&
        (size_t)take < t->n_takes) {
      const int ind = s->lanes[lane_k].depth * 2 + 2;
      daw_screen_put(s, c, row, x + 1 + ind - 2, "└", sel ? st : &s->dim);
      daw_screen_put_cut(s, c, row, x + 1 + ind, t->takes[take]->name,
                         TRACKS_W - 2 - ind, sel ? st : &s->dim);
    }
    return;
  }
  for (int r = 0; r < s->view.lane_h; r++) {
    const int y = row + r;
    if (y >= s->lane_row && y < s->lane_row + s->lane_rows && sel) {
      daw_screen_fill(s, c, y, x, TRACKS_W, " ", st);
    }
  }
  if (row < s->lane_row || row >= s->lane_row + s->lane_rows) {
    return;
  }
  const int ind = s->lanes[lane_k].depth * 2;
  char label[128], name[144];
  daw_mix_label(s->p, i, label, sizeof label);
  snprintf(name, sizeof name, "%s%s%s",
           t->kind == DAW_TRACK_GROUP ? (t->folded ? "▸ " : "▾ ") : "",
           t->frozen ? "❄ " : "", label);
  daw_screen_put_cut(s, c, row, x + 1 + ind, name, TRACKS_W - 13 - ind, st);
  /* armed, the meter shows what comes in (Ableton's) */
  daw_screen_meter(s, c, row, x + TRACKS_W - 11,
                   t->arm && t->input.source
                       ? daw_engine_input_meter(s->e, (size_t)i)
                       : daw_engine_meter(s->e, 1 + (size_t)i));
  if (s->auto_mode && s->view.lane_h > 1 &&
      row + 1 < s->lane_row + s->lane_rows) {
    /* automation (d5c): the lane shown and its value in the input's place */
    daw_screen_auto_header(s, c, row + 1, x + 1 + ind, TRACKS_W - 2 - ind, i,
                           st);
  } else if ((t->kind == DAW_TRACK_MIDI || t->kind == DAW_TRACK_AUDIO) &&
             s->view.lane_h > 1 && row + 1 < s->lane_row + s->lane_rows) {
    daw_screen_input_row(s, c, row + 1, x + 1 + ind, TRACKS_W - 2 - ind, t, st);
  }
  daw_screen_put(s, c, row, x + TRACKS_W - 4, "M",
                 t->chain.mixer.mute ? &s->accent : (sel ? st : &s->dim));
  daw_screen_put(s, c, row, x + TRACKS_W - 2, "S",
                 t->chain.mixer.solo ? &s->accent : (sel ? st : &s->dim));
}

/* the ruler: the bars, the loop lit, the playhead; its header the part's
 * name (lit while it has the keys) and the grid */
static void ruler(SCREEN *s, CTUI_COMPOSITOR *c, int64_t play) {
  const DAW_ARR_VIEW *v = &s->view;
  const int x = daw_screen_left(s), row = s->ruler_row;
  daw_screen_put(s, c, row, x + 1, "Arrangement",
                 s->pane == PANE_ARRANGE ? &s->accent : &s->dim);
  char gname[32];
  daw_arr_grid_name(grid(s), gname, sizeof gname);
  char right[48];
  snprintf(right, sizeof right, "%s%s", s->follow ? "" : "◦ ", gname);
  daw_screen_put(s, c, row, x + TRACKS_W - 1 - ctui_utf8_width(right), right,
                 &s->dim);
  char buf[4096];
  daw_arr_ruler(s->p, v, s->tl_w, buf, sizeof buf, NULL);
  const char *q = buf;
  for (int col = 0; col < s->tl_w && *q; col++) {
    int n = 1;
    while ((q[n] & 0xc0) == 0x80) {
      n++;
    }
    char g[8];
    snprintf(g, sizeof g, "%.*s", n, q);
    q += n;
    const int64_t t = daw_arr_col_tick(v, col);
    const int in_loop =
        s->p->looping && t + v->zoom > s->p->loop[0] && t < s->p->loop[1];
    const CTUI_CELL *st =
        in_loop ? &s->sel : (g[0] == ' ' || n > 1 ? &s->dim : &s->text);
    CTUI_CELL band = *st;
    if (!in_loop && daw_screen_range_ruler(s, col, &band)) {
      st = &band; /* the time selection's, over every track */
    }
    daw_screen_put(s, c, row, s->tl_col + col, g, st);
  }
  /* markers over the bars: a diamond and the name, up to the next one */
  for (size_t i = 0; i < s->p->n_markers; i++) {
    const int m0 = daw_arr_tick_col(v, s->p->markers[i].tick);
    const int m1 = i + 1 < s->p->n_markers
                       ? daw_arr_tick_col(v, s->p->markers[i + 1].tick)
                       : s->tl_w;
    if (m0 < 0 || m0 >= s->tl_w) {
      continue;
    }
    char label[300];
    snprintf(label, sizeof label, "◆%s", s->p->markers[i].name);
    const int room = (m1 < s->tl_w ? m1 : s->tl_w) - m0;
    if (room > 0) {
      daw_screen_put_cut(s, c, row, s->tl_col + m0, label, room, &s->accent);
    }
  }
  /* tempo and meter changes: where each starts, what it is */
  const DAW_TEMPO_MAP *tm = &s->p->tempo;
  for (const DAW_TEMPO_SEG *was = tm->segs, *g;
       was && (g = daw_tempo_map_next(tm, was)); was = g) {
    const int t0 = daw_arr_tick_col(v, g->tick);
    if (t0 < 0 || t0 >= s->tl_w) {
      continue;
    }
    char label[48];
    int n = 0;
    if (g->rate.num != was->rate.num || g->rate.den != was->rate.den) {
      n += snprintf(label + n, sizeof label - (size_t)n, "♩%.0f",
                    daw_tempo_bpm_milli(g->rate, s->p->rate) / 1000.0);
    }
    if (g->beats_per_bar != was->beats_per_bar ||
        g->beat_unit != was->beat_unit) {
      snprintf(label + n, sizeof label - (size_t)n, "%s%u/%u", n ? " " : "",
               g->beats_per_bar, g->beat_unit);
    }
    daw_screen_put_cut(s, c, row, s->tl_col + t0, label[0] ? label : "♩",
                       s->tl_w - t0, &s->accent);
  }
  const int ph = daw_arr_tick_col(v, play);
  if (ph >= 0 && ph < s->tl_w) {
    daw_screen_put(s, c, row, s->tl_col + ph, "▼", &s->accent);
  }
}

void daw_screen_arranger_view(SCREEN *s, CTUI_COMPOSITOR *c) {
  const DAW_ARR_VIEW *v = &s->view;
  const int64_t play = daw_tempo_map_tick(&s->p->tempo, s->st.frame);
  ruler(s, c, play);
  daw_screen_tempo_lane_view(s, c, play);
  const int rows = s->lane_rows, w = s->tl_w;
  if (rows <= 0 || w <= 0) {
    return;
  }
  const DAW_ARR_GRID step = grid(s);
  GCELL *grid = calloc((size_t)rows * (size_t)w, sizeof *grid);
  if (!grid) {
    return;
  }
  uint8_t lines[1024] = {0};
  daw_screen_grid_lines(s, v, step, w < 1024 ? w : 1024, lines);
  const CTUI_CELL fine = daw_screen_fine_line(s);
  for (int r = 0; r < rows; r++) {
    for (int x = 0; x < w; x++) {
      const int l = x < 1024 ? lines[x] : 0;
      daw_screen_glyph(&grid[r * w + x], l == 2 ? "┊" : (l ? "╎" : " "),
                       l == 1 ? &fine : &s->frame);
    }
  }
  for (int k = 0; k < s->n_lanes; k++) {
    const int r0 = s->lanes[k].row - v->top;
    if (r0 + v->lane_h <= 0 || r0 >= rows) {
      continue;
    }
    lane(s, grid, r0, &s->lanes[k]);
    daw_screen_auto_lane(s, grid, r0, &s->lanes[k]);
    header(s, c, s->lane_row + r0, k);
  }
  /* a clip dragged: where it would land; a range comped */
  if (s->cd.on && s->cd.moved) {
    const int k =
        s->cd.take >= 0
            ? daw_arr_lane_find(s->lanes, s->n_lanes, s->cd.track, s->cd.take)
            : daw_arr_lane_of(s->lanes, s->n_lanes, s->cd.to_track);
    int c0 = daw_arr_tick_col(v, s->cd.to_start);
    int c1 = daw_arr_tick_col(v, s->cd.to_end - 1);
    c0 = c0 < 0 ? 0 : c0;
    c1 = c1 >= w ? w - 1 : c1;
    for (int r = 0; k >= 0 && r < v->lane_h; r++) {
      const int y = s->lanes[k].row - v->top + r;
      for (int x = c0; y >= 0 && y < rows && x <= c1; x++) {
        grid[y * w + x].st = s->sel;
      }
    }
  }
  daw_screen_range_lanes(s, grid, rows);
  /* a take being recorded: its tracks' lanes red from where the pass
   * began to the playhead, a title row over them */
  if (s->st.recording) {
    const int64_t from = daw_tempo_map_tick(&s->p->tempo, s->st.rec_from);
    int c0 = daw_arr_tick_col(v, from), c1 = daw_arr_tick_col(v, play);
    c0 = c0 < 0 ? 0 : c0;
    c1 = c1 >= w ? w - 1 : c1;
    const CTUI_CELL title = {.fg = CTUI_COLOR_WHITE, .bg = CTUI_COLOR_RED};
    const CTUI_CELL body = {.fg = CTUI_COLOR_RED};
    for (int k = 0; k < s->n_lanes; k++) {
      if (s->lanes[k].take >= 0 ||
          !daw_screen_recording(s, s->p->tracks[s->lanes[k].track]->id)) {
        continue;
      }
      for (int r = 0; r < v->lane_h; r++) {
        const int y = s->lanes[k].row - v->top + r;
        const int top = r == 0 && v->lane_h >= 2;
        for (int x = c0; y >= 0 && y < rows && x <= c1; x++) {
          daw_screen_glyph(&grid[y * w + x], top ? (x == c0 ? "●" : " ") : "▒",
                           top ? &title : &body);
        }
      }
    }
  }
  /* the cursor on the selected lane: a bar of the selection's colour
   * while the Arrangement has the keys, a thin mark else */
  const int ks =
      daw_arr_lane_find(s->lanes, s->n_lanes, s->track, s->lane_take);
  const int cc = daw_arr_tick_col(v, s->cursor);
  if (ks >= 0 && cc >= 0 && cc < w) {
    for (int r = 0; r < v->lane_h; r++) {
      const int y = s->lanes[ks].row - v->top + r;
      if (y < 0 || y >= rows) {
        continue;
      }
      GCELL *g = &grid[y * w + cc];
      if (s->pane == PANE_ARRANGE) {
        g->st = s->sel;
      } else if (!strcmp(g->g, " ") || !strcmp(g->g, "┊") ||
                 !strcmp(g->g, "╎")) {
        daw_screen_glyph(g, "▏", &s->accent);
      }
    }
  }
  /* the playhead down the lanes while it plays, over what's there */
  const int ph = daw_arr_tick_col(v, play);
  if (s->st.playing && ph >= 0 && ph < w) {
    for (int r = 0; r < rows; r++) {
      GCELL *g = &grid[r * w + ph];
      CTUI_CELL st = g->st;
      if (s->look_on) {
        const unsigned char *a = s->look.color[CTUI_LOOK_ACCENT];
        st.fg_r = a[0];
        st.fg_g = a[1];
        st.fg_b = a[2];
        if (st.color_mode == CTUI_COLOR_MODE_BASIC) {
          st.color_mode = CTUI_COLOR_MODE_RGB_FG;
        }
      } else {
        st.fg = CTUI_COLOR_MAGENTA;
      }
      st.attr = CTUI_ATTR_BOLD;
      daw_screen_glyph(g, "│", &st);
    }
  }
  for (int r = 0; r < rows; r++) {
    for (int x = 0; x < w; x++) {
      const GCELL *g = &grid[r * w + x];
      daw_screen_put(s, c, s->lane_row + r, s->tl_col + x, g->g, &g->st);
    }
  }
  free(grid);
  /* more lanes above or below */
  const int x = daw_screen_left(s) + TRACKS_W - 1;
  if (v->top > 0) {
    daw_screen_put(s, c, s->lane_row, x, "▲", &s->accent);
  }
  if (s->n_lanes * v->lane_h - v->top > rows) {
    daw_screen_put(s, c, s->lane_row + rows - 1, x, "▼", &s->accent);
  }
  daw_screen_arranger_plus(s, c);
  const int mrow = s->lane_row + rows;
  daw_screen_put(s, c, mrow, daw_screen_left(s) + 1, "Master", &s->dim);
  daw_screen_meter(s, c, mrow, daw_screen_left(s) + TRACKS_W - 11,
                   daw_engine_meter(s->e, 0));
}

/* --- edits -------------------------------------------------------------- */

/* the cursor at tick, the view following it */
int daw_screen_fits(const DAW_TRACK *t, const DAW_CLIP *c) {
  return c->sample ? t->kind == DAW_TRACK_AUDIO : t->kind == DAW_TRACK_MIDI;
}

static void cursor_to(SCREEN *s, int64_t tick) {
  s->cursor = tick < 0 ? 0 : tick;
  daw_arr_reveal(&s->view, s->cursor, s->tl_w, 4);
}

/* after an edit of the clips: the song again, the cursor kept */
void daw_screen_clips_changed(SCREEN *s) {
  daw_screen_reinstall(s);
  if (s->p->looping) {
    daw_engine_loop(s->e, 1, s->p->loop[0], s->p->loop[1]);
  }
}

/* clip c of track t to start on track to (the cursor kept on it) */
static void move_clip(SCREEN *s, DAW_TRACK *t, DAW_CLIP *c, DAW_TRACK *to,
                      int64_t start) {
  if (!t || !c) {
    snprintf(s->msg, sizeof s->msg, "No clip at the cursor.");
    return;
  }
  if (!daw_screen_fits(to, c) || daw_screen_frozen(s, t) ||
      daw_screen_frozen(s, to)) {
    return;
  }
  const int64_t off = s->cursor - c->start;
  start = start < 0 ? 0 : start;
  daw_screen_edit(s, "Move clip");
  DAW_CLIP *now = daw_arr_move(s->h, s->p, t, c, to, start);
  if (!now) {
    daw_edit_cancel(s->h); /* half done: back */
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  daw_screen_done(s);
  const int ti = daw_track_index(s->p, to);
  if (ti != s->track) {
    daw_screen_select_track(s, ti);
  }
  cursor_to(s, now->start + off);
  s->reveal = 1;
  daw_screen_clips_changed(s);
}

/* the nearest track shown above / below the selected one that clip c
 * can go onto (its kind), -1 */
static int like_lane(SCREEN *s, const DAW_CLIP *c, int dir) {
  int i = s->track;
  for (;;) {
    int j = daw_arr_step_track(s->p, i, dir);
    if (j == i) {
      return -1;
    }
    if (daw_screen_fits(s->p->tracks[j], c)) {
      return j;
    }
    i = j;
  }
}

static void split(SCREEN *s) {
  DAW_CLIP *c = daw_screen_clip(s);
  if (!c || s->cursor <= c->start) {
    snprintf(s->msg, sizeof s->msg, "%s",
             c ? "The cursor is at the clip's start."
               : "No clip at the cursor.");
    return;
  }
  if (daw_screen_frozen(s, daw_screen_track(s))) {
    return;
  }
  daw_screen_edit(s, "Split clip");
  DAW_CLIP *tail = daw_arr_split(s->h, s->p, daw_screen_track(s), c, s->cursor);
  if (!tail) {
    daw_edit_cancel(s->h);
    return;
  }
  daw_screen_done(s);
  daw_screen_clips_changed(s);
}

static void duplicate(SCREEN *s) {
  DAW_CLIP *c = daw_screen_clip(s);
  if (!c) {
    snprintf(s->msg, sizeof s->msg, "No clip at the cursor.");
    return;
  }
  if (daw_screen_frozen(s, daw_screen_track(s))) {
    return;
  }
  const int64_t off = s->cursor - c->start;
  daw_screen_edit(s, "Duplicate clip");
  DAW_CLIP *d = daw_arr_duplicate(s->h, s->p, daw_screen_track(s), c);
  if (!d) {
    daw_edit_cancel(s->h);
    return;
  }
  daw_screen_done(s);
  cursor_to(s, d->start + off); /* the copy selected */
  daw_screen_clips_changed(s);
}

/* ctrl+shift+M: an empty clip a bar long from the grid line at the
 * cursor */
static void new_clip(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t || t->kind != DAW_TRACK_MIDI) {
    snprintf(s->msg, sizeof s->msg,
             "Select a MIDI track (ctrl+shift+T makes one).");
    return;
  }
  if (daw_screen_frozen(s, t)) {
    return;
  }
  const int64_t at = daw_arr_snap(s->p, grid(s), s->cursor, -1);
  daw_screen_edit(s, "Insert MIDI clip");
  DAW_CLIP *c =
      daw_arr_new_clip(s->h, s->p, t, at, daw_arr_bar_ticks(s->p, at));
  if (!c) {
    daw_edit_cancel(s->h);
    return;
  }
  daw_screen_done(s);
  cursor_to(s, at);
  daw_screen_clips_changed(s);
}

/* ctrl+C, ctrl+X: the clip at the cursor onto the clipboard (cut: out) */
static void copy_clip(SCREEN *s, int cut) {
  DAW_CLIP *c = daw_screen_clip(s);
  DAW_CLIP *d = c ? daw_arr_clip_copy(c) : NULL;
  if (!d) {
    snprintf(s->msg, sizeof s->msg, "%s",
             c ? "Out of memory." : "No clip at the cursor.");
    return;
  }
  daw_screen_range_board_free(s);
  daw_clip_free(s->board);
  s->board = d;
  if (cut && !daw_screen_frozen(s, daw_screen_track(s))) {
    daw_screen_edit(s, "Cut clip");
    daw_arr_delete(s->h, daw_screen_track(s), c);
    daw_screen_done(s);
    daw_screen_clips_changed(s);
  }
}

/* ctrl+V: the clipboard's clip at the grid line at the cursor, the
 * cursor after it (pasting again lays them end to end) */
static void paste(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!s->board || !t || !daw_screen_fits(t, s->board)) {
    snprintf(s->msg, sizeof s->msg, "%s",
             !s->board          ? "Nothing copied (ctrl+C)."
             : s->board->sample ? "Select an audio track."
                                : "Select a MIDI track.");
    return;
  }
  if (daw_screen_frozen(s, t)) {
    return;
  }
  const int64_t at = daw_arr_snap(s->p, grid(s), s->cursor, -1);
  daw_screen_edit(s, "Paste clip");
  DAW_CLIP *c = daw_arr_paste(s->h, s->p, t, s->board, at);
  if (!c) {
    daw_edit_cancel(s->h);
    return;
  }
  daw_screen_done(s);
  cursor_to(s, daw_clip_end(c));
  daw_screen_clips_changed(s);
}

static void delete_clip(SCREEN *s) {
  DAW_CLIP *c = daw_screen_clip(s);
  if (!c || daw_screen_frozen(s, daw_screen_track(s))) {
    return;
  }
  daw_screen_edit(s, "Delete clip");
  daw_arr_delete(s->h, daw_screen_track(s), c);
  daw_screen_done(s);
  daw_screen_clips_changed(s);
}

/* --- take lanes (d4d) --------------------------------------------------- */

/* [a, b) of track's take lane `take` comped into it */
static void comp(SCREEN *s, int track, int take, int64_t a, int64_t b) {
  DAW_TRACK *t =
      track >= 0 && track < (int)s->p->n_tracks ? s->p->tracks[track] : NULL;
  if (!t || take < 0 || (size_t)take >= t->n_takes || b <= a ||
      daw_screen_frozen(s, t)) {
    return;
  }
  daw_screen_edit(s, "Comp");
  if (!daw_arr_comp(s->h, s->p, t, t->takes[take], a, b)) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
  }
  daw_screen_done(s);
  daw_screen_clips_changed(s);
}

/* Enter on a take lane: its clip at the cursor into the track; ctrl:
 * the grid step there, the cursor on (a comp swiped by key) */
static void comp_key(SCREEN *s, int step) {
  if (step) {
    const int64_t a = daw_arr_snap(s->p, grid(s), s->cursor, -1);
    const int64_t b = daw_arr_step(s->p, grid(s), a, 1);
    comp(s, s->track, s->lane_take, a, b);
    cursor_to(s, b);
    return;
  }
  const DAW_CLIP *c = take_clip(s);
  if (!c) {
    snprintf(s->msg, sizeof s->msg,
             "No take at the cursor (ctrl+Enter comps the grid step).");
    return;
  }
  comp(s, s->track, s->lane_take, c->start, daw_clip_end(c));
}

/* Del on a take lane: its clip at the cursor; ctrl: the lane */
static void delete_take(SCREEN *s, int lane) {
  DAW_TRACK *t = daw_screen_track(s);
  DAW_TRACK *l = sel_take(s);
  if (!t || !l || daw_screen_frozen(s, t)) {
    return;
  }
  if (lane) {
    char label[64];
    snprintf(label, sizeof label, "Delete %.40s", l->name);
    daw_screen_edit(s, label);
    daw_arr_take_delete(s->h, t, (size_t)s->lane_take);
    daw_screen_done(s);
    s->lane_take = s->lane_take > 0 ? s->lane_take - 1 : t->n_takes ? 0 : -1;
    if (!t->n_takes) {
      t->takes_shown = 0;
    }
    return;
  }
  DAW_CLIP *c = take_clip(s);
  if (c) {
    daw_screen_edit(s, "Delete take clip");
    daw_arr_delete(s->h, l, c);
    daw_screen_done(s);
  }
}

/* ctrl+alt+U (Ableton's): the selected track's take lanes shown or not */
static void takes_toggle(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t || !t->n_takes) {
    snprintf(s->msg, sizeof s->msg,
             "No take lanes: a loop recorded, or a take over clips, makes "
             "them.");
    return;
  }
  t->takes_shown = !t->takes_shown; /* the view's: saved, not undone */
  if (!t->takes_shown) {
    s->lane_take = -1;
  }
  s->reveal = 1;
}

/* ctrl+T an audio track, ctrl+shift+T a MIDI one (Ableton's) */
/* ctrl+shift+R: the tracks selected armed (the others disarmed), or
 * disarmed when the selected one is armed */
static void arm_selected(SCREEN *s) {
  int first, last;
  daw_screen_arr_range(s, &first, &last);
  if (first < 0 || s->track < 0) {
    return;
  }
  if (first == last || s->p->tracks[s->track]->arm) {
    daw_screen_arm(s, s->track, 0);
    return;
  }
  for (size_t k = 0; k < s->p->n_tracks; k++) {
    s->p->tracks[k]->arm = 0;
  }
  for (int i = first; i <= last; i++) {
    if (s->p->tracks[i]->kind == DAW_TRACK_MIDI ||
        s->p->tracks[i]->kind == DAW_TRACK_AUDIO) {
      daw_screen_arm(s, i, 1);
    }
  }
}

static void new_return(SCREEN *s) {
  daw_screen_edit(s, "Insert return track");
  const int at = daw_arr_return_new(s->h, s->p);
  if (at < 0) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "%d return tracks at most.", DAW_SENDS);
    return;
  }
  daw_screen_done(s);
  daw_screen_reinstall(s);
  s->anchor = -1;
  daw_screen_select_track(s, at);
  s->reveal = 1;
  snprintf(s->msg, sizeof s->msg,
           "%c %s: a adds an effect; the tracks' sends %c feed it (Tab: the "
           "Mixer).",
           'A' + daw_return_order(s->p, at), s->p->tracks[at]->name,
           'A' + daw_return_order(s->p, at));
}

static void new_track(SCREEN *s, DAW_TRACK_KIND kind) {
  daw_screen_edit(s, kind == DAW_TRACK_AUDIO ? "Insert audio track"
                                             : "Insert MIDI track");
  int at = daw_arr_track_new(
      s->h, s->p, s->p->n_tracks ? daw_arr_shown(s->p, s->track) : -1, kind);
  if (at < 0) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  if (kind == DAW_TRACK_AUDIO) {
    daw_screen_input_default(s, s->p->tracks[at]);
  }
  daw_screen_done(s);
  daw_screen_reinstall(s);
  s->anchor = -1;
  daw_screen_select_track(s, at);
  s->reveal = 1;
  snprintf(s->msg, sizeof s->msg, "%s: %s", s->p->tracks[at]->name,
           kind == DAW_TRACK_AUDIO
               ? "ctrl+B, Enter on an audio file puts it here as a clip."
               : "ctrl+B loads an instrument onto it, a adds one.");
}

static void group(SCREEN *s) {
  int first, last;
  daw_screen_arr_range(s, &first, &last);
  daw_screen_edit(s, "Group tracks");
  int g = daw_arr_group(s->h, s->p, first, last);
  if (g < 0) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg,
             "Those tracks aren't in one group (shift+click picks a range).");
    return;
  }
  daw_screen_done(s);
  daw_screen_reinstall(s);
  s->anchor = -1;
  daw_screen_select_track(s, g);
  s->reveal = 1;
}

static void delete_tracks(SCREEN *s) {
  int first, last;
  daw_screen_arr_range(s, &first, &last);
  if (!s->p->n_tracks) {
    return;
  }
  daw_screen_edit(s, last > first ? "Delete tracks" : "Delete track");
  int gone = daw_arr_track_delete(s->h, s->p, first, last);
  daw_screen_done(s);
  if (!gone) {
    return;
  }
  s->anchor = -1;
  int sel = first < (int)s->p->n_tracks ? first : (int)s->p->n_tracks - 1;
  daw_screen_reinstall(s);
  if (sel >= 0) {
    daw_screen_select_track(s, daw_arr_shown(s->p, sel));
  } else { /* none left */
    s->track = 0;
    s->sel_id = 0;
    daw_screen_route(s);
  }
  snprintf(s->msg, sizeof s->msg, "%d track%s deleted (ctrl+Z brings %s back).",
           gone, gone > 1 ? "s" : "", gone > 1 ? "them" : "it");
}

static void fold(SCREEN *s, int i) {
  DAW_TRACK *t = s->p->tracks[i];
  if (t->kind == DAW_TRACK_GROUP) {
    t->folded = !t->folded; /* the view's: no undo step */
  }
}

/* ctrl+L: the loop over the clip at the cursor (else its bar), or off */
static void loop_toggle(SCREEN *s, int again) {
  if (s->p->looping && !again) {
    daw_screen_loop_set(s, 0, s->p->loop[0], s->p->loop[1]);
    return;
  }
  DAW_CLIP *c = daw_screen_clip(s);
  if (c) {
    daw_screen_loop_set(s, 1, c->start, daw_clip_end(c));
  } else {
    DAW_ARR_GRID bar = {daw_arr_bar_ticks(s->p, s->cursor), 1};
    const int64_t a = daw_arr_snap(s->p, bar, s->cursor, -1);
    daw_screen_loop_set(s, 1, a, a + bar.ticks);
  }
}

static void begin_rename(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t) {
    return;
  }
  snprintf(s->text_in, sizeof s->text_in, "%s", t->name);
  s->typing = 1;
  s->typing_for = TYPE_RENAME;
}

/* --- the menus' actions -----------------------------------------------------
 */

void daw_screen_arranger_act(SCREEN *s, int act) {
  DAW_TRACK *t = daw_screen_track(s);
  switch (act) {
  case DAW_SCREEN_ARR_OPEN:
    if (daw_screen_clip(s)) {
      daw_screen_roll_open(s, daw_screen_clip(s));
    }
    return;
  case DAW_SCREEN_ARR_CUT:
  case DAW_SCREEN_ARR_COPY:
    copy_clip(s, act == DAW_SCREEN_ARR_CUT);
    return;
  case DAW_SCREEN_ARR_PASTE:
    paste(s);
    return;
  case DAW_SCREEN_ARR_DUPLICATE:
    duplicate(s);
    return;
  case DAW_SCREEN_ARR_SPLIT:
    split(s);
    return;
  case DAW_SCREEN_ARR_DELETE:
    delete_clip(s);
    return;
  case DAW_SCREEN_ARR_LOOP:
    loop_toggle(s, 1);
    return;
  case DAW_SCREEN_ARR_NEW_CLIP:
    new_clip(s);
    return;
  case DAW_SCREEN_ARR_MIDI_TRACK:
  case DAW_SCREEN_ARR_AUDIO_TRACK:
    new_track(s, act == DAW_SCREEN_ARR_MIDI_TRACK ? DAW_TRACK_MIDI
                                                  : DAW_TRACK_AUDIO);
    return;
  case DAW_SCREEN_ARR_RETURN:
    new_return(s);
    return;
  case DAW_SCREEN_ARR_GROUP:
    group(s);
    return;
  case DAW_SCREEN_ARR_DELETE_TRACKS:
    delete_tracks(s);
    return;
  case DAW_SCREEN_ARR_RENAME:
    begin_rename(s);
    return;
  case DAW_SCREEN_ARR_ARM:
    if (t) {
      daw_screen_arm(s, s->track, 0);
    }
    return;
  case DAW_SCREEN_ARR_MUTE:
  case DAW_SCREEN_ARR_SOLO:
    if (t) {
      daw_screen_mute(s, &t->chain.mixer, act == DAW_SCREEN_ARR_SOLO);
    }
    return;
  case DAW_SCREEN_ARR_FOLD:
    if (t) {
      fold(s, s->track);
    }
    return;
  case DAW_SCREEN_ARR_TAKES:
    takes_toggle(s);
    return;
  case DAW_SCREEN_ARR_INPUT:
    daw_screen_open_inputs(s, s->track);
    return;
  case DAW_SCREEN_ARR_REDUCED:
    daw_screen_reduced_toggle(s);
    return;
  case DAW_SCREEN_ARR_FREEZE:
    daw_screen_freeze_toggle(s, s->track);
    return;
  case DAW_SCREEN_ARR_FLATTEN:
    daw_screen_flatten(s, s->track);
    return;
  case DAW_SCREEN_ARR_BOUNCE:
    daw_screen_bounce(s, s->track);
    return;
  case DAW_SCREEN_ARR_DEVICES:
    s->detail = DETAIL_DEVICES;
    s->pane = PANE_DEVICES;
    return;
  case DAW_SCREEN_ARR_RANGE_LOOP:
  case DAW_SCREEN_ARR_RANGE_COPY:
  case DAW_SCREEN_ARR_RANGE_CUT:
  case DAW_SCREEN_ARR_RANGE_DELETE:
  case DAW_SCREEN_ARR_RANGE_PASTE:
  case DAW_SCREEN_ARR_RANGE_CLIP:
  case DAW_SCREEN_ARR_TIME_DELETE:
  case DAW_SCREEN_ARR_TIME_INSERT:
  case DAW_SCREEN_ARR_TIME_CUT:
  case DAW_SCREEN_ARR_TIME_PASTE:
  case DAW_SCREEN_ARR_TIME_DUPLICATE:
    daw_screen_range_act(s, act);
    return;
  case DAW_SCREEN_ARR_BROWSE:
    s->fill.on = 0;
    s->br_on = s->br_focus = 1;
    snprintf(s->msg, sizeof s->msg,
             "Enter on an audio file puts it on the track at the cursor.");
    return;
  default:
    return;
  }
}

/* --- keys --------------------------------------------------------------- */

int daw_screen_arranger_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  DAW_TRACK *t = daw_screen_track(s);
  const int shift = (k->mods & CTUI_MOD_SHIFT) != 0;
  const int alt = (k->mods & CTUI_MOD_ALT) != 0;
  const int ctrl = (k->mods & CTUI_MOD_CTRL) != 0;
  DAW_ARR_VIEW *v = &s->view;
  if (k->type == CTUI_KEY_CHAR && k->ch == 'A') {
    daw_screen_auto_toggle(s); /* Ableton's automation mode */
    return 1;
  }
  if (k->type == CTUI_KEY_CHAR && k->ch == 't' && alt && !ctrl) {
    daw_screen_tempo_lane_toggle(s);
    return 1;
  }
  if (s->auto_mode && daw_screen_auto_key(s, k)) {
    return 1;
  }
  if (daw_screen_grid_key(s, 0, k)) {
    return 1;
  }
  if (daw_screen_range_key(s, k)) {
    return 1; /* the time selection's */
  }
  switch (k->type) {
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN: {
    const int dir = k->type == CTUI_KEY_UP ? -1 : 1;
    if (!t) {
      return 1;
    }
    if (alt) {
      int to = daw_screen_clip(s) ? like_lane(s, daw_screen_clip(s), dir) : -1;
      if (to >= 0) {
        move_clip(s, t, daw_screen_clip(s), s->p->tracks[to],
                  daw_screen_clip(s)->start);
      }
      return 1;
    }
    if (!shift) {
      /* through the lanes, the take lanes shown too */
      s->n_lanes = daw_arr_lanes(s->p, v->lane_h, s->lanes, DAW_SCREEN_LANES);
      const int at =
          daw_arr_lane_find(s->lanes, s->n_lanes, s->track, s->lane_take);
      if (at >= 0 && at + dir >= 0 && at + dir < s->n_lanes) {
        s->anchor = -1;
        daw_screen_select_track(s, s->lanes[at + dir].track);
        s->lane_take = s->lanes[at + dir].take;
        s->reveal = 1;
        return 1;
      }
    }
    if (shift && s->anchor < 0) {
      s->anchor = s->track;
    } else if (!shift) {
      s->anchor = -1;
    }
    daw_screen_select_track(s, daw_arr_step_track(s->p, s->track, dir));
    s->lane_take = -1;
    s->reveal = 1;
    return 1;
  }
  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT: {
    const int dir = k->type == CTUI_KEY_LEFT ? -1 : 1;
    DAW_CLIP *c = daw_screen_clip(s);
    if (shift && c) {
      /* the clip a grid step along, its start on the grid */
      int64_t to = daw_arr_step(s->p, grid(s), c->start, dir);
      move_clip(s, t, c, t, to);
    } else if (ctrl && t) {
      cursor_to(s, daw_arr_clip_edge(t, s->cursor, dir));
    } else {
      cursor_to(s, daw_arr_step(s->p, grid(s), s->cursor, dir));
    }
    return 1;
  }
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    v->top += (k->type == CTUI_KEY_PGUP ? -1 : 1) *
              (s->lane_rows > v->lane_h ? s->lane_rows - v->lane_h : v->lane_h);
    v->top = v->top < 0 ? 0 : v->top; /* the layout keeps the bottom */
    return 1;
  case CTUI_KEY_HOME:
    cursor_to(s, 0);
    return 1;
  case CTUI_KEY_END:
    cursor_to(s, s->p->length);
    return 1;
  case CTUI_KEY_ENTER:
    if (sel_take(s)) {
      comp_key(s, ctrl);
    } else if (t && t->kind == DAW_TRACK_GROUP) {
      fold(s, s->track);
    } else if (daw_screen_clip(s)) {
      daw_screen_roll_open(s, daw_screen_clip(s)); /* its notes */
    }
    return 1;
  case CTUI_KEY_DELETE:
    if (sel_take(s)) {
      delete_take(s, ctrl);
    } else if (ctrl) {
      delete_tracks(s);
    } else {
      delete_clip(s);
    }
    return 1;
  case CTUI_KEY_TAB:
    s->mixer = 1; /* Ableton's Tab: the other view (F6: the devices) */
    return 1;
  case CTUI_KEY_CHAR:
    break;
  default:
    return 0;
  }
  switch (k->ch) {
  case 0x7f:
  case 0x08:
    if (sel_take(s)) {
      delete_take(s, ctrl);
    } else if (ctrl) {
      delete_tracks(s);
    } else {
      delete_clip(s);
    }
    return 1;
  case 0x03: /* ctrl+C */
  case 0x18: /* ctrl+X */
    copy_clip(s, k->ch == 0x18);
    return 1;
  case 0x16: /* ctrl+V */
    paste(s);
    return 1;
  case 0x04: /* ctrl+D */
    duplicate(s);
    return 1;
  case 0x05: /* ctrl+E */
    split(s);
    return 1;
  case 0x0d: /* ctrl+shift+M (kitty's: ctrl+M alone is Enter elsewhere) */
    if (shift) {
      new_clip(s);
    }
    return 1;
  case 0x14: /* ctrl+T, ctrl+shift+T; ctrl+alt+T a return (Ableton's) */
    if (k->mods & CTUI_MOD_ALT) {
      new_return(s);
    } else {
      new_track(s, shift ? DAW_TRACK_MIDI : DAW_TRACK_AUDIO);
    }
    return 1;
  case 0x07: /* ctrl+G */
    group(s);
    return 1;
  case 0x12: /* ctrl+R; ctrl+shift+R arms the tracks selected */
    if (shift) {
      arm_selected(s);
    } else {
      begin_rename(s);
    }
    return 1;
  case 0x0f: /* ctrl+shift+O: the track's monitoring */
    if (shift) {
      daw_screen_monitor_next(s, s->track);
    }
    return 1;
  case 0x09: /* ctrl+shift+I (kitty's: ctrl+I alone is Tab elsewhere) */
    if (shift) {
      daw_screen_open_inputs(s, s->track);
    }
    return 1;
  case 0x0c: /* ctrl+L */
    loop_toggle(s, 0);
    return 1;
  case 0x15: /* ctrl+alt+U: the take lanes */
    if (alt) {
      takes_toggle(s);
    }
    return 1;
  case 0x06: /* ctrl+F */
    s->follow = !s->follow;
    snprintf(s->msg, sizeof s->msg, "Follow the playhead: %s",
             s->follow ? "on" : "off");
    return 1;
  case '-':
  case '_':
  case '=':
  case '+': {
    const int in = k->ch == '=' || k->ch == '+';
    if (alt) {
      v->lane_h += in ? 1 : -1;
      v->lane_h = v->lane_h < 1                  ? 1
                  : v->lane_h > DAW_ARR_LANE_MAX ? DAW_ARR_LANE_MAX
                                                 : v->lane_h;
      s->reveal = 1;
      return 1;
    }
    int col = daw_arr_tick_col(v, s->cursor);
    col = col < 0 || col >= s->tl_w ? s->tl_w / 2 : col;
    daw_arr_zoom(v, in ? 1 : -1, col);
    return 1;
  }
  default:
    return 0;
  }
}

/* --- the mouse ---------------------------------------------------------- */

/* the lane at the screen's row r, -1 none */
int daw_screen_arr_lane_at(const SCREEN *s, int r) {
  if (r < s->lane_row || r >= s->lane_row + s->lane_rows) {
    return -1;
  }
  const int k = (r - s->lane_row + s->view.top) / s->view.lane_h;
  return k < s->n_lanes ? k : -1;
}

static void header_click(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int k,
                         int r, int col) {
  const int i = s->lanes[k].track;
  DAW_TRACK *t = s->p->tracks[i];
  const int x = col - daw_screen_left(s);
  const int tri = 1 + s->lanes[k].depth * 2;
  if (s->lanes[k].take >= 0) {
    s->anchor = -1;
    daw_screen_select_track(s, i);
    s->lane_take = s->lanes[k].take;
    return;
  }
  s->lane_take = -1;
  /* the second row of an audio track's: ●, its monitoring, its input; a
   * MIDI track's ● */
  const int row2 = (r - s->lane_row + s->view.top) % s->view.lane_h == 1;
  if (row2 && t->kind == DAW_TRACK_MIDI && x >= tri) {
    daw_screen_select_track(s, i);
    if (x == tri) {
      daw_screen_arm(s, i, (m->mods & CTUI_MOD_CTRL) != 0);
    }
    return;
  }
  if (row2 && t->kind == DAW_TRACK_AUDIO && x >= tri) {
    daw_screen_select_track(s, i);
    if (x == tri) {
      daw_screen_arm(s, i, (m->mods & CTUI_MOD_CTRL) != 0);
    } else if (x >= tri + 2 && x < tri + 6) {
      daw_screen_monitor_next(s, i);
    } else if (x >= tri + 7) {
      daw_screen_open_inputs(s, i);
    }
    return;
  }
  if (x == TRACKS_W - 4) {
    daw_screen_mute(s, &t->chain.mixer, 0);
  } else if (x == TRACKS_W - 2) {
    daw_screen_mute(s, &t->chain.mixer, 1);
  } else if (t->kind == DAW_TRACK_GROUP && (x == tri || x == tri + 1)) {
    fold(s, i);
  } else {
    if (m->mods & CTUI_MOD_SHIFT) {
      s->anchor = s->anchor < 0 ? s->track : s->anchor;
    } else {
      s->anchor = -1;
    }
    daw_screen_select_track(s, i);
  }
}

int daw_screen_arranger_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                              int col) {
  DAW_ARR_VIEW *v = &s->view;
  /* the lanes as the project is now (a key in the same batch may have
   * changed the tracks since the last frame) */
  s->n_lanes = daw_arr_lanes(s->p, v->lane_h, s->lanes, DAW_SCREEN_LANES);
  if (daw_screen_tempo_lane_mouse(s, m, r, col) ||
      daw_screen_auto_mouse(s, m, r, col)) {
    return 1;
  }
  const int tc = col - s->tl_col;
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    const int dir = m->action == CTUI_MOUSE_SCROLL_UP ? -1 : 1;
    if (m->mods & CTUI_MOD_CTRL) {
      daw_arr_zoom(v, -dir, tc >= 0 ? tc : 0);
    } else if (m->mods & CTUI_MOD_SHIFT || r == s->ruler_row) {
      v->left += (int64_t)dir * 8 * v->zoom;
      v->left = v->left < 0 ? 0 : v->left;
    } else {
      v->top += dir * v->lane_h;
    }
    return 1;
  }
  if (m->action == CTUI_MOUSE_PRESS && m->button == 2) {
    s->pane = PANE_ARRANGE;
    daw_screen_arranger_menu(s, m, r, col);
    return 1;
  }
  if (m->action != CTUI_MOUSE_PRESS || m->button != 0) {
    return 0;
  }
  if (daw_screen_range_press(s, m, r, col)) {
    return 1; /* ctrl: a time selection dragged */
  }
  daw_screen_range_clear(s);
  s->pane = PANE_ARRANGE;
  const long long now = daw_screen_now_ms();
  const int snaps = daw_screen_snaps(s, 0, m->mods);
  /* the ruler: the playhead (and the cursor) there; its header's grid
   * name: the grid's menu */
  if (r == s->ruler_row) {
    if (tc >= 0) {
      const int64_t t0 = daw_arr_col_tick(v, tc);
      int64_t at = snaps ? daw_arr_snap(s->p, grid(s), t0, 0) : t0;
      s->cursor = at;
      daw_engine_locate(s->e, at);
    } else if (col >= daw_screen_left(s) + 13) {
      s->n_menu_text = 0;
      const int n = daw_screen_grid_items(s, 0, s->menu_items);
      daw_screen_menu_show(s, n, m->row + 1, m->col);
    }
    return 1;
  }
  if (daw_screen_arranger_plus_click(s, r, col)) {
    return 1;
  }
  const int k = daw_screen_arr_lane_at(s, r);
  if (k < 0) {
    /* below the lanes: a double click makes a MIDI track */
    if (s->click_slot == -5 && now - s->click_ms < DOUBLE_MS) {
      s->click_ms = 0;
      daw_screen_arranger_act(s, DAW_SCREEN_ARR_MIDI_TRACK);
    } else {
      s->click_slot = -5;
      s->click_ms = now;
    }
    return 1;
  }
  if (tc < 0) {
    /* a double click on a name: renamed (Ableton's) */
    const int x = col - daw_screen_left(s);
    const int on_name = (r - s->lane_row + v->top) % v->lane_h == 0 &&
                        x > 2 + s->lanes[k].depth * 2 && x < TRACKS_W - 12;
    const int again = on_name && s->click_slot == -6 &&
                      now - s->click_ms < DOUBLE_MS &&
                      s->lanes[k].track == s->track && s->lanes[k].take < 0;
    header_click(s, m, k, r, col);
    if (again) {
      s->click_ms = 0;
      if (s->p->tracks[s->track]->kind != DAW_TRACK_GROUP) {
        begin_rename(s);
      }
    } else {
      s->click_slot = -6;
      s->click_ms = now;
    }
    return 1;
  }
  DAW_ARR_HIT h =
      daw_arr_hit(s->p, v, s->lanes, s->n_lanes, r - s->lane_row, tc);
  s->anchor = -1;
  if (h.track != s->track) {
    daw_screen_select_track(s, h.track);
  }
  s->lane_take = h.take;
  int64_t at = snaps ? daw_arr_snap(s->p, grid(s), h.tick, -1) : h.tick;
  if (h.take >= 0) {
    /* a take lane: a click comps its clip there, a drag the range */
    const DAW_TRACK *l = daw_arr_lane_track(s->p, &s->lanes[h.lane]);
    s->cursor = at;
    s->cd.on = 1;
    s->cd.kind = DAW_ARR_HIT_LANE;
    s->cd.track = s->cd.to_track = h.track;
    s->cd.take = h.take;
    s->cd.clip = l && h.clip >= 0 ? l->clips[h.clip] : NULL;
    s->cd.moved = 0;
    s->cd.tick0 = h.tick;
    s->cd.start0 = s->cd.to_start = at;
    s->cd.end0 = s->cd.to_end = daw_arr_step(s->p, grid(s), at, 1);
    return 1;
  }
  s->cd.take = -1;
  if (h.clip < 0) {
    /* an empty lane: a double click makes a clip there (a MIDI track's,
     * a bar from the grid line), offers the browser (an audio track's),
     * folds (a group's) */
    const DAW_TRACK *t = s->p->tracks[h.track];
    const int again = s->click_slot == -3 && now - s->click_ms < DOUBLE_MS &&
                      s->cd.clip == NULL && s->cursor == at;
    s->cursor = at;
    s->cd.clip = NULL;
    s->click_slot = -3;
    s->click_ms = again ? 0 : now;
    if (again) {
      daw_screen_arranger_act(
          s, t->kind == DAW_TRACK_MIDI    ? DAW_SCREEN_ARR_NEW_CLIP
             : t->kind == DAW_TRACK_AUDIO ? DAW_SCREEN_ARR_BROWSE
                                          : DAW_SCREEN_ARR_FOLD);
    }
    return 1;
  }
  DAW_CLIP *c = s->p->tracks[h.track]->clips[h.clip];
  s->cursor = at < c->start ? c->start : at;
  /* a double click: its notes */
  if (s->click_slot == -3 && now - s->click_ms < DOUBLE_MS && s->cd.clip == c) {
    s->click_ms = 0;
    daw_screen_roll_open(s, c);
    return 1;
  }
  s->click_slot = -3; /* the Arrangement's: not a knob's */
  s->click_ms = now;
  if (s->detail == DETAIL_CLIP) {
    daw_screen_roll_open(s, c); /* the notes shown follow the clip */
    s->pane = PANE_ARRANGE;
  }
  s->cd.on = 1;
  s->cd.kind = h.kind;
  s->cd.track = s->cd.to_track = h.track;
  s->cd.clip = c;
  s->cd.moved = 0;
  s->cd.tick0 = h.tick;
  s->cd.start0 = s->cd.to_start = c->start;
  s->cd.end0 = s->cd.to_end = daw_clip_end(c);
  ctui_pointer_shape(h.kind == DAW_ARR_HIT_CLIP ? "grabbing" : "ew-resize");
  return 1;
}

/* where the drag would put the clip, the pointer at (r, col) */
static void drag_target(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                        int col) {
  s->n_lanes = daw_arr_lanes(s->p, s->view.lane_h, s->lanes, DAW_SCREEN_LANES);
  const DAW_ARR_VIEW *v = &s->view;
  const int64_t tick = daw_arr_col_tick(v, col - s->tl_col);
  const int64_t d = tick - s->cd.tick0, len = s->cd.end0 - s->cd.start0;
  const int free = !daw_screen_snaps(s, 0, m->mods); /* alt: the other way */
  const DAW_ARR_GRID g = grid(s);
  if (s->cd.take >= 0) {
    /* a comp's range: the grid lines around the press and the pointer */
    const int64_t lo = tick < s->cd.tick0 ? tick : s->cd.tick0;
    const int64_t hi = tick < s->cd.tick0 ? s->cd.tick0 : tick;
    s->cd.to_start = daw_arr_snap(s->p, g, lo, -1);
    s->cd.to_end = daw_arr_snap(s->p, g, hi, 1);
    if (s->cd.to_end <= s->cd.to_start) {
      s->cd.to_end = daw_arr_step(s->p, g, s->cd.to_start, 1);
    }
    s->cd.moved |=
        daw_arr_tick_col(v, tick) != daw_arr_tick_col(v, s->cd.tick0);
    return;
  }
  int64_t a = s->cd.start0, b = s->cd.end0;
  switch (s->cd.kind) {
  case DAW_ARR_HIT_CLIP_START:
    a = free ? a + d : daw_arr_snap(s->p, g, a + d, 0);
    a = a >= b ? b - 1 : (a < 0 ? 0 : a);
    break;
  case DAW_ARR_HIT_CLIP_END:
    b = free ? b + d : daw_arr_snap(s->p, g, b + d, 0);
    b = b <= a ? a + 1 : b;
    break;
  default: {
    a = free ? a + d : daw_arr_snap(s->p, g, a + d, 0);
    a = a < 0 ? 0 : a;
    b = a + len;
    const int k = daw_screen_arr_lane_at(s, r);
    if (k >= 0 && s->lanes[k].take < 0 &&
        daw_screen_fits(s->p->tracks[s->lanes[k].track], s->cd.clip)) {
      s->cd.to_track = s->lanes[k].track;
    }
    break;
  }
  }
  s->cd.to_start = a;
  s->cd.to_end = b;
  s->cd.moved =
      a != s->cd.start0 || b != s->cd.end0 || s->cd.to_track != s->cd.track;
}

int daw_screen_arranger_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                             int col) {
  if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
    drag_target(s, m, r, col);
    return 1;
  }
  if (m->action != CTUI_MOUSE_RELEASE && m->button >= 0) {
    return 0;
  }
  s->cd.on = 0;
  ctui_pointer_shape("default");
  const int n = (int)s->p->n_tracks;
  if (s->cd.take >= 0) {
    const DAW_TRACK *t = s->cd.track < n ? s->p->tracks[s->cd.track] : NULL;
    const DAW_TRACK *l =
        t && (size_t)s->cd.take < t->n_takes ? t->takes[s->cd.take] : NULL;
    if (s->cd.moved) {
      comp(s, s->cd.track, s->cd.take, s->cd.to_start, s->cd.to_end);
    } else if (l && s->cd.clip && daw_arr_clip_index(l, s->cd.clip) >= 0) {
      comp(s, s->cd.track, s->cd.take, s->cd.clip->start,
           daw_clip_end(s->cd.clip));
    }
    s->cd.take = -1;
    return 1;
  }
  if (!s->cd.moved || s->cd.track >= n || s->cd.to_track >= n) {
    return 1; /* tracks gone meanwhile */
  }
  DAW_TRACK *t = s->p->tracks[s->cd.track];
  DAW_CLIP *c = s->cd.clip;
  if (daw_arr_clip_index(t, c) < 0) {
    return 1; /* gone meanwhile */
  }
  if (daw_screen_frozen(s, t) ||
      daw_screen_frozen(s, s->p->tracks[s->cd.to_track])) {
    return 1; /* locked (d9e) */
  }
  switch (s->cd.kind) {
  case DAW_ARR_HIT_CLIP_START:
    daw_screen_edit(s, "Trim clip");
    daw_arr_trim_start(s->h, s->p, t, c, s->cd.to_start);
    daw_screen_done(s);
    s->cursor = s->cursor < c->start ? c->start : s->cursor;
    daw_screen_clips_changed(s);
    break;
  case DAW_ARR_HIT_CLIP_END:
    daw_screen_edit(s, "Trim clip");
    daw_arr_trim_end(s->h, s->p, t, c, s->cd.to_end);
    daw_screen_done(s);
    s->cursor = s->cursor >= daw_clip_end(c) ? c->start : s->cursor;
    daw_screen_clips_changed(s);
    break;
  default:
    move_clip(s, t, c, s->p->tracks[s->cd.to_track], s->cd.to_start);
    break;
  }
  return 1;
}
