#define _POSIX_C_SOURCE 200809L

#include "library.h"
#include "library_internal.h"

#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "files.h"
#include "project.h"
#include "project_internal.h"
#include "json/json.h"

#define CACHE_VERSION 1
#define RUN_MAX 8
#define FNV_BASIS 0xcbf29ce484222325u
#define FNV_PRIME 0x100000001b3u

/* --- hashing -------------------------------------------------------------- */

static uint64_t feed(uint64_t h, const void *p, size_t n) {
  const unsigned char *b = p;
  for (size_t i = 0; i < n; i++) {
    h = (h ^ b[i]) * FNV_PRIME;
  }
  return h;
}

static uint64_t feed_str(uint64_t h, const char *s) {
  return feed(h, s, strlen(s) + 1);
}

static uint64_t feed_u64(uint64_t h, uint64_t v) {
  return feed(h, &v, sizeof v);
}

/* what isn't the sound: a device's place and routes, or its children
 * (fed by their own hashes) */
static int skipped(const char *key) {
  static const char *const SKIP[] = {"id",         "name",   "inputs",
                                     "notes_from", "chains", "devices",
                                     "folded",     "shown",  "folded_groups"};
  for (size_t i = 0; i < sizeof SKIP / sizeof *SKIP; i++) {
    if (!strcmp(key, SKIP[i])) {
      return 1;
    }
  }
  return 0;
}

/* v in a form that's the same wherever it's written: numbers as floats'
 * bits, a path by its file's name (the project's folder is in it) */
static uint64_t feed_value(uint64_t h, const CTUI_JSON *v) {
  switch (v->type) {
  case CTUI_JSON_OBJECT:
    for (int i = 0; i < v->count; i++) {
      if (!skipped(v->keys[i])) {
        h = feed_str(h, v->keys[i]);
        h = feed_value(h, &v->items[i]);
      }
    }
    return h;
  case CTUI_JSON_ARRAY:
    for (int i = 0; i < v->count; i++) {
      h = feed_value(h, &v->items[i]);
    }
    return h;
  case CTUI_JSON_NUMBER: {
    const float f = (float)v->number;
    return feed(h, &f, sizeof f);
  }
  case CTUI_JSON_STRING: {
    const char *s = strrchr(v->string, '/');
    return feed_str(h, s ? s + 1 : v->string);
  }
  case CTUI_JSON_BOOL:
    return feed(h, &v->boolean, sizeof v->boolean);
  default:
    return h;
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
static int walk_device(WALK *w, const CTUI_JSON *v, const char *at,
                       uint64_t *exact, uint64_t *shape, int *devices) {
  const char *type = ctui_json_str(ctui_json_get(v, "type"), "");
  uint64_t e = feed_value(FNV_BASIS, v), s = feed_str(FNV_BASIS, type);
  s = feed_str(
      s, ctui_json_str(ctui_json_get(ctui_json_get(v, "plugin"), "id"), ""));
  const size_t first = w->count;
  const CTUI_JSON *chains = ctui_json_get(v, "chains");
  const int rack = chains && chains->type == CTUI_JSON_ARRAY && chains->count;
  int n = 1;
  for (int c = 0; rack && c < chains->count; c++) {
    char sub[LIB_AT + 16];
    snprintf(sub, sizeof sub, "%s/%d", at, c);
    uint64_t ce, cs;
    int cn = 0;
    if (!walk_chain(w, &chains->items[c], sub, &ce, &cs, &cn)) {
      return 0;
    }
    e = feed_u64(feed_value(e, &chains->items[c]), ce);
    s = feed_u64(s, cs);
    n += cn;
  }
  adopt(w, first, s);
  LIB_NODE node = {.kind = rack ? DAW_LIB_RACK : DAW_LIB_DEVICE,
                   .exact = e,
                   .shape = s,
                   .devices = n};
  snprintf(node.at, sizeof node.at, "%.*s", LIB_AT - 1, at);
  node.name = strdup(w->track);
  node.type = strdup(daw_project_device_name(v));
  if (!node.name || !node.type || !push(w, &node)) {
    free(node.name);
    free(node.type);
    return 0;
  }
  *exact = e;
  *shape = s;
  *devices = n;
  return 1;
}

static int walk_chain(WALK *w, const CTUI_JSON *chain, const char *at,
                      uint64_t *exact, uint64_t *shape, int *devices) {
  const CTUI_JSON *ds = ctui_json_get(chain, "devices");
  uint64_t e = FNV_BASIS, s = FNV_BASIS;
  int n = 0;
  for (int i = 0; ds && ds->type == CTUI_JSON_ARRAY && i < ds->count; i++) {
    char sub[LIB_AT + 16];
    snprintf(sub, sizeof sub, "%s/%d", at, i);
    uint64_t de, ds_;
    int dn = 0;
    if (!walk_device(w, &ds->items[i], sub, &de, &ds_, &dn)) {
      return 0;
    }
    e = feed_u64(e, de);
    s = feed_u64(s, ds_);
    n += dn;
  }
  *exact = e;
  *shape = s;
  *devices = n;
  return 1;
}

/* whether a run can hold it: an effect of ours (a rack is made round the
 * run; an instrument, a MIDI effect or a plugin not here can't be in one) */
static int run_effect(const CTUI_JSON *v) {
  const char *id = ctui_json_str(ctui_json_get(v, "type"), "");
  const DAW_DEVICE_TYPE *t = daw_device_type(id);
  /* (a monitor shapes nothing: no part of a sound to reuse) */
  return t && !t->monitor &&
         (t->role == DAW_ROLE_EFFECT || !strcmp(id, DAW_EFFECT_RACK));
}

/* a fold of [first, first + len) of a chain's hashes */
static uint64_t fold(const uint64_t *h, size_t first, size_t len) {
  uint64_t f = FNV_BASIS;
  for (size_t i = 0; i < len; i++) {
    f = feed_u64(f, h[first + i]);
  }
  return f;
}

/* the chain's runs of effects as nodes (the chain's own hashes refolded:
 * a run's shape is a whole chain's of the same devices) */
static int walk_runs(WALK *w, const CTUI_JSON *chain, const char *at) {
  const CTUI_JSON *ds = ctui_json_get(chain, "devices");
  const size_t n = ds && ds->type == CTUI_JSON_ARRAY ? (size_t)ds->count : 0;
  uint64_t *exact = malloc((n + 1) * sizeof(*exact));
  uint64_t *shape = malloc((n + 1) * sizeof(*shape));
  int *devs = malloc((n + 1) * sizeof(*devs));
  WALK quiet = {.track = w->track}; /* the devices are nodes already */
  int ok = exact && shape && devs;
  for (size_t i = 0; ok && i < n; i++) {
    char sub[LIB_AT + 16];
    snprintf(sub, sizeof sub, "%.*s/%zu", LIB_AT - 24, at, i);
    ok =
        walk_device(&quiet, &ds->items[i], sub, &exact[i], &shape[i], &devs[i]);
  }
  for (size_t i = 0; i < quiet.count; i++) {
    free(quiet.n[i].name);
    free(quiet.n[i].type);
  }
  free(quiet.n);
  for (size_t i = 0; ok && i < n; i++) {
    int total = 0;
    for (size_t len = 1; ok && len <= RUN_MAX && i + len <= n; len++) {
      if (!run_effect(&ds->items[i + len - 1])) {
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
                       .parent = i + len < n ? fold(shape, i, len + 1) : 0,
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
  char file[4200], err[256];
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
  const CTUI_JSON *tv = ctui_json_get(root, "tracks");
  for (int i = 0; ok && tv && tv->type == CTUI_JSON_ARRAY && i < tv->count;
       i++) {
    const CTUI_JSON *t = &tv->items[i];
    w.track = ctui_json_str(ctui_json_get(t, "name"), "");
    char at[LIB_AT];
    snprintf(at, sizeof at, "%d", i);
    const size_t first = w.count;
    uint64_t e, s;
    int n = 0;
    ok = walk_chain(&w, ctui_json_get(t, "chain"), at, &e, &s, &n);
    if (ok) {
      ok = walk_runs(&w, ctui_json_get(t, "chain"), at);
    }
    if (ok && n >= 2) {
      adopt(&w, first, s);
      LIB_NODE node = {
          .kind = DAW_LIB_TRACK, .exact = e, .shape = s, .devices = n};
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
  if (ok && master) { /* its racks and devices; no track to bring */
    uint64_t e, s;
    int n = 0;
    ok = walk_chain(&w, master, "m", &e, &s, &n);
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

static uint64_t hex(const CTUI_JSON *v) {
  return strtoull(ctui_json_str(v, "0"), NULL, 16);
}

/* the cache's entry for a project into lp; 0 when it's not there or not
 * of that mtime and size */
static int from_cache(const CTUI_JSON *root, LIB_PROJECT *lp) {
  const CTUI_JSON *ps = ctui_json_get(root, "projects");
  for (int i = 0; ps && ps->type == CTUI_JSON_ARRAY && i < ps->count; i++) {
    const CTUI_JSON *e = &ps->items[i];
    if (strcmp(ctui_json_str(ctui_json_get(e, "dir"), ""), lp->dir) ||
        ctui_json_llong(ctui_json_get(e, "mtime"), -1) != lp->mtime ||
        ctui_json_llong(ctui_json_get(e, "size"), -1) != lp->size) {
      continue;
    }
    const CTUI_JSON *ns = ctui_json_get(e, "nodes");
    const int n = ns && ns->type == CTUI_JSON_ARRAY ? ns->count : 0;
    lp->nodes = calloc((size_t)n + 1, sizeof(*lp->nodes));
    if (!lp->nodes) {
      return 0;
    }
    for (int k = 0; k < n; k++) {
      const CTUI_JSON *v = &ns->items[k];
      LIB_NODE *nd = &lp->nodes[lp->n_nodes];
      if (v->type != CTUI_JSON_ARRAY || v->count != 10) {
        continue;
      }
      nd->kind = (DAW_LIB_KIND)ctui_json_int(&v->items[0], 0);
      nd->exact = hex(&v->items[1]);
      nd->shape = hex(&v->items[2]);
      nd->parent = hex(&v->items[3]);
      nd->devices = ctui_json_int(&v->items[4], 1);
      snprintf(nd->at, sizeof nd->at, "%s", ctui_json_str(&v->items[5], ""));
      nd->name = strdup(ctui_json_str(&v->items[6], ""));
      const char *ty = ctui_json_str(&v->items[7], "");
      nd->type = ty[0] ? strdup(ty) : NULL;
      nd->run = ctui_json_int(&v->items[8], 0);
      nd->parent2 = hex(&v->items[9]);
      if (nd->name && nd->kind < DAW_LIB_KINDS) {
        lp->n_nodes++;
      } else {
        free(nd->name);
        free(nd->type);
      }
    }
    return 1;
  }
  return 0;
}

static void write_cache(const char *cache, const LIB_PROJECT *ps, size_t n) {
  CTUI_BUF b = {0};
  ctui_buf_printf(&b, "{\"version\": %d, \"projects\": [", CACHE_VERSION);
  for (size_t i = 0; i < n; i++) {
    const LIB_PROJECT *lp = &ps[i];
    ctui_buf_printf(&b, "%s\n{\"dir\": ", i ? "," : "");
    ctui_json_quote(&b, lp->dir);
    ctui_buf_printf(&b, ", \"mtime\": %lld, \"size\": %lld, \"nodes\": [",
                    (long long)lp->mtime, (long long)lp->size);
    for (size_t k = 0; k < lp->n_nodes; k++) {
      const LIB_NODE *nd = &lp->nodes[k];
      ctui_buf_printf(&b,
                      "%s[%d, \"%" PRIx64 "\", \"%" PRIx64 "\", \"%" PRIx64
                      "\", %d, \"%s\", ",
                      k ? ",\n" : "\n", (int)nd->kind, nd->exact, nd->shape,
                      nd->parent, nd->devices, nd->at);
      ctui_json_quote(&b, nd->name);
      ctui_buf_printf(&b, ", ");
      ctui_json_quote(&b, nd->type ? nd->type : "");
      ctui_buf_printf(&b, ", %d, \"%" PRIx64 "\"]", nd->run, nd->parent2);
    }
    ctui_buf_printf(&b, "]}");
  }
  ctui_buf_printf(&b, "]}\n");
  char dir[4096], err[256];
  snprintf(dir, sizeof dir, "%s", cache);
  char *slash = strrchr(dir, '/');
  if (slash) {
    *slash = '\0';
    daw_file_mkdirs(dir);
  }
  if (b.s) {
    daw_file_put(cache, b.s, err, sizeof err);
  }
  free(b.s);
}

int daw_library_cache(char *out, size_t cap) {
  const char *xdg = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
  const int n =
      xdg && xdg[0] ? snprintf(out, cap, "%s/ctui-daw/library.json", xdg)
      : home ? snprintf(out, cap, "%s/.cache/ctui-daw/library.json", home)
             : -1;
  return n > 0 && (size_t)n < cap;
}

/* --- the projects --------------------------------------------------------- */

typedef struct {
  LIB_PROJECT *p;
  size_t n, cap;
} FOUND;

static int found_add(FOUND *f, const char *dir, const struct stat *st) {
  if (!daw_project_grow(&f->p, &f->cap, f->n, sizeof(*f->p))) {
    return 0;
  }
  char *d = strdup(dir);
  if (!d) {
    return 0;
  }
  f->p[f->n++] = (LIB_PROJECT){
      .dir = d, .mtime = (int64_t)st->st_mtime, .size = (int64_t)st->st_size};
  return 1;
}

/* the projects in dir, a group's below it (depth more levels) */
static void find_projects(FOUND *f, const char *dir, int depth) {
  DIR *d = opendir(dir);
  struct dirent *e;
  while (d && (e = readdir(d))) {
    if (e->d_name[0] == '.') {
      continue;
    }
    char sub[4096], file[4200];
    struct stat st;
    snprintf(sub, sizeof sub, "%s/%s", dir, e->d_name);
    snprintf(file, sizeof file, "%s/%s", sub, FILE_NAME);
    if (!stat(file, &st)) {
      if (!found_add(f, sub, &st)) {
        break;
      }
    } else if (depth > 0 && !stat(sub, &st) && S_ISDIR(st.st_mode)) {
      find_projects(f, sub, depth - 1);
    }
  }
  if (d) {
    closedir(d);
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
  const LIB_NODE *x = ((const REF *)a)->n, *y = ((const REF *)b)->n;
  if (x->kind != y->kind) {
    return x->kind < y->kind ? -1 : 1;
  }
  if (x->shape != y->shape) {
    return x->shape < y->shape ? -1 : 1;
  }
  return x->exact < y->exact ? -1 : x->exact > y->exact;
}

static int by_score(const void *a, const void *b) {
  const double x = ((const DAW_LIB_CANDIDATE *)a)->score,
               y = ((const DAW_LIB_CANDIDATE *)b)->score;
  return x > y ? -1 : x < y;
}

static int by_same(const void *a, const void *b) {
  const DAW_LIB_USE *x = a, *y = b;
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
    const size_t n = strlen(WORDS[i]);
    if (!strncmp(name, WORDS[i], n) &&
        strspn(name + n, "0123456789") == strlen(name + n)) {
      return 1;
    }
  }
  return 0;
}

/* the name most of a group's uses have, the generic ones last */
static const char *common_name(const REF *r, size_t n) {
  const char *best = NULL;
  size_t most = 0;
  for (size_t i = 0; i < n; i++) {
    size_t same = 0;
    for (size_t k = 0; k < n; k++) {
      same += !strcmp(r[i].n->name, r[k].n->name);
    }
    if (!generic(r[i].n->name)) {
      same += n; /* before any generic one */
    }
    if (same > most) {
      most = same;
      best = r[i].n->name;
    }
  }
  return best ? best : "";
}

static size_t count_projects(const REF *r, size_t n) {
  size_t count = 0;
  for (size_t i = 0; i < n; i++) {
    size_t k = 0;
    while (k < i && r[k].project != r[i].project) {
      k++;
    }
    count += k == i;
  }
  return count;
}

/* the group r[0..n) as candidate c; 0 out of memory */
static int candidate(DAW_LIB_CANDIDATE *c, const REF *r, size_t n,
                     size_t projects) {
  c->kind = r[0].n->kind;
  c->name = strdup(common_name(r, n));
  c->type = r[0].n->type;
  c->shape = r[0].n->shape;
  c->devices = r[0].n->devices;
  c->n_projects = projects;
  c->score = (double)projects * log2(1.0 + c->devices);
  c->uses = malloc(n * sizeof(*c->uses));
  c->n_uses = n;
  if (!c->name || !c->uses) {
    return 0;
  }
  for (size_t i = 0; i < n;) {
    size_t e = i;
    while (e < n && r[e].n->exact == r[i].n->exact) {
      e++;
    }
    c->n_variants++;
    for (size_t k = i; k < e; k++) {
      c->uses[k] = (DAW_LIB_USE){r[k].project->dir, r[k].n->name,  r[k].n->at,
                                 r[k].n->run,       r[k].n->exact, e - i};
    }
    i = e;
  }
  qsort(c->uses, n, sizeof(*c->uses), by_same);
  return 1;
}

/* whether a candidate of its shape holds every use of this group, in as
 * many projects: then this one's only ever a part of it */
static int part_of_bigger(const DAW_LIB_CANDIDATE *cs, size_t n, const REF *r,
                          size_t count, size_t projects) {
  for (int side = 0; side < 2; side++) {
    const uint64_t parent = side ? r[0].n->parent2 : r[0].n->parent;
    int all = parent != 0;
    for (size_t i = 1; all && i < count; i++) {
      all = (side ? r[i].n->parent2 : r[i].n->parent) == parent;
    }
    for (size_t i = 0; all && i < n; i++) {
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
  const GROUP *x = a, *y = b;
  return x->devices > y->devices ? -1 : x->devices < y->devices;
}

static int make_candidates(DAW_LIBRARY *l, const LIB_PROJECT *ps, size_t np) {
  size_t total = 0;
  for (size_t i = 0; i < np; i++) {
    total += ps[i].n_nodes;
  }
  REF *r = malloc((total + 1) * sizeof(*r));
  if (!r) {
    return 0;
  }
  size_t n = 0;
  for (size_t i = 0; i < np; i++) {
    for (size_t k = 0; k < ps[i].n_nodes; k++) {
      r[n++] = (REF){&ps[i].nodes[k], &ps[i]};
    }
  }
  qsort(r, n, sizeof *r, by_shape);
  /* the groups, biggest first: a part after what it's in */
  GROUP *g = malloc((n + 1) * sizeof(*g));
  size_t n_groups = 0;
  for (size_t i = 0; g && i < n;) {
    size_t e = i;
    while (e < n && r[e].n->kind == r[i].n->kind &&
           r[e].n->shape == r[i].n->shape) {
      e++;
    }
    g[n_groups++] = (GROUP){i, e - i, r[i].n->devices};
    i = e;
  }
  if (!g) {
    free(r);
    return 0;
  }
  qsort(g, n_groups, sizeof(*g), by_devices);
  size_t cap = 0;
  int ok = 1;
  for (size_t i = 0; ok && i < n_groups; i++) {
    const REF *first = &r[g[i].at];
    const size_t projects = count_projects(first, g[i].n);
    if (projects >= 2 && !part_of_bigger(l->c, l->n, first, g[i].n, projects)) {
      ok = daw_project_grow(&l->c, &cap, l->n, sizeof(*l->c));
      if (ok) {
        memset(&l->c[l->n], 0, sizeof(*l->c));
        ok = candidate(&l->c[l->n], first, g[i].n, projects);
        l->n += ok;
      }
    }
  }
  free(g);
  free(r);
  if (l->n) {
    qsort(l->c, l->n, sizeof(*l->c), by_score);
  }
  return ok;
}

DAW_LIBRARY *daw_library_scan(const char *root, const char *cache, char *err,
                              size_t errlen) {
  struct stat st;
  if (stat(root, &st) || !S_ISDIR(st.st_mode)) {
    snprintf(err, errlen, "%s: not a folder", root);
    return NULL;
  }
  DAW_LIBRARY *l = calloc(1, sizeof(*l));
  DAW_LIB_NODES *nodes = calloc(1, sizeof(*nodes));
  if (!l || !nodes) {
    free(l);
    free(nodes);
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  l->nodes = nodes;
  FOUND f = {0};
  find_projects(&f, root, 1);
  if (f.n) {
    qsort(f.p, f.n, sizeof(*f.p), by_dir);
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
  for (size_t i = 0; i < f.n; i++) {
    LIB_PROJECT lp = f.p[i];
    if (!(old && from_cache(old, &lp))) {
      l->read++;
      if (!hash_project(lp.dir, &lp)) {
        project_clear(&lp);
        continue;
      }
    }
    f.p[kept++] = lp;
  }
  ctui_json_free(old);
  nodes->project = f.p;
  nodes->n = kept;
  l->projects = kept;
  if (cache && l->read) {
    write_cache(cache, f.p, kept);
  }
  if (!make_candidates(l, f.p, kept)) {
    daw_library_free(l);
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  return l;
}

void daw_library_free(DAW_LIBRARY *l) {
  if (!l) {
    return;
  }
  for (size_t i = 0; i < l->n; i++) {
    free(l->c[i].name);
    free(l->c[i].uses);
  }
  free(l->c);
  for (size_t i = 0; l->nodes && i < l->nodes->n; i++) {
    project_clear(&l->nodes->project[i]);
  }
  if (l->nodes) {
    free(l->nodes->project);
    free(l->nodes);
  }
  free(l);
}
