#ifndef DAW_UI_ACTIONS_H
#define DAW_UI_ACTIONS_H

#include <stddef.h>
#include <stdint.h>

/* The global commands' keys (notes/settings.md st3): an action each (the
 * transport, the file, the views, the Arrangement's edits), its default
 * keys, and a keymap -- the defaults with config.json's "keys" over them --
 * that finds a key's action. Keys inside a view (the roll's, a dialog's)
 * aren't actions: they stay as the view has them.
 *
 * A key is written as the help spells it, case aside: "ctrl+shift+s",
 * "alt+=", "space", "shift+f9", "T" (shift+t), "?" -- modifiers ctrl, alt,
 * shift; names space, tab, enter, esc, del, backspace, home, end, pgup,
 * pgdn, up, down, left, right, f1..f12; else one character. A shifted
 * character is the character it types on a US layout (shift+= is +), so
 * "alt++" and "alt+shift+=" are one key. */

/* a key, normalised: a character (lower case with ctrl or alt, shift then
 * a modifier; else as typed, shift in it) or DAW_K_* */
enum {
  DAW_K_SPECIAL = 0x110000,
  DAW_K_SPACE = DAW_K_SPECIAL,
  DAW_K_TAB,
  DAW_K_ENTER,
  DAW_K_ESC,
  DAW_K_DEL,
  DAW_K_BACKSPACE,
  DAW_K_HOME,
  DAW_K_END,
  DAW_K_PGUP,
  DAW_K_PGDN,
  DAW_K_UP,
  DAW_K_DOWN,
  DAW_K_LEFT,
  DAW_K_RIGHT,
  DAW_K_F1, /* .. F12 after it */
  DAW_K_END_ = DAW_K_F1 + 12
};

enum { DAW_KMOD_SHIFT = 1, DAW_KMOD_ALT = 2, DAW_KMOD_CTRL = 4 };

typedef struct {
  uint32_t key;
  unsigned mods;
} DAW_KEY;

typedef enum {
  /* anywhere (screen_keys.c) */
  DAW_ACT_SETTINGS,
  DAW_ACT_PROJECTS,
  DAW_ACT_EXPORT,
  DAW_ACT_HELP,
  DAW_ACT_BROWSER,
  DAW_ACT_UNDO,
  DAW_ACT_REDO,
  DAW_ACT_SAVE,
  DAW_ACT_SAVE_AS,
  DAW_ACT_QUIT,
  DAW_ACT_PANE,
  DAW_ACT_RECORD,
  DAW_ACT_COUNT_IN,
  DAW_ACT_PUNCH,
  DAW_ACT_AUTO_ARM,
  DAW_ACT_DETAIL,
  DAW_ACT_PLAY,
  DAW_ACT_PLAY_ON,
  DAW_ACT_TEMPO,
  DAW_ACT_KEYBOARD,
  DAW_ACT_TRACK_PREV,
  DAW_ACT_TRACK_NEXT,
  DAW_ACT_REENABLE,
  DAW_ACT_METRONOME,
  DAW_ACT_MUTE,
  DAW_ACT_SOLO,
  /* the Arrangement (arr_keys.c) */
  DAW_ACT_AUTOMATION,
  DAW_ACT_TEMPO_LANE,
  DAW_ACT_DUPLICATE,
  DAW_ACT_COPY,
  DAW_ACT_CUT,
  DAW_ACT_PASTE,
  DAW_ACT_SPLIT,
  DAW_ACT_MUTE_CLIP,
  DAW_ACT_NEW_CLIP,
  DAW_ACT_AUDIO_TRACK,
  DAW_ACT_MIDI_TRACK,
  DAW_ACT_RETURN_TRACK,
  DAW_ACT_GROUP,
  DAW_ACT_RENAME,
  DAW_ACT_ARM,
  DAW_ACT_MONITOR,
  DAW_ACT_INPUTS,
  DAW_ACT_LOOP,
  DAW_ACT_TAKES,
  DAW_ACT_FOLLOW,
  DAW_ACT_WAVE_LOG,
  DAW_ACT_LANE_FIT,
  DAW_ACT_AUTO_ZOOM,
  DAW_ACT_ZOOM_OUT,
  DAW_ACT_ZOOM_IN,
  DAW_ACT_LANES_LOWER,
  DAW_ACT_LANES_TALLER,
  DAW_ACT_ROWS_FEWER,
  DAW_ACT_ROWS_MORE,
  DAW_ACTS
} DAW_ACT;

#define DAW_ACT_KEYS 3 /* keys an action can have */

typedef struct {
  const char *name;               /* config.json's ("save") */
  const char *label;              /* the Settings' and the menus' ("Save") */
  int arrange;                    /* the Arrangement's only */
  const char *keys[DAW_ACT_KEYS]; /* the defaults */
} DAW_ACTION;

extern const DAW_ACTION daw_actions[DAW_ACTS];

typedef struct {
  DAW_KEY keys[DAW_ACTS][DAW_ACT_KEYS];
  int n[DAW_ACTS];
} DAW_ACTMAP;

/* text into `out`: 1, or 0 when it isn't a key */
int daw_key_parse(const char *text, DAW_KEY *out);
/* k as the help spells it ("ctrl+S", "shift+Space", "F9", "←"); menu: as
 * the menus do ("Ctrl+S", "Shift+Space") */
void daw_key_text(DAW_KEY key, int menu, char *out, size_t cap);
/* a key from what a terminal sent: a character (ch, control characters
 * and all) or a DAW_K_* (special), and its modifiers */
DAW_KEY daw_key_normal(uint32_t ch, int special, unsigned mods);
int daw_key_same(DAW_KEY a, DAW_KEY b);

/* the action named name, -1 for none */
int daw_action_find(const char *name);

/* every action its defaults */
void daw_actmap_init(DAW_ACTMAP *actmap);
/* act's keys from texts (`count` of them, at most DAW_ACT_KEYS; 0: none): 1,
 * or 0 with why in err (a key that isn't one; `actmap` untouched) */
int daw_actmap_set(DAW_ACTMAP *actmap, int act, const char *const *texts,
                   int count, char *err, size_t cap);
/* act back to its defaults */
void daw_actmap_reset(DAW_ACTMAP *actmap, int act);
/* act at its defaults */
int daw_actmap_is_default(const DAW_ACTMAP *actmap, int act);
/* the action `key` is a key of, -1 for none (the first in the table when two
 * share it) */
int daw_actmap_find(const DAW_ACTMAP *actmap, DAW_KEY key);
/* act's keys as text, two spaces between ("ctrl+Y  ctrl+shift+Z"; "" for
 * none) */
void daw_actmap_text(const DAW_ACTMAP *actmap, int act, int menu, char *out,
                     size_t cap);
/* `key` onto act (add: beside its keys, the first going when there are
 * DAW_ACT_KEYS; else in their place): -1 when done, or -- key another
 * action's and take 0 -- that action, nothing changed (take: it loses `key`) */
int daw_actmap_bind(DAW_ACTMAP *actmap, int act, DAW_KEY key, int add,
                    int take);
/* config.json's "keys" (NULL: none) over km: {"save": ["ctrl+s"], "play":
 * "space", "metronome": []}; 1, or 0 with the first fault in err (an unknown
 * command, a key that isn't one: that one skipped, the rest read) */
typedef struct CTUI_JSON CTUI_JSON;
int daw_actmap_load(DAW_ACTMAP *actmap, const CTUI_JSON *keys, char *err,
                    size_t cap);
/* `key` taken by act alone: every other action that has it loses it */
void daw_actmap_take(DAW_ACTMAP *actmap, int act, DAW_KEY key);

#endif
