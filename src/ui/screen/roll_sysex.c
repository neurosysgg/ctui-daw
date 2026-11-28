#define _POSIX_C_SOURCE 200809L

/* The piano roll panel's SysEx lane (the MIDI update's m5c; ui/roll.h's
 * last section): a clip's messages as markers at their ticks, each
 * labelled by its maker and length. shift+A gives it the keys -- Enter
 * puts in a .syx from the SysEx folder at the cursor, shift+← → moves the
 * one there a grid step, Del deletes it --, a click picks one up to drag,
 * a right click deletes. A .syx from the browser goes in through its send
 * box (c). Each edit one command. roll_lane.c hands the panel's parts on
 * here while this lane's shown. */

#include <stdlib.h>

#include "screen.h"
#include "screen_internal.h"

#define GAP_MS 20.0 /* config.json's sysex_gap_ms when it says none */

int daw_screen_roll_sysex_on(const SCREEN *s) {
  return s->rlane_on && s->rlane.kind == DAW_EV_SYSEX;
}

static DAW_CLIP *clip_of(SCREEN *s) {
  DAW_CLIP *c = s->roll_clip;
  return c && !c->sample ? c : NULL;
}

static void changed(SCREEN *s) {
  daw_screen_reinstall(s);
  if (s->p->looping) {
    daw_engine_loop(s->e, 1, s->p->loop[0], s->p->loop[1]);
  }
}

/* the message in the cell starting at tick (zoom ticks wide), -1 none */
static int at_cell(const SCREEN *s, const DAW_CLIP *c, int64_t tick) {
  const int64_t zoom = s->roll.time.zoom > 0 ? s->roll.time.zoom : 1;
  for (size_t i = 0; i < c->n_sysex; i++) {
    if (c->sysex[i].tick >= tick && c->sysex[i].tick < tick + zoom) {
      return (int)i;
    }
  }
  return -1;
}

void daw_screen_roll_sysex_draw(SCREEN *s, CTUI_COMPOSITOR *c, int y) {
  const DAW_CLIP *clip = s->roll_clip;
  const int h = daw_screen_roll_panel(s), w = daw_screen_roll_w(s),
            x0 = daw_screen_roll_col(s);
  const DAW_ARR_VIEW *v = &s->roll.time;
  for (int r = 0; r < h; r++) {
    daw_screen_fill(s, c, y + r, s->area_col, DAW_ROLL_KEYS_W, " ", &s->text);
    daw_screen_fill(s, c, y + r, x0, w, " ", &s->frame);
  }
  char name[16], label[64];
  daw_roll_lane_name(s->rlane, 1, name, sizeof name);
  daw_screen_put_cut(s, c, y, s->area_col, name, DAW_ROLL_KEYS_W,
                     s->rlane_keys ? &s->sel : &s->dim);
  if (h > 1) {
    snprintf(label, sizeof label, "%zu", clip->n_sysex);
    daw_screen_put_cut(s, c, y + 1, s->area_col, label, DAW_ROLL_KEYS_W,
                       &s->text);
  }
  if (w <= 0) {
    return;
  }
  const int row = y + (h - 1) / 2;
  if (!clip->n_sysex) {
    daw_screen_put_cut(s, c, row, x0 + 1,
                       "no SysEx: shift+A then Enter puts a .syx in", w - 1,
                       &s->dim);
  }
  for (size_t i = 0; i < clip->n_sysex; i++) {
    const int x = daw_arr_tick_col(v, clip->sysex[i].tick);
    if (x < 0 || x >= w) {
      continue;
    }
    daw_screen_put(s, c, row, x0 + x, "◆", &s->accent);
    if (i > 0 && daw_arr_tick_col(v, clip->sysex[i - 1].tick) == x) {
      continue; /* in the first's cell: counted there */
    }
    /* its label up to the next marker's column, "+n" more in its cell */
    int next = w, more = 0;
    for (size_t k = i + 1; k < clip->n_sysex; k++) {
      const int nx = daw_arr_tick_col(v, clip->sysex[k].tick);
      if (nx > x) {
        next = nx < w ? nx : w;
        break;
      }
      more++;
    }
    char one[48];
    daw_roll_sysex_label(clip, i, one, sizeof one);
    snprintf(label, sizeof label, more ? "%s +%d" : "%s", one, more);
    daw_screen_put_cut(s, c, row, x0 + x + 1, label, next - x - 2, &s->text);
  }
  const int cc = daw_arr_tick_col(v, s->rtick);
  if (s->rlane_keys && s->pane == PANE_DEVICES && cc >= 0 && cc < w) {
    const int at = at_cell(s, clip, daw_arr_col_tick(v, cc));
    daw_screen_put(s, c, row, x0 + cc, at >= 0 ? "◆" : "▒", &s->sel);
    if (at >= 0 && h > 1) { /* what it is, under it */
      char t[160];
      daw_roll_sysex_text(clip, (size_t)at, t, sizeof t);
      daw_screen_put_cut(s, c, row + 1, x0, t, w, &s->dim);
    }
  }
}

void daw_screen_roll_sysex_files(SCREEN *s, int row, int col) {
  if (!daw_ui_sysex_dir(s->rsx_dir, sizeof s->rsx_dir)) {
    snprintf(s->msg, sizeof s->msg, "No folder for SysEx.");
    return;
  }
  s->n_rsx_file = daw_ui_sysex_files(s->rsx_dir, s->rsx_file, 24);
  if (!s->n_rsx_file) {
    snprintf(s->msg, sizeof s->msg,
             "No .syx in %.300s: receive one (Edit > SysEx...), or pick one "
             "in the browser and press c.",
             s->rsx_dir);
    return;
  }
  CTUI_POPMENU_ITEM *it = s->menu_items;
  s->n_menu_text = 0;
  for (int k = 0; k < s->n_rsx_file; k++) {
    it[k] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(s, "%.60s", s->rsx_file[k]),
        .act = DAW_SCREEN_ACT_ROLL,
        .arg = DAW_SCREEN_ROLL_SYX + k};
  }
  daw_screen_menu_show(s, s->n_rsx_file, row, col);
}

int daw_screen_roll_sysex_put(SCREEN *s, const DAW_SYX *x, double gap_ms) {
  DAW_CLIP *c = s->detail == DETAIL_CLIP ? clip_of(s) : NULL;
  if (!c) {
    snprintf(s->msg, sizeof s->msg, "Open a MIDI clip first.");
    return 0;
  }
  daw_screen_edit(s, "Put in SysEx");
  const int n = daw_roll_sysex_put(s->h, c, s->rtick, x->bytes, x->at, x->len,
                                   x->n, &s->p->tempo, s->p->rate, gap_ms);
  daw_screen_done(s);
  changed(s);
  s->rlane_on = 1;
  s->rlane = (DAW_ROLL_LANE){DAW_EV_SYSEX, 0};
  if (n < 0) {
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return 0;
  }
  snprintf(s->msg, sizeof s->msg,
           "%d SysEx message%s put in at the cursor, %.0f ms apart.", n,
           n == 1 ? "" : "s", gap_ms);
  return 1;
}

void daw_screen_roll_sysex_pick(SCREEN *s, int act) {
  const int k = act - DAW_SCREEN_ROLL_SYX;
  if (k < 0 || k >= s->n_rsx_file) {
    return;
  }
  char path[4400], err[512];
  snprintf(path, sizeof path, "%s/%s", s->rsx_dir, s->rsx_file[k]);
  DAW_SYX x;
  if (!daw_syx_read(path, &x, err, sizeof err)) {
    daw_screen_fail(s, "%.500s", err);
    return;
  }
  daw_screen_roll_sysex_put(
      s, &x,
      s->sx.gap_ms > 0 ? s->sx.gap_ms
                       : daw_screen_config_number("sysex_gap_ms", GAP_MS));
  daw_syx_free(&x);
}

int daw_screen_roll_sysex_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  DAW_CLIP *c = clip_of(s);
  if (!s->rlane_keys || !c) {
    return 0;
  }
  const int shift = (k->mods & CTUI_MOD_SHIFT) != 0;
  const int alt = (k->mods & CTUI_MOD_ALT) != 0;
  const int ctrl = (k->mods & CTUI_MOD_CTRL) != 0;
  const DAW_ARR_VIEW *v = &s->roll.time;
  const int cc = daw_arr_tick_col(v, s->rtick);
  const int at = at_cell(s, c, daw_arr_col_tick(v, cc));
  if (k->type == CTUI_KEY_ENTER && !ctrl) {
    const int y0 = s->area_row + 1 + daw_screen_roll_rows(s);
    daw_screen_roll_sysex_files(s, y0, daw_screen_roll_col(s) + cc);
    return 1;
  }
  if ((k->type == CTUI_KEY_LEFT || k->type == CTUI_KEY_RIGHT) && shift &&
      !alt && !ctrl) {
    if (at < 0) {
      snprintf(s->msg, sizeof s->msg, "No SysEx at the cursor.");
      return 1;
    }
    const int dir = k->type == CTUI_KEY_LEFT ? -1 : 1;
    const int64_t to = daw_screen_roll_step(s, s->rtick, dir);
    daw_screen_edit(s, "Move SysEx");
    daw_roll_sysex_move(s->h, c, (size_t)at, to);
    daw_screen_done(s);
    s->rtick = to < 0 ? 0 : to;
    changed(s);
    return 1;
  }
  if (k->type == CTUI_KEY_DELETE ||
      (k->type == CTUI_KEY_CHAR && (k->ch == 0x7f || k->ch == 0x08))) {
    if (at < 0) {
      snprintf(s->msg, sizeof s->msg, "No SysEx at the cursor.");
      return 1;
    }
    daw_screen_edit(s, "Delete SysEx");
    daw_roll_sysex_remove(s->h, c, (size_t)at);
    daw_screen_done(s);
    changed(s);
    return 1;
  }
  if (k->type == CTUI_KEY_ESC) {
    s->rlane_keys = 0;
    return 1;
  }
  return 0;
}

void daw_screen_roll_sysex_press(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                                 int gc) {
  DAW_CLIP *c = clip_of(s);
  if (!c) {
    return;
  }
  const int64_t col = daw_arr_col_tick(&s->roll.time, gc);
  const int at = at_cell(s, c, col);
  if (m->button == 2) { /* right: the one there out, else a new lane */
    if (at >= 0) {
      daw_screen_edit(s, "Delete SysEx");
      daw_roll_sysex_remove(s->h, c, (size_t)at);
      daw_screen_done(s);
      changed(s);
    } else {
      daw_screen_roll_lane_menu(s, m->row, m->col);
    }
    return;
  }
  s->rtick = at >= 0 ? c->sysex[at].tick
             : daw_screen_snaps(s, 1, m->mods)
                 ? daw_screen_roll_snap(s, col, -1)
                 : col;
  s->gesture++;
  s->ld.on = at >= 0;
  s->ld.at = at;
  if (at >= 0) {
    ctui_pointer_shape("move");
  }
}

int daw_screen_roll_sysex_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                               int col) {
  DAW_CLIP *c = clip_of(s);
  if (m->action == CTUI_MOUSE_RELEASE || m->button < 0 || !c) {
    s->ld.on = 0;
    s->gesture++;
    ctui_pointer_shape("default");
    return 1;
  }
  if (m->action != CTUI_MOUSE_MOTION || s->ld.at < 0 ||
      (size_t)s->ld.at >= c->n_sysex) {
    return 1;
  }
  const int64_t t =
      daw_arr_col_tick(&s->roll.time, col - daw_screen_roll_col(s));
  int64_t tick =
      daw_screen_snaps(s, 1, m->mods) ? daw_screen_roll_snap(s, t, -1) : t;
  tick = tick < 0 ? 0 : tick;
  if (tick == c->sysex[s->ld.at].tick) {
    return 1;
  }
  daw_edit_begin(s->h, "Move SysEx",
                 ((uint64_t)(uintptr_t)c * 41u) ^ (s->gesture << 1));
  s->ld.at = (int)daw_roll_sysex_move(s->h, c, (size_t)s->ld.at, tick);
  daw_screen_done(s);
  s->rtick = tick;
  changed(s);
  return 1;
}
