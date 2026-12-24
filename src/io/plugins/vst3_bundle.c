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
  struct utsname u;
  const char *m = uname(&u) == 0 ? u.machine : "x86_64";
  if (m[0] == 'i' && strcmp(m + 2, "86") == 0) {
    m = "i386";
  }
  snprintf(out, cap, "%s-linux", m);
}
#endif

static int ends_with(const char *s, size_t n, const char *tail) {
  size_t t = strlen(tail);
#ifdef _WIN32
  return n > t && strncasecmp(s + n - t, tail, t) == 0; /* as its files */
#else
  return n > t && strncmp(s + n - t, tail, t) == 0;
#endif
}

int daw_vst3_bundle_so(const char *path, char *out, size_t cap) {
  struct stat st;
  if (stat(path, &st) != 0) {
    return 0;
  }
  if (!S_ISDIR(st.st_mode)) {
    /* a bare module: this machine's, not a Windows one (wine.h's) */
    return !daw_wine_module(path, NULL, 0) &&
           snprintf(out, cap, "%s", path) < (int)cap;
  }
  char arch[80], dir[4096];
  arch_dir(arch, sizeof arch);
  if (snprintf(dir, sizeof dir, "%s/Contents/%s", path, arch) >=
      (int)sizeof dir) {
    return 0;
  }
  /* NAME.so (Windows: NAME.vst3) for NAME.vst3, as the SDK's module loader
   * looks */
  size_t n = strlen(path);
  while (n > 1 && path[n - 1] == '/') {
    n--;
  }
  size_t b = n;
  while (b && path[b - 1] != '/') {
    b--;
  }
  size_t len = n - b - (ends_with(path, n, ".vst3") ? 5 : 0);
  if (snprintf(out, cap, "%s/%.*s" MODULE_EXT, dir, (int)len, path + b) <
          (int)cap &&
      stat(out, &st) == 0 && S_ISREG(st.st_mode)) {
    return 1;
  }
  /* else the only module there (a bundle renamed) */
  DAW_OS_DIR *d = daw_os_opendir(dir);
  int found = 0;
  const DAW_OS_DIRENT *e;
  while (d && (e = daw_os_readdir(d))) {
    if (ends_with(e->d_name, strlen(e->d_name), MODULE_EXT)) {
      found++;
      if (snprintf(out, cap, "%s/%s", dir, e->d_name) >= (int)cap) {
        found = 2;
      }
    }
  }
  if (d) {
    daw_os_closedir(d);
  }
  return found == 1;
}

typedef struct {
  char **s;
  size_t n, cap;
} LIST;

static void add(LIST *l, const char *s) {
  if (l->n + 2 > l->cap) {
    size_t cap = l->cap ? l->cap * 2 : 8;
    char **p = realloc(l->s, cap * sizeof(*p));
    if (!p) {
      return;
    }
    l->s = p;
    l->cap = cap;
  }
  char *d = strdup(s);
  if (d) {
    l->s[l->n++] = d;
    l->s[l->n] = NULL;
  }
}

static char **done(LIST *l) {
  if (!l->s) {
    l->s = calloc(1, sizeof(*l->s));
  }
  return l->s;
}

/* a wine prefix's VST3 folder, when one is set (wine.h) */
static void wine_dir(LIST *l) {
  char p[4096];
  if (daw_wine_vst3_dir(p, sizeof p)) {
    add(l, p);
  }
}

char **daw_vst3_search_paths(void) {
  LIST l = {0};
  const char *env = getenv("VST3_PATH");
  if (env) {
    char *copy = strdup(env), *save = NULL;
    for (char *p = copy ? strtok_r(copy, PATH_SEPS, &save) : NULL; p;
         p = strtok_r(NULL, PATH_SEPS, &save)) {
      add(&l, p);
    }
    free(copy);
    wine_dir(&l);
    return done(&l);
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
      add(&l, p);
    }
  }
#else
  const char *home = daw_os_home();
  if (home && *home) {
    char p[4096];
    snprintf(p, sizeof p, "%s/.vst3", home);
    add(&l, p);
  }
  add(&l, "/usr/lib/vst3");
  add(&l, "/usr/local/lib/vst3");
#endif
  wine_dir(&l);
  return done(&l);
}

/* depth: vendor folders nest, a few levels at most */
static void find_in(LIST *l, const char *dir, int depth) {
  DAW_OS_DIR *d = daw_os_opendir(dir);
  const DAW_OS_DIRENT *e;
  while (d && (e = daw_os_readdir(d))) {
    if (e->d_name[0] == '.') {
      continue;
    }
    char p[4096];
    if (snprintf(p, sizeof p, "%s/%s", dir, e->d_name) >= (int)sizeof p) {
      continue;
    }
    struct stat st;
    if (stat(p, &st) != 0) {
      continue;
    }
    if (ends_with(e->d_name, strlen(e->d_name), ".vst3")) {
      add(l, p); /* a bundle (a folder) or a bare module */
    } else if (S_ISDIR(st.st_mode) && depth < 4) {
      find_in(l, p, depth + 1);
    }
  }
  if (d) {
    daw_os_closedir(d);
  }
}

static int by_name(const void *a, const void *b) {
  return strcmp(*(char *const *)a, *(char *const *)b);
}

char **daw_vst3_find(const char *const *dirs) {
  LIST l = {0};
  for (size_t i = 0; dirs && dirs[i]; i++) {
    find_in(&l, dirs[i], 0);
  }
  if (l.n) {
    qsort(l.s, l.n, sizeof(*l.s), by_name);
  }
  return done(&l);
}

void daw_vst3_list_free(char **list) {
  for (size_t i = 0; list && list[i]; i++) {
    free(list[i]);
  }
  free(list);
}
