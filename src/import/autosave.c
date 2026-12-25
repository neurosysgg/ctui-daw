#include "autosave.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "engine/hash.h"
#include "files.h"
#include "os/os.h"
#include "project.h"
#include "project_internal.h"

int daw_autosave_path(const char *dir, char *out, size_t cap) {
  char state[4000];
  char root[4096];
  char key[32] = "untitled";

  if (!daw_os_folder(DAW_OS_STATE, state, sizeof state)) {
    return 0;
  }

  snprintf(root, sizeof root, "%s/ctui-daw/autosave", state);
  if (dir && *dir) {
    char *real = daw_os_realpath(dir);
    const uint64_t hash = daw_fnv_str(DAW_FNV_BASIS, real ? real : dir);

    free(real);
    snprintf(key, sizeof key, "%016llx", (unsigned long long)hash);
  }

  const int written = snprintf(out, cap, "%s/%s.json", root, key);
  return written > 0 && (size_t)written < cap;
}

int daw_autosave_write(const DAW_PROJECT *project, const char *path, char *err,
                       size_t errlen) {
  char folder[4096];
  snprintf(folder, sizeof folder, "%s", path);
  char *slash = strrchr(folder, '/');

  if (slash) {
    *slash = '\0';
  }

  if (!daw_file_mkdirs(folder)) {
    snprintf(err, errlen, "%s: %s", folder, strerror(errno));
    return 0;
  }

  char *text = daw_project_text(project, NULL, err, errlen);
  if (!text) {
    return 0;
  }

  if (strlen(text) > MAX_AUTOSAVE) {
    snprintf(err, errlen, "too big to read back");
    free(text);
    return 0;
  }

  const int ok = daw_file_put(path, text, err, errlen);
  free(text);
  return ok;
}

/* path newer than dir's project.json (or there's none to compare) */
static int newer(const char *path, const char *dir, struct stat *info) {
  char saved[4200];
  struct timespec ta;
  struct timespec tb;

  if (stat(path, info) || daw_os_mtime(path, &ta)) {
    return 0;
  }

  if (dir && *dir) {
    snprintf(saved, sizeof saved, "%s/%s", dir, FILE_NAME);
    if (!daw_os_mtime(saved, &tb) &&
        (tb.tv_sec > ta.tv_sec ||
         (tb.tv_sec == ta.tv_sec && tb.tv_nsec >= ta.tv_nsec))) {
      return 0; /* saved since: what's there is older */
    }
  }

  return 1;
}

int daw_autosave_pending(const char *dir, char *out, size_t cap, time_t *when) {
  char path[4096];
  struct stat file_info;

  if (!daw_autosave_path(dir, path, sizeof path)) {
    return 0;
  }

  const size_t count = strlen(path) - strlen(".json");
  const int len = snprintf(out, cap, "%.*s.old.json", (int)count, path);

  if (len <= 0 || (size_t)len >= cap) {
    return 0;
  }

  if (newer(path, dir, &file_info) ? daw_os_rename(path, out)
                                   : !newer(out, dir, &file_info)) {
    return 0; /* else: one moved aside before and never answered */
  }

  *when = file_info.st_mtime;
  return 1;
}

void daw_autosave_keep(const char *path) {
  char kept[4200];
  const size_t len = strlen(path) - strlen(".json");

  snprintf(kept, sizeof kept, "%.*s.kept.json", (int)len, path);
  daw_os_rename(path, kept);
}

void daw_autosave_answered(const char *old) {
  char kept[4200];
  const size_t len = strlen(old) - strlen(".old.json");

  snprintf(kept, sizeof kept, "%.*s.kept.json", (int)len, old);
  daw_os_rename(old, kept);
}

DAW_PROJECT *daw_autosave_load(const char *file, uint64_t head, char *err,
                               size_t errlen, char *warn, size_t warnlen) {
  char *text = daw_file_text(file, MAX_AUTOSAVE, "an autosave", err, errlen);
  if (!text) {
    return NULL;
  }

  /* no folder: its paths are as the session had them */
  DAW_PROJECT *project =
      daw_project_parse(text, NULL, head, err, errlen, warn, warnlen);
  free(text);
  return project;
}
