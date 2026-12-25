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
  struct stat file_info;
  return stat(path, &file_info) == 0 && S_ISDIR(file_info.st_mode);
}

static void clear(DAW_BROWSER *browser) {
  for (size_t i = 0; i < browser->n; i++) {
    free(browser->e[i].name);
  }

  browser->n = 0;
}

static int add_id(DAW_BROWSER *browser, const char *name, DAW_BROWSER_KIND kind,
                  const char *id) {
  if (browser->n == browser->cap) {
    size_t new_cap = browser->cap ? browser->cap * 2 : 64;
    DAW_BROWSER_ENTRY *grown = realloc(browser->e, new_cap * sizeof(*grown));

    if (!grown) {
      return 0;
    }

    browser->e = grown;
    browser->cap = new_cap;
  }

  char *copy = strdup(name);
  if (!copy) {
    return 0;
  }

  browser->e[browser->n++] = (DAW_BROWSER_ENTRY){copy, kind, id, 0, 0};
  return 1;
}

static int add(DAW_BROWSER *browser, const char *name, DAW_BROWSER_KIND kind) {
  return add_id(browser, name, kind, NULL);
}

static int virtual_path(const char *path) {
  return !strncmp(path, DAW_BROWSER_PLUGINS, strlen(DAW_BROWSER_PLUGINS)) ||
         !strncmp(path, DAW_BROWSER_LIBRARY, strlen(DAW_BROWSER_LIBRARY));
}

const char *daw_browser_inside(const char *path, size_t *dir_len) {
  const char *last = NULL;
  for (const char *cur = strstr(path, DAW_BROWSER_INSIDE); cur;
       cur = strstr(cur + 1, DAW_BROWSER_INSIDE)) {
    last = cur;
  }

  if (last && dir_len) {
    *dir_len = (size_t)(last - path);
  }

  return last ? last + strlen(DAW_BROWSER_INSIDE) : NULL;
}

/* inside a project: what's at its AT, from its outline */
static int list_inside(DAW_BROWSER *browser, const char *path) {
  size_t data_len = 0;
  const char *at = daw_browser_inside(path, &data_len);

  if (!at) {
    return 0;
  }

  char dir[4096];
  char err[256];
  snprintf(dir, sizeof dir, "%.*s", (int)data_len, path);
  DAW_OUTLINE_ITEM *item;
  size_t len;

  if (!daw_project_outline(dir, at, &item, &len, err, sizeof err)) {
    return 0;
  }

  clear(browser);
  snprintf(browser->path, sizeof browser->path, "%s", path);
  add(browser, "..", DAW_BROWSER_UP);

  for (size_t i = 0; i < len; i++) {
    static const DAW_BROWSER_KIND KIND[] = {
        [DAW_OUTLINE_TRACK] = DAW_BROWSER_TRACK,
        [DAW_OUTLINE_GROUP] = DAW_BROWSER_TRACK,
        [DAW_OUTLINE_RETURN] = DAW_BROWSER_TRACK,
        [DAW_OUTLINE_MASTER] = DAW_BROWSER_CHAIN,
        [DAW_OUTLINE_DEVICE] = DAW_BROWSER_DEVICE,
        [DAW_OUTLINE_RACK] = DAW_BROWSER_RACK,
        [DAW_OUTLINE_CHAIN] = DAW_BROWSER_CHAIN};
    if (add(browser, item[i].name, KIND[item[i].kind])) {
      browser->e[browser->n - 1].index = item[i].index;
      browser->e[browser->n - 1].depth = item[i].depth;
    }
  }

  daw_project_outline_free(item, len);
  browser->cursor = browser->scroll = 0;
  return 1;
}

static int in_project(DAW_BROWSER_KIND browser_kind) {
  return browser_kind == DAW_BROWSER_TRACK ||
         browser_kind == DAW_BROWSER_DEVICE ||
         browser_kind == DAW_BROWSER_RACK || browser_kind == DAW_BROWSER_CHAIN;
}

/* a vendor as a folder's name: a slash in it isn't one */
static void vendor_name(const char *value, char *out, size_t cap) {
  snprintf(out, cap, "%s", value && value[0] ? value : "Unknown");
  for (char *c = out; *c; c++) {
    *c = *c == '/' ? '-' : *c;
  }
}

/* the Plugins place's lists: the kinds, a kind's vendors, a vendor's
 * plugins */
static void list_plugins(DAW_BROWSER *browser, const char *rest) {
  static const char *const KINDS[] = {"Instruments", "Effects", "MIDI Effects"};
  char kind[4096] = "";
  char vendor[4096] = "";
  const char *slash = strchr(rest, '/');

  if (slash) {
    snprintf(kind, sizeof kind, "%.*s", (int)(slash - rest), rest);
    snprintf(vendor, sizeof vendor, "%s", slash + 1);
  }

  else {
    snprintf(kind, sizeof kind, "%s", rest);
  }

  const int want = !strcmp(kind, KINDS[0])   ? 0
                   : !strcmp(kind, KINDS[2]) ? 2
                                             : 1;
  for (size_t i = 0; i < browser->n_plugins; i++) {
    const DAW_BROWSER_PLUGIN_INFO *info = &browser->plugins[i];
    char value[256];

    vendor_name(info->vendor, value, sizeof value);
    if (!kind[0]) {
      const char *key = KINDS[info->instrument ? 0 : info->midi ? 2 : 1];
      int seen = 0;

      for (size_t j = 0; j < browser->n; j++) {
        seen |= !strcmp(browser->e[j].name, key);
      }

      if (!seen) {
        add(browser, key, DAW_BROWSER_DIR);
      }
    }

    else if ((info->instrument ? 0 : info->midi ? 2 : 1) != want) {
      continue;
    }

    else if (!vendor[0]) {
      int seen = 0;
      for (size_t j = 0; j < browser->n; j++) {
        seen |= !strcmp(browser->e[j].name, value);
      }

      if (!seen) {
        add(browser, value, DAW_BROWSER_DIR);
      }
    }

    else if (!strcmp(value, vendor)) {
      add_id(browser, info->name, DAW_BROWSER_PLUGIN, info->id);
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
    const size_t len = strlen(LIB_KINDS[k]);
    if (!strncmp(rest, LIB_KINDS[k], len) &&
        (rest[len] == '\0' || rest[len] == '/')) {
      return k;
    }
  }

  return -1;
}

/* the candidate a path's "/12" is */
static const DAW_LIB_CANDIDATE *library_at(const DAW_BROWSER *browser,
                                           const char *rest) {
  const char *slash = strchr(rest, '/');
  const size_t i = slash              ? (size_t)atol(slash + 1)
                   : browser->library ? browser->library->n
                                      : 0;
  return browser->library && i < browser->library->n ? &browser->library->c[i]
                                                     : NULL;
}

static const char *base_of(const char *path) {
  const char *text = strrchr(path, '/');
  return text ? text + 1 : path;
}

static void list_library(DAW_BROWSER *browser, const char *rest) {
  const DAW_LIBRARY *library = browser->library;
  if (!library) {
    add(browser, "r scans the projects", DAW_BROWSER_NOTE);
    return;
  }

  const int kind = library_kind(rest);
  if (kind < 0) {
    static const DAW_LIB_KIND ORDER[] = {DAW_LIB_TRACK, DAW_LIB_RACK,
                                         DAW_LIB_RUN, DAW_LIB_DEVICE};
    for (size_t k = 0; k < DAW_LIB_KINDS; k++) {
      add(browser, LIB_KINDS[ORDER[k]], DAW_BROWSER_DIR);
    }

    return;
  }

  const DAW_LIB_CANDIDATE *in = library_at(browser, rest);
  char line[512];

  if (in) {
    for (size_t i = 0; i < in->n_uses; i++) {
      snprintf(line, sizeof line, "%s · %s", base_of(in->uses[i].dir),
               in->uses[i].name);
      add(browser, line, DAW_BROWSER_USE);
      browser->e[browser->n - 1].index = (int)i;
    }

    return;
  }

  for (size_t i = 0; library->c && i < library->n; i++) {
    const DAW_LIB_CANDIDATE *candidate = &library->c[i];
    if ((int)candidate->kind == kind) {
      /* its songs first: names get cut */
      snprintf(line, sizeof line, "%zu %s%s%s", candidate->n_projects,
               candidate->name, candidate->type ? " · " : "",
               candidate->type ? candidate->type : "");
      add(browser, line, DAW_BROWSER_CANDIDATE);
      browser->e[browser->n - 1].index = (int)i;
    }
  }
}

void daw_browser_set_library(DAW_BROWSER *browser, const DAW_LIBRARY *library) {
  browser->library = library;
  if (!strncmp(browser->path, DAW_BROWSER_LIBRARY,
               strlen(DAW_BROWSER_LIBRARY))) {
    /* the list again: what it was on may be gone */
    char path[4096];
    snprintf(path, sizeof path, "%s",
             strchr(browser->path, '/') ? DAW_BROWSER_LIBRARY : browser->path);
    daw_browser_open(browser, path, NULL);
  }
}

const DAW_LIB_CANDIDATE *daw_browser_candidate(const DAW_BROWSER *browser) {
  if (!browser->n || !browser->library) {
    return NULL;
  }

  const DAW_BROWSER_ENTRY *entry = &browser->e[browser->cursor];
  if (entry->kind == DAW_BROWSER_CANDIDATE) {
    return &browser->library->c[entry->index];
  }

  return entry->kind == DAW_BROWSER_USE
             ? library_at(browser, browser->path + strlen(DAW_BROWSER_LIBRARY))
             : NULL;
}

void daw_browser_set_plugins(DAW_BROWSER *browser,
                             const DAW_BROWSER_PLUGIN_INFO *plugins,
                             size_t count) {
  browser->plugins = plugins;
  browser->n_plugins = count;

  if (virtual_path(browser->path)) {
    char path[4096];
    char at[256] = "";

    snprintf(path, sizeof path, "%s", browser->path);
    if (browser->n && browser->cursor < (int)browser->n) {
      snprintf(at, sizeof at, "%s", browser->e[browser->cursor].name);
    }

    daw_browser_open(browser, path, at);
  }
}

void daw_browser_init(DAW_BROWSER *browser) {
  memset(browser, 0, sizeof(*browser));
  const char *home = daw_os_home();

  if (home && home[0]) {
    char music[1024];
    daw_browser_add_place(browser, "Home", home);
    snprintf(music, sizeof music, "%s/Music", home);
    daw_browser_add_place(browser, "Music", music);
  }

  daw_browser_open(browser, "", NULL);
}

void daw_browser_free(DAW_BROWSER *browser) {
  daw_browser_index_free(browser->index);
  browser->index = NULL;
  clear(browser);
  free(browser->e);
  browser->e = NULL;
  browser->cap = 0;
}

int daw_browser_add_place(DAW_BROWSER *browser, const char *name,
                          const char *path) {
  if (browser->n_places == DAW_BROWSER_PLACES ||
      (!is_dir(path) && strcmp(path, DAW_BROWSER_PLUGINS) != 0 &&
       strcmp(path, DAW_BROWSER_LIBRARY) != 0)) {
    return 0;
  }

  for (int i = 0; i < browser->n_places; i++) {
    if (!strcmp(browser->place_path[i], path)) {
      return 1;
    }
  }

  snprintf(browser->place_name[browser->n_places],
           sizeof browser->place_name[0], "%s", name);
  snprintf(browser->place_path[browser->n_places],
           sizeof browser->place_path[0], "%s", path);
  browser->n_places++;

  if (!browser->path[0]) {
    daw_browser_open(browser, "", NULL);
  }

  return 1;
}

static int by_kind_name(const void *a, const void *b) {
  const DAW_BROWSER_ENTRY *x = a;
  const DAW_BROWSER_ENTRY *y = b;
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

  int order = strcasecmp(x->name, y->name);
  return order ? order : strcmp(x->name, y->name);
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

void daw_browser_index_free(DAW_BROWSER_INDEX *index_of) {
  if (!index_of) {
    return;
  }

  for (size_t i = 0; i < index_of->n; i++) {
    free(index_of->path[i]);
  }

  free(index_of->path);
  free(index_of->kind);
  free(index_of);
}

typedef struct {
  DAW_BROWSER_INDEX *x;
  size_t cap;
  const _Atomic int *cancelled;
} WALK;

static int walk_add(WALK *w, const char *name, int kind) {
  DAW_BROWSER_INDEX *index_of = w->x;
  if (index_of->n == w->cap) {
    const size_t new_cap = w->cap ? w->cap * 2 : 1024;
    char **paths = realloc(index_of->path, new_cap * sizeof *paths);

    if (paths) {
      index_of->path = paths;
    }

    uint8_t *key = realloc(index_of->kind, new_cap);
    if (key) {
      index_of->kind = key;
    }

    if (!paths || !key) {
      return 0;
    }

    w->cap = new_cap;
  }

  char *copy = strdup(name);
  if (!copy) {
    return 0;
  }

  index_of->path[index_of->n] = copy;
  index_of->kind[index_of->n++] = (uint8_t)kind;
  return 1;
}

/* folder's files; each named from `from` bytes into its whole path */
static void walk(WALK *w, const char *folder, size_t from, int depth) {
  DAW_OS_DIR *other_folder = depth < 16 ? daw_os_opendir(folder) : NULL;
  const DAW_OS_DIRENT *entry;

  while (other_folder && (entry = daw_os_readdir(other_folder)) != NULL &&
         w->x->n < DAW_BROWSER_INDEX_MAX &&
         !(w->cancelled && atomic_load(w->cancelled))) {
    char full[4096];
    if (entry->d_name[0] == '.' ||
        snprintf(full, sizeof full, "%s/%s", folder, entry->d_name) >=
            (int)sizeof full) {
      continue;
    }

    struct stat file_info;
    if (daw_os_lstat(full, &file_info)) {
      continue;
    }

    if (S_ISDIR(file_info.st_mode)) {
      char dir[4096];
      if (!daw_project_is(full, dir, sizeof dir)) {
        walk(w, full, from, depth + 1);
      }
    }

    else {
      const int kind = file_kind(entry->d_name);
      if (kind >= 0 && !walk_add(w, full + from, kind)) {
        break;
      }
    }
  }

  if (other_folder) {
    daw_os_closedir(other_folder);
  }
}

DAW_BROWSER_INDEX *daw_browser_index(const char *const *roots, size_t count,
                                     const _Atomic int *cancelled) {
  WALK w = {calloc(1, sizeof *w.x), 0, cancelled};
  for (size_t i = 0; w.x && i < count; i++) {
    walk(&w, roots[i], count == 1 ? strlen(roots[i]) + 1 : 0, 0);
  }

  return w.x;
}

int daw_browser_search_begin(DAW_BROWSER *browser) {
  if (virtual_path(browser->path) || daw_browser_inside(browser->path, NULL)) {
    return 0;
  }

  daw_browser_index_free(browser->index);
  browser->index = NULL;
  browser->searching = 1;
  browser->query[0] = '\0';

  return 1;
}

void daw_browser_search_index(DAW_BROWSER *browser,
                              DAW_BROWSER_INDEX *index_of) {
  if (!browser->searching) {
    daw_browser_index_free(index_of);
    return;
  }

  daw_browser_index_free(browser->index);
  browser->index = index_of;
  char q[sizeof browser->query];

  snprintf(q, sizeof q, "%s", browser->query);
  daw_browser_search(browser, q);
}

/* every word of words in name, any case */
static int matches(const char *name, const char *words) {
  char w[128];
  for (const char *cur = words; *cur;) {
    while (*cur == ' ') {
      cur++;
    }

    size_t count = 0;
    while (cur[count] && cur[count] != ' ' && count + 1 < sizeof w) {
      w[count] = cur[count];
      count++;
    }

    w[count] = '\0';
    if (count && !daw_os_strcasestr(name, w)) {
      return 0;
    }

    cur += count;
  }

  return 1;
}

void daw_browser_search(DAW_BROWSER *browser, const char *query) {
  snprintf(browser->query, sizeof browser->query, "%s", query);
  if (!browser->index) {
    return;
  }

  clear(browser);
  for (size_t i = 0; i < browser->index->n && browser->n < DAW_BROWSER_RESULTS;
       i++) {
    if (matches(browser->index->path[i], query)) {
      add(browser, browser->index->path[i],
          (DAW_BROWSER_KIND)browser->index->kind[i]);
    }
  }

  qsort(browser->e, browser->n, sizeof(*browser->e), by_kind_name);
  browser->cursor = browser->scroll = 0;
}

void daw_browser_search_end(DAW_BROWSER *browser) {
  char path[4096];
  snprintf(path, sizeof path, "%s", browser->path);
  daw_browser_open(browser, path, NULL);
}

int daw_browser_open(DAW_BROWSER *browser, const char *path,
                     const char *select) {
  daw_browser_index_free(browser->index);
  browser->index = NULL;
  browser->searching = 0;
  browser->query[0] = '\0';

  if (virtual_path(path)) {
    char path_buf[4096];
    snprintf(path_buf, sizeof path_buf, "%s",
             path); /* path may be browser->path */
    clear(browser);
    snprintf(browser->path, sizeof browser->path, "%s", path_buf);
    add(browser, "..", DAW_BROWSER_UP);

    if (!strncmp(path_buf, DAW_BROWSER_LIBRARY, strlen(DAW_BROWSER_LIBRARY))) {
      list_library(browser,
                   path_buf + strlen(DAW_BROWSER_LIBRARY)); /* in its ranking */
    }

    else {
      list_plugins(browser, path_buf + strlen(DAW_BROWSER_PLUGINS));
      qsort(browser->e, browser->n, sizeof(*browser->e), by_kind_name);
    }

    browser->cursor = browser->scroll = 0;
    for (size_t i = 0; select && i < browser->n; i++) {
      if (!strcmp(browser->e[i].name, select)) {
        browser->cursor = (int)i;
      }
    }

    return 1;
  }

  if (daw_browser_inside(path, NULL)) {
    char path_buf[4096];
    snprintf(path_buf, sizeof path_buf, "%s",
             path); /* path may be browser->path */

    if (!list_inside(browser, path_buf)) {
      return 0;
    }

    for (size_t i = 0; select && i < browser->n; i++) {
      if (!strcmp(browser->e[i].name, select)) {
        browser->cursor = (int)i;
      }
    }

    return 1;
  }

  if (path[0] && !is_dir(path)) {
    return 0;
  }

  DAW_OS_DIR *folder = path[0] ? daw_os_opendir(path) : NULL;
  if (path[0] && !folder) {
    return 0;
  }

  clear(browser);
  snprintf(browser->path, sizeof browser->path, "%s", path);

  if (!folder) {
    for (int i = 0; i < browser->n_places; i++) {
      add(browser, browser->place_name[i], DAW_BROWSER_PLACE);
    }
  }

  else {
    add(browser, "..", DAW_BROWSER_UP);
    const DAW_OS_DIRENT *entry;

    while ((entry = daw_os_readdir(folder)) != NULL) {
      if (entry->d_name[0] == '.') {
        continue;
      }

      char full[8192];
      snprintf(full, sizeof full, "%s/%s", path, entry->d_name);
      char dir[4096];

      if (is_dir(full) && daw_project_is(full, dir, sizeof dir)) {
        add(browser, entry->d_name, DAW_BROWSER_SONG);
      }

      else if (is_dir(full)) {
        add(browser, entry->d_name, DAW_BROWSER_DIR);
      }

      else if (daw_file_has_ext(entry->d_name, ".sfz")) {
        add(browser, entry->d_name, DAW_BROWSER_SFZ);
      }

      else if (daw_file_has_ext(entry->d_name, ".json")) {
        add(browser, entry->d_name, DAW_BROWSER_PRESET);
      }

      else if (daw_file_has_ext(entry->d_name, ".syx")) {
        add(browser, entry->d_name, DAW_BROWSER_SYSEX);
      }

      else if (daw_smf_is(entry->d_name)) {
        add(browser, entry->d_name, DAW_BROWSER_MIDI);
      }

      else if (daw_file_has_ext(entry->d_name, ".dawproject") ||
               daw_file_has_ext(entry->d_name, ".flp") ||
               (daw_file_has_ext(entry->d_name, ".zip") && daw_flp_is(full))) {
        add(browser, entry->d_name, DAW_BROWSER_PROJECT);
      }

      else if (daw_audio_is_audio(entry->d_name)) {
        add(browser, entry->d_name, DAW_BROWSER_AUDIO);
      }
    }

    daw_os_closedir(folder);
    qsort(browser->e, browser->n, sizeof(*browser->e), by_kind_name);
  }

  browser->cursor = browser->scroll = 0;
  for (size_t i = 0; select && i < browser->n; i++) {
    if (!strcmp(browser->e[i].name, select)) {
      browser->cursor = (int)i;
    }
  }

  return 1;
}

void daw_browser_move(DAW_BROWSER *browser, int delta, int rows) {
  int count = (int)browser->n;
  int col = browser->cursor + delta;

  col = col >= count ? count - 1 : col;
  col = col < 0 ? 0 : col;
  browser->cursor = col;
  rows = rows < 1 ? 1 : rows;

  if (browser->cursor < browser->scroll) {
    browser->scroll = browser->cursor;
  }

  else if (browser->cursor >= browser->scroll + rows) {
    browser->scroll = browser->cursor - rows + 1;
  }

  int most = count - rows;
  browser->scroll =
      browser->scroll > most ? (most > 0 ? most : 0) : browser->scroll;
}

int daw_browser_selected(const DAW_BROWSER *browser, char *buf, size_t cap) {
  if (cap) {
    buf[0] = '\0';
  }

  if (!browser->n) {
    return -1;
  }

  const DAW_BROWSER_ENTRY *entry = &browser->e[browser->cursor];
  if (entry->kind == DAW_BROWSER_PLACE) {
    int i = browser->cursor;
    snprintf(buf, cap, "%s",
             i < browser->n_places ? browser->place_path[i] : "");
  }

  else if (in_project(entry->kind)) {
    const char *at = daw_browser_inside(browser->path, NULL);
    char idx[32];

    snprintf(idx, sizeof idx, "%d", entry->index);
    snprintf(buf, cap, "%s%s%s", browser->path, at && at[0] ? "/" : "",
             entry->index < 0 ? "m" : idx);
  }

  else if (entry->kind == DAW_BROWSER_CANDIDATE ||
           entry->kind == DAW_BROWSER_USE) {
    /* where it is: Enter brings it as from the project */
    const DAW_LIB_CANDIDATE *cand = daw_browser_candidate(browser);
    const DAW_LIB_USE *use =
        cand ? &cand->uses[entry->kind == DAW_BROWSER_USE ? entry->index : 0]
             : NULL;

    if (use) {
      snprintf(buf, cap, "%s" DAW_BROWSER_INSIDE "%s", use->dir, use->at);
    }
  }

  else if (entry->kind == DAW_BROWSER_NOTE) {
    return (int)entry->kind;
  }

  else if (entry->name[0] == '/') {
    snprintf(buf, cap, "%s", entry->name); /* a search over the places */
  }

  else if (entry->kind == DAW_BROWSER_SONG) {
    snprintf(buf, cap, "%s/%s" DAW_BROWSER_INSIDE, browser->path, entry->name);
  }

  else if (entry->kind != DAW_BROWSER_UP) {
    /* the Plugins place's top joins without a slash: "vst3:Effects" */
    const size_t len = strlen(browser->path);
    snprintf(buf, cap, "%s%s%s", browser->path,
             len && browser->path[len - 1] == ':' ? "" : "/", entry->name);
  }

  return (int)entry->kind;
}

void daw_browser_up(DAW_BROWSER *browser) {
  if (!browser->path[0]) {
    return;
  }

  size_t data_len;
  const char *at = daw_browser_inside(browser->path, &data_len);

  if (at) {
    char parent[4096];
    if (!at[0]) {
      /* the project's tracks: its folder's, on the project */
      snprintf(parent, sizeof parent, "%.*s", (int)data_len, browser->path);
      char *slash = strrchr(parent, '/');
      char from[4096];

      snprintf(from, sizeof from, "%s", slash ? slash + 1 : parent);
      if (slash) {
        slash == parent ? (void)(slash[1] = '\0') : (void)(*slash = '\0');
      }

      if (!daw_browser_open(browser, parent, from)) {
        daw_browser_open(browser, "", NULL);
      }

      return;
    }

    /* a step out, the cursor on the index it came from */
    snprintf(parent, sizeof parent, "%s", browser->path);
    char *in = parent + (at - browser->path); /* its AT */
    char *cut = strrchr(in, '/');
    const char *last = cut ? cut + 1 : in;
    const int from = !strcmp(last, "m") ? -1 : atoi(last);

    *(cut ? cut : in) = '\0';
    if (daw_browser_open(browser, parent, NULL)) {
      for (size_t i = 0; i < browser->n; i++) {
        if (in_project(browser->e[i].kind) && browser->e[i].index == from) {
          browser->cursor = (int)i;
        }
      }
    }

    return;
  }

  /* a place's own folder: back to the places, on it */
  for (int i = 0; i < browser->n_places; i++) {
    if (!strcmp(browser->path, browser->place_path[i])) {
      char name[64];
      snprintf(name, sizeof name, "%s", browser->place_name[i]);
      daw_browser_open(browser, "", name);

      return;
    }
  }

  char parent[4096];
  char from[1024];
  snprintf(parent, sizeof parent, "%s", browser->path);
  char *slash = strrchr(parent, '/');

  if (slash &&
      !strncmp(parent, DAW_BROWSER_LIBRARY, strlen(DAW_BROWSER_LIBRARY))) {
    /* a candidate's uses: back onto it */
    const int from_i = atoi(slash + 1);
    *slash = '\0';
    daw_browser_open(browser, parent, NULL);

    for (size_t i = 0; i < browser->n; i++) {
      if (browser->e[i].kind == DAW_BROWSER_CANDIDATE &&
          browser->e[i].index == from_i) {
        browser->cursor = (int)i;
      }
    }

    return;
  }

  if (!slash && virtual_path(parent)) {
    /* "vst3:Effects" up: the Plugins place's top */
    char *colon = strchr(parent, ':');
    snprintf(from, sizeof from, "%s", colon + 1);
    colon[1] = '\0';
    daw_browser_open(browser, parent, from);

    return;
  }

  if (!slash) {
    daw_browser_open(browser, "", NULL);
    return;
  }

  snprintf(from, sizeof from, "%s", slash + 1);
  if (slash == parent) {
    slash[1] = '\0'; /* the root */
  }

  else {
    *slash = '\0';
  }

  if (!daw_browser_open(browser, parent, from)) {
    daw_browser_open(browser, "", NULL);
  }
}

int daw_browser_enter(DAW_BROWSER *browser, char *buf, size_t cap) {
  int kind = daw_browser_selected(browser, buf, cap);
  switch (kind) {
  case DAW_BROWSER_UP:
    daw_browser_up(browser);
    return 1;
  case DAW_BROWSER_PLACE:
  case DAW_BROWSER_SONG:
  case DAW_BROWSER_CHAIN:
  case DAW_BROWSER_DIR: {
    char path[4096];
    snprintf(path, sizeof path, "%s", buf);
    return daw_browser_open(browser, path, NULL) ? 1 : -1;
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

int daw_browser_into(DAW_BROWSER *browser) {
  char path[4096];
  const int kind = daw_browser_selected(browser, path, sizeof path);

  if (kind == DAW_BROWSER_CANDIDATE) {
    snprintf(path, sizeof path, "%.4000s/%d", browser->path,
             browser->e[browser->cursor].index);
    return daw_browser_open(browser, path, NULL);
  }

  switch (kind) {
  case DAW_BROWSER_PLACE:
  case DAW_BROWSER_DIR:
  case DAW_BROWSER_SONG:
  case DAW_BROWSER_CHAIN:
  case DAW_BROWSER_TRACK:
  case DAW_BROWSER_RACK:
    return daw_browser_open(browser, path, NULL);
  default:
    return 0;
  }
}
