#define _POSIX_C_SOURCE 200809L
#include "import/files.h"
#include "io/cpu.h"
#include "io/livehint.h"
#include "screen.h"
#include "screen_internal.h"
#include <sys/stat.h>

static void typed(SCREEN *screen, const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  size_t len = strlen(screen->text_in);
  if (keypress->type == CTUI_KEY_ESC) {
    screen->typing = 0;
  }

  else if (keypress->type == CTUI_KEY_ENTER &&
           screen->typing_for == TYPE_PRESET) {
    screen->typing = 0;
    daw_screen_save_preset(screen, screen->text_in);
  }

  else if (keypress->type == CTUI_KEY_ENTER &&
           screen->typing_for == TYPE_TRACK_PRESET) {
    screen->typing = 0;
    daw_screen_save_track_preset(screen, screen->text_in);
  }

  else if (keypress->type == CTUI_KEY_ENTER &&
           screen->typing_for == TYPE_LIBRARY_PRESET) {
    screen->typing = 0;
    daw_screen_library_save(screen, screen->text_in);
  }

  else if (keypress->type == CTUI_KEY_ENTER &&
           screen->typing_for == TYPE_RANGE) {
    daw_screen_range_set(screen, screen->text_in);
  }

  else if (keypress->type == CTUI_KEY_ENTER &&
           screen->typing_for == TYPE_SAVE) {
    daw_screen_save_project(screen, screen->text_in);
  }

  else if (keypress->type == CTUI_KEY_ENTER &&
           screen->typing_for == TYPE_TEMPLATE) {
    daw_screen_save_template(screen, screen->text_in);
  }

  else if (keypress->type == CTUI_KEY_ENTER &&
           screen->typing_for == TYPE_RENAME) {
    DAW_TRACK *track = daw_screen_track(screen);
    screen->typing = 0;

    if (track && screen->text_in[0] && strcmp(screen->text_in, track->name)) {
      daw_screen_edit(screen, "Rename track");
      daw_edit_name(screen->h, &track->name, screen->text_in);
      daw_screen_done(screen);
    }
  }

  else if (keypress->type == CTUI_KEY_ENTER &&
           screen->typing_for == TYPE_CLIP_NAME) {
    screen->typing = 0;
    daw_screen_rename_clip(screen, screen->text_in);
  }

  else if (keypress->type == CTUI_KEY_ENTER &&
           screen->typing_for == TYPE_LANE_CC) {
    daw_screen_roll_lane_typed(screen);
  }

  else if (keypress->type == CTUI_KEY_ENTER &&
           screen->typing_for == TYPE_DEPTH) {
    daw_screen_depth_typed(screen);
  }

  else if (keypress->type == CTUI_KEY_ENTER &&
           screen->typing_for == TYPE_MIXER) {
    daw_screen_mixer_typed(screen);
  }

  else if (keypress->type == CTUI_KEY_ENTER &&
           (screen->typing_for == TYPE_TEMPO ||
            screen->typing_for == TYPE_TEMPO_AT)) {
    daw_screen_tempo_typed(screen);
  }

  else if (keypress->type == CTUI_KEY_ENTER) {
    float value;
    DAW_DEVICE *device;
    const DAW_PARAM_INFO *info =
        daw_screen_slot_info(screen, screen->focus, &device);

    if (device ? daw_screen_param_parse(screen, device,
                                        screen->lo.slot[screen->focus].param,
                                        screen->text_in, &value)
               : daw_param_parse(info, screen->text_in, &value)) {
      daw_screen_set_param(screen, screen->focus, value);
      screen->typing = 0;
    }

    else {
      snprintf(screen->msg, sizeof screen->msg, "Not a %s: %s", info->name,
               screen->text_in);
    }
  }

  else if (keypress->type == CTUI_KEY_CHAR &&
           (keypress->ch == 0x7f || keypress->ch == 8)) {
    if (len) {
      screen->text_in[len - 1] = '\0';
    }
  }

  else if (keypress->type == CTUI_KEY_CHAR && keypress->ch >= 0x20 &&
           keypress->ch < 0x7f && len + 1 < sizeof screen->text_in) {
    screen->text_in[len] = (char)keypress->ch;
    screen->text_in[len + 1] = '\0';
  }
}

/* a mixer's mute or solo ("mute") flipped: "Mute", "Unmute" */
void daw_screen_mute(SCREEN *screen, DAW_MIXER *mixer, int solo) {
  int *flag = solo ? &mixer->solo : &mixer->mute;
  const char *what = solo ? "solo" : "mute";
  char label[64];

  snprintf(label, sizeof label, "%s%s", *flag ? "Un" : "", what);
  if (!*flag) {
    label[0] = (char)(label[0] - 'a' + 'A');
  }

  daw_screen_edit(screen, label);
  daw_edit_touch(screen->h, flag, sizeof *flag);
  *flag = !*flag;
  daw_screen_done(screen);
  daw_screen_mixer_live(screen, mixer, DAW_SCREEN_LIVE_HEARD);
}

/* the place a key has on a US layout, lower case: what notes go by */
static uint32_t place(const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  if (keypress->type != CTUI_KEY_CHAR || keypress->mods) {
    return 0;
  }

  return keypress->base ? keypress->base : keypress->ch;
}

/* the help's keys while it's open: it scrolls, ? and Esc close it, the
 * rest does nothing */
static void help_key(SCREEN *screen, const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  const DAW_HELP_BOX *box = &screen->help_box;
  int page = box->rows > 1 ? box->rows - 1 : 1;
  int delta = 0;

  switch (keypress->type) {
  case CTUI_KEY_ESC:
    screen->help = 0;
    return;
  case CTUI_KEY_UP:
    delta = -1;
    break;
  case CTUI_KEY_DOWN:
    delta = 1;
    break;
  case CTUI_KEY_PGUP:
    delta = -page;
    break;
  case CTUI_KEY_PGDN:
    delta = page;
    break;
  case CTUI_KEY_HOME:
    delta = -box->total;
    break;
  case CTUI_KEY_END:
    delta = box->total;
    break;
  case CTUI_KEY_CHAR:
    if (keypress->ch == '?') {
      screen->help = 0;
      return;
    }

    delta = keypress->ch == ' ' ? page : 0;
    break;
  default:
    break;
  }

  screen->help_scroll = daw_help_scroll(box, screen->help_scroll, delta);
}

/* the model changed under the screen: the song again, the selection
 * kept where it still is */
void daw_screen_play(SCREEN *screen, int from_cursor) {
  if (from_cursor) {
    daw_engine_locate(screen->e,
                      screen->cursor); /* Ableton's: from the marker */
  }

  daw_engine_play_count(screen->e, daw_screen_record_play(screen));
  daw_driver_active(screen->d, 1);
  screen->active = 1;
}

/* kitty keeps ctrl+shift+ for itself (E its hints, T a tab, S, R, O, V, X ...)
 * before we see them, whatever the keyboard protocol says: each of ours is
 * ctrl+alt+ too, and M a MIDI track, ctrl+alt+T being a return's */
static void chord(CTUI_KEYPRESS_EVENT_DATA *keypress) {
  if (keypress->type != CTUI_KEY_CHAR || !(keypress->mods & CTUI_MOD_ALT)) {
    return;
  }

  switch (keypress->ch) {
  case 0x0d: /* ctrl+alt+M */
    keypress->ch = 0x14;
    break;
  case 0x04: /* D */
  case 0x05: /* E */
  case 0x0f: /* O */
  case 0x12: /* R */
  case 0x13: /* S */
  case 0x16: /* V */
  case 0x18: /* X */
    break;
  default:
    return;
  }

  keypress->mods = (keypress->mods & ~(unsigned)CTUI_MOD_ALT) | CTUI_MOD_SHIFT;
}

/* a global command (ui/actions.h) run; the Arrangement's are arr_keys.c's.
 * What a key handler returns. */
static int command(SCREEN *screen, int act) {
  DAW_TRACK *track = daw_screen_track(screen);
  switch (act) {
  case DAW_ACT_SETTINGS:
    daw_screen_settings_open(screen);
    return 1;
  case DAW_ACT_PROJECTS:
    daw_screen_projects_open(screen);
    return 1;
  case DAW_ACT_EXPORT:
    daw_screen_export_open(screen);
    return 1;
  case DAW_ACT_HELP:
    screen->help = 1;
    screen->help_scroll = 0;
    return 1;
  case DAW_ACT_BROWSER:
    if (!screen->br_on) {
      screen->br_on = screen->br_focus = 1;
    }

    else if (screen->br_focus) {
      screen->br_on = screen->br_focus = 0;
    }

    else {
      screen->br_focus = 1;
    }

    return 1;
  case DAW_ACT_UNDO:
  case DAW_ACT_REDO:
    daw_screen_undo(screen, act == DAW_ACT_REDO);
    return 1;
  case DAW_ACT_SAVE:
  case DAW_ACT_SAVE_AS:
    daw_screen_begin_save(screen, act == DAW_ACT_SAVE_AS);
    return 1;
  case DAW_ACT_QUIT:
    return daw_screen_quit(screen);
  case DAW_ACT_PANE:
    screen->pane = screen->pane == PANE_ARRANGE ? PANE_DEVICES : PANE_ARRANGE;
    if (screen->pane == PANE_DEVICES && screen->focus < 0 && !screen->dev_sel &&
        screen->detail != DETAIL_CLIP) {
      daw_screen_move_focus(screen, 1);
    }

    return 1;
  case DAW_ACT_RECORD: /* Ableton's arrangement record */
    daw_screen_record(screen);
    return 1;
  case DAW_ACT_COUNT_IN:
    daw_screen_count_next(screen);
    return 1;
  case DAW_ACT_PUNCH:
    daw_screen_punch(screen);
    return 1;
  case DAW_ACT_AUTO_ARM:
    daw_screen_auto_arm(screen);
    return 1;
  case DAW_ACT_DETAIL: /* Ableton's shift+Tab: the clip's notes, the devices */
    if (screen->detail == DETAIL_CLIP || screen->detail == DETAIL_LFO ||
        screen->detail == DETAIL_FM) {
      screen->detail = DETAIL_DEVICES;
    }

    else if (daw_screen_clip(screen) || screen->roll_clip) {
      daw_screen_roll_open(screen, daw_screen_clip(screen)
                                       ? daw_screen_clip(screen)
                                       : screen->roll_clip);
      daw_screen_roll_check(screen);
    }

    else {
      snprintf(screen->msg, sizeof screen->msg, "No clip at the cursor.");
    }

    return 1;
  case DAW_ACT_PLAY:
  case DAW_ACT_PLAY_ON:
    if (screen->st.playing) {
      daw_engine_stop(screen->e);
      daw_screen_record_stop(screen);
    }

    else {
      daw_screen_play(screen, act == DAW_ACT_PLAY); /* on: where it stopped */
    }

    return 1;
  case DAW_ACT_TEMPO: /* the tempo and meter, typed */
    daw_screen_tempo_prompt(screen, -1);
    return 1;
  case DAW_ACT_KEYBOARD:
    screen->keys_on = !screen->keys_on;
    if (!screen->keys_on) {
      daw_screen_all_notes_off(screen);
    }

    daw_screen_activity(screen);
    return 1;
  case DAW_ACT_TRACK_PREV:
  case DAW_ACT_TRACK_NEXT:
    daw_screen_tracks_one(screen);
    daw_screen_select_track(
        screen, daw_arr_step_track(screen->p, screen->track,
                                   act == DAW_ACT_TRACK_PREV ? -1 : 1));
    screen->reveal = 1;
    return 1;
  case DAW_ACT_REENABLE:
    daw_screen_auto_reenable(screen); /* Ableton's Re-Enable Automation */
    return 1;
  case DAW_ACT_METRONOME:
    daw_engine_metronome(screen->e, !screen->st.metronome);
    return 1;
  case DAW_ACT_MUTE:
  case DAW_ACT_SOLO:
    if (track) {
      daw_screen_mute(screen, &track->chain.mixer, act == DAW_ACT_SOLO);
    }

    return 1;
  default:
    return 0;
  }
}

int daw_screen_on_key(CTUI_WIDGET *self, CTUI_EVENT *event) {
  SCREEN *screen = self->widget_data;
  CTUI_KEYPRESS_EVENT_DATA *keypress = event->event_data;

  screen->msg[0] = '\0';
  /* the command it is: as it came, else as chord() makes it (ctrl+alt+S is
   * a key of its own; ctrl+alt+D reaches the views as ctrl+shift+D) */
  screen->key_ok = daw_screen_key_of(keypress, &screen->key);
  screen->act = daw_screen_key_act(screen, keypress);
  chord(keypress);

  if (screen->act < 0) {
    screen->act = daw_screen_key_act(screen, keypress);
  }

  /* a plain character's command waits for the views (theirs come first,
   * the keyboard's notes too); a chord's or a named key's goes first */
  const int plain = keypress->type == CTUI_KEY_CHAR && keypress->ch >= 0x20 &&
                    !(keypress->mods & (CTUI_MOD_CTRL | CTUI_MOD_ALT));
  if (daw_screen_bar_key(screen, keypress) ||
      daw_screen_menu_key(screen, keypress)) {
    return 1;
  }

  if (keypress->type == CTUI_KEY_ESC &&
      daw_loader_has(screen->loader, IMPORT_KEY)) {
    daw_loader_cancel(screen->loader, IMPORT_KEY); /* u1f */
    snprintf(screen->msg, sizeof screen->msg, "Import stopped.");
    return 1;
  }

  if (screen->dev_drag && keypress->type == CTUI_KEY_ESC) {
    daw_screen_device_drag_end(screen);
    return 1;
  }

  if (screen->help) {
    help_key(screen, keypress);
    return 1;
  }

  if (screen->set_on) {
    daw_screen_settings_key(screen, keypress);
    return 1;
  }

  if (screen->pj_on) {
    daw_screen_projects_key(screen, keypress);
    return 1;
  }

  if ((screen->act == DAW_ACT_SETTINGS || screen->act == DAW_ACT_PROJECTS) &&
      !plain && !screen->typing && !screen->ex.on && !screen->mx.on &&
      !screen->nf.on && !screen->fz.f && !screen->fz.waiting &&
      !screen->sx.on) {
    return command(screen, screen->act); /* over the dialogs too */
  }

  if (screen->sv_on) {
    daw_screen_start_key(screen, keypress);
    return 1;
  }

  if (screen->plist_on) {
    daw_screen_params_key(screen, keypress);
    return 1;
  }

  if (screen->in_picking) {
    daw_screen_inputs_key(screen, keypress);
    return 1;
  }

  if (screen->ex.on) {
    daw_screen_export_key(screen, keypress);
    return 1;
  }

  if (screen->mx.on) {
    daw_screen_midi_export_key(screen, keypress);
    return 1;
  }

  if (screen->nf.on) {
    daw_screen_info_key(screen, keypress);
    return 1;
  }

  if (screen->sx.on) {
    daw_screen_sysex_key(screen, keypress);
    return 1;
  }

  if (screen->fz.f || screen->fz.waiting) {
    daw_screen_freeze_key(screen, keypress);
    return 1;
  }

  if (screen->act == DAW_ACT_EXPORT && !plain) {
    return command(screen, screen->act);
  }

  if (screen->picking) {
    daw_screen_picker_key(screen, keypress);
    return 1;
  }

  /* the help (? as ever: the browser's and the notes' keys after it) */
  if (screen->act == DAW_ACT_HELP && !screen->typing) {
    return command(screen, screen->act);
  }

  if (screen->act == DAW_ACT_BROWSER && !plain && !screen->typing) {
    return command(screen, screen->act);
  }

  if ((screen->act == DAW_ACT_UNDO || screen->act == DAW_ACT_REDO ||
       screen->act == DAW_ACT_SAVE || screen->act == DAW_ACT_SAVE_AS ||
       screen->act == DAW_ACT_QUIT) &&
      !plain && !screen->typing && !screen->drag) {
    return command(screen, screen->act);
  }

  if (screen->br_focus && !screen->typing &&
      daw_screen_browser_key(screen, keypress, self->h)) {
    return 1;
  }

  if (screen->typing) {
    typed(screen, keypress);
    return 1;
  }

  uint32_t at = place(keypress);
  if (screen->keys_on && at) {
    uint8_t pitch;
    if (daw_keys_press(&screen->keys, at, &pitch)) {
      daw_screen_note(screen, 1, pitch);
      if (!screen->releases && screen->n_pending < DAW_KEYS_HELD) {
        screen->pending[screen->n_pending].pitch = pitch;
        screen->pending[screen->n_pending].off_ms =
            daw_screen_now_ms() + NOTE_MS;
        screen->n_pending++;
      }

      return 1;
    }

    if (keypress->repeat || daw_keys_offset(at) >= 0) {
      return 0; /* a held note's repeat */
    }

    if (daw_keys_command(&screen->keys, at)) {
      return 1;
    }
  }

  int fine = (keypress->mods & CTUI_MOD_SHIFT) != 0;
  if ((screen->act == DAW_ACT_PANE || screen->act == DAW_ACT_RECORD ||
       screen->act == DAW_ACT_COUNT_IN || screen->act == DAW_ACT_PUNCH ||
       screen->act == DAW_ACT_AUTO_ARM || screen->act == DAW_ACT_DETAIL) &&
      !plain) {
    return command(screen, screen->act);
  }

  if (screen->pane == PANE_ARRANGE && screen->mixer &&
      daw_screen_mixer_key(screen, keypress)) {
    return 1;
  }

  if (screen->pane == PANE_ARRANGE &&
      daw_screen_arranger_key(screen, keypress)) {
    return 1;
  }

  /* a frozen track's devices and notes locked (d9e) */
  if (screen->pane == PANE_DEVICES && daw_screen_frozen_key(screen, keypress)) {
    return 1;
  }

  if (screen->pane == PANE_DEVICES && screen->detail == DETAIL_CLIP &&
      daw_screen_roll_key(screen, keypress)) {
    return 1;
  }

  if (screen->pane == PANE_DEVICES && screen->detail == DETAIL_LFO &&
      daw_screen_lfo_key(screen, keypress)) {
    return 1;
  }

  if (screen->pane == PANE_DEVICES && screen->detail == DETAIL_FM &&
      daw_screen_fm_key(screen, keypress)) {
    return 1;
  }

  if ((keypress->mods & CTUI_MOD_ALT) &&
      (keypress->type == CTUI_KEY_LEFT || keypress->type == CTUI_KEY_RIGHT)) {
    daw_screen_device_step(screen, keypress->type == CTUI_KEY_LEFT ? -1 : 1);
    return 1;
  }

  /* the views had it: the commands left (the transport's, the keyboard's
   * and the tracks' whatever plays; the rest not while the keyboard's
   * letters are notes) and a plain character's of those above */
  switch (screen->act) {
  case DAW_ACT_PLAY:
  case DAW_ACT_PLAY_ON:
  case DAW_ACT_TEMPO:
  case DAW_ACT_KEYBOARD:
  case DAW_ACT_TRACK_PREV:
  case DAW_ACT_TRACK_NEXT:
    return command(screen, screen->act);
  case DAW_ACT_REENABLE:
  case DAW_ACT_METRONOME:
  case DAW_ACT_MUTE:
  case DAW_ACT_SOLO:
    if (!(plain && screen->keys_on)) {
      return command(screen, screen->act);
    }

    return 0;
  default: {
    const int edit =
        screen->act == DAW_ACT_UNDO || screen->act == DAW_ACT_REDO ||
        screen->act == DAW_ACT_SAVE || screen->act == DAW_ACT_SAVE_AS;
    if (plain && screen->act >= 0 && !screen->keys_on &&
        !daw_actions[screen->act].arrange && !(edit && screen->drag)) {
      return command(screen, screen->act); /* q among them */
    }

    break;
  }
  }

  switch (keypress->type) {
  case CTUI_KEY_TAB:
  case CTUI_KEY_RIGHT:
    daw_screen_move_focus(screen, 1);
    return 1;
  case CTUI_KEY_BACKTAB:
  case CTUI_KEY_LEFT:
    daw_screen_move_focus(screen, -1);
    return 1;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    daw_screen_step_focus(screen, keypress->type == CTUI_KEY_UP ? 1 : -1, fine,
                          0);
    return 1;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    daw_screen_step_focus(screen, keypress->type == CTUI_KEY_PGUP ? 1 : -1, 0,
                          1);
    return 1;
  case CTUI_KEY_ENTER:
    if (screen->focus >= 0 &&
        (screen->lo.slot[screen->focus].kind == DAW_UI_SLOT_MOD_SRC ||
         screen->lo.slot[screen->focus].kind == DAW_UI_SLOT_MOD_DST)) {
      daw_screen_menu_key_open(screen); /* a matrix row's list */
    }

    else {
      daw_screen_begin_typing(screen);
    }

    return 1;
  case CTUI_KEY_F10:
    if (keypress->mods & CTUI_MOD_SHIFT) {
      daw_screen_menu_key_open(screen); /* the focused knob's menu */
      return 1;
    }

    return 0;
  case CTUI_KEY_DELETE:
    if (screen->learning) {
      daw_screen_learn_forget(screen);
    }

    else if (keypress->mods & CTUI_MOD_CTRL) {
      daw_screen_rack_return_delete(screen);
    }

    else if (screen->focus >= 0) {
      daw_screen_set_param(
          screen, screen->focus,
          daw_screen_slot_info(screen, screen->focus, NULL)->def);
    }

    return 1;
  case CTUI_KEY_ESC:
    if (screen->learning) {
      screen->learning = 0;
      return 1;
    }

    screen->focus = -1; /* the knob let go */
    screen->dev_sel = 0;
    screen->pane = PANE_ARRANGE; /* back to the Arrangement */
    return 1;
  case CTUI_KEY_CHAR:
    break;
  default:
    return 0;
  }

  if (keypress->ch == 0x14 && (keypress->mods & CTUI_MOD_ALT)) {
    daw_screen_rack_return_new(screen); /* ctrl+alt+T: a drum rack's return */
    return 1;
  }

  if (screen->keys_on) {
    return 0; /* the letters are notes then */
  }

  switch (keypress->ch) {
  case 'b':
  case 'a':
  case 'c':
  case 'x':
  case 'k':
  case 'K':
  case 'g':
  case 'l':
  case 'r':
  case 'w':
  case 'e':
  case '1':
  case '2':
  case '3':
  case '4':
  case '5':
  case '6':
  case '7':
  case '8':
    if (screen->detail == DETAIL_CLIP) {
      snprintf(screen->msg, sizeof screen->msg,
               "shift+Tab shows the devices first.");
      return 1;
    }

    break;
  default:
    break;
  }

  switch (keypress->ch) {
  case 'b':
    if (daw_screen_selected(screen)) {
      daw_screen_bypass(screen, daw_screen_selected(screen));
    }

    return 1;
  case 'a':
    daw_screen_open_picker(screen);
    return 1;
  case 'c': /* a plugin's parameters (Ableton's Configure) */
    daw_screen_params_open(screen, daw_screen_params_target(screen));
    return 1;
  case 'C': /* a plugin started again: crashed, hung */
    daw_screen_plugin_restart(screen, daw_screen_params_target(screen));
    return 1;
  case 'x':
    daw_screen_remove_focused(screen);
    return 1;
  case 'k':
  case 'K': {
    DAW_DEVICE *device = daw_screen_selected(screen);
    if (device && device->type->takes_audio && keypress->ch == 'K') {
      daw_screen_open_audio_from(screen, device); /* m4c's Audio From */
      return 1;
    }

    if (device && device->type->sends_midi) {
      daw_screen_open_ports(screen, device); /* a MIDI Out's port (m4a) */
      return 1;
    }

    daw_screen_route_next(screen, keypress->ch == 'K');
    return 1;
  }

  case 'g':
    daw_screen_group_focused(screen);
    return 1;
  case 'l':
    daw_screen_learn_toggle(screen);
    return 1;
  case 'r':
    daw_screen_begin_range(screen);
    return 1;
  case 'w':
    daw_screen_begin_preset(screen);
    return 1;
  case 'e': /* a plugin's own editor, FM's view, else an LFO's */
    if (daw_screen_selected(screen) &&
        daw_screen_selected(screen)->type->plugin) {
      daw_screen_plugin_editor(screen, daw_screen_selected(screen));
    }

    else if (daw_ui_fm_is(daw_screen_focused(screen))) {
      daw_screen_fm_open_focused(screen);
    }

    else if (daw_ui_fm_is(daw_screen_selected(screen))) {
      daw_screen_fm_open(screen, daw_screen_selected(screen), -1, 0);
    }

    else {
      daw_screen_lfo_open_focused(screen);
    }

    return 1;
  case '1':
  case '2':
  case '3':
  case '4':
  case '5':
  case '6':
  case '7':
  case '8':
    daw_screen_macro_key(screen, (uint32_t)(keypress->ch - '1'));
    return 1;
  default:
    return 0;
  }
}

int daw_screen_on_release(CTUI_WIDGET *self, CTUI_EVENT *event) {
  SCREEN *screen = self->widget_data;
  CTUI_KEYPRESS_EVENT_DATA *keypress = event->event_data;

  screen->releases = 1;
  screen->n_pending = 0; /* the releases end them */
  uint8_t pitch;
  uint32_t at = keypress->type == CTUI_KEY_CHAR
                    ? (keypress->base ? keypress->base : keypress->ch)
                    : 0;

  if (at >= 'A' && at <= 'Z') {
    at += 'a' - 'A'; /* let go after shift was pressed */
  }

  if (at && daw_keys_release(&screen->keys, at, &pitch)) {
    daw_screen_note(screen, 0, pitch);
    return 1;
  }

  return 0;
}
