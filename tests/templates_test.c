/* Templates (ui/templates.h): the folder under XDG_DATA_HOME; the folders
 * there holding a project listed by name (case aside), a folder without
 * one and a hidden one left out; none there, none listed; the names that
 * will do. */

#define _POSIX_C_SOURCE 200809L

#include <stdlib.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/model.h"
#include "import/project.h"
#include "os/os.h"
#include "ui/templates.h"

static void save(const char *dir) {
  char err[512] = "";
  DAW_PROJECT *p = daw_project_new(48000);
  DAW_TEST_ASSERT(p && daw_project_save(p, dir, err, sizeof err),
                  "%s saved (%s)", dir, err);
  daw_project_free(p);
}

static void test_list(void) {
  char base[256], dir[512], path[700];
  snprintf(base, sizeof base, "/tmp/daw_templates_test_%d", (int)getpid());
  setenv("XDG_DATA_HOME", base, 1);
  DAW_TEST_ASSERT(daw_templates_dir(dir, sizeof dir) &&
                      !strcmp(dir + strlen(base), "/ctui-daw/templates"),
                  "under XDG_DATA_HOME: %s", dir);
  DAW_TEMPLATE t[DAW_TEMPLATES];
  DAW_TEST_ASSERT(daw_templates_list(t, DAW_TEMPLATES) == 0, "no folder: none");
  snprintf(path, sizeof path, "%s/techno", dir);
  save(path);
  snprintf(path, sizeof path, "%s/Ambient", dir);
  save(path);
  snprintf(path, sizeof path, "%s/.hidden", dir);
  save(path);
  snprintf(path, sizeof path, "%s/empty", dir);
  daw_os_mkdir(path, 0755);
  const int n = daw_templates_list(t, DAW_TEMPLATES);
  DAW_TEST_ASSERT(n == 2 && !strcmp(t[0].name, "Ambient") &&
                      !strcmp(t[1].name, "techno") &&
                      !strcmp(t[1].path + strlen(dir), "/techno"),
                  "the projects by name, case aside (%d)", n);
  DAW_TEST_ASSERT(daw_templates_list(t, 1) == 1, "at most cap");
  daw_test_rm_rf(base);
  unsetenv("XDG_DATA_HOME");
}

static void test_names(void) {
  DAW_TEST_ASSERT(daw_templates_name_ok("Techno 140") &&
                      daw_templates_name_ok("a.b"),
                  "names that will do");
  char big[300];
  memset(big, 'x', sizeof big - 1);
  big[sizeof big - 1] = '\0';
  DAW_TEST_ASSERT(!daw_templates_name_ok("") && !daw_templates_name_ok("a/b") &&
                      !daw_templates_name_ok(".x") &&
                      !daw_templates_name_ok("..") &&
                      !daw_templates_name_ok(big),
                  "empty, a slash, a dot first, too long: refused");
}

int main(void) {
  printf("templates\n");
  test_list();
  test_names();
  return daw_test_summary();
}
