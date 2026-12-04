#define _POSIX_C_SOURCE 200809L

#include "projects.h"

#include "import/pack.h"

#include "os/os.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

/* how deep a group's projects are counted */
#define GROUP_DEPTH 4

void daw_projects_root(const char *configured, char *out, size_t cap) {
  const char *home = daw_os_home();
  if (configured && configured[0]) {
    if (configured[0] == '~' && home) {
      snprintf(out, cap, "%s%s", home, configured + 1);
    } else {
      snprintf(out, cap, "%s", configured);
    }
  } else {
    snprintf(out, cap, "%s/Music/ctui-daw", home ? home : ".");
  }
  size_t n = strlen(out);
  while (n > 1 && out[n - 1] == '/') {
    out[--n] = '\0';
  }
}

static int is_project(const char *dir, struct stat *json) {
  char f[8400];
  snprintf(f, sizeof f, "%s/project.json", dir);
  return stat(f, json) == 0 && S_ISREG(json->st_mode);
}

/* a folder's files' bytes, its subfolders' too */
static uint64_t bytes_of(const char *dir, int depth) {
  DAW_OS_DIR *d = daw_os_opendir(dir);
  if (!d) {
    return 0;
  }
  uint64_t sum = 0;
  const DAW_OS_DIRENT *de;
  while ((de = daw_os_readdir(d)) != NULL) {
    if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) {
      continue;
    }
    char full[8200];
    snprintf(full, sizeof full, "%s/%s", dir, de->d_name);
    struct stat s;
    if (daw_os_lstat(full, &s) != 0) {
      continue;
    }
    if (S_ISDIR(s.st_mode) && depth < 8) {
      sum += bytes_of(full, depth + 1);
    } else if (S_ISREG(s.st_mode)) {
      sum += (uint64_t)s.st_size;
    }
  }
  daw_os_closedir(d);
  return sum;
}

/* the projects under a folder (folders and lone packages), its newest
 * one's time into *newest */
static size_t projects_in(const char *dir, int depth, int64_t *newest) {
  DAW_OS_DIR *d = daw_os_opendir(dir);
  if (!d) {
    return 0;
  }
  size_t n = 0;
  const DAW_OS_DIRENT *de;
  while ((de = daw_os_readdir(d)) != NULL) {
    if (de->d_name[0] == '.') {
      continue;
    }
    char full[8200];
    snprintf(full, sizeof full, "%s/%s", dir, de->d_name);
    struct stat s, json;
    if (stat(full, &s) != 0) {
      continue;
    }
    if (S_ISDIR(s.st_mode)) {
      if (is_project(full, &json)) {
        n++;
        if (json.st_mtime > *newest) {
          *newest = json.st_mtime;
        }
      } else if (depth < GROUP_DEPTH) {
        n += projects_in(full, depth + 1, newest);
      }
    } else if (S_ISREG(s.st_mode) && daw_pack_is(de->d_name)) {
      char beside[8200];
      if (daw_pack_beside(full, beside, sizeof beside) &&
          !is_project(beside, &json)) {
        n++;
        if (s.st_mtime > *newest) {
          *newest = s.st_mtime;
        }
      }
    }
  }
  daw_os_closedir(d);
  return n;
}

static int sort_by;

static int by_order(const void *a, const void *b) {
  const DAW_PROJ_ENTRY *x = a, *y = b;
  const int gx = x->kind == DAW_PROJ_GROUP, gy = y->kind == DAW_PROJ_GROUP;
  if (gx != gy) {
    return gy - gx;
  }
  if (sort_by == DAW_PROJ_BY_DATE && x->mtime != y->mtime) {
    return x->mtime < y->mtime ? 1 : -1;
  }
  return strcasecmp(x->name, y->name);
}

static int add(DAW_PROJECTS *l, const DAW_PROJ_ENTRY *e) {
  DAW_PROJ_ENTRY *m = realloc(l->e, (l->n + 1) * sizeof *l->e);
  if (!m) {
    return 0;
  }
  l->e = m;
  l->e[l->n++] = *e;
  return 1;
}

static void cursor_on(DAW_PROJECTS *l, const char *select) {
  l->cursor = l->scroll = 0;
  for (size_t i = 0; select && l->e && i < l->n; i++) {
    if (!strcmp(l->e[i].name, select)) {
      l->cursor = (int)i;
    }
  }
}

int daw_projects_open(DAW_PROJECTS *l, const char *root, const char *path,
                      const char *select) {
  free(l->e);
  l->e = NULL;
  l->n = 0;
  if (root != l->root) {
    snprintf(l->root, sizeof l->root, "%s", root);
  }
  if (path != l->path) {
    snprintf(l->path, sizeof l->path, "%s", path);
  }
  DAW_OS_DIR *d = daw_os_opendir(l->path);
  if (!d) {
    l->cursor = l->scroll = 0;
    return 0;
  }
  const DAW_OS_DIRENT *de;
  while ((de = daw_os_readdir(d)) != NULL) {
    if (de->d_name[0] == '.') {
      continue;
    }
    DAW_PROJ_ENTRY *e = calloc(1, sizeof *e);
    if (!e) {
      break;
    }
    snprintf(e->name, sizeof e->name, "%s", de->d_name);
    if (snprintf(e->path, sizeof e->path, "%.3800s/%s", l->path, de->d_name) >=
        (int)sizeof e->path) {
      free(e);
      continue; /* too long a path to open */
    }
    struct stat s, json;
    int keep = 0;
    if (stat(e->path, &s) != 0) {
      ; /* gone, or a broken link */
    } else if (S_ISDIR(s.st_mode) && is_project(e->path, &json)) {
      e->kind = DAW_PROJ_FOLDER;
      e->mtime = json.st_mtime;
      e->bytes = bytes_of(e->path, 0);
      char err[256], pkg[4200];
      e->has_info = daw_project_peek(e->path, &e->info, err, sizeof err);
      snprintf(pkg, sizeof pkg, "%s.tar.gz", e->path);
      struct stat ps;
      if (stat(pkg, &ps) == 0) {
        e->packed = 1;
        e->stale = json.st_mtime > ps.st_mtime;
      }
      keep = 1;
    } else if (S_ISDIR(s.st_mode)) {
      e->kind = DAW_PROJ_GROUP;
      e->inside = projects_in(e->path, 1, &e->mtime);
      keep = e->inside > 0;
    } else if (S_ISREG(s.st_mode) && daw_pack_is(de->d_name)) {
      char beside[4200];
      keep = daw_pack_beside(e->path, beside, sizeof beside) &&
             !is_project(beside, &json);
      e->kind = DAW_PROJ_PACKAGE;
      e->mtime = s.st_mtime;
      e->bytes = (uint64_t)s.st_size;
      daw_pack_beside(de->d_name, e->name, sizeof e->name); /* its name */
    }
    if (keep && !add(l, e)) {
      free(e);
      break;
    }
    free(e);
  }
  daw_os_closedir(d);
  sort_by = l->sort;
  if (l->e && l->n) {
    qsort(l->e, l->n, sizeof *l->e, by_order);
  }
  cursor_on(l, select);
  return 1;
}

void daw_projects_free(DAW_PROJECTS *l) {
  free(l->e);
  l->e = NULL;
  l->n = 0;
}

void daw_projects_refresh(DAW_PROJECTS *l) {
  char name[256] = "";
  const DAW_PROJ_ENTRY *e = daw_projects_selected(l);
  if (e) {
    snprintf(name, sizeof name, "%s", e->name);
  }
  const int scroll = l->scroll;
  daw_projects_open(l, l->root, l->path, name[0] ? name : NULL);
  l->scroll = scroll < l->cursor ? scroll : l->cursor;
}

void daw_projects_sort(DAW_PROJECTS *l, int sort) {
  char name[256] = "";
  const DAW_PROJ_ENTRY *e = daw_projects_selected(l);
  if (e) {
    snprintf(name, sizeof name, "%s", e->name);
  }
  l->sort = sort;
  sort_by = sort;
  if (l->e && l->n) {
    qsort(l->e, l->n, sizeof *l->e, by_order);
  }
  cursor_on(l, name[0] ? name : NULL);
}

void daw_projects_move(DAW_PROJECTS *l, int delta, int rows) {
  if (!l->n) {
    return;
  }
  long c = (long)l->cursor + delta;
  c = c < 0 ? 0 : c >= (long)l->n ? (long)l->n - 1 : c;
  l->cursor = (int)c;
  rows = rows < 1 ? 1 : rows;
  if (l->cursor < l->scroll) {
    l->scroll = l->cursor;
  } else if (l->cursor >= l->scroll + rows) {
    l->scroll = l->cursor - rows + 1;
  }
}

const DAW_PROJ_ENTRY *daw_projects_selected(const DAW_PROJECTS *l) {
  return l->n && l->cursor >= 0 && (size_t)l->cursor < l->n ? &l->e[l->cursor]
                                                            : NULL;
}

int daw_projects_enter(DAW_PROJECTS *l) {
  const DAW_PROJ_ENTRY *e = daw_projects_selected(l);
  if (!e || e->kind != DAW_PROJ_GROUP) {
    return 0;
  }
  char path[4096];
  snprintf(path, sizeof path, "%s", e->path);
  daw_projects_open(l, l->root, path, NULL);
  return 1;
}

int daw_projects_up(DAW_PROJECTS *l) {
  if (!strcmp(l->path, l->root)) {
    return 0;
  }
  char path[4096], name[256];
  snprintf(path, sizeof path, "%s", l->path);
  char *slash = strrchr(path, '/');
  if (!slash) {
    return 0;
  }
  snprintf(name, sizeof name, "%s", slash + 1);
  *slash = '\0';
  daw_projects_open(l, l->root, path, name);
  return 1;
}
