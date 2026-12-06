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

void daw_screen_keys_changed(SCREEN *s) {
  for (int i = 0; i < DAW_ACTS; i++) {
    s->act_menu[i][0] = '\0';
    if (s->keymap.n[i]) {
      daw_key_text(s->keymap.keys[i][0], 1, s->act_menu[i],
                   sizeof s->act_menu[i]);
    }
  }
  s->help_n = daw_help_lines(s->help_lines, DAW_HELP_MAX, &s->keymap);
}

void daw_screen_keys_load(SCREEN *s) {
  char err[256];
  daw_actmap_init(&s->keymap);
  if (!daw_actmap_load(&s->keymap, daw_config_get(daw_config_user(), "keys"),
                       err, sizeof err)) {
    snprintf(s->msg, sizeof s->msg, "config.json's keys: %s", err);
  }
  s->act = -1;
  daw_screen_keys_changed(s);
}

const char *daw_screen_act_keys(const SCREEN *s, int act) {
  return s->act_menu[act][0] ? s->act_menu[act] : NULL;
}

int daw_screen_key_of(const CTUI_KEYPRESS_EVENT_DATA *k, DAW_KEY *out) {
  unsigned mods = k->mods & (CTUI_MOD_SHIFT | CTUI_MOD_ALT | CTUI_MOD_CTRL);
  uint32_t sp;
  if (k->mods & CTUI_MOD_SUPER) {
    return 0; /* the desktop's */
  }
  switch (k->type) {
  case CTUI_KEY_CHAR:
    *out = daw_key_normal(k->ch, 0, mods);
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
    if (k->type < CTUI_KEY_F1 || k->type > CTUI_KEY_F12) {
      return 0;
    }
    sp = DAW_K_F1 + (uint32_t)(k->type - CTUI_KEY_F1);
    break;
  }
  *out = daw_key_normal(sp, 1, mods);
  return 1;
}

int daw_screen_key_act(const SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  DAW_KEY key;
  return daw_screen_key_of(k, &key) ? daw_actmap_find(&s->keymap, key) : -1;
}

/* --- the Settings' Keys section ----------------------------------------- */

/* act's keys into config.json: removed at its defaults, else the list */
static void write_act(SCREEN *s, int act) {
  char key[64], err[512];
  snprintf(key, sizeof key, "keys.%s", daw_actions[act].name);
  char texts[DAW_ACT_KEYS][48];
  CTUI_JSON items[DAW_ACT_KEYS];
  CTUI_JSON list = {.type = CTUI_JSON_ARRAY, .items = items};
  for (int j = 0; j < s->keymap.n[act]; j++) {
    daw_key_text(s->keymap.keys[act][j], 0, texts[j], sizeof texts[j]);
    items[j] = (CTUI_JSON){.type = CTUI_JSON_STRING, .string = texts[j]};
    list.count++;
  }
  const int def = daw_actmap_is_default(&s->keymap, act);
  if (!daw_config_set(daw_config_user(), key, def ? NULL : &list, err,
                      sizeof err)) {
    snprintf(s->msg, sizeof s->msg, "%.500s", err);
  }
}

/* the picked command's keys changed: the file, the menus, a word on it */
static void changed(SCREEN *s, int act) {
  char keys[128];
  s->msg[0] = '\0';
  write_act(s, act);
  daw_screen_keys_changed(s);
  if (!s->msg[0]) {
    daw_actmap_text(&s->keymap, act, 0, keys, sizeof keys);
    snprintf(s->msg, sizeof s->msg, "%s: %s.", daw_actions[act].label,
             keys[0] ? keys : "no key");
  }
}

void daw_screen_keys_rows(SCREEN *s, CTUI_COMPOSITOR *c, int x, int y, int w,
                          int rows) {
  DAW_SETTINGS *st = &s->set;
  st->act_top = st->act < st->act_top ? st->act : st->act_top;
  st->act_top =
      st->act >= st->act_top + rows ? st->act - rows + 1 : st->act_top;
  const int kx = x + W_ACT + 1, kw = w - W_ACT - 13;
  int top = st->act_top;
  const int drawn = daw_screen_list_glide(s, c, &s->keys_glide, st->act_top, y,
                                          x - 1, rows, w + 1, DAW_ACTS, &top);
  for (int r = 0; r < drawn && top + r < DAW_ACTS; r++) {
    const int i = top + r, sel = i == st->act;
    const CTUI_CELL *style = sel ? &s->sel : &s->text;
    char keys[128];
    daw_screen_fill(s, c, y + r, x - 1, w + 1, " ", style);
    daw_screen_put_cut(s, c, y + r, x, daw_actions[i].label, W_ACT, style);
    if (sel && st->capture) {
      daw_screen_put_cut(s, c, y + r, kx,
                         st->taker >= 0     ? "taken: Enter takes it"
                         : st->capture == 2 ? "press another key…"
                                            : "press a key…",
                         kw, style);
    } else {
      daw_actmap_text(&s->keymap, i, 0, keys, sizeof keys);
      daw_screen_put_cut(s, c, y + r, kx, keys[0] ? keys : "—", kw,
                         keys[0] ? style : (sel ? style : &s->dim));
    }
    if (daw_actmap_is_default(&s->keymap, i)) {
      daw_screen_put_cut(s, c, y + r, x + w - 11, "default", 11,
                         sel ? style : &s->dim);
    }
  }
  daw_screen_list_layer(s, c, &s->keys_glide);
}

void daw_screen_keys_line(const SCREEN *s, char *out, size_t cap) {
  const DAW_SETTINGS *st = &s->set;
  const DAW_ACTION *a = &daw_actions[st->act];
  if (st->taker >= 0) {
    char key[48];
    daw_key_text(st->taken, 0, key, sizeof key);
    snprintf(out, cap, "%s is %s's: Enter takes it from it, Esc leaves it", key,
             daw_actions[st->taker].label);
  } else if (st->capture) {
    snprintf(out, cap, "The key for %s (Esc: leave it)", a->label);
  } else {
    snprintf(out, cap, "\"keys\": {\"%s\": [...]}%s", a->name,
             a->arrange ? "  (in the Arrangement)" : "");
  }
}

const char *daw_screen_keys_hint(const SCREEN *s) {
  return s->set.capture ? "Press the key  Esc leave it"
                        : "↑ ↓ pick  Enter a key  + another key  Del default"
                          "  Backspace none  Tab section  Esc close";
}

/* the key pressed while waiting for one */
static void captured(SCREEN *s, DAW_KEY key) {
  DAW_SETTINGS *st = &s->set;
  const int add = st->capture == 2;
  const int owner = daw_actmap_bind(&s->keymap, st->act, key, add, 0);
  if (owner >= 0) {
    st->taker = owner; /* a second Enter takes it */
    st->taken = key;
    s->msg[0] = '\0';
    return;
  }
  st->capture = 0;
  changed(s, st->act);
}

void daw_screen_keys_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k) {
  DAW_SETTINGS *st = &s->set;
  if (st->capture) {
    if (k->type == CTUI_KEY_ESC) {
      st->capture = 0;
      st->taker = -1;
    } else if (st->taker >= 0 && k->type == CTUI_KEY_ENTER) {
      const int from = st->taker;
      daw_actmap_bind(&s->keymap, st->act, st->taken, st->capture == 2, 1);
      st->capture = 0;
      st->taker = -1;
      write_act(s, from);
      changed(s, st->act);
    } else if (k->type == CTUI_KEY_ENTER && st->taker < 0) {
      return; /* Enter twice: not a key to give a command */
    } else if (s->key_ok) {
      st->taker = -1;
      captured(s, s->key); /* as it came, before chord() */
    }
    return;
  }
  switch (k->type) {
  case CTUI_KEY_ESC:
    s->set_on = 0;
    return;
  case CTUI_KEY_UP:
  case CTUI_KEY_DOWN:
    st->act += k->type == CTUI_KEY_UP ? -1 : 1;
    break;
  case CTUI_KEY_HOME:
    st->act = 0;
    break;
  case CTUI_KEY_END:
    st->act = DAW_ACTS - 1;
    break;
  case CTUI_KEY_PGUP:
  case CTUI_KEY_PGDN:
    daw_settings_section(st, k->type == CTUI_KEY_PGUP ? -1 : 1);
    return;
  case CTUI_KEY_TAB:
    daw_settings_section(st, (k->mods & CTUI_MOD_SHIFT) ? -1 : 1);
    return;
  case CTUI_KEY_BACKTAB:
    daw_settings_section(st, -1);
    return;
  case CTUI_KEY_ENTER:
    st->capture = 1;
    return;
  case CTUI_KEY_INSERT:
    st->capture = 2;
    return;
  case CTUI_KEY_DELETE:
    daw_actmap_reset(&s->keymap, st->act);
    changed(s, st->act);
    return;
  case CTUI_KEY_CHAR:
    if (k->ch == 0x7f || k->ch == 8) {
      daw_actmap_set(&s->keymap, st->act, NULL, 0, NULL, 0);
      changed(s, st->act);
    } else if (k->ch == '+') {
      st->capture = 2;
    } else if (k->ch == ',' && (k->mods & CTUI_MOD_CTRL)) {
      s->set_on = 0; /* ctrl+, again */
    } else if (k->ch == 0x11) {
      daw_screen_quit(s); /* ctrl+Q */
    }
    return;
  default:
    return;
  }
  st->act = st->act < 0 ? 0 : st->act >= DAW_ACTS ? DAW_ACTS - 1 : st->act;
}

void daw_screen_keys_click(SCREEN *s, int r, int wheel) {
  DAW_SETTINGS *st = &s->set;
  if (st->capture) {
    return;
  }
  const int at = wheel ? st->act + wheel : st->act_top + r;
  if (at < 0 || at >= DAW_ACTS) {
    return;
  }
  if (!wheel && at == st->act) {
    st->capture = 1; /* a click on the picked one: its key */
  }
  st->act = at;
}
