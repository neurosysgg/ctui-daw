#define _POSIX_C_SOURCE 200809L
#include "import/files.h"
#include "io/cpu.h"
#include "io/livehint.h"
#include "screen.h"
#include "screen_internal.h"
#include <sys/stat.h>

static void typed(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  size_t n = strlen(s->text_in);
  if (k->type == CTUI_KEY_ESC) {
    s->typing = 0;
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_PRESET) {
    s->typing = 0;
    daw_screen_save_preset(s, s->text_in);
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_TRACK_PRESET) {
    s->typing = 0;
    daw_screen_save_track_preset(s, s->text_in);
  } else if (k->type == CTUI_KEY_ENTER &&
             s->typing_for == TYPE_LIBRARY_PRESET) {
    s->typing = 0;
    daw_screen_library_save(s, s->text_in);
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_RANGE) {
    daw_screen_range_set(s, s->text_in);
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_SAVE) {
    daw_screen_save_project(s, s->text_in);
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_TEMPLATE) {
    daw_screen_save_template(s, s->text_in);
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_RENAME) {
    DAW_TRACK *t = daw_screen_track(s);
    s->typing = 0;
    if (t && s->text_in[0] && strcmp(s->text_in, t->name)) {
      daw_screen_edit(s, "Rename track");
      daw_edit_name(s->h, &t->name, s->text_in);
      daw_screen_done(s);
    }
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_CLIP_NAME) {
    s->typing = 0;
    daw_screen_rename_clip(s, s->text_in);
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_LANE_CC) {
    daw_screen_roll_lane_typed(s);
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_DEPTH) {
    daw_screen_depth_typed(s);
  } else if (k->type == CTUI_KEY_ENTER && s->typing_for == TYPE_MIXER) {
    daw_screen_mixer_typed(s);
  } else if (k->type == CTUI_KEY_ENTER &&
             (s->typing_for == TYPE_TEMPO || s->typing_for == TYPE_TEMPO_AT)) {
    daw_screen_tempo_typed(s);
  } else if (k->type == CTUI_KEY_ENTER) {
    float v;
    DAW_DEVICE *d;
    const DAW_PARAM_INFO *pi = daw_screen_slot_info(s, s->focus, &d);
    if (d ? daw_screen_param_parse(s, d, s->lo.slot[s->focus].param, s->text_in,
                                   &v)
          : daw_param_parse(pi, s->text_in, &v)) {
      daw_screen_set_param(s, s->focus, v);
      s->typing = 0;
    } else {
      snprintf(s->msg, sizeof s->msg, "Not a %s: %s", pi->name, s->text_in);
    }
  } else if (k->type == CTUI_KEY_CHAR && (k->ch == 0x7f || k->ch == 8)) {
    if (n) {
      s->text_in[n - 1] = '\0';
    }
  } else if (k->type == CTUI_KEY_CHAR && k->ch >= 0x20 && k->ch < 0x7f &&
             n + 1 < sizeof s->text_in) {
    s->text_in[n] = (char)k->ch;
    s->text_in[n + 1] = '\0';
  }
}

/* a mixer's mute or solo ("mute") flipped: "Mute", "Unmute" */
void daw_screen_mute(SCREEN *s, DAW_MIXER *m, int solo) {
  int *flag = solo ? &m->solo : &m->mute;
  const char *what = solo ? "solo" : "mute";
  char label[64];
  snprintf(label, sizeof label, "%s%s", *flag ? "Un" : "", what);
  if (!*flag) {
    label[0] = (char)(label[0] - 'a' + 'A');
  }
  daw_screen_edit(s, label);
  daw_edit_touch(s->h, flag, sizeof *flag);
  *flag = !*flag;
  daw_screen_done(s);
  daw_screen_mixer_live(s, m, DAW_SCREEN_LIVE_HEARD);
}

/* the place a key has on a US layout, lower case: what notes go by */
static uint32_t place(const CTUI_KEYPRESS_EVENT_DATA *k) {
  if (k->type != CTUI_KEY_CHAR || k->mods) {
    return 0;
  }
  return k->base ? k->base : k->ch;
}

/* the help's keys while it's open: it scrolls, ? and Esc close it, the
 * rest does nothing */
static void help_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  const DAW_HELP_BOX *b = &s->help_box;
  int page = b->rows > 1 ? b->rows - 1 : 1;
  int delta = 0;
  switch (k->type) {
  case CTUI_KEY_ESC:
    s->help = 0;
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
    delta = -b->total;
    break;
  case CTUI_KEY_END:
    delta = b->total;
    break;
  case CTUI_KEY_CHAR:
    if (k->ch == '?') {
      s->help = 0;
      return;
    }
    delta = k->ch == ' ' ? page : 0;
    break;
  default:
    break;
  }
  s->help_scroll = daw_help_scroll(b, s->help_scroll, delta);
}

/* the model changed under the screen: the song again, the selection
 * kept where it still is */
void daw_screen_play(SCREEN *s, int from_cursor) {
  if (from_cursor) {
    daw_engine_locate(s->e, s->cursor); /* Ableton's: from the marker */
  }
  daw_engine_play_count(s->e, daw_screen_record_play(s));
  daw_driver_active(s->d, 1);
  s->active = 1;
}

/* kitty keeps ctrl+shift+ for itself (E its hints, T a tab, S, R, O, V, X ...)
 * before we see them, whatever the keyboard protocol says: each of ours is
 * ctrl+alt+ too, and M a MIDI track, ctrl+alt+T being a return's */
static void chord(CTUI_KEYPRESS_EVENT_DATA *k) {
  if (k->type != CTUI_KEY_CHAR || !(k->mods & CTUI_MOD_ALT)) {
    return;
  }
  switch (k->ch) {
  case 0x0d: /* ctrl+alt+M */
    k->ch = 0x14;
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
  k->mods = (k->mods & ~(unsigned)CTUI_MOD_ALT) | CTUI_MOD_SHIFT;
}

/* a global command (ui/actions.h) run; the Arrangement's are arr_keys.c's.
 * What a key handler returns. */
static int command(SCREEN *s, int act) {
  DAW_TRACK *t = daw_screen_track(s);
  switch (act) {
  case DAW_ACT_SETTINGS:
    daw_screen_settings_open(s);
    return 1;
  case DAW_ACT_PROJECTS:
    daw_screen_projects_open(s);
    return 1;
  case DAW_ACT_EXPORT:
    daw_screen_export_open(s);
    return 1;
  case DAW_ACT_HELP:
    s->help = 1;
    s->help_scroll = 0;
    return 1;
  case DAW_ACT_BROWSER:
    if (!s->br_on) {
      s->br_on = s->br_focus = 1;
    } else if (s->br_focus) {
      s->br_on = s->br_focus = 0;
    } else {
      s->br_focus = 1;
    }
    return 1;
  case DAW_ACT_UNDO:
  case DAW_ACT_REDO:
    daw_screen_undo(s, act == DAW_ACT_REDO);
    return 1;
  case DAW_ACT_SAVE:
  case DAW_ACT_SAVE_AS:
    daw_screen_begin_save(s, act == DAW_ACT_SAVE_AS);
    return 1;
  case DAW_ACT_QUIT:
    return daw_screen_quit(s);
  case DAW_ACT_PANE:
    s->pane = s->pane == PANE_ARRANGE ? PANE_DEVICES : PANE_ARRANGE;
    if (s->pane == PANE_DEVICES && s->focus < 0 && !s->dev_sel &&
        s->detail != DETAIL_CLIP) {
      daw_screen_move_focus(s, 1);
    }
    return 1;
  case DAW_ACT_RECORD: /* Ableton's arrangement record */
    daw_screen_record(s);
    return 1;
  case DAW_ACT_COUNT_IN:
    daw_screen_count_next(s);
    return 1;
  case DAW_ACT_PUNCH:
    daw_screen_punch(s);
    return 1;
  case DAW_ACT_AUTO_ARM:
    daw_screen_auto_arm(s);
    return 1;
  case DAW_ACT_DETAIL: /* Ableton's shift+Tab: the clip's notes, the devices */
    if (s->detail == DETAIL_CLIP || s->detail == DETAIL_LFO ||
        s->detail == DETAIL_FM) {
      s->detail = DETAIL_DEVICES;
    } else if (daw_screen_clip(s) || s->roll_clip) {
      daw_screen_roll_open(s, daw_screen_clip(s) ? daw_screen_clip(s)
                                                 : s->roll_clip);
      daw_screen_roll_check(s);
    } else {
      snprintf(s->msg, sizeof s->msg, "No clip at the cursor.");
    }
    return 1;
  case DAW_ACT_PLAY:
  case DAW_ACT_PLAY_ON:
    if (s->st.playing) {
      daw_engine_stop(s->e);
      daw_screen_record_stop(s);
    } else {
      daw_screen_play(s, act == DAW_ACT_PLAY); /* on: where it stopped */
    }
    return 1;
  case DAW_ACT_TEMPO: /* the tempo and meter, typed */
    daw_screen_tempo_prompt(s, -1);
    return 1;
  case DAW_ACT_KEYBOARD:
    s->keys_on = !s->keys_on;
    if (!s->keys_on) {
      daw_screen_all_notes_off(s);
    }
    daw_screen_activity(s);
    return 1;
  case DAW_ACT_TRACK_PREV:
  case DAW_ACT_TRACK_NEXT:
    daw_screen_tracks_one(s);
    daw_screen_select_track(
        s,
        daw_arr_step_track(s->p, s->track, act == DAW_ACT_TRACK_PREV ? -1 : 1));
    s->reveal = 1;
    return 1;
  case DAW_ACT_REENABLE:
    daw_screen_auto_reenable(s); /* Ableton's Re-Enable Automation */
    return 1;
  case DAW_ACT_METRONOME:
    daw_engine_metronome(s->e, !s->st.metronome);
    return 1;
  case DAW_ACT_MUTE:
  case DAW_ACT_SOLO:
    if (t) {
      daw_screen_mute(s, &t->chain.mixer, act == DAW_ACT_SOLO);
    }
    return 1;
  default:
    return 0;
  }
}

int daw_screen_on_key(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  CTUI_KEYPRESS_EVENT_DATA *k = ev->event_data;
  s->msg[0] = '\0';
  /* the command it is: as it came, else as chord() makes it (ctrl+alt+S is
   * a key of its own; ctrl+alt+D reaches the views as ctrl+shift+D) */
  s->key_ok = daw_screen_key_of(k, &s->key);
  s->act = daw_screen_key_act(s, k);
  chord(k);
  if (s->act < 0) {
    s->act = daw_screen_key_act(s, k);
  }
  /* a plain character's command waits for the views (theirs come first,
   * the keyboard's notes too); a chord's or a named key's goes first */
  const int plain = k->type == CTUI_KEY_CHAR && k->ch >= 0x20 &&
                    !(k->mods & (CTUI_MOD_CTRL | CTUI_MOD_ALT));
  if (daw_screen_bar_key(s, k) || daw_screen_menu_key(s, k)) {
    return 1;
  }
  if (k->type == CTUI_KEY_ESC && daw_loader_has(s->loader, IMPORT_KEY)) {
    daw_loader_cancel(s->loader, IMPORT_KEY); /* u1f */
    snprintf(s->msg, sizeof s->msg, "Import stopped.");
    return 1;
  }
  if (s->dev_drag && k->type == CTUI_KEY_ESC) {
    daw_screen_device_drag_end(s);
    return 1;
  }
  if (s->help) {
    help_key(s, k);
    return 1;
  }
  if (s->set_on) {
    daw_screen_settings_key(s, k);
    return 1;
  }
  if (s->pj_on) {
    daw_screen_projects_key(s, k);
    return 1;
  }
  if ((s->act == DAW_ACT_SETTINGS || s->act == DAW_ACT_PROJECTS) && !plain &&
      !s->typing && !s->ex.on && !s->mx.on && !s->nf.on && !s->fz.f &&
      !s->fz.waiting && !s->sx.on) {
    return command(s, s->act); /* over the dialogs too */
  }
  if (s->sv_on) {
    daw_screen_start_key(s, k);
    return 1;
  }
  if (s->plist_on) {
    daw_screen_params_key(s, k);
    return 1;
  }
  if (s->in_picking) {
    daw_screen_inputs_key(s, k);
    return 1;
  }
  if (s->ex.on) {
    daw_screen_export_key(s, k);
    return 1;
  }
  if (s->mx.on) {
    daw_screen_midi_export_key(s, k);
    return 1;
  }
  if (s->nf.on) {
    daw_screen_info_key(s, k);
    return 1;
  }
  if (s->sx.on) {
    daw_screen_sysex_key(s, k);
    return 1;
  }
  if (s->fz.f || s->fz.waiting) {
    daw_screen_freeze_key(s, k);
    return 1;
  }
  if (s->act == DAW_ACT_EXPORT && !plain) {
    return command(s, s->act);
  }
  if (s->picking) {
    daw_screen_picker_key(s, k);
    return 1;
  }
  /* the help (? as ever: the browser's and the notes' keys after it) */
  if (s->act == DAW_ACT_HELP && !s->typing) {
    return command(s, s->act);
  }
  if (s->act == DAW_ACT_BROWSER && !plain && !s->typing) {
    return command(s, s->act);
  }
  if ((s->act == DAW_ACT_UNDO || s->act == DAW_ACT_REDO ||
       s->act == DAW_ACT_SAVE || s->act == DAW_ACT_SAVE_AS ||
       s->act == DAW_ACT_QUIT) &&
      !plain && !s->typing && !s->drag) {
    return command(s, s->act);
  }
  if (s->br_focus && !s->typing && daw_screen_browser_key(s, k, self->h)) {
    return 1;
  }
  if (s->typing) {
    typed(s, k);
    return 1;
  }
  uint32_t at = place(k);
  if (s->keys_on && at) {
    uint8_t pitch;
    if (daw_keys_press(&s->keys, at, &pitch)) {
      daw_screen_note(s, 1, pitch);
      if (!s->releases && s->n_pending < DAW_KEYS_HELD) {
        s->pending[s->n_pending].pitch = pitch;
        s->pending[s->n_pending].off_ms = daw_screen_now_ms() + NOTE_MS;
        s->n_pending++;
      }
      return 1;
    }
    if (k->repeat || daw_keys_offset(at) >= 0) {
      return 0; /* a held note's repeat */
    }
    if (daw_keys_command(&s->keys, at)) {
      return 1;
    }
  }
  int fine = (k->mods & CTUI_MOD_SHIFT) != 0;
  if ((s->act == DAW_ACT_PANE || s->act == DAW_ACT_RECORD ||
       s->act == DAW_ACT_COUNT_IN || s->act == DAW_ACT_PUNCH ||
       s->act == DAW_ACT_AUTO_ARM || s->act == DAW_ACT_DETAIL) &&
      !plain) {
    return command(s, s->act);
  }
  if (s->pane == PANE_ARRANGE && s->mixer && daw_screen_mixer_key(s, k)) {
    return 1;
  }
  if (s->pane == PANE_ARRANGE && daw_screen_arranger_key(s, k)) {
    return 1;
  }
  /* a frozen track's devices and notes locked (d9e) */
  if (s->pane == PANE_DEVICES && daw_screen_frozen_key(s, k)) {
    return 1;
  }
  if (s->pane == PANE_DEVICES && s->detail == DETAIL_CLIP &&
      daw_screen_roll_key(s, k)) {
    return 1;
  }
  if (s->pane == PANE_DEVICES && s->detail == DETAIL_LFO &&
      daw_screen_lfo_key(s, k)) {
    return 1;
  }
  if (s->pane == PANE_DEVICES && s->detail == DETAIL_FM &&
      daw_screen_fm_key(s, k)) {
    return 1;
  }
  if ((k->mods & CTUI_MOD_ALT) &&
      (k->type == CTUI_KEY_LEFT || k->type == CTUI_KEY_RIGHT)) {
    daw_screen_device_step(s, k->type == CTUI_KEY_LEFT ? -1 : 1);
    return 1;
  }
  /* the views had it: the commands left (the transport's, the keyboard's
   * and the tracks' whatever plays; the rest not while the keyboard's
   * letters are notes) and a plain character's of those above */
  switch (s->act) {
  case DAW_ACT_PLAY:
  case DAW_ACT_PLAY_ON:
  case DAW_ACT_TEMPO:
  case DAW_ACT_KEYBOARD:
  case DAW_ACT_TRACK_PREV:
  case DAW_ACT_TRACK_NEXT:
    return command(s, s->act);
  case DAW_ACT_REENABLE:
  case DAW_ACT_METRONOME:
  case DAW_ACT_MUTE:
  case DAW_ACT_SOLO:
    if (!(plain && s->keys_on)) {
      return command(s, s->act);
    }
    return 0;
  default: {
    const int edit = s->act == DAW_ACT_UNDO || s->act == DAW_ACT_REDO ||
                     s->act == DAW_ACT_SAVE || s->act == DAW_ACT_SAVE_AS;
    if (plain && s->act >= 0 && !s->keys_on && !daw_actions[s->act].arrange &&
        !(edit && s->drag)) {
      return command(s, s->act); /* q among them */
    }
    break;
  }
  }
  switch (k->type) {
  case CTUI_KEY_TAB:
  case CTUI_KEY_RIGHT:
    daw_screen_move_focus(s, 1);
    return 1;
  case CTUI_KEY_BACKTAB:
  case CTUI_KEY_LEFT:
    daw_screen_move_focus(s, -1);
    return 1;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    daw_screen_step_focus(s, k->type == CTUI_KEY_UP ? 1 : -1, fine, 0);
    return 1;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    daw_screen_step_focus(s, k->type == CTUI_KEY_PGUP ? 1 : -1, 0, 1);
    return 1;
  case CTUI_KEY_ENTER:
    if (s->focus >= 0 && (s->lo.slot[s->focus].kind == DAW_UI_SLOT_MOD_SRC ||
                          s->lo.slot[s->focus].kind == DAW_UI_SLOT_MOD_DST)) {
      daw_screen_menu_key_open(s); /* a matrix row's list */
    } else {
      daw_screen_begin_typing(s);
    }
    return 1;
  case CTUI_KEY_F10:
    if (k->mods & CTUI_MOD_SHIFT) {
      daw_screen_menu_key_open(s); /* the focused knob's menu */
      return 1;
    }
    return 0;
  case CTUI_KEY_DELETE:
    if (s->learning) {
      daw_screen_learn_forget(s);
    } else if (k->mods & CTUI_MOD_CTRL) {
      daw_screen_rack_return_delete(s);
    } else if (s->focus >= 0) {
      daw_screen_set_param(s, s->focus,
                           daw_screen_slot_info(s, s->focus, NULL)->def);
    }
    return 1;
  case CTUI_KEY_ESC:
    if (s->learning) {
      s->learning = 0;
      return 1;
    }
    s->focus = -1; /* the knob let go */
    s->dev_sel = 0;
    s->pane = PANE_ARRANGE; /* back to the Arrangement */
    return 1;
  case CTUI_KEY_CHAR:
    break;
  default:
    return 0;
  }
  if (k->ch == 0x14 && (k->mods & CTUI_MOD_ALT)) {
    daw_screen_rack_return_new(s); /* ctrl+alt+T: a drum rack's return */
    return 1;
  }
  if (s->keys_on) {
    return 0; /* the letters are notes then */
  }
  switch (k->ch) {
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
    if (s->detail == DETAIL_CLIP) {
      snprintf(s->msg, sizeof s->msg, "shift+Tab shows the devices first.");
      return 1;
    }
    break;
  default:
    break;
  }
  switch (k->ch) {
  case 'b':
    if (daw_screen_selected(s)) {
      daw_screen_bypass(s, daw_screen_selected(s));
    }
    return 1;
  case 'a':
    daw_screen_open_picker(s);
    return 1;
  case 'c': /* a plugin's parameters (Ableton's Configure) */
    daw_screen_params_open(s, daw_screen_params_target(s));
    return 1;
  case 'C': /* a plugin started again: crashed, hung */
    daw_screen_plugin_restart(s, daw_screen_params_target(s));
    return 1;
  case 'x':
    daw_screen_remove_focused(s);
    return 1;
  case 'k':
  case 'K': {
    DAW_DEVICE *d = daw_screen_selected(s);
    if (d && d->type->takes_audio && k->ch == 'K') {
      daw_screen_open_audio_from(s, d); /* m4c's Audio From */
      return 1;
    }
    if (d && d->type->sends_midi) {
      daw_screen_open_ports(s, d); /* a MIDI Out's port (m4a) */
      return 1;
    }
    daw_screen_route_next(s, k->ch == 'K');
    return 1;
  }
  case 'g':
    daw_screen_group_focused(s);
    return 1;
  case 'l':
    daw_screen_learn_toggle(s);
    return 1;
  case 'r':
    daw_screen_begin_range(s);
    return 1;
  case 'w':
    daw_screen_begin_preset(s);
    return 1;
  case 'e': /* a plugin's own editor, FM's view, else an LFO's */
    if (daw_screen_selected(s) && daw_screen_selected(s)->type->plugin) {
      daw_screen_plugin_editor(s, daw_screen_selected(s));
    } else if (daw_ui_fm_is(daw_screen_focused(s))) {
      daw_screen_fm_open_focused(s);
    } else if (daw_ui_fm_is(daw_screen_selected(s))) {
      daw_screen_fm_open(s, daw_screen_selected(s), -1, 0);
    } else {
      daw_screen_lfo_open_focused(s);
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
    daw_screen_macro_key(s, (uint32_t)(k->ch - '1'));
    return 1;
  default:
    return 0;
  }
}

int daw_screen_on_release(CTUI_WIDGET *self, CTUI_EVENT *ev) {
  SCREEN *s = self->widget_data;
  CTUI_KEYPRESS_EVENT_DATA *k = ev->event_data;
  s->releases = 1;
  s->n_pending = 0; /* the releases end them */
  uint8_t pitch;
  uint32_t at = k->type == CTUI_KEY_CHAR ? (k->base ? k->base : k->ch) : 0;
  if (at >= 'A' && at <= 'Z') {
    at += 'a' - 'A'; /* let go after shift was pressed */
  }
  if (at && daw_keys_release(&s->keys, at, &pitch)) {
    daw_screen_note(s, 0, pitch);
    return 1;
  }
  return 0;
}
