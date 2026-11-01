#define _GNU_SOURCE /* realpath */
#include "autosave.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "files.h"
#include "project.h"
#include "project_internal.h"

int daw_autosave_path(const char *dir, char *out, size_t cap) {
  const char *xdg = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
  char root[4096], key[32] = "untitled";
  if (xdg && *xdg == '/') {
    snprintf(root, sizeof root, "%.4000s/ctui-daw/autosave", xdg);
  } else if (home && *home) {
    snprintf(root, sizeof root, "%.4000s/.local/state/ctui-daw/autosave", home);
  } else {
    return 0;
  }
  if (dir && *dir) {
    char *real = realpath(dir, NULL);
    uint64_t h = 0xcbf29ce484222325ull; /* FNV-1a */
    for (const char *c = real ? real : dir; *c; c++) {
      h = (h ^ (uint8_t)*c) * 0x100000001b3ull;
    }
    free(real);
    snprintf(key, sizeof key, "%016llx", (unsigned long long)h);
  }
  const int n = snprintf(out, cap, "%s/%s.json", root, key);
  return n > 0 && (size_t)n < cap;
}

int daw_autosave_write(const DAW_PROJECT *p, const char *path, char *err,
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
  char *text = daw_project_text(p, NULL, err, errlen);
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
static int newer(const char *path, const char *dir, struct stat *a) {
  char saved[4200];
  struct stat b;
  if (stat(path, a)) {
    return 0;
  }
  if (dir && *dir) {
    snprintf(saved, sizeof saved, "%s/%s", dir, FILE_NAME);
    if (!stat(saved, &b) && (b.st_mtim.tv_sec > a->st_mtim.tv_sec ||
                             (b.st_mtim.tv_sec == a->st_mtim.tv_sec &&
                              b.st_mtim.tv_nsec >= a->st_mtim.tv_nsec))) {
      return 0; /* saved since: what's there is older */
    }
  }
  return 1;
}

int daw_autosave_pending(const char *dir, char *out, size_t cap, time_t *when) {
  char path[4096];
  struct stat a;
  if (!daw_autosave_path(dir, path, sizeof path)) {
    return 0;
  }
  const size_t n = strlen(path) - strlen(".json");
  const int len = snprintf(out, cap, "%.*s.old.json", (int)n, path);
  if (len <= 0 || (size_t)len >= cap) {
    return 0;
  }
  if (newer(path, dir, &a) ? rename(path, out) : !newer(out, dir, &a)) {
    return 0; /* else: one moved aside before and never answered */
  }
  *when = a.st_mtime;
  return 1;
}

void daw_autosave_keep(const char *path) {
  char kept[4200];
  const size_t n = strlen(path) - strlen(".json");
  snprintf(kept, sizeof kept, "%.*s.kept.json", (int)n, path);
  rename(path, kept);
}

void daw_autosave_answered(const char *old) {
  char kept[4200];
  const size_t n = strlen(old) - strlen(".old.json");
  snprintf(kept, sizeof kept, "%.*s.kept.json", (int)n, old);
  rename(old, kept);
}

DAW_PROJECT *daw_autosave_load(const char *file, uint64_t head, char *err,
                               size_t errlen, char *warn, size_t warnlen) {
  char *text = daw_file_text(file, MAX_AUTOSAVE, "an autosave", err, errlen);
  if (!text) {
    return NULL;
  }
  /* no folder: its paths are as the session had them */
  DAW_PROJECT *p =
      daw_project_parse(text, NULL, head, err, errlen, warn, warnlen);
  free(text);
  return p;
}
