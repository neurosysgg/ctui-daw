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
  DAW_OS_DIR *d = daw_os_opendir(dir);
  if (!d) {
    return;
  }
  const DAW_OS_DIRENT *de;
  while ((de = daw_os_readdir(d)) != NULL) {
    if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) {
      continue;
    }
    char full[4400];
    snprintf(full, sizeof full, "%s/%s", dir, de->d_name);
    struct stat s;
    if (!daw_os_lstat(full, &s) && S_ISDIR(s.st_mode)) {
      rm_tree(full);
    } else {
      unlink(full);
    }
  }
  daw_os_closedir(d);
  rmdir(dir);
}

static void stamp(const char *path, time_t t) {
  daw_os_set_mtime(path, (int64_t)t);
}

/* a project of n tracks at bpm saved into root/rel, its project.json at
 * time t */
static void project(const char *rel, int tracks, uint32_t bpm, time_t t) {
  DAW_PROJECT *p = daw_project_new(48000);
  daw_tempo_map_set(&p->tempo, 0, daw_tempo_bpm(bpm * 1000, 48000), 4);
  for (int i = 0; i < tracks; i++) {
    daw_track_add(p, "T", DAW_TRACK_MIDI, -1);
  }
  p->length = 8 * 4 * DAW_PPQN; /* 8 bars */
  char dir[512], err[256], json[600];
  snprintf(dir, sizeof dir, "%s/%s", root, rel);
  daw_project_save(p, dir, err, sizeof err);
  daw_project_free(p);
  snprintf(json, sizeof json, "%s/project.json", dir);
  stamp(json, t);
}

static const DAW_PROJ_ENTRY *named(const DAW_PROJECTS *l, const char *name) {
  for (size_t i = 0; i < l->n; i++) {
    if (!strcmp(l->e[i].name, name)) {
      return &l->e[i];
    }
  }
  return NULL;
}

int main(void) {
  snprintf(root, sizeof root, "/tmp/daw-projects-test-%d", (int)getpid());
  daw_os_mkdir(root, 0755);
  const time_t t = 1790000000;
  project("old", 2, 120, t);
  project("new", 5, 150, t + 100);
  project("EP/inside", 1, 90, t + 50);
  char path[600], err[256];
  snprintf(path, sizeof path, "%s/empty", root);
  daw_os_mkdir(path, 0755); /* no projects: not a group */
  snprintf(path, sizeof path, "%s/Exports", root);
  daw_os_mkdir(path, 0755);
  /* old packed (up to date), new packed then saved again (older) */
  char dir[600], pkg[700];
  snprintf(dir, sizeof dir, "%s/old", root);
  snprintf(pkg, sizeof pkg, "%s/old.tar.gz", root);
  daw_pack_write(dir, pkg, NULL, err, sizeof err);
  stamp(pkg, t + 10);
  snprintf(dir, sizeof dir, "%s/new", root);
  snprintf(pkg, sizeof pkg, "%s/new.tar.gz", root);
  daw_pack_write(dir, pkg, NULL, err, sizeof err);
  stamp(pkg, t + 90);
  /* a package alone: old's, under another name */
  snprintf(dir, sizeof dir, "%s/old", root);
  snprintf(pkg, sizeof pkg, "%s/alone.tgz", root);
  daw_pack_write(dir, pkg, NULL, err, sizeof err);
  stamp(pkg, t + 200);

  DAW_PROJECTS l = {0};
  int ok = daw_projects_open(&l, root, root, NULL);
  DAW_TEST_ASSERT(ok && l.n == 4, "four entries: EP, new, old, alone (%zu)",
                  l.n);
  DAW_TEST_ASSERT(l.n == 4 && l.e[0].kind == DAW_PROJ_GROUP &&
                      !strcmp(l.e[0].name, "EP") && l.e[0].inside == 1,
                  "the group first, one project inside");
  DAW_TEST_ASSERT(l.n == 4 && !strcmp(l.e[1].name, "alone") &&
                      !strcmp(l.e[2].name, "new") &&
                      !strcmp(l.e[3].name, "old"),
                  "then the newest first");
  const DAW_PROJ_ENTRY *e = named(&l, "new");
  DAW_TEST_ASSERT(e && e->kind == DAW_PROJ_FOLDER && e->has_info &&
                      e->info.tracks == 5 && e->info.bpm_milli == 150000 &&
                      e->info.beats == 4,
                  "a project's tracks and tempo read");
  DAW_TEST_ASSERT(e && e->info.seconds > 12.7 && e->info.seconds < 12.9,
                  "its length: 8 bars at 150 (%.2f s)",
                  e ? e->info.seconds : 0);
  DAW_TEST_ASSERT(e && e->packed && e->stale, "saved since packed: older");
  e = named(&l, "old");
  DAW_TEST_ASSERT(e && e->packed && !e->stale && e->mtime == t,
                  "packed after saving: up to date");
  e = named(&l, "alone");
  DAW_TEST_ASSERT(e && e->kind == DAW_PROJ_PACKAGE && e->bytes > 0,
                  "a package alone, named without .tgz");
  DAW_TEST_ASSERT(!named(&l, "empty") && !named(&l, "Exports") &&
                      !named(&l, "old.tar.gz"),
                  "no empty folders, no package beside its folder");

  daw_projects_sort(&l, DAW_PROJ_BY_NAME);
  DAW_TEST_ASSERT(!strcmp(l.e[0].name, "EP") && !strcmp(l.e[1].name, "alone") &&
                      !strcmp(l.e[2].name, "new") &&
                      !strcmp(l.e[3].name, "old"),
                  "by name, the group still first");
  daw_projects_sort(&l, DAW_PROJ_BY_DATE);
  daw_projects_move(&l, 2, 10);
  DAW_TEST_ASSERT(!strcmp(daw_projects_selected(&l)->name, "new"),
                  "the cursor moved");
  daw_projects_refresh(&l);
  DAW_TEST_ASSERT(!strcmp(daw_projects_selected(&l)->name, "new"),
                  "kept on its name through a refresh");
  daw_projects_move(&l, -9, 10);
  DAW_TEST_ASSERT(daw_projects_enter(&l) && l.n == 1 &&
                      !strcmp(l.e[0].name, "inside"),
                  "into the group");
  DAW_TEST_ASSERT(daw_projects_up(&l) && !strcmp(l.path, root) &&
                      !strcmp(daw_projects_selected(&l)->name, "EP"),
                  "out of it, the cursor on it");
  DAW_TEST_ASSERT(!daw_projects_up(&l), "nothing above the root");
  daw_projects_free(&l);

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
