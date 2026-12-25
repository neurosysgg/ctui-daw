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

int daw_screen_roll_sysex_on(const SCREEN *screen) {
  return screen->rlane_on && screen->rlane.kind == DAW_EV_SYSEX;
}

static DAW_CLIP *clip_of(SCREEN *screen) {
  DAW_CLIP *clip = screen->roll_clip;
  return clip && !clip->sample ? clip : NULL;
}

static void changed(SCREEN *screen) {
  daw_screen_reinstall(screen);
  if (screen->p->looping) {
    daw_engine_loop(screen->e, 1, screen->p->loop[0], screen->p->loop[1]);
  }
}

/* the message in the cell starting at tick (zoom ticks wide), -1 none */
static int at_cell(const SCREEN *screen, const DAW_CLIP *clip, int64_t tick) {
  const int64_t zoom = screen->roll.time.zoom > 0 ? screen->roll.time.zoom : 1;
  for (size_t i = 0; i < clip->n_sysex; i++) {
    if (clip->sysex[i].tick >= tick && clip->sysex[i].tick < tick + zoom) {
      return (int)i;
    }
  }

  return -1;
}

void daw_screen_roll_sysex_draw(SCREEN *screen, CTUI_COMPOSITOR *comp, int y) {
  const DAW_CLIP *clip = screen->roll_clip;
  const int h = daw_screen_roll_panel(screen);
  const int w = daw_screen_roll_w(screen);
  const int x0 = daw_screen_roll_col(screen);
  const DAW_ARR_VIEW *view = &screen->roll.time;

  for (int r = 0; r < h; r++) {
    daw_screen_fill(screen, comp, y + r, screen->area_col, DAW_ROLL_KEYS_W, " ",
                    &screen->text);
    daw_screen_fill(screen, comp, y + r, x0, w, " ", &screen->frame);
  }

  char name[16];
  char label[64];

  daw_roll_lane_name(screen->rlane, 1, name, sizeof name);
  daw_screen_put_cut(screen, comp, y, screen->area_col, name, DAW_ROLL_KEYS_W,
                     screen->rlane_keys ? &screen->sel : &screen->dim);

  if (h > 1) {
    snprintf(label, sizeof label, "%zu", clip->n_sysex);
    daw_screen_put_cut(screen, comp, y + 1, screen->area_col, label,
                       DAW_ROLL_KEYS_W, &screen->text);
  }

  if (w <= 0) {
    return;
  }

  const int row = y + (h - 1) / 2;
  if (!clip->n_sysex) {
    daw_screen_put_cut(screen, comp, row, x0 + 1,
                       "no SysEx: shift+A then Enter puts a .syx in", w - 1,
                       &screen->dim);
  }

  for (size_t i = 0; i < clip->n_sysex; i++) {
    const int x = daw_arr_tick_col(view, clip->sysex[i].tick);
    if (x < 0 || x >= w) {
      continue;
    }

    daw_screen_put(screen, comp, row, x0 + x, "◆", &screen->accent);
    if (i > 0 && daw_arr_tick_col(view, clip->sysex[i - 1].tick) == x) {
      continue; /* in the first's cell: counted there */
    }

    /* its label up to the next marker's column, "+n" more in its cell */
    int next = w;
    int more = 0;

    for (size_t k = i + 1; k < clip->n_sysex; k++) {
      const int col = daw_arr_tick_col(view, clip->sysex[k].tick);
      if (col > x) {
        next = col < w ? col : w;
        break;
      }

      more++;
    }

    char one[48];
    daw_roll_sysex_label(clip, i, one, sizeof one);
    snprintf(label, sizeof label, more ? "%s +%d" : "%s", one, more);
    daw_screen_put_cut(screen, comp, row, x0 + x + 1, label, next - x - 2,
                       &screen->text);
  }

  const int cc = daw_arr_tick_col(view, screen->rtick);
  if (screen->rlane_keys && screen->pane == PANE_DEVICES && cc >= 0 && cc < w) {
    const int at = at_cell(screen, clip, daw_arr_col_tick(view, cc));
    daw_screen_put(screen, comp, row, x0 + cc, at >= 0 ? "◆" : "▒",
                   &screen->sel);

    if (at >= 0 && h > 1) {
      /* what it is, under it */
      char text[160];
      daw_roll_sysex_text(clip, (size_t)at, text, sizeof text);
      daw_screen_put_cut(screen, comp, row + 1, x0, text, w, &screen->dim);
    }
  }
}

void daw_screen_roll_sysex_files(SCREEN *screen, int row, int col) {
  if (!daw_ui_sysex_dir(screen->rsx_dir, sizeof screen->rsx_dir)) {
    snprintf(screen->msg, sizeof screen->msg, "No folder for SysEx.");
    return;
  }

  screen->n_rsx_file =
      daw_ui_sysex_files(screen->rsx_dir, screen->rsx_file, 24);
  if (!screen->n_rsx_file) {
    snprintf(screen->msg, sizeof screen->msg,
             "No .syx in %.300s: receive one (Edit > SysEx...), or pick one "
             "in the browser and press c.",
             screen->rsx_dir);
    return;
  }

  CTUI_POPMENU_ITEM *items = screen->menu_items;
  screen->n_menu_text = 0;

  for (int k = 0; k < screen->n_rsx_file; k++) {
    items[k] = (CTUI_POPMENU_ITEM){
        .label = daw_screen_menu_text(screen, "%.60s", screen->rsx_file[k]),
        .act = DAW_SCREEN_ACT_ROLL,
        .arg = DAW_SCREEN_ROLL_SYX + k};
  }

  daw_screen_menu_show(screen, screen->n_rsx_file, row, col);
}

int daw_screen_roll_sysex_put(SCREEN *screen, const DAW_SYX *syx,
                              double gap_ms) {
  DAW_CLIP *clip = screen->detail == DETAIL_CLIP ? clip_of(screen) : NULL;
  if (!clip) {
    snprintf(screen->msg, sizeof screen->msg, "Open a MIDI clip first.");
    return 0;
  }

  daw_screen_edit(screen, "Put in SysEx");
  const int count = daw_roll_sysex_put(
      screen->h, clip, screen->rtick, syx->bytes, syx->at, syx->len, syx->n,
      &screen->p->tempo, screen->p->rate, gap_ms);

  daw_screen_done(screen);
  changed(screen);
  screen->rlane_on = 1;
  screen->rlane = (DAW_ROLL_LANE){DAW_EV_SYSEX, 0};

  if (count < 0) {
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return 0;
  }

  snprintf(screen->msg, sizeof screen->msg,
           "%d SysEx message%s put in at the cursor, %.0f ms apart.", count,
           count == 1 ? "" : "s", gap_ms);
  return 1;
}

void daw_screen_roll_sysex_pick(SCREEN *screen, int act) {
  const int idx = act - DAW_SCREEN_ROLL_SYX;
  if (idx < 0 || idx >= screen->n_rsx_file) {
    return;
  }

  char path[4400];
  char err[512];
  snprintf(path, sizeof path, "%s/%s", screen->rsx_dir, screen->rsx_file[idx]);
  DAW_SYX syx;

  if (!daw_syx_read(path, &syx, err, sizeof err)) {
    daw_screen_fail(screen, "%.500s", err);
    return;
  }

  daw_screen_roll_sysex_put(
      screen, &syx,
      screen->sx.gap_ms > 0 ? screen->sx.gap_ms
                            : daw_screen_config_number("sysex_gap_ms", GAP_MS));
  daw_syx_free(&syx);
}

int daw_screen_roll_sysex_key(SCREEN *screen,
                              const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  DAW_CLIP *clip = clip_of(screen);
  if (!screen->rlane_keys || !clip) {
    return 0;
  }

  const int shift = (keypress->mods & CTUI_MOD_SHIFT) != 0;
  const int alt = (keypress->mods & CTUI_MOD_ALT) != 0;
  const int ctrl = (keypress->mods & CTUI_MOD_CTRL) != 0;
  const DAW_ARR_VIEW *view = &screen->roll.time;
  const int cc = daw_arr_tick_col(view, screen->rtick);
  const int at = at_cell(screen, clip, daw_arr_col_tick(view, cc));

  if (keypress->type == CTUI_KEY_ENTER && !ctrl) {
    const int y0 = screen->area_row + 1 + daw_screen_roll_rows(screen);
    daw_screen_roll_sysex_files(screen, y0, daw_screen_roll_col(screen) + cc);
    return 1;
  }

  if ((keypress->type == CTUI_KEY_LEFT || keypress->type == CTUI_KEY_RIGHT) &&
      shift && !alt && !ctrl) {
    if (at < 0) {
      snprintf(screen->msg, sizeof screen->msg, "No SysEx at the cursor.");
      return 1;
    }

    const int dir = keypress->type == CTUI_KEY_LEFT ? -1 : 1;
    const int64_t to = daw_screen_roll_step(screen, screen->rtick, dir);

    daw_screen_edit(screen, "Move SysEx");
    daw_roll_sysex_move(screen->h, clip, (size_t)at, to);
    daw_screen_done(screen);
    screen->rtick = to < 0 ? 0 : to;
    changed(screen);

    return 1;
  }

  if (keypress->type == CTUI_KEY_DELETE ||
      (keypress->type == CTUI_KEY_CHAR &&
       (keypress->ch == 0x7f || keypress->ch == 0x08))) {
    if (at < 0) {
      snprintf(screen->msg, sizeof screen->msg, "No SysEx at the cursor.");
      return 1;
    }

    daw_screen_edit(screen, "Delete SysEx");
    daw_roll_sysex_remove(screen->h, clip, (size_t)at);
    daw_screen_done(screen);
    changed(screen);

    return 1;
  }

  if (keypress->type == CTUI_KEY_ESC) {
    screen->rlane_keys = 0;
    return 1;
  }

  return 0;
}

void daw_screen_roll_sysex_press(SCREEN *screen,
                                 const CTUI_MOUSE_EVENT_DATA *mouse,
                                 int grid_col) {
  DAW_CLIP *clip = clip_of(screen);
  if (!clip) {
    return;
  }

  const int64_t col = daw_arr_col_tick(&screen->roll.time, grid_col);
  const int at = at_cell(screen, clip, col);

  if (mouse->button == 2) {
    /* right: the one there out, else a new lane */
    if (at >= 0) {
      daw_screen_edit(screen, "Delete SysEx");
      daw_roll_sysex_remove(screen->h, clip, (size_t)at);
      daw_screen_done(screen);
      changed(screen);
    }

    else {
      daw_screen_roll_lane_menu(screen, mouse->row, mouse->col);
    }

    return;
  }

  screen->rtick = at >= 0 ? clip->sysex[at].tick
                  : daw_screen_snaps(screen, 1, mouse->mods)
                      ? daw_screen_roll_snap(screen, col, -1)
                      : col;
  screen->gesture++;
  screen->ld.on = at >= 0;
  screen->ld.at = at;

  if (at >= 0) {
    ctui_pointer_shape("move");
  }
}

int daw_screen_roll_sysex_drag(SCREEN *screen,
                               const CTUI_MOUSE_EVENT_DATA *mouse, int col) {
  DAW_CLIP *clip = clip_of(screen);
  if (mouse->action == CTUI_MOUSE_RELEASE || mouse->button < 0 || !clip) {
    screen->ld.on = 0;
    screen->gesture++;
    ctui_pointer_shape("default");

    return 1;
  }

  if (mouse->action != CTUI_MOUSE_MOTION || screen->ld.at < 0 ||
      (size_t)screen->ld.at >= clip->n_sysex) {
    return 1;
  }

  const int64_t tick_at =
      daw_arr_col_tick(&screen->roll.time, col - daw_screen_roll_col(screen));
  int64_t tick = daw_screen_snaps(screen, 1, mouse->mods)
                     ? daw_screen_roll_snap(screen, tick_at, -1)
                     : tick_at;

  tick = tick < 0 ? 0 : tick;
  if (tick == clip->sysex[screen->ld.at].tick) {
    return 1;
  }

  daw_edit_begin(screen->h, "Move SysEx",
                 ((uint64_t)(uintptr_t)clip * 41u) ^ (screen->gesture << 1));
  screen->ld.at =
      (int)daw_roll_sysex_move(screen->h, clip, (size_t)screen->ld.at, tick);
  daw_screen_done(screen);
  screen->rtick = tick;
  changed(screen);

  return 1;
}
