#define _GNU_SOURCE

#include "vst3_bundle.h"

#include "wine.h"

#include "os/os.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <sys/utsname.h>
#endif

/* the bundle's directory for this machine: VST3's "x86_64-linux",
 * "aarch64-linux", ...; Windows' "x86_64-win" */
#ifdef _WIN32
#define MODULE_EXT ".vst3"
#define PATH_SEPS ";"
static void arch_dir(char *out, size_t cap) {
  snprintf(out, cap, "x86_64-win");
}
#else
#define MODULE_EXT ".so"
#define PATH_SEPS ":"
static void arch_dir(char *out, size_t cap) {
  struct utsname utsname;
  const char *machine = uname(&utsname) == 0 ? utsname.machine : "x86_64";

  if (machine[0] == 'i' && strcmp(machine + 2, "86") == 0) {
    machine = "i386";
  }

  snprintf(out, cap, "%s-linux", machine);
}
#endif

static int ends_with(const char *text, size_t len, const char *tail) {
  size_t text_len = strlen(tail);
#ifdef _WIN32
  return len > text_len && strncasecmp(text + len - text_len, tail, text_len) ==
                               0; /* as its files */
#else
  return len > text_len && strncmp(text + len - text_len, tail, text_len) == 0;
#endif
}

int daw_vst3_bundle_so(const char *path, char *out, size_t cap) {
  struct stat file_info;
  if (stat(path, &file_info) != 0) {
    return 0;
  }

  if (!S_ISDIR(file_info.st_mode)) {
    /* a bare module: this machine's, not a Windows one (wine.h's) */
    return !daw_wine_module(path, NULL, 0) &&
           snprintf(out, cap, "%s", path) < (int)cap;
  }

  char arch[80];
  char dir[4096];

  arch_dir(arch, sizeof arch);
  if (snprintf(dir, sizeof dir, "%s/Contents/%s", path, arch) >=
      (int)sizeof dir) {
    return 0;
  }

  /* NAME.so (Windows: NAME.vst3) for NAME.vst3, as the SDK's module loader
   * looks */
  size_t text_len = strlen(path);
  while (text_len > 1 && path[text_len - 1] == '/') {
    text_len--;
  }

  size_t b = text_len;
  while (b && path[b - 1] != '/') {
    b--;
  }

  size_t len = text_len - b - (ends_with(path, text_len, ".vst3") ? 5 : 0);
  if (snprintf(out, cap, "%s/%.*s" MODULE_EXT, dir, (int)len, path + b) <
          (int)cap &&
      stat(out, &file_info) == 0 && S_ISREG(file_info.st_mode)) {
    return 1;
  }

  /* else the only module there (a bundle renamed) */
  DAW_OS_DIR *folder = daw_os_opendir(dir);
  int found = 0;
  const DAW_OS_DIRENT *entry;

  while (folder && (entry = daw_os_readdir(folder))) {
    if (ends_with(entry->d_name, strlen(entry->d_name), MODULE_EXT)) {
      found++;
      if (snprintf(out, cap, "%s/%s", dir, entry->d_name) >= (int)cap) {
        found = 2;
      }
    }
  }

  if (folder) {
    daw_os_closedir(folder);
  }

  return found == 1;
}

typedef struct {
  char **s;
  size_t n, cap;
} LIST;

static void add(LIST *list, const char *text) {
  if (list->n + 2 > list->cap) {
    size_t cap = list->cap ? list->cap * 2 : 8;
    char **paths = realloc(list->s, cap * sizeof(*paths));

    if (!paths) {
      return;
    }

    list->s = paths;
    list->cap = cap;
  }

  char *copy = strdup(text);
  if (copy) {
    list->s[list->n++] = copy;
    list->s[list->n] = NULL;
  }
}

static char **done(LIST *list) {
  if (!list->s) {
    list->s = calloc(1, sizeof(*list->s));
  }

  return list->s;
}

/* a wine prefix's VST3 folder, when one is set (wine.h) */
static void wine_dir(LIST *list) {
  char path_buf[4096];
  if (daw_wine_vst3_dir(path_buf, sizeof path_buf)) {
    add(list, path_buf);
  }
}

char **daw_vst3_search_paths(void) {
  LIST list = {0};
  const char *env = getenv("VST3_PATH");

  if (env) {
    char *copy = strdup(env);
    char *save = NULL;

    for (char *part = copy ? strtok_r(copy, PATH_SEPS, &save) : NULL; part;
         part = strtok_r(NULL, PATH_SEPS, &save)) {
      add(&list, part);
    }

    free(copy);
    wine_dir(&list);
    return done(&list);
  }
#ifdef _WIN32
  /* the SDK's two: the user's own, the machine's */
  static const char *const DIRS[][2] = {
      {"LOCALAPPDATA", "/Programs/Common/VST3"},
      {"COMMONPROGRAMFILES", "/VST3"}};
  for (size_t i = 0; i < sizeof DIRS / sizeof *DIRS; i++) {
    const char *base = getenv(DIRS[i][0]);
    char p[4096];

    if (base && *base &&
        snprintf(p, sizeof p, "%s%s", base, DIRS[i][1]) < (int)sizeof p) {
      for (char *c = p; *c; c++) {
        *c = *c == '\\' ? '/' : *c;
      }

      add(&list, p);
    }
  }
#else
  const char *home = daw_os_home();
  if (home && *home) {
    char path_buf[4096];
    snprintf(path_buf, sizeof path_buf, "%s/.vst3", home);
    add(&list, path_buf);
  }

  add(&list, "/usr/lib/vst3");
  add(&list, "/usr/local/lib/vst3");
#endif
  wine_dir(&list);

  return done(&list);
}

/* depth: vendor folders nest, a few levels at most */
static void find_in(LIST *list, const char *dir, int depth) {
  DAW_OS_DIR *folder = daw_os_opendir(dir);
  const DAW_OS_DIRENT *entry;

  while (folder && (entry = daw_os_readdir(folder))) {
    if (entry->d_name[0] == '.') {
      continue;
    }

    char path_buf[4096];
    if (snprintf(path_buf, sizeof path_buf, "%s/%s", dir, entry->d_name) >=
        (int)sizeof path_buf) {
      continue;
    }

    struct stat file_info;
    if (stat(path_buf, &file_info) != 0) {
      continue;
    }

    if (ends_with(entry->d_name, strlen(entry->d_name), ".vst3")) {
      add(list, path_buf); /* a bundle (a folder) or a bare module */
    }

    else if (S_ISDIR(file_info.st_mode) && depth < 4) {
      find_in(list, path_buf, depth + 1);
    }
  }

  if (folder) {
    daw_os_closedir(folder);
  }
}

static int by_name(const void *a, const void *b) {
  return strcmp(*(char *const *)a, *(char *const *)b);
}

char **daw_vst3_find(const char *const *dirs) {
  LIST list = {0};
  for (size_t i = 0; dirs && dirs[i]; i++) {
    find_in(&list, dirs[i], 0);
  }

  if (list.n) {
    qsort(list.s, list.n, sizeof(*list.s), by_name);
  }

  return done(&list);
}

void daw_vst3_list_free(char **list) {
  for (size_t i = 0; list && list[i]; i++) {
    free(list[i]);
  }

  free(list);
}
