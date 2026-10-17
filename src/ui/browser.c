#define _DEFAULT_SOURCE /* strcasecmp, strdup, DT_* */

#include "browser.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "io/audio.h"

static int is_dir(const char *path) {
  struct stat st;
  return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static void clear(DAW_BROWSER *b) {
  for (size_t i = 0; i < b->n; i++) {
    free(b->e[i].name);
  }
  b->n = 0;
}

static int add(DAW_BROWSER *b, const char *name, DAW_BROWSER_KIND kind) {
  if (b->n == b->cap) {
    size_t c = b->cap ? b->cap * 2 : 64;
    DAW_BROWSER_ENTRY *ne = realloc(b->e, c * sizeof(*ne));
    if (!ne) {
      return 0;
    }
    b->e = ne;
    b->cap = c;
  }
  char *d = strdup(name);
  if (!d) {
    return 0;
  }
  b->e[b->n++] = (DAW_BROWSER_ENTRY){d, kind};
  return 1;
}

void daw_browser_init(DAW_BROWSER *b) {
  memset(b, 0, sizeof(*b));
  const char *home = getenv("HOME");
  if (home && home[0]) {
    char music[1024];
    daw_browser_add_place(b, "Home", home);
    snprintf(music, sizeof music, "%s/Music", home);
    daw_browser_add_place(b, "Music", music);
  }
  daw_browser_open(b, "", NULL);
}

void daw_browser_free(DAW_BROWSER *b) {
  clear(b);
  free(b->e);
  b->e = NULL;
  b->cap = 0;
}

int daw_browser_add_place(DAW_BROWSER *b, const char *name, const char *path) {
  if (b->n_places == DAW_BROWSER_PLACES || !is_dir(path)) {
    return 0;
  }
  for (int i = 0; i < b->n_places; i++) {
    if (!strcmp(b->place_path[i], path)) {
      return 1;
    }
  }
  snprintf(b->place_name[b->n_places], sizeof b->place_name[0], "%s", name);
  snprintf(b->place_path[b->n_places], sizeof b->place_path[0], "%s", path);
  b->n_places++;
  if (!b->path[0]) {
    daw_browser_open(b, "", NULL);
  }
  return 1;
}

static int by_kind_name(const void *a, const void *b) {
  const DAW_BROWSER_ENTRY *x = a, *y = b;
  /* "..", then folders, then files */
  int kx = x->kind == DAW_BROWSER_UP ? 0 : x->kind == DAW_BROWSER_DIR ? 1 : 2;
  int ky = y->kind == DAW_BROWSER_UP ? 0 : y->kind == DAW_BROWSER_DIR ? 1 : 2;
  if (kx != ky) {
    return kx - ky;
  }
  int c = strcasecmp(x->name, y->name);
  return c ? c : strcmp(x->name, y->name);
}

static int has_ext(const char *name, const char *ext) {
  size_t n = strlen(name), e = strlen(ext);
  return n > e && !strcasecmp(name + n - e, ext);
}

int daw_browser_open(DAW_BROWSER *b, const char *path, const char *select) {
  if (path[0] && !is_dir(path)) {
    return 0;
  }
  DIR *d = path[0] ? opendir(path) : NULL;
  if (path[0] && !d) {
    return 0;
  }
  clear(b);
  snprintf(b->path, sizeof b->path, "%s", path);
  if (!d) {
    for (int i = 0; i < b->n_places; i++) {
      add(b, b->place_name[i], DAW_BROWSER_PLACE);
    }
  } else {
    add(b, "..", DAW_BROWSER_UP);
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
      if (de->d_name[0] == '.') {
        continue;
      }
      char full[8192];
      snprintf(full, sizeof full, "%s/%s", path, de->d_name);
      if (is_dir(full)) {
        add(b, de->d_name, DAW_BROWSER_DIR);
      } else if (has_ext(de->d_name, ".sfz")) {
        add(b, de->d_name, DAW_BROWSER_SFZ);
      } else if (has_ext(de->d_name, ".json")) {
        add(b, de->d_name, DAW_BROWSER_PRESET);
      } else if (has_ext(de->d_name, ".dawproject")) {
        add(b, de->d_name, DAW_BROWSER_PROJECT);
      } else if (daw_audio_is_audio(de->d_name)) {
        add(b, de->d_name, DAW_BROWSER_AUDIO);
      }
    }
    closedir(d);
    qsort(b->e, b->n, sizeof(*b->e), by_kind_name);
  }
  b->cursor = b->scroll = 0;
  for (size_t i = 0; select && i < b->n; i++) {
    if (!strcmp(b->e[i].name, select)) {
      b->cursor = (int)i;
    }
  }
  return 1;
}

void daw_browser_move(DAW_BROWSER *b, int delta, int rows) {
  int n = (int)b->n;
  int c = b->cursor + delta;
  c = c >= n ? n - 1 : c;
  c = c < 0 ? 0 : c;
  b->cursor = c;
  rows = rows < 1 ? 1 : rows;
  if (b->cursor < b->scroll) {
    b->scroll = b->cursor;
  } else if (b->cursor >= b->scroll + rows) {
    b->scroll = b->cursor - rows + 1;
  }
  int most = n - rows;
  b->scroll = b->scroll > most ? (most > 0 ? most : 0) : b->scroll;
}

int daw_browser_selected(const DAW_BROWSER *b, char *buf, size_t cap) {
  if (cap) {
    buf[0] = '\0';
  }
  if (!b->n) {
    return -1;
  }
  const DAW_BROWSER_ENTRY *e = &b->e[b->cursor];
  if (e->kind == DAW_BROWSER_PLACE) {
    int i = b->cursor;
    snprintf(buf, cap, "%s", i < b->n_places ? b->place_path[i] : "");
  } else if (e->kind != DAW_BROWSER_UP) {
    snprintf(buf, cap, "%s/%s", b->path, e->name);
  }
  return (int)e->kind;
}

void daw_browser_up(DAW_BROWSER *b) {
  if (!b->path[0]) {
    return;
  }
  /* a place's own folder: back to the places, on it */
  for (int i = 0; i < b->n_places; i++) {
    if (!strcmp(b->path, b->place_path[i])) {
      char name[64];
      snprintf(name, sizeof name, "%s", b->place_name[i]);
      daw_browser_open(b, "", name);
      return;
    }
  }
  char parent[4096], from[1024];
  snprintf(parent, sizeof parent, "%s", b->path);
  char *slash = strrchr(parent, '/');
  if (!slash) {
    daw_browser_open(b, "", NULL);
    return;
  }
  snprintf(from, sizeof from, "%s", slash + 1);
  if (slash == parent) {
    slash[1] = '\0'; /* the root */
  } else {
    *slash = '\0';
  }
  if (!daw_browser_open(b, parent, from)) {
    daw_browser_open(b, "", NULL);
  }
}

int daw_browser_enter(DAW_BROWSER *b, char *buf, size_t cap) {
  int kind = daw_browser_selected(b, buf, cap);
  switch (kind) {
  case DAW_BROWSER_UP:
    daw_browser_up(b);
    return 1;
  case DAW_BROWSER_PLACE:
  case DAW_BROWSER_DIR: {
    char path[4096];
    snprintf(path, sizeof path, "%s", buf);
    return daw_browser_open(b, path, NULL) ? 1 : -1;
  }
  case DAW_BROWSER_AUDIO:
  case DAW_BROWSER_SFZ:
  case DAW_BROWSER_PRESET:
  case DAW_BROWSER_PROJECT:
    return 0;
  default:
    return -1;
  }
}
