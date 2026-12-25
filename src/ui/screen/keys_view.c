#define _POSIX_C_SOURCE 200809L

/* The global commands' keys on the screen (notes/settings.md st3):
 * config.json's "keys" read over ui/actions.h's defaults, a key event
 * turned into its command, the menus' and the help's text kept with them,
 * and the Settings' Keys section -- a command picked, Enter and the key
 * for it, a key another command has taken over on a second Enter, each
 * change written into config.json as "keys": {"save": ["ctrl+S"]}. */

#include "screen_internal.h"

#include "io/config.h"

#define W_ACT 32 /* the commands' column */

void daw_screen_keys_changed(SCREEN *screen) {
  for (int i = 0; i < DAW_ACTS; i++) {
    screen->act_menu[i][0] = '\0';
    if (screen->keymap.n[i]) {
      daw_key_text(screen->keymap.keys[i][0], 1, screen->act_menu[i],
                   sizeof screen->act_menu[i]);
    }
  }

  screen->help_n =
      daw_help_lines(screen->help_lines, DAW_HELP_MAX, &screen->keymap);
}

void daw_screen_keys_load(SCREEN *screen) {
  char err[256];
  daw_actmap_init(&screen->keymap);

  if (!daw_actmap_load(&screen->keymap,
                       daw_config_get(daw_config_user(), "keys"), err,
                       sizeof err)) {
    snprintf(screen->msg, sizeof screen->msg, "config.json's keys: %s", err);
  }

  screen->act = -1;
  daw_screen_keys_changed(screen);
}

const char *daw_screen_act_keys(const SCREEN *screen, int act) {
  return screen->act_menu[act][0] ? screen->act_menu[act] : NULL;
}

int daw_screen_key_of(const CTUI_KEYPRESS_EVENT_DATA *keypress, DAW_KEY *out) {
  unsigned mods =
      keypress->mods & (CTUI_MOD_SHIFT | CTUI_MOD_ALT | CTUI_MOD_CTRL);
  uint32_t sp;

  if (keypress->mods & CTUI_MOD_SUPER) {
    return 0; /* the desktop's */
  }

  switch (keypress->type) {
  case CTUI_KEY_CHAR:
    *out = daw_key_normal(keypress->ch, 0, mods);
    return 1;
  case CTUI_KEY_TAB:
    sp = DAW_K_TAB;
    break;
  case CTUI_KEY_BACKTAB:
    sp = DAW_K_TAB;
    mods |= DAW_KMOD_SHIFT;
    break;
  case CTUI_KEY_ENTER:
    sp = DAW_K_ENTER;
    break;
  case CTUI_KEY_ESC:
    sp = DAW_K_ESC;
    break;
  case CTUI_KEY_DELETE:
    sp = DAW_K_DEL;
    break;
  case CTUI_KEY_HOME:
    sp = DAW_K_HOME;
    break;
  case CTUI_KEY_END:
    sp = DAW_K_END;
    break;
  case CTUI_KEY_PGUP:
    sp = DAW_K_PGUP;
    break;
  case CTUI_KEY_PGDN:
    sp = DAW_K_PGDN;
    break;
  case CTUI_KEY_UP:
    sp = DAW_K_UP;
    break;
  case CTUI_KEY_DOWN:
    sp = DAW_K_DOWN;
    break;
  case CTUI_KEY_LEFT:
    sp = DAW_K_LEFT;
    break;
  case CTUI_KEY_RIGHT:
    sp = DAW_K_RIGHT;
    break;
  default:
    if (keypress->type < CTUI_KEY_F1 || keypress->type > CTUI_KEY_F12) {
      return 0;
    }

    sp = DAW_K_F1 + (uint32_t)(keypress->type - CTUI_KEY_F1);
    break;
  }

  *out = daw_key_normal(sp, 1, mods);
  return 1;
}

int daw_screen_key_act(const SCREEN *screen,
                       const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  DAW_KEY key;
  return daw_screen_key_of(keypress, &key)
             ? daw_actmap_find(&screen->keymap, key)
             : -1;
}

/* --- the Settings' Keys section ----------------------------------------- */

/* act's keys into config.json: removed at its defaults, else the list */
static void write_act(SCREEN *screen, int act) {
  char key[64];
  char err[512];
  snprintf(key, sizeof key, "keys.%s", daw_actions[act].name);
  char texts[DAW_ACT_KEYS][48];
  CTUI_JSON items[DAW_ACT_KEYS];
  CTUI_JSON list = {.type = CTUI_JSON_ARRAY, .items = items};

  for (int j = 0; j < screen->keymap.n[act]; j++) {
    daw_key_text(screen->keymap.keys[act][j], 0, texts[j], sizeof texts[j]);
    items[j] = (CTUI_JSON){.type = CTUI_JSON_STRING, .string = texts[j]};
    list.count++;
  }

  const int def = daw_actmap_is_default(&screen->keymap, act);
  if (!daw_config_set(daw_config_user(), key, def ? NULL : &list, err,
                      sizeof err)) {
    snprintf(screen->msg, sizeof screen->msg, "%.500s", err);
  }
}

/* the picked command's keys changed: the file, the menus, a word on it */
static void changed(SCREEN *screen, int act) {
  char keys[128];
  screen->msg[0] = '\0';
  write_act(screen, act);
  daw_screen_keys_changed(screen);

  if (!screen->msg[0]) {
    daw_actmap_text(&screen->keymap, act, 0, keys, sizeof keys);
    snprintf(screen->msg, sizeof screen->msg, "%s: %s.", daw_actions[act].label,
             keys[0] ? keys : "no key");
  }
}

void daw_screen_keys_rows(SCREEN *screen, CTUI_COMPOSITOR *comp, int x, int y,
                          int w, int rows) {
  DAW_SETTINGS *settings = &screen->set;
  settings->act_top =
      settings->act < settings->act_top ? settings->act : settings->act_top;
  settings->act_top = settings->act >= settings->act_top + rows
                          ? settings->act - rows + 1
                          : settings->act_top;
  const int kx = x + W_ACT + 1;
  const int kw = w - W_ACT - 13;
  int top = settings->act_top;
  const int drawn = daw_screen_list_glide(screen, comp, &screen->keys_glide,
                                          settings->act_top, y, x - 1, rows,
                                          w + 1, DAW_ACTS, &top);

  for (int r = 0; r < drawn && top + r < DAW_ACTS; r++) {
    const int i = top + r;
    const int sel = i == settings->act;
    const CTUI_CELL *style = sel ? &screen->sel : &screen->text;
    char keys[128];

    daw_screen_fill(screen, comp, y + r, x - 1, w + 1, " ", style);
    daw_screen_put_cut(screen, comp, y + r, x, daw_actions[i].label, W_ACT,
                       style);

    if (sel && settings->capture) {
      daw_screen_put_cut(screen, comp, y + r, kx,
                         settings->taker >= 0     ? "taken: Enter takes it"
                         : settings->capture == 2 ? "press another key…"
                                                  : "press a key…",
                         kw, style);
    }

    else {
      daw_actmap_text(&screen->keymap, i, 0, keys, sizeof keys);
      daw_screen_put_cut(screen, comp, y + r, kx, keys[0] ? keys : "—", kw,
                         keys[0] ? style : (sel ? style : &screen->dim));
    }

    if (daw_actmap_is_default(&screen->keymap, i)) {
      daw_screen_put_cut(screen, comp, y + r, x + w - 11, "default", 11,
                         sel ? style : &screen->dim);
    }
  }

  daw_screen_list_layer(screen, comp, &screen->keys_glide);
}

void daw_screen_keys_line(const SCREEN *screen, char *out, size_t cap) {
  const DAW_SETTINGS *settings = &screen->set;
  const DAW_ACTION *action = &daw_actions[settings->act];

  if (settings->taker >= 0) {
    char key[48];
    daw_key_text(settings->taken, 0, key, sizeof key);
    snprintf(out, cap, "%s is %s's: Enter takes it from it, Esc leaves it", key,
             daw_actions[settings->taker].label);
  }

  else if (settings->capture) {
    snprintf(out, cap, "The key for %s (Esc: leave it)", action->label);
  }

  else {
    snprintf(out, cap, "\"keys\": {\"%s\": [...]}%s", action->name,
             action->arrange ? "  (in the Arrangement)" : "");
  }
}

const char *daw_screen_keys_hint(const SCREEN *screen) {
  return screen->set.capture
             ? "Press the key  Esc leave it"
             : "↑ ↓ pick  Enter a key  + another key  Del default"
               "  Backspace none  Tab section  Esc close";
}

/* the key pressed while waiting for one */
static void captured(SCREEN *screen, DAW_KEY key) {
  DAW_SETTINGS *settings = &screen->set;
  const int add = settings->capture == 2;
  const int owner =
      daw_actmap_bind(&screen->keymap, settings->act, key, add, 0);

  if (owner >= 0) {
    settings->taker = owner; /* a second Enter takes it */
    settings->taken = key;
    screen->msg[0] = '\0';

    return;
  }

  settings->capture = 0;
  changed(screen, settings->act);
}

void daw_screen_keys_key(SCREEN *screen,
                         const CTUI_KEYPRESS_EVENT_DATA *keypress) {
  DAW_SETTINGS *settings = &screen->set;
  if (settings->capture) {
    if (keypress->type == CTUI_KEY_ESC) {
      settings->capture = 0;
      settings->taker = -1;
    }

    else if (settings->taker >= 0 && keypress->type == CTUI_KEY_ENTER) {
      const int from = settings->taker;
      daw_actmap_bind(&screen->keymap, settings->act, settings->taken,
                      settings->capture == 2, 1);
      settings->capture = 0;
      settings->taker = -1;
      write_act(screen, from);
      changed(screen, settings->act);
    }

    else if (keypress->type == CTUI_KEY_ENTER && settings->taker < 0) {
      return; /* Enter twice: not a key to give a command */
    }

    else if (screen->key_ok) {
      settings->taker = -1;
      captured(screen, screen->key); /* as it came, before chord() */
    }

    return;
  }

  switch (keypress->type) {
  case CTUI_KEY_ESC:
    screen->set_on = 0;
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    settings->act += keypress->type == CTUI_KEY_UP ? -1 : 1;
    break;
  case CTUI_KEY_HOME:
    settings->act = 0;
    break;
  case CTUI_KEY_END:
    settings->act = DAW_ACTS - 1;
    break;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    daw_settings_section(settings, keypress->type == CTUI_KEY_PGUP ? -1 : 1);
    return;
  case CTUI_KEY_TAB:
    daw_settings_section(settings, (keypress->mods & CTUI_MOD_SHIFT) ? -1 : 1);
    return;
  case CTUI_KEY_BACKTAB:
    daw_settings_section(settings, -1);
    return;
  case CTUI_KEY_ENTER:
    settings->capture = 1;
    return;
  case CTUI_KEY_INSERT:
    settings->capture = 2;
    return;
  case CTUI_KEY_DELETE:
    daw_actmap_reset(&screen->keymap, settings->act);
    changed(screen, settings->act);
    return;
  case CTUI_KEY_CHAR:
    if (keypress->ch == 0x7f || keypress->ch == 8) {
      daw_actmap_set(&screen->keymap, settings->act, NULL, 0, NULL, 0);
      changed(screen, settings->act);
    }

    else if (keypress->ch == '+') {
      settings->capture = 2;
    }

    else if (keypress->ch == ',' && (keypress->mods & CTUI_MOD_CTRL)) {
      screen->set_on = 0; /* ctrl+, again */
    }

    else if (keypress->ch == 0x11) {
      daw_screen_quit(screen); /* ctrl+Q */
    }

    return;
  default:
    return;
  }

  settings->act = settings->act < 0           ? 0
                  : settings->act >= DAW_ACTS ? DAW_ACTS - 1
                                              : settings->act;
}

void daw_screen_keys_click(SCREEN *screen, int row, int wheel) {
  DAW_SETTINGS *settings = &screen->set;
  if (settings->capture) {
    return;
  }

  const int at = wheel ? settings->act + wheel : settings->act_top + row;
  if (at < 0 || at >= DAW_ACTS) {
    return;
  }

  if (!wheel && at == settings->act) {
    settings->capture = 1; /* a click on the picked one: its key */
  }

  settings->act = at;
}
