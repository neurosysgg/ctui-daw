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
    }

    else {
      snprintf(out, cap, "%s", configured);
    }
  }

  else {
    snprintf(out, cap, "%s/Music/ctui-daw", home ? home : ".");
  }

  size_t len = strlen(out);
  while (len > 1 && out[len - 1] == '/') {
    out[--len] = '\0';
  }
}

static int is_project(const char *dir, struct stat *json) {
  char path[8400];
  snprintf(path, sizeof path, "%s/project.json", dir);
  return stat(path, json) == 0 && S_ISREG(json->st_mode);
}

/* a folder's files' bytes, its subfolders' too */
static uint64_t bytes_of(const char *dir, int depth) {
  DAW_OS_DIR *folder = daw_os_opendir(dir);
  if (!folder) {
    return 0;
  }

  uint64_t sum = 0;
  const DAW_OS_DIRENT *entry;

  while ((entry = daw_os_readdir(folder)) != NULL) {
    if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) {
      continue;
    }

    char full[8200];
    snprintf(full, sizeof full, "%s/%s", dir, entry->d_name);
    struct stat file_info;

    if (daw_os_lstat(full, &file_info) != 0) {
      continue;
    }

    if (S_ISDIR(file_info.st_mode) && depth < 8) {
      sum += bytes_of(full, depth + 1);
    }

    else if (S_ISREG(file_info.st_mode)) {
      sum += (uint64_t)file_info.st_size;
    }
  }

  daw_os_closedir(folder);
  return sum;
}

/* the projects under a folder (folders and lone packages), its newest
 * one's time into *newest */
static size_t projects_in(const char *dir, int depth, int64_t *newest) {
  DAW_OS_DIR *folder = daw_os_opendir(dir);
  if (!folder) {
    return 0;
  }

  size_t count = 0;
  const DAW_OS_DIRENT *entry;

  while ((entry = daw_os_readdir(folder)) != NULL) {
    if (entry->d_name[0] == '.') {
      continue;
    }

    char full[8200];
    snprintf(full, sizeof full, "%s/%s", dir, entry->d_name);
    struct stat file_info;
    struct stat json;

    if (stat(full, &file_info) != 0) {
      continue;
    }

    if (S_ISDIR(file_info.st_mode)) {
      if (is_project(full, &json)) {
        count++;
        if (json.st_mtime > *newest) {
          *newest = json.st_mtime;
        }
      }

      else if (depth < GROUP_DEPTH) {
        count += projects_in(full, depth + 1, newest);
      }
    }

    else if (S_ISREG(file_info.st_mode) && daw_pack_is(entry->d_name)) {
      char beside[8200];
      if (daw_pack_beside(full, beside, sizeof beside) &&
          !is_project(beside, &json)) {
        count++;
        if (file_info.st_mtime > *newest) {
          *newest = file_info.st_mtime;
        }
      }
    }
  }

  daw_os_closedir(folder);
  return count;
}

static int sort_by;

static int by_order(const void *a, const void *b) {
  const DAW_PROJ_ENTRY *x = a;
  const DAW_PROJ_ENTRY *y = b;
  const int gx = x->kind == DAW_PROJ_GROUP;
  const int gy = y->kind == DAW_PROJ_GROUP;

  if (gx != gy) {
    return gy - gx;
  }

  if (sort_by == DAW_PROJ_BY_DATE && x->mtime != y->mtime) {
    return x->mtime < y->mtime ? 1 : -1;
  }

  return strcasecmp(x->name, y->name);
}

static int add(DAW_PROJECTS *projects, const DAW_PROJ_ENTRY *entry) {
  DAW_PROJ_ENTRY *grown =
      realloc(projects->e, (projects->n + 1) * sizeof *projects->e);
  if (!grown) {
    return 0;
  }

  projects->e = grown;
  projects->e[projects->n++] = *entry;
  return 1;
}

static void cursor_on(DAW_PROJECTS *projects, const char *select) {
  projects->cursor = projects->scroll = 0;
  for (size_t i = 0; select && projects->e && i < projects->n; i++) {
    if (!strcmp(projects->e[i].name, select)) {
      projects->cursor = (int)i;
    }
  }
}

int daw_projects_open(DAW_PROJECTS *projects, const char *root,
                      const char *path, const char *select) {
  free(projects->e);
  projects->e = NULL;
  projects->n = 0;

  if (root != projects->root) {
    snprintf(projects->root, sizeof projects->root, "%s", root);
  }

  if (path != projects->path) {
    snprintf(projects->path, sizeof projects->path, "%s", path);
  }

  DAW_OS_DIR *folder = daw_os_opendir(projects->path);
  if (!folder) {
    projects->cursor = projects->scroll = 0;
    return 0;
  }

  const DAW_OS_DIRENT *entry;
  while ((entry = daw_os_readdir(folder)) != NULL) {
    if (entry->d_name[0] == '.') {
      continue;
    }

    DAW_PROJ_ENTRY *other_entry = calloc(1, sizeof *other_entry);
    if (!other_entry) {
      break;
    }

    snprintf(other_entry->name, sizeof other_entry->name, "%s", entry->d_name);
    if (snprintf(other_entry->path, sizeof other_entry->path, "%.3800s/%s",
                 projects->path,
                 entry->d_name) >= (int)sizeof other_entry->path) {
      free(other_entry);
      continue; /* too long a path to open */
    }

    struct stat file_info;
    struct stat json;
    int keep = 0;

    if (stat(other_entry->path, &file_info) != 0) {
      ; /* gone, or a broken link */
    }

    else if (S_ISDIR(file_info.st_mode) &&
             is_project(other_entry->path, &json)) {
      other_entry->kind = DAW_PROJ_FOLDER;
      other_entry->mtime = json.st_mtime;
      other_entry->bytes = bytes_of(other_entry->path, 0);
      char err[256];
      char pkg[4200];

      other_entry->has_info = daw_project_peek(
          other_entry->path, &other_entry->info, err, sizeof err);
      snprintf(pkg, sizeof pkg, "%s.tar.gz", other_entry->path);
      struct stat ps;

      if (stat(pkg, &ps) == 0) {
        other_entry->packed = 1;
        other_entry->stale = json.st_mtime > ps.st_mtime;
      }

      keep = 1;
    }

    else if (S_ISDIR(file_info.st_mode)) {
      other_entry->kind = DAW_PROJ_GROUP;
      other_entry->inside =
          projects_in(other_entry->path, 1, &other_entry->mtime);
      keep = other_entry->inside > 0;
    }

    else if (S_ISREG(file_info.st_mode) && daw_pack_is(entry->d_name)) {
      char beside[4200];
      keep = daw_pack_beside(other_entry->path, beside, sizeof beside) &&
             !is_project(beside, &json);
      other_entry->kind = DAW_PROJ_PACKAGE;
      other_entry->mtime = file_info.st_mtime;
      other_entry->bytes = (uint64_t)file_info.st_size;
      daw_pack_beside(entry->d_name, other_entry->name,
                      sizeof other_entry->name); /* its name */
    }

    if (keep && !add(projects, other_entry)) {
      free(other_entry);
      break;
    }

    free(other_entry);
  }

  daw_os_closedir(folder);
  sort_by = projects->sort;

  if (projects->e && projects->n) {
    qsort(projects->e, projects->n, sizeof *projects->e, by_order);
  }

  cursor_on(projects, select);
  return 1;
}

void daw_projects_free(DAW_PROJECTS *projects) {
  free(projects->e);
  projects->e = NULL;
  projects->n = 0;
}

void daw_projects_refresh(DAW_PROJECTS *projects) {
  char name[256] = "";
  const DAW_PROJ_ENTRY *entry = daw_projects_selected(projects);

  if (entry) {
    snprintf(name, sizeof name, "%s", entry->name);
  }

  const int scroll = projects->scroll;
  daw_projects_open(projects, projects->root, projects->path,
                    name[0] ? name : NULL);
  projects->scroll = scroll < projects->cursor ? scroll : projects->cursor;
}

void daw_projects_sort(DAW_PROJECTS *projects, int sort) {
  char name[256] = "";
  const DAW_PROJ_ENTRY *entry = daw_projects_selected(projects);

  if (entry) {
    snprintf(name, sizeof name, "%s", entry->name);
  }

  projects->sort = sort;
  sort_by = sort;

  if (projects->e && projects->n) {
    qsort(projects->e, projects->n, sizeof *projects->e, by_order);
  }

  cursor_on(projects, name[0] ? name : NULL);
}

void daw_projects_move(DAW_PROJECTS *projects, int delta, int rows) {
  if (!projects->n) {
    return;
  }

  long c = (long)projects->cursor + delta;
  c = c < 0 ? 0 : c >= (long)projects->n ? (long)projects->n - 1 : c;
  projects->cursor = (int)c;
  rows = rows < 1 ? 1 : rows;

  if (projects->cursor < projects->scroll) {
    projects->scroll = projects->cursor;
  }

  else if (projects->cursor >= projects->scroll + rows) {
    projects->scroll = projects->cursor - rows + 1;
  }
}

const DAW_PROJ_ENTRY *daw_projects_selected(const DAW_PROJECTS *projects) {
  return projects->n && projects->cursor >= 0 &&
                 (size_t)projects->cursor < projects->n
             ? &projects->e[projects->cursor]
             : NULL;
}

int daw_projects_enter(DAW_PROJECTS *projects) {
  const DAW_PROJ_ENTRY *entry = daw_projects_selected(projects);
  if (!entry || entry->kind != DAW_PROJ_GROUP) {
    return 0;
  }

  char path[4096];
  snprintf(path, sizeof path, "%s", entry->path);
  daw_projects_open(projects, projects->root, path, NULL);

  return 1;
}

int daw_projects_up(DAW_PROJECTS *projects) {
  if (!strcmp(projects->path, projects->root)) {
    return 0;
  }

  char path[4096];
  char name[256];
  snprintf(path, sizeof path, "%s", projects->path);
  char *slash = strrchr(path, '/');

  if (!slash) {
    return 0;
  }

  snprintf(name, sizeof name, "%s", slash + 1);
  *slash = '\0';
  daw_projects_open(projects, projects->root, path, name);

  return 1;
}
