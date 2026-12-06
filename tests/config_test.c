/* The config file (io/config.h): a missing file an empty config, keys
 * read with their fallbacks, a key set and removed in place (the user's
 * comments and the other keys' bytes kept, the old file as .bak), a file
 * made with its folder, a broken file never written over (the change
 * held for the session), held changes looked up first. */

#define _POSIX_C_SOURCE 200809L

#include "daw_test.h"
#include "io/config.h"
#include "json/json.h"

static char dir[256];

static char *slurp(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    return NULL;
  }
  static char buf[8192];
  const size_t n = fread(buf, 1, sizeof buf - 1, f);
  buf[n] = '\0';
  fclose(f);
  return buf;
}

static void put(const char *path, const char *text) {
  FILE *f = fopen(path, "wb");
  if (!f) {
    printf("  can't write %s\n", path);
    exit(1);
  }
  fputs(text, f);
  fclose(f);
}

static void test_missing(void) {
  char path[512], err[512];
  snprintf(path, sizeof path, "%s/new/sub/config.json", dir);
  DAW_CONFIG c;
  DAW_TEST_ASSERT(daw_config_load(&c, path) == 1 && !c.error[0],
                  "a missing file reads as an empty config");
  DAW_TEST_ASSERT(daw_config_number(&c, "autosave", 60) == 60 &&
                      !daw_config_has(&c, "autosave"),
                  "its keys read their fallbacks");
  DAW_TEST_ASSERT(daw_config_set_number(&c, "autosave", 120, err, sizeof err),
                  "a key set makes the file and its folders (%s)", err);
  DAW_TEST_ASSERT(daw_config_number(&c, "autosave", 60) == 120,
                  "the new value reads back");
  daw_config_free(&c);
  DAW_CONFIG d;
  daw_config_load(&d, path);
  DAW_TEST_ASSERT(daw_config_number(&d, "autosave", 60) == 120,
                  "... and from the file, loaded again");
  daw_config_free(&d);
}

static void test_in_place(void) {
  char path[512], bak[600], err[512];
  snprintf(path, sizeof path, "%s/config.json", dir);
  snprintf(bak, sizeof bak, "%s.bak", path);
  const char *const text = "{\n"
                           "  // my projects\n"
                           "  \"projects\": \"~/Songs\",\n"
                           "  \"autosave\": 30, /* half a minute */\n"
                           "  \"look\": {\"base\": \"win95\"},\n"
                           "}\n";
  put(path, text);
  DAW_CONFIG c;
  DAW_TEST_ASSERT(daw_config_load(&c, path) == 1, "a config with comments "
                                                  "and a trailing comma loads");
  DAW_TEST_ASSERT(!strcmp(daw_config_str(&c, "projects", ""), "~/Songs") &&
                      daw_config_number(&c, "autosave", 60) == 30,
                  "its keys read");
  DAW_TEST_ASSERT(daw_config_set_number(&c, "autosave", 90, err, sizeof err),
                  "a number set (%s)", err);
  const char *now = slurp(path);
  DAW_TEST_ASSERT(now && strstr(now, "\"autosave\": 90, /* half a minute */") &&
                      strstr(now, "// my projects") &&
                      strstr(now, "\"look\": {\"base\": \"win95\"}"),
                  "only its bytes changed: the comments and the other keys "
                  "kept");
  DAW_TEST_ASSERT(slurp(bak) && !strcmp(slurp(bak), text),
                  "the old file kept as .bak");
  DAW_TEST_ASSERT(
      daw_config_set_bool(&c, "desktop_scaling", 0, err, sizeof err) &&
          !daw_config_bool(&c, "desktop_scaling", 1),
      "a new key added");
  DAW_TEST_ASSERT(daw_config_set(&c, "projects", NULL, err, sizeof err) &&
                      !daw_config_has(&c, "projects"),
                  "a key removed: back to its default");
  now = slurp(path);
  DAW_TEST_ASSERT(now && !strstr(now, "~/Songs") &&
                      strstr(now, "// my "
                                  "projects"),
                  "... its member gone from the file, the comment above "
                  "kept");
  DAW_TEST_ASSERT(daw_config_set_str(&c, "driver", "null", err, sizeof err) &&
                      !strcmp(daw_config_str(&c, "driver", ""), "null"),
                  "a string set");
  const CTUI_JSON none = {.type = CTUI_JSON_ARRAY};
  DAW_TEST_ASSERT(
      daw_config_set_str(&c, "keys.save", "ctrl+w", err, sizeof err) &&
          daw_config_set(&c, "keys.metronome", &none, err, sizeof err) &&
          daw_config_get(&c, "keys") &&
          !strcmp(ctui_json_str(
                      ctui_json_get(daw_config_get(&c, "keys"), "save"), ""),
                  "ctrl+w"),
      "a.b: the member of an object made for it (%s)", err);
  DAW_TEST_ASSERT(daw_config_set(&c, "keys.save", NULL, err, sizeof err) &&
                      !ctui_json_get(daw_config_get(&c, "keys"), "save") &&
                      ctui_json_get(daw_config_get(&c, "keys"), "metronome"),
                  "... removed, its sibling kept");
  daw_config_free(&c);
}

static void test_broken(void) {
  char path[512], err[512];
  snprintf(path, sizeof path, "%s/broken.json", dir);
  const char *const text = "{\"autosave\": 30,,, oops\n";
  put(path, text);
  DAW_CONFIG c;
  DAW_TEST_ASSERT(daw_config_load(&c, path) == 0 && c.error[0],
                  "a broken file says why (%s)", c.error);
  DAW_TEST_ASSERT(daw_config_number(&c, "autosave", 60) == 60,
                  "its keys read as missing");
  DAW_TEST_ASSERT(!daw_config_set_number(&c, "autosave", 15, err, sizeof err) &&
                      strstr(err, "session"),
                  "a change refused for the file: %s", err);
  DAW_TEST_ASSERT(daw_config_number(&c, "autosave", 60) == 15,
                  "... held for the session");
  DAW_TEST_ASSERT(!strcmp(slurp(path), text), "the file never written over");
  daw_config_set(&c, "autosave", NULL, err, sizeof err);
  DAW_TEST_ASSERT(daw_config_number(&c, "autosave", 60) == 60,
                  "a held key removed reads its fallback");
  daw_config_free(&c);
}

int main(void) {
  printf("config\n");
  snprintf(dir, sizeof dir, "/tmp/daw_config_test_%d", (int)getpid());
  daw_os_mkdir(dir, 0755);
  test_missing();
  test_in_place();
  test_broken();
  const char *const left[] = {
      "new/sub/config.json", "new/sub",     "new",
      "config.json.bak",     "config.json", "broken.json"};
  for (size_t i = 0; i < sizeof left / sizeof *left; i++) {
    char path[512];
    snprintf(path, sizeof path, "%s/%s", dir, left[i]);
    remove(path);
  }
  rmdir(dir);
  return daw_test_summary();
}
