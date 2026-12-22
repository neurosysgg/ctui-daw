#define _POSIX_C_SOURCE 200809L
#include "import/files.h"
#include "io/cpu.h"
#include "io/livehint.h"
#include "screen.h"
#include "screen_internal.h"
#include <sys/stat.h>

/* a press or the wheel on a frozen track's devices or notes (d9e):
 * stopped, said why -- its own mixer's panel still answers */
static int frozen_area(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                       int col) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t || !t->frozen ||
      (m->action != CTUI_MOUSE_PRESS && m->action != CTUI_MOUSE_SCROLL_UP &&
       m->action != CTUI_MOUSE_SCROLL_DOWN)) {
    return 0;
  }
  if (s->detail == DETAIL_DEVICES) {
    const DAW_UI_HIT hit =
        daw_ui_hit(&s->lo, r - s->area_row, col - s->area_col + s->scroll);
    if (hit.panel >= 0 && !s->lo.panel[hit.panel].dev &&
        s->lo.panel[hit.panel].mixer == &t->chain.mixer) {
      return 0;
    }
  }
  return daw_screen_frozen(s, t);
}

/* the scrollbar at screen cell (r, col): the lanes' (the timeline's
 * column after the last), the song's (the master's row under the lanes,
 * while there's more of it than shows), the devices' (their area's last
 * row, while the chain's shown and wider than it) */
static int scrollbar_at(const SCREEN *s, int r, int col) {
  if (!s->mixer && col == s->tl_col + s->tl_w && r >= s->lane_row &&
      r < s->lane_row + s->lane_rows &&
      daw_arr_lanes_rows(s->lanes, s->n_lanes) > s->lane_rows) {
    return SB_LANES;
  }
  if (!s->mixer && r == s->lane_row + s->lane_rows && col >= s->tl_col &&
      col < s->tl_col + s->tl_w && daw_screen_time_cols(s) > s->tl_w) {
    return SB_TIME;
  }
  if (s->detail == DETAIL_DEVICES && s->area_h > 1 &&
      r == s->area_row + s->area_h - 1 && col >= s->area_col &&
      col < s->area_col + s->area_w && s->lo.w > s->area_w) {
    return SB_CHAIN;
  }
  return SB_NONE;
}

/* the dragged scrollbar's view to the pointer at (r, col) */
static void scroll_to(SCREEN *s, int r, int col) {
  if (s->sb_drag == SB_LANES) {
    s->view.top = daw_screen_scroll_at(r - s->lane_row, s->lane_rows,
                                       daw_arr_lanes_rows(s->lanes, s->n_lanes),
                                       s->lane_rows);
  } else if (s->sb_drag == SB_TIME) {
    s->view.left =
        (int64_t)daw_screen_scroll_at(col - s->tl_col, s->tl_w,
                                      daw_screen_time_cols(s), s->tl_w) *
        s->view.zoom;
  } else if (s->sb_drag == SB_CHAIN) {
    s->scroll =
        daw_screen_scroll_at(col - s->area_col, s->area_w, s->lo.w, s->area_w);
  }
}

/* a fine scroll (a hi-res wheel's eighths, a touchpad, a tilt: amounts in
 * 120ths of a click): the views know whole clicks down, so its vertical
 * part goes round as those; then, sideways or short of a click, once as
 * itself, for what moves across (daw_screen_wheel_x()). The Arrangement
 * takes its amounts as they are, once, whichever reaches it first */
static int fine_scroll(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  CTUI_MOUSE_EVENT_DATA *m = ev->event_data;
  const CTUI_MOUSE_EVENT_DATA fine = *m;
  const int n = ctui_scroll_clicks(&s->wheel_rest, fine.scroll_y);
  s->fine = &fine;
  s->fine_took = 0;
  int r = 0;
  for (int i = 0; i < (n < 0 ? -n : n) && !s->fine_took; i++) {
    *m = fine;
    m->action = n < 0 ? CTUI_MOUSE_SCROLL_UP : CTUI_MOUSE_SCROLL_DOWN;
    m->scroll_x = m->scroll_y = 0;
    r |= daw_screen_on_mouse(self, ev);
  }
  if (!s->fine_took && (n == 0 || fine.scroll_x)) {
    *m = fine;
    r |= daw_screen_on_mouse(self, ev);
  }
  *m = fine;
  s->fine = NULL;
  return r;
}

int daw_screen_wheel_x(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                       int per_click) {
  if (m->action != CTUI_MOUSE_SCROLL || !m->scroll_x) {
    return 0;
  }
  return ctui_scroll_clicks(&s->wheel_x_rest, m->scroll_x * per_click);
}

int daw_screen_on_mouse(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  CTUI_MOUSE_EVENT_DATA *m = ev->event_data;
  if (m->action == CTUI_MOUSE_SCROLL && !s->fine) {
    return fine_scroll(self, ev);
  }
  if (daw_screen_bar_mouse(s, m) || daw_screen_menu_mouse(s, m)) {
    return 1;
  }
  if (m->action == CTUI_MOUSE_PRESS) {
    daw_screen_glide_land(s); /* the click's on what's there, not on the
                               * way to it */
  }
  /* pixels from the screen's top from here, as rows are from self->y */
  int cell_w = 0, cell_h = 0;
  ctui_cell_px(&cell_w, &cell_h);
  if (m->py >= 0) {
    m->py -= DAW_SCREEN_BAR_H * cell_h;
  }
  if (s->td.on) {
    return daw_screen_tempo_drag(s, m);
  }
  if (s->he.on) {
    return daw_screen_lane_edge_drag(s, m);
  }
  if (s->sb_drag) {
    if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
      scroll_to(s, m->row - self->y, m->col - self->x);
    } else if (m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
      s->sb_drag = SB_NONE;
    }
    return 1;
  }
  if (s->mdrag.on) {
    return daw_screen_mod_drag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->lfo.drag) {
    return daw_screen_lfo_drag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->fm.drag) {
    return daw_screen_fm_drag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->md.on) {
    return daw_screen_mixer_drag(s, m);
  }
  if (s->drag) {
    if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
      daw_screen_drag_to(s, m);
      return 1;
    }
    if (m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
      s->drag = 0;
      s->drag_depth = 0;
      s->gesture++;
      ctui_pointer_shape("default");
      if (s->rebuild) {
        s->rebuild = 0;
        daw_screen_reinstall(s);
      }
      return 1;
    }
  }
  if (m->action == CTUI_MOUSE_PRESS && (s->ad.on || s->tl.on)) {
    s->ad.on = s->tl.on = 0; /* its release never came: the edit ends */
    daw_screen_done(s);
  }
  if (m->action == CTUI_MOUSE_PRESS &&
      (s->cd.on || s->sep_drag || s->nd.on || s->vd.on || s->rs.drag ||
       s->tmove.on || s->dev_drag)) {
    /* its release never came */
    s->cd.on = s->sep_drag = s->nd.on = s->vd.on = s->tmove.on = 0;
    s->dev_drag = 0;
    s->rs.on = s->rs.drag && s->rs.moved;
    s->rs.drag = 0;
  }
  if (s->tmove.on) {
    return daw_screen_track_drag(s, m, m->row - self->y);
  }
  if (s->dev_drag) {
    return daw_screen_device_drag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->nd.on) {
    return daw_screen_roll_drag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->vd.on) {
    return daw_screen_roll_vel_drag(s, m, m->row - self->y);
  }
  if (s->ld.on) {
    return daw_screen_roll_lane_drag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->cv_mdrag) {
    return daw_screen_clip_mdrag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->cd.on) {
    return daw_screen_arranger_drag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->rs.drag) {
    return daw_screen_range_drag(s, m, m->row - self->y, m->col - self->x);
  }
  if (s->ad.on) {
    return daw_screen_auto_drag(s, m, m->row - self->y);
  }
  if (s->tl.on) {
    return daw_screen_tempo_lane_drag(s, m);
  }
  if (s->sep_drag) {
    if (m->action == CTUI_MOUSE_MOTION && m->button == 0) {
      /* the line follows the pointer: the devices below it */
      s->chain_h = self->h - 1 - PIANO_H - (m->row - self->y + 1);
      s->chain_h = s->chain_h < 0 ? 0 : s->chain_h;
    } else if (m->action == CTUI_MOUSE_RELEASE || m->button < 0) {
      s->sep_drag = 0;
      ctui_pointer_shape("default");
    }
    return 1;
  }
  if (s->help) {
    /* the wheel scrolls it, a click closes it; nothing reaches under it */
    if (m->action == CTUI_MOUSE_SCROLL_UP ||
        m->action == CTUI_MOUSE_SCROLL_DOWN) {
      s->help_scroll =
          daw_help_scroll(&s->help_box, s->help_scroll,
                          m->action == CTUI_MOUSE_SCROLL_UP ? -3 : 3);
    } else if (m->action == CTUI_MOUSE_PRESS) {
      s->help = 0;
    }
    return 1;
  }
  if (s->set_on) {
    daw_screen_settings_mouse(s, m, m->row - self->y, m->col - self->x);
    return 1;
  }
  if (s->pj_on) {
    daw_screen_projects_mouse(s, m, m->row - self->y, m->col - self->x);
    return 1;
  }
  if (s->sv_on) {
    daw_screen_start_mouse(s, m, m->row - self->y, m->col - self->x);
    return 1;
  }
  if (s->plist_on &&
      daw_screen_params_mouse(s, m, m->row - self->y, m->col - self->x, self->h,
                              self->w)) {
    return 1;
  }
  if (s->in_picking) {
    daw_screen_inputs_mouse(s, m, m->row - self->y, m->col - self->x, self->h,
                            self->w);
    return 1;
  }
  if (s->ex.on || s->mx.on || s->nf.on || s->fz.f || s->fz.waiting ||
      s->sx.on) {
    /* the exports', the info's, the freeze's or the librarian's keys only */
    return 1;
  }
  if (s->picking) {
    daw_screen_picker_mouse(s, m, self->h, self->w);
    return 1;
  }
  if (m->action == CTUI_MOUSE_PRESS) {
    s->typing = 0; /* a click anywhere ends a prompt (it named a target) */
  }
  int r = m->row - self->y, col = m->col - self->x;
  /* the browser: the wheel moves its cursor, a click picks an entry, a
   * second on it opens or loads it */
  if (s->br_on && col < BROWSER_W && r >= 2) { /* under the transport */
    int n = daw_screen_browser_rows(self->h);
    if (m->action == CTUI_MOUSE_SCROLL_UP ||
        m->action == CTUI_MOUSE_SCROLL_DOWN) {
      daw_browser_move(&s->br, m->action == CTUI_MOUSE_SCROLL_UP ? -3 : 3, n);
      return 1;
    }
    if (m->action == CTUI_MOUSE_PRESS && m->button == 0 && r >= 3 &&
        r < 3 + n) {
      int at = s->br.scroll + r - 3;
      long long t = daw_screen_now_ms();
      s->br_focus = 1;
      if (at < (int)s->br.n) {
        int again = at == s->br.cursor && t - s->click_ms < DOUBLE_MS;
        daw_browser_move(&s->br, at - s->br.cursor, n);
        s->click_ms = again ? 0 : t;
        s->click_slot = -1;
        char path[4096];
        if (again && daw_browser_enter(&s->br, path, sizeof path) == 0) {
          daw_screen_load_path(s, path, 0);
        }
      }
      return 1;
    }
    return m->action == CTUI_MOUSE_PRESS;
  }
  if (m->action == CTUI_MOUSE_PRESS && m->button == 0 &&
      (s->sb_drag = scrollbar_at(s, r, col)) != SB_NONE) {
    scroll_to(s, r, col);
    return 1;
  }
  if (r >= s->ruler_row && r < s->sep_row && col >= daw_screen_left(s)) {
    s->msg[0] = '\0';
    if (s->fine && !s->mixer) {
      /* a fine scroll's clicks: the Arrangement takes the amounts */
      if (s->fine_took) {
        return 1;
      }
      s->fine_took = 1;
      CTUI_MOUSE_EVENT_DATA f = *m;
      f.action = CTUI_MOUSE_SCROLL;
      f.scroll_x = s->fine->scroll_x;
      f.scroll_y = s->fine->scroll_y;
      return daw_screen_arranger_mouse(s, &f, r, col);
    }
    return s->mixer ? daw_screen_mixer_mouse(s, m, r, col)
                    : daw_screen_arranger_mouse(s, m, r, col);
  }
  if (r == s->sep_row && m->action == CTUI_MOUSE_PRESS && m->button == 0) {
    s->sep_drag = 1;
    ctui_pointer_shape("ns-resize");
    return 1;
  }
  if (r >= s->area_row && r < s->area_row + s->area_h && col >= s->area_col &&
      col < s->area_col + s->area_w && frozen_area(s, m, r, col)) {
    return 1; /* a frozen track's devices and notes locked (d9e) */
  }
  if (s->detail == DETAIL_LFO && r >= s->area_row &&
      r < s->area_row + s->area_h && col >= s->area_col &&
      col < s->area_col + s->area_w) {
    s->msg[0] = '\0';
    return daw_screen_lfo_mouse(s, m, r, col);
  }
  if (s->detail == DETAIL_FM && r >= s->area_row &&
      r < s->area_row + s->area_h && col >= s->area_col &&
      col < s->area_col + s->area_w) {
    s->msg[0] = '\0';
    return daw_screen_fm_mouse(s, m, r, col);
  }
  if (s->detail == DETAIL_CLIP && r >= s->area_row &&
      r < s->area_row + s->area_h && col >= s->area_col &&
      col < s->area_col + s->area_w) {
    s->msg[0] = '\0';
    return daw_screen_roll_mouse(s, m, r, col);
  }
  const int acol = col;
  if (r == 0 && daw_screen_transport_mouse(s, m, acol)) {
    s->msg[0] = '\0';
    return 1;
  }
  int ar = r - s->area_row, ac = acol - s->area_col + s->scroll;
  int in_area = ar >= 0 && ar < s->area_h && acol >= s->area_col &&
                acol < s->area_col + s->area_w;
  DAW_UI_HIT hit = in_area ? daw_ui_hit(&s->lo, ar, ac)
                           : (DAW_UI_HIT){DAW_UI_HIT_NONE, -1, -1};
  if (in_area && m->action == CTUI_MOUSE_SCROLL) {
    /* sideways (a tilt): along the devices, as the wheel does */
    s->scroll += daw_screen_wheel_x(s, m, 4);
    s->scroll = s->scroll < 0 ? 0 : s->scroll;
    return 1;
  }
  if (m->action == CTUI_MOUSE_SCROLL_UP ||
      m->action == CTUI_MOUSE_SCROLL_DOWN) {
    int dir = m->action == CTUI_MOUSE_SCROLL_UP ? 1 : -1;
    const DAW_UI_SLOT *hs =
        hit.kind == DAW_UI_HIT_SLOT ? &s->lo.slot[hit.index] : NULL;
    if (hs && hs->node && s->focus >= 0 &&
        (hit.index == s->focus || hit.index + hs->pair == s->focus)) {
      /* a focused EQ node: its band's Q */
      DAW_DEVICE *d = s->lo.panel[hs->panel].dev;
      DAW_UI_CURVE cv;
      const int b = daw_ui_bands_band_of(d, hs->param);
      for (uint32_t k = 0; b >= 0 && k < d->type->n_pictures; k++) {
        if (daw_ui_curve(d, &d->type->pictures[k], &cv) && b < cv.n) {
          const DAW_PARAM_INFO *qi = &d->type->params[cv.q[b]];
          daw_screen_device_param(s, d, cv.q[b],
                                  daw_ui_step(qi, d->params[cv.q[b]], dir,
                                              (m->mods & CTUI_MOD_SHIFT) != 0));
          break;
        }
      }
      return 1;
    }
    if (hit.kind == DAW_UI_HIT_SLOT && hit.index == s->focus) {
      /* only the knob focused (a click): passing over the others the
       * wheel scrolls on */
      daw_screen_step_focus(s, dir, (m->mods & CTUI_MOD_SHIFT) != 0, 0);
      return 1;
    }
    if (in_area) {
      s->scroll -= dir * 4;
      s->scroll = s->scroll < 0 ? 0 : s->scroll;
      return 1;
    }
    return 0;
  }
  if (m->action == CTUI_MOUSE_PRESS && m->button == 2 &&
      (hit.kind == DAW_UI_HIT_MODULATOR || hit.kind == DAW_UI_HIT_MOD_ADD)) {
    s->msg[0] = '\0';
    s->pane = PANE_DEVICES; /* a rack's modulator's menu (d13b) */
    daw_screen_rack_mod_menu(s, hit.panel, hit.index,
                             hit.kind == DAW_UI_HIT_MOD_ADD, m->row, m->col);
    return 1;
  }
  if (m->action == CTUI_MOUSE_PRESS && m->button == 2 &&
      hit.kind == DAW_UI_HIT_SLOT) {
    s->msg[0] = '\0';
    s->pane = PANE_DEVICES;
    daw_screen_menu_open(s, hit.index, m->row, m->col); /* a right click */
    return 1;
  }
  if (m->action == CTUI_MOUSE_PRESS && m->button == 2 && in_area &&
      s->detail == DETAIL_DEVICES) {
    /* a panel's menu (a mixer's: the chain's), or the empty part's */
    s->msg[0] = '\0';
    s->pane = PANE_DEVICES;
    daw_screen_device_menu(
        s, hit.panel >= 0 ? s->lo.panel[hit.panel].dev : NULL, m->row, m->col);
    return 1;
  }
  if (m->action != CTUI_MOUSE_PRESS || m->button != 0) {
    return 0;
  }
  s->msg[0] = '\0';
  s->typing = 0;
  /* the transport bar's ▶, ● and ♩ */
  if (r == 0 && acol >= 1 && acol <= 2) {
    if (s->st.playing) {
      daw_engine_stop(s->e);
      daw_screen_record_stop(s);
    } else {
      daw_screen_play(s, 1);
    }
    return 1;
  }
  if (r == 0 && acol >= 3 && acol <= 4) {
    daw_screen_record(s);
    return 1;
  }
  if (r == 0 && acol >= 5 && acol <= 6) {
    daw_engine_metronome(s->e, !s->st.metronome);
    return 1;
  }
  /* the bar's ∿ (Automation Arm) and ↺, each there only when lit */
  const int arm_col = 7, back_col = s->auto_arm ? 9 : 7;
  if (r == 0 && s->auto_arm && acol >= arm_col && acol <= arm_col + 1) {
    daw_screen_auto_arm(s);
    return 1;
  }
  if (r == 0 && acol >= back_col && acol <= back_col + 1 &&
      daw_screen_auto_any_off(s)) {
    daw_screen_auto_reenable(s);
    return 1;
  }
  if (in_area) {
    s->pane = PANE_DEVICES;
    const long long now = daw_screen_now_ms();
    if (hit.kind == DAW_UI_HIT_PLUS && hit.panel >= 0) {
      daw_screen_add_menu_in(s, s->lo.panel[hit.panel].dev, m->row, m->col);
      return 1;
    }
    if (hit.kind == DAW_UI_HIT_PLUS ||
        (hit.kind == DAW_UI_HIT_NONE && s->click_slot == -7 &&
         now - s->click_ms < DOUBLE_MS)) {
      s->click_ms = 0;
      daw_screen_add_menu(s, m->row, m->col); /* the +, a double click */
      return 1;
    }
    if (hit.kind == DAW_UI_HIT_NONE) {
      s->click_slot = -7;
      s->click_ms = now;
    }
    if (hit.kind == DAW_UI_HIT_NONE || hit.kind == DAW_UI_HIT_PANEL) {
      s->focus = -1; /* off the knobs: none focused */
      s->dev_sel = 0;
    }
    if (hit.panel >= 0 &&
        (hit.kind == DAW_UI_HIT_PANEL || hit.kind == DAW_UI_HIT_TITLE ||
         hit.kind == DAW_UI_HIT_GROUP || hit.kind == DAW_UI_HIT_PICTURE)) {
      /* the device itself: what a load from the browser goes onto, what
       * alt+<- -> moves */
      daw_screen_select_device(s, s->lo.panel[hit.panel].dev);
    }
  }
  if (hit.kind == DAW_UI_HIT_TITLE || hit.kind == DAW_UI_HIT_GROUP) {
    DAW_DEVICE *d = s->lo.panel[hit.panel].dev;
    const DAW_UI_PANEL *pp = &s->lo.panel[hit.panel];
    if (hit.kind == DAW_UI_HIT_TITLE && d->type->plugin && !pp->folded) {
      char st[96];
      const DAW_PLUGIN_STATUS ps =
          daw_screen_plugin_status(s, d, st, sizeof st);
      if (ps == DAW_PLUGIN_FAILED || ps == DAW_PLUGIN_CRASHED) {
        daw_screen_plugin_restart(s, d); /* its top edge: "crashed" */
        return 1;
      }
      if (ps == DAW_PLUGIN_RUNNING && ac >= pp->col + pp->w - 4 &&
          ac <= pp->col + pp->w - 2) {
        daw_screen_plugin_editor(s, d); /* its ⧉ */
        return 1;
      }
    }
    /* a double click on the title, or on a group's name: folded (d10a) */
    const int code = hit.kind == DAW_UI_HIT_TITLE ? -8 : -9;
    const long long now = daw_screen_now_ms();
    if (s->click_slot == code && s->click_dev == d->id &&
        s->click_group == hit.index && now - s->click_ms < DOUBLE_MS) {
      s->click_ms = 0;
      daw_screen_fold(s, d, hit.kind == DAW_UI_HIT_TITLE ? -1 : hit.index);
      return 1;
    }
    s->click_slot = code;
    s->click_dev = d->id;
    s->click_group = hit.index;
    s->click_ms = now;
    if (hit.kind == DAW_UI_HIT_TITLE) {
      s->dev_drag = d->id; /* dragged on: moved along its chain */
      s->dev_moved = 0;
      s->dev_row = r - s->area_row;
      s->dev_col = col;
    }
    return 1;
  }
  if (hit.kind == DAW_UI_HIT_PANEL && hit.panel >= 0 &&
      s->lo.panel[hit.panel].dev && s->lo.panel[hit.panel].dev->type->plugin) {
    /* a plugin's panel, off its knobs: its parameters */
    daw_screen_params_open(s, s->lo.panel[hit.panel].dev);
    return 1;
  }
  switch (hit.kind) {
  case DAW_UI_HIT_SLOT: {
    long long t = daw_screen_now_ms();
    DAW_DEVICE *d;
    const DAW_PARAM_INFO *pi = daw_screen_slot_info(s, hit.index, &d);
    s->focus = hit.index;
    const DAW_UI_SLOT *sl = &s->lo.slot[hit.index];
    if (sl->kind == DAW_UI_SLOT_MOD_SRC || sl->kind == DAW_UI_SLOT_MOD_DST) {
      /* a matrix row's source or target: picked from its list */
      int sr, sc;
      if (!daw_screen_area_cell(s, sl->row, sl->col, &sr, &sc)) {
        sr = m->row - DAW_SCREEN_BAR_H;
        sc = m->col;
      }
      daw_screen_menu_open(s, hit.index, sr + DAW_SCREEN_BAR_H + 1, sc);
      return 1;
    }
    if ((m->mods & CTUI_MOD_ALT) && daw_screen_depth_drag_start(s, m)) {
      return 1; /* a route's depth (d13b) */
    }
    if (hit.index == s->click_slot && t - s->click_ms < DOUBLE_MS) {
      daw_screen_set_param(s, hit.index,
                           pi->def); /* a double click: the default */
      s->click_ms = 0;
      return 1;
    }
    s->click_ms = t;
    s->click_slot = hit.index;
    if (pi->scale == DAW_SCALE_TOGGLE) {
      daw_screen_set_param(s, hit.index,
                           daw_screen_slot_value(s, hit.index) >= 0.5f ? 0.0f
                                                                       : 1.0f);
      return 1;
    }
    s->drag = 1;
    s->gesture++; /* a drag of its own: one undo */
    s->drag_slot = hit.index;
    s->drag_px = m->py >= 0;
    s->drag_y0 = s->drag_px ? m->py : m->row;
    /* a handle: where the pointer is (shift: from where it was, finely) */
    s->drag_handle =
        sl->kind == DAW_UI_SLOT_HANDLE && !(m->mods & CTUI_MOD_SHIFT);
    if (s->drag_handle) {
      daw_screen_handle_press(s, m);
    }
    s->drag_across = sl->kind == DAW_UI_SLOT_MOD_AMT ||
                     (sl->kind == DAW_UI_SLOT_HANDLE && !sl->axis);
    s->drag_x0 = s->drag_px ? m->px : m->col;
    s->drag_fine = (m->mods & CTUI_MOD_SHIFT) != 0;
    s->drag_norm0 = daw_param_to_norm(pi, daw_screen_slot_value(s, hit.index));
    ctui_pointer_shape(s->drag_across ? "ew-resize" : "ns-resize");
    return 1;
  }
  case DAW_UI_HIT_POWER:
    daw_screen_bypass(s, s->lo.panel[hit.panel].dev);
    return 1;
  case DAW_UI_HIT_FOLD:
    daw_screen_fold(s, s->lo.panel[hit.panel].dev, -1);
    return 1;
  case DAW_UI_HIT_RACK_LIST:
  case DAW_UI_HIT_RACK_KNOBS:
    daw_screen_rack_view(s, s->lo.panel[hit.panel].dev,
                         hit.kind == DAW_UI_HIT_RACK_KNOBS);
    return 1;
  case DAW_UI_HIT_SOURCE:
    daw_screen_mod_drag_start(s, hit.panel, hit.index, r, col);
    return 1;
  case DAW_UI_HIT_MODULATOR: /* a rack's (d13b): dragged, or its menu */
    daw_screen_mod_drag_start(s, hit.panel, -1 - hit.index, r, col);
    return 1;
  case DAW_UI_HIT_MOD_ADD:
    daw_screen_rack_mod_menu(s, hit.panel, hit.index, 1,
                             r + DAW_SCREEN_BAR_H + 1, col);
    return 1;
  case DAW_UI_HIT_PICTURE:
    if (!daw_screen_bars_click(s, hit.panel, hit.index, ar, ac)) {
      daw_screen_picture_open(s, hit.panel, hit.index);
    }
    return 1;
  case DAW_UI_HIT_CHAIN:
    daw_screen_show_chain(s, s->lo.panel[hit.panel].dev, hit.index);
    s->focus = -1;
    s->dev_sel = 0;
    return 1;
  case DAW_UI_HIT_MUTE:
    daw_screen_mute(s, &s->lo.panel[hit.panel].dev->chains[hit.index]->mixer,
                    0);
    return 1;
  case DAW_UI_HIT_SOLO:
    daw_screen_mute(s, &s->lo.panel[hit.panel].dev->chains[hit.index]->mixer,
                    1);
    return 1;
  case DAW_UI_HIT_RETURN_PRE: {
    DAW_CHAIN *ch = s->lo.panel[hit.panel].dev->returns[hit.index];
    daw_screen_edit(s, ch->pre ? "Sends post fader" : "Sends pre fader");
    daw_edit_touch(s->h, &ch->pre, sizeof ch->pre);
    ch->pre = !ch->pre;
    daw_screen_done(s);
    daw_screen_reinstall(s);
    return 1;
  }
  case DAW_UI_HIT_RETURN: {
    DAW_DEVICE *rack = s->lo.panel[hit.panel].dev;
    daw_screen_show_chain(s, rack, (int)rack->n_chains + hit.index);
    s->focus = -1;
    s->dev_sel = 0;
    return 1;
  }
  case DAW_UI_HIT_PAD: {
    /* a pad: shown and heard; an empty one picked for the next sample */
    DAW_DEVICE *rack = s->lo.panel[hit.panel].dev;
    int k = daw_ui_pad_chain(rack, hit.index);
    char nn[8];
    daw_keys_name(hit.index, nn, sizeof nn);
    if (k < 0) {
      s->pad_note = hit.index;
      snprintf(s->msg, sizeof s->msg,
               "Pad %s: load a sample onto it from the browser (ctrl+B).", nn);
      return 1;
    }
    s->pad_note = -1;
    daw_screen_show_chain(s, rack, k);
    s->focus = -1;
    s->dev_sel = 0;
    if (hit.index <= 127) {
      daw_screen_preview(s, (uint8_t)hit.index);
    }
    return 1;
  }
  default:
    return 0;
  }
}
