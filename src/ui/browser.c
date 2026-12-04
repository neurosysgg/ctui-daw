#define _GNU_SOURCE /* strcasestr, strcasecmp, strdup, DT_* */

#include "browser.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "import/files.h"
#include "import/flp/flp.h"
#include "import/project.h"
#include "import/smf/smf.h"
#include "io/audio.h"
#include "os/os.h"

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
  return !strncmp(path, DAW_BROWSER_PLUGINS, strlen(DAW_BROWSER_PLUGINS)) ||
         !strncmp(path, DAW_BROWSER_LIBRARY, strlen(DAW_BROWSER_LIBRARY));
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
  static const char *const KINDS[] = {"Instruments", "Effects", "MIDI Effects"};
  char kind[4096] = "", vendor[4096] = "";
  const char *slash = strchr(rest, '/');
  if (slash) {
    snprintf(kind, sizeof kind, "%.*s", (int)(slash - rest), rest);
    snprintf(vendor, sizeof vendor, "%s", slash + 1);
  } else {
    snprintf(kind, sizeof kind, "%s", rest);
  }
  const int want = !strcmp(kind, KINDS[0])   ? 0
                   : !strcmp(kind, KINDS[2]) ? 2
                                             : 1;
  for (size_t i = 0; i < b->n_plugins; i++) {
    const DAW_BROWSER_PLUGIN_INFO *p = &b->plugins[i];
    char v[256];
    vendor_name(p->vendor, v, sizeof v);
    if (!kind[0]) {
      const char *k = KINDS[p->instrument ? 0 : p->midi ? 2 : 1];
      int seen = 0;
      for (size_t j = 0; j < b->n; j++) {
        seen |= !strcmp(b->e[j].name, k);
      }
      if (!seen) {
        add(b, k, DAW_BROWSER_DIR);
      }
    } else if ((p->instrument ? 0 : p->midi ? 2 : 1) != want) {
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

static const char *const LIB_KINDS[] = {
    [DAW_LIB_TRACK] = "Tracks",
    [DAW_LIB_RACK] = "Racks",
    [DAW_LIB_RUN] = "Runs",
    [DAW_LIB_DEVICE] = "Devices",
};

/* the kind named at the start of rest ("Racks", "Racks/12"), -1 none */
static int library_kind(const char *rest) {
  for (int k = 0; k < DAW_LIB_KINDS; k++) {
    const size_t n = strlen(LIB_KINDS[k]);
    if (!strncmp(rest, LIB_KINDS[k], n) &&
        (rest[n] == '\0' || rest[n] == '/')) {
      return k;
    }
  }
  return -1;
}

/* the candidate a path's "/12" is */
static const DAW_LIB_CANDIDATE *library_at(const DAW_BROWSER *b,
                                           const char *rest) {
  const char *slash = strchr(rest, '/');
  const size_t i = slash        ? (size_t)atol(slash + 1)
                   : b->library ? b->library->n
                                : 0;
  return b->library && i < b->library->n ? &b->library->c[i] : NULL;
}

static const char *base_of(const char *path) {
  const char *s = strrchr(path, '/');
  return s ? s + 1 : path;
}

static void list_library(DAW_BROWSER *b, const char *rest) {
  const DAW_LIBRARY *l = b->library;
  if (!l) {
    add(b, "r scans the projects", DAW_BROWSER_NOTE);
    return;
  }
  const int kind = library_kind(rest);
  if (kind < 0) {
    static const DAW_LIB_KIND ORDER[] = {DAW_LIB_TRACK, DAW_LIB_RACK,
                                         DAW_LIB_RUN, DAW_LIB_DEVICE};
    for (size_t k = 0; k < DAW_LIB_KINDS; k++) {
      add(b, LIB_KINDS[ORDER[k]], DAW_BROWSER_DIR);
    }
    return;
  }
  const DAW_LIB_CANDIDATE *in = library_at(b, rest);
  char line[512];
  if (in) {
    for (size_t i = 0; i < in->n_uses; i++) {
      snprintf(line, sizeof line, "%s · %s", base_of(in->uses[i].dir),
               in->uses[i].name);
      add(b, line, DAW_BROWSER_USE);
      b->e[b->n - 1].index = (int)i;
    }
    return;
  }
  for (size_t i = 0; l->c && i < l->n; i++) {
    const DAW_LIB_CANDIDATE *c = &l->c[i];
    if ((int)c->kind == kind) {
      /* its songs first: names get cut */
      snprintf(line, sizeof line, "%zu %s%s%s", c->n_projects, c->name,
               c->type ? " · " : "", c->type ? c->type : "");
      add(b, line, DAW_BROWSER_CANDIDATE);
      b->e[b->n - 1].index = (int)i;
    }
  }
}

void daw_browser_set_library(DAW_BROWSER *b, const DAW_LIBRARY *l) {
  b->library = l;
  if (!strncmp(b->path, DAW_BROWSER_LIBRARY, strlen(DAW_BROWSER_LIBRARY))) {
    /* the list again: what it was on may be gone */
    char path[4096];
    snprintf(path, sizeof path, "%s",
             strchr(b->path, '/') ? DAW_BROWSER_LIBRARY : b->path);
    daw_browser_open(b, path, NULL);
  }
}

const DAW_LIB_CANDIDATE *daw_browser_candidate(const DAW_BROWSER *b) {
  if (!b->n || !b->library) {
    return NULL;
  }
  const DAW_BROWSER_ENTRY *e = &b->e[b->cursor];
  if (e->kind == DAW_BROWSER_CANDIDATE) {
    return &b->library->c[e->index];
  }
  return e->kind == DAW_BROWSER_USE
             ? library_at(b, b->path + strlen(DAW_BROWSER_LIBRARY))
             : NULL;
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
  const char *home = daw_os_home();
  if (home && home[0]) {
    char music[1024];
    daw_browser_add_place(b, "Home", home);
    snprintf(music, sizeof music, "%s/Music", home);
    daw_browser_add_place(b, "Music", music);
  }
  daw_browser_open(b, "", NULL);
}

void daw_browser_free(DAW_BROWSER *b) {
  daw_browser_index_free(b->index);
  b->index = NULL;
  clear(b);
  free(b->e);
  b->e = NULL;
  b->cap = 0;
}

int daw_browser_add_place(DAW_BROWSER *b, const char *name, const char *path) {
  if (b->n_places == DAW_BROWSER_PLACES ||
      (!is_dir(path) && strcmp(path, DAW_BROWSER_PLUGINS) != 0 &&
       strcmp(path, DAW_BROWSER_LIBRARY) != 0)) {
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

static int file_kind(const char *name) {
  return daw_file_has_ext(name, ".sfz")    ? DAW_BROWSER_SFZ
         : daw_file_has_ext(name, ".json") ? DAW_BROWSER_PRESET
         : daw_file_has_ext(name, ".syx")  ? DAW_BROWSER_SYSEX
         : daw_smf_is(name)                ? DAW_BROWSER_MIDI
         : daw_file_has_ext(name, ".dawproject") ||
                 daw_file_has_ext(name, ".flp")
             ? DAW_BROWSER_PROJECT
         : daw_audio_is_audio(name) ? DAW_BROWSER_AUDIO
                                    : -1;
}

void daw_browser_index_free(DAW_BROWSER_INDEX *x) {
  if (!x) {
    return;
  }
  for (size_t i = 0; i < x->n; i++) {
    free(x->path[i]);
  }
  free(x->path);
  free(x->kind);
  free(x);
}

typedef struct {
  DAW_BROWSER_INDEX *x;
  size_t cap;
  const _Atomic int *cancelled;
} WALK;

static int walk_add(WALK *w, const char *name, int kind) {
  DAW_BROWSER_INDEX *x = w->x;
  if (x->n == w->cap) {
    const size_t c = w->cap ? w->cap * 2 : 1024;
    char **p = realloc(x->path, c * sizeof *p);
    if (p) {
      x->path = p;
    }
    uint8_t *k = realloc(x->kind, c);
    if (k) {
      x->kind = k;
    }
    if (!p || !k) {
      return 0;
    }
    w->cap = c;
  }
  char *d = strdup(name);
  if (!d) {
    return 0;
  }
  x->path[x->n] = d;
  x->kind[x->n++] = (uint8_t)kind;
  return 1;
}

/* folder's files; each named from `from` bytes into its whole path */
static void walk(WALK *w, const char *folder, size_t from, int depth) {
  DAW_OS_DIR *d = depth < 16 ? daw_os_opendir(folder) : NULL;
  const DAW_OS_DIRENT *de;
  while (d && (de = daw_os_readdir(d)) != NULL &&
         w->x->n < DAW_BROWSER_INDEX_MAX &&
         !(w->cancelled && atomic_load(w->cancelled))) {
    char full[4096];
    if (de->d_name[0] == '.' || snprintf(full, sizeof full, "%s/%s", folder,
                                         de->d_name) >= (int)sizeof full) {
      continue;
    }
    struct stat st;
    if (daw_os_lstat(full, &st)) {
      continue;
    }
    if (S_ISDIR(st.st_mode)) {
      char dir[4096];
      if (!daw_project_is(full, dir, sizeof dir)) {
        walk(w, full, from, depth + 1);
      }
    } else {
      const int kind = file_kind(de->d_name);
      if (kind >= 0 && !walk_add(w, full + from, kind)) {
        break;
      }
    }
  }
  if (d) {
    daw_os_closedir(d);
  }
}

DAW_BROWSER_INDEX *daw_browser_index(const char *const *roots, size_t n,
                                     const _Atomic int *cancelled) {
  WALK w = {calloc(1, sizeof *w.x), 0, cancelled};
  for (size_t i = 0; w.x && i < n; i++) {
    walk(&w, roots[i], n == 1 ? strlen(roots[i]) + 1 : 0, 0);
  }
  return w.x;
}

int daw_browser_search_begin(DAW_BROWSER *b) {
  if (virtual_path(b->path) || daw_browser_inside(b->path, NULL)) {
    return 0;
  }
  daw_browser_index_free(b->index);
  b->index = NULL;
  b->searching = 1;
  b->query[0] = '\0';
  return 1;
}

void daw_browser_search_index(DAW_BROWSER *b, DAW_BROWSER_INDEX *x) {
  if (!b->searching) {
    daw_browser_index_free(x);
    return;
  }
  daw_browser_index_free(b->index);
  b->index = x;
  char q[sizeof b->query];
  snprintf(q, sizeof q, "%s", b->query);
  daw_browser_search(b, q);
}

/* every word of words in name, any case */
static int matches(const char *name, const char *words) {
  char w[128];
  for (const char *p = words; *p;) {
    while (*p == ' ') {
      p++;
    }
    size_t n = 0;
    while (p[n] && p[n] != ' ' && n + 1 < sizeof w) {
      w[n] = p[n];
      n++;
    }
    w[n] = '\0';
    if (n && !daw_os_strcasestr(name, w)) {
      return 0;
    }
    p += n;
  }
  return 1;
}

void daw_browser_search(DAW_BROWSER *b, const char *query) {
  snprintf(b->query, sizeof b->query, "%s", query);
  if (!b->index) {
    return;
  }
  clear(b);
  for (size_t i = 0; i < b->index->n && b->n < DAW_BROWSER_RESULTS; i++) {
    if (matches(b->index->path[i], query)) {
      add(b, b->index->path[i], (DAW_BROWSER_KIND)b->index->kind[i]);
    }
  }
  qsort(b->e, b->n, sizeof(*b->e), by_kind_name);
  b->cursor = b->scroll = 0;
}

void daw_browser_search_end(DAW_BROWSER *b) {
  char path[4096];
  snprintf(path, sizeof path, "%s", b->path);
  daw_browser_open(b, path, NULL);
}

int daw_browser_open(DAW_BROWSER *b, const char *path, const char *select) {
  daw_browser_index_free(b->index);
  b->index = NULL;
  b->searching = 0;
  b->query[0] = '\0';
  if (virtual_path(path)) {
    char p[4096];
    snprintf(p, sizeof p, "%s", path); /* path may be b->path */
    clear(b);
    snprintf(b->path, sizeof b->path, "%s", p);
    add(b, "..", DAW_BROWSER_UP);
    if (!strncmp(p, DAW_BROWSER_LIBRARY, strlen(DAW_BROWSER_LIBRARY))) {
      list_library(b, p + strlen(DAW_BROWSER_LIBRARY)); /* in its ranking */
    } else {
      list_plugins(b, p + strlen(DAW_BROWSER_PLUGINS));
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
  DAW_OS_DIR *d = path[0] ? daw_os_opendir(path) : NULL;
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
    const DAW_OS_DIRENT *de;
    while ((de = daw_os_readdir(d)) != NULL) {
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
      } else if (daw_file_has_ext(de->d_name, ".sfz")) {
        add(b, de->d_name, DAW_BROWSER_SFZ);
      } else if (daw_file_has_ext(de->d_name, ".json")) {
        add(b, de->d_name, DAW_BROWSER_PRESET);
      } else if (daw_file_has_ext(de->d_name, ".syx")) {
        add(b, de->d_name, DAW_BROWSER_SYSEX);
      } else if (daw_smf_is(de->d_name)) {
        add(b, de->d_name, DAW_BROWSER_MIDI);
      } else if (daw_file_has_ext(de->d_name, ".dawproject") ||
                 daw_file_has_ext(de->d_name, ".flp") ||
                 (daw_file_has_ext(de->d_name, ".zip") && daw_flp_is(full))) {
        add(b, de->d_name, DAW_BROWSER_PROJECT);
      } else if (daw_audio_is_audio(de->d_name)) {
        add(b, de->d_name, DAW_BROWSER_AUDIO);
      }
    }
    daw_os_closedir(d);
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
  } else if (e->kind == DAW_BROWSER_CANDIDATE || e->kind == DAW_BROWSER_USE) {
    /* where it is: Enter brings it as from the project */
    const DAW_LIB_CANDIDATE *cand = daw_browser_candidate(b);
    const DAW_LIB_USE *u =
        cand ? &cand->uses[e->kind == DAW_BROWSER_USE ? e->index : 0] : NULL;
    if (u) {
      snprintf(buf, cap, "%s" DAW_BROWSER_INSIDE "%s", u->dir, u->at);
    }
  } else if (e->kind == DAW_BROWSER_NOTE) {
    return (int)e->kind;
  } else if (e->name[0] == '/') {
    snprintf(buf, cap, "%s", e->name); /* a search over the places */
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
  if (slash &&
      !strncmp(parent, DAW_BROWSER_LIBRARY, strlen(DAW_BROWSER_LIBRARY))) {
    /* a candidate's uses: back onto it */
    const int from_i = atoi(slash + 1);
    *slash = '\0';
    daw_browser_open(b, parent, NULL);
    for (size_t i = 0; i < b->n; i++) {
      if (b->e[i].kind == DAW_BROWSER_CANDIDATE && b->e[i].index == from_i) {
        b->cursor = (int)i;
      }
    }
    return;
  }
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
  case DAW_BROWSER_CANDIDATE:
  case DAW_BROWSER_USE:
  case DAW_BROWSER_SYSEX:
  case DAW_BROWSER_MIDI:
    return 0;
  default:
    return -1;
  }
}

int daw_browser_into(DAW_BROWSER *b) {
  char path[4096];
  const int kind = daw_browser_selected(b, path, sizeof path);
  if (kind == DAW_BROWSER_CANDIDATE) {
    snprintf(path, sizeof path, "%.4000s/%d", b->path, b->e[b->cursor].index);
    return daw_browser_open(b, path, NULL);
  }
  switch (kind) {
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
