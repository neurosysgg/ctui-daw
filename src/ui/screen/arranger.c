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
#include "ui/palette.h"

static const int ANSI[] = {CTUI_COLOR_YELLOW,  CTUI_COLOR_GREEN,
                           CTUI_COLOR_CYAN,    CTUI_COLOR_BLUE,
                           CTUI_COLOR_MAGENTA, CTUI_COLOR_RED};

/* --- styles ------------------------------------------------------------- */

CTUI_CELL daw_screen_rgb(const unsigned char fg[3], const unsigned char bg[3],
                         unsigned attr) {
  CTUI_CELL style = {0};
  style.color_mode = CTUI_COLOR_MODE_RGB;
  style.fg_r = fg[0];
  style.fg_g = fg[1];
  style.fg_b = fg[2];
  style.bg_r = bg[0];
  style.bg_g = bg[1];
  style.bg_b = bg[2];
  style.attr = (unsigned char)attr;

  return style;
}

void daw_screen_mix(unsigned char out[3], const unsigned char color_a[3],
                    const unsigned char color_b[3], int pct_b) {
  for (int i = 0; i < 3; i++) {
    out[i] = (unsigned char)((color_a[i] * (100 - pct_b) + color_b[i] * pct_b) /
                             100);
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
const unsigned char *daw_screen_track_rgb(const SCREEN *screen, int i) {
  static unsigned char ring[4][3];
  static int at;
  const uint32_t own = i >= 0 && (size_t)i < screen->p->n_tracks
                           ? daw_track_color(screen->p, (size_t)i)
                           : 0;

  if (!own) {
    /* a clip's colour by its track (Ableton gives tracks theirs) */
    return daw_ui_palette.track[(size_t)(i < 0 ? 0 : i) % DAW_PAL_TRACKS];
  }

  unsigned char *out = ring[at++ & 3];
  out[0] = (unsigned char)(own >> 16);
  out[1] = (unsigned char)(own >> 8);
  out[2] = (unsigned char)own;

  return out;
}

/* ... without a look: the ANSI colour nearest its hue (grey: white) */
static int ansi_of(uint32_t own) {
  const int red = (int)(own >> 16 & 0xff);
  const int green = (int)(own >> 8 & 0xff);
  const int blue = (int)(own & 0xff);
  const int hi =
      red > green ? (red > blue ? red : blue) : (green > blue ? green : blue);
  const int lo =
      red < green ? (red < blue ? red : blue) : (green < blue ? green : blue);

  if (hi - lo < 40) {
    return CTUI_COLOR_WHITE;
  }

  /* each channel on when it's near the strongest: red + green yellow, ... */
  const int on = (red * 2 > hi + lo) | (green * 2 > hi + lo) << 1 |
                 (blue * 2 > hi + lo) << 2;
  static const int BY[8] = {
      CTUI_COLOR_WHITE, CTUI_COLOR_RED,     CTUI_COLOR_GREEN, CTUI_COLOR_YELLOW,
      CTUI_COLOR_BLUE,  CTUI_COLOR_MAGENTA, CTUI_COLOR_CYAN,  CTUI_COLOR_WHITE};
  return BY[on];
}

int daw_screen_track_ansi(const SCREEN *screen, int i) {
  const uint32_t own = i >= 0 && (size_t)i < screen->p->n_tracks
                           ? daw_track_color(screen->p, (size_t)i)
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

/* the clips' cells in a colour: col with a look, c without */
static CLIP_STYLE style_in(const SCREEN *screen, const unsigned char *col,
                           int c) {
  CLIP_STYLE clip_style;
  if (!screen->look_on) {
    clip_style.title = (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = c};
    clip_style.body = (CTUI_CELL){.fg = c, .bg = CTUI_COLOR_BLACK};
    clip_style.title_sel =
        (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = CTUI_COLOR_WHITE};
    clip_style.body_sel = (CTUI_CELL){.fg = CTUI_COLOR_WHITE, .bg = c};
    clip_style.mark = (CTUI_CELL){.fg = c};

    return clip_style;
  }

  unsigned char BLACK[3];
  daw_ui_pal((const unsigned char[3]){0x10, 0x10, 0x14}, BLACK);
  unsigned char WHITE[3];
  daw_ui_pal((const unsigned char[3]){0xf4, 0xf4, 0xf4}, WHITE);
  unsigned char dark[3];
  unsigned char lit[3];
  unsigned char lit_dark[3];

  daw_screen_mix(dark, col, BLACK, 72);
  daw_screen_mix(lit, col, WHITE, 55);
  daw_screen_mix(lit_dark, col, BLACK, 45);
  clip_style.title = daw_screen_rgb(BLACK, col, 0);
  clip_style.body = daw_screen_rgb(col, dark, 0);
  clip_style.title_sel = daw_screen_rgb(BLACK, lit, CTUI_ATTR_BOLD);
  clip_style.body_sel = daw_screen_rgb(lit, lit_dark, 0);
  clip_style.mark = daw_screen_rgb(col, BLACK, 0);
  clip_style.mark.color_mode = CTUI_COLOR_MODE_RGB_FG;

  return clip_style;
}

static CLIP_STYLE clip_style(const SCREEN *screen, int i) {
  const int ice =
      i >= 0 && (size_t)i < screen->p->n_tracks && screen->p->tracks[i]->frozen;
  return style_in(screen,
                  ice ? daw_ui_pal_get(DAW_PAL_FROZEN)
                      : daw_screen_track_rgb(screen, i),
                  ice ? CTUI_COLOR_CYAN : daw_screen_track_ansi(screen, i));
}

/* a clip with a colour of its own */
static CLIP_STYLE own_style(const SCREEN *screen, uint32_t color) {
  const unsigned char rgb[3] = {(unsigned char)(color >> 16),
                                (unsigned char)(color >> 8),
                                (unsigned char)color};
  return style_in(screen, rgb, ansi_of(color));
}

/* a muted clip's (Ableton greys a deactivated one) */
static CLIP_STYLE muted_style(const SCREEN *screen) {
  unsigned char GREY[3];
  daw_ui_pal((const unsigned char[3]){0x6c, 0x6c, 0x74}, GREY);
  CLIP_STYLE the_clip_style = clip_style(screen, 0);

  if (!screen->look_on) {
    the_clip_style.title =
        (CTUI_CELL){.fg = CTUI_COLOR_BLACK, .bg = CTUI_COLOR_WHITE};
    the_clip_style.body =
        (CTUI_CELL){.fg = CTUI_COLOR_WHITE, .bg = CTUI_COLOR_BLACK};
    the_clip_style.mark = (CTUI_CELL){.fg = CTUI_COLOR_WHITE};

    return the_clip_style;
  }

  unsigned char BLACK[3];
  daw_ui_pal((const unsigned char[3]){0x10, 0x10, 0x14}, BLACK);
  unsigned char dark[3];

  daw_screen_mix(dark, GREY, BLACK, 72);
  the_clip_style.title = daw_screen_rgb(BLACK, GREY, 0);
  the_clip_style.body = daw_screen_rgb(GREY, dark, 0);
  the_clip_style.mark = daw_screen_rgb(GREY, BLACK, 0);
  the_clip_style.mark.color_mode = CTUI_COLOR_MODE_RGB_FG;

  return the_clip_style;
}

/* --- the model's side --------------------------------------------------- */

DAW_TRACK *daw_screen_sel_take(SCREEN *screen);

DAW_CLIP *daw_screen_clip(SCREEN *screen) {
  DAW_TRACK *track = screen->lane_take < 0 ? daw_screen_track(screen) : NULL;
  int at = track ? daw_arr_clip_at(track, screen->cursor) : -1;
  return at >= 0 ? track->clips[at] : NULL;
}

DAW_ARR_GRID daw_screen_grid(const SCREEN *screen) {
  return daw_arr_grid(screen->p, &screen->view);
}

/* the lines a view's lanes show (arrange.h's: 2 a bar, 1 the grid's) --
 * the grid's only while they're two columns apart, the bars only while
 * they are (else the ruler's numbered ones) */
void daw_screen_grid_lines(SCREEN *screen, const DAW_ARR_VIEW *view,
                           DAW_ARR_GRID grid, int cols, uint8_t *lines) {
  if (daw_arr_bar_ticks(screen->p, view->left) < 2 * view->zoom) {
    char dummy[4096];
    daw_arr_ruler(screen->p, view, cols, dummy, sizeof dummy, lines);

    for (int x = 0; x < cols; x++) {
      lines[x] = lines[x] ? 2 : 0;
    }

    return;
  }

  daw_arr_grid_lines(screen->p, view, grid, cols, lines);
  if (daw_arr_grid_len(screen->p, grid, view->left) < 2 * view->zoom) {
    for (int x = 0; x < cols; x++) {
      lines[x] = lines[x] == 2 ? 2 : 0;
    }
  }
}

/* the grid's lines between the bars': fainter than the frame */
CTUI_CELL daw_screen_fine_line(const SCREEN *screen) {
  if (!screen->look_on) {
    return screen->frame;
  }

  CTUI_CELL style = screen->frame;
  style.color_mode = CTUI_COLOR_MODE_RGB_FG;
  style.fg_r = style.fg_g = 0x3c;
  style.fg_b = 0x46;
  style.attr = 0;

  return style;
}

/* every selected track's flag down: one track selected, screen->track */
void daw_screen_tracks_one(SCREEN *screen) {
  screen->anchor = -1;
  if (screen->picks) {
    screen->picks = 0;
    for (size_t i = 0; i < screen->p->n_tracks; i++) {
      screen->p->tracks[i]->picked = 0;
    }
  }
}

int daw_screen_track_selected(const SCREEN *screen, int i) {
  if (i < 0 || (size_t)i >= screen->p->n_tracks) {
    return 0;
  }

  if (screen->picks) {
    return screen->p->tracks[i]->picked;
  }

  int first;
  int last;
  daw_screen_arr_range(screen, &first, &last);

  return i >= first && i <= last;
}

/* a run selected (anchor..track) as tracks picked one by one: the cursor
 * can move inside it then without the run following */
static void runs_picked(SCREEN *screen) {
  if (!screen->picks) {
    /* taken before: with picks, they're what's selected */
    int first;
    int last;
    daw_screen_arr_range(screen, &first, &last);

    for (int k = 0; k < (int)screen->p->n_tracks; k++) {
      const int on = k >= first && k <= last;
      screen->p->tracks[k]->picked = (uint8_t)on;
      screen->picks += on;
    }

    screen->anchor = -1;
  }
}

void daw_screen_track_cursor(SCREEN *screen, int i) {
  if (daw_screen_track_selected(screen, i)) {
    if (i != screen->track) {
      runs_picked(screen);
    }
  }

  else {
    daw_screen_tracks_one(
        screen); /* outside the tracks selected: this one alone */
  }

  daw_screen_select_track(screen, i);
}

/* ctrl+click: i in or out of the selection, what was selected kept */
void daw_screen_track_pick(SCREEN *screen, int i) {
  runs_picked(screen);
  DAW_TRACK *track = screen->p->tracks[i];

  if (track->picked && screen->picks == 1) {
    return; /* the last one stays */
  }

  track->picked = !track->picked;
  screen->picks += track->picked ? 1 : -1;
  int to = i;

  for (size_t k = 0; !track->picked && k < screen->p->n_tracks; k++) {
    if (screen->p->tracks[k]->picked) {
      to = (int)k; /* the one gone had the cursor: the first left */
      break;
    }
  }

  daw_screen_select_track(screen, to);
  screen->lane_take = -1;
}

/* shift or alt + click: the run from where the selection began to i */
void daw_screen_track_extend(SCREEN *screen, int i) {
  const int from = screen->anchor >= 0 ? screen->anchor : screen->track;
  daw_screen_tracks_one(screen);
  screen->anchor = from;
  daw_screen_select_track(screen, i);
  screen->lane_take = -1;
}

/* the tracks selected, first..last: with tracks picked one by one the
 * ones between needn't be (daw_screen_track_selected) */
void daw_screen_arr_range(const SCREEN *screen, int *first, int *last) {
  if (screen->picks) {
    *first = *last = -1;
    for (int i = 0; i < (int)screen->p->n_tracks; i++) {
      if (screen->p->tracks[i]->picked) {
        *first = *first < 0 ? i : *first;
        *last = i;
      }
    }

    if (*first >= 0) {
      return;
    }
  }

  int anchor = screen->anchor >= 0 && screen->anchor < (int)screen->p->n_tracks
                   ? screen->anchor
                   : screen->track;
  *first = anchor < screen->track ? anchor : screen->track;
  *last = anchor < screen->track ? screen->track : anchor;
}

/* the take lane selected, NULL on the track's own (or one gone) */
DAW_TRACK *daw_screen_sel_take(SCREEN *screen) {
  DAW_TRACK *track = daw_screen_track(screen);
  return track && screen->lane_take >= 0 &&
                 (size_t)screen->lane_take < track->n_takes &&
                 track->takes_shown
             ? track->takes[screen->lane_take]
             : NULL;
}

/* the take clip at the cursor on the take lane selected, NULL none */
DAW_CLIP *daw_screen_take_clip(SCREEN *screen) {
  DAW_TRACK *track = daw_screen_sel_take(screen);
  const int at = track ? daw_arr_clip_at(track, screen->cursor) : -1;
  return at >= 0 ? track->clips[at] : NULL;
}

static int enlarged(const SCREEN *screen) {
  return screen->p->lane_zoom ? screen->track : -1;
}

void daw_screen_lanes_make(SCREEN *screen) {
  screen->n_lanes =
      daw_arr_lanes(screen->p, screen->view.lane_h, enlarged(screen),
                    screen->lanes, DAW_SCREEN_LANES);
}

/* another track enlarged: the selected one stays where it is on the screen
 * -- it was clicked there, a drag may be starting from it */
static void zoom_moved(SCREEN *screen) {
  const int to = enlarged(screen);
  const int was = screen->zoomed - 1;

  if (to == was) {
    return;
  }

  screen->zoomed = to + 1;
  static DAW_ARR_LANE old[DAW_SCREEN_LANES];
  const int count =
      daw_arr_lanes(screen->p, screen->view.lane_h, was, old, DAW_SCREEN_LANES);
  const int a = daw_arr_lane_find(old, count, screen->track, screen->lane_take);
  const int b = daw_arr_lane_find(screen->lanes, screen->n_lanes, screen->track,
                                  screen->lane_take);

  if (a >= 0 && b >= 0) {
    screen->view.top += screen->lanes[b].row - old[a].row;
    screen->view.top = screen->view.top < 0 ? 0 : screen->view.top;
  }
}

void daw_screen_arranger_layout(SCREEN *screen) {
  DAW_ARR_VIEW *view = &screen->view;
  daw_screen_lanes_make(screen);
  zoom_moved(screen);

  if (screen->p->n_tracks && daw_arr_hidden(screen->p, screen->track)) {
    daw_screen_select_track(screen, daw_arr_shown(screen->p, screen->track));
  }

  if (!daw_screen_sel_take(screen)) {
    screen->lane_take = -1; /* gone, or folded away */
  }

  const int total = daw_arr_lanes_rows(screen->lanes, screen->n_lanes);
  /* the selected lane in view after a key moved it */
  const int found_at = daw_arr_lane_find(screen->lanes, screen->n_lanes,
                                         screen->track, screen->lane_take);

  if (screen->reveal && found_at >= 0 && screen->lane_rows > 0) {
    const int row = screen->lanes[found_at].row;
    if (row < view->top) {
      view->top = row;
    }

    else if (row + screen->lanes[found_at].h > view->top + screen->lane_rows) {
      view->top = row + screen->lanes[found_at].h - screen->lane_rows;
    }

    daw_arr_reveal(view, screen->cursor, screen->tl_w, 4);
  }

  screen->reveal = 0;
  /* the notes shown follow the cursor onto another clip */
  DAW_CLIP *at = daw_screen_clip(screen);

  if (screen->detail == DETAIL_CLIP && screen->pane == PANE_ARRANGE && at &&
      at != screen->roll_clip) {
    daw_screen_roll_open(screen, at);
    screen->pane = PANE_ARRANGE;
  }

  const int most = total - screen->lane_rows;
  view->top = view->top > most ? most : view->top;
  view->top = view->top < 0 ? 0 : view->top;

  if ((screen->wheel.rows > 0 && view->top >= most) ||
      (screen->wheel.rows < 0 && view->top <= 0)) {
    screen->wheel.rows = 0; /* no rest past either end */
  }

  if (screen->follow && screen->st.playing) {
    daw_arr_follow(view,
                   daw_tempo_map_tick(&screen->p->tempo, screen->st.frame),
                   screen->tl_w);
  }
}

/* --- the overviews ------------------------------------------------------ */

/* how far the song goes, in the timeline's columns: its last clip's end
 * or the view's right edge, whichever's later */
int daw_screen_time_cols(const SCREEN *screen) {
  const DAW_ARR_VIEW *view = &screen->view;
  int64_t end = view->left + (int64_t)screen->tl_w * view->zoom;

  for (size_t i = 0; i < screen->p->n_tracks; i++) {
    const DAW_TRACK *track = screen->p->tracks[i];
    for (size_t k = 0; k < track->n_clips; k++) {
      end = daw_clip_end(track->clips[k]) > end ? daw_clip_end(track->clips[k])
                                                : end;
    }
  }

  const int64_t cols = view->zoom > 0 ? (end + view->zoom - 1) / view->zoom : 0;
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
static uint64_t run_key(uint64_t idx, int a, int b, int c, int dir,
                        uint32_t ink) {
  const uint64_t frames[3] = {(uint64_t)(uint32_t)a << 32 | (uint32_t)b,
                              (uint64_t)(uint32_t)c << 32 | (uint32_t)dir, ink};
  for (int i = 0; i < 3; i++) {
    idx = (idx ^ frames[i]) * 0x100000001b3ull;
  }

  return idx;
}

static uint64_t lanes_map(SCREEN *screen, uint32_t *count, int map_w, int map_h,
                          int cols, int per_lane) {
  const unsigned char *DARK = daw_ui_pal_get(DAW_PAL_DARK);
  const unsigned char *GREY = daw_ui_pal_get(DAW_PAL_GREY);
  const int64_t ticks = (int64_t)cols * screen->view.zoom;
  int row = 0;
  uint64_t key = run_key(DAW_FNV_BASIS, map_w, map_h, cols, per_lane, 0);

  for (int k = 0; k < screen->n_lanes && ticks > 0; k++) {
    const DAW_ARR_LANE *lane = &screen->lanes[k];
    if (per_lane && lane->take >= 0) {
      continue;
    }

    const int row0 = per_lane ? row++ : lane->row;
    const int row1 = per_lane ? row0 + 1 : row0 + lane->h;
    const DAW_TRACK *track = daw_arr_lane_track(screen->p, lane);

    if (!track || lane->take >= 0 || row0 >= map_h) {
      continue;
    }

    const unsigned char *rgb = daw_screen_track_rgb(screen, lane->track);
    if (track->kind == DAW_TRACK_GROUP && !per_lane) {
      unsigned char dark[3];
      daw_screen_mix(dark, rgb, DARK, 70);

      for (int x = 0; x < map_w; x++) {
        count[(size_t)row0 * (size_t)map_w + (size_t)x] = tint(dark);
      }

      key = run_key(key, row0, row0 + 1, 0, map_w, tint(dark));
      continue;
    }

    const uint32_t on = tint(rgb);
    const uint32_t off = tint(GREY);

    for (size_t i = 0; i < track->n_clips; i++) {
      const DAW_CLIP *clip = track->clips[i];
      int b0 = (int)(clip->start * map_w / ticks);
      int b1 = (int)((daw_clip_end(clip) - 1) * map_w / ticks);

      b0 = b0 < 0 ? 0 : b0;
      b1 = b1 >= map_w ? map_w - 1 : b1;
      key = run_key(key, row0, row1, b0, b1, clip->muted ? off : on);

      for (int y = row0; y < row1 && y < map_h; y++) {
        for (int x = b0; x <= b1; x++) {
          count[(size_t)y * (size_t)map_w + (size_t)x] = clip->muted ? off : on;
        }
      }
    }
  }

  return key ? key : 1;
}

/* the lanes' scrollbar (the timeline's last column) and the song's
 * (the master's row under the lanes), each over its miniature */
static void overviews(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  const DAW_ARR_VIEW *view = &screen->view;
  const int cols = daw_screen_time_cols(screen);
  const int total = daw_arr_lanes_rows(screen->lanes, screen->n_lanes);

  if (total > screen->lane_rows) {
    const int map_w = 32;
    uint32_t *len = daw_screen_mini(screen, map_w, total);
    const uint64_t key =
        len ? lanes_map(screen, len, map_w, total, cols, 0) : 0;

    daw_screen_overview(screen, comp, screen->lane_row,
                        screen->tl_col + screen->tl_w, screen->lane_rows, 1,
                        view->top, total, screen->lane_rows, len,
                        len ? map_w : 0, len ? total : 0, key);
  }

  const int first = view->zoom > 0 ? (int)(view->left / view->zoom) : 0;
  int lanes = 0;

  for (int k = 0; k < screen->n_lanes; k++) {
    lanes += screen->lanes[k].take < 0;
  }

  if (cols > screen->tl_w && lanes) {
    const int map_w = cols < 2048 ? cols : 2048;
    uint32_t *len = daw_screen_mini(screen, map_w, lanes);
    const uint64_t key =
        len ? lanes_map(screen, len, map_w, lanes, cols, 1) : 0;

    daw_screen_overview(screen, comp, screen->lane_row + screen->lane_rows,
                        screen->tl_col, screen->tl_w, 0, first, cols,
                        screen->tl_w, len, len ? map_w : 0, len ? lanes : 0,
                        key);
  }
}

/* --- drawing ------------------------------------------------------------ */

/* a braille field (w cells by body_rows) onto the grid at column `col0`, row
 * body0 (rows outside the grid left out) */
static void put_dots(GCELL *grid, int stride, int grid_rows, int body0,
                     int body_rows, int col0, int w, const unsigned char *bits,
                     const CTUI_CELL *style) {
  for (int r = 0; r < body_rows; r++) {
    const int grid_row = body0 + r;
    if (grid_row < 0 || grid_row >= grid_rows) {
      continue;
    }

    for (int x = 0; x < w; x++) {
      GCELL *cell = &grid[grid_row * stride + col0 + x];
      const unsigned bit = bits[r * w + x];
      char glyph[4] = " ";

      if (bit) {
        daw_screen_braille(glyph, bit);
      }

      daw_screen_glyph(cell, glyph, style);
    }
  }
}

/* a clip's body: rows of the daw_screen_grid (stride cells wide, grid_rows
 * high) from body0, body_rows of them (those outside the grid left out), its
 * notes as dots -- two across a cell, four down, pitches spread over
 * them -- between columns `col0` and `col1` */
static void clip_notes(const DAW_ARR_VIEW *view, GCELL *grid, int stride,
                       int grid_rows, int body0, int body_rows,
                       const DAW_CLIP *clip, int col0, int col1,
                       const CTUI_CELL *style) {
  const int w = col1 - col0 + 1;
  const int dots_h = body_rows * 4;
  static unsigned char bits[1 << 16];

  if (w <= 0 || w * body_rows > (int)sizeof bits) {
    return;
  }

  memset(bits, 0, (size_t)w * (size_t)body_rows);
  int lo = 0;
  int hi = 0;

  if (daw_arr_pitches(clip, &lo, &hi)) {
    const int span = hi - lo + 1;
    const int64_t base = daw_arr_col_tick(view, col0);

    for (size_t i = 0; i < clip->n_notes; i++) {
      const DAW_NOTE *note = &clip->notes[i];
      if (note->start < 0 || note->start >= clip->length) {
        continue;
      }

      const int y = span <= dots_h
                        ? (dots_h - span) / 2 + (hi - note->pitch)
                        : (hi - note->pitch) * (dots_h - 1) / (hi - lo);
      const int64_t on = clip->start + note->start;
      const int64_t off = on + (note->length < clip->length - note->start
                                    ? note->length
                                    : clip->length - note->start);
      /* half columns from `col0`'s left edge */
      int64_t x0 = (on - base) * 2 / view->zoom;
      int64_t x1 = (off - base) * 2 / view->zoom - 1;

      x1 = x1 < x0 ? x0 : x1;
      x0 = x0 < 0 ? 0 : x0;
      x1 = x1 > 2 * w - 1 ? 2 * w - 1 : x1;

      for (int64_t x = x0; x <= x1; x++) {
        daw_screen_dot(bits, w, (int)x, y);
      }
    }
  }

  put_dots(grid, stride, grid_rows, body0, body_rows, col0, w, bits, style);
}

/* an audio clip's body as clip_notes' is: its waveform -- each half
 * column the lowest and highest sample under it (from the peaks' level
 * that fits so many frames; its render's once made), times the clip's
 * gain and fades, as a bar of dots through the middle */
static void clip_wave(const SCREEN *screen, GCELL *grid, int grid_rows,
                      int body0, int body_rows, const DAW_CLIP *clip, int col0,
                      int col1, const CTUI_CELL *style) {
  const DAW_ARR_VIEW *view = &screen->view;
  const int w = col1 - col0 + 1;
  const int dots_h = body_rows * 4;
  static unsigned char bits[1 << 16];

  if (w <= 0 || w * body_rows > (int)sizeof bits) {
    return;
  }

  memset(bits, 0, (size_t)w * (size_t)body_rows);
  const DAW_SAMPLE *sample = clip->sample;
  const DAW_PEAKS *peaks = sample->peaks;
  const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;
  const int64_t end = daw_clip_end(clip);
  const int64_t frame = daw_tempo_map_frame(tempo_map, clip->start);
  const int64_t frames =
      daw_screen_clip_frames(screen, clip); /* its fade out's end */
  const int64_t base = daw_arr_col_tick(view, col0);

  for (int x = 0; peaks && x < 2 * w; x++) {
    int64_t t0 = base + x * view->zoom / 2;
    int64_t t1 = base + (x + 1) * view->zoom / 2;

    t0 = t0 < clip->start ? clip->start : t0;
    t1 = t1 > end ? end : t1;

    if (t1 <= t0) {
      continue;
    }

    /* the frames there: its render's, else the sample's at its speed */
    float lo;
    float hi;

    if (!daw_lane_clip_range_at(clip, tempo_map, t0, t1, &lo, &hi)) {
      continue;
    }

    const float gain = daw_lane_clip_gain(
        clip, daw_tempo_map_frame(tempo_map, t0) - frame, frames);
    lo *= gain;
    hi *= gain;
    lo = lo < -1.0f ? -1.0f : lo;
    hi = hi > 1.0f ? 1.0f : hi;
    const float mid = (float)(dots_h - 1) * 0.5f;
    int y0 = (int)lroundf(mid - hi * mid);
    int y1 = (int)lroundf(mid - lo * mid);

    for (int y = y0; y <= y1; y++) {
      daw_screen_dot(bits, w, x, y);
    }
  }

  put_dots(grid, screen->tl_w, grid_rows, body0, body_rows, col0, w, bits,
           style);
}

/* a Tonal or transposed clip's title (engine/tonal.h): its name, its mode
 * and pitch, and while its render is being made, so */
static void clip_tonal_title(const DAW_CLIP *clip, const char *name, char *out,
                             size_t cap) {
  const int32_t transpose = clip->transpose;
  const int tonal = clip->tonal && clip->warp;
  char pitch[32] = "";

  if (transpose && transpose % 100 == 0) {
    snprintf(pitch, sizeof pitch, "%s%+d st", tonal ? " " : "",
             (int)(transpose / 100));
  }

  else if (transpose) {
    snprintf(pitch, sizeof pitch, "%s%+.2f st", tonal ? " " : "",
             (double)transpose / 100.0);
  }

  snprintf(out, cap, "%.280s [%s%s%s]%s", name, tonal ? "Tonal" : "", pitch,
           clip->formants && transpose ? ", formants" : "",
           clip->render ? "" : " (rendering)");
}

/* a take lane's clip dimmed where the track doesn't play it (d4d: the
 * comp shows on its takes) */
static void take_dim(SCREEN *screen, GCELL *grid, int row0, int h,
                     const DAW_TRACK *owner, const DAW_CLIP *clip, int col0,
                     int col1) {
  const DAW_ARR_VIEW *view = &screen->view;
  for (int x = col0; x <= col1; x++) {
    const int64_t a = daw_arr_col_tick(view, x);
    const int64_t b = daw_arr_col_tick(view, x + 1);
    int64_t at = a < clip->start ? clip->start : a;

    if (at >= b || daw_arr_take_used(screen->p, owner, clip, at)) {
      continue;
    }

    for (int r = 0; r < h; r++) {
      const int y = row0 + r;
      if (y >= 0 && y < screen->lane_rows) {
        CTUI_CELL style = screen->dim;
        style.bg =
            grid[y * screen->tl_w + x].st.bg; /* the clip's ground kept */
        grid[y * screen->tl_w + x].st = r == 0 && h >= 2 ? screen->dim : style;
      }
    }
  }
}

/* `lane` into the grid: its rows from `row0` (clipped to the grid) */
static void lane(SCREEN *screen, GCELL *grid, int row0,
                 const DAW_ARR_LANE *lane) {
  const DAW_ARR_VIEW *view = &screen->view;
  const int track = lane->track;
  const DAW_TRACK *other_track = daw_arr_lane_track(screen->p, lane);

  if (!other_track) {
    return;
  }

  const int rows = screen->lane_rows;
  const int h = lane->h;
  const CLIP_STYLE track_cs = clip_style(screen, track);
  const CLIP_STYLE off_cs = muted_style(screen);
  const int px = daw_screen_lanes_on(screen);

  if (px) {
    /* the image has it: the rows left clear, a title on them */
    for (int r = 0; r < h; r++) {
      const int grid_row = row0 + r;
      for (int x = 0; grid_row >= 0 && grid_row < rows && x < screen->tl_w;
           x++) {
        daw_screen_glyph(&grid[grid_row * screen->tl_w + x], " ",
                         &(CTUI_CELL){0});
      }
    }

    if (lane->slim || other_track->kind == DAW_TRACK_GROUP) {
      return;
    }
  }

  if (lane->slim) {
    /* inside a folded group: its clips as lines (a group's are its
     * tracks', slim under it) */
    for (size_t i = 0; other_track->kind != DAW_TRACK_GROUP && row0 >= 0 &&
                       row0 < rows && i < other_track->n_clips;
         i++) {
      const DAW_CLIP *clip = other_track->clips[i];
      int col = daw_arr_tick_col(view, clip->start);
      int col_at = daw_arr_tick_col(view, daw_clip_end(clip) - 1);

      col = col < 0 ? 0 : col;
      col_at = col_at >= screen->tl_w ? screen->tl_w - 1 : col_at;

      for (int x = col; x <= col_at; x++) {
        daw_screen_glyph(&grid[row0 * screen->tl_w + x], "━",
                         clip->muted ? &off_cs.mark : &track_cs.mark);
      }
    }

    return;
  }

  DAW_CLIP *sel = track != screen->track            ? NULL
                  : lane->take != screen->lane_take ? NULL
                  : lane->take < 0 ? daw_screen_clip(screen)
                                   : daw_screen_take_clip(screen);
  if (other_track->kind == DAW_TRACK_GROUP) {
    /* what's inside it: its tracks' clips as bars along its top row */
    const int end = daw_arr_subtree_end(screen->p, track);
    if (row0 < 0 || row0 >= rows) {
      return;
    }

    for (int k = track + 1; k <= end; k++) {
      const DAW_TRACK *in_track = screen->p->tracks[k];
      const CLIP_STYLE ks = clip_style(screen, k);

      for (size_t i = 0; i < in_track->n_clips; i++) {
        const CTUI_CELL *mark =
            in_track->clips[i]->muted ? &off_cs.mark : &ks.mark;
        int col = daw_arr_tick_col(view, in_track->clips[i]->start);
        int col_at =
            daw_arr_tick_col(view, daw_clip_end(in_track->clips[i]) - 1);

        col = col < 0 ? 0 : col;
        col_at = col_at >= screen->tl_w ? screen->tl_w - 1 : col_at;

        for (int x = col; x <= col_at; x++) {
          daw_screen_glyph(&grid[row0 * screen->tl_w + x], "▬", mark);
        }
      }
    }

    return;
  }

  for (size_t i = 0; i < other_track->n_clips; i++) {
    const DAW_CLIP *clip = other_track->clips[i];
    const CLIP_STYLE clip_style = clip->muted ? off_cs
                                  : clip->color && !other_track->frozen
                                      ? own_style(screen, clip->color)
                                      : track_cs;
    int col = daw_arr_tick_col(view, clip->start);
    int col_at = daw_arr_tick_col(view, daw_clip_end(clip) - 1);

    if (col_at < 0 || col >= screen->tl_w) {
      continue;
    }

    const int first = col; /* where its title starts, maybe left of view */
    col = col < 0 ? 0 : col;
    col_at = col_at >= screen->tl_w ? screen->tl_w - 1 : col_at;
    const int lit = clip == sel;
    int body0 = row0;
    int body_rows = h;

    if (h >= 2) {
      body0++;
      body_rows--;

      if (row0 >= 0 && row0 < rows) {
        CTUI_CELL bar = lit ? clip_style.title_sel : clip_style.title;
        if (px) {
          /* the image's header shows through */
          bar.color_mode = CTUI_COLOR_MODE_RGB_FG;
        }

        for (int x = col; x <= col_at; x++) {
          daw_screen_glyph(&grid[row0 * screen->tl_w + x], " ", &bar);
        }

        /* the track's name from its start, if that's in view; a sample
         * still read behind says so (u1b) */
        char title[320];
        const char *name = clip->name[0] ? clip->name : other_track->name;

        if (clip->sample && clip->sample->missing) {
          snprintf(title, sizeof title, "%.300s (missing)", name);
          name = title;
        }

        else if (clip->sample && clip->sample->loading) {
          snprintf(title, sizeof title, "%.300s (loading)", name);
          name = title;
        }

        else if (clip->muted) {
          snprintf(title, sizeof title, "%.300s (muted)", name);
          name = title;
        }

        else if (clip->sample && daw_tonal_needs(clip)) {
          clip_tonal_title(clip, name, title, sizeof title);
          name = title;
        }

        int x = first + 1;
        for (const char *q = name; *q && x <= col_at;) {
          int count = 1;
          while ((q[count] & 0xc0) == 0x80) {
            count++;
          }

          if (x >= col) {
            GCELL *cell = &grid[row0 * screen->tl_w + x];
            snprintf(cell->g, sizeof cell->g, "%.*s", count, q);
          }

          q += count;
          x++;
        }
      }
    }

    /* its SysEx (m5c) a ◆ each on the title row, over the name, in the
     * cell's own colours */
    if (h >= 2 && row0 >= 0 && row0 < rows) {
      for (size_t k = 0; k < clip->n_sysex; k++) {
        const int64_t tick = clip->sysex[k].tick;
        const int x = tick >= 0 && tick < clip->length
                          ? daw_arr_tick_col(view, clip->start + tick)
                          : -1;

        if (x >= col && x <= col_at) {
          GCELL *cell = &grid[row0 * screen->tl_w + x];
          snprintf(cell->g, sizeof cell->g, "%s", "◆");
        }
      }
    }

    if (px) {
      continue;
    }

    if (clip->sample) {
      clip_wave(screen, grid, rows, body0, body_rows, clip, col, col_at,
                lit ? &clip_style.body_sel : &clip_style.body);
    }

    else {
      clip_notes(view, grid, screen->tl_w, rows, body0, body_rows, clip, col,
                 col_at, lit ? &clip_style.body_sel : &clip_style.body);
    }

    if (lane->take >= 0 && !lit) {
      take_dim(screen, grid, row0, h, screen->p->tracks[track], clip, col,
               col_at);
    }
  }
}

/* track i's colour as a cell's ink (a header's tab, a strip's) */
CTUI_CELL daw_screen_track_ink(const SCREEN *screen, int i) {
  if (!screen->look_on) {
    return (CTUI_CELL){.fg = daw_screen_track_ansi(screen, i)};
  }

  CTUI_CELL style = daw_screen_rgb(daw_screen_track_rgb(screen, i),
                                   (const unsigned char[3]){0, 0, 0}, 0);
  style.color_mode = CTUI_COLOR_MODE_RGB_FG;
  return style;
}

static void rgb_of(uint8_t out[3], const unsigned char *bytes) {
  memcpy(out, bytes, 3);
}

void daw_screen_clip_ink(void *user, const DAW_CLIP *clip, int selected,
                         DAW_LANE_INK *out) {
  const CLIP_STYLE clip_style = own_style(user, clip->color);
  rgb_of(out->head,
         selected ? &clip_style.title_sel.bg_r : &clip_style.title.bg_r);
  rgb_of(out->body,
         selected ? &clip_style.body_sel.bg_r : &clip_style.body.bg_r);
  rgb_of(out->ink,
         selected ? &clip_style.body_sel.fg_r : &clip_style.body.fg_r);
}

void daw_screen_lane_inks(const SCREEN *screen, int track, DAW_LANE_INK *ink,
                          DAW_LANE_INK *sel, DAW_LANE_INK *muted) {
  const CLIP_STYLE the_clip_style = clip_style(screen, track);
  const CLIP_STYLE off = muted_style(screen);

  rgb_of(ink->head, &the_clip_style.title.bg_r);
  rgb_of(ink->body, &the_clip_style.body.bg_r);
  rgb_of(ink->ink, &the_clip_style.body.fg_r);
  rgb_of(sel->head, &the_clip_style.title_sel.bg_r);
  rgb_of(sel->body, &the_clip_style.body_sel.bg_r);
  rgb_of(sel->ink, &the_clip_style.body_sel.fg_r);
  rgb_of(muted->head, &off.title.bg_r);
  rgb_of(muted->body, &off.body.bg_r);
  rgb_of(muted->ink, &off.body.fg_r);
}

/* its colour's tab down the left of a header's rows (FL's, Ableton's) */
static void tab(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int h, int col,
                int i) {
  const CTUI_CELL ink = daw_screen_track_ink(screen, i);
  for (int r = 0; r < h; r++) {
    if (row + r >= screen->lane_row &&
        row + r < screen->lane_row + screen->lane_rows) {
      daw_screen_put(screen, comp, row + r, col, "▌", &ink);
    }
  }
}

static void header(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int lane_k) {
  const int x = daw_screen_left(screen);
  const int i = screen->lanes[lane_k].track;
  const DAW_TRACK *track = screen->p->tracks[i];
  const int take = screen->lanes[lane_k].take;
  const int sel = take >= 0 ? i == screen->track && take == screen->lane_take
                            : (i == screen->track && screen->lane_take < 0) ||
                                  ((screen->anchor >= 0 || screen->picks) &&
                                   daw_screen_track_selected(screen, i));
  const CTUI_CELL *style = sel ? &screen->sel : &screen->text;

  if (screen->lanes[lane_k].slim) {
    /* a folded group's track: its name, dim, and a mute or solo on */
    if (row < screen->lane_row || row >= screen->lane_row + screen->lane_rows) {
      return;
    }

    if (sel) {
      daw_screen_fill(screen, comp, row, x, TRACKS_W, " ", style);
    }

    const int ind = screen->lanes[lane_k].depth * 2;
    tab(screen, comp, row, 1, x + ind, i);
    char label[128];
    char name[144];

    daw_mix_label(screen->p, i, label, sizeof label);
    snprintf(name, sizeof name, "%s%s",
             track->kind == DAW_TRACK_GROUP ? (track->folded ? "▸ " : "▾ ")
                                            : "",
             label);
    daw_screen_put_cut(screen, comp, row, x + 1 + ind, name, TRACKS_W - 6 - ind,
                       sel ? style : &screen->dim);

    if (track->chain.mixer.mute) {
      daw_screen_put(screen, comp, row, x + TRACKS_W - 4, "M", &screen->accent);
    }

    if (track->chain.mixer.solo) {
      daw_screen_put(screen, comp, row, x + TRACKS_W - 2, "S", &screen->accent);
    }

    return;
  }

  if (take >= 0) {
    /* a take lane: its name under the track's, a rule before it */
    for (int r = 0; r < screen->lanes[lane_k].h; r++) {
      const int y = row + r;
      if (y >= screen->lane_row && y < screen->lane_row + screen->lane_rows) {
        daw_screen_fill(screen, comp, y, x, TRACKS_W, " ", style);
      }
    }

    if (row >= screen->lane_row && row < screen->lane_row + screen->lane_rows &&
        (size_t)take < track->n_takes) {
      const int ind = screen->lanes[lane_k].depth * 2 + 2;
      daw_screen_put(screen, comp, row, x + 1 + ind - 2, "└",
                     sel ? style : &screen->dim);
      daw_screen_put_cut(screen, comp, row, x + 1 + ind,
                         track->takes[take]->name, TRACKS_W - 2 - ind,
                         sel ? style : &screen->dim);
    }

    return;
  }

  for (int r = 0; r < screen->lanes[lane_k].h; r++) {
    const int y = row + r;
    if (y >= screen->lane_row && y < screen->lane_row + screen->lane_rows &&
        sel) {
      daw_screen_fill(screen, comp, y, x, TRACKS_W, " ", style);
    }
  }

  tab(screen, comp, row, screen->lanes[lane_k].h,
      x + screen->lanes[lane_k].depth * 2, i);
  if (row < screen->lane_row || row >= screen->lane_row + screen->lane_rows) {
    return;
  }

  const int ind = screen->lanes[lane_k].depth * 2;
  char label[128];
  char name[144];

  daw_mix_label(screen->p, i, label, sizeof label);
  snprintf(name, sizeof name, "%s%s%s",
           track->kind == DAW_TRACK_GROUP ? (track->folded ? "▸ " : "▾ ") : "",
           track->frozen ? "❄ " : "", label);
  daw_screen_put_cut(screen, comp, row, x + 1 + ind, name, TRACKS_W - 13 - ind,
                     style);
  /* armed, the meter shows what comes in (Ableton's) */
  daw_screen_meter(screen, comp, row, x + TRACKS_W - 11,
                   track->arm && track->input.source
                       ? daw_engine_input_meter(screen->e, (size_t)i)
                       : daw_engine_meter(screen->e, 1 + (size_t)i));

  if (screen->auto_mode && screen->lanes[lane_k].h > 1 &&
      row + 1 < screen->lane_row + screen->lane_rows) {
    /* automation (d5c): the lane shown and its value in the input's place */
    daw_screen_auto_header(screen, comp, row + 1, x + 1 + ind,
                           TRACKS_W - 2 - ind, i, style);
  }

  else if ((track->kind == DAW_TRACK_MIDI || track->kind == DAW_TRACK_AUDIO) &&
           screen->lanes[lane_k].h > 1 &&
           row + 1 < screen->lane_row + screen->lane_rows) {
    daw_screen_input_row(screen, comp, row + 1, x + 1 + ind, TRACKS_W - 2 - ind,
                         track, style);
  }

  else if (track->kind == DAW_TRACK_RETURN && screen->lanes[lane_k].h > 1 &&
           row + 1 < screen->lane_row + screen->lane_rows) {
    /* a return's output in the input's place */
    char out[160];
    daw_mix_out_label(screen->p, i, out, sizeof out);
    daw_screen_put_cut(screen, comp, row + 1, x + 1 + ind, out,
                       TRACKS_W - 2 - ind,
                       daw_track_up(screen->p, i) >= 0 ? style : &screen->dim);
  }

  daw_screen_toggle(
      screen, comp, row, x + TRACKS_W - 4, "M", track->chain.mixer.mute,
      track->chain.mixer.mute ? &screen->accent : (sel ? style : &screen->dim));
  daw_screen_toggle(
      screen, comp, row, x + TRACKS_W - 2, "S", track->chain.mixer.solo,
      track->chain.mixer.solo ? &screen->accent : (sel ? style : &screen->dim));
}

/* --- groups ------------------------------------------------------------- */

/* the rows (from the lanes' top) of what's inside group lane `idx`, [*r0,
 * *r1): 0 when it holds nothing */
static int group_span(const SCREEN *screen, int idx, int *r0, int *r1) {
  const DAW_ARR_LANE *lane = &screen->lanes[idx];
  int e = idx + 1;

  while (e < screen->n_lanes && screen->lanes[e].depth > lane->depth) {
    e++;
  }

  if (e == idx + 1) {
    return 0;
  }

  *r0 = lane->row + lane->h;
  *r1 = screen->lanes[e - 1].row + screen->lanes[e - 1].h;
  return 1;
}

/* rows [`row0`, `row1`) from the lanes' top as one box (CTUI_LOOK_BOX_*) over
 * cols cells from col, under the text at level's z (higher over lower: a
 * group's well over its panel, a nested group over the well it's in):
 * the rows in view put. 0 when the look isn't drawn here. */
static int well(SCREEN *screen, int box, uint32_t fill, int row0, int row1,
                int col, int cols, int level) {
  const int z = CTUI_DRAWN_UNDER_Z - 32 + (level < 32 ? level : 32);
  const int top = screen->view.top;

  for (int r = row0; r < row1; r++) {
    const int y = r - top;
    if (y < 0 || y >= screen->lane_rows) {
      continue;
    }

    CTUI_LOOK_CONTROL control =
        ctui_look_box_row(box, cols, r - row0, row1 - row0, 0, 0);
    control.fill = fill;
    /* edges along the cells' outer sides: the text inside them */
    control.place |= CTUI_LOOK_BOX_FLUSH | CTUI_LOOK_BOX_FLUSH_X;

    if (!daw_screen_under(screen, screen->lane_row + y, col, &control, cols,
                          z)) {
      return 0;
    }
  }

  return 1;
}

static uint32_t role_tint(const SCREEN *screen, int role) {
  const unsigned char *color = screen->look.color[role];
  return CTUI_LOOK_CTL_TINT | (uint32_t)color[0] << 16 |
         (uint32_t)color[1] << 8 | color[2];
}

/* a group seen as one: in the look (kitty) its header a raised bar and
 * what's inside it a sunken well under it, down the headers and across
 * the lanes, nested ones inside; as text a guide down its tracks' headers
 * from its fold mark */
static void groups(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  const int x = daw_screen_left(screen);
  const int drawn = daw_screen_look_drawn(screen);

  for (int k = 0; k < screen->n_lanes; k++) {
    const DAW_ARR_LANE *lane = &screen->lanes[k];
    const DAW_TRACK *track = screen->p->tracks[lane->track];
    int row0;
    int row1;

    if (track->kind != DAW_TRACK_GROUP || lane->take >= 0 || lane->slim ||
        !group_span(screen, k, &row0, &row1)) {
      continue;
    }

    const int col = x + 2 * lane->depth;
    const int cols = TRACKS_W - 2 * lane->depth;
    const uint32_t face = role_tint(screen, CTUI_LOOK_FACE);
    const uint32_t groove = role_tint(screen, CTUI_LOOK_GROOVE);
    const int level = 2 * lane->depth;
    const int end = lane->row + lane->h;

    /* a raised panel, its header on top and a strip down the left, the
     * well inside it; across the lanes the header's band over the well */
    if (drawn &&
        well(screen, CTUI_LOOK_BOX_OUTSET, face, lane->row, row1, col, cols,
             level) &&
        well(screen, CTUI_LOOK_BOX_INSET, groove, row0, row1, col + 1, cols - 1,
             level + 1) &&
        well(screen, CTUI_LOOK_BOX_OUTSET, face, lane->row, end, screen->tl_col,
             screen->tl_w, level) &&
        well(screen, CTUI_LOOK_BOX_INSET, groove, row0, row1, screen->tl_col,
             screen->tl_w, level + 1)) {
      continue;
    }

    for (int r = row0; r < row1; r++) {
      const int y = screen->lane_row + r - screen->view.top;
      if (y >= screen->lane_row && y < screen->lane_row + screen->lane_rows) {
        daw_screen_put(screen, comp, y, col + 1, r == row1 - 1 ? "╰" : "│",
                       &screen->frame);
      }
    }
  }
}

/* the ruler: the bars, the loop lit, the playhead; its header the part's
 * name (lit while it has the keys) and the grid */
static void ruler(SCREEN *screen, CTUI_COMPOSITOR *comp, int64_t play) {
  const DAW_ARR_VIEW *view = &screen->view;
  const int x = daw_screen_left(screen);
  const int row = screen->ruler_row;
  daw_screen_put(screen, comp, row, x + 1, "Arrangement",
                 screen->pane == PANE_ARRANGE ? &screen->accent : &screen->dim);
  char gname[32];
  daw_arr_grid_name(daw_screen_grid(screen), gname, sizeof gname);
  char right[48];

  snprintf(right, sizeof right, "%s%s", screen->follow ? "" : "◦ ", gname);
  daw_screen_put(screen, comp, row, x + TRACKS_W - 1 - ctui_utf8_width(right),
                 right, &screen->dim);
  char buf[4096];
  daw_arr_ruler(screen->p, view, screen->tl_w, buf, sizeof buf, NULL);
  const char *q = buf;

  for (int col = 0; col < screen->tl_w && *q; col++) {
    int count = 1;
    while ((q[count] & 0xc0) == 0x80) {
      count++;
    }

    char glyph[8];
    snprintf(glyph, sizeof glyph, "%.*s", count, q);
    q += count;
    const int64_t tick = daw_arr_col_tick(view, col);
    const int in_loop = screen->p->looping &&
                        tick + view->zoom > screen->p->loop[0] &&
                        tick < screen->p->loop[1];
    const CTUI_CELL *style =
        in_loop ? &screen->sel
                : (glyph[0] == ' ' || count > 1 ? &screen->dim : &screen->text);
    CTUI_CELL band = *style;

    if (!in_loop && daw_screen_range_ruler(screen, col, &band)) {
      style = &band; /* the time selection's, over every track */
    }

    daw_screen_put(screen, comp, row, screen->tl_col + col, glyph, style);
  }

  /* markers over the bars: a diamond and the name, up to the next one */
  for (size_t i = 0; i < screen->p->n_markers; i++) {
    const int col = daw_arr_tick_col(view, screen->p->markers[i].tick);
    const int col_at =
        i + 1 < screen->p->n_markers
            ? daw_arr_tick_col(view, screen->p->markers[i + 1].tick)
            : screen->tl_w;

    if (col < 0 || col >= screen->tl_w) {
      continue;
    }

    char label[300];
    snprintf(label, sizeof label, "◆%s", screen->p->markers[i].name);
    const int room = (col_at < screen->tl_w ? col_at : screen->tl_w) - col;

    if (room > 0) {
      daw_screen_put_cut(screen, comp, row, screen->tl_col + col, label, room,
                         &screen->accent);
    }
  }

  /* tempo and meter changes: where each starts, what it is */
  const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;
  for (const DAW_TEMPO_SEG *was = tempo_map->segs, *seg;
       was && (seg = daw_tempo_map_next(tempo_map, was)); was = seg) {
    const int t0 = daw_arr_tick_col(view, seg->tick);
    if (t0 < 0 || t0 >= screen->tl_w) {
      continue;
    }

    char label[48] = "";
    int count = 0;

    if (seg->rate.num != was->rate.num || seg->rate.den != was->rate.den) {
      count +=
          snprintf(label + count, sizeof label - (size_t)count, "♩%.0f",
                   daw_tempo_bpm_milli(seg->rate, screen->p->rate) / 1000.0);
    }

    if (seg->beats_per_bar != was->beats_per_bar ||
        seg->beat_unit != was->beat_unit) {
      snprintf(label + count, sizeof label - (size_t)count, "%s%u/%u",
               count ? " " : "", seg->beats_per_bar, seg->beat_unit);
    }

    daw_screen_put_cut(screen, comp, row, screen->tl_col + t0,
                       label[0] ? label : "♩", screen->tl_w - t0,
                       &screen->accent);
  }

  const int col = daw_arr_tick_col(view, play);
  if (col >= 0 && col < screen->tl_w) {
    daw_screen_put(screen, comp, row, screen->tl_col + col, "▼",
                   &screen->accent);
  }
}

/* where a dragged header would land: a line over the headers */
void daw_screen_track_drop_view(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  const int row = screen->tmove.row;
  if (!screen->tmove.on || !screen->tmove.moved || row < screen->lane_row ||
      row > screen->lane_row + screen->lane_rows) {
    return;
  }

  const int y = row - (row == screen->lane_row + screen->lane_rows);
  for (int x = 0; x < TRACKS_W - 1; x++) {
    daw_screen_put(screen, comp, y, daw_screen_left(screen) + x, "━",
                   &screen->accent);
  }
}

void daw_screen_arranger_view(SCREEN *screen, CTUI_COMPOSITOR *comp) {
  daw_screen_glide_step(screen, comp);
  daw_screen_glide_begin(screen); /* moving: the view as drawn, a row and a
                              * column more (their layers' spills) */
  const DAW_ARR_VIEW *view = &screen->view;
  const int64_t play = daw_tempo_map_tick(&screen->p->tempo, screen->st.frame);

  ruler(screen, comp, play);
  daw_screen_tempo_lane_view(screen, comp, play);
  const int rows = screen->lane_rows;
  const int w = screen->tl_w;
  const DAW_ARR_GRID step = daw_screen_grid(screen);
  GCELL *grid =
      rows > 0 && w > 0 ? calloc((size_t)rows * (size_t)w, sizeof *grid) : NULL;

  if (!grid) {
    daw_screen_glide_end(screen);
    return;
  }

  uint8_t lines[1024] = {0};
  daw_screen_grid_lines(screen, view, step, w < 1024 ? w : 1024, lines);
  const CTUI_CELL fine = daw_screen_fine_line(screen);

  for (int x = 0; x < w; x++) {
    /* a row, then copies of it */
    const int line = x < 1024 ? lines[x] : 0;
    daw_screen_glyph(&grid[x], line == 2 ? "┊" : (line ? "╎" : " "),
                     line == 1 ? &fine : &screen->frame);
  }

  for (int r = 1; r < rows; r++) {
    memcpy(&grid[r * w], grid, (size_t)w * sizeof *grid);
  }

  groups(screen, comp); /* first: a selected header's bar over a guide */
  for (int k = 0; k < screen->n_lanes; k++) {
    const int row0 = screen->lanes[k].row - view->top;
    if (row0 + screen->lanes[k].h <= 0 || row0 >= rows) {
      continue;
    }

    lane(screen, grid, row0, &screen->lanes[k]);
    daw_screen_auto_lane(screen, grid, row0, &screen->lanes[k]);
    header(screen, comp, screen->lane_row + row0, k);
  }

  const int px = daw_screen_lanes_on(screen);
  /* a clip dragged: where it would land; a range comped */
  if (!px && screen->cd.on && screen->cd.moved) {
    const int at = screen->cd.take >= 0
                       ? daw_arr_lane_find(screen->lanes, screen->n_lanes,
                                           screen->cd.track, screen->cd.take)
                       : daw_arr_lane_of(screen->lanes, screen->n_lanes,
                                         screen->cd.to_track);
    int col = daw_arr_tick_col(view, screen->cd.to_start);
    int col_at = daw_arr_tick_col(view, screen->cd.to_end - 1);

    col = col < 0 ? 0 : col;
    col_at = col_at >= w ? w - 1 : col_at;

    for (int r = 0; at >= 0 && r < screen->lanes[at].h; r++) {
      const int y = screen->lanes[at].row - view->top + r;
      for (int x = col; y >= 0 && y < rows && x <= col_at; x++) {
        grid[y * w + x].st = screen->sel;
      }
    }
  }

  if (!px) {
    daw_screen_range_lanes(screen, grid, rows);
  }

  /* a take being recorded: its tracks' lanes red from where the pass
   * began to the playhead, a title row over them */
  if (!px && screen->st.recording) {
    const int64_t from =
        daw_tempo_map_tick(&screen->p->tempo, screen->st.rec_from);
    int col = daw_arr_tick_col(view, from);
    int col_at = daw_arr_tick_col(view, play);

    col = col < 0 ? 0 : col;
    col_at = col_at >= w ? w - 1 : col_at;
    const CTUI_CELL title = {.fg = CTUI_COLOR_WHITE, .bg = CTUI_COLOR_RED};
    const CTUI_CELL body = {.fg = CTUI_COLOR_RED};

    for (int k = 0; k < screen->n_lanes; k++) {
      if (screen->lanes[k].take >= 0 ||
          !daw_screen_recording(
              screen, screen->p->tracks[screen->lanes[k].track]->id)) {
        continue;
      }

      for (int r = 0; r < screen->lanes[k].h; r++) {
        const int y = screen->lanes[k].row - view->top + r;
        const int top = r == 0 && screen->lanes[k].h >= 2;

        for (int x = col; y >= 0 && y < rows && x <= col_at; x++) {
          daw_screen_glyph(&grid[y * w + x], top ? (x == col ? "●" : " ") : "▒",
                           top ? &title : &body);
        }
      }
    }
  }

  /* the cursor on the selected lane: a bar of the selection's colour
   * while the Arrangement has the keys, a thin mark else */
  const int at = daw_arr_lane_find(screen->lanes, screen->n_lanes,
                                   screen->track, screen->lane_take);
  const int cc = daw_arr_tick_col(view, screen->cursor);

  if (!px && at >= 0 && cc >= 0 && cc < w) {
    for (int r = 0; r < screen->lanes[at].h; r++) {
      const int y = screen->lanes[at].row - view->top + r;
      if (y < 0 || y >= rows) {
        continue;
      }

      GCELL *cell = &grid[y * w + cc];
      if (screen->pane == PANE_ARRANGE) {
        cell->st = screen->sel;
      }

      else if (!strcmp(cell->g, " ") || !strcmp(cell->g, "┊") ||
               !strcmp(cell->g, "╎")) {
        daw_screen_glyph(cell, "▏", &screen->accent);
      }

      else if (!strcmp(cell->g, "◆")) {
        cell->st = screen->accent; /* a clip's SysEx under it, in its colour */
      }
    }
  }

  /* the playhead down the lanes while it plays, over what's there */
  const int play_col = daw_arr_tick_col(view, play);
  if (!px && screen->st.playing && play_col >= 0 && play_col < w) {
    for (int r = 0; r < rows; r++) {
      GCELL *cell = &grid[r * w + play_col];
      CTUI_CELL style = cell->st;

      if (screen->look_on) {
        const unsigned char *accent = screen->look.color[CTUI_LOOK_ACCENT];
        style.fg_r = accent[0];
        style.fg_g = accent[1];
        style.fg_b = accent[2];

        if (style.color_mode == CTUI_COLOR_MODE_BASIC) {
          style.color_mode = CTUI_COLOR_MODE_RGB_FG;
        }
      }

      else {
        style.fg = CTUI_COLOR_MAGENTA;
      }

      style.attr = CTUI_ATTR_BOLD;
      daw_screen_glyph(cell, "│", &style);
    }
  }

  for (int r = 0; r < rows; r++) {
    for (int x = 0; x < w; x++) {
      const GCELL *cell = &grid[r * w + x];
      daw_screen_put(screen, comp, screen->lane_row + r, screen->tl_col + x,
                     cell->g, &cell->st);
    }
  }

  free(grid);
  daw_screen_glide_end(screen);
  daw_screen_glide_layers(screen, comp);
  /* more lanes above or below, more song left or right: the scrollbars
   * over their overviews */
  overviews(screen, comp);
  daw_screen_arranger_plus(screen, comp);
  const int mrow = screen->lane_row + screen->lane_rows;

  daw_screen_put(screen, comp, mrow, daw_screen_left(screen) + 1, "Master",
                 &screen->dim);
  daw_screen_meter(screen, comp, mrow, daw_screen_left(screen) + TRACKS_W - 11,
                   daw_engine_meter(screen->e, 0));
  daw_screen_track_drop_view(screen, comp);
}
