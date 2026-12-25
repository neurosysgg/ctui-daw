#define _POSIX_C_SOURCE 200809L

/* The Arrangement's lanes in pixels (ui/lanepaint.h paints them): in kitty
 * an image a lane, sent only when its picture changes, so a point dragged
 * sends one lane and not the timeline; where the terminal crops a put, a
 * lane's tiles instead (screen_state_internal.h's DAW_SCREEN_TILE), so
 * moving along the timeline paints only what comes into view. The playhead
 * and the cursor thin images of their own, so moving them sends none. All
 * under any cell with a background: a menu covers them, the clips' titles
 * are text over them. Elsewhere arranger.c's cells draw the same lanes. */

#include "engine/hash.h"
#include "screen_internal.h"

#include "ui/palette.h"

#define Z_LANE (CTUI_DRAWN_UNDER_Z - 8)
#define IMG_LANE 0xDA0100u
#define IMG_CURSOR 0xDA00F0u
#define IMG_PLAYHEAD 0xDA00F1u
#define IMG_TILE 0xDA1000u /* + DAW_SCREEN_TILES */

int daw_screen_lanes_on(const SCREEN *screen) {
  int cell_w = 0;
  int ch = 0;
  return screen->px.on && !screen->mixer && screen->tl_w > 0 &&
         screen->lane_rows > 0 && daw_screen_look_drawn(screen) &&
         ctui_drawn_cell_px(&cell_w, &ch) == 0 && cell_w > 0 && ch > 0;
}

void daw_screen_lanes_none(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp) {
  (void)self;
  (void)comp;
}

static void mark_hide(DAW_SCREEN_MARK *mark, unsigned id) {
  if (mark->shown) {
    ctui_gfx_kitty_delete(id);
    mark->shown = 0;
  }
}

static void hide_from(SCREEN *screen, int slot) {
  for (int i = slot; i < DAW_SCREEN_LANE_IMAGES; i++) {
    if (screen->px.img[i].shown) {
      ctui_gfx_kitty_delete(IMG_LANE + (unsigned)i);
      screen->px.img[i].shown = 0;
    }
  }
}

/* tile i's put taken away; its pixels stay at the terminal */
static void tile_hide(DAW_SCREEN_PX *lanes_px, int i) {
  if (lanes_px->tile[i].put) {
    ctui_gfx_kitty_unput(
        IMG_TILE + (unsigned)i,
        1 | (lanes_px->tile[i].spill ? CTUI_GFX_PUT_SPILL : 0));
    lanes_px->tile[i].put = 0;
  }
}

/* tile i gone, its pixels with it */
static void tile_drop(DAW_SCREEN_PX *lanes_px, int i) {
  DAW_SCREEN_TILE *tile = &lanes_px->tile[i];
  if (tile->img) {
    ctui_gfx_kitty_image_free(tile->img);
    ctui_gfx_kitty_delete(IMG_TILE + (unsigned)i);
  }

  lanes_px->tile_bytes -= tile->bytes;
  *tile = (DAW_SCREEN_TILE){0};
}

static void tiles_hide(DAW_SCREEN_PX *lanes_px, int drop) {
  for (int i = 0; i < DAW_SCREEN_TILES; i++) {
    if (drop && lanes_px->tile[i].img) {
      tile_drop(lanes_px, i);
    }

    else {
      tile_hide(lanes_px, i);
    }
  }
}

void daw_screen_lanes_free(SCREEN *screen) {
  for (int i = 0; i < DAW_SCREEN_LANE_IMAGES; i++) {
    ctui_gfx_kitty_image_free(screen->px.img[i].img);
  }

  for (int i = 0; i < DAW_SCREEN_TILES; i++) {
    ctui_gfx_kitty_image_free(screen->px.tile[i].img);
  }

  ctui_gfx_kitty_image_free(screen->px.cursor.img);
  ctui_gfx_kitty_image_free(screen->px.playhead.img);
  free(screen->px.lines);
  memset(&screen->px, 0, sizeof screen->px);
}

/* a thin image: one cell wide, its column of pixels at `tick`; rows rows
 * from row of the screen. On a gliding layer's spill column two wide from
 * the layer's last one: its top-left cell inside, it moves with it */
static void mark_place(SCREEN *screen, DAW_SCREEN_MARK *mark, unsigned id,
                       int on, int64_t tick, int row, int rows,
                       const uint8_t rgb[3], int cell_w, int ch, int z) {
  const int x = on ? daw_lane_tick_px(&screen->view, cell_w, tick) : -1;
  if (x < 0 || x >= screen->tl_w * cell_w || rows <= 0) {
    mark_hide(mark, id);
    return;
  }

  const int wide = screen->glide.ext && x / cell_w == screen->tl_w - 1;
  const int col = x / cell_w - wide;
  const int off = x % cell_w + wide * cell_w;
  const unsigned clears = ctui_screen_clears();

  if (mark->shown && mark->col == col + screen->tl_col && mark->off == off &&
      mark->row == row && mark->rows == rows && mark->clears == clears &&
      !memcmp(mark->rgb, rgb, 3)) {
    return;
  }

  if (!mark->img && !(mark->img = ctui_gfx_kitty_image_new(id))) {
    return;
  }

  const int px_h = rows * ch;
  const int pw = cell_w * (1 + wide);
  unsigned char *px = ctui_gfx_kitty_image_begin(mark->img, pw, px_h, 0);

  if (!px) {
    return;
  }

  memset(px, 0, (size_t)pw * (size_t)px_h * 4);
  for (int y = 0; y < px_h; y++) {
    unsigned char *pixel = px + ((size_t)y * (size_t)pw + (size_t)off) * 4;
    pixel[0] = rgb[0];
    pixel[1] = rgb[1];
    pixel[2] = rgb[2];
    pixel[3] = 255;
  }

  ctui_gfx_kitty_image_commit(mark->img, row + DAW_SCREEN_BAR_H + 1,
                              col + screen->tl_col + 1, 1 + wide, rows, z);
  mark->shown = 1;
  mark->col = col + screen->tl_col;
  mark->off = off;
  mark->row = row;
  mark->rows = rows;
  mark->clears = clears;
  memcpy(mark->rgb, rgb, 3);
}

/* what every lane's picture depends on */
static uint64_t seed_of(const SCREEN *screen, int w) {
  const DAW_ARR_VIEW *view = &screen->view;
  uint64_t hash = DAW_FNV_BASIS;

  hash = daw_lane_hash(hash, &view->left, sizeof view->left);
  hash = daw_lane_hash(hash, &view->zoom, sizeof view->zoom);
  hash = daw_lane_hash(hash, screen->px.lines, (size_t)w);
  const unsigned clears = ctui_screen_clears();

  hash = daw_lane_hash(hash, &clears, sizeof clears);
  hash = daw_lane_hash(hash, &screen->look_serial, sizeof screen->look_serial);
  hash = daw_lane_hash(hash, &screen->tl_col, sizeof screen->tl_col);
  hash = daw_lane_hash(hash, &screen->lane_row, sizeof screen->lane_row);
  hash = daw_lane_hash(hash, &screen->auto_mode, sizeof screen->auto_mode);
  hash =
      daw_lane_hash(hash, &screen->p->wave_zoom, sizeof screen->p->wave_zoom);
  hash = daw_lane_hash(hash, &screen->p->wave_log, sizeof screen->p->wave_log);
  const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;

  for (const DAW_TEMPO_SEG *seg = tempo_map->segs; seg;
       seg = daw_tempo_map_next(tempo_map, seg)) {
    hash = daw_lane_hash(hash, &seg->tick, sizeof seg->tick);
    hash = daw_lane_hash(hash, &seg->rate, sizeof seg->rate);
  }

  return hash;
}

static void tints(const SCREEN *screen, int idx, DAW_LANE_PAINT *paint,
                  int64_t play) {
  const DAW_ARR_LANE *lane = &screen->lanes[idx];
  int count = 0;

  if (lane->take < 0 &&
      daw_screen_range_tint(screen, lane->track, &paint->tint[count])) {
    count++;
  }

  if (screen->cd.on && screen->cd.moved) {
    const int to = screen->cd.take >= 0
                       ? daw_arr_lane_find(screen->lanes, screen->n_lanes,
                                           screen->cd.track, screen->cd.take)
                       : daw_arr_lane_of(screen->lanes, screen->n_lanes,
                                         screen->cd.to_track);
    if (to == idx) {
      paint->tint[count++] = (DAW_LANE_TINT){
          screen->cd.to_start, screen->cd.to_end, {0, 0, 0, 90}};
      memcpy(paint->tint[count - 1].rgba, daw_ui_pal_get(DAW_PAL_WHITE), 3);
    }
  }

  if (screen->st.recording && lane->take < 0 &&
      daw_screen_recording(screen, screen->p->tracks[lane->track]->id)) {
    paint->tint[count++] = (DAW_LANE_TINT){
        daw_tempo_map_tick(&screen->p->tempo, screen->st.rec_from),
        play,
        {0, 0, 0, 110}};
    daw_ui_pal((const unsigned char[3]){0xe0, 0x30, 0x30},
               paint->tint[count - 1].rgba);
  }
}

/* lane `idx`'s painting as `view` shows it, w px wide, the whole lane's
 * height */
static void lane_paint_of(const SCREEN *screen, int idx,
                          const DAW_ARR_VIEW *view, int w, int cell_w, int ch,
                          int64_t play, const DAW_CLIP *sel,
                          DAW_LANE_PAINT *paint) {
  const DAW_ARR_LANE *lane = &screen->lanes[idx];
  const unsigned char *text = screen->look.color[CTUI_LOOK_TEXT];

  *paint = (DAW_LANE_PAINT){.p = screen->p,
                            .view = view,
                            .lane = lane,
                            .w = w,
                            .h = lane->h * ch,
                            .cw = cell_w,
                            .ch = ch,
                            .y0 = 0,
                            .vis_h = lane->h * ch,
                            .line_bar = {text[0], text[1], text[2], 64},
                            .line_fine = {text[0], text[1], text[2], 26}};
  paint->selected =
      lane->track == screen->track && lane->take == screen->lane_take ? sel
                                                                      : NULL;
  paint->fade_held =
      screen->cd.on && paint->selected && paint->selected == screen->cd.clip
          ? screen->cd.fade
          : 0;
  daw_screen_lane_inks(screen, lane->track, &paint->ink, &paint->ink_sel,
                       &paint->ink_muted);

  if (!screen->p->tracks[lane->track]->frozen) {
    paint->clip_ink = daw_screen_clip_ink;
    paint->ink_user = (void *)screen;
  }

  tints(screen, idx, paint, play);
  DAW_TRACK *track = screen->p->tracks[lane->track];

  if (screen->auto_mode && lane->take < 0 && !lane->slim) {
    const DAW_ENVELOPE *env = daw_ui_env_shown(track);
    if (env) {
      const int dim = !env->n_points || env->off;
      memcpy(paint->env_ink,
             screen->look.color[dim ? CTUI_LOOK_DISABLED : CTUI_LOOK_ACCENT],
             3);
      paint->env = env;
      paint->env_track = track;
    }
  }
}

/* --- tiles ---------------------------------------------------------------- */

/* what every tile's picture depends on but its lane and place */
static uint64_t tile_seed(const SCREEN *screen, int cell_w, int ch) {
  const DAW_ARR_VIEW *view = &screen->view;
  uint64_t hash = DAW_FNV_BASIS;

  hash = daw_lane_hash(hash, &view->zoom, sizeof view->zoom);
  hash = daw_lane_hash(hash, &cell_w, sizeof cell_w);
  hash = daw_lane_hash(hash, &ch, sizeof ch);
  const unsigned clears = ctui_screen_clears();

  hash = daw_lane_hash(hash, &clears, sizeof clears);
  hash = daw_lane_hash(hash, &screen->look_serial, sizeof screen->look_serial);
  hash = daw_lane_hash(hash, &screen->auto_mode, sizeof screen->auto_mode);
  hash =
      daw_lane_hash(hash, &screen->p->wave_zoom, sizeof screen->p->wave_zoom);
  hash = daw_lane_hash(hash, &screen->p->wave_log, sizeof screen->p->wave_log);
  const DAW_TEMPO_MAP *tempo_map = &screen->p->tempo;

  for (const DAW_TEMPO_SEG *seg = tempo_map->segs; seg;
       seg = daw_tempo_map_next(tempo_map, seg)) {
    hash = daw_lane_hash(hash, &seg->tick, sizeof seg->tick);
    hash = daw_lane_hash(hash, &seg->rate, sizeof seg->rate);
  }

  return hash;
}

/* the tile showing key, -1 none */
static int tile_find(const DAW_SCREEN_PX *lanes_px, uint64_t key) {
  for (int i = 0; i < DAW_SCREEN_TILES; i++) {
    if (lanes_px->tile[i].key == key) {
      return i;
    }
  }

  return -1;
}

/* a tile to paint into: an empty one, else the one shown longest ago (not
 * this frame); -1 none */
static int tile_room(const DAW_SCREEN_PX *lanes_px) {
  int best = -1;
  for (int i = 0; i < DAW_SCREEN_TILES; i++) {
    const DAW_SCREEN_TILE *tile = &lanes_px->tile[i];
    if (!tile->key) {
      return i;
    }

    if (tile->used != lanes_px->frame &&
        (best < 0 || lanes_px->frame - tile->used >
                         lanes_px->frame - lanes_px->tile[best].used)) {
      best = i;
    }
  }

  return best;
}

/* the tints of lp cut to [a, b): a tile's key changes with its part alone */
static void tints_within(DAW_LANE_TINT *to, const DAW_LANE_TINT *from,
                         int64_t a, int64_t b) {
  for (int i = 0; i < DAW_LANE_TINTS; i++) {
    to[i] = from[i];
    to[i].a = to[i].a < a ? a : to[i].a;
    to[i].b = to[i].b > b ? b : to[i].b;

    if (to[i].b <= to[i].a || !to[i].rgba[3]) {
      to[i] = (DAW_LANE_TINT){0};
    }
  }
}

/* the lanes as tiles: tile j of the timeline its columns [j `tile_cols`, j
 * tile_cols + tile_cols) from the view's left (as the columns go: its ticks'
 * phase in a column kept), painted from a view of its own whose left is its
 * first column */
static void lanes_tiled(SCREEN *screen, int cell_w, int ch, int64_t play,
                        const DAW_CLIP *sel) {
  DAW_SCREEN_PX *lanes_px = &screen->px;
  const DAW_ARR_VIEW *view = &screen->view;
  const int rows = screen->lane_rows;
  int tile_cols = (DAW_SCREEN_TILE_PX + cell_w - 1) / cell_w;
  tile_cols = tile_cols < 8 ? 8 : (tile_cols > 1024 ? 1024 : tile_cols);
  const int tw = tile_cols * cell_w;
  const int64_t left = view->left < 0 ? 0 : view->left;
  const int64_t phase = left % view->zoom;
  const int64_t col0 = left / view->zoom;
  const int64_t j0 = col0 / tile_cols;
  const int64_t j1 = (col0 + screen->tl_w - 1) / tile_cols;
  const int nj = (int)(j1 - j0 + 1);

  if ((size_t)nj * (size_t)tw > (size_t)lanes_px->lines_cap) {
    uint8_t *bytes = realloc(lanes_px->lines, (size_t)nj * (size_t)tw);
    if (!bytes) {
      return;
    }

    lanes_px->lines = bytes;
    lanes_px->lines_cap = nj * tw;
  }

  lanes_px->frame++;
  const DAW_ARR_GRID step = daw_screen_grid(screen);
  const uint64_t seed = tile_seed(screen, cell_w, ch);
  uint64_t jkey[64];

  if (nj > (int)(sizeof jkey / sizeof *jkey)) {
    return;
  }

  for (int j = 0; j < nj; j++) {
    /* each tile's grid, the same down the lanes */
    DAW_ARR_VIEW tv = *view;
    tv.left = phase + (j0 + j) * tile_cols * view->zoom;
    uint8_t cols[1024] = {0};
    uint8_t *lines = lanes_px->lines + (size_t)j * (size_t)tw;

    daw_screen_grid_lines(screen, &tv, step, tile_cols, cols);
    daw_lane_grid_px(screen->p, &tv, step, cols, tile_cols, cell_w, tw, lines);
    jkey[j] = daw_lane_hash(daw_lane_hash(seed, &tv.left, sizeof tv.left),
                            lines, (size_t)tw);
  }

  for (int k = 0; k < screen->n_lanes; k++) {
    const DAW_ARR_LANE *one_lane = &screen->lanes[k];
    const int row0 = one_lane->row - view->top;
    const int a = row0 < 0 ? 0 : row0;
    const int b = row0 + one_lane->h > rows ? rows : row0 + one_lane->h;

    if (b <= a) {
      continue;
    }

    DAW_LANE_PAINT paint;
    lane_paint_of(screen, k, view, tw, cell_w, ch, play, sel, &paint);

    DAW_LANE_TINT all[DAW_LANE_TINTS];
    memcpy(all, paint.tint, sizeof all);
    memset(paint.tint, 0, sizeof paint.tint);
    /* which lane too, not only what it shows: a tile is put in one place,
     * so two lanes alike (a layer of the same notes in the group's
     * colour) each need their own -- one shared, the other went blank */
    uint64_t lane = daw_lane_key(&paint, DAW_FNV_BASIS);

    lane = daw_lane_hash(lane, &one_lane->track, sizeof one_lane->track);
    lane = daw_lane_hash(lane, &one_lane->take, sizeof one_lane->take);

    for (int j = 0; j < nj; j++) {
      DAW_ARR_VIEW tv = *view;
      tv.left = phase + (j0 + j) * tile_cols * view->zoom;
      tints_within(paint.tint, all, tv.left,
                   tv.left + (int64_t)tile_cols * view->zoom);
      uint64_t key = daw_lane_hash(lane, &jkey[j], sizeof jkey[j]);

      key = daw_lane_hash(key, paint.tint, sizeof paint.tint);
      key = key ? key : 1;
      int i = tile_find(lanes_px, key);

      if (i < 0) {
        if ((i = tile_room(lanes_px)) < 0) {
          continue; /* more in view than tiles: this one blank */
        }

        DAW_SCREEN_TILE *tile = &lanes_px->tile[i];
        tile->key = 0; /* until it's painted */

        if (!tile->img &&
            !(tile->img = ctui_gfx_kitty_image_new(IMG_TILE + (unsigned)i))) {
          continue;
        }

        unsigned char *px =
            ctui_gfx_kitty_image_begin(tile->img, tw, paint.h, 0);
        if (!px) {
          continue; /* the terminal's behind: next frame */
        }

        paint.view = &tv;
        paint.lines = lanes_px->lines + (size_t)j * (size_t)tw;
        daw_lane_paint(&paint, px);
        ctui_gfx_kitty_image_commit(tile->img, 1, 1, 0, 0, Z_LANE);
        lanes_px->tile_bytes -= tile->bytes;
        tile->bytes = (size_t)tw * (size_t)paint.h * 4;
        lanes_px->tile_bytes += tile->bytes;
        tile->key = key;
        tile->put = 0; /* new pixels: put again */
      }

      DAW_SCREEN_TILE *tile = &lanes_px->tile[i];
      /* its columns in view, their crop */
      const int64_t c0 =
          (j0 + j) * tile_cols > col0 ? (j0 + j) * tile_cols : col0;
      tile->used = lanes_px->frame;
      /* the lanes' layer's spill row or column: the put goes with the
       * layer */
      const int spill =
          screen->glide.ext && (a == rows - 1 || c0 - col0 == screen->tl_w - 1);
      const int64_t end = (j0 + j + 1) * tile_cols;
      const int64_t ve = col0 + screen->tl_w;
      const int64_t col1 = end < ve ? end : ve;
      const int at[8] = {screen->lane_row + a + DAW_SCREEN_BAR_H + 1,
                         screen->tl_col + 1 + (int)(c0 - col0),
                         (int)(col1 - c0),
                         b - a,
                         (int)(c0 - (j0 + j) * tile_cols) * cell_w,
                         (a - row0) * ch,
                         (int)(col1 - c0) * cell_w,
                         (b - a) * ch};

      if (tile->put && tile->spill == spill &&
          !memcmp(tile->at, at, sizeof at)) {
        continue;
      }

      if (tile->put && tile->spill != spill) {
        tile_hide(lanes_px, i); /* another placement id: the old one goes */
      }

      tile->spill = spill;
      tile->put = ctui_gfx_kitty_put_src(IMG_TILE + (unsigned)i,
                                         1 | (spill ? CTUI_GFX_PUT_SPILL : 0),
                                         at[0], at[1], at[2], at[3], Z_LANE,
                                         at[4], at[5], at[6], at[7]) == 0;
      memcpy(tile->at, at, sizeof at);
    }
  }

  for (int i = 0; i < DAW_SCREEN_TILES; i++) {
    if (lanes_px->tile[i].used != lanes_px->frame) {
      tile_hide(lanes_px, i);
    }
  }

  /* past the budget: the ones shown longest ago go */
  while (lanes_px->tile_bytes > DAW_SCREEN_TILE_BYTES) {
    const int i = tile_room(lanes_px);
    if (i < 0 || !lanes_px->tile[i].key) {
      break;
    }

    tile_drop(lanes_px, i);
  }
}

static void marks(SCREEN *screen, int cell_w, int ch, int64_t play);

void daw_screen_lanes_gfx(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp) {
  (void)comp;
  SCREEN *screen = self->widget_data;
  DAW_SCREEN_PX *lanes_px = &screen->px;

  daw_screen_detail_gfx(screen);
  if (!daw_screen_lanes_on(screen)) {
    hide_from(screen, 0);
    tiles_hide(lanes_px, 0);
    mark_hide(&lanes_px->cursor, IMG_CURSOR);
    mark_hide(&lanes_px->playhead, IMG_PLAYHEAD);

    return;
  }

  int cell_w = 0;
  int ch = 0;
  ctui_drawn_cell_px(&cell_w, &ch);
  const DAW_ARR_VIEW *view = &screen->view;
  const int w = screen->tl_w * cell_w;
  const int rows = screen->lane_rows;
  const int64_t play = daw_tempo_map_tick(&screen->p->tempo, screen->st.frame);
  const DAW_CLIP *sel = screen->lane_take < 0 ? daw_screen_clip(screen)
                                              : daw_screen_take_clip(screen);
  const int tiled = ctui_gfx_kitty_put_src_ok();

  if (tiled != lanes_px->tiled) {
    hide_from(screen, 0);
    tiles_hide(lanes_px, 1);
    lanes_px->tiled = tiled;
  }

  if (tiled) {
    daw_screen_glide_begin(screen);
    lanes_tiled(screen, cell_w, ch, play, sel);
    marks(screen, cell_w, ch, play);
    daw_screen_glide_end(screen);

    return;
  }

  if (w > lanes_px->lines_cap) {
    uint8_t *bytes = realloc(lanes_px->lines, (size_t)w);
    if (!bytes) {
      return;
    }

    lanes_px->lines = bytes;
    lanes_px->lines_cap = w;
  }

  const DAW_ARR_GRID step = daw_screen_grid(screen);
  uint8_t cols[1024] = {0};
  const int ncols = screen->tl_w < 1024 ? screen->tl_w : 1024;

  daw_screen_grid_lines(screen, view, step, ncols, cols);
  daw_lane_grid_px(screen->p, view, step, cols, ncols, cell_w, w,
                   lanes_px->lines);
  const uint64_t seed = seed_of(screen, w);
  int slot = 0;

  for (int k = 0; k < screen->n_lanes && slot < DAW_SCREEN_LANE_IMAGES; k++) {
    const DAW_ARR_LANE *lane = &screen->lanes[k];
    const int row0 = lane->row - view->top;
    const int a = row0 < 0 ? 0 : row0;
    const int b = row0 + lane->h > rows ? rows : row0 + lane->h;

    if (b <= a) {
      continue;
    }

    DAW_LANE_PAINT paint;
    lane_paint_of(screen, k, view, w, cell_w, ch, play, sel, &paint);
    paint.y0 = (a - row0) * ch;
    paint.vis_h = (b - a) * ch;
    paint.lines = lanes_px->lines;
    DAW_SCREEN_LANE_IMG *image = &lanes_px->img[slot];
    const unsigned id = IMG_LANE + (unsigned)slot;
    slot++;
    /* moved with nothing changed on it: put again */
    const uint64_t key =
        daw_lane_hash(daw_lane_key(&paint, seed), &a, sizeof a);

    if (image->shown && image->key == key) {
      continue;
    }

    if (!image->img && !(image->img = ctui_gfx_kitty_image_new(id))) {
      continue;
    }

    unsigned char *px =
        ctui_gfx_kitty_image_begin(image->img, w, paint.vis_h, 0);
    if (!px) {
      continue; /* the terminal's behind: the key stays old, next frame */
    }

    daw_lane_paint(&paint, px);
    ctui_gfx_kitty_image_commit(
        image->img, screen->lane_row + a + DAW_SCREEN_BAR_H + 1,
        screen->tl_col + 1, screen->tl_w, b - a, Z_LANE);
    image->shown = 1;
    image->key = key;
  }

  hide_from(screen, slot);
  marks(screen, cell_w, ch, play);
}

/* the cursor down the selected lane, the playhead down them all */
static void marks(SCREEN *screen, int cell_w, int ch, int64_t play) {
  DAW_SCREEN_PX *lanes_px = &screen->px;
  const DAW_ARR_VIEW *view = &screen->view;
  const int rows = screen->lane_rows;
  const int at = daw_arr_lane_find(screen->lanes, screen->n_lanes,
                                   screen->track, screen->lane_take);
  int crow = 0;
  int crows = 0;

  if (at >= 0) {
    const int row0 = screen->lanes[at].row - view->top;
    const int e = row0 + screen->lanes[at].h;

    crow = row0 < 0 ? 0 : row0;
    crows = (e > rows ? rows : e) - crow;
    crows = crow >= rows - screen->glide.ext ? 0 : crows; /* the spill row's */
  }

  mark_place(screen, &lanes_px->cursor, IMG_CURSOR, at >= 0, screen->cursor,
             screen->lane_row + crow, crows,
             screen->pane == PANE_ARRANGE
                 ? daw_ui_pal_get(DAW_PAL_WHITE)
                 : screen->look.color[CTUI_LOOK_ACCENT],
             cell_w, ch, Z_LANE + 1);
  mark_place(screen, &lanes_px->playhead, IMG_PLAYHEAD, screen->st.playing,
             play, screen->lane_row, rows, screen->look.color[CTUI_LOOK_ACCENT],
             cell_w, ch, Z_LANE + 2);
}

int64_t daw_screen_pointer_tick(const SCREEN *screen,
                                const CTUI_MOUSE_EVENT_DATA *mouse,
                                int tile_cols) {
  int x;
  int y;
  int cell_w = 0;
  int ch = 0;

  if (daw_screen_lanes_pointer(screen, mouse, 0, &x, &y) &&
      ctui_drawn_cell_px(&cell_w, &ch) == 0) {
    const int64_t tick = daw_lane_px_tick(&screen->view, cell_w, x);
    return tick < 0 ? 0 : tick;
  }

  return daw_arr_col_tick(&screen->view, tile_cols);
}

DAW_ARR_HIT daw_screen_arr_hit(const SCREEN *screen,
                               const CTUI_MOUSE_EVENT_DATA *mouse, int row,
                               int tile_cols) {
  DAW_ARR_HIT hit =
      daw_arr_hit(screen->p, &screen->view, screen->lanes, screen->n_lanes,
                  row - screen->lane_row, tile_cols);
  int x;
  int y;
  int cell_w = 0;
  int ch = 0;

  if (hit.lane < 0 || !daw_screen_lanes_pointer(screen, mouse, 0, &x, &y) ||
      ctui_drawn_cell_px(&cell_w, &ch) != 0) {
    return hit;
  }

  hit.tick = daw_screen_pointer_tick(screen, mouse, tile_cols);
  const DAW_TRACK *track =
      daw_arr_lane_track(screen->p, &screen->lanes[hit.lane]);
  int kind = DAW_ARR_HIT_LANE;

  hit.clip =
      track ? daw_lane_clip_at(track, &screen->view, cell_w, x, &kind) : -1;
  hit.kind = (DAW_ARR_HIT_KIND)kind;
  return hit;
}

int daw_screen_lanes_pointer(const SCREEN *screen,
                             const CTUI_MOUSE_EVENT_DATA *mouse, int lane_top,
                             int *x, int *y) {
  int cell_w = 0;
  int ch = 0;

  if (!daw_screen_lanes_on(screen) || mouse->px < 0 || mouse->py < 0 ||
      ctui_drawn_cell_px(&cell_w, &ch) != 0) {
    return 0;
  }

  *x = mouse->px - screen->tl_col * cell_w;
  *y = mouse->py - lane_top * ch;
  return 1;
}

/* --- a track's height ----------------------------------------------------- */

/* track i's own height (DAW_ARR_LANE_DEF's rows), none when it's that */
static void set_own(SCREEN *screen, int i, int own) {
  own = own < 1 ? 1 : (own > DAW_ARR_TRACK_MAX ? DAW_ARR_TRACK_MAX : own);
  screen->p->tracks[i]->lane_rows = own == DAW_ARR_LANE_DEF ? 0 : own;
}

void daw_screen_track_rows(SCREEN *screen, int dir) {
  int first;
  int last;
  daw_screen_arr_range(screen, &first, &last);

  for (int i = first; i <= last && i < (int)screen->p->n_tracks; i++) {
    if (daw_screen_track_selected(screen, i)) {
      const DAW_TRACK *track = screen->p->tracks[i];
      const int own =
          track->lane_rows > 0 ? track->lane_rows : DAW_ARR_LANE_DEF;

      set_own(screen, i, own + dir);
    }
  }

  screen->reveal = 1;
}

void daw_screen_lane_h(SCREEN *screen, int h, int at) {
  h = h < 1 ? 1 : (h > DAW_ARR_LANE_MAX ? DAW_ARR_LANE_MAX : h);
  daw_screen_lanes_make(screen);
  /* the lane at row at of the lanes' area (-1: the selected one) stays
   * where it is on the screen: the row at the same share down it, or its
   * top */
  int track = screen->track;
  int take = screen->lane_take;
  int y = 0;
  double frac = 0.0;
  const int found_at =
      at >= 0 ? daw_arr_lane_at(screen->p, screen->lanes, screen->n_lanes,
                                at + screen->view.top)
              : -1;

  if (found_at >= 0) {
    track = screen->lanes[found_at].track;
    take = screen->lanes[found_at].take;
    frac = (double)(at + screen->view.top - screen->lanes[found_at].row) /
           screen->lanes[found_at].h;
    y = at;
  }

  else {
    const int j =
        daw_arr_lane_find(screen->lanes, screen->n_lanes, track, take);
    y = j >= 0 ? screen->lanes[j].row - screen->view.top : 0;
  }

  screen->view.lane_h = h;
  daw_screen_lanes_make(screen);
  const int b = daw_arr_lane_find(screen->lanes, screen->n_lanes, track, take);

  if (b >= 0) {
    screen->view.top =
        screen->lanes[b].row + (int)(frac * screen->lanes[b].h) - y;
    screen->view.top = screen->view.top < 0 ? 0 : screen->view.top;
  }

  snprintf(screen->msg, sizeof screen->msg, "Lanes: %d row%s.", h,
           h == 1 ? "" : "s");
}

void daw_screen_lane_fit(SCREEN *screen) {
  const int enlarge = screen->p->lane_zoom ? screen->track : -1;
  const int fit = daw_arr_lane_fit(screen->p, enlarge, screen->lane_rows);

  if (screen->fit_back && screen->view.lane_h == fit) {
    const int back = screen->fit_back;
    screen->fit_back = 0;
    daw_screen_lane_h(screen, back, -1);
    screen->reveal = 1;

    return;
  }

  screen->fit_back = screen->view.lane_h;
  screen->view.lane_h = fit;
  screen->view.top = 0;
  const int need = daw_arr_lanes_height(screen->p, fit, enlarge);

  if (need <= screen->lane_rows) {
    snprintf(screen->msg, sizeof screen->msg,
             "Lanes: %d row%s, every track in view (alt+H again: back).", fit,
             fit == 1 ? "" : "s");
  }

  else {
    snprintf(screen->msg, sizeof screen->msg,
             "Lanes: 1 row, %d of %d in view (alt+H again: back).",
             screen->lane_rows, need);
  }
}

#define EDGE_PX 5 /* of a header's bottom: where a drag sets its height */

int daw_screen_lane_edge(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                         int row, int col) {
  int cell_w = 0;
  int ch = 0;
  const int x = daw_screen_left(screen);

  if (mouse->action != CTUI_MOUSE_PRESS || mouse->button != 0 ||
      mouse->py < 0 || col < x || col >= screen->tl_col ||
      ctui_drawn_cell_px(&cell_w, &ch) != 0 || ch <= 0) {
    return 0;
  }

  for (int k = 0; k < screen->n_lanes; k++) {
    const DAW_ARR_LANE *lane = &screen->lanes[k];
    const int end = screen->lane_row + lane->row - screen->view.top + lane->h;
    const int above = end * ch - mouse->py;

    if (lane->slim || lane->take >= 0 || row != end - 1 || above <= 0 ||
        above > EDGE_PX || (lane->h == 1 && col >= x + TRACKS_W - 12)) {
      continue; /* a one-row lane's mute and solo keep their clicks */
    }

    screen->he.on = 1;
    screen->he.track = lane->track;
    screen->he.rows0 = lane->h;
    screen->he.y0 = mouse->py;
    ctui_pointer_shape("ns-resize");

    return 1;
  }

  return 0;
}

int daw_screen_lane_edge_drag(SCREEN *screen,
                              const CTUI_MOUSE_EVENT_DATA *mouse) {
  int cell_w = 0;
  int ch = 0;

  if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0 &&
      mouse->py >= 0 && screen->he.track < (int)screen->p->n_tracks &&
      ctui_drawn_cell_px(&cell_w, &ch) == 0 && ch > 0) {
    const int dy = mouse->py - screen->he.y0;
    const int rows = screen->he.rows0 + (dy + (dy < 0 ? -ch / 2 : ch / 2)) / ch;

    set_own(screen, screen->he.track,
            daw_arr_own_rows(rows, screen->view.lane_h));
    return 1;
  }

  if (mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0) {
    screen->he.on = 0;
    ctui_pointer_shape("default");
  }

  return 1;
}

/* --- how waveforms are drawn ---------------------------------------------- */

#define WAVE_ZOOM_STEP 1.25f
#define WAVE_ZOOM_MAX 64.0f

void daw_screen_wave_zoom(SCREEN *screen, int in) {
  float wave_zoom = screen->p->wave_zoom > 1.0f ? screen->p->wave_zoom : 1.0f;
  wave_zoom = in ? wave_zoom * WAVE_ZOOM_STEP : wave_zoom / WAVE_ZOOM_STEP;
  wave_zoom = wave_zoom > WAVE_ZOOM_MAX ? WAVE_ZOOM_MAX : wave_zoom;
  screen->p->wave_zoom = wave_zoom <= 1.0f ? 0.0f : wave_zoom;
  snprintf(screen->msg, sizeof screen->msg, "Waveforms: %.1fx high.",
           wave_zoom < 1.0f ? 1.0 : (double)wave_zoom);
}

void daw_screen_wave_log(SCREEN *screen) {
  screen->p->wave_log = !screen->p->wave_log;
  snprintf(screen->msg, sizeof screen->msg, "Waveforms: %s.",
           screen->p->wave_log ? "by dB, the last 60" : "linear");
}
