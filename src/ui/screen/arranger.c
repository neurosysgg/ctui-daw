#define _POSIX_C_SOURCE 200809L

/* The Arrangement view (d3b; ui/arrange/arrange.h has its logic): the track
 * headers down the left, the ruler and the lanes across, clips drawn as
 * their notes (braille, a dot a 32nd of a row), the playhead, the
 * cursor (the insert marker), the loop; its keys and the mouse --
 * clips moved, trimmed, split, duplicated, made and deleted, tracks
 * added, grouped, folded, renamed and deleted, every edit a command. */

#include "screen_internal.h"

#include "engine/hash.h"
#include "engine/tonal.h"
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

/* the colours a track can be given (its header's menu), FL's picker's
 * spread; DAW_SCREEN_ARR_COLOR + 1 + k is the k-th, + 0 none */
const DAW_SCREEN_COLOR DAW_SCREEN_COLORS[DAW_SCREEN_N_COLORS] = {
    {"&Red", 0xe05050},    {"&Orange", 0xe08a4f},  {"&Amber", 0xe0b040},
    {"&Yellow", 0xd9d04a}, {"&Lime", 0xa8d050},    {"&Green", 0x5cb85c},
    {"&Mint", 0x50c8a0},   {"&Teal", 0x40b0b0},    {"&Cyan", 0x50c0e0},
    {"&Sky", 0x5a9bd8},    {"&Blue", 0x4a6ad8},    {"&Violet", 0x8a6ad8},
    {"&Purple", 0xb060d0}, {"&Fuchsia", 0xd050b0}, {"P&ink", 0xe080a8},
    {"Bro&wn", 0xa07850},  {"Gr&ey", 0x909098},
};

/* track i's colour: its own or its group's (daw_track_color), else the
 * palette's by its place -- a buffer of a ring of four, so a few can be
 * held at once */
const unsigned char *daw_screen_track_rgb(const SCREEN *s, int i) {
  static unsigned char ring[4][3];
  static int at;
  const uint32_t own = i >= 0 && (size_t)i < s->p->n_tracks
                           ? daw_track_color(s->p, (size_t)i)
                           : 0;
  if (!own) {
    return PALETTE[(size_t)(i < 0 ? 0 : i) % N_PALETTE];
  }
  unsigned char *out = ring[at++ & 3];
  out[0] = (unsigned char)(own >> 16);
  out[1] = (unsigned char)(own >> 8);
  out[2] = (unsigned char)own;
  return out;
}

/* ... without a look: the ANSI colour nearest its hue (grey: white) */
static int ansi_of(uint32_t own) {
  const int r = (int)(own >> 16 & 0xff), g = (int)(own >> 8 & 0xff),
            b = (int)(own & 0xff);
  const int hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
  const int lo = r < g ? (r < b ? r : b) : (g < b ? g : b);
  if (hi - lo < 40) {
    return CTUI_COLOR_WHITE;
  }
  /* each channel on when it's near the strongest: red + green yellow, ... */
  const int on =
      (r * 2 > hi + lo) | (g * 2 > hi + lo) << 1 | (b * 2 > hi + lo) << 2;
  static const int BY[8] = {
      CTUI_COLOR_WHITE, CTUI_COLOR_RED,     CTUI_COLOR_GREEN, CTUI_COLOR_YELLOW,
      CTUI_COLOR_BLUE,  CTUI_COLOR_MAGENTA, CTUI_COLOR_CYAN,  CTUI_COLOR_WHITE};
  return BY[on];
}

int daw_screen_track_ansi(const SCREEN *s, int i) {
  const uint32_t own = i >= 0 && (size_t)i < s->p->n_tracks
                           ? daw_track_color(s->p, (size_t)i)
                           : 0;
  if (!own) {
    return ANSI[(size_t)(i < 0 ? 0 : i) % (sizeof ANSI / sizeof *ANSI)];
  }
  return ansi_of(own);
}

/* track i's clips: their title row, their body (dots in the colour on a
 * dark of it), each lit when it's the clip selected */
typedef struct {
  CTUI_CELL title, body, title_sel, body_sel, mark;
} CLIP_STYLE;

/* a frozen track's clips (d9e, Ableton's): icy */
static const unsigned char ICE[3] = {0xa8, 0xd8, 0xf0};

/* the clips' cells in a colour: col with a look, c without */
static CLIP_STYLE style_in(const SCREEN *s, const unsigned char *col, int c) {
  CLIP_STYLE cs;
  if (!s->look_on) {
    cs.title = (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = c};
    cs.body = (CTUI_CELL){.fg = c, .bg = CTUI_COLOR_BLACK};
    cs.title_sel = (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = CTUI_COLOR_WHITE};
    cs.body_sel = (CTUI_CELL){.fg = CTUI_COLOR_WHITE, .bg = c};
    cs.mark = (CTUI_CELL){.fg = c};
    return cs;
  }
  static const unsigned char BLACK[3] = {0x10, 0x10, 0x14};
  static const unsigned char WHITE[3] = {0xf4, 0xf4, 0xf4};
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

static CLIP_STYLE clip_style(const SCREEN *s, int i) {
  const int ice =
      i >= 0 && (size_t)i < s->p->n_tracks && s->p->tracks[i]->frozen;
  return style_in(s, ice ? ICE : daw_screen_track_rgb(s, i),
                  ice ? CTUI_COLOR_CYAN : daw_screen_track_ansi(s, i));
}

/* a clip with a colour of its own */
static CLIP_STYLE own_style(const SCREEN *s, uint32_t color) {
  const unsigned char rgb[3] = {(unsigned char)(color >> 16),
                                (unsigned char)(color >> 8),
                                (unsigned char)color};
  return style_in(s, rgb, ansi_of(color));
}

/* a muted clip's (Ableton greys a deactivated one) */
static CLIP_STYLE muted_style(const SCREEN *s) {
  static const unsigned char GREY[3] = {0x6c, 0x6c, 0x74};
  CLIP_STYLE cs = clip_style(s, 0);
  if (!s->look_on) {
    cs.title = (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = CTUI_COLOR_WHITE};
    cs.body = (CTUI_CELL){.fg = CTUI_COLOR_WHITE, .bg = CTUI_COLOR_BLACK};
    cs.mark = (CTUI_CELL){.fg = CTUI_COLOR_WHITE};
    return cs;
  }
  static const unsigned char BLACK[3] = {0x10, 0x10, 0x14};
  unsigned char dark[3];
  daw_screen_mix(dark, GREY, BLACK, 72);
  cs.title = daw_screen_rgb(BLACK, GREY, 0);
  cs.body = daw_screen_rgb(GREY, dark, 0);
  cs.mark = daw_screen_rgb(GREY, BLACK, 0);
  cs.mark.color_mode = CTUI_COLOR_MODE_RGB_FG;
  return cs;
}

/* --- the model's side --------------------------------------------------- */

DAW_TRACK *daw_screen_sel_take(SCREEN *s);

DAW_CLIP *daw_screen_clip(SCREEN *s) {
  DAW_TRACK *t = s->lane_take < 0 ? daw_screen_track(s) : NULL;
  int k = t ? daw_arr_clip_at(t, s->cursor) : -1;
  return k >= 0 ? t->clips[k] : NULL;
}

DAW_ARR_GRID daw_screen_grid(const SCREEN *s) {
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

/* every selected track's flag down: one track selected, s->track */
void daw_screen_tracks_one(SCREEN *s) {
  s->anchor = -1;
  if (s->picks) {
    s->picks = 0;
    for (size_t i = 0; i < s->p->n_tracks; i++) {
      s->p->tracks[i]->picked = 0;
    }
  }
}

int daw_screen_track_selected(const SCREEN *s, int i) {
  if (i < 0 || (size_t)i >= s->p->n_tracks) {
    return 0;
  }
  if (s->picks) {
    return s->p->tracks[i]->picked;
  }
  int first, last;
  daw_screen_arr_range(s, &first, &last);
  return i >= first && i <= last;
}

/* a run selected (anchor..track) as tracks picked one by one: the cursor
 * can move inside it then without the run following */
static void runs_picked(SCREEN *s) {
  if (!s->picks) {
    int first, last; /* taken before: with picks, they're what's selected */
    daw_screen_arr_range(s, &first, &last);
    for (int k = 0; k < (int)s->p->n_tracks; k++) {
      const int on = k >= first && k <= last;
      s->p->tracks[k]->picked = (uint8_t)on;
      s->picks += on;
    }
    s->anchor = -1;
  }
}

void daw_screen_track_cursor(SCREEN *s, int i) {
  if (daw_screen_track_selected(s, i)) {
    if (i != s->track) {
      runs_picked(s);
    }
  } else {
    daw_screen_tracks_one(s); /* outside the tracks selected: this one alone */
  }
  daw_screen_select_track(s, i);
}

/* ctrl+click: i in or out of the selection, what was selected kept */
void daw_screen_track_pick(SCREEN *s, int i) {
  runs_picked(s);
  DAW_TRACK *t = s->p->tracks[i];
  if (t->picked && s->picks == 1) {
    return; /* the last one stays */
  }
  t->picked = !t->picked;
  s->picks += t->picked ? 1 : -1;
  int to = i;
  for (size_t k = 0; !t->picked && k < s->p->n_tracks; k++) {
    if (s->p->tracks[k]->picked) {
      to = (int)k; /* the one gone had the cursor: the first left */
      break;
    }
  }
  daw_screen_select_track(s, to);
  s->lane_take = -1;
}

/* shift or alt + click: the run from where the selection began to i */
void daw_screen_track_extend(SCREEN *s, int i) {
  const int from = s->anchor >= 0 ? s->anchor : s->track;
  daw_screen_tracks_one(s);
  s->anchor = from;
  daw_screen_select_track(s, i);
  s->lane_take = -1;
}

/* the tracks selected, first..last: with tracks picked one by one the
 * ones between needn't be (daw_screen_track_selected) */
void daw_screen_arr_range(const SCREEN *s, int *first, int *last) {
  if (s->picks) {
    *first = *last = -1;
    for (int i = 0; i < (int)s->p->n_tracks; i++) {
      if (s->p->tracks[i]->picked) {
        *first = *first < 0 ? i : *first;
        *last = i;
      }
    }
    if (*first >= 0) {
      return;
    }
  }
  int a =
      s->anchor >= 0 && s->anchor < (int)s->p->n_tracks ? s->anchor : s->track;
  *first = a < s->track ? a : s->track;
  *last = a < s->track ? s->track : a;
}

/* the take lane selected, NULL on the track's own (or one gone) */
DAW_TRACK *daw_screen_sel_take(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  return t && s->lane_take >= 0 && (size_t)s->lane_take < t->n_takes &&
                 t->takes_shown
             ? t->takes[s->lane_take]
             : NULL;
}

/* the take clip at the cursor on the take lane selected, NULL none */
DAW_CLIP *daw_screen_take_clip(SCREEN *s) {
  DAW_TRACK *l = daw_screen_sel_take(s);
  const int k = l ? daw_arr_clip_at(l, s->cursor) : -1;
  return k >= 0 ? l->clips[k] : NULL;
}

static int enlarged(const SCREEN *s) { return s->p->lane_zoom ? s->track : -1; }

void daw_screen_lanes_make(SCREEN *s) {
  s->n_lanes = daw_arr_lanes(s->p, s->view.lane_h, enlarged(s), s->lanes,
                             DAW_SCREEN_LANES);
}

/* another track enlarged: the selected one stays where it is on the screen
 * -- it was clicked there, a drag may be starting from it */
static void zoom_moved(SCREEN *s) {
  const int to = enlarged(s), was = s->zoomed - 1;
  if (to == was) {
    return;
  }
  s->zoomed = to + 1;
  static DAW_ARR_LANE old[DAW_SCREEN_LANES];
  const int n = daw_arr_lanes(s->p, s->view.lane_h, was, old, DAW_SCREEN_LANES);
  const int a = daw_arr_lane_find(old, n, s->track, s->lane_take);
  const int b = daw_arr_lane_find(s->lanes, s->n_lanes, s->track, s->lane_take);
  if (a >= 0 && b >= 0) {
    s->view.top += s->lanes[b].row - old[a].row;
    s->view.top = s->view.top < 0 ? 0 : s->view.top;
  }
}

void daw_screen_arranger_layout(SCREEN *s) {
  DAW_ARR_VIEW *v = &s->view;
  daw_screen_lanes_make(s);
  zoom_moved(s);
  if (s->p->n_tracks && daw_arr_hidden(s->p, s->track)) {
    daw_screen_select_track(s, daw_arr_shown(s->p, s->track));
  }
  if (!daw_screen_sel_take(s)) {
    s->lane_take = -1; /* gone, or folded away */
  }
  const int total = daw_arr_lanes_rows(s->lanes, s->n_lanes);
  /* the selected lane in view after a key moved it */
  const int k = daw_arr_lane_find(s->lanes, s->n_lanes, s->track, s->lane_take);
  if (s->reveal && k >= 0 && s->lane_rows > 0) {
    const int r = s->lanes[k].row;
    if (r < v->top) {
      v->top = r;
    } else if (r + s->lanes[k].h > v->top + s->lane_rows) {
      v->top = r + s->lanes[k].h - s->lane_rows;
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

/* --- the overviews ------------------------------------------------------ */

/* how far the song goes, in the timeline's columns: its last clip's end
 * or the view's right edge, whichever's later */
int daw_screen_time_cols(const SCREEN *s) {
  const DAW_ARR_VIEW *v = &s->view;
  int64_t end = v->left + (int64_t)s->tl_w * v->zoom;
  for (size_t i = 0; i < s->p->n_tracks; i++) {
    const DAW_TRACK *t = s->p->tracks[i];
    for (size_t k = 0; k < t->n_clips; k++) {
      end = daw_clip_end(t->clips[k]) > end ? daw_clip_end(t->clips[k]) : end;
    }
  }
  const int64_t cols = v->zoom > 0 ? (end + v->zoom - 1) / v->zoom : 0;
  return cols > INT32_MAX / 2 ? INT32_MAX / 2 : (int)cols;
}

static uint32_t tint(const unsigned char rgb[3]) {
  return CTUI_LOOK_CTL_TINT | (uint32_t)rgb[0] << 16 | (uint32_t)rgb[1] << 8 |
         rgb[2];
}

/* the lanes' clips in miniature over the song (cols of the timeline's
 * columns) into m, mw buckets across: each lane its row (per_lane) or
 * its rows as the lanes show them; a group's header row its colour, dark.
 * Its key: what was painted where, in order (the same, the same map) */
static uint64_t run_key(uint64_t k, int a, int b, int c, int d, uint32_t ink) {
  const uint64_t f[3] = {(uint64_t)(uint32_t)a << 32 | (uint32_t)b,
                         (uint64_t)(uint32_t)c << 32 | (uint32_t)d, ink};
  for (int i = 0; i < 3; i++) {
    k = (k ^ f[i]) * 0x100000001b3ull;
  }
  return k;
}

static uint64_t lanes_map(SCREEN *s, uint32_t *m, int mw, int mh, int cols,
                          int per_lane) {
  static const unsigned char DARK[3] = {0x10, 0x10, 0x14},
                             GREY[3] = {0x6c, 0x6c, 0x74};
  const int64_t ticks = (int64_t)cols * s->view.zoom;
  int row = 0;
  uint64_t key = run_key(DAW_FNV_BASIS, mw, mh, cols, per_lane, 0);
  for (int k = 0; k < s->n_lanes && ticks > 0; k++) {
    const DAW_ARR_LANE *L = &s->lanes[k];
    if (per_lane && L->take >= 0) {
      continue;
    }
    const int r0 = per_lane ? row++ : L->row,
              r1 = per_lane ? r0 + 1 : r0 + L->h;
    const DAW_TRACK *t = daw_arr_lane_track(s->p, L);
    if (!t || L->take >= 0 || r0 >= mh) {
      continue;
    }
    const unsigned char *rgb = daw_screen_track_rgb(s, L->track);
    if (t->kind == DAW_TRACK_GROUP && !per_lane) {
      unsigned char dark[3];
      daw_screen_mix(dark, rgb, DARK, 70);
      for (int x = 0; x < mw; x++) {
        m[(size_t)r0 * (size_t)mw + (size_t)x] = tint(dark);
      }
      key = run_key(key, r0, r0 + 1, 0, mw, tint(dark));
      continue;
    }
    const uint32_t on = tint(rgb), off = tint(GREY);
    for (size_t i = 0; i < t->n_clips; i++) {
      const DAW_CLIP *c = t->clips[i];
      int b0 = (int)(c->start * mw / ticks),
          b1 = (int)((daw_clip_end(c) - 1) * mw / ticks);
      b0 = b0 < 0 ? 0 : b0;
      b1 = b1 >= mw ? mw - 1 : b1;
      key = run_key(key, r0, r1, b0, b1, c->muted ? off : on);
      for (int y = r0; y < r1 && y < mh; y++) {
        for (int x = b0; x <= b1; x++) {
          m[(size_t)y * (size_t)mw + (size_t)x] = c->muted ? off : on;
        }
      }
    }
  }
  return key ? key : 1;
}

/* the lanes' scrollbar (the timeline's last column) and the song's
 * (the master's row under the lanes), each over its miniature */
static void overviews(SCREEN *s, CTUI_COMPOSITOR *c) {
  const DAW_ARR_VIEW *v = &s->view;
  const int cols = daw_screen_time_cols(s);
  const int total = daw_arr_lanes_rows(s->lanes, s->n_lanes);
  if (total > s->lane_rows) {
    const int mw = 32;
    uint32_t *m = daw_screen_mini(s, mw, total);
    const uint64_t key = m ? lanes_map(s, m, mw, total, cols, 0) : 0;
    daw_screen_overview(s, c, s->lane_row, s->tl_col + s->tl_w, s->lane_rows, 1,
                        v->top, total, s->lane_rows, m, m ? mw : 0,
                        m ? total : 0, key);
  }
  const int first = v->zoom > 0 ? (int)(v->left / v->zoom) : 0;
  int lanes = 0;
  for (int k = 0; k < s->n_lanes; k++) {
    lanes += s->lanes[k].take < 0;
  }
  if (cols > s->tl_w && lanes) {
    const int mw = cols < 2048 ? cols : 2048;
    uint32_t *m = daw_screen_mini(s, mw, lanes);
    const uint64_t key = m ? lanes_map(s, m, mw, lanes, cols, 1) : 0;
    daw_screen_overview(s, c, s->lane_row + s->lane_rows, s->tl_col, s->tl_w, 0,
                        first, cols, s->tl_w, m, m ? mw : 0, m ? lanes : 0,
                        key);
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

/* a clip's body: rows of the daw_screen_grid (stride cells wide, grid_rows
 * high) from body0, body_rows of them (those outside the grid left out), its
 * notes as dots -- two across a cell, four down, pitches spread over
 * them -- between columns c0 and c1 */
static void clip_notes(const DAW_ARR_VIEW *v, GCELL *grid, int stride,
                       int grid_rows, int body0, int body_rows,
                       const DAW_CLIP *c, int c0, int c1, const CTUI_CELL *st) {
  const int w = c1 - c0 + 1, dots_h = body_rows * 4;
  static unsigned char bits[1 << 16];
  if (w <= 0 || w * body_rows > (int)sizeof bits) {
    return;
  }
  memset(bits, 0, (size_t)w * (size_t)body_rows);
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

/* an audio clip's body as clip_notes' is: its waveform -- each half
 * column the lowest and highest sample under it (from the peaks' level
 * that fits so many frames; its render's once made), times the clip's
 * gain and fades, as a bar of dots through the middle */
static void clip_wave(const SCREEN *s, GCELL *grid, int grid_rows, int body0,
                      int body_rows, const DAW_CLIP *c, int c0, int c1,
                      const CTUI_CELL *st) {
  const DAW_ARR_VIEW *v = &s->view;
  const int w = c1 - c0 + 1, dots_h = body_rows * 4;
  static unsigned char bits[1 << 16];
  if (w <= 0 || w * body_rows > (int)sizeof bits) {
    return;
  }
  memset(bits, 0, (size_t)w * (size_t)body_rows);
  const DAW_SAMPLE *smp = c->sample;
  const DAW_PEAKS *pk = smp->peaks;
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  const int64_t end = daw_clip_end(c);
  const int64_t cf = daw_tempo_map_frame(m, c->start);
  const int64_t n = daw_screen_clip_frames(s, c); /* its fade out's end */
  const int64_t base = daw_arr_col_tick(v, c0);
  for (int x = 0; pk && x < 2 * w; x++) {
    int64_t t0 = base + x * v->zoom / 2, t1 = base + (x + 1) * v->zoom / 2;
    t0 = t0 < c->start ? c->start : t0;
    t1 = t1 > end ? end : t1;
    if (t1 <= t0) {
      continue;
    }
    /* the frames there: its render's, else the sample's at its speed */
    float lo, hi;
    if (!daw_lane_clip_range_at(c, m, t0, t1, &lo, &hi)) {
      continue;
    }
    const float g = daw_lane_clip_gain(c, daw_tempo_map_frame(m, t0) - cf, n);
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

/* a Tonal or transposed clip's title (engine/tonal.h): its name, its mode
 * and pitch, and while its render is being made, so */
static void clip_tonal_title(const DAW_CLIP *c, const char *name, char *out,
                             size_t cap) {
  const int32_t ct = c->transpose;
  const int tonal = c->tonal && c->warp;
  char pitch[32] = "";
  if (ct && ct % 100 == 0) {
    snprintf(pitch, sizeof pitch, "%s%+d st", tonal ? " " : "",
             (int)(ct / 100));
  } else if (ct) {
    snprintf(pitch, sizeof pitch, "%s%+.2f st", tonal ? " " : "",
             (double)ct / 100.0);
  }
  snprintf(out, cap, "%.280s [%s%s%s]%s", name, tonal ? "Tonal" : "", pitch,
           c->formants && ct ? ", formants" : "",
           c->render ? "" : " (rendering)");
}

/* a take lane's clip dimmed where the track doesn't play it (d4d: the
 * comp shows on its takes) */
static void take_dim(SCREEN *s, GCELL *grid, int r0, int h,
                     const DAW_TRACK *owner, const DAW_CLIP *c, int c0,
                     int c1) {
  const DAW_ARR_VIEW *v = &s->view;
  for (int x = c0; x <= c1; x++) {
    const int64_t a = daw_arr_col_tick(v, x), b = daw_arr_col_tick(v, x + 1);
    int64_t at = a < c->start ? c->start : a;
    if (at >= b || daw_arr_take_used(s->p, owner, c, at)) {
      continue;
    }
    for (int r = 0; r < h; r++) {
      const int y = r0 + r;
      if (y >= 0 && y < s->lane_rows) {
        CTUI_CELL st = s->dim;
        st.bg = grid[y * s->tl_w + x].st.bg; /* the clip's ground kept */
        grid[y * s->tl_w + x].st = r == 0 && h >= 2 ? s->dim : st;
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
  const int rows = s->lane_rows, h = L->h;
  const CLIP_STYLE track_cs = clip_style(s, track), off_cs = muted_style(s);
  const int px = daw_screen_lanes_on(s);
  if (px) { /* the image has it: the rows left clear, a title on them */
    for (int r = 0; r < h; r++) {
      const int gr = r0 + r;
      for (int x = 0; gr >= 0 && gr < rows && x < s->tl_w; x++) {
        daw_screen_glyph(&grid[gr * s->tl_w + x], " ", &(CTUI_CELL){0});
      }
    }
    if (L->slim || t->kind == DAW_TRACK_GROUP) {
      return;
    }
  }
  if (L->slim) {
    /* inside a folded group: its clips as lines (a group's are its
     * tracks', slim under it) */
    for (size_t i = 0;
         t->kind != DAW_TRACK_GROUP && r0 >= 0 && r0 < rows && i < t->n_clips;
         i++) {
      const DAW_CLIP *c = t->clips[i];
      int c0 = daw_arr_tick_col(v, c->start);
      int c1 = daw_arr_tick_col(v, daw_clip_end(c) - 1);
      c0 = c0 < 0 ? 0 : c0;
      c1 = c1 >= s->tl_w ? s->tl_w - 1 : c1;
      for (int x = c0; x <= c1; x++) {
        daw_screen_glyph(&grid[r0 * s->tl_w + x], "━",
                         c->muted ? &off_cs.mark : &track_cs.mark);
      }
    }
    return;
  }
  DAW_CLIP *sel = track != s->track         ? NULL
                  : L->take != s->lane_take ? NULL
                  : L->take < 0             ? daw_screen_clip(s)
                                            : daw_screen_take_clip(s);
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
        const CTUI_CELL *mark = in->clips[i]->muted ? &off_cs.mark : &ks.mark;
        int c0 = daw_arr_tick_col(v, in->clips[i]->start);
        int c1 = daw_arr_tick_col(v, daw_clip_end(in->clips[i]) - 1);
        c0 = c0 < 0 ? 0 : c0;
        c1 = c1 >= s->tl_w ? s->tl_w - 1 : c1;
        for (int x = c0; x <= c1; x++) {
          daw_screen_glyph(&grid[r0 * s->tl_w + x], "▬", mark);
        }
      }
    }
    return;
  }
  for (size_t i = 0; i < t->n_clips; i++) {
    const DAW_CLIP *c = t->clips[i];
    const CLIP_STYLE cs = c->muted                 ? off_cs
                          : c->color && !t->frozen ? own_style(s, c->color)
                                                   : track_cs;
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
        CTUI_CELL bar = lit ? cs.title_sel : cs.title;
        if (px) { /* the image's header shows through */
          bar.color_mode = CTUI_COLOR_MODE_RGB_FG;
        }
        for (int x = c0; x <= c1; x++) {
          daw_screen_glyph(&grid[r0 * s->tl_w + x], " ", &bar);
        }
        /* the track's name from its start, if that's in view; a sample
         * still read behind says so (u1b) */
        char title[320];
        const char *name = c->name[0] ? c->name : t->name;
        if (c->sample && c->sample->missing) {
          snprintf(title, sizeof title, "%.300s (missing)", name);
          name = title;
        } else if (c->sample && c->sample->loading) {
          snprintf(title, sizeof title, "%.300s (loading)", name);
          name = title;
        } else if (c->muted) {
          snprintf(title, sizeof title, "%.300s (muted)", name);
          name = title;
        } else if (c->sample && daw_tonal_needs(c)) {
          clip_tonal_title(c, name, title, sizeof title);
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
    /* its SysEx (m5c) a ◆ each on the title row, over the name, in the
     * cell's own colours */
    if (h >= 2 && r0 >= 0 && r0 < rows) {
      for (size_t k = 0; k < c->n_sysex; k++) {
        const int64_t tick = c->sysex[k].tick;
        const int x = tick >= 0 && tick < c->length
                          ? daw_arr_tick_col(v, c->start + tick)
                          : -1;
        if (x >= c0 && x <= c1) {
          GCELL *g = &grid[r0 * s->tl_w + x];
          snprintf(g->g, sizeof g->g, "%s", "◆");
        }
      }
    }
    if (px) {
      continue;
    }
    if (c->sample) {
      clip_wave(s, grid, rows, body0, body_rows, c, c0, c1,
                lit ? &cs.body_sel : &cs.body);
    } else {
      clip_notes(v, grid, s->tl_w, rows, body0, body_rows, c, c0, c1,
                 lit ? &cs.body_sel : &cs.body);
    }
    if (L->take >= 0 && !lit) {
      take_dim(s, grid, r0, h, s->p->tracks[track], c, c0, c1);
    }
  }
}

/* track i's colour as a cell's ink (a header's tab, a strip's) */
CTUI_CELL daw_screen_track_ink(const SCREEN *s, int i) {
  if (!s->look_on) {
    return (CTUI_CELL){.fg = daw_screen_track_ansi(s, i)};
  }
  CTUI_CELL c = daw_screen_rgb(daw_screen_track_rgb(s, i),
                               (const unsigned char[3]){0, 0, 0}, 0);
  c.color_mode = CTUI_COLOR_MODE_RGB_FG;
  return c;
}

static void rgb_of(uint8_t out[3], const unsigned char *r) {
  memcpy(out, r, 3);
}

void daw_screen_clip_ink(void *user, const DAW_CLIP *c, int selected,
                         DAW_LANE_INK *out) {
  const CLIP_STYLE cs = own_style(user, c->color);
  rgb_of(out->head, selected ? &cs.title_sel.bg_r : &cs.title.bg_r);
  rgb_of(out->body, selected ? &cs.body_sel.bg_r : &cs.body.bg_r);
  rgb_of(out->ink, selected ? &cs.body_sel.fg_r : &cs.body.fg_r);
}

void daw_screen_lane_inks(const SCREEN *s, int track, DAW_LANE_INK *ink,
                          DAW_LANE_INK *sel, DAW_LANE_INK *muted) {
  const CLIP_STYLE cs = clip_style(s, track), off = muted_style(s);
  rgb_of(ink->head, &cs.title.bg_r);
  rgb_of(ink->body, &cs.body.bg_r);
  rgb_of(ink->ink, &cs.body.fg_r);
  rgb_of(sel->head, &cs.title_sel.bg_r);
  rgb_of(sel->body, &cs.body_sel.bg_r);
  rgb_of(sel->ink, &cs.body_sel.fg_r);
  rgb_of(muted->head, &off.title.bg_r);
  rgb_of(muted->body, &off.body.bg_r);
  rgb_of(muted->ink, &off.body.fg_r);
}

/* its colour's tab down the left of a header's rows (FL's, Ableton's) */
static void tab(SCREEN *s, CTUI_COMPOSITOR *c, int row, int h, int col, int i) {
  const CTUI_CELL ink = daw_screen_track_ink(s, i);
  for (int r = 0; r < h; r++) {
    if (row + r >= s->lane_row && row + r < s->lane_row + s->lane_rows) {
      daw_screen_put(s, c, row + r, col, "▌", &ink);
    }
  }
}

static void header(SCREEN *s, CTUI_COMPOSITOR *c, int row, int lane_k) {
  const int x = daw_screen_left(s);
  const int i = s->lanes[lane_k].track;
  const DAW_TRACK *t = s->p->tracks[i];
  const int take = s->lanes[lane_k].take;
  const int sel = take >= 0 ? i == s->track && take == s->lane_take
                            : (i == s->track && s->lane_take < 0) ||
                                  ((s->anchor >= 0 || s->picks) &&
                                   daw_screen_track_selected(s, i));
  const CTUI_CELL *st = sel ? &s->sel : &s->text;
  if (s->lanes[lane_k].slim) {
    /* a folded group's track: its name, dim, and a mute or solo on */
    if (row < s->lane_row || row >= s->lane_row + s->lane_rows) {
      return;
    }
    if (sel) {
      daw_screen_fill(s, c, row, x, TRACKS_W, " ", st);
    }
    const int ind = s->lanes[lane_k].depth * 2;
    tab(s, c, row, 1, x + ind, i);
    char label[128], name[144];
    daw_mix_label(s->p, i, label, sizeof label);
    snprintf(name, sizeof name, "%s%s",
             t->kind == DAW_TRACK_GROUP ? (t->folded ? "▸ " : "▾ ") : "",
             label);
    daw_screen_put_cut(s, c, row, x + 1 + ind, name, TRACKS_W - 6 - ind,
                       sel ? st : &s->dim);
    if (t->chain.mixer.mute) {
      daw_screen_put(s, c, row, x + TRACKS_W - 4, "M", &s->accent);
    }
    if (t->chain.mixer.solo) {
      daw_screen_put(s, c, row, x + TRACKS_W - 2, "S", &s->accent);
    }
    return;
  }
  if (take >= 0) {
    /* a take lane: its name under the track's, a rule before it */
    for (int r = 0; r < s->lanes[lane_k].h; r++) {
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
  for (int r = 0; r < s->lanes[lane_k].h; r++) {
    const int y = row + r;
    if (y >= s->lane_row && y < s->lane_row + s->lane_rows && sel) {
      daw_screen_fill(s, c, y, x, TRACKS_W, " ", st);
    }
  }
  tab(s, c, row, s->lanes[lane_k].h, x + s->lanes[lane_k].depth * 2, i);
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
  if (s->auto_mode && s->lanes[lane_k].h > 1 &&
      row + 1 < s->lane_row + s->lane_rows) {
    /* automation (d5c): the lane shown and its value in the input's place */
    daw_screen_auto_header(s, c, row + 1, x + 1 + ind, TRACKS_W - 2 - ind, i,
                           st);
  } else if ((t->kind == DAW_TRACK_MIDI || t->kind == DAW_TRACK_AUDIO) &&
             s->lanes[lane_k].h > 1 && row + 1 < s->lane_row + s->lane_rows) {
    daw_screen_input_row(s, c, row + 1, x + 1 + ind, TRACKS_W - 2 - ind, t, st);
  } else if (t->kind == DAW_TRACK_RETURN && s->lanes[lane_k].h > 1 &&
             row + 1 < s->lane_row + s->lane_rows) {
    /* a return's output in the input's place */
    char out[160];
    daw_mix_out_label(s->p, i, out, sizeof out);
    daw_screen_put_cut(s, c, row + 1, x + 1 + ind, out, TRACKS_W - 2 - ind,
                       daw_track_up(s->p, i) >= 0 ? st : &s->dim);
  }
  daw_screen_toggle(s, c, row, x + TRACKS_W - 4, "M", t->chain.mixer.mute,
                    t->chain.mixer.mute ? &s->accent : (sel ? st : &s->dim));
  daw_screen_toggle(s, c, row, x + TRACKS_W - 2, "S", t->chain.mixer.solo,
                    t->chain.mixer.solo ? &s->accent : (sel ? st : &s->dim));
}

/* --- groups ------------------------------------------------------------- */

/* the rows (from the lanes' top) of what's inside group lane k, [*r0,
 * *r1): 0 when it holds nothing */
static int group_span(const SCREEN *s, int k, int *r0, int *r1) {
  const DAW_ARR_LANE *L = &s->lanes[k];
  int e = k + 1;
  while (e < s->n_lanes && s->lanes[e].depth > L->depth) {
    e++;
  }
  if (e == k + 1) {
    return 0;
  }
  *r0 = L->row + L->h;
  *r1 = s->lanes[e - 1].row + s->lanes[e - 1].h;
  return 1;
}

/* rows [r0, r1) from the lanes' top as one box (CTUI_LOOK_BOX_*) over
 * cols cells from col, under the text at level's z (higher over lower: a
 * group's well over its panel, a nested group over the well it's in):
 * the rows in view put. 0 when the look isn't drawn here. */
static int well(SCREEN *s, int box, uint32_t fill, int r0, int r1, int col,
                int cols, int level) {
  const int z = CTUI_DRAWN_UNDER_Z - 32 + (level < 32 ? level : 32);
  const int top = s->view.top;
  for (int r = r0; r < r1; r++) {
    const int y = r - top;
    if (y < 0 || y >= s->lane_rows) {
      continue;
    }
    CTUI_LOOK_CONTROL ctl = ctui_look_box_row(box, cols, r - r0, r1 - r0, 0, 0);
    ctl.fill = fill;
    /* edges along the cells' outer sides: the text inside them */
    ctl.place |= CTUI_LOOK_BOX_FLUSH | CTUI_LOOK_BOX_FLUSH_X;
    if (!daw_screen_under(s, s->lane_row + y, col, &ctl, cols, z)) {
      return 0;
    }
  }
  return 1;
}

static uint32_t role_tint(const SCREEN *s, int role) {
  const unsigned char *c = s->look.color[role];
  return CTUI_LOOK_CTL_TINT | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
}

/* a group seen as one: in the look (kitty) its header a raised bar and
 * what's inside it a sunken well under it, down the headers and across
 * the lanes, nested ones inside; as text a guide down its tracks' headers
 * from its fold mark */
static void groups(SCREEN *s, CTUI_COMPOSITOR *c) {
  const int x = daw_screen_left(s);
  const int drawn = daw_screen_look_drawn(s);
  for (int k = 0; k < s->n_lanes; k++) {
    const DAW_ARR_LANE *L = &s->lanes[k];
    const DAW_TRACK *t = s->p->tracks[L->track];
    int r0, r1;
    if (t->kind != DAW_TRACK_GROUP || L->take >= 0 || L->slim ||
        !group_span(s, k, &r0, &r1)) {
      continue;
    }
    const int col = x + 2 * L->depth, cols = TRACKS_W - 2 * L->depth;
    const uint32_t face = role_tint(s, CTUI_LOOK_FACE);
    const uint32_t groove = role_tint(s, CTUI_LOOK_GROOVE);
    const int lv = 2 * L->depth, end = L->row + L->h;
    /* a raised panel, its header on top and a strip down the left, the
     * well inside it; across the lanes the header's band over the well */
    if (drawn &&
        well(s, CTUI_LOOK_BOX_OUTSET, face, L->row, r1, col, cols, lv) &&
        well(s, CTUI_LOOK_BOX_INSET, groove, r0, r1, col + 1, cols - 1,
             lv + 1) &&
        well(s, CTUI_LOOK_BOX_OUTSET, face, L->row, end, s->tl_col, s->tl_w,
             lv) &&
        well(s, CTUI_LOOK_BOX_INSET, groove, r0, r1, s->tl_col, s->tl_w,
             lv + 1)) {
      continue;
    }
    for (int r = r0; r < r1; r++) {
      const int y = s->lane_row + r - s->view.top;
      if (y >= s->lane_row && y < s->lane_row + s->lane_rows) {
        daw_screen_put(s, c, y, col + 1, r == r1 - 1 ? "╰" : "│", &s->frame);
      }
    }
  }
}

/* the ruler: the bars, the loop lit, the playhead; its header the part's
 * name (lit while it has the keys) and the grid */
static void ruler(SCREEN *s, CTUI_COMPOSITOR *c, int64_t play) {
  const DAW_ARR_VIEW *v = &s->view;
  const int x = daw_screen_left(s), row = s->ruler_row;
  daw_screen_put(s, c, row, x + 1, "Arrangement",
                 s->pane == PANE_ARRANGE ? &s->accent : &s->dim);
  char gname[32];
  daw_arr_grid_name(daw_screen_grid(s), gname, sizeof gname);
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
    char label[48] = "";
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

/* where a dragged header would land: a line over the headers */
void daw_screen_track_drop_view(SCREEN *s, CTUI_COMPOSITOR *c) {
  const int row = s->tmove.row;
  if (!s->tmove.on || !s->tmove.moved || row < s->lane_row ||
      row > s->lane_row + s->lane_rows) {
    return;
  }
  const int y = row - (row == s->lane_row + s->lane_rows);
  for (int x = 0; x < TRACKS_W - 1; x++) {
    daw_screen_put(s, c, y, daw_screen_left(s) + x, "━", &s->accent);
  }
}

void daw_screen_arranger_view(SCREEN *s, CTUI_COMPOSITOR *c) {
  daw_screen_glide_step(s, c);
  daw_screen_glide_begin(s); /* moving: the view as drawn, a row and a
                              * column more (their layers' spills) */
  const DAW_ARR_VIEW *v = &s->view;
  const int64_t play = daw_tempo_map_tick(&s->p->tempo, s->st.frame);
  ruler(s, c, play);
  daw_screen_tempo_lane_view(s, c, play);
  const int rows = s->lane_rows, w = s->tl_w;
  const DAW_ARR_GRID step = daw_screen_grid(s);
  GCELL *grid =
      rows > 0 && w > 0 ? calloc((size_t)rows * (size_t)w, sizeof *grid) : NULL;
  if (!grid) {
    daw_screen_glide_end(s);
    return;
  }
  uint8_t lines[1024] = {0};
  daw_screen_grid_lines(s, v, step, w < 1024 ? w : 1024, lines);
  const CTUI_CELL fine = daw_screen_fine_line(s);
  for (int x = 0; x < w; x++) { /* a row, then copies of it */
    const int l = x < 1024 ? lines[x] : 0;
    daw_screen_glyph(&grid[x], l == 2 ? "┊" : (l ? "╎" : " "),
                     l == 1 ? &fine : &s->frame);
  }
  for (int r = 1; r < rows; r++) {
    memcpy(&grid[r * w], grid, (size_t)w * sizeof *grid);
  }
  groups(s, c); /* first: a selected header's bar over a guide */
  for (int k = 0; k < s->n_lanes; k++) {
    const int r0 = s->lanes[k].row - v->top;
    if (r0 + s->lanes[k].h <= 0 || r0 >= rows) {
      continue;
    }
    lane(s, grid, r0, &s->lanes[k]);
    daw_screen_auto_lane(s, grid, r0, &s->lanes[k]);
    header(s, c, s->lane_row + r0, k);
  }
  const int px = daw_screen_lanes_on(s);
  /* a clip dragged: where it would land; a range comped */
  if (!px && s->cd.on && s->cd.moved) {
    const int k =
        s->cd.take >= 0
            ? daw_arr_lane_find(s->lanes, s->n_lanes, s->cd.track, s->cd.take)
            : daw_arr_lane_of(s->lanes, s->n_lanes, s->cd.to_track);
    int c0 = daw_arr_tick_col(v, s->cd.to_start);
    int c1 = daw_arr_tick_col(v, s->cd.to_end - 1);
    c0 = c0 < 0 ? 0 : c0;
    c1 = c1 >= w ? w - 1 : c1;
    for (int r = 0; k >= 0 && r < s->lanes[k].h; r++) {
      const int y = s->lanes[k].row - v->top + r;
      for (int x = c0; y >= 0 && y < rows && x <= c1; x++) {
        grid[y * w + x].st = s->sel;
      }
    }
  }
  if (!px) {
    daw_screen_range_lanes(s, grid, rows);
  }
  /* a take being recorded: its tracks' lanes red from where the pass
   * began to the playhead, a title row over them */
  if (!px && s->st.recording) {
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
      for (int r = 0; r < s->lanes[k].h; r++) {
        const int y = s->lanes[k].row - v->top + r;
        const int top = r == 0 && s->lanes[k].h >= 2;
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
  if (!px && ks >= 0 && cc >= 0 && cc < w) {
    for (int r = 0; r < s->lanes[ks].h; r++) {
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
      } else if (!strcmp(g->g, "◆")) {
        g->st = s->accent; /* a clip's SysEx under it, in its colour */
      }
    }
  }
  /* the playhead down the lanes while it plays, over what's there */
  const int ph = daw_arr_tick_col(v, play);
  if (!px && s->st.playing && ph >= 0 && ph < w) {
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
  daw_screen_glide_end(s);
  daw_screen_glide_layers(s, c);
  /* more lanes above or below, more song left or right: the scrollbars
   * over their overviews */
  overviews(s, c);
  daw_screen_arranger_plus(s, c);
  const int mrow = s->lane_row + s->lane_rows;
  daw_screen_put(s, c, mrow, daw_screen_left(s) + 1, "Master", &s->dim);
  daw_screen_meter(s, c, mrow, daw_screen_left(s) + TRACKS_W - 11,
                   daw_engine_meter(s->e, 0));
  daw_screen_track_drop_view(s, c);
}
