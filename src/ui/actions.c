#include "actions.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "json/json.h"

/* kitty keeps ctrl+shift+ for itself (E its hints, T a tab, S, R, O ...):
 * those have a ctrl+alt+ key too */
const DAW_ACTION daw_actions[DAW_ACTS] = {
    [DAW_ACT_SETTINGS] = {"settings", "Settings", 0, {"ctrl+,"}},
    [DAW_ACT_PROJECTS] = {"projects", "Open (the projects)", 0, {"ctrl+o"}},
    [DAW_ACT_EXPORT] = {"export",
                        "Export audio",
                        0,
                        {"ctrl+alt+e", "ctrl+shift+e"}},
    [DAW_ACT_HELP] = {"help", "The keys", 0, {"?"}},
    [DAW_ACT_BROWSER] = {"browser", "The browser", 0, {"ctrl+b"}},
    [DAW_ACT_UNDO] = {"undo", "Undo", 0, {"ctrl+z"}},
    [DAW_ACT_REDO] = {"redo", "Redo", 0, {"ctrl+y", "ctrl+shift+z"}},
    [DAW_ACT_SAVE] = {"save", "Save", 0, {"ctrl+s"}},
    [DAW_ACT_SAVE_AS] = {"save_as",
                         "Save as",
                         0,
                         {"ctrl+alt+s", "ctrl+shift+s"}},
    [DAW_ACT_QUIT] = {"quit", "Quit", 0, {"ctrl+q", "q"}},
    [DAW_ACT_PANE] = {"pane", "The Arrangement / the devices", 0, {"f6"}},
    [DAW_ACT_RECORD] = {"record", "Record", 0, {"f9"}},
    [DAW_ACT_COUNT_IN] = {"count_in", "The count-in", 0, {"shift+f9"}},
    [DAW_ACT_PUNCH] = {"punch", "Punch in / out", 0, {"ctrl+f9"}},
    [DAW_ACT_AUTO_ARM] = {"automation_arm", "Automation Arm", 0, {"alt+f9"}},
    [DAW_ACT_DETAIL] = {"notes_devices",
                        "The clip's notes / the devices",
                        0,
                        {"shift+tab"}},
    [DAW_ACT_PLAY] = {"play", "Play / stop", 0, {"space"}},
    [DAW_ACT_PLAY_ON] = {"play_on",
                         "Play on from where it stopped",
                         0,
                         {"shift+space"}},
    [DAW_ACT_TEMPO] = {"tempo", "Type the tempo / meter", 0, {"T"}},
    [DAW_ACT_KEYBOARD] = {"keyboard",
                          "The computer keyboard plays notes",
                          0,
                          {"M"}},
    [DAW_ACT_TRACK_PREV] = {"track_previous", "The track above", 0, {"["}},
    [DAW_ACT_TRACK_NEXT] = {"track_next", "The track below", 0, {"]"}},
    [DAW_ACT_REENABLE] = {"reenable_automation",
                          "Re-enable automation",
                          0,
                          {"R"}},
    [DAW_ACT_METRONOME] = {"metronome", "The metronome", 0, {"o"}},
    [DAW_ACT_MUTE] = {"mute", "Mute the track", 0, {"m"}},
    [DAW_ACT_SOLO] = {"solo", "Solo the track", 0, {"s"}},
    [DAW_ACT_AUTOMATION] = {"automation", "Automation mode", 1, {"A"}},
    [DAW_ACT_TEMPO_LANE] = {"tempo_lane", "The tempo lane", 1, {"alt+t"}},
    [DAW_ACT_DUPLICATE] = {"duplicate", "Duplicate", 1, {"ctrl+d"}},
    [DAW_ACT_COPY] = {"copy", "Copy", 1, {"ctrl+c"}},
    [DAW_ACT_CUT] = {"cut", "Cut", 1, {"ctrl+x"}},
    [DAW_ACT_PASTE] = {"paste", "Paste", 1, {"ctrl+v"}},
    [DAW_ACT_SPLIT] = {"split", "Split the clip", 1, {"ctrl+e"}},
    [DAW_ACT_MUTE_CLIP] = {"mute_clip", "Mute the clip", 1, {"0"}},
    [DAW_ACT_NEW_CLIP] = {"new_clip", "A new MIDI clip", 1, {"ctrl+shift+m"}},
    [DAW_ACT_AUDIO_TRACK] = {"audio_track", "A new audio track", 1, {"ctrl+t"}},
    [DAW_ACT_MIDI_TRACK] = {"midi_track",
                            "A new MIDI track",
                            1,
                            {"ctrl+alt+m", "ctrl+shift+t"}},
    [DAW_ACT_RETURN_TRACK] = {"return_track",
                              "A new return track",
                              1,
                              {"ctrl+alt+t"}},
    [DAW_ACT_GROUP] = {"group", "Group the tracks", 1, {"ctrl+g"}},
    [DAW_ACT_RENAME] = {"rename", "Rename the track", 1, {"ctrl+r"}},
    [DAW_ACT_ARM] = {"arm",
                     "Arm the tracks selected",
                     1,
                     {"ctrl+alt+r", "ctrl+shift+r"}},
    [DAW_ACT_MONITOR] = {"monitor",
                         "The track's monitoring",
                         1,
                         {"ctrl+alt+o", "ctrl+shift+o"}},
    [DAW_ACT_INPUTS] = {"inputs", "The track's inputs", 1, {"ctrl+shift+i"}},
    [DAW_ACT_LOOP] = {"loop", "Loop the clip / off", 1, {"ctrl+l"}},
    [DAW_ACT_TAKES] = {"take_lanes", "The take lanes", 1, {"ctrl+alt+u"}},
    [DAW_ACT_FOLLOW] = {"follow", "Follow the playhead", 1, {"ctrl+f"}},
    [DAW_ACT_WAVE_LOG] = {"wave_log", "Waveforms in dB / linear", 1, {"alt+g"}},
    [DAW_ACT_LANE_FIT] = {"lane_fit", "Lanes to fit every track", 1, {"alt+h"}},
    [DAW_ACT_AUTO_ZOOM] = {"auto_zoom", "Auto Zoom", 1, {"alt+z"}},
    [DAW_ACT_ZOOM_OUT] = {"zoom_out", "Zoom out", 1, {"-", "_"}},
    [DAW_ACT_ZOOM_IN] = {"zoom_in", "Zoom in", 1, {"=", "+"}},
    [DAW_ACT_LANES_LOWER] = {"lanes_lower", "Lanes lower", 1, {"alt+-"}},
    [DAW_ACT_LANES_TALLER] = {"lanes_taller", "Lanes taller", 1, {"alt+="}},
    [DAW_ACT_ROWS_FEWER] = {"track_rows_fewer",
                            "The track's rows fewer",
                            1,
                            {"alt+_"}},
    [DAW_ACT_ROWS_MORE] = {"track_rows_more",
                           "The track's rows more",
                           1,
                           {"alt++"}},
};

static const char *const NAMES[] = {
    [DAW_K_SPACE - DAW_K_SPECIAL] = "space",
    [DAW_K_TAB - DAW_K_SPECIAL] = "tab",
    [DAW_K_ENTER - DAW_K_SPECIAL] = "enter",
    [DAW_K_ESC - DAW_K_SPECIAL] = "esc",
    [DAW_K_DEL - DAW_K_SPECIAL] = "del",
    [DAW_K_BACKSPACE - DAW_K_SPECIAL] = "backspace",
    [DAW_K_HOME - DAW_K_SPECIAL] = "home",
    [DAW_K_END - DAW_K_SPECIAL] = "end",
    [DAW_K_PGUP - DAW_K_SPECIAL] = "pgup",
    [DAW_K_PGDN - DAW_K_SPECIAL] = "pgdn",
    [DAW_K_UP - DAW_K_SPECIAL] = "up",
    [DAW_K_DOWN - DAW_K_SPECIAL] = "down",
    [DAW_K_LEFT - DAW_K_SPECIAL] = "left",
    [DAW_K_RIGHT - DAW_K_SPECIAL] = "right",
};
#define N_NAMES ((int)(sizeof NAMES / sizeof *NAMES))
/* as the help shows them */
static const char *const SHOWN[N_NAMES] = {
    "Space", "Tab",  "Enter", "Esc", "Del", "Backspace", "Home",
    "End",   "PgUp", "PgDn",  "↑",   "↓",   "←",         "→"};

/* a US layout's shifted characters */
static const char UNSHIFTED[] = "-=[];',./`1234567890\\";
static const char SHIFTED[] = "_+{}:\"<>?~!@#$%^&*()|";

static uint32_t shifted(uint32_t letter) {
  const char *at =
      letter < 0x80 && letter ? strchr(UNSHIFTED, (int)letter) : NULL;
  if (at) {
    return (uint32_t)(unsigned char)SHIFTED[at - UNSHIFTED];
  }

  return letter >= 'a' && letter <= 'z' ? letter - 'a' + 'A' : letter;
}

/* the key's normal form: a printable character carries its shift; with
 * ctrl or alt a letter goes lower case, shift a modifier */
static DAW_KEY normal(DAW_KEY key) {
  if (key.key >= DAW_K_SPECIAL) {
    return key;
  }

  const int chord = (key.mods & (DAW_KMOD_CTRL | DAW_KMOD_ALT)) != 0;
  if (key.key >= 'A' && key.key <= 'Z' && chord) {
    key.key += 'a' - 'A';
    key.mods |= DAW_KMOD_SHIFT;
  }

  if (key.key >= 'a' && key.key <= 'z') {
    if (!chord && (key.mods & DAW_KMOD_SHIFT)) {
      key.key = shifted(key.key);
      key.mods &= ~(unsigned)DAW_KMOD_SHIFT;
    }

    return key;
  }

  if (key.mods & DAW_KMOD_SHIFT) {
    key.key = shifted(key.key); /* a symbol: the one shift types */
    key.mods &= ~(unsigned)DAW_KMOD_SHIFT;
  }

  return key;
}

DAW_KEY daw_key_normal(uint32_t ch, int special, unsigned mods) {
  DAW_KEY key = {ch, mods};
  if (special) {
    return key;
  }

  if (ch == ' ') {
    key.key = DAW_K_SPACE;
    return key;
  }

  if (ch == 0x7f || ch == 0x08) {
    key.key = DAW_K_BACKSPACE;
    return key;
  }

  if (ch >= 1 && ch <= 26) {
    /* a control character: ctrl and its letter */
    key.key = 'a' + ch - 1;
    key.mods |= DAW_KMOD_CTRL;
  }

  return normal(key);
}

int daw_key_same(DAW_KEY a, DAW_KEY b) {
  return a.key == b.key && a.mods == b.mods;
}

/* `cur` one UTF-8 character and nothing after (an arrow's glyph isn't one:
 * the names are looked at first) */
static int utf8_one(const char *cur, uint32_t *codepoint) {
  const unsigned char *bytes = (const unsigned char *)cur;
  int count = bytes[0] >= 0xf0 ? 4 : bytes[0] >= 0xe0 ? 3 : 2;
  uint32_t c = bytes[0] & (0x3f >> (count - 1));

  for (int i = 1; i < count; i++) {
    if ((bytes[i] & 0xc0) != 0x80) {
      return 0;
    }

    c = c << 6 | (bytes[i] & 0x3f);
  }

  if (bytes[count] || c < 0x80 || c > 0x10ffff) {
    return 0;
  }

  for (int i = 0; i < N_NAMES; i++) {
    if (!strcmp(cur, SHOWN[i])) {
      return 0;
    }
  }

  *codepoint = c;
  return 1;
}

int daw_key_parse(const char *text, DAW_KEY *out) {
  DAW_KEY key = {0, 0};
  const char *cur = text;

  for (;;) {
    const char *plus = strchr(cur, '+');
    if (!plus || plus == cur) {
      /* the last part ("+" itself in "alt++") */
      break;
    }

    const size_t len = (size_t)(plus - cur);
    if (len == 4 && !strncasecmp(cur, "ctrl", 4)) {
      key.mods |= DAW_KMOD_CTRL;
    }

    else if (len == 3 && !strncasecmp(cur, "alt", 3)) {
      key.mods |= DAW_KMOD_ALT;
    }

    else if (len == 5 && !strncasecmp(cur, "shift", 5)) {
      key.mods |= DAW_KMOD_SHIFT;
    }

    else {
      return 0;
    }

    cur = plus + 1;
  }

  const size_t len = strlen(cur);
  if (len == 1 && (unsigned char)*cur >= 0x21 && (unsigned char)*cur < 0x7f) {
    key.key = (unsigned char)*cur;
    if ((key.mods & (DAW_KMOD_CTRL | DAW_KMOD_ALT)) && key.key >= 'A' &&
        key.key <= 'Z') {
      key.key += 'a' - 'A'; /* "ctrl+S" is ctrl+s, as the help writes it */
    }

    *out = normal(key);
    return 1;
  }

  uint32_t codepoint = 0;
  if ((unsigned char)*cur >= 0xc0 && utf8_one(cur, &codepoint)) {
    key.key = codepoint; /* a key of another layout's ("é") */
    *out = normal(key);
    return 1;
  }

  for (int i = 0; i < N_NAMES; i++) {
    if (!strcasecmp(cur, NAMES[i]) || !strcmp(cur, SHOWN[i]) ||
        (i == DAW_K_DEL - DAW_K_SPECIAL && !strcasecmp(cur, "delete"))) {
      key.key = DAW_K_SPECIAL + (uint32_t)i;
      *out = key;
      return 1;
    }
  }

  if ((cur[0] == 'f' || cur[0] == 'F') && len >= 2 && len <= 3) {
    int number = 0;
    for (size_t i = 1; i < len; i++) {
      if (cur[i] < '0' || cur[i] > '9') {
        return 0;
      }

      number = number * 10 + cur[i] - '0';
    }

    if (number >= 1 && number <= 12) {
      key.key = DAW_K_F1 + (uint32_t)(number - 1);
      *out = key;
      return 1;
    }
  }

  return 0;
}

/* c as UTF-8 into out (at least 5 bytes) */
static void utf8(uint32_t c, char *out) {
  if (c < 0x80) {
    out[0] = (char)c;
    out[1] = '\0';
  }

  else if (c < 0x800) {
    out[0] = (char)(0xc0 | (c >> 6));
    out[1] = (char)(0x80 | (c & 0x3f));
    out[2] = '\0';
  }

  else if (c < 0x10000) {
    out[0] = (char)(0xe0 | (c >> 12));
    out[1] = (char)(0x80 | ((c >> 6) & 0x3f));
    out[2] = (char)(0x80 | (c & 0x3f));
    out[3] = '\0';
  }

  else {
    out[0] = (char)(0xf0 | (c >> 18));
    out[1] = (char)(0x80 | ((c >> 12) & 0x3f));
    out[2] = (char)(0x80 | ((c >> 6) & 0x3f));
    out[3] = (char)(0x80 | (c & 0x3f));
    out[4] = '\0';
  }
}

void daw_key_text(DAW_KEY key, int menu, char *out, size_t cap) {
  char name[16];
  if (key.key >= DAW_K_F1 && key.key < DAW_K_END_) {
    snprintf(name, sizeof name, "F%u", (unsigned)(key.key - DAW_K_F1 + 1));
  }

  else if (key.key >= DAW_K_SPECIAL &&
           key.key < DAW_K_SPECIAL + (uint32_t)N_NAMES) {
    snprintf(name, sizeof name, "%s", SHOWN[key.key - DAW_K_SPECIAL]);
  }

  else {
    uint32_t letter = key.key;
    if (key.mods & (DAW_KMOD_CTRL | DAW_KMOD_ALT)) {
      letter = letter >= 'a' && letter <= 'z' ? letter - 'a' + 'A' : letter;
    }

    else if (letter >= 'A' && letter <= 'Z') {
      key.mods |= DAW_KMOD_SHIFT; /* T: shift+T, as the help writes it */
    }

    utf8(letter, name);
  }

  snprintf(out, cap, "%s%s%s%s",
           (key.mods & DAW_KMOD_CTRL) ? (menu ? "Ctrl+" : "ctrl+") : "",
           (key.mods & DAW_KMOD_ALT) ? (menu ? "Alt+" : "alt+") : "",
           (key.mods & DAW_KMOD_SHIFT) ? (menu ? "Shift+" : "shift+") : "",
           name);
}

int daw_action_find(const char *name) {
  for (int i = 0; i < DAW_ACTS; i++) {
    if (!strcmp(daw_actions[i].name, name)) {
      return i;
    }
  }

  return -1;
}

void daw_actmap_reset(DAW_ACTMAP *actmap, int act) {
  actmap->n[act] = 0;
  for (int j = 0; j < DAW_ACT_KEYS && daw_actions[act].keys[j]; j++) {
    if (daw_key_parse(daw_actions[act].keys[j],
                      &actmap->keys[act][actmap->n[act]])) {
      actmap->n[act]++;
    }
  }
}

void daw_actmap_init(DAW_ACTMAP *actmap) {
  memset(actmap, 0, sizeof *actmap);
  for (int i = 0; i < DAW_ACTS; i++) {
    daw_actmap_reset(actmap, i);
  }
}

int daw_actmap_set(DAW_ACTMAP *actmap, int act, const char *const *texts,
                   int count, char *err, size_t cap) {
  DAW_KEY keys[DAW_ACT_KEYS] = {{0, 0}};
  if (count > DAW_ACT_KEYS) {
    snprintf(err, cap, "%s: at most %d keys", daw_actions[act].name,
             DAW_ACT_KEYS);
    return 0;
  }

  for (int j = 0; j < count; j++) {
    if (!daw_key_parse(texts[j], &keys[j])) {
      snprintf(err, cap, "%s: \"%.40s\" isn't a key", daw_actions[act].name,
               texts[j]);
      return 0;
    }
  }

  memcpy(actmap->keys[act], keys, sizeof keys[0] * (size_t)count);
  actmap->n[act] = count;
  return 1;
}

int daw_actmap_is_default(const DAW_ACTMAP *actmap, int act) {
  DAW_ACTMAP other_actmap;
  memset(&other_actmap, 0, sizeof other_actmap);
  daw_actmap_reset(&other_actmap, act);

  if (other_actmap.n[act] != actmap->n[act]) {
    return 0;
  }

  for (int j = 0; j < other_actmap.n[act]; j++) {
    if (!daw_key_same(other_actmap.keys[act][j], actmap->keys[act][j])) {
      return 0;
    }
  }

  return 1;
}

int daw_actmap_find(const DAW_ACTMAP *actmap, DAW_KEY key) {
  for (int i = 0; i < DAW_ACTS; i++) {
    for (int j = 0; j < actmap->n[i]; j++) {
      if (daw_key_same(actmap->keys[i][j], key)) {
        return i;
      }
    }
  }

  return -1;
}

void daw_actmap_text(const DAW_ACTMAP *actmap, int act, int menu, char *out,
                     size_t cap) {
  size_t at = 0;
  out[0] = '\0';

  for (int j = 0; j < actmap->n[act] && at < cap; j++) {
    char one[48];
    daw_key_text(actmap->keys[act][j], menu, one, sizeof one);
    const int w = snprintf(out + at, cap - at, "%s%s", j ? "  " : "", one);

    at += w > 0 ? (size_t)w : 0;
  }
}

void daw_actmap_take(DAW_ACTMAP *actmap, int act, DAW_KEY key) {
  for (int i = 0; i < DAW_ACTS; i++) {
    for (int j = 0; j < actmap->n[i]; j++) {
      if (i != act && daw_key_same(actmap->keys[i][j], key)) {
        memmove(&actmap->keys[i][j], &actmap->keys[i][j + 1],
                sizeof key * (size_t)(actmap->n[i] - j - 1));
        actmap->n[i]--;
        j--;
      }
    }
  }
}

int daw_actmap_load(DAW_ACTMAP *actmap, const CTUI_JSON *keys, char *err,
                    size_t cap) {
  int ok = 1;
  err[0] = '\0';

  if (!keys) {
    return 1;
  }

  if (keys->type != CTUI_JSON_OBJECT) {
    snprintf(err, cap, "\"keys\" isn't an object");
    return 0;
  }

  for (int i = 0; i < keys->count; i++) {
    const CTUI_JSON *key = &keys->items[i];
    const int act = daw_action_find(keys->keys[i]);
    const char *texts[DAW_ACT_KEYS];
    int count = 0;
    int fit = 1;
    char why[160];

    if (key->type == CTUI_JSON_STRING) {
      texts[count++] = key->string;
    }

    else if (key->type == CTUI_JSON_ARRAY && key->count <= DAW_ACT_KEYS) {
      for (int j = 0; j < key->count; j++) {
        fit &= key->items[j].type == CTUI_JSON_STRING;
        texts[count++] = fit ? key->items[j].string : "";
      }
    }

    else {
      fit = 0;
    }

    if (act < 0) {
      snprintf(why, sizeof why, "no command \"%.60s\"", keys->keys[i]);
    }

    else if (!fit) {
      snprintf(why, sizeof why, "%s: a key or a list of up to %d",
               daw_actions[act].name, DAW_ACT_KEYS);
    }

    else if (daw_actmap_set(actmap, act, texts, count, why, sizeof why)) {
      continue;
    }

    if (ok) {
      snprintf(err, cap, "%s", why); /* the first; the rest still read */
    }

    ok = 0;
  }

  return ok;
}

int daw_actmap_bind(DAW_ACTMAP *actmap, int act, DAW_KEY key, int add,
                    int take) {
  const int owner = daw_actmap_find(actmap, key);
  if (owner >= 0 && owner != act && !take) {
    return owner;
  }

  daw_actmap_take(actmap, act, key);
  if (!add) {
    actmap->keys[act][0] = key;
    actmap->n[act] = 1;
    return -1;
  }

  for (int j = 0; j < actmap->n[act]; j++) {
    if (daw_key_same(actmap->keys[act][j], key)) {
      return -1;
    }
  }

  if (actmap->n[act] == DAW_ACT_KEYS) {
    /* full: the first one goes */
    memmove(&actmap->keys[act][0], &actmap->keys[act][1],
            sizeof key * (DAW_ACT_KEYS - 1));
    actmap->n[act]--;
  }

  actmap->keys[act][actmap->n[act]++] = key;
  return -1;
}
