#define _POSIX_C_SOURCE 200809L
#include "import/files.h"
#include "io/cpu.h"
#include "io/livehint.h"
#include "screen.h"
#include "screen_internal.h"
#include <sys/stat.h>

/* a press or the wheel on a frozen track's devices or notes (d9e):
 * stopped, said why -- its own mixer's panel still answers */
static int frozen_area(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                       int row, int col) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track || !track->frozen ||
      (mouse->action != CTUI_MOUSE_PRESS &&
       mouse->action != CTUI_MOUSE_SCROLL_UP &&
       mouse->action != CTUI_MOUSE_SCROLL_DOWN)) {
    return 0;
  }

  if (screen->detail == DETAIL_DEVICES) {
    const DAW_UI_HIT hit = daw_ui_hit(&screen->lo, row - screen->area_row,
                                      col - screen->area_col + screen->scroll);
    if (hit.panel >= 0 && !screen->lo.panel[hit.panel].dev &&
        screen->lo.panel[hit.panel].mixer == &track->chain.mixer) {
      return 0;
    }
  }

  return daw_screen_frozen(screen, track);
}

/* the scrollbar at screen cell (`row`, col): the lanes' (the timeline's
 * column after the last), the song's (the master's row under the lanes,
 * while there's more of it than shows), the devices' (their area's last
 * row, while the chain's shown and wider than it) */
static int scrollbar_at(const SCREEN *screen, int row, int col) {
  if (!screen->mixer && col == screen->tl_col + screen->tl_w &&
      row >= screen->lane_row && row < screen->lane_row + screen->lane_rows &&
      daw_arr_lanes_rows(screen->lanes, screen->n_lanes) > screen->lane_rows) {
    return SB_LANES;
  }

  if (!screen->mixer && row == screen->lane_row + screen->lane_rows &&
      col >= screen->tl_col && col < screen->tl_col + screen->tl_w &&
      daw_screen_time_cols(screen) > screen->tl_w) {
    return SB_TIME;
  }

  if (screen->detail == DETAIL_DEVICES && screen->area_h > 1 &&
      row == screen->area_row + screen->area_h - 1 && col >= screen->area_col &&
      col < screen->area_col + screen->area_w &&
      screen->lo.w > screen->area_w) {
    return SB_CHAIN;
  }

  return SB_NONE;
}

/* the dragged scrollbar's view to the pointer at (`row`, col) */
static void scroll_to(SCREEN *screen, int row, int col) {
  if (screen->sb_drag == SB_LANES) {
    screen->view.top = daw_screen_scroll_at(
        row - screen->lane_row, screen->lane_rows,
        daw_arr_lanes_rows(screen->lanes, screen->n_lanes), screen->lane_rows);
  }

  else if (screen->sb_drag == SB_TIME) {
    screen->view.left = (int64_t)daw_screen_scroll_at(
                            col - screen->tl_col, screen->tl_w,
                            daw_screen_time_cols(screen), screen->tl_w) *
                        screen->view.zoom;
  }

  else if (screen->sb_drag == SB_CHAIN) {
    screen->scroll = daw_screen_scroll_at(
        col - screen->area_col, screen->area_w, screen->lo.w, screen->area_w);
  }
}

/* a fine scroll (a hi-res wheel's eighths, a touchpad, a tilt: amounts in
 * 120ths of a click): the views know whole clicks down, so its vertical
 * part goes round as those; then, sideways or short of a click, once as
 * itself, for what moves across (daw_screen_wheel_x()). The Arrangement
 * takes its amounts as they are, once, whichever reaches it first */
static int fine_scroll(CTUI_WIDGET *self, CTUI_EVENT *event) {
  SCREEN *screen = self->widget_data;
  CTUI_MOUSE_EVENT_DATA *mouse = event->event_data;
  const CTUI_MOUSE_EVENT_DATA fine = *mouse;
  const int clicks = ctui_scroll_clicks(&screen->wheel_rest, fine.scroll_y);

  screen->fine = &fine;
  screen->fine_took = 0;
  int rc = 0;

  for (int i = 0; i < (clicks < 0 ? -clicks : clicks) && !screen->fine_took;
       i++) {
    *mouse = fine;
    mouse->action = clicks < 0 ? CTUI_MOUSE_SCROLL_UP : CTUI_MOUSE_SCROLL_DOWN;
    mouse->scroll_x = mouse->scroll_y = 0;
    rc |= daw_screen_on_mouse(self, event);
  }

  if (!screen->fine_took && (clicks == 0 || fine.scroll_x)) {
    *mouse = fine;
    rc |= daw_screen_on_mouse(self, event);
  }

  *mouse = fine;
  screen->fine = NULL;
  return rc;
}

int daw_screen_wheel_x(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                       int per_click) {
  if (mouse->action != CTUI_MOUSE_SCROLL || !mouse->scroll_x) {
    return 0;
  }

  return ctui_scroll_clicks(&screen->wheel_x_rest, mouse->scroll_x * per_click);
}

int daw_screen_on_mouse(CTUI_WIDGET *self, CTUI_EVENT *event) {
  SCREEN *screen = self->widget_data;
  CTUI_MOUSE_EVENT_DATA *mouse = event->event_data;

  if (mouse->action == CTUI_MOUSE_SCROLL && !screen->fine) {
    return fine_scroll(self, event);
  }

  if (daw_screen_bar_mouse(screen, mouse) ||
      daw_screen_menu_mouse(screen, mouse)) {
    return 1;
  }

  if (mouse->action == CTUI_MOUSE_PRESS) {
    daw_screen_glide_land(screen); /* the click's on what's there, not on the
                               * way to it */
  }

  /* pixels from the screen's top from here, as rows are from self->y */
  int cell_w = 0;
  int cell_h = 0;

  ctui_cell_px(&cell_w, &cell_h);
  if (mouse->py >= 0) {
    mouse->py -= DAW_SCREEN_BAR_H * cell_h;
  }

  if (screen->td.on) {
    return daw_screen_tempo_drag(screen, mouse);
  }

  if (screen->he.on) {
    return daw_screen_lane_edge_drag(screen, mouse);
  }

  if (screen->sb_drag) {
    if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0) {
      scroll_to(screen, mouse->row - self->y, mouse->col - self->x);
    }

    else if (mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0) {
      screen->sb_drag = SB_NONE;
    }

    return 1;
  }

  if (screen->mdrag.on) {
    return daw_screen_mod_drag(screen, mouse, mouse->row - self->y,
                               mouse->col - self->x);
  }

  if (screen->lfo.drag) {
    return daw_screen_lfo_drag(screen, mouse, mouse->row - self->y,
                               mouse->col - self->x);
  }

  if (screen->fm.drag) {
    return daw_screen_fm_drag(screen, mouse, mouse->row - self->y,
                              mouse->col - self->x);
  }

  if (screen->md.on) {
    return daw_screen_mixer_drag(screen, mouse);
  }

  if (screen->drag) {
    if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0) {
      daw_screen_drag_to(screen, mouse);
      return 1;
    }

    if (mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0) {
      screen->drag = 0;
      screen->drag_depth = 0;
      screen->gesture++;
      ctui_pointer_shape("default");

      if (screen->rebuild) {
        screen->rebuild = 0;
        daw_screen_reinstall(screen);
      }

      return 1;
    }
  }

  if (mouse->action == CTUI_MOUSE_PRESS && (screen->ad.on || screen->tl.on)) {
    screen->ad.on = screen->tl.on =
        0; /* its release never came: the edit ends */
    daw_screen_done(screen);
  }

  if (mouse->action == CTUI_MOUSE_PRESS &&
      (screen->cd.on || screen->sep_drag || screen->nd.on || screen->vd.on ||
       screen->rs.drag || screen->tmove.on || screen->dev_drag)) {
    /* its release never came */
    screen->cd.on = screen->sep_drag = screen->nd.on = screen->vd.on =
        screen->tmove.on = 0;
    screen->dev_drag = 0;
    screen->rs.on = screen->rs.drag && screen->rs.moved;
    screen->rs.drag = 0;
  }

  if (screen->tmove.on) {
    return daw_screen_track_drag(screen, mouse, mouse->row - self->y);
  }

  if (screen->dev_drag) {
    return daw_screen_device_drag(screen, mouse, mouse->row - self->y,
                                  mouse->col - self->x);
  }

  if (screen->nd.on) {
    return daw_screen_roll_drag(screen, mouse, mouse->row - self->y,
                                mouse->col - self->x);
  }

  if (screen->vd.on) {
    return daw_screen_roll_vel_drag(screen, mouse, mouse->row - self->y);
  }

  if (screen->ld.on) {
    return daw_screen_roll_lane_drag(screen, mouse, mouse->row - self->y,
                                     mouse->col - self->x);
  }

  if (screen->cv_mdrag) {
    return daw_screen_clip_mdrag(screen, mouse, mouse->row - self->y,
                                 mouse->col - self->x);
  }

  if (screen->cd.on) {
    return daw_screen_arranger_drag(screen, mouse, mouse->row - self->y,
                                    mouse->col - self->x);
  }

  if (screen->rs.drag) {
    return daw_screen_range_drag(screen, mouse, mouse->row - self->y,
                                 mouse->col - self->x);
  }

  if (screen->ad.on) {
    return daw_screen_auto_drag(screen, mouse, mouse->row - self->y);
  }

  if (screen->tl.on) {
    return daw_screen_tempo_lane_drag(screen, mouse);
  }

  if (screen->sep_drag) {
    if (mouse->action == CTUI_MOUSE_MOTION && mouse->button == 0) {
      /* the line follows the pointer: the devices below it */
      screen->chain_h = self->h - 1 - PIANO_H - (mouse->row - self->y + 1);
      screen->chain_h = screen->chain_h < 0 ? 0 : screen->chain_h;
    }

    else if (mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0) {
      screen->sep_drag = 0;
      ctui_pointer_shape("default");
    }

    return 1;
  }

  if (screen->help) {
    /* the wheel scrolls it, a click closes it; nothing reaches under it */
    if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
        mouse->action == CTUI_MOUSE_SCROLL_DOWN) {
      screen->help_scroll =
          daw_help_scroll(&screen->help_box, screen->help_scroll,
                          mouse->action == CTUI_MOUSE_SCROLL_UP ? -3 : 3);
    }

    else if (mouse->action == CTUI_MOUSE_PRESS) {
      screen->help = 0;
    }

    return 1;
  }

  if (screen->set_on) {
    daw_screen_settings_mouse(screen, mouse, mouse->row - self->y,
                              mouse->col - self->x);
    return 1;
  }

  if (screen->pj_on) {
    daw_screen_projects_mouse(screen, mouse, mouse->row - self->y,
                              mouse->col - self->x);
    return 1;
  }

  if (screen->sv_on) {
    daw_screen_start_mouse(screen, mouse, mouse->row - self->y,
                           mouse->col - self->x);
    return 1;
  }

  if (screen->plist_on &&
      daw_screen_params_mouse(screen, mouse, mouse->row - self->y,
                              mouse->col - self->x, self->h, self->w)) {
    return 1;
  }

  if (screen->in_picking) {
    daw_screen_inputs_mouse(screen, mouse, mouse->row - self->y,
                            mouse->col - self->x, self->h, self->w);
    return 1;
  }

  if (screen->ex.on || screen->mx.on || screen->nf.on || screen->fz.f ||
      screen->fz.waiting || screen->sx.on) {
    /* the exports', the info's, the freeze's or the librarian's keys only */
    return 1;
  }

  if (screen->picking) {
    daw_screen_picker_mouse(screen, mouse, self->h, self->w);
    return 1;
  }

  if (mouse->action == CTUI_MOUSE_PRESS) {
    screen->typing = 0; /* a click anywhere ends a prompt (it named a target) */
  }

  int row = mouse->row - self->y;
  int col = mouse->col - self->x;

  /* the browser: the wheel moves its cursor, a click picks an entry, a
   * second on it opens or loads it */
  if (screen->br_on && col < BROWSER_W && row >= 2) {
    /* under the transport */
    int rows = daw_screen_browser_rows(self->h);
    if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
        mouse->action == CTUI_MOUSE_SCROLL_DOWN) {
      daw_browser_move(&screen->br,
                       mouse->action == CTUI_MOUSE_SCROLL_UP ? -3 : 3, rows);
      return 1;
    }

    if (mouse->action == CTUI_MOUSE_PRESS && mouse->button == 0 && row >= 3 &&
        row < 3 + rows) {
      int at = screen->br.scroll + row - 3;
      long long ms = daw_screen_now_ms();

      screen->br_focus = 1;
      if (at < (int)screen->br.n) {
        int again =
            at == screen->br.cursor && ms - screen->click_ms < DOUBLE_MS;
        daw_browser_move(&screen->br, at - screen->br.cursor, rows);
        screen->click_ms = again ? 0 : ms;
        screen->click_slot = -1;
        char path[4096];

        if (again && daw_browser_enter(&screen->br, path, sizeof path) == 0) {
          daw_screen_load_path(screen, path, 0);
        }
      }

      return 1;
    }

    return mouse->action == CTUI_MOUSE_PRESS;
  }

  if (mouse->action == CTUI_MOUSE_PRESS && mouse->button == 0 &&
      (screen->sb_drag = scrollbar_at(screen, row, col)) != SB_NONE) {
    scroll_to(screen, row, col);
    return 1;
  }

  if (row >= screen->ruler_row && row < screen->sep_row &&
      col >= daw_screen_left(screen)) {
    screen->msg[0] = '\0';
    if (screen->fine && !screen->mixer) {
      /* a fine scroll's clicks: the Arrangement takes the amounts */
      if (screen->fine_took) {
        return 1;
      }

      screen->fine_took = 1;
      CTUI_MOUSE_EVENT_DATA framed = *mouse;

      framed.action = CTUI_MOUSE_SCROLL;
      framed.scroll_x = screen->fine->scroll_x;
      framed.scroll_y = screen->fine->scroll_y;

      return daw_screen_arranger_mouse(screen, &framed, row, col);
    }

    return screen->mixer ? daw_screen_mixer_mouse(screen, mouse, row, col)
                         : daw_screen_arranger_mouse(screen, mouse, row, col);
  }

  if (row == screen->sep_row && mouse->action == CTUI_MOUSE_PRESS &&
      mouse->button == 0) {
    screen->sep_drag = 1;
    ctui_pointer_shape("ns-resize");
    return 1;
  }

  if (row >= screen->area_row && row < screen->area_row + screen->area_h &&
      col >= screen->area_col && col < screen->area_col + screen->area_w &&
      frozen_area(screen, mouse, row, col)) {
    return 1; /* a frozen track's devices and notes locked (d9e) */
  }

  if (screen->detail == DETAIL_LFO && row >= screen->area_row &&
      row < screen->area_row + screen->area_h && col >= screen->area_col &&
      col < screen->area_col + screen->area_w) {
    screen->msg[0] = '\0';
    return daw_screen_lfo_mouse(screen, mouse, row, col);
  }

  if (screen->detail == DETAIL_FM && row >= screen->area_row &&
      row < screen->area_row + screen->area_h && col >= screen->area_col &&
      col < screen->area_col + screen->area_w) {
    screen->msg[0] = '\0';
    return daw_screen_fm_mouse(screen, mouse, row, col);
  }

  if (screen->detail == DETAIL_CLIP && row >= screen->area_row &&
      row < screen->area_row + screen->area_h && col >= screen->area_col &&
      col < screen->area_col + screen->area_w) {
    screen->msg[0] = '\0';
    return daw_screen_roll_mouse(screen, mouse, row, col);
  }

  const int acol = col;
  if (row == 0 && daw_screen_transport_mouse(screen, mouse, acol)) {
    screen->msg[0] = '\0';
    return 1;
  }

  int ar = row - screen->area_row;
  int ac = acol - screen->area_col + screen->scroll;
  int in_area = ar >= 0 && ar < screen->area_h && acol >= screen->area_col &&
                acol < screen->area_col + screen->area_w;
  DAW_UI_HIT hit = in_area ? daw_ui_hit(&screen->lo, ar, ac)
                           : (DAW_UI_HIT){DAW_UI_HIT_NONE, -1, -1};

  if (in_area && mouse->action == CTUI_MOUSE_SCROLL) {
    /* sideways (a tilt): along the devices, as the wheel does */
    screen->scroll += daw_screen_wheel_x(screen, mouse, 4);
    screen->scroll = screen->scroll < 0 ? 0 : screen->scroll;
    return 1;
  }

  if (mouse->action == CTUI_MOUSE_SCROLL_UP ||
      mouse->action == CTUI_MOUSE_SCROLL_DOWN) {
    int dir = mouse->action == CTUI_MOUSE_SCROLL_UP ? 1 : -1;
    const DAW_UI_SLOT *high_slot =
        hit.kind == DAW_UI_HIT_SLOT ? &screen->lo.slot[hit.index] : NULL;

    if (high_slot && high_slot->node && screen->focus >= 0 &&
        (hit.index == screen->focus ||
         hit.index + high_slot->pair == screen->focus)) {
      /* a focused EQ node: its band's Q */
      DAW_DEVICE *device = screen->lo.panel[high_slot->panel].dev;
      DAW_UI_CURVE curve;
      const int band = daw_ui_bands_band_of(device, high_slot->param);

      for (uint32_t k = 0; band >= 0 && k < device->type->n_pictures; k++) {
        if (daw_ui_curve(device, &device->type->pictures[k], &curve) &&
            band < curve.n) {
          const DAW_PARAM_INFO *param = &device->type->params[curve.q[band]];
          daw_screen_device_param(
              screen, device, curve.q[band],
              daw_ui_step(param, device->params[curve.q[band]], dir,
                          (mouse->mods & CTUI_MOD_SHIFT) != 0));
          break;
        }
      }

      return 1;
    }

    if (hit.kind == DAW_UI_HIT_SLOT && hit.index == screen->focus) {
      /* only the knob focused (a click): passing over the others the
       * wheel scrolls on */
      daw_screen_step_focus(screen, dir, (mouse->mods & CTUI_MOD_SHIFT) != 0,
                            0);
      return 1;
    }

    if (in_area) {
      screen->scroll -= dir * 4;
      screen->scroll = screen->scroll < 0 ? 0 : screen->scroll;
      return 1;
    }

    return 0;
  }

  if (mouse->action == CTUI_MOUSE_PRESS && mouse->button == 2 &&
      (hit.kind == DAW_UI_HIT_MODULATOR || hit.kind == DAW_UI_HIT_MOD_ADD)) {
    screen->msg[0] = '\0';
    screen->pane = PANE_DEVICES; /* a rack's modulator's menu (d13b) */
    daw_screen_rack_mod_menu(screen, hit.panel, hit.index,
                             hit.kind == DAW_UI_HIT_MOD_ADD, mouse->row,
                             mouse->col);

    return 1;
  }

  if (mouse->action == CTUI_MOUSE_PRESS && mouse->button == 2 &&
      hit.kind == DAW_UI_HIT_SLOT) {
    screen->msg[0] = '\0';
    screen->pane = PANE_DEVICES;
    daw_screen_menu_open(screen, hit.index, mouse->row,
                         mouse->col); /* a right click */

    return 1;
  }

  if (mouse->action == CTUI_MOUSE_PRESS && mouse->button == 2 && in_area &&
      screen->detail == DETAIL_DEVICES) {
    /* a panel's menu (a mixer's: the chain's), or the empty part's */
    screen->msg[0] = '\0';
    screen->pane = PANE_DEVICES;
    daw_screen_device_menu(
        screen, hit.panel >= 0 ? screen->lo.panel[hit.panel].dev : NULL,
        mouse->row, mouse->col);

    return 1;
  }

  if (mouse->action != CTUI_MOUSE_PRESS || mouse->button != 0) {
    return 0;
  }

  screen->msg[0] = '\0';
  screen->typing = 0;

  /* the transport bar's ▶, ● and ♩ */
  if (row == 0 && acol >= 1 && acol <= 2) {
    if (screen->st.playing) {
      daw_engine_stop(screen->e);
      daw_screen_record_stop(screen);
    }

    else {
      daw_screen_play(screen, 1);
    }

    return 1;
  }

  if (row == 0 && acol >= 3 && acol <= 4) {
    daw_screen_record(screen);
    return 1;
  }

  if (row == 0 && acol >= 5 && acol <= 6) {
    daw_engine_metronome(screen->e, !screen->st.metronome);
    return 1;
  }

  /* the bar's ∿ (Automation Arm) and ↺, each there only when lit */
  const int arm_col = 7;
  const int back_col = screen->auto_arm ? 9 : 7;

  if (row == 0 && screen->auto_arm && acol >= arm_col && acol <= arm_col + 1) {
    daw_screen_auto_arm(screen);
    return 1;
  }

  if (row == 0 && acol >= back_col && acol <= back_col + 1 &&
      daw_screen_auto_any_off(screen)) {
    daw_screen_auto_reenable(screen);
    return 1;
  }

  if (in_area) {
    screen->pane = PANE_DEVICES;
    const long long now = daw_screen_now_ms();

    if (hit.kind == DAW_UI_HIT_PLUS && hit.panel >= 0) {
      daw_screen_add_menu_in(screen, screen->lo.panel[hit.panel].dev,
                             mouse->row, mouse->col);
      return 1;
    }

    if (hit.kind == DAW_UI_HIT_PLUS ||
        (hit.kind == DAW_UI_HIT_NONE && screen->click_slot == -7 &&
         now - screen->click_ms < DOUBLE_MS)) {
      screen->click_ms = 0;
      daw_screen_add_menu(screen, mouse->row,
                          mouse->col); /* the +, a double click */
      return 1;
    }

    if (hit.kind == DAW_UI_HIT_NONE) {
      screen->click_slot = -7;
      screen->click_ms = now;
    }

    if (hit.kind == DAW_UI_HIT_NONE || hit.kind == DAW_UI_HIT_PANEL) {
      screen->focus = -1; /* off the knobs: none focused */
      screen->dev_sel = 0;
    }

    if (hit.panel >= 0 &&
        (hit.kind == DAW_UI_HIT_PANEL || hit.kind == DAW_UI_HIT_TITLE ||
         hit.kind == DAW_UI_HIT_GROUP || hit.kind == DAW_UI_HIT_PICTURE)) {
      /* the device itself: what a load from the browser goes onto, what
       * alt+<- -> moves */
      daw_screen_select_device(screen, screen->lo.panel[hit.panel].dev);
    }
  }

  if (hit.kind == DAW_UI_HIT_TITLE || hit.kind == DAW_UI_HIT_GROUP) {
    DAW_DEVICE *device = screen->lo.panel[hit.panel].dev;
    const DAW_UI_PANEL *panel = &screen->lo.panel[hit.panel];

    if (hit.kind == DAW_UI_HIT_TITLE && device->type->plugin &&
        !panel->folded) {
      char st[96];
      const DAW_PLUGIN_STATUS status =
          daw_screen_plugin_status(screen, device, st, sizeof st);

      if (status == DAW_PLUGIN_FAILED || status == DAW_PLUGIN_CRASHED) {
        daw_screen_plugin_restart(screen, device); /* its top edge: "crashed" */
        return 1;
      }

      if (status == DAW_PLUGIN_RUNNING && ac >= panel->col + panel->w - 4 &&
          ac <= panel->col + panel->w - 2) {
        daw_screen_plugin_editor(screen, device); /* its ⧉ */
        return 1;
      }
    }

    /* a double click on the title, or on a group's name: folded (d10a) */
    const int code = hit.kind == DAW_UI_HIT_TITLE ? -8 : -9;
    const long long now = daw_screen_now_ms();

    if (screen->click_slot == code && screen->click_dev == device->id &&
        screen->click_group == hit.index &&
        now - screen->click_ms < DOUBLE_MS) {
      screen->click_ms = 0;
      daw_screen_fold(screen, device,
                      hit.kind == DAW_UI_HIT_TITLE ? -1 : hit.index);
      return 1;
    }

    screen->click_slot = code;
    screen->click_dev = device->id;
    screen->click_group = hit.index;
    screen->click_ms = now;

    if (hit.kind == DAW_UI_HIT_TITLE) {
      screen->dev_drag = device->id; /* dragged on: moved along its chain */
      screen->dev_moved = 0;
      screen->dev_row = row - screen->area_row;
      screen->dev_col = col;
    }

    return 1;
  }

  if (hit.kind == DAW_UI_HIT_PANEL && hit.panel >= 0 &&
      screen->lo.panel[hit.panel].dev &&
      screen->lo.panel[hit.panel].dev->type->plugin) {
    /* a plugin's panel, off its knobs: its parameters */
    daw_screen_params_open(screen, screen->lo.panel[hit.panel].dev);
    return 1;
  }

  switch (hit.kind) {
  case DAW_UI_HIT_SLOT: {
    long long ms = daw_screen_now_ms();
    DAW_DEVICE *device;
    const DAW_PARAM_INFO *info =
        daw_screen_slot_info(screen, hit.index, &device);
    screen->focus = hit.index;
    const DAW_UI_SLOT *slot = &screen->lo.slot[hit.index];

    if (slot->kind == DAW_UI_SLOT_MOD_SRC ||
        slot->kind == DAW_UI_SLOT_MOD_DST) {
      /* a matrix row's source or target: picked from its list */
      int sr;
      int screen_col;

      if (!daw_screen_area_cell(screen, slot->row, slot->col, &sr,
                                &screen_col)) {
        sr = mouse->row - DAW_SCREEN_BAR_H;
        screen_col = mouse->col;
      }

      daw_screen_menu_open(screen, hit.index, sr + DAW_SCREEN_BAR_H + 1,
                           screen_col);
      return 1;
    }

    if ((mouse->mods & CTUI_MOD_ALT) &&
        daw_screen_depth_drag_start(screen, mouse)) {
      return 1; /* a route's depth (d13b) */
    }

    if (hit.index == screen->click_slot && ms - screen->click_ms < DOUBLE_MS) {
      daw_screen_set_param(screen, hit.index,
                           info->def); /* a double click: the default */
      screen->click_ms = 0;
      return 1;
    }

    screen->click_ms = ms;
    screen->click_slot = hit.index;

    if (info->scale == DAW_SCALE_TOGGLE) {
      daw_screen_set_param(
          screen, hit.index,
          daw_screen_slot_value(screen, hit.index) >= 0.5f ? 0.0f : 1.0f);
      return 1;
    }

    screen->drag = 1;
    screen->gesture++; /* a drag of its own: one undo */
    screen->drag_slot = hit.index;
    screen->drag_px = mouse->py >= 0;
    screen->drag_y0 = screen->drag_px ? mouse->py : mouse->row;
    /* a handle: where the pointer is (shift: from where it was, finely) */
    screen->drag_handle =
        slot->kind == DAW_UI_SLOT_HANDLE && !(mouse->mods & CTUI_MOD_SHIFT);

    if (screen->drag_handle) {
      daw_screen_handle_press(screen, mouse);
    }

    screen->drag_across = slot->kind == DAW_UI_SLOT_MOD_AMT ||
                          (slot->kind == DAW_UI_SLOT_HANDLE && !slot->axis);
    screen->drag_x0 = screen->drag_px ? mouse->px : mouse->col;
    screen->drag_fine = (mouse->mods & CTUI_MOD_SHIFT) != 0;
    screen->drag_norm0 =
        daw_param_to_norm(info, daw_screen_slot_value(screen, hit.index));
    ctui_pointer_shape(screen->drag_across ? "ew-resize" : "ns-resize");

    return 1;
  }

  case DAW_UI_HIT_POWER:
    daw_screen_bypass(screen, screen->lo.panel[hit.panel].dev);
    return 1;
  case DAW_UI_HIT_FOLD:
    daw_screen_fold(screen, screen->lo.panel[hit.panel].dev, -1);
    return 1;
  case DAW_UI_HIT_RACK_LIST:
  case DAW_UI_HIT_RACK_KNOBS:
    daw_screen_rack_view(screen, screen->lo.panel[hit.panel].dev,
                         hit.kind == DAW_UI_HIT_RACK_KNOBS);
    return 1;
  case DAW_UI_HIT_SOURCE:
    daw_screen_mod_drag_start(screen, hit.panel, hit.index, row, col);
    return 1;
  case DAW_UI_HIT_MODULATOR: /* a rack's (d13b): dragged, or its menu */
    daw_screen_mod_drag_start(screen, hit.panel, -1 - hit.index, row, col);
    return 1;
  case DAW_UI_HIT_MOD_ADD:
    daw_screen_rack_mod_menu(screen, hit.panel, hit.index, 1,
                             row + DAW_SCREEN_BAR_H + 1, col);
    return 1;
  case DAW_UI_HIT_PICTURE:
    if (!daw_screen_bars_click(screen, hit.panel, hit.index, ar, ac)) {
      daw_screen_picture_open(screen, hit.panel, hit.index);
    }

    return 1;
  case DAW_UI_HIT_CHAIN:
    daw_screen_show_chain(screen, screen->lo.panel[hit.panel].dev, hit.index);
    screen->focus = -1;
    screen->dev_sel = 0;
    return 1;
  case DAW_UI_HIT_MUTE:
    daw_screen_mute(
        screen, &screen->lo.panel[hit.panel].dev->chains[hit.index]->mixer, 0);
    return 1;
  case DAW_UI_HIT_SOLO:
    daw_screen_mute(
        screen, &screen->lo.panel[hit.panel].dev->chains[hit.index]->mixer, 1);
    return 1;
  case DAW_UI_HIT_RETURN_PRE: {
    DAW_CHAIN *chain = screen->lo.panel[hit.panel].dev->returns[hit.index];
    daw_screen_edit(screen,
                    chain->pre ? "Sends post fader" : "Sends pre fader");
    daw_edit_touch(screen->h, &chain->pre, sizeof chain->pre);
    chain->pre = !chain->pre;
    daw_screen_done(screen);
    daw_screen_reinstall(screen);

    return 1;
  }

  case DAW_UI_HIT_RETURN: {
    DAW_DEVICE *rack = screen->lo.panel[hit.panel].dev;
    daw_screen_show_chain(screen, rack, (int)rack->n_chains + hit.index);
    screen->focus = -1;
    screen->dev_sel = 0;

    return 1;
  }

  case DAW_UI_HIT_PAD: {
    /* a pad: shown and heard; an empty one picked for the next sample */
    DAW_DEVICE *rack = screen->lo.panel[hit.panel].dev;
    int idx = daw_ui_pad_chain(rack, hit.index);
    char name[8];

    daw_keys_name(hit.index, name, sizeof name);
    if (idx < 0) {
      screen->pad_note = hit.index;
      snprintf(screen->msg, sizeof screen->msg,
               "Pad %s: load a sample onto it from the browser (ctrl+B).",
               name);
      return 1;
    }

    screen->pad_note = -1;
    daw_screen_show_chain(screen, rack, idx);
    screen->focus = -1;
    screen->dev_sel = 0;

    if (hit.index <= 127) {
      daw_screen_preview(screen, (uint8_t)hit.index);
    }

    return 1;
  }

  default:
    return 0;
  }
}
