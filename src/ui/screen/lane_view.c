#define _POSIX_C_SOURCE 200809L

/* The Arrangement's lanes in pixels (ui/lanepaint.h paints them): in kitty
 * an image a lane, sent only when its picture changes, so a point dragged
 * sends one lane and not the timeline; the playhead and the cursor thin
 * images of their own, so moving them sends none. All under any cell with
 * a background: a menu covers them, the clips' titles are text over them.
 * Elsewhere arranger.c's cells draw the same lanes. */

#include "engine/hash.h"
#include "screen_internal.h"

#define Z_LANE (CTUI_DRAWN_UNDER_Z - 8)
#define IMG_LANE 0xDA0100u
#define IMG_CURSOR 0xDA00F0u
#define IMG_PLAYHEAD 0xDA00F1u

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

void daw_screen_lanes_free(SCREEN *s) {
  for (int i = 0; i < DAW_SCREEN_LANE_IMAGES; i++) {
    ctui_gfx_kitty_image_free(s->px.img[i].img);
  }
  ctui_gfx_kitty_image_free(s->px.cursor.img);
  ctui_gfx_kitty_image_free(s->px.playhead.img);
  free(s->px.lines);
  memset(&s->px, 0, sizeof s->px);
}

/* a thin image: one cell wide, its column of pixels at tick t; rows rows
 * from row of the screen */
static void mark_place(SCREEN *s, DAW_SCREEN_MARK *m, unsigned id, int on,
                       int64_t t, int row, int rows, const uint8_t rgb[3],
                       int cw, int ch, int z) {
  const int x = on ? daw_lane_tick_px(&s->view, cw, t) : -1;
  if (x < 0 || x >= s->tl_w * cw || rows <= 0) {
    mark_hide(m, id);
    return;
  }
  const int col = x / cw, off = x % cw;
  const unsigned clears = ctui_screen_clears();
  if (m->shown && m->col == col + s->tl_col && m->off == off && m->row == row &&
      m->rows == rows && m->clears == clears && !memcmp(m->rgb, rgb, 3)) {
    return;
  }
  if (!m->img && !(m->img = ctui_gfx_kitty_image_new(id))) {
    return;
  }
  const int ph = rows * ch;
  unsigned char *px = ctui_gfx_kitty_image_begin(m->img, cw, ph, 0);
  if (!px) {
    return;
  }
  memset(px, 0, (size_t)cw * (size_t)ph * 4);
  for (int y = 0; y < ph; y++) {
    unsigned char *p = px + ((size_t)y * (size_t)cw + (size_t)off) * 4;
    p[0] = rgb[0];
    p[1] = rgb[1];
    p[2] = rgb[2];
    p[3] = 255;
  }
  ctui_gfx_kitty_image_commit(m->img, row + DAW_SCREEN_BAR_H + 1,
                              col + s->tl_col + 1, 1, rows, z);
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
          (DAW_LANE_TINT){s->cd.to_start, s->cd.to_end, {0xf4, 0xf4, 0xf4, 90}};
    }
  }
  if (s->st.recording && L->take < 0 &&
      daw_screen_recording(s, s->p->tracks[L->track]->id)) {
    lp->tint[n++] =
        (DAW_LANE_TINT){daw_tempo_map_tick(&s->p->tempo, s->st.rec_from),
                        play,
                        {0xe0, 0x30, 0x30, 110}};
  }
}

void daw_screen_lanes_gfx(CTUI_WIDGET *self, CTUI_COMPOSITOR *c) {
  (void)c;
  SCREEN *s = self->widget_data;
  DAW_SCREEN_PX *ls = &s->px;
  daw_screen_detail_gfx(s);
  if (!daw_screen_lanes_on(s)) {
    hide_from(s, 0);
    mark_hide(&ls->cursor, IMG_CURSOR);
    mark_hide(&ls->playhead, IMG_PLAYHEAD);
    return;
  }
  int cw = 0, ch = 0;
  ctui_drawn_cell_px(&cw, &ch);
  const DAW_ARR_VIEW *v = &s->view;
  const int w = s->tl_w * cw, rows = s->lane_rows;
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
  const int64_t play = daw_tempo_map_tick(&s->p->tempo, s->st.frame);
  const uint64_t seed = seed_of(s, w);
  const unsigned char *txt = s->look.color[CTUI_LOOK_TEXT];
  const DAW_CLIP *sel =
      s->lane_take < 0 ? daw_screen_clip(s) : daw_screen_take_clip(s);
  int slot = 0;
  for (int k = 0; k < s->n_lanes && slot < DAW_SCREEN_LANE_IMAGES; k++) {
    const DAW_ARR_LANE *L = &s->lanes[k];
    const int r0 = L->row - v->top;
    const int a = r0 < 0 ? 0 : r0, b = r0 + L->h > rows ? rows : r0 + L->h;
    if (b <= a) {
      continue;
    }
    DAW_LANE_PAINT lp = {.p = s->p,
                         .view = v,
                         .lane = L,
                         .w = w,
                         .h = L->h * ch,
                         .cw = cw,
                         .ch = ch,
                         .y0 = (a - r0) * ch,
                         .vis_h = (b - a) * ch,
                         .lines = ls->lines,
                         .line_bar = {txt[0], txt[1], txt[2], 64},
                         .line_fine = {txt[0], txt[1], txt[2], 26}};
    lp.selected = L->track == s->track && L->take == s->lane_take ? sel : NULL;
    daw_screen_lane_inks(s, L->track, &lp.ink, &lp.ink_sel, &lp.ink_muted);
    if (!s->p->tracks[L->track]->frozen) {
      lp.clip_ink = daw_screen_clip_ink;
      lp.ink_user = s;
    }
    tints(s, k, &lp, play);
    DAW_TRACK *t = s->p->tracks[L->track];
    if (s->auto_mode && L->take < 0 && !L->slim) {
      const DAW_ENVELOPE *e = daw_ui_env_shown(t);
      if (e) {
        const int dim = !e->n_points || e->off;
        memcpy(lp.env_ink,
               s->look.color[dim ? CTUI_LOOK_DISABLED : CTUI_LOOK_ACCENT], 3);
        lp.env = e;
        lp.env_track = t;
      }
    }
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
  /* the cursor down the selected lane, the playhead down them all */
  const int ks =
      daw_arr_lane_find(s->lanes, s->n_lanes, s->track, s->lane_take);
  int crow = 0, crows = 0;
  if (ks >= 0) {
    const int r0 = s->lanes[ks].row - v->top;
    const int e = r0 + s->lanes[ks].h;
    crow = r0 < 0 ? 0 : r0;
    crows = (e > rows ? rows : e) - crow;
  }
  mark_place(s, &ls->cursor, IMG_CURSOR, ks >= 0, s->cursor, s->lane_row + crow,
             crows,
             s->pane == PANE_ARRANGE ? (const uint8_t[3]){0xf4, 0xf4, 0xf4}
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

static void set_rows(SCREEN *s, int i, int rows) {
  DAW_TRACK *t = s->p->tracks[i];
  rows = rows < 1 ? 1 : (rows > DAW_ARR_TRACK_MAX ? DAW_ARR_TRACK_MAX : rows);
  t->lane_rows = rows == s->view.lane_h ? 0 : rows;
}

void daw_screen_track_rows(SCREEN *s, int dir) {
  int first, last;
  daw_screen_arr_range(s, &first, &last);
  for (int i = first; i <= last && i < (int)s->p->n_tracks; i++) {
    if (daw_screen_track_selected(s, i)) {
      set_rows(s, i, daw_arr_track_rows(s->p->tracks[i], s->view.lane_h) + dir);
    }
  }
  s->reveal = 1;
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
    set_rows(s, s->he.track,
             s->he.rows0 + (dy + (dy < 0 ? -ch / 2 : ch / 2)) / ch);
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
