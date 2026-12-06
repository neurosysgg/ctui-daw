#define _POSIX_C_SOURCE 200809L
#include "screen_internal.h"

#include <math.h>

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
    if (alt && ctrl) {
      daw_screen_tracks_step(s, dir); /* the tracks selected, moved */
      return 1;
    }
    if (alt) {
      int to = daw_screen_clip(s)
                   ? daw_screen_like_lane(s, daw_screen_clip(s), dir)
                   : -1;
      if (to >= 0) {
        daw_screen_move_clip(s, t, daw_screen_clip(s), s->p->tracks[to],
                             daw_screen_clip(s)->start);
      }
      return 1;
    }
    if (!shift) {
      /* through the lanes, the take lanes shown too */
      daw_screen_lanes_make(s);
      const int at =
          daw_arr_lane_find(s->lanes, s->n_lanes, s->track, s->lane_take);
      int to = at + dir;
      while (to >= 0 && to < s->n_lanes && s->lanes[to].slim) {
        to += dir; /* a folded group's tracks: past them */
      }
      if (at >= 0 && to >= 0 && to < s->n_lanes) {
        daw_screen_tracks_one(s);
        daw_screen_select_track(s, s->lanes[to].track);
        s->lane_take = s->lanes[to].take;
        s->reveal = 1;
        return 1;
      }
    }
    if (shift && (s->anchor < 0 || s->picks)) {
      /* a run from here: tracks picked one by one would hide it */
      const int from = s->anchor >= 0 ? s->anchor : s->track;
      daw_screen_tracks_one(s);
      s->anchor = from;
    } else if (!shift) {
      daw_screen_tracks_one(s);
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
      int64_t to = daw_arr_step(s->p, daw_screen_grid(s), c->start, dir);
      daw_screen_move_clip(s, t, c, t, to);
    } else if (ctrl && t) {
      daw_screen_cursor_to(s, daw_arr_clip_edge(t, s->cursor, dir));
    } else {
      daw_screen_cursor_to(
          s, daw_arr_step(s->p, daw_screen_grid(s), s->cursor, dir));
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
    daw_screen_cursor_to(s, 0);
    return 1;
  case CTUI_KEY_END:
    daw_screen_cursor_to(s, s->p->length);
    return 1;
  case CTUI_KEY_ENTER:
    if (daw_screen_sel_take(s)) {
      daw_screen_comp_key(s, ctrl);
    } else if (t && t->kind == DAW_TRACK_GROUP) {
      daw_screen_do_fold(s, s->track);
    } else if (daw_screen_clip(s)) {
      daw_screen_roll_open(s, daw_screen_clip(s)); /* its notes */
    }
    return 1;
  case CTUI_KEY_DELETE:
    if (daw_screen_sel_take(s)) {
      daw_screen_delete_take(s, ctrl);
    } else if (ctrl) {
      daw_screen_delete_tracks(s);
    } else {
      daw_screen_delete_clip(s);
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
    if (daw_screen_sel_take(s)) {
      daw_screen_delete_take(s, ctrl);
    } else if (ctrl) {
      daw_screen_delete_tracks(s);
    } else {
      daw_screen_delete_clip(s);
    }
    return 1;
  case 0x03: /* ctrl+C */
  case 0x18: /* ctrl+X */
    daw_screen_copy_clip(s, k->ch == 0x18);
    return 1;
  case '0': /* Ableton's clip activator */
    daw_screen_mute_clip(s);
    return 1;
  case 0x16: /* ctrl+V */
    daw_screen_paste(s);
    return 1;
  case 0x04: /* ctrl+D */
    daw_screen_duplicate(s);
    return 1;
  case 0x05: /* ctrl+E */
    daw_screen_do_split(s);
    return 1;
  case 0x0d: /* ctrl+shift+M (kitty's: ctrl+M alone is Enter elsewhere) */
    if (shift) {
      daw_screen_new_clip(s);
    }
    return 1;
  case 0x14: /* ctrl+T, ctrl+shift+T; ctrl+alt+T a return (Ableton's) */
    if (k->mods & CTUI_MOD_ALT) {
      daw_screen_new_return(s);
    } else {
      daw_screen_new_track(s, shift ? DAW_TRACK_MIDI : DAW_TRACK_AUDIO);
    }
    return 1;
  case 0x07: /* ctrl+G */
    daw_screen_group(s);
    return 1;
  case 0x12: /* ctrl+R; ctrl+shift+R arms the tracks selected */
    if (shift) {
      daw_screen_arm_selected(s);
    } else {
      daw_screen_begin_rename(s);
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
    daw_screen_loop_toggle(s, 0);
    return 1;
  case 0x15: /* ctrl+alt+U: the take lanes */
    if (alt) {
      daw_screen_takes_toggle(s);
    }
    return 1;
  case 0x06: /* ctrl+F */
    s->follow = !s->follow;
    snprintf(s->msg, sizeof s->msg, "Follow the playhead: %s",
             s->follow ? "on" : "off");
    return 1;
  case 'g':
  case 'G':
    if (!alt) {
      return 0;
    }
    daw_screen_wave_log(s);
    return 1;
  case 'h':
  case 'H':
    if (!alt) {
      return 0;
    }
    daw_screen_lane_fit(s);
    return 1;
  case 'z':
  case 'Z':
    if (!alt) {
      return 0;
    }
    s->p->lane_zoom = !s->p->lane_zoom;
    s->reveal = 1;
    snprintf(s->msg, sizeof s->msg, "Auto Zoom: %s",
             s->p->lane_zoom ? "the selected track enlarged" : "off");
    return 1;
  case '-':
  case '_':
  case '=':
  case '+': {
    const int in = k->ch == '=' || k->ch == '+';
    if (alt && (k->ch == '+' || k->ch == '_' || shift)) {
      daw_screen_track_rows(s, in ? 1 : -1);
      return 1;
    }
    if (alt) {
      s->fit_back = 0;
      daw_screen_lane_h(s, v->lane_h + (in ? 1 : -1), -1);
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
  return daw_arr_lane_at(s->p, s->lanes, s->n_lanes,
                         r - s->lane_row + s->view.top);
}

static void header_click(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int k,
                         int r, int col) {
  const int i = s->lanes[k].track;
  DAW_TRACK *t = s->p->tracks[i];
  const int x = col - daw_screen_left(s);
  const int tri = 1 + s->lanes[k].depth * 2;
  if (s->lanes[k].take >= 0) {
    daw_screen_tracks_one(s);
    daw_screen_select_track(s, i);
    s->lane_take = s->lanes[k].take;
    return;
  }
  s->lane_take = -1;
  /* the second row of an audio or MIDI track's: ●, its monitoring, its
   * input; in automation mode any track's lane name: its chooser */
  const int row2 = r - s->lane_row + s->view.top - s->lanes[k].row == 1;
  if (row2 && s->auto_mode && x >= tri) {
    daw_screen_tracks_one(s);
    daw_screen_select_track(s, i);
    s->n_menu_text = 0;
    daw_screen_auto_lanes_menu(s, m->row + 1, m->col);
    return;
  }
  if (row2 && (t->kind == DAW_TRACK_AUDIO || t->kind == DAW_TRACK_MIDI) &&
      x >= tri) {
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
    daw_screen_do_fold(s, i);
  } else {
    /* ctrl one by one; alt the run (shift too, where the terminal lets it
     * through: kitty keeps shift+click for its own selection) */
    if (m->mods & CTUI_MOD_CTRL) {
      daw_screen_track_pick(s, i);
    } else if (m->mods & (CTUI_MOD_SHIFT | CTUI_MOD_ALT)) {
      daw_screen_track_extend(s, i);
    } else {
      daw_screen_tracks_one(s);
      daw_screen_select_track(s, i);
    }
  }
}

/* a header dragged: the line between tracks it's over, a group's lower
 * half inside it; let go, the tracks go there */
int daw_screen_track_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r) {
  if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
    daw_screen_lanes_make(s);
    const int k = daw_screen_arr_lane_at(s, r);
    const int n_all = (int)daw_project_first_return(s->p);
    s->tmove.moved = 1;
    ctui_pointer_shape("grabbing");
    if (k < 0 || s->lanes[k].track >= n_all) {
      s->tmove.to = n_all;
      s->tmove.parent = -1;
      for (int i = s->n_lanes - 1; i >= 0; i--) {
        if (s->lanes[i].track < n_all) {
          s->tmove.row =
              s->lane_row - s->view.top + s->lanes[i].row + s->lanes[i].h;
          break;
        }
      }
      return 1;
    }
    const DAW_ARR_LANE *L = &s->lanes[k];
    const DAW_TRACK *t = s->p->tracks[L->track];
    const int top = s->lane_row - s->view.top + L->row;
    const int lower = (r - top) * 2 >= L->h;
    if (!lower) {
      s->tmove.to = L->track;
      s->tmove.parent = t->parent;
      s->tmove.row = top;
    } else if (t->kind == DAW_TRACK_GROUP && !t->folded) {
      s->tmove.to = L->track + 1;
      s->tmove.parent = L->track;
      s->tmove.row = top + L->h;
    } else {
      s->tmove.to = daw_arr_subtree_end(s->p, L->track) + 1;
      s->tmove.parent = t->parent;
      s->tmove.row = top + L->h;
    }
    return 1;
  }
  if (m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
    const int moved = s->tmove.moved;
    s->tmove.on = 0;
    ctui_pointer_shape("default");
    if (moved) {
      daw_screen_tracks_to(s, s->tmove.to, s->tmove.parent);
    } else if (s->tmove.alone > 0 && s->tmove.alone <= (int)s->p->n_tracks) {
      daw_screen_tracks_one(s);
      daw_screen_select_track(s, s->tmove.alone - 1);
    }
  }
  return 1;
}

/* the selected audio clip's fade handle under the pointer (pixels only:
 * lanepaint.h's daw_lane_fade_at), taken for a drag; 0 none */
static int fade_press(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                      const DAW_ARR_HIT *h) {
  int cw = 0, ch = 0, x, y;
  if (h->lane < 0 || h->clip < 0 || h->take >= 0 || h->track != s->track ||
      s->lane_take >= 0 || ctui_drawn_cell_px(&cw, &ch) != 0 || cw <= 0 ||
      ch <= 0) {
    return 0;
  }
  DAW_TRACK *t = s->p->tracks[h->track];
  DAW_CLIP *c = t->clips[h->clip];
  const DAW_ARR_LANE *L = &s->lanes[h->lane];
  const int top = s->lane_row + L->row - s->view.top;
  if (!c->sample || t->frozen || c != daw_screen_clip(s) ||
      !daw_screen_lanes_pointer(s, m, top, &x, &y)) {
    return 0;
  }
  const int hpx = L->h * ch, head = daw_lane_head_px(hpx, ch);
  const int k = daw_lane_fade_at(s->p, &s->view, cw, c, head, hpx, x, y);
  if (k < 0) {
    return 0;
  }
  s->cd = (__typeof__(s->cd)){.on = 1,
                              .kind = DAW_ARR_HIT_NONE,
                              .track = h->track,
                              .to_track = h->track,
                              .take = -1,
                              .clip = c,
                              .fade = k + 1,
                              .fade_y0 = m->py,
                              .fade_body = hpx - head - 2,
                              .curve0 = k == DAW_LANE_CURVE_IN ? c->curve_in
                                                               : c->curve_out};
  s->gesture++;
  s->click_ms = 0;
  ctui_pointer_shape(k <= DAW_LANE_FADE_OUT ? "ew-resize" : "ns-resize");
  return 1;
}

/* a fade's handle dragged to the pointer: its length ends under it, its
 * curve rises with it (the body's height up is +2, as the clip view's) --
 * a drag's run of them one undo, the song installed at each */
static void fade_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m) {
  int cw = 0, ch = 0, x, y;
  DAW_TRACK *t =
      s->cd.track < (int)s->p->n_tracks ? s->p->tracks[s->cd.track] : NULL;
  DAW_CLIP *c = s->cd.clip;
  if (!t || daw_arr_clip_index(t, c) < 0 || m->py < 0 ||
      ctui_drawn_cell_px(&cw, &ch) != 0 ||
      !daw_screen_lanes_pointer(s, m, 0, &x, &y)) {
    return; /* gone meanwhile, or no pixels */
  }
  const int k = s->cd.fade - 1;
  const int64_t n = daw_screen_clip_frames(s, c);
  void *field;
  size_t size;
  int64_t len = 0;
  float curve = 0.0f;
  if (k <= DAW_LANE_FADE_OUT) {
    const int64_t f = daw_lane_clip_frame_px(s->p, &s->view, cw, c, x);
    len = k == DAW_LANE_FADE_IN ? f : n - f;
    len = len < 0 ? 0 : len;
    field = k == DAW_LANE_FADE_IN ? (void *)&c->fade_in : (void *)&c->fade_out;
    size = sizeof len;
    if (len == *(int64_t *)field) {
      return;
    }
  } else {
    const int body = s->cd.fade_body > 1 ? s->cd.fade_body : 1;
    float v = s->cd.curve0 + 2.0f * (float)(s->cd.fade_y0 - m->py) / body;
    v = roundf(v * 100.0f) / 100.0f;
    curve = v < -DAW_CLIP_CURVE_MAX  ? -DAW_CLIP_CURVE_MAX
            : v > DAW_CLIP_CURVE_MAX ? DAW_CLIP_CURVE_MAX
                                     : v;
    field =
        k == DAW_LANE_CURVE_IN ? (void *)&c->curve_in : (void *)&c->curve_out;
    size = sizeof curve;
    if (curve == *(float *)field) {
      return;
    }
  }
  static const char *const NAMES[4] = {"Fade in", "Fade out", "In curve",
                                       "Out curve"};
  daw_edit_begin(s->h, NAMES[k],
                 ((uint64_t)(uintptr_t)c * 31u) ^ (s->gesture << 3) ^
                     (uint64_t)(k + 1));
  daw_edit_touch(s->h, field, size);
  if (k <= DAW_LANE_FADE_OUT) {
    *(int64_t *)field = len;
  } else {
    *(float *)field = curve;
  }
  daw_screen_done(s);
  daw_screen_clips_changed(s);
}

int daw_screen_arranger_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                              int col) {
  DAW_ARR_VIEW *v = &s->view;
  /* the lanes as the project is now (a key in the same batch may have
   * changed the tracks since the last frame) */
  daw_screen_lanes_make(s);
  if (daw_screen_lane_edge(s, m, r, col) ||
      daw_screen_tempo_lane_mouse(s, m, r, col) ||
      daw_screen_auto_mouse(s, m, r, col)) {
    return 1;
  }
  const int tc = col - s->tl_col;
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN || m->action == CTUI_MOUSE_SCROLL) {
    /* a click is 120 (down and right positive), a hi-res wheel's or a
     * touchpad's amounts their share; sideways (a tilt, a touchpad) moves
     * along the timeline whatever the keys */
    const int y = m->action == CTUI_MOUSE_SCROLL      ? m->scroll_y
                  : m->action == CTUI_MOUSE_SCROLL_UP ? -CTUI_SCROLL_CLICK
                                                      : CTUI_SCROLL_CLICK;
    const int x = m->action == CTUI_MOUSE_SCROLL ? m->scroll_x : 0;
    if (m->mods & CTUI_MOD_ALT) {
      for (int n = daw_arr_wheel_clicks(&s->wheel, y); n; n -= n < 0 ? -1 : 1) {
        daw_screen_wave_zoom(s, n < 0);
      }
      daw_arr_wheel(v, &s->wheel, x, 0);
    } else if ((m->mods & CTUI_MOD_CTRL) && (m->mods & CTUI_MOD_SHIFT)) {
      const int n = -daw_arr_wheel_clicks(&s->wheel, y);
      if (n) {
        s->fit_back = 0;
        daw_screen_lane_h(s, v->lane_h + n,
                          r >= s->lane_row ? r - s->lane_row : -1);
      }
      daw_arr_wheel(v, &s->wheel, x, 0);
    } else if (m->mods & CTUI_MOD_CTRL) {
      daw_arr_zoom(v, -daw_arr_wheel_clicks(&s->wheel, y), tc >= 0 ? tc : 0);
      daw_arr_wheel(v, &s->wheel, x, 0);
    } else if (m->mods & CTUI_MOD_SHIFT || r == s->ruler_row) {
      daw_arr_wheel(v, &s->wheel, x + y, 0);
    } else {
      daw_arr_wheel(v, &s->wheel, x, y);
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
      const int64_t t0 = daw_screen_pointer_tick(s, m, tc);
      int64_t at = snaps ? daw_arr_snap(s->p, daw_screen_grid(s), t0, 0) : t0;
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
    const int on_name = r - s->lane_row + v->top == s->lanes[k].row &&
                        x > 2 + s->lanes[k].depth * 2 && x < TRACKS_W - 12;
    const int again = on_name && s->click_slot == -6 &&
                      now - s->click_ms < DOUBLE_MS &&
                      s->lanes[k].track == s->track && s->lanes[k].take < 0;
    const int drag = on_name && !again &&
                     !(m->mods & (CTUI_MOD_SHIFT | CTUI_MOD_CTRL)) &&
                     s->lanes[k].take < 0;
    const int i = s->lanes[k].track;
    int first, last;
    daw_screen_arr_range(s, &first, &last);
    if (drag && !(m->mods & CTUI_MOD_ALT) && daw_screen_track_selected(s, i) &&
        (s->picks > 1 || (!s->picks && last > first))) {
      /* one of several selected: they're what's dragged; let go where it
       * was pressed, it's selected alone (on the release) */
      s->tmove = (__typeof__(s->tmove)){.on = 1, .alone = i + 1};
    } else {
      header_click(s, m, k, r, col);
      if (drag) {
        s->tmove = (__typeof__(s->tmove)){.on = 1};
      }
    }
    if (again) {
      s->click_ms = 0;
      if (s->p->tracks[s->track]->kind != DAW_TRACK_GROUP) {
        daw_screen_begin_rename(s);
      }
    } else {
      s->click_slot = -6;
      s->click_ms = now;
    }
    return 1;
  }
  DAW_ARR_HIT h = daw_screen_arr_hit(s, m, r, tc);
  if (fade_press(s, m, &h)) {
    return 1;
  }
  s->cd.fade = 0; /* a clip's drag, a comp's: not a fade's */
  daw_screen_tracks_one(s);
  if (h.track != s->track) {
    daw_screen_select_track(s, h.track);
  }
  s->lane_take = h.take;
  int64_t at =
      snaps ? daw_arr_snap(s->p, daw_screen_grid(s), h.tick, -1) : h.tick;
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
    s->cd.end0 = s->cd.to_end = daw_arr_step(s->p, daw_screen_grid(s), at, 1);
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
  daw_screen_lanes_make(s);
  const DAW_ARR_VIEW *v = &s->view;
  const int64_t tick = daw_screen_pointer_tick(s, m, col - s->tl_col);
  const int64_t d = tick - s->cd.tick0, len = s->cd.end0 - s->cd.start0;
  const int free = !daw_screen_snaps(s, 0, m->mods); /* alt: the other way */
  const DAW_ARR_GRID g = daw_screen_grid(s);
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
    if (s->cd.fade) {
      fade_drag(s, m);
    } else {
      drag_target(s, m, r, col);
    }
    return 1;
  }
  if (m->action != CTUI_MOUSE_RELEASE && m->button >= 0) {
    return 0;
  }
  s->cd.on = 0;
  ctui_pointer_shape("default");
  if (s->cd.fade) { /* each move made its change */
    s->cd.fade = 0;
    return 1;
  }
  const int n = (int)s->p->n_tracks;
  if (s->cd.take >= 0) {
    const DAW_TRACK *t = s->cd.track < n ? s->p->tracks[s->cd.track] : NULL;
    const DAW_TRACK *l =
        t && (size_t)s->cd.take < t->n_takes ? t->takes[s->cd.take] : NULL;
    if (s->cd.moved) {
      daw_screen_comp(s, s->cd.track, s->cd.take, s->cd.to_start, s->cd.to_end);
    } else if (l && s->cd.clip && daw_arr_clip_index(l, s->cd.clip) >= 0) {
      daw_screen_comp(s, s->cd.track, s->cd.take, s->cd.clip->start,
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
    daw_screen_move_clip(s, t, c, s->p->tracks[s->cd.to_track], s->cd.to_start);
    break;
  }
  return 1;
}
