/* Recent projects (ui/recent.h): newest first, one entry a path (an open
 * again moves it up), at most DAW_RECENT_MAX (the oldest dropped); the
 * text read back the same; a broken or missing file an empty list; entries
 * without a path skipped; the file under XDG_STATE_HOME, written by
 * daw_recent_note (its folder made) and added to by a second; a folder
 * without a project marked missing. */

#define _POSIX_C_SOURCE 200809L

#include <stdlib.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/model.h"
#include "import/project.h"
#include "os/os.h"
#include "ui/recent.h"

static void test_list(void) {
  DAW_RECENT recent = {0};
  daw_recent_add(&recent, "/a/one", "one", 10);
  daw_recent_add(&recent, "/a/two", "two", 20);
  daw_recent_add(&recent, "/a/one", "one", 30);
  DAW_TEST_ASSERT(recent.n == 2 && !strcmp(recent.e[0].path, "/a/one") &&
                      recent.e[0].when == 30 &&
                      !strcmp(recent.e[1].name, "two"),
                  "opened again: first, once");

  for (int i = 0; i < DAW_RECENT_MAX + 5; i++) {
    char path_buf[32];
    snprintf(path_buf, sizeof path_buf, "/b/%d", i);
    daw_recent_add(&recent, path_buf, path_buf + 3, 100 + i);
  }

  char last[32];
  snprintf(last, sizeof last, "/b/%d", DAW_RECENT_MAX + 4);
  DAW_TEST_ASSERT(recent.n == DAW_RECENT_MAX &&
                      !strcmp(recent.e[0].path, last) &&
                      !strcmp(recent.e[DAW_RECENT_MAX - 1].path, "/b/5"),
                  "past the most: the oldest dropped");
  daw_recent_drop(&recent, 0);
  daw_recent_drop(&recent, recent.n - 1);
  daw_recent_drop(&recent, 99);
  DAW_TEST_ASSERT(recent.n == DAW_RECENT_MAX - 2 &&
                      !strcmp(recent.e[recent.n - 1].path, "/b/6"),
                  "dropped: the first, the last; one past the end ignored");
}

static void test_text(void) {
  DAW_RECENT recent = {0};
  DAW_RECENT back;

  daw_recent_add(&recent, "/x/plain", "plain", 1798000000);
  daw_recent_add(&recent, "/x/quote \"and\" \\ é", "quote \"and\" \\ é", 5);
  char *text = daw_recent_text(&recent);

  DAW_TEST_ASSERT(text && daw_recent_parse(&back, text) && back.n == 2 &&
                      !strcmp(back.e[0].path, recent.e[0].path) &&
                      !strcmp(back.e[0].name, recent.e[0].name) &&
                      back.e[1].when == 1798000000,
                  "the text read back the same: %s", text ? text : "(null)");
  free(text);
  DAW_RECENT none = {0};

  text = daw_recent_text(&none);
  DAW_TEST_ASSERT(text && daw_recent_parse(&back, text) && back.n == 0,
                  "none: an empty list (%s)", text ? text : "(null)");
  free(text);
  DAW_TEST_ASSERT(!daw_recent_parse(&back, "{\"recent\": [") && back.n == 0,
                  "broken: refused, empty");
  DAW_TEST_ASSERT(daw_recent_parse(&back, "// mine\n{\"recent\": [{\"name\": "
                                          "\"no path\"}, {\"path\": "
                                          "\"/y/song\"},]}") &&
                      back.n == 1 && !strcmp(back.e[0].name, "song") &&
                      back.e[0].when == 0,
                  "no path skipped; a name from the path");
}

static void test_file(void) {
  char base[256];
  char file[512];
  char song[600];

  snprintf(base, sizeof base, "/tmp/daw_recent_test_%d", (int)getpid());
  setenv("XDG_STATE_HOME", base, 1);
  DAW_TEST_ASSERT(daw_recent_file(file, sizeof file) &&
                      !strcmp(file + strlen(base), "/ctui-daw/recent.json"),
                  "under XDG_STATE_HOME: %s", file);
  DAW_RECENT recent;
  daw_recent_load(&recent, file);
  DAW_TEST_ASSERT(recent.n == 0, "no file: none");
  char err[512] = "";

  snprintf(song, sizeof song, "%s/song", base);
  DAW_TEST_ASSERT(daw_recent_note(song, "song", 7, err, sizeof err),
                  "noted, the folder made (%s)", err);
  DAW_TEST_ASSERT(
      daw_recent_note("/nowhere/at all", "at all", 8, err, sizeof err),
      "a second noted (%s)", err);
  daw_recent_load(&recent, file);
  DAW_TEST_ASSERT(recent.n == 2 && !strcmp(recent.e[0].name, "at all") &&
                      !strcmp(recent.e[1].path, song),
                  "both in the file, the newest first");
  DAW_PROJECT *project = daw_project_new(48000);

  DAW_TEST_ASSERT(project && daw_project_save(project, song, err, sizeof err),
                  "a project saved (%s)", err);
  daw_project_free(project);
  daw_recent_check(&recent);
  DAW_TEST_ASSERT(recent.e[0].missing && !recent.e[1].missing,
                  "missing: the folder without a project");
  daw_test_rm_rf(base);
  unsetenv("XDG_STATE_HOME");
}

int main(void) {
  printf("recent\n");
  test_list();
  test_text();
  test_file();

  return daw_test_summary();
}
