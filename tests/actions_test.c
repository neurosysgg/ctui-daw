/* The global commands' keys (ui/actions.h): keys parsed as the help and
 * config.json write them, normalised as a terminal sends them (control
 * characters, shift in a character, kitty's base keys), spelled back; the
 * table's defaults all keys, none shared; the map found, set, taken over,
 * reset. */

#include "daw_test.h"
#include "ui/actions.h"

#include "json/json.h"

static DAW_KEY key(const char *t) {
  DAW_KEY k = {0, 0};
  if (!daw_key_parse(t, &k)) {
    printf("  not a key: %s\n", t);
  }
  return k;
}

static const char *text(DAW_KEY k, int menu) {
  static char buf[64];
  daw_key_text(k, menu, buf, sizeof buf);
  return buf;
}

static void test_parse(void) {
  DAW_KEY k;
  DAW_TEST_ASSERT(daw_key_parse("ctrl+s", &k) && k.key == 's' &&
                      k.mods == DAW_KMOD_CTRL,
                  "ctrl+s");
  DAW_TEST_ASSERT(daw_key_same(key("ctrl+S"), key("ctrl+s")),
                  "ctrl+S as the help writes it: the same");
  DAW_TEST_ASSERT(daw_key_same(key("Ctrl+Shift+S"), key("ctrl+shift+s")) &&
                      key("ctrl+shift+s").mods ==
                          (DAW_KMOD_CTRL | DAW_KMOD_SHIFT),
                  "modifiers' case aside, shift with ctrl a modifier");
  DAW_TEST_ASSERT(daw_key_same(key("shift+t"), key("T")) && key("T").mods == 0,
                  "shift+t is T");
  DAW_TEST_ASSERT(daw_key_same(key("alt++"), key("alt+shift+=")) &&
                      key("alt++").key == '+',
                  "alt++ is alt+shift+= (a US layout)");
  DAW_TEST_ASSERT(key("space").key == DAW_K_SPACE &&
                      key("shift+space").mods == DAW_KMOD_SHIFT &&
                      key("F12").key == DAW_K_F1 + 11 &&
                      key("shift+f9").mods == DAW_KMOD_SHIFT &&
                      key("delete").key == DAW_K_DEL && key("?").key == '?',
                  "names, F-keys, a character");
  DAW_TEST_ASSERT(!daw_key_parse("hyper+s", &k) && !daw_key_parse("f13", &k) &&
                      !daw_key_parse("ctrl+", &k) && !daw_key_parse("sp", &k) &&
                      !daw_key_parse("", &k),
                  "nonsense refused");
}

static void test_normal(void) {
  DAW_TEST_ASSERT(daw_key_same(daw_key_normal(0x13, 0, 0), key("ctrl+s")),
                  "a control character: ctrl and its letter");
  DAW_TEST_ASSERT(daw_key_same(daw_key_normal(0x13, 0, DAW_KMOD_SHIFT),
                               key("ctrl+shift+s")),
                  "... with shift");
  DAW_TEST_ASSERT(
      daw_key_same(daw_key_normal('s', 0, DAW_KMOD_CTRL), key("ctrl+s")) &&
          daw_key_same(daw_key_normal('S', 0, DAW_KMOD_CTRL),
                       key("ctrl+shift+s")),
      "kitty's letter with ctrl, its capital with shift");
  DAW_TEST_ASSERT(
      daw_key_same(daw_key_normal('T', 0, DAW_KMOD_SHIFT), key("T")) &&
          daw_key_same(daw_key_normal('T', 0, 0), key("T")) &&
          daw_key_same(daw_key_normal('t', 0, DAW_KMOD_SHIFT), key("T")),
      "T however shift comes");
  DAW_TEST_ASSERT(
      daw_key_same(daw_key_normal('=', 0, DAW_KMOD_ALT | DAW_KMOD_SHIFT),
                   key("alt++")),
      "alt+shift+= as a base key: alt++");
  DAW_TEST_ASSERT(
      daw_key_same(daw_key_normal(' ', 0, DAW_KMOD_SHIFT),
                   key("shift+space")) &&
          daw_key_same(daw_key_normal(0x7f, 0, 0), key("backspace")),
      "space keeps shift; DEL is backspace");
  DAW_TEST_ASSERT(daw_key_same(daw_key_normal(DAW_K_F1 + 8, 1, DAW_KMOD_CTRL),
                               key("ctrl+f9")),
                  "a special key as it is");
  DAW_TEST_ASSERT(daw_key_same(daw_key_normal(0x0d, 0, DAW_KMOD_SHIFT),
                               key("ctrl+shift+m")),
                  "kitty's ctrl+shift+M (0x0d)");
}

static void test_text(void) {
  DAW_TEST_ASSERT(!strcmp(text(key("ctrl+shift+z"), 0), "ctrl+shift+Z") &&
                      !strcmp(text(key("ctrl+alt+t"), 1), "Ctrl+Alt+T") &&
                      !strcmp(text(key("shift+space"), 0), "shift+Space") &&
                      !strcmp(text(key("f9"), 0), "F9") &&
                      !strcmp(text(key("T"), 0), "shift+T") &&
                      !strcmp(text(key("A"), 1), "Shift+A") &&
                      !strcmp(text(key("alt++"), 0), "alt++") &&
                      !strcmp(text(key("left"), 0), "←"),
                  "spelled as the help and the menus do");
  DAW_KEY e = daw_key_normal(0xe9, 0, 0);
  DAW_TEST_ASSERT(!strcmp(text(e, 0), "\xc3\xa9"), "a non-ASCII key in UTF-8");
  DAW_KEY back;
  DAW_TEST_ASSERT(daw_key_parse(text(e, 0), &back) && daw_key_same(back, e) &&
                      daw_key_parse("ctrl+←", &back) &&
                      daw_key_same(back, key("ctrl+left")),
                  "... and the glyphs read back");
  int round = 1;
  for (int i = 0; i < DAW_ACTS; i++) {
    for (int j = 0; j < DAW_ACT_KEYS && daw_actions[i].keys[j]; j++) {
      DAW_KEY k = key(daw_actions[i].keys[j]), again;
      round &= daw_key_parse(text(k, 0), &again) && daw_key_same(k, again);
    }
  }
  DAW_TEST_ASSERT(round, "every default key read back from its text");
}

static void test_table(void) {
  int keys = 1, named = 1, shared = 0;
  for (int i = 0; i < DAW_ACTS; i++) {
    DAW_KEY k;
    named &= daw_actions[i].name && daw_actions[i].label &&
             daw_action_find(daw_actions[i].name) == i;
    for (int j = 0; j < DAW_ACT_KEYS && daw_actions[i].keys[j]; j++) {
      keys &= daw_key_parse(daw_actions[i].keys[j], &k);
    }
  }
  DAW_ACTMAP km;
  daw_actmap_init(&km);
  for (int i = 0; i < DAW_ACTS; i++) {
    for (int j = 0; j < km.n[i]; j++) {
      shared += daw_actmap_find(&km, km.keys[i][j]) != i;
    }
  }
  DAW_TEST_ASSERT(named, "every action named, found by its name");
  DAW_TEST_ASSERT(keys, "every default a key");
  DAW_TEST_ASSERT(shared == 0, "no two actions share a default (%d)", shared);
}

static void test_map(void) {
  DAW_ACTMAP km;
  daw_actmap_init(&km);
  char err[256], t[128];
  DAW_TEST_ASSERT(daw_actmap_find(&km, key("ctrl+s")) == DAW_ACT_SAVE &&
                      daw_actmap_find(&km, key("ctrl+alt+s")) ==
                          DAW_ACT_SAVE_AS &&
                      daw_actmap_find(&km, key("ctrl+k")) == -1,
                  "a key's action, none for a free one");
  daw_actmap_text(&km, DAW_ACT_REDO, 0, t, sizeof t);
  DAW_TEST_ASSERT(!strcmp(t, "ctrl+Y  ctrl+shift+Z"), "an action's keys: %s",
                  t);
  daw_actmap_text(&km, DAW_ACT_SAVE_AS, 1, t, sizeof t);
  DAW_TEST_ASSERT(!strcmp(t, "Ctrl+Alt+S  Ctrl+Shift+S"), "... as menus: %s",
                  t);
  static const char *const mine[] = {"ctrl+w", "F5"};
  DAW_TEST_ASSERT(daw_actmap_set(&km, DAW_ACT_SAVE, mine, 2, err, sizeof err) &&
                      daw_actmap_find(&km, key("ctrl+w")) == DAW_ACT_SAVE &&
                      daw_actmap_find(&km, key("f5")) == DAW_ACT_SAVE &&
                      daw_actmap_find(&km, key("ctrl+s")) == -1 &&
                      !daw_actmap_is_default(&km, DAW_ACT_SAVE),
                  "keys set: the old one free");
  static const char *const bad[] = {"ctrl+q", "wat+x"};
  DAW_TEST_ASSERT(!daw_actmap_set(&km, DAW_ACT_QUIT, bad, 2, err, sizeof err) &&
                      strstr(err, "wat+x") &&
                      daw_actmap_find(&km, key("ctrl+q")) == DAW_ACT_QUIT,
                  "a key that isn't one refused, the map untouched: %s", err);
  daw_actmap_set(&km, DAW_ACT_METRONOME, NULL, 0, err, sizeof err);
  DAW_TEST_ASSERT(km.n[DAW_ACT_METRONOME] == 0 &&
                      daw_actmap_find(&km, key("o")) == -1,
                  "no keys at all");
  daw_actmap_take(&km, DAW_ACT_PLAY, key("ctrl+y"));
  km.keys[DAW_ACT_PLAY][km.n[DAW_ACT_PLAY]++] = key("ctrl+y");
  daw_actmap_text(&km, DAW_ACT_REDO, 0, t, sizeof t);
  DAW_TEST_ASSERT(daw_actmap_find(&km, key("ctrl+y")) == DAW_ACT_PLAY &&
                      !strcmp(t, "ctrl+shift+Z"),
                  "a key taken: the other action loses it alone (%s)", t);
  daw_actmap_reset(&km, DAW_ACT_SAVE);
  DAW_TEST_ASSERT(daw_actmap_is_default(&km, DAW_ACT_SAVE) &&
                      daw_actmap_find(&km, key("ctrl+s")) == DAW_ACT_SAVE,
                  "reset: the defaults again");
}

static void test_bind(void) {
  DAW_ACTMAP km;
  daw_actmap_init(&km);
  DAW_TEST_ASSERT(
      daw_actmap_bind(&km, DAW_ACT_SAVE, key("ctrl+w"), 0, 0) == -1 &&
          km.n[DAW_ACT_SAVE] == 1 && daw_actmap_find(&km, key("ctrl+s")) == -1,
      "a free key in place of the command's keys");
  DAW_TEST_ASSERT(daw_actmap_bind(&km, DAW_ACT_SAVE_AS, key("ctrl+w"), 0, 0) ==
                          DAW_ACT_SAVE &&
                      daw_actmap_find(&km, key("ctrl+w")) == DAW_ACT_SAVE &&
                      km.n[DAW_ACT_SAVE_AS] == 2,
                  "another's key: who has it said, nothing changed");
  DAW_TEST_ASSERT(daw_actmap_bind(&km, DAW_ACT_SAVE_AS, key("ctrl+w"), 0, 1) ==
                          -1 &&
                      daw_actmap_find(&km, key("ctrl+w")) == DAW_ACT_SAVE_AS &&
                      km.n[DAW_ACT_SAVE] == 0,
                  "... taken over: the other left without it");
  daw_actmap_bind(&km, DAW_ACT_PLAY, key("p"), 1, 0);
  DAW_TEST_ASSERT(km.n[DAW_ACT_PLAY] == 2 &&
                      daw_actmap_find(&km, key("space")) == DAW_ACT_PLAY &&
                      daw_actmap_find(&km, key("p")) == DAW_ACT_PLAY,
                  "added beside its keys");
  daw_actmap_bind(&km, DAW_ACT_PLAY, key("p"), 1, 0);
  daw_actmap_bind(&km, DAW_ACT_PLAY, key("f5"), 1, 0);
  daw_actmap_bind(&km, DAW_ACT_PLAY, key("f7"), 1, 0);
  DAW_TEST_ASSERT(km.n[DAW_ACT_PLAY] == DAW_ACT_KEYS &&
                      daw_actmap_find(&km, key("space")) == -1 &&
                      daw_actmap_find(&km, key("f7")) == DAW_ACT_PLAY,
                  "a key twice once; full, the first goes");
}

static void test_load(void) {
  char err[256], why[128];
  CTUI_JSON *v = ctui_json_parse(
      "{\"save\": [\"ctrl+w\", \"f5\"], \"play\": \"p\",\n"
      " // gone\n \"metronome\": [], \"jump\": \"j\", \"quit\": \"wat+q\","
      " \"undo\": 3}",
      why, sizeof why);
  DAW_ACTMAP km;
  daw_actmap_init(&km);
  const int ok = daw_actmap_load(&km, v, err, sizeof err);
  DAW_TEST_ASSERT(v && !ok && strstr(err, "jump"), "the first fault said: %s",
                  err);
  DAW_TEST_ASSERT(daw_actmap_find(&km, key("ctrl+w")) == DAW_ACT_SAVE &&
                      daw_actmap_find(&km, key("f5")) == DAW_ACT_SAVE &&
                      daw_actmap_find(&km, key("p")) == DAW_ACT_PLAY &&
                      daw_actmap_find(&km, key("space")) == -1 &&
                      km.n[DAW_ACT_METRONOME] == 0,
                  "a list, one key, none: read past the faults");
  DAW_TEST_ASSERT(daw_actmap_find(&km, key("ctrl+q")) == DAW_ACT_QUIT &&
                      daw_actmap_find(&km, key("ctrl+z")) == DAW_ACT_UNDO,
                  "a fault's command keeps its defaults");
  ctui_json_free(v);
  daw_actmap_init(&km);
  DAW_TEST_ASSERT(daw_actmap_load(&km, NULL, err, sizeof err) && !err[0],
                  "no \"keys\": the defaults");
}

int main(void) {
  printf("actions\n");
  test_parse();
  test_normal();
  test_text();
  test_table();
  test_map();
  test_bind();
  test_load();
  return daw_test_summary();
}
