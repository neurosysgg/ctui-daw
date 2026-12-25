/* The palette and themes (ui/palette.h, ui/theme.h): the default palette
 * leaves every colour as it was; a role changed changes the colour sets'
 * fields that are it and moves the tints nearest it by as much (clamped),
 * the rest untouched; the default again gives the bits back. Themes: the
 * built-ins load (one with a look, one moving the palette), the user's
 * folder listed (sorted, one over a built-in of its name), a theme's
 * palette over the default, a broken one refused with why. */

#define _POSIX_C_SOURCE 200809L

#include "daw_test.h"
#include "ui/filterbank.h"
#include "ui/monitor.h"
#include "ui/palette.h"
#include "ui/response.h"
#include "ui/theme.h"
#include "json/json.h"

static int same3(const unsigned char *bytes, const unsigned char *buf) {
  return !memcmp(bytes, buf, 3);
}

static void test_palette(void) {
  const DAW_UI_FBANK_COLORS fb0 = daw_ui_fbank_colors;
  const DAW_UI_RESPONSE_COLORS rs0 = daw_ui_response_colors;
  const DAW_MON_COLORS mon0 = daw_mon_colors;
  static const unsigned char tint[3] = {0x08, 0x09, 0x0c};
  unsigned char out[3];

  daw_ui_pal(tint, out);
  DAW_TEST_ASSERT(same3(out, tint), "the default palette: a colour as it is");
  DAW_TEST_ASSERT(daw_ui_pal_role(daw_ui_palette_default.role[DAW_PAL_HOT]) ==
                      DAW_PAL_HOT,
                  "a role's colour follows that role");
  DAW_TEST_ASSERT(daw_ui_pal_role(tint) == DAW_PAL_BG,
                  "a tint the role nearest it");
  daw_ui_palette_set(&daw_ui_palette_default);
  DAW_TEST_ASSERT(!memcmp(&fb0, &daw_ui_fbank_colors, sizeof fb0) &&
                      !memcmp(&mon0, &daw_mon_colors, sizeof mon0),
                  "set to the default: the colour sets' bits as they were");
  DAW_UI_PALETTE palette = daw_ui_palette_default;
  static const unsigned char BG[3] = {0x20, 0x10, 0x00};

  memcpy(palette.role[DAW_PAL_BG], BG, 3);
  daw_ui_palette_set(&palette);
  DAW_TEST_ASSERT(same3(daw_ui_fbank_colors.bg, BG) &&
                      same3(daw_mon_colors.bg, BG),
                  "a role changed: the fields that are it");
  DAW_TEST_ASSERT(daw_ui_fbank_colors.outside[0] == 0x08 + 0x14 &&
                      daw_ui_fbank_colors.outside[1] == 0x09 + 0x02 &&
                      daw_ui_fbank_colors.outside[2] == 0,
                  "a tint moved as far as its role, clamped at 0");
  DAW_TEST_ASSERT(same3(daw_ui_fbank_colors.focus, fb0.focus) &&
                      same3(daw_ui_response_colors.node, rs0.node),
                  "the other roles' fields untouched");
  DAW_TEST_ASSERT(same3(daw_ui_pal_get(DAW_PAL_BG), BG), "the role read");
  daw_ui_palette_set(&daw_ui_palette_default);
  DAW_TEST_ASSERT(!memcmp(&fb0, &daw_ui_fbank_colors, sizeof fb0) &&
                      !memcmp(&rs0, &daw_ui_response_colors, sizeof rs0),
                  "the default again: the bits back");
  DAW_TEST_ASSERT(daw_ui_pal_hex("#8A6ad8", out) && out[0] == 0x8a &&
                      out[1] == 0x6a && out[2] == 0xd8 &&
                      daw_ui_pal_hex("102030", out) && out[2] == 0x30,
                  "hex colours read");
  DAW_TEST_ASSERT(!daw_ui_pal_hex("#12345", out) &&
                      !daw_ui_pal_hex("#12345g", out) &&
                      !daw_ui_pal_hex("", out),
                  "... and nonsense not");
}

static void test_builtins(void) {
  DAW_THEME_ENTRY list[DAW_THEMES];
  const int count = daw_theme_list(list, DAW_THEMES);
  DAW_TEST_ASSERT(count >= 5 && !strcmp(list[0].name, DAW_THEME_DEFAULT) &&
                      !list[0].path[0],
                  "the built-ins, the default first (%d)", count);
  int all = 1;

  for (int i = 0; i < count; i++) {
    DAW_UI_PALETTE palette;
    CTUI_JSON *look = NULL;
    char err[512];

    all &= daw_theme_load(list[i].name, &palette, &look, err, sizeof err);
    ctui_json_free(look);
  }

  DAW_TEST_ASSERT(all, "every one loads");
  DAW_UI_PALETTE palette;
  static CTUI_JSON unset; /* the default's NULL told apart from untouched */
  CTUI_JSON *look = &unset;
  char err[512];

  daw_theme_load(DAW_THEME_DEFAULT, &palette, &look, err, sizeof err);
  DAW_TEST_ASSERT(
      !look && !memcmp(&palette, &daw_ui_palette_default, sizeof palette),
      "the default: no look, the default palette");
  daw_theme_load("classic", &palette, &look, err, sizeof err);
  DAW_TEST_ASSERT(look && !strcmp(ctui_json_str(look, ""), "win95"),
                  "classic: a look by name");
  ctui_json_free(look);
  daw_theme_load("dusk", &palette, &look, err, sizeof err);
  DAW_TEST_ASSERT(palette.role[DAW_PAL_BG][0] == 0x10 &&
                      palette.role[DAW_PAL_BG][2] == 0x16 &&
                      same3(palette.role[DAW_PAL_RED],
                            daw_ui_palette_default.role[DAW_PAL_RED]) &&
                      look && look->type == CTUI_JSON_OBJECT,
                  "dusk: its colours over the default, a look over a base");
  ctui_json_free(look);
  DAW_TEST_ASSERT(!daw_theme_load("nope", &palette, &look, err, sizeof err) &&
                      strstr(err, "nope"),
                  "no such theme: %s", err);
}

static void test_parse(void) {
  DAW_UI_PALETTE palette = daw_ui_palette_default;
  CTUI_JSON *look = NULL;
  char err[512];
  DAW_TEST_ASSERT(
      daw_theme_parse("{\"palette\": {\"cold\": \"#010203\", "
                      "\"tracks\": [\"#ffffff\", \"#000000\"]}}",
                      &palette, &look, err, sizeof err) &&
          palette.role[DAW_PAL_COLD][2] == 3 && palette.track[0][0] == 0xff &&
          palette.track[1][0] == 0 &&
          same3(palette.track[2], daw_ui_palette_default.track[2]) && !look,
      "a role and the first tracks set, the rest the default's");
  const DAW_UI_PALETTE kept = palette;
  DAW_TEST_ASSERT(!daw_theme_parse("{\"palette\": {\"blurple\": \"#000000\"}}",
                                   &palette, &look, err, sizeof err) &&
                      strstr(err, "blurple") &&
                      !memcmp(&palette, &kept, sizeof palette),
                  "an unknown colour refused, the palette untouched: %s", err);
  DAW_TEST_ASSERT(!daw_theme_parse("{\"palette\": {\"bg\": \"dark\"}}",
                                   &palette, &look, err, sizeof err),
                  "a colour that isn't hex refused: %s", err);
  DAW_TEST_ASSERT(!daw_theme_parse("{\"palette\": {\"tracks\": [\"#000000\", "
                                   "\"#000000\", \"#000000\", \"#000000\", "
                                   "\"#000000\", \"#000000\", \"#000000\", "
                                   "\"#000000\", \"#000000\"]}}",
                                   &palette, &look, err, sizeof err),
                  "nine tracks refused: %s", err);
  DAW_TEST_ASSERT(
      !daw_theme_parse("[1, 2]", &palette, &look, err, sizeof err) &&
          !daw_theme_parse("{oops", &palette, &look, err, sizeof err),
      "not an object, not JSON: refused");
}

static void put(const char *path, const char *text) {
  FILE *file = fopen(path, "wb");
  if (!file) {
    printf("  can't write %s\n", path);
    exit(1);
  }

  fputs(text, file);
  fclose(file);
}

static void test_user(void) {
  char base[256];
  char dir[512];
  char path[600];

  snprintf(base, sizeof base, "/tmp/daw_theme_test_%d", (int)getpid());
  setenv("XDG_DATA_HOME", base, 1);
  DAW_TEST_ASSERT(daw_theme_dir(dir, sizeof dir) &&
                      !strcmp(dir + strlen(base), "/ctui-daw/themes"),
                  "the user's folder under XDG_DATA_HOME");
  daw_os_mkdir(base, 0755);
  snprintf(path, sizeof path, "%s/ctui-daw", base);
  daw_os_mkdir(path, 0755);
  daw_os_mkdir(dir, 0755);
  snprintf(path, sizeof path, "%s/zed.json", dir);
  put(path, "{\"palette\": {\"bg\": \"#ffffff\"}}");
  snprintf(path, sizeof path, "%s/mine.json", dir);
  put(path, "// mine\n{\"look\": \"flat\", \"palette\": {\"grid\": "
            "\"#222222\",},}\n");
  snprintf(path, sizeof path, "%s/dusk.json", dir);
  put(path, "{\"palette\": {\"bg\": \"#000001\"}}");
  snprintf(path, sizeof path, "%s/broken.json", dir);
  put(path, "{\"palette\": 3}");
  snprintf(path, sizeof path, "%s/notes.txt", dir);
  put(path, "not a theme");
  DAW_THEME_ENTRY list[DAW_THEMES];
  const int count = daw_theme_list(list, DAW_THEMES);
  int mine = -1;
  int zed = -1;
  int dusk = -1;
  int txt = 0;

  for (int i = 0; i < count; i++) {
    mine = !strcmp(list[i].name, "mine") ? i : mine;
    zed = !strcmp(list[i].name, "zed") ? i : zed;
    dusk = !strcmp(list[i].name, "dusk") ? i : dusk;
    txt |= !strcmp(list[i].name, "notes");
  }

  DAW_TEST_ASSERT(mine > 0 && zed > mine && !txt,
                  "the user's listed after the built-ins, sorted, .json "
                  "only");
  DAW_TEST_ASSERT(dusk >= 0 && list[dusk].path[0],
                  "one named as a built-in over it");
  DAW_UI_PALETTE palette;
  CTUI_JSON *look = NULL;
  char err[700];

  DAW_TEST_ASSERT(daw_theme_load("mine", &palette, &look, err, sizeof err) &&
                      palette.role[DAW_PAL_GRID][0] == 0x22 && look &&
                      !strcmp(ctui_json_str(look, ""), "flat"),
                  "a user's theme with comments loads (%s)", err);
  ctui_json_free(look);
  DAW_TEST_ASSERT(daw_theme_load("dusk", &palette, &look, err, sizeof err) &&
                      palette.role[DAW_PAL_BG][2] == 1 && !look,
                  "the user's dusk, not the built-in");
  DAW_TEST_ASSERT(!daw_theme_load("broken", &palette, &look, err, sizeof err) &&
                      strstr(err, "broken.json"),
                  "a broken file names itself: %s", err);
  daw_test_rm_rf(base);
  unsetenv("XDG_DATA_HOME");
}

int main(void) {
  printf("theme\n");
  test_palette();
  test_builtins();
  test_parse();
  test_user();

  return daw_test_summary();
}
