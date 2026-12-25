#define _POSIX_C_SOURCE 200809L

#include "library.h"
#include "library_internal.h"

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "engine/hash.h"
#include "files.h"
#include "os/os.h"
#include "project.h"
#include "project_internal.h"
#include "json/json.h"

#define CACHE_VERSION 1
#define RUN_MAX 8

/* --- hashing -------------------------------------------------------------- */

static uint64_t feed(uint64_t hash, const void *ptr, size_t len) {
  return daw_fnv(hash, ptr, len);
}

static uint64_t feed_str(uint64_t hash, const char *text) {
  return feed(hash, text, strlen(text) + 1);
}

static uint64_t feed_u64(uint64_t hash, uint64_t value) {
  return feed(hash, &value, sizeof value);
}

/* what isn't the sound: a device's place and routes, or its children
 * (fed by their own hashes) */
static int skipped(const char *key) {
  static const char *const SKIP[] = {
      "id",      "name",   "inputs",    "notes_from",    "chains",
      "devices", "folded", "shown",     "folded_groups", "rack_view",
      "band",    "port",   "audio_from"};
  for (size_t i = 0; i < sizeof SKIP / sizeof *SKIP; i++) {
    if (!strcmp(key, SKIP[i])) {
      return 1;
    }
  }

  return 0;
}

/* `value` in a form that's the same wherever it's written: numbers as floats'
 * bits, a path by its file's name (the project's folder is in it) */
static uint64_t feed_value(uint64_t hash, const CTUI_JSON *value) {
  switch (value->type) {
  case CTUI_JSON_OBJECT:
    for (int i = 0; i < value->count; i++) {
      if (!skipped(value->keys[i])) {
        hash = feed_str(hash, value->keys[i]);
        hash = feed_value(hash, &value->items[i]);
      }
    }

    return hash;
  case CTUI_JSON_ARRAY:
    for (int i = 0; i < value->count; i++) {
      hash = feed_value(hash, &value->items[i]);
    }

    return hash;
  case CTUI_JSON_NUMBER: {
    const float number = (float)value->number;
    return feed(hash, &number, sizeof number);
  }

  case CTUI_JSON_STRING: {
    const char *slash = strrchr(value->string, '/');
    return feed_str(hash, slash ? slash + 1 : value->string);
  }

  case CTUI_JSON_BOOL:
    return feed(hash, &value->boolean, sizeof value->boolean);
  default:
    return hash;
  }
}

/* --- a project's nodes ---------------------------------------------------- */

struct DAW_LIB_NODES {
  LIB_PROJECT *project;
  size_t n, cap;
};

typedef struct {
  LIB_NODE *n;
  size_t count, cap;
  const char *track;
} WALK;

static int push(WALK *w, const LIB_NODE *node) {
  if (!daw_project_grow(&w->n, &w->cap, w->count, sizeof(*w->n))) {
    return 0;
  }

  w->n[w->count++] = *node;
  return 1;
}

static void adopt(WALK *w, size_t first, uint64_t shape) {
  for (size_t i = first; i < w->count; i++) {
    if (!w->n[i].parent) {
      w->n[i].parent = shape;
    }
  }
}

static int walk_chain(WALK *w, const CTUI_JSON *chain, const char *at,
                      uint64_t *exact, uint64_t *shape, int *devices);

/* a device, its racks' chains below it; its hashes into *exact, *shape */
static int walk_device(WALK *w, const CTUI_JSON *value, const char *at,
                       uint64_t *exact, uint64_t *shape, int *devices) {
  const char *type = ctui_json_str(ctui_json_get(value, "type"), "");
  uint64_t entry_hash = feed_value(DAW_FNV_BASIS, value);
  uint64_t s = feed_str(DAW_FNV_BASIS, type);
  s = feed_str(s, ctui_json_str(
                      ctui_json_get(ctui_json_get(value, "plugin"), "id"), ""));
  const size_t first = w->count;
  const CTUI_JSON *chains = ctui_json_get(value, "chains");
  const int rack = chains && chains->type == CTUI_JSON_ARRAY && chains->count;
  int count = 1;

  for (int c = 0; rack && c < chains->count; c++) {
    char sub[LIB_AT + 16];
    snprintf(sub, sizeof sub, "%s/%d", at, c);
    uint64_t ce;
    uint64_t cs;
    int cn = 0;

    if (!walk_chain(w, &chains->items[c], sub, &ce, &cs, &cn)) {
      return 0;
    }

    entry_hash = feed_u64(feed_value(entry_hash, &chains->items[c]), ce);
    s = feed_u64(s, cs);
    count += cn;
  }

  adopt(w, first, s);
  LIB_NODE node = {.kind = rack ? DAW_LIB_RACK : DAW_LIB_DEVICE,
                   .exact = entry_hash,
                   .shape = s,
                   .devices = count};

  snprintf(node.at, sizeof node.at, "%.*s", LIB_AT - 1, at);
  node.name = strdup(w->track);
  node.type = strdup(daw_project_device_name(value));

  if (!node.name || !node.type || !push(w, &node)) {
    free(node.name);
    free(node.type);
    return 0;
  }

  *exact = entry_hash;
  *shape = s;
  *devices = count;

  return 1;
}

static int walk_chain(WALK *w, const CTUI_JSON *chain, const char *at,
                      uint64_t *exact, uint64_t *shape, int *devices) {
  const CTUI_JSON *devices_json = ctui_json_get(chain, "devices");
  uint64_t entry_hash = DAW_FNV_BASIS;
  uint64_t s = DAW_FNV_BASIS;
  int count = 0;

  for (int i = 0; devices_json && devices_json->type == CTUI_JSON_ARRAY &&
                  i < devices_json->count;
       i++) {
    char sub[LIB_AT + 16];
    snprintf(sub, sizeof sub, "%s/%d", at, i);
    uint64_t de;
    uint64_t ds_;
    int dn = 0;

    if (!walk_device(w, &devices_json->items[i], sub, &de, &ds_, &dn)) {
      return 0;
    }

    entry_hash = feed_u64(entry_hash, de);
    s = feed_u64(s, ds_);
    count += dn;
  }

  *exact = entry_hash;
  *shape = s;
  *devices = count;

  return 1;
}

/* whether a run can hold it: an effect of ours (a rack is made round the
 * run; an instrument, a MIDI effect or a plugin not here can't be in one) */
static int run_effect(const CTUI_JSON *value) {
  const char *id = ctui_json_str(ctui_json_get(value, "type"), "");
  const DAW_DEVICE_TYPE *type = daw_device_type(id);
  /* (a monitor shapes nothing: no part of a sound to reuse) */
  return type && !type->monitor &&
         (type->role == DAW_ROLE_EFFECT || !strcmp(id, DAW_EFFECT_RACK));
}

/* a fold of [first, first + len) of a chain's hashes */
static uint64_t fold(const uint64_t *h, size_t first, size_t len) {
  uint64_t hash = DAW_FNV_BASIS;
  for (size_t i = 0; i < len; i++) {
    hash = feed_u64(hash, h[first + i]);
  }

  return hash;
}

/* the chain's runs of effects as nodes (the chain's own hashes refolded:
 * a run's shape is a whole chain's of the same devices) */
static int walk_runs(WALK *w, const CTUI_JSON *chain, const char *at) {
  const CTUI_JSON *devices = ctui_json_get(chain, "devices");
  const size_t count =
      devices && devices->type == CTUI_JSON_ARRAY ? (size_t)devices->count : 0;
  uint64_t *exact = malloc((count + 1) * sizeof(*exact));
  uint64_t *shape = malloc((count + 1) * sizeof(*shape));
  int *devs = malloc((count + 1) * sizeof(*devs));
  WALK quiet = {.track = w->track}; /* the devices are nodes already */
  int ok = exact && shape && devs;

  for (size_t i = 0; ok && i < count; i++) {
    char sub[LIB_AT + 16];
    snprintf(sub, sizeof sub, "%.*s/%zu", LIB_AT - 24, at, i);
    ok = walk_device(&quiet, &devices->items[i], sub, &exact[i], &shape[i],
                     &devs[i]);
  }

  for (size_t i = 0; i < quiet.count; i++) {
    free(quiet.n[i].name);
    free(quiet.n[i].type);
  }

  free(quiet.n);
  for (size_t i = 0; ok && i < count; i++) {
    int total = 0;
    for (size_t len = 1; ok && len <= RUN_MAX && i + len <= count; len++) {
      if (!run_effect(&devices->items[i + len - 1])) {
        break;
      }

      total += devs[i + len - 1];
      if (len < 2) {
        continue;
      }

      LIB_NODE node = {.kind = DAW_LIB_RUN,
                       .exact = fold(exact, i, len),
                       .shape = fold(shape, i, len),
                       .devices = total,
                       .run = (int)len,
                       .parent = i + len < count ? fold(shape, i, len + 1) : 0,
                       .parent2 = i ? fold(shape, i - 1, len + 1) : 0};
      snprintf(node.at, sizeof node.at, "%.*s/%zu", LIB_AT - 24, at, i);
      node.name = strdup(w->track);
      ok = node.name && push(w, &node);

      if (!ok) {
        free(node.name);
      }
    }
  }

  free(exact);
  free(shape);
  free(devs);

  return ok;
}

/* the hashes of project.json in dir into *nodes; 0 when it won't read */
static int hash_project(const char *dir, LIB_PROJECT *lp) {
  char file[4200];
  char err[256];
  snprintf(file, sizeof file, "%s/%s", dir, FILE_NAME);
  char *text = daw_file_text(file, MAX_TEXT, "a project", err, sizeof err);

  if (!text) {
    return 0;
  }

  uint32_t rate;
  CTUI_JSON *root = daw_reader_root(text, &rate, err, sizeof err);

  free(text);
  if (!root) {
    return 0;
  }

  WALK w = {0};
  int ok = 1;
  const CTUI_JSON *tracks = ctui_json_get(root, "tracks");

  for (int i = 0;
       ok && tracks && tracks->type == CTUI_JSON_ARRAY && i < tracks->count;
       i++) {
    const CTUI_JSON *item = &tracks->items[i];
    w.track = ctui_json_str(ctui_json_get(item, "name"), "");
    char at[LIB_AT];
    snprintf(at, sizeof at, "%d", i);
    const size_t first = w.count;
    uint64_t entry_hash;
    uint64_t s;
    int count = 0;

    ok = walk_chain(&w, ctui_json_get(item, "chain"), at, &entry_hash, &s,
                    &count);
    if (ok) {
      ok = walk_runs(&w, ctui_json_get(item, "chain"), at);
    }

    if (ok && count >= 2) {
      adopt(&w, first, s);
      LIB_NODE node = {.kind = DAW_LIB_TRACK,
                       .exact = entry_hash,
                       .shape = s,
                       .devices = count};

      snprintf(node.at, sizeof node.at, "%.*s", LIB_AT - 1, at);
      node.name = strdup(w.track);
      ok = node.name && push(&w, &node);

      if (!ok) {
        free(node.name);
      }
    }
  }

  w.track = "Master";
  const CTUI_JSON *master = ctui_json_get(root, "master");

  if (ok && master) {
    /* its racks and devices; no track to bring */
    uint64_t entry_hash;
    uint64_t s;
    int count = 0;

    ok = walk_chain(&w, master, "m", &entry_hash, &s, &count);
  }

  ctui_json_free(root);
  lp->nodes = w.n;
  lp->n_nodes = w.count;

  return ok;
}

static void project_clear(LIB_PROJECT *lp) {
  for (size_t i = 0; i < lp->n_nodes; i++) {
    free(lp->nodes[i].name);
    free(lp->nodes[i].type);
  }

  free(lp->nodes);
  free(lp->dir);
}

/* --- the cache ------------------------------------------------------------ */

static uint64_t hex(const CTUI_JSON *value) {
  return strtoull(ctui_json_str(value, "0"), NULL, 16);
}

/* the cache's entry for a project into lp; 0 when it's not there or not
 * of that mtime and size */
static int from_cache(const CTUI_JSON *root, LIB_PROJECT *lp) {
  const CTUI_JSON *projects = ctui_json_get(root, "projects");
  for (int i = 0;
       projects && projects->type == CTUI_JSON_ARRAY && i < projects->count;
       i++) {
    const CTUI_JSON *item = &projects->items[i];
    if (strcmp(ctui_json_str(ctui_json_get(item, "dir"), ""), lp->dir) ||
        ctui_json_llong(ctui_json_get(item, "mtime"), -1) != lp->mtime ||
        ctui_json_llong(ctui_json_get(item, "size"), -1) != lp->size) {
      continue;
    }

    const CTUI_JSON *nodes = ctui_json_get(item, "nodes");
    const int count =
        nodes && nodes->type == CTUI_JSON_ARRAY ? nodes->count : 0;

    lp->nodes = calloc((size_t)count + 1, sizeof(*lp->nodes));
    if (!lp->nodes) {
      return 0;
    }

    for (int k = 0; k < count; k++) {
      const CTUI_JSON *entry = &nodes->items[k];
      LIB_NODE *node = &lp->nodes[lp->n_nodes];

      if (entry->type != CTUI_JSON_ARRAY || entry->count != 10) {
        continue;
      }

      node->kind = (DAW_LIB_KIND)ctui_json_int(&entry->items[0], 0);
      node->exact = hex(&entry->items[1]);
      node->shape = hex(&entry->items[2]);
      node->parent = hex(&entry->items[3]);
      node->devices = ctui_json_int(&entry->items[4], 1);
      snprintf(node->at, sizeof node->at, "%s",
               ctui_json_str(&entry->items[5], ""));
      node->name = strdup(ctui_json_str(&entry->items[6], ""));
      const char *ty = ctui_json_str(&entry->items[7], "");

      node->type = ty[0] ? strdup(ty) : NULL;
      node->run = ctui_json_int(&entry->items[8], 0);
      node->parent2 = hex(&entry->items[9]);

      if (node->name && node->kind < DAW_LIB_KINDS) {
        lp->n_nodes++;
      }

      else {
        free(node->name);
        free(node->type);
      }
    }

    return 1;
  }

  return 0;
}

static void write_cache(const char *cache, const LIB_PROJECT *ps,
                        size_t count) {
  CTUI_BUF buf = {0};
  ctui_buf_printf(&buf, "{\"version\": %d, \"projects\": [", CACHE_VERSION);

  for (size_t i = 0; i < count; i++) {
    const LIB_PROJECT *lp = &ps[i];
    ctui_buf_printf(&buf, "%s\n{\"dir\": ", i ? "," : "");
    ctui_json_quote(&buf, lp->dir);
    ctui_buf_printf(&buf, ", \"mtime\": %lld, \"size\": %lld, \"nodes\": [",
                    (long long)lp->mtime, (long long)lp->size);

    for (size_t k = 0; k < lp->n_nodes; k++) {
      const LIB_NODE *node = &lp->nodes[k];
      ctui_buf_printf(&buf,
                      "%s[%d, \"%" PRIx64 "\", \"%" PRIx64 "\", \"%" PRIx64
                      "\", %d, \"%s\", ",
                      k ? ",\n" : "\n", (int)node->kind, node->exact,
                      node->shape, node->parent, node->devices, node->at);
      ctui_json_quote(&buf, node->name);
      ctui_buf_printf(&buf, ", ");
      ctui_json_quote(&buf, node->type ? node->type : "");
      ctui_buf_printf(&buf, ", %d, \"%" PRIx64 "\"]", node->run, node->parent2);
    }

    ctui_buf_printf(&buf, "]}");
  }

  ctui_buf_printf(&buf, "]}\n");
  char dir[4096];
  char err[256];
  snprintf(dir, sizeof dir, "%s", cache);
  char *slash = strrchr(dir, '/');

  if (slash) {
    *slash = '\0';
    daw_file_mkdirs(dir);
  }

  if (buf.s) {
    daw_file_put(cache, buf.s, err, sizeof err);
  }

  free(buf.s);
}

int daw_library_cache(char *out, size_t cap) {
  char cache[4000];
  const int written =
      daw_os_folder(DAW_OS_CACHE, cache, sizeof cache)
          ? snprintf(out, cap, "%s/ctui-daw/library.json", cache)
          : -1;
  return written > 0 && (size_t)written < cap;
}

/* --- the projects --------------------------------------------------------- */

typedef struct {
  LIB_PROJECT *p;
  size_t n, cap;
} FOUND;

static int found_add(FOUND *found, const char *dir,
                     const struct stat *file_info) {
  if (!daw_project_grow(&found->p, &found->cap, found->n, sizeof(*found->p))) {
    return 0;
  }

  char *copy = strdup(dir);
  if (!copy) {
    return 0;
  }

  found->p[found->n++] = (LIB_PROJECT){.dir = copy,
                                       .mtime = (int64_t)file_info->st_mtime,
                                       .size = (int64_t)file_info->st_size};
  return 1;
}

/* the projects in dir, a group's below it (depth more levels) */
static void find_projects(FOUND *found, const char *dir, int depth) {
  DAW_OS_DIR *folder = daw_os_opendir(dir);
  const DAW_OS_DIRENT *entry;

  while (folder && (entry = daw_os_readdir(folder))) {
    if (entry->d_name[0] == '.') {
      continue;
    }

    char sub[4096];
    char file[4200];
    struct stat file_info;

    snprintf(sub, sizeof sub, "%s/%s", dir, entry->d_name);
    snprintf(file, sizeof file, "%s/%s", sub, FILE_NAME);

    if (!stat(file, &file_info)) {
      if (!found_add(found, sub, &file_info)) {
        break;
      }
    }

    else if (depth > 0 && !stat(sub, &file_info) &&
             S_ISDIR(file_info.st_mode)) {
      find_projects(found, sub, depth - 1);
    }
  }

  if (folder) {
    daw_os_closedir(folder);
  }
}

static int by_dir(const void *a, const void *b) {
  return strcmp(((const LIB_PROJECT *)a)->dir, ((const LIB_PROJECT *)b)->dir);
}

/* --- candidates ----------------------------------------------------------- */

typedef struct {
  const LIB_NODE *n;
  const LIB_PROJECT *project;
} REF;

static int by_shape(const void *a, const void *b) {
  const LIB_NODE *x = ((const REF *)a)->n;
  const LIB_NODE *y = ((const REF *)b)->n;

  if (x->kind != y->kind) {
    return x->kind < y->kind ? -1 : 1;
  }

  if (x->shape != y->shape) {
    return x->shape < y->shape ? -1 : 1;
  }

  return x->exact < y->exact ? -1 : x->exact > y->exact;
}

static int by_score(const void *a, const void *b) {
  const double x = ((const DAW_LIB_CANDIDATE *)a)->score;
  const double y = ((const DAW_LIB_CANDIDATE *)b)->score;
  return x > y ? -1 : x < y;
}

static int by_same(const void *a, const void *b) {
  const DAW_LIB_USE *x = a;
  const DAW_LIB_USE *y = b;

  if (x->same != y->same) {
    return x->same > y->same ? -1 : 1;
  }

  if (x->exact != y->exact) {
    return x->exact < y->exact ? -1 : 1;
  }

  return strcmp(x->dir, y->dir);
}

/* a name that says nothing: "", "Insert 3", "Track 12", "Channel 1" */
static int generic(const char *name) {
  static const char *const WORDS[] = {"Insert ", "Track ", "Channel ", "Audio ",
                                      "MIDI "};
  if (!name[0]) {
    return 1;
  }

  for (size_t i = 0; i < sizeof WORDS / sizeof *WORDS; i++) {
    const size_t len = strlen(WORDS[i]);
    if (!strncmp(name, WORDS[i], len) &&
        strspn(name + len, "0123456789") == strlen(name + len)) {
      return 1;
    }
  }

  return 0;
}

/* the name most of a group's uses have, the generic ones last */
static const char *common_name(const REF *ref, size_t count) {
  const char *best = NULL;
  size_t most = 0;

  for (size_t i = 0; i < count; i++) {
    size_t same = 0;
    for (size_t k = 0; k < count; k++) {
      same += !strcmp(ref[i].n->name, ref[k].n->name);
    }

    if (!generic(ref[i].n->name)) {
      same += count; /* before any generic one */
    }

    if (same > most) {
      most = same;
      best = ref[i].n->name;
    }
  }

  return best ? best : "";
}

static size_t count_projects(const REF *ref, size_t total) {
  size_t count = 0;
  for (size_t i = 0; i < total; i++) {
    size_t idx = 0;
    while (idx < i && ref[idx].project != ref[i].project) {
      idx++;
    }

    count += idx == i;
  }

  return count;
}

/* the group ref[0..count) as `candidate`; 0 out of memory */
static int candidate(DAW_LIB_CANDIDATE *candidate, const REF *ref, size_t count,
                     size_t projects) {
  candidate->kind = ref[0].n->kind;
  candidate->name = strdup(common_name(ref, count));
  candidate->type = ref[0].n->type;
  candidate->shape = ref[0].n->shape;
  candidate->devices = ref[0].n->devices;
  candidate->n_projects = projects;
  candidate->score = (double)projects * log2(1.0 + candidate->devices);
  candidate->uses = malloc(count * sizeof(*candidate->uses));
  candidate->n_uses = count;

  if (!candidate->name || !candidate->uses) {
    return 0;
  }

  for (size_t i = 0; i < count;) {
    size_t end = i;
    while (end < count && ref[end].n->exact == ref[i].n->exact) {
      end++;
    }

    candidate->n_variants++;
    for (size_t k = i; k < end; k++) {
      candidate->uses[k] =
          (DAW_LIB_USE){ref[k].project->dir, ref[k].n->name,  ref[k].n->at,
                        ref[k].n->run,       ref[k].n->exact, end - i};
    }

    i = end;
  }

  qsort(candidate->uses, count, sizeof(*candidate->uses), by_same);
  return 1;
}

/* whether a candidate of its shape holds every use of this group, in as
 * many projects: then this one's only ever a part of it */
static int part_of_bigger(const DAW_LIB_CANDIDATE *cs, size_t total,
                          const REF *ref, size_t count, size_t projects) {
  for (int side = 0; side < 2; side++) {
    const uint64_t parent = side ? ref[0].n->parent2 : ref[0].n->parent;
    int all = parent != 0;

    for (size_t i = 1; all && i < count; i++) {
      all = (side ? ref[i].n->parent2 : ref[i].n->parent) == parent;
    }

    for (size_t i = 0; all && i < total; i++) {
      if (cs[i].shape == parent && cs[i].n_projects == projects) {
        return 1;
      }
    }
  }

  return 0;
}

typedef struct {
  size_t at, n;
  int devices;
} GROUP;

static int by_devices(const void *a, const void *b) {
  const GROUP *x = a;
  const GROUP *y = b;
  return x->devices > y->devices ? -1 : x->devices < y->devices;
}

static int make_candidates(DAW_LIBRARY *library, const LIB_PROJECT *ps,
                           size_t point_count) {
  size_t total = 0;
  for (size_t i = 0; i < point_count; i++) {
    total += ps[i].n_nodes;
  }

  REF *ref = malloc((total + 1) * sizeof(*ref));
  if (!ref) {
    return 0;
  }

  size_t count = 0;
  for (size_t i = 0; i < point_count; i++) {
    for (size_t k = 0; k < ps[i].n_nodes; k++) {
      ref[count++] = (REF){&ps[i].nodes[k], &ps[i]};
    }
  }

  qsort(ref, count, sizeof *ref, by_shape);
  /* the groups, biggest first: a part after what it's in */
  GROUP *group = malloc((count + 1) * sizeof(*group));
  size_t n_groups = 0;

  for (size_t i = 0; group && i < count;) {
    size_t end = i;
    while (end < count && ref[end].n->kind == ref[i].n->kind &&
           ref[end].n->shape == ref[i].n->shape) {
      end++;
    }

    group[n_groups++] = (GROUP){i, end - i, ref[i].n->devices};
    i = end;
  }

  if (!group) {
    free(ref);
    return 0;
  }

  qsort(group, n_groups, sizeof(*group), by_devices);
  size_t cap = 0;
  int ok = 1;

  for (size_t i = 0; ok && i < n_groups; i++) {
    const REF *first = &ref[group[i].at];
    const size_t projects = count_projects(first, group[i].n);

    if (projects >= 2 &&
        !part_of_bigger(library->c, library->n, first, group[i].n, projects)) {
      ok = daw_project_grow(&library->c, &cap, library->n, sizeof(*library->c));
      if (ok) {
        memset(&library->c[library->n], 0, sizeof(*library->c));
        ok = candidate(&library->c[library->n], first, group[i].n, projects);
        library->n += ok;
      }
    }
  }

  free(group);
  free(ref);

  if (library->n) {
    qsort(library->c, library->n, sizeof(*library->c), by_score);
  }

  return ok;
}

DAW_LIBRARY *daw_library_scan(const char *root, const char *cache, char *err,
                              size_t errlen) {
  struct stat file_info;
  if (stat(root, &file_info) || !S_ISDIR(file_info.st_mode)) {
    snprintf(err, errlen, "%s: not a folder", root);
    return NULL;
  }

  DAW_LIBRARY *library = calloc(1, sizeof(*library));
  DAW_LIB_NODES *nodes = calloc(1, sizeof(*nodes));

  if (!library || !nodes) {
    free(library);
    free(nodes);
    snprintf(err, errlen, "out of memory");

    return NULL;
  }

  library->nodes = nodes;
  FOUND found = {0};

  find_projects(&found, root, 1);
  if (found.n) {
    qsort(found.p, found.n, sizeof(*found.p), by_dir);
  }

  CTUI_JSON *old = NULL;
  if (cache) {
    char why[128];
    char *text = daw_file_text(cache, 1u << 28, "the cache", why, sizeof why);

    old = text ? ctui_json_parse(text, why, sizeof why) : NULL;
    free(text);

    if (ctui_json_int(ctui_json_get(old, "version"), 0) != CACHE_VERSION) {
      ctui_json_free(old);
      old = NULL;
    }
  }

  size_t kept = 0;
  for (size_t i = 0; i < found.n; i++) {
    LIB_PROJECT lp = found.p[i];
    if (!(old && from_cache(old, &lp))) {
      library->read++;
      if (!hash_project(lp.dir, &lp)) {
        project_clear(&lp);
        continue;
      }
    }

    found.p[kept++] = lp;
  }

  ctui_json_free(old);
  nodes->project = found.p;
  nodes->n = kept;
  library->projects = kept;

  if (cache && library->read) {
    write_cache(cache, found.p, kept);
  }

  if (!make_candidates(library, found.p, kept)) {
    daw_library_free(library);
    snprintf(err, errlen, "out of memory");
    return NULL;
  }

  return library;
}

void daw_library_free(DAW_LIBRARY *library) {
  if (!library) {
    return;
  }

  for (size_t i = 0; i < library->n; i++) {
    free(library->c[i].name);
    free(library->c[i].uses);
  }

  free(library->c);
  for (size_t i = 0; library->nodes && i < library->nodes->n; i++) {
    project_clear(&library->nodes->project[i]);
  }

  if (library->nodes) {
    free(library->nodes->project);
    free(library->nodes);
  }

  free(library);
}
