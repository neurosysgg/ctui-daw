#define _GNU_SOURCE

#include "plugins.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vst3_bundle.h"
#include "vst3dev.h"
#include "vst3host.h"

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

/* b's state into bd, unless its helper's gone; 1 taken */
static int keep(DAW_BRIDGE *b, DAW_BRIDGE_DATA *bd) {
  void *blob = NULL;
  size_t len = 0;
  if (!b || dead(b) || bd->fresh ||
      !daw_vst3_bridge_get_state(b, &blob, &len)) {
    return 0;
  }
  free(bd->state);
  bd->state = blob;
  bd->state_len = len;
  return 1;
}

int daw_plugins_keep(DAW_PROJECT *p, const DAW_PLAN *pl, int all) {
  int n = 0;
  for (size_t i = 0; pl && i < daw_plan_instances(pl); i++) {
    uint32_t id;
    const DAW_DEVICE_TYPE *t;
    const void *data;
    void *st = daw_plan_instance(pl, i, &id, &t, &data);
    if (!t->plugin || !data) {
      continue;
    }
    const DAW_DEVICE *d = daw_project_device(p, id);
    if (all || !d || d->data != data || d->type != t) {
      n += keep(daw_bridge_of(st), (DAW_BRIDGE_DATA *)data);
    }
  }
  return n;
}

int daw_plugins_keep_device(DAW_DEVICE *d, const DAW_PLAN *pl) {
  void *st = d->type->plugin && d->data && pl
                 ? (void *)daw_plan_state(pl, d->id)
                 : NULL;
  return st && keep(daw_bridge_of(st), (DAW_BRIDGE_DATA *)d->data);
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
