#define _GNU_SOURCE

#include "plugins.h"

#include "engine/automation.h"
#include "engine/control.h"

#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vst3_bundle.h"
#include "vst3dev.h"
#include "vst3host.h"
#include "vstpreset.h"

static struct {
  int ready;
  char helper[4096], cache[4096];
  DAW_VST3_PLUGINS list;   /* what's shown: the cache's, then the scan's */
  DAW_DEVICE_TYPE **types; /* added, freed at fini */
  size_t n_types, cap_types;
  DAW_VST3_HOST live, offline;
  /* the scan behind */
  pthread_t thread;
  int running;
  _Atomic int done;
  DAW_VST3_PLUGINS found;
} g;

/* every class of l not known yet added as a type; the number added */
static int add_types(const DAW_VST3_PLUGINS *l) {
  int n = 0;
  for (uint32_t i = 0; i < l->n; i++) {
    for (uint32_t k = 0; k < l->bundles[i].n_classes; k++) {
      const DAW_VST3_CLASS *c = &l->bundles[i].classes[k];
      char id[64];
      snprintf(id, sizeof id, "%s%s", DAW_VST3_TYPE_PREFIX, c->cid);
      if (c->error || daw_device_type(id)) {
        continue;
      }
      if (g.n_types == g.cap_types) {
        size_t cap = g.cap_types ? g.cap_types * 2 : 64;
        DAW_DEVICE_TYPE **t = realloc(g.types, cap * sizeof(*t));
        if (!t) {
          return n;
        }
        g.types = t;
        g.cap_types = cap;
      }
      DAW_DEVICE_TYPE *t = daw_vst3_type_new(&l->bundles[i], c);
      if (t && daw_device_type_add(t)) {
        g.types[g.n_types++] = t;
        n++;
      } else {
        daw_vst3_type_free(t);
      }
    }
  }
  return n;
}

static int scan(DAW_VST3_PLUGINS *out, int cache_only) {
  char **dirs = daw_vst3_search_paths();
  char **bundles = daw_vst3_find((const char *const *)dirs);
  DAW_VST3_SCAN_OPTS o = {g.helper, g.cache[0] ? g.cache : NULL, 0, cache_only};
  int ok = daw_vst3_scan_bundles(out, (const char *const *)bundles, &o, NULL);
  daw_vst3_list_free(bundles);
  daw_vst3_list_free(dirs);
  return ok;
}

int daw_plugins_init(void) {
  if (g.ready) {
    return g.n_types > 0;
  }
  memset(&g, 0, sizeof g);
  g.live.deadline = 1.0;
  g.live.behind = 1; /* the screen doesn't wait for a plugin (u1d) */
  g.offline.offline = 1;
  if (!daw_vst3_helper_path(g.helper, sizeof g.helper)) {
    return 0;
  }
  snprintf(g.live.helper, sizeof g.live.helper, "%s", g.helper);
  snprintf(g.offline.helper, sizeof g.offline.helper, "%s", g.helper);
  if (!daw_vst3_cache_path(g.cache, sizeof g.cache)) {
    g.cache[0] = 0;
  }
  g.ready = 1;
  if (g.cache[0] && scan(&g.list, 1)) {
    add_types(&g.list);
  }
  return g.n_types > 0;
}

static void *rescan_thread(void *arg) {
  (void)arg;
  scan(&g.found, 0);
  atomic_store_explicit(&g.done, 1, memory_order_release);
  return NULL;
}

int daw_plugins_rescan(void) {
  if (!g.ready || g.running) {
    return 0;
  }
  atomic_store(&g.done, 0);
  memset(&g.found, 0, sizeof g.found);
  if (pthread_create(&g.thread, NULL, rescan_thread, NULL) != 0) {
    return 0;
  }
  g.running = 1;
  return 1;
}

int daw_plugins_scanning(void) { return g.running; }

int daw_plugins_poll(void) {
  if (!g.running || !atomic_load_explicit(&g.done, memory_order_acquire)) {
    return 0;
  }
  pthread_join(g.thread, NULL);
  g.running = 0;
  /* the types made from the old list are copies: it can go */
  daw_vst3_plugins_free(&g.list);
  g.list = g.found;
  memset(&g.found, 0, sizeof g.found);
  add_types(&g.list);
  return 1;
}

void daw_plugins_wait(void) {
  if (g.running) {
    pthread_join(g.thread, NULL);
    atomic_store(&g.done, 1);
    /* joined: poll's join of a joined thread is skipped */
    g.running = 0;
    daw_vst3_plugins_free(&g.list);
    g.list = g.found;
    memset(&g.found, 0, sizeof g.found);
    add_types(&g.list);
  }
}

const DAW_VST3_PLUGINS *daw_plugins_list(void) { return &g.list; }

void daw_plugins_fini(void) {
  if (g.running) {
    pthread_join(g.thread, NULL);
    daw_vst3_plugins_free(&g.found);
  }
  for (size_t i = 0; i < g.n_types; i++) {
    daw_device_type_remove(g.types[i]);
    daw_vst3_type_free(g.types[i]);
  }
  free(g.types);
  daw_vst3_plugins_free(&g.list);
  memset(&g, 0, sizeof g);
}

void daw_plugins_bridge(DAW_HOST *h, int offline) {
  if (!g.ready) {
    daw_plugins_init();
  }
  if (!g.helper[0]) {
    return; /* no helper: bridged devices stay silent */
  }
  h->bridge_open = daw_vst3_bridge_open;
  h->bridge_close = daw_vst3_bridge_close;
  h->bridge_user = offline ? &g.offline : &g.live;
}

const char *daw_plugins_error(int offline) {
  return offline ? g.offline.error : g.live.error;
}

/* --- adopting ------------------------------------------------------------- */

static int adopt_chain(DAW_PROJECT *p, const DAW_PLAN *pl, DAW_CHAIN *c);

static int adopt_device(DAW_PROJECT *p, const DAW_PLAN *pl, DAW_DEVICE *d) {
  int n = 0;
  for (size_t i = 0; i < d->n_chains; i++) {
    n += adopt_chain(p, pl, d->chains[i]);
  }
  for (size_t i = 0; i < d->n_returns; i++) {
    n += adopt_chain(p, pl, d->returns[i]);
  }
  DAW_BRIDGE_DATA *bd = (DAW_BRIDGE_DATA *)d->data;
  if (!d->type->plugin || !bd || !bd->fresh) {
    return n;
  }
  void *st = (void *)daw_plan_state(pl, d->id);
  DAW_BRIDGE *b = st ? daw_bridge_of(st) : NULL;
  if (!b || !daw_vst3_bridge_get_params(b, d->type, d->params)) {
    return n; /* not loaded: still the plugin's own to read */
  }
  void *blob = NULL;
  size_t len = 0;
  if (daw_vst3_bridge_get_state(b, &blob, &len)) {
    free(bd->state);
    bd->state = blob;
    bd->state_len = len;
  }
  bd->fresh = 0;
  /* the plan's copy as the model's now: no change to send */
  for (uint32_t i = 0; i < d->type->n_params; i++) {
    daw_plan_shadow((DAW_PLAN *)pl, d->id, i, d->params[i]);
  }
  (void)p;
  return n + 1;
}

static int adopt_chain(DAW_PROJECT *p, const DAW_PLAN *pl, DAW_CHAIN *c) {
  int n = 0;
  for (size_t i = 0; i < c->n_devices; i++) {
    n += adopt_device(p, pl, c->devices[i]);
  }
  return n;
}

int daw_plugins_adopt(DAW_PROJECT *p, const DAW_PLAN *pl) {
  if (!pl) {
    return 0;
  }
  int n = adopt_chain(p, pl, &p->master);
  for (size_t i = 0; i < p->n_tracks; i++) {
    n += adopt_chain(p, pl, &p->tracks[i]->chain);
  }
  return n;
}

/* --- keeping their states ------------------------------------------------ */

/* whether b's helper is gone: told by a block, or seen at once (a
 * transport stopped plays none) */
static int dead(DAW_BRIDGE *b) {
  return atomic_load(&b->dead) || (b->ops->gone && b->ops->gone(b));
}

/* b's state asked, unless its helper's gone; 1 asked */
static int keep_ask(DAW_BRIDGE *b, const DAW_BRIDGE_DATA *bd) {
  return b && !dead(b) && !bd->fresh && daw_vst3_bridge_state_ask(b);
}

/* the state asked taken into bd, by deadline; 1 taken */
static int keep_take(DAW_BRIDGE *b, DAW_BRIDGE_DATA *bd, int64_t deadline) {
  void *blob = NULL;
  size_t len = 0;
  if (!daw_vst3_bridge_state_take(b, deadline, &blob, &len)) {
    return 0;
  }
  free(bd->state);
  bd->state = blob;
  bd->state_len = len;
  return 1;
}

/* b's state into bd, unless its helper's gone; 1 taken */
static int keep(DAW_BRIDGE *b, DAW_BRIDGE_DATA *bd) {
  return keep_ask(b, bd) && keep_take(b, bd, daw_vst3_deadline(10000));
}

/* instance i of pl's bridge and data, if it's one whose state is kept */
static DAW_BRIDGE *kept(DAW_PROJECT *p, const DAW_PLAN *pl, size_t i, int all,
                        DAW_BRIDGE_DATA **bd) {
  uint32_t id;
  const DAW_DEVICE_TYPE *t;
  const void *data;
  void *st = daw_plan_instance(pl, i, &id, &t, &data);
  if (!t->plugin || !data) {
    return NULL;
  }
  const DAW_DEVICE *d = daw_project_device(p, id);
  *bd = (DAW_BRIDGE_DATA *)data;
  return all || !d || d->data != data || d->type != t ? daw_bridge_of(st)
                                                      : NULL;
}

int daw_plugins_keep(DAW_PROJECT *p, const DAW_PLAN *pl, int all) {
  const size_t n = pl ? daw_plan_instances(pl) : 0;
  DAW_BRIDGE_DATA *bd;
  /* all asked first, then each taken: the helpers answer side by side,
   * the wait the slowest's (u1e), 10 s at most for all */
  char *asked = n ? calloc(n, 1) : NULL;
  for (size_t i = 0; asked && i < n; i++) {
    DAW_BRIDGE *b = kept(p, pl, i, all, &bd);
    asked[i] = (char)(b && keep_ask(b, bd));
  }
  const int64_t end = daw_vst3_deadline(10000);
  int taken = 0;
  for (size_t i = 0; i < n; i++) {
    DAW_BRIDGE *b = kept(p, pl, i, all, &bd);
    if (b && (asked ? asked[i] : keep_ask(b, bd))) {
      taken += keep_take(b, bd, end);
    }
  }
  free(asked);
  return taken;
}

int daw_plugins_keep_device(DAW_DEVICE *d, const DAW_PLAN *pl) {
  void *st = d->type->plugin && d->data && pl
                 ? (void *)daw_plan_state(pl, d->id)
                 : NULL;
  return st && keep(daw_bridge_of(st), (DAW_BRIDGE_DATA *)d->data);
}

typedef struct {
  const DAW_PLAN *pl;
  const DAW_DEVICE *last;
  int ready, loading, failed;
} SETTLE;

static void settle_chain(SETTLE *x, const DAW_CHAIN *c) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      settle_chain(x, daw_rack_inner(d, k));
    }
    void *st = d->type->plugin ? (void *)daw_plan_state(x->pl, d->id) : NULL;
    DAW_BRIDGE *b = st ? daw_bridge_of(st) : NULL;
    if (!b || atomic_load(&b->ready)) {
      continue;
    }
    const int was_dead = (int)atomic_load(&b->dead);
    const int r = daw_vst3_bridge_settle(b);
    if (r == 1) {
      x->ready++;
      x->last = d;
    } else if (r == 0) {
      x->loading++;
    } else if (!was_dead) {
      x->failed++;
    }
  }
}

int daw_plugins_settle(const DAW_PROJECT *p, const DAW_PLAN *pl,
                       const DAW_DEVICE **last, int *loading, int *failed) {
  SETTLE x = {pl, NULL, 0, 0, 0};
  if (pl) {
    settle_chain(&x, &p->master);
    for (size_t i = 0; i < p->n_tracks; i++) {
      settle_chain(&x, &p->tracks[i]->chain);
    }
  }
  if (last) {
    *last = x.last;
  }
  if (loading) {
    *loading = x.loading;
  }
  if (failed) {
    *failed = x.failed;
  }
  return x.ready;
}

DAW_PLUGIN_STATUS daw_plugins_status(const DAW_DEVICE *d, const DAW_PLAN *pl,
                                     uint32_t *latency) {
  const void *st = d->type->plugin && pl ? daw_plan_state(pl, d->id) : NULL;
  if (latency) {
    *latency = 0;
  }
  if (!st) {
    return DAW_PLUGIN_NONE;
  }
  DAW_BRIDGE *b = daw_bridge_of((void *)st);
  if (!b) {
    return DAW_PLUGIN_FAILED;
  }
  if (!atomic_load(&b->ready)) {
    return atomic_load(&b->dead) ? DAW_PLUGIN_FAILED : DAW_PLUGIN_LOADING;
  }
  if (dead(b)) {
    return DAW_PLUGIN_CRASHED;
  }
  if (latency) {
    *latency = b->shm->latency;
  }
  return DAW_PLUGIN_RUNNING;
}

int daw_plugins_restart(DAW_PROJECT *p, DAW_DEVICE *d) {
  if (!d->type->plugin) {
    return 0;
  }
  const DAW_BRIDGE_DATA *old = d->data;
  DAW_BRIDGE_DATA *bd =
      daw_bridge_data_add(p, old ? old->state : NULL, old ? old->state_len : 0);
  if (!bd) {
    return 0;
  }
  /* never adopted (it crashed first): its values still its own to read */
  bd->fresh = old && old->fresh;
  d->data = bd;
  return 1;
}

/* --- placeholders loaded -------------------------------------------------- */

#define MAX_STATE (256u << 20)

static void line(char *report, size_t cap, const char *fmt, const char *a,
                 const char *b) {
  size_t used = report ? strlen(report) : 0;
  if (report && used < cap) {
    snprintf(report + used, cap - used, fmt, a, b);
  }
}

/* a file's bytes (malloc'd), NULL if it won't read */
static void *slurp(const char *path, size_t *len) {
  FILE *f = fopen(path, "rb");
  long n = -1;
  if (f && !fseek(f, 0, SEEK_END)) {
    n = ftell(f);
    rewind(f);
  }
  void *d =
      n >= 0 && (unsigned long)n <= MAX_STATE ? malloc((size_t)n + 1) : NULL;
  if (d && fread(d, 1, (size_t)n, f) != (size_t)n) {
    free(d);
    d = NULL;
  }
  if (f) {
    fclose(f);
  }
  *len = (size_t)n;
  return d;
}

/* pl's state as a blob: a .vst3state as it is, a .vstpreset's chunks */
static void *placeholder_state(const DAW_PLUGIN *pl, size_t *len, char *report,
                               size_t cap) {
  size_t n;
  void *d = slurp(pl->state, &n), *blob = NULL;
  const size_t e = strlen(pl->state), x = strlen(".vst3state");
  if (!d) {
    line(report, cap, "%s: its state won't read (%s)\n", pl->name, pl->state);
  } else if (e > x && !strcmp(pl->state + e - x, ".vst3state")) {
    blob = d;
    *len = n;
    d = NULL;
  } else if (!daw_vstpreset_read(d, n, NULL, &blob, len)) {
    line(report, cap, "%s: its state isn't a VST3 preset (%s)\n", pl->name,
         pl->state);
  }
  free(d);
  return blob;
}

/* "vst3." and the class id as hex, upper case (a .dawproject may write
 * it otherwise); 0 if it isn't one */
static int type_id(const char *cid, char *out, size_t cap) {
  size_t n = strlen(DAW_VST3_TYPE_PREFIX), k = 0;
  if (cap < n + 33) {
    return 0;
  }
  memcpy(out, DAW_VST3_TYPE_PREFIX, n);
  for (const char *c = cid; *c; c++) {
    if (isxdigit((unsigned char)*c)) {
      if (k == 32) {
        return 0;
      }
      out[n + k++] = (char)toupper((unsigned char)*c);
    } else if (*c != '-' && *c != '{' && *c != '}' && *c != ' ') {
      return 0;
    }
  }
  out[n + k] = 0;
  return k == 32;
}

static int resolve_chain(DAW_PROJECT *p, DAW_CHAIN *c, char *report,
                         size_t cap);

static int resolve_at(DAW_PROJECT *p, DAW_CHAIN *c, size_t at, char *report,
                      size_t cap) {
  DAW_DEVICE *old = c->devices[at];
  int n = 0;
  for (size_t k = 0; k < daw_rack_inner_n(old); k++) {
    n += resolve_chain(p, daw_rack_inner(old, k), report, cap);
  }
  const DAW_PLUGIN *pl = daw_device_missing(old) ? old->data : NULL;
  char id[64];
  if (!pl || strcmp(pl->format, "vst3") || !type_id(pl->id, id, sizeof id) ||
      !daw_device_type(id)) {
    return n;
  }
  size_t len = 0;
  void *st = pl->state && pl->state[0]
                 ? placeholder_state(pl, &len, report, cap)
                 : NULL;
  DAW_BRIDGE_DATA *bd = daw_bridge_data_add(p, st, len);
  free(st);
  DAW_DEVICE *d = bd ? daw_chain_insert(c, at, id) : NULL;
  if (!d) {
    return n;
  }
  bd->fresh = 1; /* its values the state's: read back from the instance */
  d->data = bd;
  d->bypass = old->bypass;
  memcpy(d->input, old->input, sizeof d->input);
  /* its lanes onto the plugin: by the parameter's index (an import's) or
   * by its id (a file's, read while the plugin wasn't scanned); an id
   * this plugin hasn't is left inert, as a file's would be */
  for (size_t i = 0; i < p->n_tracks; i++) {
    for (size_t k = 0; k < p->tracks[i]->n_envs; k++) {
      DAW_ENVELOPE *e = p->tracks[i]->envs[k];
      if (e->kind == DAW_AUTO_DEVICE && e->device == old->id) {
        e->device = d->id;
        if (e->by_id) {
          const int idx = daw_param_by_id(d->type, e->param);
          e->param = idx >= 0 ? (uint32_t)idx : UINT32_MAX;
          e->by_id = 0;
        }
      }
    }
  }
  /* the rest by its id: macros, modulators, learned controllers; its
   * knobs as picked */
  daw_control_rebind(p, old->id, d);
  for (size_t i = 0; pl->configured && i < pl->n_shown; i++) {
    const int idx = daw_param_by_id(d->type, pl->shown[i]);
    if (idx >= 0 && daw_device_shown(d, (uint32_t)idx) < 0 &&
        !daw_device_show(d, (uint32_t)idx, 1)) {
      break; /* out of memory: the knobs as the plugin starts them */
    }
  }
  d->configured = pl->configured;
  daw_chain_remove(c, at + 1);
  return n + 1;
}

static int resolve_chain(DAW_PROJECT *p, DAW_CHAIN *c, char *report,
                         size_t cap) {
  int n = 0;
  for (size_t i = 0; i < c->n_devices; i++) {
    n += resolve_at(p, c, i, report, cap);
  }
  return n;
}

int daw_plugins_resolve(DAW_PROJECT *p, char *report, size_t cap) {
  int n = resolve_chain(p, &p->master, report, cap);
  for (size_t i = 0; i < p->n_tracks; i++) {
    n += resolve_chain(p, &p->tracks[i]->chain, report, cap);
  }
  return n;
}

/* --- editors -------------------------------------------------------------- */

static DAW_BRIDGE *running(const DAW_DEVICE *d, const DAW_PLAN *pl) {
  void *st = d->type->plugin && pl ? (void *)daw_plan_state(pl, d->id) : NULL;
  DAW_BRIDGE *b = st ? daw_bridge_of(st) : NULL;
  return b && !dead(b) ? b : NULL;
}

int daw_plugins_editor(const DAW_DEVICE *d, const DAW_PLAN *pl, int show,
                       const char *title, char *err, size_t cap) {
  DAW_BRIDGE *b = running(d, pl);
  if (!b) {
    snprintf(err, cap, "it isn't running");
    return 0;
  }
  return daw_vst3_bridge_editor(b, show, title, NULL, NULL, NULL, err, cap);
}

int daw_plugins_editor_shown(const DAW_DEVICE *d, const DAW_PLAN *pl) {
  DAW_BRIDGE *b = running(d, pl);
  return b && daw_vst3_bridge_editor_shown(b);
}

int daw_plugins_events(const DAW_PLAN *pl,
                       void (*fn)(void *user, uint32_t device,
                                  const DAW_VST3_EVENT *ev),
                       void *user) {
  int total = 0;
  for (size_t i = 0; pl && i < daw_plan_instances(pl); i++) {
    uint32_t id;
    const DAW_DEVICE_TYPE *t;
    const void *data;
    void *st = daw_plan_instance(pl, i, &id, &t, &data);
    DAW_BRIDGE *b = t->plugin ? daw_bridge_of(st) : NULL;
    DAW_VST3_EVENT ev[32];
    int n;
    while (b && !dead(b) && (n = daw_vst3_bridge_events(b, ev, 32)) > 0) {
      for (int k = 0; k < n; k++) {
        fn(user, id, &ev[k]);
      }
      total += n;
    }
  }
  return total;
}

int daw_plugins_param(const DAW_DEVICE *d, uint32_t id, double norm,
                      uint32_t *index, float *plain) {
  const DAW_BRIDGE_PLUGIN *pl = d->type->plugin;
  for (uint32_t i = 0; pl && i < pl->n_params; i++) {
    if (pl->ids[i] == id) {
      norm = norm < 0 ? 0 : norm > 1 ? 1 : norm;
      *index = i;
      *plain = pl->steps[i] > 0 ? (float)floor(norm * pl->steps[i] + 0.5)
                                : (float)norm;
      return 1;
    }
  }
  return 0;
}

int daw_plugins_reread(DAW_DEVICE *d, const DAW_PLAN *pl) {
  DAW_BRIDGE *b = running(d, pl);
  if (!b || !daw_vst3_bridge_get_params(b, d->type, d->params)) {
    return 0;
  }
  for (uint32_t i = 0; i < d->type->n_params; i++) {
    daw_plan_shadow((DAW_PLAN *)pl, d->id, i, d->params[i]);
  }
  keep(b, (DAW_BRIDGE_DATA *)d->data);
  return 1;
}
