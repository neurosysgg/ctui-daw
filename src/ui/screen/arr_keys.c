#define _POSIX_C_SOURCE 200809L
#include "screen_internal.h"

#include <math.h>

/* --- keys --------------------------------------------------------------- */

/* an Arrangement's command (ui/actions.h) run: 1, 0 for none */
static int command(SCREEN *screen, int act) {
  DAW_ARR_VIEW *view = &screen->view;
  switch (act) {
  case DAW_ACT_COPY:
  case DAW_ACT_CUT:
    daw_screen_copy_clip(screen, act == DAW_ACT_CUT);
    return 1;
  case DAW_ACT_MUTE_CLIP: /* Ableton's clip activator */
    daw_screen_mute_clip(screen);
    return 1;
  case DAW_ACT_PASTE:
    daw_screen_paste(screen);
    return 1;
  case DAW_ACT_DUPLICATE:
    daw_screen_duplicate(screen);
    return 1;
  case DAW_ACT_SPLIT:
    daw_screen_do_split(screen);
    return 1;
  case DAW_ACT_NEW_CLIP:
    daw_screen_new_clip(screen);
    return 1;
  case DAW_ACT_AUDIO_TRACK:
  case DAW_ACT_MIDI_TRACK:
    daw_screen_new_track(screen, act == DAW_ACT_MIDI_TRACK ? DAW_TRACK_MIDI
                                                           : DAW_TRACK_AUDIO);
    return 1;
  case DAW_ACT_RETURN_TRACK: /* Ableton's ctrl+alt+T */
    daw_screen_new_return(screen);
    return 1;
  case DAW_ACT_GROUP:
    daw_screen_group(screen);
    return 1;
  case DAW_ACT_RENAME:
    daw_screen_begin_rename(screen);
    return 1;
  case DAW_ACT_ARM:
    daw_screen_arm_selected(screen);
    return 1;
  case DAW_ACT_MONITOR:
    daw_screen_monitor_next(screen, screen->track);
    return 1;
  case DAW_ACT_INPUTS:
    daw_screen_open_inputs(screen, screen->track);
    return 1;
  case DAW_ACT_LOOP:
    daw_screen_loop_toggle(screen, 0);
    return 1;
  case DAW_ACT_TAKES:
    daw_screen_takes_toggle(screen);
    return 1;
  case DAW_ACT_FOLLOW:
    screen->follow = !screen->follow;
    snprintf(screen->msg, sizeof screen->msg, "Follow the playhead: %s",
             screen->follow ? "on" : "off");
    return 1;
  case DAW_ACT_WAVE_LOG:
    daw_screen_wave_log(screen);
    return 1;
  case DAW_ACT_LANE_FIT:
    daw_screen_lane_fit(screen);
    return 1;
  case DAW_ACT_AUTO_ZOOM:
    screen->p->lane_zoom = !screen->p->lane_zoom;
    screen->reveal = 1;
    snprintf(screen->msg, sizeof screen->msg, "Auto Zoom: %s",
             screen->p->lane_zoom ? "the selected track enlarged" : "off");
    return 1;
  case DAW_ACT_ROWS_FEWER:
  case DAW_ACT_ROWS_MORE:
    daw_screen_track_rows(screen, act == DAW_ACT_ROWS_MORE ? 1 : -1);
    return 1;
  case DAW_ACT_LANES_LOWER:
  case DAW_ACT_LANES_TALLER:
    screen->fit_back = 0;
    daw_screen_lane_h(
        screen, view->lane_h + (act == DAW_ACT_LANES_TALLER ? 1 : -1), -1);
    screen->reveal = 1;
    return 1;
  case DAW_ACT_ZOOM_OUT:
  case DAW_ACT_ZOOM_IN: {
    int col = daw_arr_tick_col(view, screen->cursor);
    col = col < 0 || col >= screen->tl_w ? screen->tl_w / 2 : col;
    daw_arr_zoom(view, act == DAW_ACT_ZOOM_IN ? 1 : -1, col);

    return 1;
  }

  default:
    return 0;
  }
}

int daw_screen_arranger_key(SCREEN *screen,
                            const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  DAW_TRACK *track = daw_screen_track(screen);
  const int shift = (keypress->mods & CTUI_MOD_SHIFT) != 0;
  const int alt = (keypress->mods & CTUI_MOD_ALT) != 0;
  const int ctrl = (keypress->mods & CTUI_MOD_CTRL) != 0;
  DAW_ARR_VIEW *view = &screen->view;

  if (screen->act == DAW_ACT_AUTOMATION) {
    daw_screen_auto_toggle(screen); /* Ableton's automation mode */
    return 1;
  }

  if (screen->act == DAW_ACT_TEMPO_LANE) {
    daw_screen_tempo_lane_toggle(screen);
    return 1;
  }

  if (screen->auto_mode && daw_screen_auto_key(screen, keypress)) {
    return 1;
  }

  if (daw_screen_grid_key(screen, 0, keypress)) {
    return 1;
  }

  if (daw_screen_range_key(screen, keypress)) {
    return 1; /* the time selection's */
  }

  if (screen->act >= 0 && daw_actions[screen->act].arrange &&
      command(screen, screen->act)) {
    return 1;
  }

  switch (keypress->type) {
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN: {
    const int dir = keypress->type == CTUI_KEY_UP ? -1 : 1;
    if (!track) {
      return 1;
    }

    if (alt && ctrl) {
      daw_screen_tracks_step(screen, dir); /* the tracks selected, moved */
      return 1;
    }

    if (alt) {
      int to = daw_screen_clip(screen)
                   ? daw_screen_like_lane(screen, daw_screen_clip(screen), dir)
                   : -1;
      if (to >= 0) {
        daw_screen_move_clip(screen, track, daw_screen_clip(screen),
                             screen->p->tracks[to],
                             daw_screen_clip(screen)->start);
      }

      return 1;
    }

    if (!shift) {
      /* through the lanes, the take lanes shown too */
      daw_screen_lanes_make(screen);
      const int at = daw_arr_lane_find(screen->lanes, screen->n_lanes,
                                       screen->track, screen->lane_take);
      int to = at + dir;

      while (to >= 0 && to < screen->n_lanes && screen->lanes[to].slim) {
        to += dir; /* a folded group's tracks: past them */
      }

      if (at >= 0 && to >= 0 && to < screen->n_lanes) {
        daw_screen_tracks_one(screen);
        daw_screen_select_track(screen, screen->lanes[to].track);
        screen->lane_take = screen->lanes[to].take;
        screen->reveal = 1;

        return 1;
      }
    }

    if (shift && (screen->anchor < 0 || screen->picks)) {
      /* a run from here: tracks picked one by one would hide it */
      const int from = screen->anchor >= 0 ? screen->anchor : screen->track;
      daw_screen_tracks_one(screen);
      screen->anchor = from;
    }

    else if (!shift) {
      daw_screen_tracks_one(screen);
    }

    daw_screen_select_track(screen,
                            daw_arr_step_track(screen->p, screen->track, dir));
    screen->lane_take = -1;
    screen->reveal = 1;

    return 1;
  }

  case CTUI_KEY_LEFT:
  case CTUI_KEY_RIGHT: {
    const int dir = keypress->type == CTUI_KEY_LEFT ? -1 : 1;
    DAW_CLIP *clip = daw_screen_clip(screen);

    if (shift && clip) {
      /* the clip a grid step along, its start on the grid */
      int64_t to =
          daw_arr_step(screen->p, daw_screen_grid(screen), clip->start, dir);
      daw_screen_move_clip(screen, track, clip, track, to);
    }

    else if (ctrl && track) {
      daw_screen_cursor_to(screen,
                           daw_arr_clip_edge(track, screen->cursor, dir));
    }

    else {
      daw_screen_cursor_to(screen,
                           daw_arr_step(screen->p, daw_screen_grid(screen),
                                        screen->cursor, dir));
    }

    return 1;
  }

  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    view->top +=
        (keypress->type == CTUI_KEY_PGUP ? -1 : 1) *
        (screen->lane_rows > view->lane_h ? screen->lane_rows - view->lane_h
                                          : view->lane_h);
    view->top = view->top < 0 ? 0 : view->top; /* the layout keeps the bottom */
    return 1;
  case CTUI_KEY_HOME:
    daw_screen_cursor_to(screen, 0);
    return 1;
  case CTUI_KEY_END:
    daw_screen_cursor_to(screen, screen->p->length);
    return 1;
  case CTUI_KEY_ENTER:
    if (daw_screen_sel_take(screen)) {
      daw_screen_comp_key(screen, ctrl);
    }

    else if (track && track->kind == DAW_TRACK_GROUP) {
      daw_screen_do_fold(screen, screen->track);
    }

    else if (daw_screen_clip(screen)) {
      daw_screen_roll_open(screen, daw_screen_clip(screen)); /* its notes */
    }

    return 1;
  case CTUI_KEY_DELETE:
    if (daw_screen_sel_take(screen)) {
      daw_screen_delete_take(screen, ctrl);
    }

    else if (ctrl) {
      daw_screen_delete_tracks(screen);
    }

    else {
      daw_screen_delete_clip(screen);
    }

    return 1;
  case CTUI_KEY_TAB:
    screen->mixer = 1; /* Ableton's Tab: the other view (F6: the devices) */
    return 1;
  case CTUI_KEY_CHAR:
    break;
  default:
    return 0;
  }

  switch (keypress->ch) {
  case 0x7f:
  case 0x08:
    if (daw_screen_sel_take(screen)) {
      daw_screen_delete_take(screen, ctrl);
    }

    else if (ctrl) {
      daw_screen_delete_tracks(screen);
    }

    else {
      daw_screen_delete_clip(screen);
    }

    return 1;
  default:
    return 0;
  }
}

/* --- the mouse ---------------------------------------------------------- */

/* the lane at the screen's `row`, -1 none */
int daw_screen_arr_lane_at(const SCREEN *screen, int row) {
  if (row < screen->lane_row || row >= screen->lane_row + screen->lane_rows) {
    return -1;
  }

  return daw_arr_lane_at(screen->p, screen->lanes, screen->n_lanes,
                         row - screen->lane_row + screen->view.top);
}

static void header_click(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                         int idx, int row, int col) {
  const int i = screen->lanes[idx].track;
  DAW_TRACK *track = screen->p->tracks[i];
  const int x = col - daw_screen_left(screen);
  const int tri = 1 + screen->lanes[idx].depth * 2;

  if (screen->lanes[idx].take >= 0) {
    daw_screen_tracks_one(screen);
    daw_screen_select_track(screen, i);
    screen->lane_take = screen->lanes[idx].take;

    return;
  }

  screen->lane_take = -1;
  /* the second row of an audio or MIDI track's: ●, its monitoring, its
   * input; in automation mode any track's lane name: its chooser */
  const int row2 =
      row - screen->lane_row + screen->view.top - screen->lanes[idx].row == 1;

  if (row2 && screen->auto_mode && x >= tri) {
    daw_screen_tracks_one(screen);
    daw_screen_select_track(screen, i);
    screen->n_menu_text = 0;
    daw_screen_auto_lanes_menu(screen, mouse->row + 1, mouse->col);

    return;
  }

  if (row2 &&
      (track->kind == DAW_TRACK_AUDIO || track->kind == DAW_TRACK_MIDI) &&
      x >= tri) {
    daw_screen_select_track(screen, i);
    if (x == tri) {
      daw_screen_arm(screen, i, (mouse->mods & CTUI_MOD_CTRL) != 0);
    }

    else if (x >= tri + 2 && x < tri + 6) {
      daw_screen_monitor_next(screen, i);
    }

    else if (x >= tri + 7) {
      daw_screen_open_inputs(screen, i);
    }

    return;
  }

  if (x == TRACKS_W - 4) {
    daw_screen_mute(screen, &track->chain.mixer, 0);
  }

  else if (x == TRACKS_W - 2) {
    daw_screen_mute(screen, &track->chain.mixer, 1);
  }

  else if (track->kind == DAW_TRACK_GROUP && (x == tri || x == tri + 1)) {
    daw_screen_do_fold(screen, i);
  }

  else {
    /* ctrl one by one; alt the run (shift too, where the terminal lets it
     * through: kitty keeps shift+click for its own selection) */
    if (mouse->mods & CTUI_MOD_CTRL) {
      daw_screen_track_pick(screen, i);
    }

    else if (mouse->mods & (CTUI_MOD_SHIFT | CTUI_MOD_ALT)) {
      daw_screen_track_extend(screen, i);
    }

    else {
      daw_screen_tracks_one(screen);
      daw_screen_select_track(screen, i);
    }
  }
}

/* a header dragged: the line between tracks it's over, a group's lower
 * half inside it; let go, the tracks go there */
int daw_screen_track_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                          int row) {
  if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0) {
    daw_screen_lanes_make(screen);
    const int at = daw_screen_arr_lane_at(screen, row);
    const int n_all = (int)daw_project_first_return(screen->p);

    screen->tmove.moved = 1;
    ctui_pointer_shape("grabbing");

    if (at < 0 || screen->lanes[at].track >= n_all) {
      screen->tmove.to = n_all;
      screen->tmove.parent = -1;

      for (int i = screen->n_lanes - 1; i >= 0; i--) {
        if (screen->lanes[i].track < n_all) {
          screen->tmove.row = screen->lane_row - screen->view.top +
                              screen->lanes[i].row + screen->lanes[i].h;
          break;
        }
      }

      return 1;
    }

    const DAW_ARR_LANE *lane = &screen->lanes[at];
    const DAW_TRACK *track = screen->p->tracks[lane->track];
    const int top = screen->lane_row - screen->view.top + lane->row;
    const int lower = (row - top) * 2 >= lane->h;

    if (!lower) {
      screen->tmove.to = lane->track;
      screen->tmove.parent = track->parent;
      screen->tmove.row = top;
    }

    else if (track->kind == DAW_TRACK_GROUP && !track->folded) {
      screen->tmove.to = lane->track + 1;
      screen->tmove.parent = lane->track;
      screen->tmove.row = top + lane->h;
    }

    else {
      screen->tmove.to = daw_arr_subtree_end(screen->p, lane->track) + 1;
      screen->tmove.parent = track->parent;
      screen->tmove.row = top + lane->h;
    }

    return 1;
  }

  if (mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0) {
    const int moved = screen->tmove.moved;
    screen->tmove.on = 0;
    ctui_pointer_shape("default");

    if (moved) {
      daw_screen_tracks_to(screen, screen->tmove.to, screen->tmove.parent);
    }

    else if (screen->tmove.alone > 0 &&
             screen->tmove.alone <= (int)screen->p->n_tracks) {
      daw_screen_tracks_one(screen);
      daw_screen_select_track(screen, screen->tmove.alone - 1);
    }
  }

  return 1;
}

/* the selected audio clip's fade handle under the pointer (pixels only:
 * lanepaint.h's daw_lane_fade_at), taken for a drag; 0 none */
static int fade_press(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                      const DAW_ARR_HIT *hit) {
  int cell_w = 0;
  int ch = 0;
  int x;
  int y;

  if (hit->lane < 0 || hit->clip < 0 || hit->take >= 0 ||
      hit->track != screen->track || screen->lane_take >= 0 ||
      ctui_drawn_cell_px(&cell_w, &ch) != 0 || cell_w <= 0 || ch <= 0) {
    return 0;
  }

  DAW_TRACK *track = screen->p->tracks[hit->track];
  DAW_CLIP *clip = track->clips[hit->clip];
  const DAW_ARR_LANE *lane = &screen->lanes[hit->lane];
  const int top = screen->lane_row + lane->row - screen->view.top;

  if (!clip->sample || track->frozen || clip != daw_screen_clip(screen) ||
      !daw_screen_lanes_pointer(screen, mouse, top, &x, &y)) {
    return 0;
  }

  const int hpx = lane->h * ch;
  const int head = daw_lane_head_px(hpx, ch);
  const int at =
      daw_lane_fade_at(screen->p, &screen->view, cell_w, clip, head, hpx, x, y);

  if (at < 0) {
    return 0;
  }

  screen->cd = (__typeof__(screen->cd)){
      .on = 1,
      .kind = DAW_ARR_HIT_NONE,
      .track = hit->track,
      .to_track = hit->track,
      .take = -1,
      .clip = clip,
      .fade = at + 1,
      .fade_y0 = mouse->py,
      .fade_body = hpx - head - 2,
      .curve0 = at == DAW_LANE_CURVE_IN ? clip->curve_in : clip->curve_out};
  screen->gesture++;
  screen->click_ms = 0;
  ctui_pointer_shape(at <= DAW_LANE_FADE_OUT ? "ew-resize" : "ns-resize");

  return 1;
}

/* a fade's handle dragged to the pointer: its length ends under it, its
 * curve rises with it (the body's height up is +2, as the clip view's) --
 * a drag's run of them one undo, the song installed at each */
static void fade_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse) {
  int cell_w = 0;
  int ch = 0;
  int x;
  int y;
  DAW_TRACK *track = screen->cd.track < (int)screen->p->n_tracks
                         ? screen->p->tracks[screen->cd.track]
                         : NULL;
  DAW_CLIP *clip = screen->cd.clip;

  if (!track || daw_arr_clip_index(track, clip) < 0 || mouse->py < 0 ||
      ctui_drawn_cell_px(&cell_w, &ch) != 0 ||
      !daw_screen_lanes_pointer(screen, mouse, 0, &x, &y)) {
    return; /* gone meanwhile, or no pixels */
  }

  const int idx = screen->cd.fade - 1;
  const int64_t frames = daw_screen_clip_frames(screen, clip);
  void *field;
  size_t size;
  int64_t len = 0;
  float curve = 0.0f;

  if (idx <= DAW_LANE_FADE_OUT) {
    const int64_t frame =
        daw_lane_clip_frame_px(screen->p, &screen->view, cell_w, clip, x);
    len = idx == DAW_LANE_FADE_IN ? frame : frames - frame;
    len = len < 0 ? 0 : len;
    field = idx == DAW_LANE_FADE_IN ? (void *)&clip->fade_in
                                    : (void *)&clip->fade_out;
    size = sizeof len;

    if (len == *(int64_t *)field) {
      return;
    }
  }

  else {
    const int body = screen->cd.fade_body > 1 ? screen->cd.fade_body : 1;
    float value = screen->cd.curve0 +
                  2.0f * (float)(screen->cd.fade_y0 - mouse->py) / body;

    value = roundf(value * 100.0f) / 100.0f;
    curve = value < -DAW_CLIP_CURVE_MAX  ? -DAW_CLIP_CURVE_MAX
            : value > DAW_CLIP_CURVE_MAX ? DAW_CLIP_CURVE_MAX
                                         : value;
    field = idx == DAW_LANE_CURVE_IN ? (void *)&clip->curve_in
                                     : (void *)&clip->curve_out;
    size = sizeof curve;

    if (curve == *(float *)field) {
      return;
    }
  }

  static const char *const NAMES[4] = {"Fade in", "Fade out", "In curve",
                                       "Out curve"};
  daw_edit_begin(screen->h, NAMES[idx],
                 ((uint64_t)(uintptr_t)clip * 31u) ^ (screen->gesture << 3) ^
                     (uint64_t)(idx + 1));
  daw_edit_touch(screen->h, field, size);

  if (idx <= DAW_LANE_FADE_OUT) {
    *(int64_t *)field = len;
  }

  else {
    *(float *)field = curve;
  }

  daw_screen_done(screen);
  daw_screen_clips_changed(screen);
}

int daw_screen_arranger_mouse(SCREEN *screen,
                              const CTUI_MOUSE_EVENT_DATA *mouse, int row,
                              int col) {
  DAW_ARR_VIEW *view = &screen->view;
  /* the lanes as the project is now (a key in the same batch may have
   * changed the tracks since the last frame) */
  daw_screen_lanes_make(screen);

  if (daw_screen_lane_edge(screen, mouse, row, col) ||
      daw_screen_tempo_lane_mouse(screen, mouse, row, col) ||
      daw_screen_auto_mouse(screen, mouse, row, col)) {
    return 1;
  }

  const int time_col = col - screen->tl_col;
  if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
      mouse->action == CTUI_MOUSE_SCROLL_DOWN ||
      mouse->action == CTUI_MOUSE_SCROLL) {
    /* a click is 120 (down and right positive), a hi-res wheel's or a
     * touchpad's amounts their share; sideways (a tilt, a touchpad) moves
     * along the timeline whatever the keys */
    const int y = mouse->action == CTUI_MOUSE_SCROLL      ? mouse->scroll_y
                  : mouse->action == CTUI_MOUSE_SCROLL_UP ? -CTUI_SCROLL_CLICK
                                                          : CTUI_SCROLL_CLICK;
    const int x = mouse->action == CTUI_MOUSE_SCROLL ? mouse->scroll_x : 0;

    if (mouse->mods & CTUI_MOD_ALT) {
      for (int clicks = daw_arr_wheel_clicks(&screen->wheel, y); clicks;
           clicks -= clicks < 0 ? -1 : 1) {
        daw_screen_wave_zoom(screen, clicks < 0);
      }

      daw_arr_wheel(view, &screen->wheel, x, 0);
    }

    else if ((mouse->mods & CTUI_MOD_CTRL) && (mouse->mods & CTUI_MOD_SHIFT)) {
      const int clicks = -daw_arr_wheel_clicks(&screen->wheel, y);
      if (clicks) {
        screen->fit_back = 0;
        daw_screen_lane_h(screen, view->lane_h + clicks,
                          row >= screen->lane_row ? row - screen->lane_row
                                                  : -1);
      }

      daw_arr_wheel(view, &screen->wheel, x, 0);
    }

    else if (mouse->mods & CTUI_MOD_CTRL) {
      daw_arr_zoom(view, -daw_arr_wheel_clicks(&screen->wheel, y),
                   time_col >= 0 ? time_col : 0);
      daw_arr_wheel(view, &screen->wheel, x, 0);
    }

    else if (mouse->mods & CTUI_MOD_SHIFT || row == screen->ruler_row) {
      daw_arr_wheel(view, &screen->wheel, x + y, 0);
    }

    else {
      daw_arr_wheel(view, &screen->wheel, x, y);
      screen->wheel_at = y ? ctui_glide_now() : screen->wheel_at;
    }

    return 1;
  }

  if (mouse->action == CTUI_MOUSE_PRESS && mouse->button == 2) {
    screen->pane = PANE_ARRANGE;
    daw_screen_arranger_menu(screen, mouse, row, col);
    return 1;
  }

  if (mouse->action != CTUI_MOUSE_PRESS || mouse->button != 0) {
    return 0;
  }

  if (daw_screen_range_press(screen, mouse, row, col)) {
    return 1; /* ctrl: a time selection dragged */
  }

  daw_screen_range_clear(screen);
  screen->pane = PANE_ARRANGE;
  const long long now = daw_screen_now_ms();
  const int snaps = daw_screen_snaps(screen, 0, mouse->mods);

  /* the ruler: the playhead (and the cursor) there; its header's grid
   * name: the grid's menu */
  if (row == screen->ruler_row) {
    if (time_col >= 0) {
      const int64_t t0 = daw_screen_pointer_tick(screen, mouse, time_col);
      int64_t at =
          snaps ? daw_arr_snap(screen->p, daw_screen_grid(screen), t0, 0) : t0;

      screen->cursor = at;
      daw_engine_locate(screen->e, at);
    }

    else if (col >= daw_screen_left(screen) + 13) {
      screen->n_menu_text = 0;
      const int count = daw_screen_grid_items(screen, 0, screen->menu_items);

      daw_screen_menu_show(screen, count, mouse->row + 1, mouse->col);
    }

    return 1;
  }

  if (daw_screen_arranger_plus_click(screen, row, col)) {
    return 1;
  }

  const int found_at = daw_screen_arr_lane_at(screen, row);
  if (found_at < 0) {
    /* below the lanes: a double click makes a MIDI track */
    if (screen->click_slot == -5 && now - screen->click_ms < DOUBLE_MS) {
      screen->click_ms = 0;
      daw_screen_arranger_act(screen, DAW_SCREEN_ARR_MIDI_TRACK);
    }

    else {
      screen->click_slot = -5;
      screen->click_ms = now;
    }

    return 1;
  }

  if (time_col < 0) {
    /* a double click on a name: renamed (Ableton's) */
    const int x = col - daw_screen_left(screen);
    const int on_name =
        row - screen->lane_row + view->top == screen->lanes[found_at].row &&
        x > 2 + screen->lanes[found_at].depth * 2 && x < TRACKS_W - 12;
    const int again = on_name && screen->click_slot == -6 &&
                      now - screen->click_ms < DOUBLE_MS &&
                      screen->lanes[found_at].track == screen->track &&
                      screen->lanes[found_at].take < 0;
    const int drag = on_name && !again &&
                     !(mouse->mods & (CTUI_MOD_SHIFT | CTUI_MOD_CTRL)) &&
                     screen->lanes[found_at].take < 0;
    const int i = screen->lanes[found_at].track;
    int first;
    int last;
    daw_screen_arr_range(screen, &first, &last);

    if (drag && !(mouse->mods & CTUI_MOD_ALT) &&
        daw_screen_track_selected(screen, i) &&
        (screen->picks > 1 || (!screen->picks && last > first))) {
      /* one of several selected: they're what's dragged; let go where it
       * was pressed, it's selected alone (on the release) */
      screen->tmove = (__typeof__(screen->tmove)){.on = 1, .alone = i + 1};
    }

    else {
      header_click(screen, mouse, found_at, row, col);
      if (drag) {
        screen->tmove = (__typeof__(screen->tmove)){.on = 1};
      }
    }

    if (again) {
      screen->click_ms = 0;
      if (screen->p->tracks[screen->track]->kind != DAW_TRACK_GROUP) {
        daw_screen_begin_rename(screen);
      }
    }

    else {
      screen->click_slot = -6;
      screen->click_ms = now;
    }

    return 1;
  }

  DAW_ARR_HIT hit = daw_screen_arr_hit(screen, mouse, row, time_col);
  if (fade_press(screen, mouse, &hit)) {
    return 1;
  }

  screen->cd.fade = 0; /* a clip's drag, a comp's: not a fade's */
  daw_screen_tracks_one(screen);

  if (hit.track != screen->track) {
    daw_screen_select_track(screen, hit.track);
  }

  screen->lane_take = hit.take;
  int64_t at =
      snaps ? daw_arr_snap(screen->p, daw_screen_grid(screen), hit.tick, -1)
            : hit.tick;

  if (hit.take >= 0) {
    /* a take lane: a click comps its clip there, a drag the range */
    const DAW_TRACK *track =
        daw_arr_lane_track(screen->p, &screen->lanes[hit.lane]);
    screen->cursor = at;
    screen->cd.on = 1;
    screen->cd.kind = DAW_ARR_HIT_LANE;
    screen->cd.track = screen->cd.to_track = hit.track;
    screen->cd.take = hit.take;
    screen->cd.clip = track && hit.clip >= 0 ? track->clips[hit.clip] : NULL;
    screen->cd.moved = 0;
    screen->cd.tick0 = hit.tick;
    screen->cd.start0 = screen->cd.to_start = at;
    screen->cd.end0 = screen->cd.to_end =
        daw_arr_step(screen->p, daw_screen_grid(screen), at, 1);

    return 1;
  }

  screen->cd.take = -1;
  if (hit.clip < 0) {
    /* an empty lane: a double click makes a clip there (a MIDI track's,
     * a bar from the grid line), offers the browser (an audio track's),
     * folds (a group's) */
    const DAW_TRACK *track = screen->p->tracks[hit.track];
    const int again = screen->click_slot == -3 &&
                      now - screen->click_ms < DOUBLE_MS &&
                      screen->cd.clip == NULL && screen->cursor == at;

    screen->cursor = at;
    screen->cd.clip = NULL;
    screen->click_slot = -3;
    screen->click_ms = again ? 0 : now;

    if (again) {
      daw_screen_arranger_act(
          screen, track->kind == DAW_TRACK_MIDI    ? DAW_SCREEN_ARR_NEW_CLIP
                  : track->kind == DAW_TRACK_AUDIO ? DAW_SCREEN_ARR_BROWSE
                                                   : DAW_SCREEN_ARR_FOLD);
    }

    return 1;
  }

  DAW_CLIP *clip = screen->p->tracks[hit.track]->clips[hit.clip];
  screen->cursor = at < clip->start ? clip->start : at;

  /* a double click: its notes */
  if (screen->click_slot == -3 && now - screen->click_ms < DOUBLE_MS &&
      screen->cd.clip == clip) {
    screen->click_ms = 0;
    daw_screen_roll_open(screen, clip);
    return 1;
  }

  screen->click_slot = -3; /* the Arrangement's: not a knob's */
  screen->click_ms = now;

  if (screen->detail == DETAIL_CLIP) {
    daw_screen_roll_open(screen, clip); /* the notes shown follow the clip */
    screen->pane = PANE_ARRANGE;
  }

  screen->cd.on = 1;
  screen->cd.kind = hit.kind;
  screen->cd.track = screen->cd.to_track = hit.track;
  screen->cd.clip = clip;
  screen->cd.moved = 0;
  screen->cd.tick0 = hit.tick;
  screen->cd.start0 = screen->cd.to_start = clip->start;
  screen->cd.end0 = screen->cd.to_end = daw_clip_end(clip);
  ctui_pointer_shape(hit.kind == DAW_ARR_HIT_CLIP ? "grabbing" : "ew-resize");

  return 1;
}

/* where the drag would put the clip, the pointer at (`row`, col) */
static void drag_target(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                        int row, int col) {
  daw_screen_lanes_make(screen);
  const DAW_ARR_VIEW *view = &screen->view;
  const int64_t tick =
      daw_screen_pointer_tick(screen, mouse, col - screen->tl_col);
  const int64_t delta = tick - screen->cd.tick0;
  const int64_t len = screen->cd.end0 - screen->cd.start0;
  const int free =
      !daw_screen_snaps(screen, 0, mouse->mods); /* alt: the other way */
  const DAW_ARR_GRID grid = daw_screen_grid(screen);

  if (screen->cd.take >= 0) {
    /* a comp's range: the grid lines around the press and the pointer */
    const int64_t lo = tick < screen->cd.tick0 ? tick : screen->cd.tick0;
    const int64_t hi = tick < screen->cd.tick0 ? screen->cd.tick0 : tick;

    screen->cd.to_start = daw_arr_snap(screen->p, grid, lo, -1);
    screen->cd.to_end = daw_arr_snap(screen->p, grid, hi, 1);

    if (screen->cd.to_end <= screen->cd.to_start) {
      screen->cd.to_end = daw_arr_step(screen->p, grid, screen->cd.to_start, 1);
    }

    screen->cd.moved |= daw_arr_tick_col(view, tick) !=
                        daw_arr_tick_col(view, screen->cd.tick0);
    return;
  }

  int64_t a = screen->cd.start0;
  int64_t b = screen->cd.end0;

  switch (screen->cd.kind) {
  case DAW_ARR_HIT_CLIP_START:
    a = free ? a + delta : daw_arr_snap(screen->p, grid, a + delta, 0);
    a = a >= b ? b - 1 : (a < 0 ? 0 : a);
    break;
  case DAW_ARR_HIT_CLIP_END:
    b = free ? b + delta : daw_arr_snap(screen->p, grid, b + delta, 0);
    b = b <= a ? a + 1 : b;
    break;
  default: {
    a = free ? a + delta : daw_arr_snap(screen->p, grid, a + delta, 0);
    a = a < 0 ? 0 : a;
    b = a + len;
    const int at = daw_screen_arr_lane_at(screen, row);

    if (at >= 0 && screen->lanes[at].take < 0 &&
        daw_screen_fits(screen->p->tracks[screen->lanes[at].track],
                        screen->cd.clip)) {
      screen->cd.to_track = screen->lanes[at].track;
    }

    break;
  }
  }

  screen->cd.to_start = a;
  screen->cd.to_end = b;
  screen->cd.moved = a != screen->cd.start0 || b != screen->cd.end0 ||
                     screen->cd.to_track != screen->cd.track;
}

int daw_screen_arranger_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                             int row, int col) {
  if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0) {
    if (screen->cd.fade) {
      fade_drag(screen, mouse);
    }

    else {
      drag_target(screen, mouse, row, col);
    }

    return 1;
  }

  if (mouse->action != CTUI_MOUSE_RELEASE && mouse->button >= 0) {
    return 0;
  }

  screen->cd.on = 0;
  ctui_pointer_shape("default");

  if (screen->cd.fade) {
    /* each move made its change */
    screen->cd.fade = 0;
    return 1;
  }

  const int n_tracks = (int)screen->p->n_tracks;
  if (screen->cd.take >= 0) {
    const DAW_TRACK *track = screen->cd.track < n_tracks
                                 ? screen->p->tracks[screen->cd.track]
                                 : NULL;
    const DAW_TRACK *take = track && (size_t)screen->cd.take < track->n_takes
                                ? track->takes[screen->cd.take]
                                : NULL;

    if (screen->cd.moved) {
      daw_screen_comp(screen, screen->cd.track, screen->cd.take,
                      screen->cd.to_start, screen->cd.to_end);
    }

    else if (take && screen->cd.clip &&
             daw_arr_clip_index(take, screen->cd.clip) >= 0) {
      daw_screen_comp(screen, screen->cd.track, screen->cd.take,
                      screen->cd.clip->start, daw_clip_end(screen->cd.clip));
    }

    screen->cd.take = -1;
    return 1;
  }

  if (!screen->cd.moved || screen->cd.track >= n_tracks ||
      screen->cd.to_track >= n_tracks) {
    return 1; /* tracks gone meanwhile */
  }

  DAW_TRACK *track = screen->p->tracks[screen->cd.track];
  DAW_CLIP *clip = screen->cd.clip;

  if (daw_arr_clip_index(track, clip) < 0) {
    return 1; /* gone meanwhile */
  }

  if (daw_screen_frozen(screen, track) ||
      daw_screen_frozen(screen, screen->p->tracks[screen->cd.to_track])) {
    return 1; /* locked (d9e) */
  }

  switch (screen->cd.kind) {
  case DAW_ARR_HIT_CLIP_START:
    daw_screen_edit(screen, "Trim clip");
    daw_arr_trim_start(screen->h, screen->p, track, clip, screen->cd.to_start);
    daw_screen_done(screen);
    screen->cursor =
        screen->cursor < clip->start ? clip->start : screen->cursor;
    daw_screen_clips_changed(screen);
    break;
  case DAW_ARR_HIT_CLIP_END:
    daw_screen_edit(screen, "Trim clip");
    daw_arr_trim_end(screen->h, screen->p, track, clip, screen->cd.to_end);
    daw_screen_done(screen);
    screen->cursor =
        screen->cursor >= daw_clip_end(clip) ? clip->start : screen->cursor;
    daw_screen_clips_changed(screen);
    break;
  default:
    daw_screen_move_clip(screen, track, clip,
                         screen->p->tracks[screen->cd.to_track],
                         screen->cd.to_start);
    break;
  }

  return 1;
}
