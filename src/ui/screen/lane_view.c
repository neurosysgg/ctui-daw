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

int daw_screen_lanes_on(const SCREEN *s) {
  int cw = 0, ch = 0;
  return s->px.on && !s->mixer && s->tl_w > 0 && s->lane_rows > 0 &&
         daw_screen_look_drawn(s) && ctui_drawn_cell_px(&cw, &ch) == 0 &&
         cw > 0 && ch > 0;
}

void daw_screen_lanes_none(CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  (void)self;
  (void)c;
}

static void mark_hide(DAW_SCREEN_MARK *m, unsigned id) {
  if (m->shown) {
    ctui_gfx_kitty_delete(id);
    m->shown = 0;
  }
}

static void hide_from(SCREEN *s, int slot) {
  for (int i = slot; i < DAW_SCREEN_LANE_IMAGES; i++) {
    if (s->px.img[i].shown) {
      ctui_gfx_kitty_delete(IMG_LANE + (unsigned)i);
      s->px.img[i].shown = 0;
    }
  }
}

/* tile i's put taken away; its pixels stay at the terminal */
static void tile_hide(DAW_SCREEN_PX *ls, int i) {
  if (ls->tile[i].put) {
    ctui_gfx_kitty_unput(IMG_TILE + (unsigned)i,
                         1 | (ls->tile[i].spill ? CTUI_GFX_PUT_SPILL : 0));
    ls->tile[i].put = 0;
  }
}

/* tile i gone, its pixels with it */
static void tile_drop(DAW_SCREEN_PX *ls, int i) {
  DAW_SCREEN_TILE *t = &ls->tile[i];
  if (t->img) {
    ctui_gfx_kitty_image_free(t->img);
    ctui_gfx_kitty_delete(IMG_TILE + (unsigned)i);
  }
  ls->tile_bytes -= t->bytes;
  *t = (DAW_SCREEN_TILE){0};
}

static void tiles_hide(DAW_SCREEN_PX *ls, int drop) {
  for (int i = 0; i < DAW_SCREEN_TILES; i++) {
    if (drop && ls->tile[i].img) {
      tile_drop(ls, i);
    } else {
      tile_hide(ls, i);
    }
  }
}

void daw_screen_lanes_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_LANE_IMAGES; i++) {
    ctui_gfx_kitty_image_free(s->px.img[i].img);
  }
  for (int i = 0; i < DAW_SCREEN_TILES; i++) {
    ctui_gfx_kitty_image_free(s->px.tile[i].img);
  }
  ctui_gfx_kitty_image_free(s->px.cursor.img);
  ctui_gfx_kitty_image_free(s->px.playhead.img);
  free(s->px.lines);
  memset(&s->px, 0, sizeof s->px);
}

/* a thin image: one cell wide, its column of pixels at tick t; rows rows
 * from row of the screen. On a gliding layer's spill column two wide from
 * the layer's last one: its top-left cell inside, it moves with it */
static void mark_place(SCREEN *s, DAW_SCREEN_MARK *m, unsigned id, int on,
                       int64_t t, int row, int rows, const uint8_t rgb[3],
                       int cw, int ch, int z) {
  const int x = on ? daw_lane_tick_px(&s->view, cw, t) : -1;
  if (x < 0 || x >= s->tl_w * cw || rows <= 0) {
    mark_hide(m, id);
    return;
  }
  const int wide = s->glide.ext && x / cw == s->tl_w - 1;
  const int col = x / cw - wide, off = x % cw + wide * cw;
  const unsigned clears = ctui_screen_clears();
  if (m->shown && m->col == col + s->tl_col && m->off == off && m->row == row &&
      m->rows == rows && m->clears == clears && !memcmp(m->rgb, rgb, 3)) {
    return;
  }
  if (!m->img && !(m->img = ctui_gfx_kitty_image_new(id))) {
    return;
  }
  const int ph = rows * ch;
  const int pw = cw * (1 + wide);
  unsigned char *px = ctui_gfx_kitty_image_begin(m->img, pw, ph, 0);
  if (!px) {
    return;
  }
  memset(px, 0, (size_t)pw * (size_t)ph * 4);
  for (int y = 0; y < ph; y++) {
    unsigned char *p = px + ((size_t)y * (size_t)pw + (size_t)off) * 4;
    p[0] = rgb[0];
    p[1] = rgb[1];
    p[2] = rgb[2];
    p[3] = 255;
  }
  ctui_gfx_kitty_image_commit(m->img, row + DAW_SCREEN_BAR_H + 1,
                              col + s->tl_col + 1, 1 + wide, rows, z);
  m->shown = 1;
  m->col = col + s->tl_col;
  m->off = off;
  m->row = row;
  m->rows = rows;
  m->clears = clears;
  memcpy(m->rgb, rgb, 3);
}

/* what every lane's picture depends on */
static uint64_t seed_of(const SCREEN *s, int w) {
  const DAW_ARR_VIEW *v = &s->view;
  uint64_t h = DAW_FNV_BASIS;
  h = daw_lane_hash(h, &v->left, sizeof v->left);
  h = daw_lane_hash(h, &v->zoom, sizeof v->zoom);
  h = daw_lane_hash(h, s->px.lines, (size_t)w);
  const unsigned clears = ctui_screen_clears();
  h = daw_lane_hash(h, &clears, sizeof clears);
  h = daw_lane_hash(h, &s->look_serial, sizeof s->look_serial);
  h = daw_lane_hash(h, &s->tl_col, sizeof s->tl_col);
  h = daw_lane_hash(h, &s->lane_row, sizeof s->lane_row);
  h = daw_lane_hash(h, &s->auto_mode, sizeof s->auto_mode);
  h = daw_lane_hash(h, &s->p->wave_zoom, sizeof s->p->wave_zoom);
  h = daw_lane_hash(h, &s->p->wave_log, sizeof s->p->wave_log);
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  for (const DAW_TEMPO_SEG *g = m->segs; g; g = daw_tempo_map_next(m, g)) {
    h = daw_lane_hash(h, &g->tick, sizeof g->tick);
    h = daw_lane_hash(h, &g->rate, sizeof g->rate);
  }
  return h;
}

static void tints(const SCREEN *s, int k, DAW_LANE_PAINT *lp, int64_t play) {
  const DAW_ARR_LANE *L = &s->lanes[k];
  int n = 0;
  if (L->take < 0 && daw_screen_range_tint(s, L->track, &lp->tint[n])) {
    n++;
  }
  if (s->cd.on && s->cd.moved) {
    const int to =
        s->cd.take >= 0
            ? daw_arr_lane_find(s->lanes, s->n_lanes, s->cd.track, s->cd.take)
            : daw_arr_lane_of(s->lanes, s->n_lanes, s->cd.to_track);
    if (to == k) {
      lp->tint[n++] =
          (DAW_LANE_TINT){s->cd.to_start, s->cd.to_end, {0, 0, 0, 90}};
      memcpy(lp->tint[n - 1].rgba, daw_ui_pal_get(DAW_PAL_WHITE), 3);
    }
  }
  if (s->st.recording && L->take < 0 &&
      daw_screen_recording(s, s->p->tracks[L->track]->id)) {
    lp->tint[n++] = (DAW_LANE_TINT){
        daw_tempo_map_tick(&s->p->tempo, s->st.rec_from), play, {0, 0, 0, 110}};
    daw_ui_pal((const unsigned char[3]){0xe0, 0x30, 0x30},
               lp->tint[n - 1].rgba);
  }
}

/* lane k's painting as v shows it, w px wide, the whole lane's height */
static void lane_paint_of(const SCREEN *s, int k, const DAW_ARR_VIEW *v, int w,
                          int cw, int ch, int64_t play, const DAW_CLIP *sel,
                          DAW_LANE_PAINT *lp) {
  const DAW_ARR_LANE *L = &s->lanes[k];
  const unsigned char *txt = s->look.color[CTUI_LOOK_TEXT];
  *lp = (DAW_LANE_PAINT){.p = s->p,
                         .view = v,
                         .lane = L,
                         .w = w,
                         .h = L->h * ch,
                         .cw = cw,
                         .ch = ch,
                         .y0 = 0,
                         .vis_h = L->h * ch,
                         .line_bar = {txt[0], txt[1], txt[2], 64},
                         .line_fine = {txt[0], txt[1], txt[2], 26}};
  lp->selected = L->track == s->track && L->take == s->lane_take ? sel : NULL;
  lp->fade_held =
      s->cd.on && lp->selected && lp->selected == s->cd.clip ? s->cd.fade : 0;
  daw_screen_lane_inks(s, L->track, &lp->ink, &lp->ink_sel, &lp->ink_muted);
  if (!s->p->tracks[L->track]->frozen) {
    lp->clip_ink = daw_screen_clip_ink;
    lp->ink_user = (void *)s;
  }
  tints(s, k, lp, play);
  DAW_TRACK *t = s->p->tracks[L->track];
  if (s->auto_mode && L->take < 0 && !L->slim) {
    const DAW_ENVELOPE *e = daw_ui_env_shown(t);
    if (e) {
      const int dim = !e->n_points || e->off;
      memcpy(lp->env_ink,
             s->look.color[dim ? CTUI_LOOK_DISABLED : CTUI_LOOK_ACCENT], 3);
      lp->env = e;
      lp->env_track = t;
    }
  }
}

/* --- tiles ---------------------------------------------------------------- */

/* what every tile's picture depends on but its lane and place */
static uint64_t tile_seed(const SCREEN *s, int cw, int ch) {
  const DAW_ARR_VIEW *v = &s->view;
  uint64_t h = DAW_FNV_BASIS;
  h = daw_lane_hash(h, &v->zoom, sizeof v->zoom);
  h = daw_lane_hash(h, &cw, sizeof cw);
  h = daw_lane_hash(h, &ch, sizeof ch);
  const unsigned clears = ctui_screen_clears();
  h = daw_lane_hash(h, &clears, sizeof clears);
  h = daw_lane_hash(h, &s->look_serial, sizeof s->look_serial);
  h = daw_lane_hash(h, &s->auto_mode, sizeof s->auto_mode);
  h = daw_lane_hash(h, &s->p->wave_zoom, sizeof s->p->wave_zoom);
  h = daw_lane_hash(h, &s->p->wave_log, sizeof s->p->wave_log);
  const DAW_TEMPO_MAP *m = &s->p->tempo;
  for (const DAW_TEMPO_SEG *g = m->segs; g; g = daw_tempo_map_next(m, g)) {
    h = daw_lane_hash(h, &g->tick, sizeof g->tick);
    h = daw_lane_hash(h, &g->rate, sizeof g->rate);
  }
  return h;
}

/* the tile showing key, -1 none */
static int tile_find(const DAW_SCREEN_PX *ls, uint64_t key) {
  for (int i = 0; i < DAW_SCREEN_TILES; i++) {
    if (ls->tile[i].key == key) {
      return i;
    }
  }
  return -1;
}

/* a tile to paint into: an empty one, else the one shown longest ago (not
 * this frame); -1 none */
static int tile_room(const DAW_SCREEN_PX *ls) {
  int best = -1;
  for (int i = 0; i < DAW_SCREEN_TILES; i++) {
    const DAW_SCREEN_TILE *t = &ls->tile[i];
    if (!t->key) {
      return i;
    }
    if (t->used != ls->frame &&
        (best < 0 || ls->frame - t->used > ls->frame - ls->tile[best].used)) {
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

/* the lanes as tiles: tile j of the timeline its columns [j tc, j tc + tc)
 * from the view's left (as the columns go: its ticks' phase in a column
 * kept), painted from a view of its own whose left is its first column */
static void lanes_tiled(SCREEN *s, int cw, int ch, int64_t play,
                        const DAW_CLIP *sel) {
  DAW_SCREEN_PX *ls = &s->px;
  const DAW_ARR_VIEW *v = &s->view;
  const int rows = s->lane_rows;
  int tc = (DAW_SCREEN_TILE_PX + cw - 1) / cw;
  tc = tc < 8 ? 8 : (tc > 1024 ? 1024 : tc);
  const int tw = tc * cw;
  const int64_t left = v->left < 0 ? 0 : v->left;
  const int64_t phase = left % v->zoom, col0 = left / v->zoom;
  const int64_t j0 = col0 / tc, j1 = (col0 + s->tl_w - 1) / tc;
  const int nj = (int)(j1 - j0 + 1);
  if ((size_t)nj * (size_t)tw > (size_t)ls->lines_cap) {
    uint8_t *b = realloc(ls->lines, (size_t)nj * (size_t)tw);
    if (!b) {
      return;
    }
    ls->lines = b;
    ls->lines_cap = nj * tw;
  }
  ls->frame++;
  const DAW_ARR_GRID step = daw_screen_grid(s);
  const uint64_t seed = tile_seed(s, cw, ch);
  uint64_t jkey[64];
  if (nj > (int)(sizeof jkey / sizeof *jkey)) {
    return;
  }
  for (int j = 0; j < nj; j++) { /* each tile's grid, the same down the lanes */
    DAW_ARR_VIEW tv = *v;
    tv.left = phase + (j0 + j) * tc * v->zoom;
    uint8_t cols[1024] = {0};
    uint8_t *lines = ls->lines + (size_t)j * (size_t)tw;
    daw_screen_grid_lines(s, &tv, step, tc, cols);
    daw_lane_grid_px(s->p, &tv, step, cols, tc, cw, tw, lines);
    jkey[j] = daw_lane_hash(daw_lane_hash(seed, &tv.left, sizeof tv.left),
                            lines, (size_t)tw);
  }
  for (int k = 0; k < s->n_lanes; k++) {
    const DAW_ARR_LANE *L = &s->lanes[k];
    const int r0 = L->row - v->top;
    const int a = r0 < 0 ? 0 : r0, b = r0 + L->h > rows ? rows : r0 + L->h;
    if (b <= a) {
      continue;
    }
    DAW_LANE_PAINT lp;
    lane_paint_of(s, k, v, tw, cw, ch, play, sel, &lp);
    DAW_LANE_TINT all[DAW_LANE_TINTS];
    memcpy(all, lp.tint, sizeof all);
    memset(lp.tint, 0, sizeof lp.tint);
    /* which lane too, not only what it shows: a tile is put in one place,
     * so two lanes alike (a layer of the same notes in the group's
     * colour) each need their own -- one shared, the other went blank */
    uint64_t lane = daw_lane_key(&lp, DAW_FNV_BASIS);
    lane = daw_lane_hash(lane, &L->track, sizeof L->track);
    lane = daw_lane_hash(lane, &L->take, sizeof L->take);
    for (int j = 0; j < nj; j++) {
      DAW_ARR_VIEW tv = *v;
      tv.left = phase + (j0 + j) * tc * v->zoom;
      tints_within(lp.tint, all, tv.left, tv.left + (int64_t)tc * v->zoom);
      uint64_t key = daw_lane_hash(lane, &jkey[j], sizeof jkey[j]);
      key = daw_lane_hash(key, lp.tint, sizeof lp.tint);
      key = key ? key : 1;
      int i = tile_find(ls, key);
      if (i < 0) {
        if ((i = tile_room(ls)) < 0) {
          continue; /* more in view than tiles: this one blank */
        }
        DAW_SCREEN_TILE *t = &ls->tile[i];
        t->key = 0; /* until it's painted */
        if (!t->img &&
            !(t->img = ctui_gfx_kitty_image_new(IMG_TILE + (unsigned)i))) {
          continue;
        }
        unsigned char *px = ctui_gfx_kitty_image_begin(t->img, tw, lp.h, 0);
        if (!px) {
          continue; /* the terminal's behind: next frame */
        }
        lp.view = &tv;
        lp.lines = ls->lines + (size_t)j * (size_t)tw;
        daw_lane_paint(&lp, px);
        ctui_gfx_kitty_image_commit(t->img, 1, 1, 0, 0, Z_LANE);
        ls->tile_bytes -= t->bytes;
        t->bytes = (size_t)tw * (size_t)lp.h * 4;
        ls->tile_bytes += t->bytes;
        t->key = key;
        t->put = 0; /* new pixels: put again */
      }
      DAW_SCREEN_TILE *t = &ls->tile[i];
      /* its columns in view, their crop */
      const int64_t c0 = (j0 + j) * tc > col0 ? (j0 + j) * tc : col0;
      t->used = ls->frame;
      /* the lanes' layer's spill row or column: the put goes with the
       * layer */
      const int spill =
          s->glide.ext && (a == rows - 1 || c0 - col0 == s->tl_w - 1);
      const int64_t e = (j0 + j + 1) * tc, ve = col0 + s->tl_w;
      const int64_t c1 = e < ve ? e : ve;
      const int at[8] = {s->lane_row + a + DAW_SCREEN_BAR_H + 1,
                         s->tl_col + 1 + (int)(c0 - col0),
                         (int)(c1 - c0),
                         b - a,
                         (int)(c0 - (j0 + j) * tc) * cw,
                         (a - r0) * ch,
                         (int)(c1 - c0) * cw,
                         (b - a) * ch};
      if (t->put && t->spill == spill && !memcmp(t->at, at, sizeof at)) {
        continue;
      }
      if (t->put && t->spill != spill) {
        tile_hide(ls, i); /* another placement id: the old one goes */
      }
      t->spill = spill;
      t->put = ctui_gfx_kitty_put_src(IMG_TILE + (unsigned)i,
                                      1 | (spill ? CTUI_GFX_PUT_SPILL : 0),
                                      at[0], at[1], at[2], at[3], Z_LANE, at[4],
                                      at[5], at[6], at[7]) == 0;
      memcpy(t->at, at, sizeof at);
    }
  }
  for (int i = 0; i < DAW_SCREEN_TILES; i++) {
    if (ls->tile[i].used != ls->frame) {
      tile_hide(ls, i);
    }
  }
  /* past the budget: the ones shown longest ago go */
  while (ls->tile_bytes > DAW_SCREEN_TILE_BYTES) {
    const int i = tile_room(ls);
    if (i < 0 || !ls->tile[i].key) {
      break;
    }
    tile_drop(ls, i);
  }
}

static void marks(SCREEN *s, int cw, int ch, int64_t play);

void daw_screen_lanes_gfx(CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  (void)c;
  SCREEN *s = self->widget_data;
  DAW_SCREEN_PX *ls = &s->px;
  daw_screen_detail_gfx(s);
  if (!daw_screen_lanes_on(s)) {
    hide_from(s, 0);
    tiles_hide(ls, 0);
    mark_hide(&ls->cursor, IMG_CURSOR);
    mark_hide(&ls->playhead, IMG_PLAYHEAD);
    return;
  }
  int cw = 0, ch = 0;
  ctui_drawn_cell_px(&cw, &ch);
  const DAW_ARR_VIEW *v = &s->view;
  const int w = s->tl_w * cw, rows = s->lane_rows;
  const int64_t play = daw_tempo_map_tick(&s->p->tempo, s->st.frame);
  const DAW_CLIP *sel =
      s->lane_take < 0 ? daw_screen_clip(s) : daw_screen_take_clip(s);
  const int tiled = ctui_gfx_kitty_put_src_ok();
  if (tiled != ls->tiled) {
    hide_from(s, 0);
    tiles_hide(ls, 1);
    ls->tiled = tiled;
  }
  if (tiled) {
    daw_screen_glide_begin(s);
    lanes_tiled(s, cw, ch, play, sel);
    marks(s, cw, ch, play);
    daw_screen_glide_end(s);
    return;
  }
  if (w > ls->lines_cap) {
    uint8_t *b = realloc(ls->lines, (size_t)w);
    if (!b) {
      return;
    }
    ls->lines = b;
    ls->lines_cap = w;
  }
  const DAW_ARR_GRID step = daw_screen_grid(s);
  uint8_t cols[1024] = {0};
  const int ncols = s->tl_w < 1024 ? s->tl_w : 1024;
  daw_screen_grid_lines(s, v, step, ncols, cols);
  daw_lane_grid_px(s->p, v, step, cols, ncols, cw, w, ls->lines);
  const uint64_t seed = seed_of(s, w);
  int slot = 0;
  for (int k = 0; k < s->n_lanes && slot < DAW_SCREEN_LANE_IMAGES; k++) {
    const DAW_ARR_LANE *L = &s->lanes[k];
    const int r0 = L->row - v->top;
    const int a = r0 < 0 ? 0 : r0, b = r0 + L->h > rows ? rows : r0 + L->h;
    if (b <= a) {
      continue;
    }
    DAW_LANE_PAINT lp;
    lane_paint_of(s, k, v, w, cw, ch, play, sel, &lp);
    lp.y0 = (a - r0) * ch;
    lp.vis_h = (b - a) * ch;
    lp.lines = ls->lines;
    DAW_SCREEN_LANE_IMG *im = &ls->img[slot];
    const unsigned id = IMG_LANE + (unsigned)slot;
    slot++;
    /* moved with nothing changed on it: put again */
    const uint64_t key = daw_lane_hash(daw_lane_key(&lp, seed), &a, sizeof a);
    if (im->shown && im->key == key) {
      continue;
    }
    if (!im->img && !(im->img = ctui_gfx_kitty_image_new(id))) {
      continue;
    }
    unsigned char *px = ctui_gfx_kitty_image_begin(im->img, w, lp.vis_h, 0);
    if (!px) {
      continue; /* the terminal's behind: the key stays old, next frame */
    }
    daw_lane_paint(&lp, px);
    ctui_gfx_kitty_image_commit(im->img, s->lane_row + a + DAW_SCREEN_BAR_H + 1,
                                s->tl_col + 1, s->tl_w, b - a, Z_LANE);
    im->shown = 1;
    im->key = key;
  }
  hide_from(s, slot);
  marks(s, cw, ch, play);
}

/* the cursor down the selected lane, the playhead down them all */
static void marks(SCREEN *s, int cw, int ch, int64_t play) {
  DAW_SCREEN_PX *ls = &s->px;
  const DAW_ARR_VIEW *v = &s->view;
  const int rows = s->lane_rows;
  const int ks =
      daw_arr_lane_find(s->lanes, s->n_lanes, s->track, s->lane_take);
  int crow = 0, crows = 0;
  if (ks >= 0) {
    const int r0 = s->lanes[ks].row - v->top;
    const int e = r0 + s->lanes[ks].h;
    crow = r0 < 0 ? 0 : r0;
    crows = (e > rows ? rows : e) - crow;
    crows = crow >= rows - s->glide.ext ? 0 : crows; /* the spill row's */
  }
  mark_place(s, &ls->cursor, IMG_CURSOR, ks >= 0, s->cursor, s->lane_row + crow,
             crows,
             s->pane == PANE_ARRANGE ? daw_ui_pal_get(DAW_PAL_WHITE)
                                     : s->look.color[CTUI_LOOK_ACCENT],
             cw, ch, Z_LANE + 1);
  mark_place(s, &ls->playhead, IMG_PLAYHEAD, s->st.playing, play, s->lane_row,
             rows, s->look.color[CTUI_LOOK_ACCENT], cw, ch, Z_LANE + 2);
}

int64_t daw_screen_pointer_tick(const SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                                int tc) {
  int x, y, cw = 0, ch = 0;
  if (daw_screen_lanes_pointer(s, m, 0, &x, &y) &&
      ctui_drawn_cell_px(&cw, &ch) == 0) {
    const int64_t t = daw_lane_px_tick(&s->view, cw, x);
    return t < 0 ? 0 : t;
  }
  return daw_arr_col_tick(&s->view, tc);
}

DAW_ARR_HIT daw_screen_arr_hit(const SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                               int r, int tc) {
  DAW_ARR_HIT h =
      daw_arr_hit(s->p, &s->view, s->lanes, s->n_lanes, r - s->lane_row, tc);
  int x, y, cw = 0, ch = 0;
  if (h.lane < 0 || !daw_screen_lanes_pointer(s, m, 0, &x, &y) ||
      ctui_drawn_cell_px(&cw, &ch) != 0) {
    return h;
  }
  h.tick = daw_screen_pointer_tick(s, m, tc);
  const DAW_TRACK *t = daw_arr_lane_track(s->p, &s->lanes[h.lane]);
  int kind = DAW_ARR_HIT_LANE;
  h.clip = t ? daw_lane_clip_at(t, &s->view, cw, x, &kind) : -1;
  h.kind = (DAW_ARR_HIT_KIND)kind;
  return h;
}

int daw_screen_lanes_pointer(const SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                             int lane_top, int *x, int *y) {
  int cw = 0, ch = 0;
  if (!daw_screen_lanes_on(s) || m->px < 0 || m->py < 0 ||
      ctui_drawn_cell_px(&cw, &ch) != 0) {
    return 0;
  }
  *x = m->px - s->tl_col * cw;
  *y = m->py - lane_top * ch;
  return 1;
}

/* --- a track's height ----------------------------------------------------- */

/* track i's own height (DAW_ARR_LANE_DEF's rows), none when it's that */
static void set_own(SCREEN *s, int i, int own) {
  own = own < 1 ? 1 : (own > DAW_ARR_TRACK_MAX ? DAW_ARR_TRACK_MAX : own);
  s->p->tracks[i]->lane_rows = own == DAW_ARR_LANE_DEF ? 0 : own;
}

void daw_screen_track_rows(SCREEN *s, int dir) {
  int first, last;
  daw_screen_arr_range(s, &first, &last);
  for (int i = first; i <= last && i < (int)s->p->n_tracks; i++) {
    if (daw_screen_track_selected(s, i)) {
      const DAW_TRACK *t = s->p->tracks[i];
      const int own = t->lane_rows > 0 ? t->lane_rows : DAW_ARR_LANE_DEF;
      set_own(s, i, own + dir);
    }
  }
  s->reveal = 1;
}

void daw_screen_lane_h(SCREEN *s, int h, int at) {
  h = h < 1 ? 1 : (h > DAW_ARR_LANE_MAX ? DAW_ARR_LANE_MAX : h);
  daw_screen_lanes_make(s);
  /* the lane at row at of the lanes' area (-1: the selected one) stays
   * where it is on the screen: the row at the same share down it, or its
   * top */
  int track = s->track, take = s->lane_take, y = 0;
  double frac = 0.0;
  const int k =
      at >= 0 ? daw_arr_lane_at(s->p, s->lanes, s->n_lanes, at + s->view.top)
              : -1;
  if (k >= 0) {
    track = s->lanes[k].track;
    take = s->lanes[k].take;
    frac = (double)(at + s->view.top - s->lanes[k].row) / s->lanes[k].h;
    y = at;
  } else {
    const int j = daw_arr_lane_find(s->lanes, s->n_lanes, track, take);
    y = j >= 0 ? s->lanes[j].row - s->view.top : 0;
  }
  s->view.lane_h = h;
  daw_screen_lanes_make(s);
  const int b = daw_arr_lane_find(s->lanes, s->n_lanes, track, take);
  if (b >= 0) {
    s->view.top = s->lanes[b].row + (int)(frac * s->lanes[b].h) - y;
    s->view.top = s->view.top < 0 ? 0 : s->view.top;
  }
  snprintf(s->msg, sizeof s->msg, "Lanes: %d row%s.", h, h == 1 ? "" : "s");
}

void daw_screen_lane_fit(SCREEN *s) {
  const int enlarge = s->p->lane_zoom ? s->track : -1;
  const int fit = daw_arr_lane_fit(s->p, enlarge, s->lane_rows);
  if (s->fit_back && s->view.lane_h == fit) {
    const int back = s->fit_back;
    s->fit_back = 0;
    daw_screen_lane_h(s, back, -1);
    s->reveal = 1;
    return;
  }
  s->fit_back = s->view.lane_h;
  s->view.lane_h = fit;
  s->view.top = 0;
  const int need = daw_arr_lanes_height(s->p, fit, enlarge);
  if (need <= s->lane_rows) {
    snprintf(s->msg, sizeof s->msg,
             "Lanes: %d row%s, every track in view (alt+H again: back).", fit,
             fit == 1 ? "" : "s");
  } else {
    snprintf(s->msg, sizeof s->msg,
             "Lanes: 1 row, %d of %d in view (alt+H again: back).",
             s->lane_rows, need);
  }
}

#define EDGE_PX 5 /* of a header's bottom: where a drag sets its height */

int daw_screen_lane_edge(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                         int col) {
  int cw = 0, ch = 0;
  const int x = daw_screen_left(s);
  if (m->action != CTUI_MOUSE_PRESS || m->button != 0 || m->py < 0 || col < x ||
      col >= s->tl_col || ctui_drawn_cell_px(&cw, &ch) != 0 || ch <= 0) {
    return 0;
  }
  for (int k = 0; k < s->n_lanes; k++) {
    const DAW_ARR_LANE *L = &s->lanes[k];
    const int end = s->lane_row + L->row - s->view.top + L->h;
    const int above = end * ch - m->py;
    if (L->slim || L->take >= 0 || r != end - 1 || above <= 0 ||
        above > EDGE_PX || (L->h == 1 && col >= x + TRACKS_W - 12)) {
      continue; /* a one-row lane's mute and solo keep their clicks */
    }
    s->he.on = 1;
    s->he.track = L->track;
    s->he.rows0 = L->h;
    s->he.y0 = m->py;
    ctui_pointer_shape("ns-resize");
    return 1;
  }
  return 0;
}

int daw_screen_lane_edge_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  int cw = 0, ch = 0;
  if (m->action == CTUI_MOUSE_MOTION && m->button == 0 && m->py >= 0 &&
      s->he.track < (int)s->p->n_tracks && ctui_drawn_cell_px(&cw, &ch) == 0 &&
      ch > 0) {
    const int dy = m->py - s->he.y0;
    const int rows = s->he.rows0 + (dy + (dy < 0 ? -ch / 2 : ch / 2)) / ch;
    set_own(s, s->he.track, daw_arr_own_rows(rows, s->view.lane_h));
    return 1;
  }
  if (m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
    s->he.on = 0;
    ctui_pointer_shape("default");
  }
  return 1;
}

/* --- how waveforms are drawn ---------------------------------------------- */

#define WAVE_ZOOM_STEP 1.25f
#define WAVE_ZOOM_MAX 64.0f

void daw_screen_wave_zoom(SCREEN *s, int in) {
  float z = s->p->wave_zoom > 1.0f ? s->p->wave_zoom : 1.0f;
  z = in ? z * WAVE_ZOOM_STEP : z / WAVE_ZOOM_STEP;
  z = z > WAVE_ZOOM_MAX ? WAVE_ZOOM_MAX : z;
  s->p->wave_zoom = z <= 1.0f ? 0.0f : z;
  snprintf(s->msg, sizeof s->msg, "Waveforms: %.1fx high.",
           z < 1.0f ? 1.0 : (double)z);
}

void daw_screen_wave_log(SCREEN *s) {
  s->p->wave_log = !s->p->wave_log;
  snprintf(s->msg, sizeof s->msg, "Waveforms: %s.",
           s->p->wave_log ? "by dB, the last 60" : "linear");
}
