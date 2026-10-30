#define _DEFAULT_SOURCE /* strcasecmp, strdup, DT_* */

#include "browser.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "import/flp/flp.h"
#include "import/project.h"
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

static int add_id(DAW_BROWSER *b, const char *name, DAW_BROWSER_KIND kind,
                  const char *id) {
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
  b->e[b->n++] = (DAW_BROWSER_ENTRY){d, kind, id, 0, 0};
  return 1;
}

static int add(DAW_BROWSER *b, const char *name, DAW_BROWSER_KIND kind) {
  return add_id(b, name, kind, NULL);
}

static int virtual_path(const char *path) {
  return !strncmp(path, DAW_BROWSER_PLUGINS, strlen(DAW_BROWSER_PLUGINS));
}

const char *daw_browser_inside(const char *path, size_t *dir_len) {
  const char *last = NULL;
  for (const char *p = strstr(path, DAW_BROWSER_INSIDE); p;
       p = strstr(p + 1, DAW_BROWSER_INSIDE)) {
    last = p;
  }
  if (last && dir_len) {
    *dir_len = (size_t)(last - path);
  }
  return last ? last + strlen(DAW_BROWSER_INSIDE) : NULL;
}

/* inside a project: what's at its AT, from its outline */
static int list_inside(DAW_BROWSER *b, const char *path) {
  size_t dl = 0;
  const char *at = daw_browser_inside(path, &dl);
  if (!at) {
    return 0;
  }
  char dir[4096], err[256];
  snprintf(dir, sizeof dir, "%.*s", (int)dl, path);
  DAW_OUTLINE_ITEM *it;
  size_t n;
  if (!daw_project_outline(dir, at, &it, &n, err, sizeof err)) {
    return 0;
  }
  clear(b);
  snprintf(b->path, sizeof b->path, "%s", path);
  add(b, "..", DAW_BROWSER_UP);
  for (size_t i = 0; i < n; i++) {
    static const DAW_BROWSER_KIND KIND[] = {
        [DAW_OUTLINE_TRACK] = DAW_BROWSER_TRACK,
        [DAW_OUTLINE_GROUP] = DAW_BROWSER_TRACK,
        [DAW_OUTLINE_RETURN] = DAW_BROWSER_TRACK,
        [DAW_OUTLINE_MASTER] = DAW_BROWSER_CHAIN,
        [DAW_OUTLINE_DEVICE] = DAW_BROWSER_DEVICE,
        [DAW_OUTLINE_RACK] = DAW_BROWSER_RACK,
        [DAW_OUTLINE_CHAIN] = DAW_BROWSER_CHAIN};
    if (add(b, it[i].name, KIND[it[i].kind])) {
      b->e[b->n - 1].index = it[i].index;
      b->e[b->n - 1].depth = it[i].depth;
    }
  }
  daw_project_outline_free(it, n);
  b->cursor = b->scroll = 0;
  return 1;
}

static int in_project(DAW_BROWSER_KIND k) {
  return k == DAW_BROWSER_TRACK || k == DAW_BROWSER_DEVICE ||
         k == DAW_BROWSER_RACK || k == DAW_BROWSER_CHAIN;
}

/* a vendor as a folder's name: a slash in it isn't one */
static void vendor_name(const char *v, char *out, size_t cap) {
  snprintf(out, cap, "%s", v && v[0] ? v : "Unknown");
  for (char *c = out; *c; c++) {
    *c = *c == '/' ? '-' : *c;
  }
}

/* the Plugins place's lists: the kinds, a kind's vendors, a vendor's
 * plugins */
static void list_plugins(DAW_BROWSER *b, const char *rest) {
  static const char *const KINDS[] = {"Instruments", "Effects"};
  char kind[4096] = "", vendor[4096] = "";
  const char *slash = strchr(rest, '/');
  if (slash) {
    snprintf(kind, sizeof kind, "%.*s", (int)(slash - rest), rest);
    snprintf(vendor, sizeof vendor, "%s", slash + 1);
  } else {
    snprintf(kind, sizeof kind, "%s", rest);
  }
  int inst = !strcmp(kind, KINDS[0]);
  for (size_t i = 0; i < b->n_plugins; i++) {
    const DAW_BROWSER_PLUGIN_INFO *p = &b->plugins[i];
    char v[256];
    vendor_name(p->vendor, v, sizeof v);
    if (!kind[0]) {
      const char *k = KINDS[p->instrument ? 0 : 1];
      int seen = 0;
      for (size_t j = 0; j < b->n; j++) {
        seen |= !strcmp(b->e[j].name, k);
      }
      if (!seen) {
        add(b, k, DAW_BROWSER_DIR);
      }
    } else if (!p->instrument != !inst) {
      continue;
    } else if (!vendor[0]) {
      int seen = 0;
      for (size_t j = 0; j < b->n; j++) {
        seen |= !strcmp(b->e[j].name, v);
      }
      if (!seen) {
        add(b, v, DAW_BROWSER_DIR);
      }
    } else if (!strcmp(v, vendor)) {
      add_id(b, p->name, DAW_BROWSER_PLUGIN, p->id);
    }
  }
}

void daw_browser_set_plugins(DAW_BROWSER *b,
                             const DAW_BROWSER_PLUGIN_INFO *plugins, size_t n) {
  b->plugins = plugins;
  b->n_plugins = n;
  if (virtual_path(b->path)) {
    char path[4096], at[256] = "";
    snprintf(path, sizeof path, "%s", b->path);
    if (b->n && b->cursor < (int)b->n) {
      snprintf(at, sizeof at, "%s", b->e[b->cursor].name);
    }
    daw_browser_open(b, path, at);
  }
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
  if (b->n_places == DAW_BROWSER_PLACES ||
      (!is_dir(path) && strcmp(path, DAW_BROWSER_PLUGINS) != 0)) {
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
  int kx = x->kind == DAW_BROWSER_UP                                   ? 0
           : x->kind == DAW_BROWSER_DIR || x->kind == DAW_BROWSER_SONG ? 1
                                                                       : 2;
  int ky = y->kind == DAW_BROWSER_UP                                   ? 0
           : y->kind == DAW_BROWSER_DIR || y->kind == DAW_BROWSER_SONG ? 1
                                                                       : 2;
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
  if (virtual_path(path)) {
    char p[4096];
    snprintf(p, sizeof p, "%s", path); /* path may be b->path */
    clear(b);
    snprintf(b->path, sizeof b->path, "%s", p);
    add(b, "..", DAW_BROWSER_UP);
    list_plugins(b, p + strlen(DAW_BROWSER_PLUGINS));
    qsort(b->e, b->n, sizeof(*b->e), by_kind_name);
    b->cursor = b->scroll = 0;
    for (size_t i = 0; select && i < b->n; i++) {
      if (!strcmp(b->e[i].name, select)) {
        b->cursor = (int)i;
      }
    }
    return 1;
  }
  if (daw_browser_inside(path, NULL)) {
    char p[4096];
    snprintf(p, sizeof p, "%s", path); /* path may be b->path */
    if (!list_inside(b, p)) {
      return 0;
    }
    for (size_t i = 0; select && i < b->n; i++) {
      if (!strcmp(b->e[i].name, select)) {
        b->cursor = (int)i;
      }
    }
    return 1;
  }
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
      char dir[4096];
      if (is_dir(full) && daw_project_is(full, dir, sizeof dir)) {
        add(b, de->d_name, DAW_BROWSER_SONG);
      } else if (is_dir(full)) {
        add(b, de->d_name, DAW_BROWSER_DIR);
      } else if (has_ext(de->d_name, ".sfz")) {
        add(b, de->d_name, DAW_BROWSER_SFZ);
      } else if (has_ext(de->d_name, ".json")) {
        add(b, de->d_name, DAW_BROWSER_PRESET);
      } else if (has_ext(de->d_name, ".dawproject") ||
                 has_ext(de->d_name, ".flp") ||
                 (has_ext(de->d_name, ".zip") && daw_flp_is(full))) {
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
  } else if (in_project(e->kind)) {
    const char *at = daw_browser_inside(b->path, NULL);
    char idx[32];
    snprintf(idx, sizeof idx, "%d", e->index);
    snprintf(buf, cap, "%s%s%s", b->path, at && at[0] ? "/" : "",
             e->index < 0 ? "m" : idx);
  } else if (e->kind == DAW_BROWSER_SONG) {
    snprintf(buf, cap, "%s/%s" DAW_BROWSER_INSIDE, b->path, e->name);
  } else if (e->kind != DAW_BROWSER_UP) {
    /* the Plugins place's top joins without a slash: "vst3:Effects" */
    const size_t n = strlen(b->path);
    snprintf(buf, cap, "%s%s%s", b->path, n && b->path[n - 1] == ':' ? "" : "/",
             e->name);
  }
  return (int)e->kind;
}

void daw_browser_up(DAW_BROWSER *b) {
  if (!b->path[0]) {
    return;
  }
  size_t dl;
  const char *at = daw_browser_inside(b->path, &dl);
  if (at) {
    char parent[4096];
    if (!at[0]) { /* the project's tracks: its folder's, on the project */
      snprintf(parent, sizeof parent, "%.*s", (int)dl, b->path);
      char *slash = strrchr(parent, '/');
      char from[4096];
      snprintf(from, sizeof from, "%s", slash ? slash + 1 : parent);
      if (slash) {
        slash == parent ? (void)(slash[1] = '\0') : (void)(*slash = '\0');
      }
      if (!daw_browser_open(b, parent, from)) {
        daw_browser_open(b, "", NULL);
      }
      return;
    }
    /* a step out, the cursor on the index it came from */
    snprintf(parent, sizeof parent, "%s", b->path);
    char *in = parent + (at - b->path); /* its AT */
    char *cut = strrchr(in, '/');
    const char *last = cut ? cut + 1 : in;
    const int from = !strcmp(last, "m") ? -1 : atoi(last);
    *(cut ? cut : in) = '\0';
    if (daw_browser_open(b, parent, NULL)) {
      for (size_t i = 0; i < b->n; i++) {
        if (in_project(b->e[i].kind) && b->e[i].index == from) {
          b->cursor = (int)i;
        }
      }
    }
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
  if (!slash && virtual_path(parent)) {
    /* "vst3:Effects" up: the Plugins place's top */
    char *colon = strchr(parent, ':');
    snprintf(from, sizeof from, "%s", colon + 1);
    colon[1] = '\0';
    daw_browser_open(b, parent, from);
    return;
  }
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
  case DAW_BROWSER_SONG:
  case DAW_BROWSER_CHAIN:
  case DAW_BROWSER_DIR: {
    char path[4096];
    snprintf(path, sizeof path, "%s", buf);
    return daw_browser_open(b, path, NULL) ? 1 : -1;
  }
  case DAW_BROWSER_AUDIO:
  case DAW_BROWSER_SFZ:
  case DAW_BROWSER_PRESET:
  case DAW_BROWSER_PROJECT:
  case DAW_BROWSER_PLUGIN:
  case DAW_BROWSER_TRACK:
  case DAW_BROWSER_DEVICE:
  case DAW_BROWSER_RACK:
    return 0;
  default:
    return -1;
  }
}

int daw_browser_into(DAW_BROWSER *b) {
  char path[4096];
  switch (daw_browser_selected(b, path, sizeof path)) {
  case DAW_BROWSER_PLACE:
  case DAW_BROWSER_DIR:
  case DAW_BROWSER_SONG:
  case DAW_BROWSER_CHAIN:
  case DAW_BROWSER_TRACK:
  case DAW_BROWSER_RACK:
    return daw_browser_open(b, path, NULL);
  default:
    return 0;
  }
}
