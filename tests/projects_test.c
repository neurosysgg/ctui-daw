/* The Projects view's list (ui/projects.h): a projects folder read --
 * projects' folders with what their project.json says (tempo, length,
 * tracks), groups holding projects (empty folders left out), a package
 * alone, a package beside its folder (up to date or older); sorted by
 * date or name, groups first; a group entered and left; the folder from
 * the config. */

#define _POSIX_C_SOURCE 200809L

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "daw_test.h"
#include "engine/tempo.h"
#include "import/files.h"
#include "import/pack.h"
#include "import/project.h"
#include "os/os.h"
#include "ui/projects.h"

static char root[256];

static void rm_tree(const char *dir) {
  DAW_OS_DIR *folder = daw_os_opendir(dir);
  if (!folder) {
    return;
  }

  const DAW_OS_DIRENT *entry;
  while ((entry = daw_os_readdir(folder)) != NULL) {
    if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) {
      continue;
    }

    char full[4400];
    snprintf(full, sizeof full, "%s/%s", dir, entry->d_name);
    struct stat file_info;

    if (!daw_os_lstat(full, &file_info) && S_ISDIR(file_info.st_mode)) {
      rm_tree(full);
    }

    else {
      unlink(full);
    }
  }

  daw_os_closedir(folder);
  rmdir(dir);
}

static void stamp(const char *path, time_t when) {
  daw_os_set_mtime(path, (int64_t)when);
}

/* a project of n tracks at bpm saved into root/rel, its project.json at
 * time `when` */
static void project(const char *rel, int tracks, uint32_t bpm, time_t when) {
  DAW_PROJECT *project = daw_project_new(48000);
  daw_tempo_map_set(&project->tempo, 0, daw_tempo_bpm(bpm * 1000, 48000), 4);

  for (int i = 0; i < tracks; i++) {
    daw_track_add(project, "T", DAW_TRACK_MIDI, -1);
  }

  project->length = 8 * 4 * DAW_PPQN; /* 8 bars */
  char dir[512];
  char err[256];
  char json[600];

  snprintf(dir, sizeof dir, "%s/%s", root, rel);
  daw_project_save(project, dir, err, sizeof err);
  daw_project_free(project);
  snprintf(json, sizeof json, "%s/project.json", dir);
  stamp(json, when);
}

static const DAW_PROJ_ENTRY *named(const DAW_PROJECTS *projects,
                                   const char *name) {
  for (size_t i = 0; i < projects->n; i++) {
    if (!strcmp(projects->e[i].name, name)) {
      return &projects->e[i];
    }
  }

  return NULL;
}

int main(void) {
  snprintf(root, sizeof root, "/tmp/daw-projects-test-%d", (int)getpid());
  daw_os_mkdir(root, 0755);
  const time_t when = 1790000000;

  project("old", 2, 120, when);
  project("new", 5, 150, when + 100);
  project("EP/inside", 1, 90, when + 50);
  char path[600];
  char err[256];

  snprintf(path, sizeof path, "%s/empty", root);
  daw_os_mkdir(path, 0755); /* no projects: not a group */
  snprintf(path, sizeof path, "%s/Exports", root);
  daw_os_mkdir(path, 0755);
  /* old packed (up to date), new packed then saved again (older) */
  char dir[600];
  char pkg[700];

  snprintf(dir, sizeof dir, "%s/old", root);
  snprintf(pkg, sizeof pkg, "%s/old.tar.gz", root);
  daw_pack_write(dir, pkg, NULL, err, sizeof err);
  stamp(pkg, when + 10);
  snprintf(dir, sizeof dir, "%s/new", root);
  snprintf(pkg, sizeof pkg, "%s/new.tar.gz", root);
  daw_pack_write(dir, pkg, NULL, err, sizeof err);
  stamp(pkg, when + 90);
  /* a package alone: old's, under another name */
  snprintf(dir, sizeof dir, "%s/old", root);
  snprintf(pkg, sizeof pkg, "%s/alone.tgz", root);
  daw_pack_write(dir, pkg, NULL, err, sizeof err);
  stamp(pkg, when + 200);

  DAW_PROJECTS projects = {0};
  int ok = daw_projects_open(&projects, root, root, NULL);

  DAW_TEST_ASSERT(ok && projects.n == 4,
                  "four entries: EP, new, old, alone (%zu)", projects.n);
  DAW_TEST_ASSERT(projects.n == 4 && projects.e[0].kind == DAW_PROJ_GROUP &&
                      !strcmp(projects.e[0].name, "EP") &&
                      projects.e[0].inside == 1,
                  "the group first, one project inside");
  DAW_TEST_ASSERT(projects.n == 4 && !strcmp(projects.e[1].name, "alone") &&
                      !strcmp(projects.e[2].name, "new") &&
                      !strcmp(projects.e[3].name, "old"),
                  "then the newest first");
  const DAW_PROJ_ENTRY *entry = named(&projects, "new");

  DAW_TEST_ASSERT(entry && entry->kind == DAW_PROJ_FOLDER && entry->has_info &&
                      entry->info.tracks == 5 &&
                      entry->info.bpm_milli == 150000 && entry->info.beats == 4,
                  "a project's tracks and tempo read");
  DAW_TEST_ASSERT(
      entry && entry->info.seconds > 12.7 && entry->info.seconds < 12.9,
      "its length: 8 bars at 150 (%.2f s)", entry ? entry->info.seconds : 0);
  DAW_TEST_ASSERT(entry && entry->packed && entry->stale,
                  "saved since packed: older");
  entry = named(&projects, "old");
  DAW_TEST_ASSERT(entry && entry->packed && !entry->stale &&
                      entry->mtime == when,
                  "packed after saving: up to date");
  entry = named(&projects, "alone");
  DAW_TEST_ASSERT(entry && entry->kind == DAW_PROJ_PACKAGE && entry->bytes > 0,
                  "a package alone, named without .tgz");
  DAW_TEST_ASSERT(!named(&projects, "empty") && !named(&projects, "Exports") &&
                      !named(&projects, "old.tar.gz"),
                  "no empty folders, no package beside its folder");

  daw_projects_sort(&projects, DAW_PROJ_BY_NAME);
  DAW_TEST_ASSERT(!strcmp(projects.e[0].name, "EP") &&
                      !strcmp(projects.e[1].name, "alone") &&
                      !strcmp(projects.e[2].name, "new") &&
                      !strcmp(projects.e[3].name, "old"),
                  "by name, the group still first");
  daw_projects_sort(&projects, DAW_PROJ_BY_DATE);
  daw_projects_move(&projects, 2, 10);
  DAW_TEST_ASSERT(!strcmp(daw_projects_selected(&projects)->name, "new"),
                  "the cursor moved");
  daw_projects_refresh(&projects);
  DAW_TEST_ASSERT(!strcmp(daw_projects_selected(&projects)->name, "new"),
                  "kept on its name through a refresh");
  daw_projects_move(&projects, -9, 10);
  DAW_TEST_ASSERT(daw_projects_enter(&projects) && projects.n == 1 &&
                      !strcmp(projects.e[0].name, "inside"),
                  "into the group");
  DAW_TEST_ASSERT(daw_projects_up(&projects) && !strcmp(projects.path, root) &&
                      !strcmp(daw_projects_selected(&projects)->name, "EP"),
                  "out of it, the cursor on it");
  DAW_TEST_ASSERT(!daw_projects_up(&projects), "nothing above the root");
  daw_projects_free(&projects);

  char got[4096];
  setenv("HOME", "/home/someone", 1);
  daw_projects_root(NULL, got, sizeof got);
  DAW_TEST_ASSERT(!strcmp(got, "/home/someone/Music/ctui-daw"),
                  "the default folder (%s)", got);
  daw_projects_root("~/Songs/", got, sizeof got);
  DAW_TEST_ASSERT(!strcmp(got, "/home/someone/Songs"),
                  "the config's, ~ for home (%s)", got);
  rm_tree(root);

  return daw_test_summary();
}
