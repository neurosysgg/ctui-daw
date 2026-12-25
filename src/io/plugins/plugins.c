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

/* every class of `plugins` not known yet added as a type; the number added */
static int add_types(const DAW_VST3_PLUGINS *plugins) {
  int count = 0;
  for (uint32_t i = 0; i < plugins->n; i++) {
    for (uint32_t k = 0; k < plugins->bundles[i].n_classes; k++) {
      const DAW_VST3_CLASS *class_info = &plugins->bundles[i].classes[k];
      char id[64];

      snprintf(id, sizeof id, "%s%s", DAW_VST3_TYPE_PREFIX, class_info->cid);
      if (class_info->error || daw_device_type(id)) {
        continue;
      }

      if (g.n_types == g.cap_types) {
        size_t cap = g.cap_types ? g.cap_types * 2 : 64;
        DAW_DEVICE_TYPE **grown = realloc(g.types, cap * sizeof(*grown));

        if (!grown) {
          return count;
        }

        g.types = grown;
        g.cap_types = cap;
      }

      DAW_DEVICE_TYPE *type =
          daw_vst3_type_new(&plugins->bundles[i], class_info);
      if (type && daw_device_type_add(type)) {
        g.types[g.n_types++] = type;
        count++;
      }

      else {
        daw_vst3_type_free(type);
      }
    }
  }

  return count;
}

static int scan(DAW_VST3_PLUGINS *out, int cache_only) {
  char **dirs = daw_vst3_search_paths();
  char **bundles = daw_vst3_find((const char *const *)dirs);
  DAW_VST3_SCAN_OPTS opts = {g.helper, g.cache[0] ? g.cache : NULL, 0,
                             cache_only};
  int ok =
      daw_vst3_scan_bundles(out, (const char *const *)bundles, &opts, NULL);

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

void daw_plugins_bridge(DAW_HOST *host, int offline) {
  if (!g.ready) {
    daw_plugins_init();
  }

  if (!g.helper[0]) {
    return; /* no helper: bridged devices stay silent */
  }

  host->bridge_open = daw_vst3_bridge_open;
  host->bridge_close = daw_vst3_bridge_close;
  host->bridge_user = offline ? &g.offline : &g.live;
}

const char *daw_plugins_error(int offline) {
  return offline ? g.offline.error : g.live.error;
}

/* --- adopting ------------------------------------------------------------- */

static int adopt_chain(DAW_PROJECT *project, const DAW_PLAN *plan,
                       DAW_CHAIN *chain);

static int adopt_device(DAW_PROJECT *project, const DAW_PLAN *plan,
                        DAW_DEVICE *device) {
  int count = 0;
  for (size_t i = 0; i < device->n_chains; i++) {
    count += adopt_chain(project, plan, device->chains[i]);
  }

  for (size_t i = 0; i < device->n_returns; i++) {
    count += adopt_chain(project, plan, device->returns[i]);
  }

  DAW_BRIDGE_DATA *data = (DAW_BRIDGE_DATA *)device->data;
  if (!device->type->plugin || !data || !data->fresh) {
    return count;
  }

  void *state = (void *)daw_plan_state(plan, device->id);
  DAW_BRIDGE *bridge = state ? daw_bridge_of(state) : NULL;

  if (!bridge ||
      !daw_vst3_bridge_get_params(bridge, device->type, device->params)) {
    return count; /* not loaded: still the plugin's own to read */
  }

  void *blob = NULL;
  size_t len = 0;

  if (daw_vst3_bridge_get_state(bridge, &blob, &len)) {
    free(data->state);
    data->state = blob;
    data->state_len = len;
  }

  data->fresh = 0;
  /* the plan's copy as the model's now: no change to send */
  for (uint32_t i = 0; i < device->type->n_params; i++) {
    daw_plan_shadow((DAW_PLAN *)plan, device->id, i, device->params[i]);
  }

  (void)project;
  return count + 1;
}

static int adopt_chain(DAW_PROJECT *project, const DAW_PLAN *plan,
                       DAW_CHAIN *chain) {
  int count = 0;
  for (size_t i = 0; i < chain->n_devices; i++) {
    count += adopt_device(project, plan, chain->devices[i]);
  }

  return count;
}

int daw_plugins_adopt(DAW_PROJECT *project, const DAW_PLAN *plan) {
  if (!plan) {
    return 0;
  }

  int count = adopt_chain(project, plan, &project->master);
  for (size_t i = 0; i < project->n_tracks; i++) {
    count += adopt_chain(project, plan, &project->tracks[i]->chain);
  }

  return count;
}

/* --- keeping their states ------------------------------------------------ */

/* whether `bridge`'s helper is gone: told by a block, or seen at once (a
 * transport stopped plays none) */
static int dead(DAW_BRIDGE *bridge) {
  return atomic_load(&bridge->dead) ||
         (bridge->ops->gone && bridge->ops->gone(bridge));
}

/* `bridge`'s state asked, unless its helper's gone; 1 asked */
static int keep_ask(DAW_BRIDGE *bridge, const DAW_BRIDGE_DATA *data) {
  return bridge && !dead(bridge) && !data->fresh &&
         daw_vst3_bridge_state_ask(bridge);
}

/* the state asked taken into `data`, by deadline; 1 taken */
static int keep_take(DAW_BRIDGE *bridge, DAW_BRIDGE_DATA *data,
                     int64_t deadline) {
  void *blob = NULL;
  size_t len = 0;

  if (!daw_vst3_bridge_state_take(bridge, deadline, &blob, &len)) {
    return 0;
  }

  free(data->state);
  data->state = blob;
  data->state_len = len;

  return 1;
}

/* `bridge`'s state into `data`, unless its helper's gone; 1 taken */
static int keep(DAW_BRIDGE *bridge, DAW_BRIDGE_DATA *data) {
  return keep_ask(bridge, data) &&
         keep_take(bridge, data, daw_vst3_deadline(10000));
}

/* instance i of `plan`'s bridge and data, if it's one whose state is kept */
static DAW_BRIDGE *kept(DAW_PROJECT *project, const DAW_PLAN *plan, size_t i,
                        int all, DAW_BRIDGE_DATA **other_data) {
  uint32_t id;
  const DAW_DEVICE_TYPE *type;
  const void *data;
  void *state = daw_plan_instance(plan, i, &id, &type, &data);

  if (!type->plugin || !data) {
    return NULL;
  }

  const DAW_DEVICE *device = daw_project_device(project, id);
  *other_data = (DAW_BRIDGE_DATA *)data;
  return all || !device || device->data != data || device->type != type
             ? daw_bridge_of(state)
             : NULL;
}

int daw_plugins_keep(DAW_PROJECT *project, const DAW_PLAN *plan, int all) {
  const size_t count = plan ? daw_plan_instances(plan) : 0;
  DAW_BRIDGE_DATA *data;
  /* all asked first, then each taken: the helpers answer side by side,
   * the wait the slowest's (u1e), 10 s at most for all */
  char *asked = count ? calloc(count, 1) : NULL;

  for (size_t i = 0; asked && i < count; i++) {
    DAW_BRIDGE *bridge = kept(project, plan, i, all, &data);
    asked[i] = (char)(bridge && keep_ask(bridge, data));
  }

  const int64_t end = daw_vst3_deadline(10000);
  int taken = 0;

  for (size_t i = 0; i < count; i++) {
    DAW_BRIDGE *bridge = kept(project, plan, i, all, &data);
    if (bridge && (asked ? asked[i] : keep_ask(bridge, data))) {
      taken += keep_take(bridge, data, end);
    }
  }

  free(asked);
  return taken;
}

typedef struct {
  const DAW_PLAN *pl;
  const DAW_DEVICE *last;
  int ready, loading, failed;
} SETTLE;

static void settle_chain(SETTLE *x, const DAW_CHAIN *chain) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    const DAW_DEVICE *device = chain->devices[i];
    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      settle_chain(x, daw_rack_inner(device, k));
    }

    void *state =
        device->type->plugin ? (void *)daw_plan_state(x->pl, device->id) : NULL;
    DAW_BRIDGE *bridge = state ? daw_bridge_of(state) : NULL;

    if (!bridge || atomic_load(&bridge->ready)) {
      continue;
    }

    const int was_dead = (int)atomic_load(&bridge->dead);
    const int rc = daw_vst3_bridge_settle(bridge);

    if (rc == 1) {
      x->ready++;
      x->last = device;
    }

    else if (rc == 0) {
      x->loading++;
    }

    else if (!was_dead) {
      x->failed++;
    }
  }
}

int daw_plugins_settle(const DAW_PROJECT *project, const DAW_PLAN *plan,
                       const DAW_DEVICE **last, int *loading, int *failed) {
  SETTLE x = {plan, NULL, 0, 0, 0};
  if (plan) {
    settle_chain(&x, &project->master);
    for (size_t i = 0; i < project->n_tracks; i++) {
      settle_chain(&x, &project->tracks[i]->chain);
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

DAW_PLUGIN_STATUS daw_plugins_status(const DAW_DEVICE *device,
                                     const DAW_PLAN *plan, uint32_t *latency) {
  const void *state =
      device->type->plugin && plan ? daw_plan_state(plan, device->id) : NULL;
  if (latency) {
    *latency = 0;
  }

  if (!state) {
    return DAW_PLUGIN_NONE;
  }

  DAW_BRIDGE *bridge = daw_bridge_of((void *)state);
  if (!bridge) {
    return DAW_PLUGIN_FAILED;
  }

  if (!atomic_load(&bridge->ready)) {
    return atomic_load(&bridge->dead) ? DAW_PLUGIN_FAILED : DAW_PLUGIN_LOADING;
  }

  if (dead(bridge)) {
    return DAW_PLUGIN_CRASHED;
  }

  if (latency) {
    *latency = bridge->shm->latency;
  }

  return DAW_PLUGIN_RUNNING;
}

int daw_plugins_restart(DAW_PROJECT *project, DAW_DEVICE *device) {
  if (!device->type->plugin) {
    return 0;
  }

  const DAW_BRIDGE_DATA *old = device->data;
  DAW_BRIDGE_DATA *data = daw_bridge_data_add(project, old ? old->state : NULL,
                                              old ? old->state_len : 0);

  if (!data) {
    return 0;
  }

  /* never adopted (it crashed first): its values still its own to read */
  data->fresh = old && old->fresh;
  device->data = data;
  return 1;
}

/* --- placeholders loaded -------------------------------------------------- */

#define MAX_STATE (256u << 20)

static void line(char *report, size_t cap, const char *fmt, const char *arg,
                 const char *text) {
  size_t used = report ? strlen(report) : 0;
  if (report && used < cap) {
    snprintf(report + used, cap - used, fmt, arg, text);
  }
}

/* a file's bytes (malloc'd), NULL if it won't read */
static void *slurp(const char *path, size_t *len) {
  FILE *file = fopen(path, "rb");
  long count = -1;

  if (file && !fseek(file, 0, SEEK_END)) {
    count = ftell(file);
    rewind(file);
  }

  void *ctx = count >= 0 && (unsigned long)count <= MAX_STATE
                  ? malloc((size_t)count + 1)
                  : NULL;
  if (ctx && fread(ctx, 1, (size_t)count, file) != (size_t)count) {
    free(ctx);
    ctx = NULL;
  }

  if (file) {
    fclose(file);
  }

  *len = (size_t)count;
  return ctx;
}

/* `plugin`'s state as a blob: a .vst3state as it is, a .vstpreset's chunks */
static void *placeholder_state(const DAW_PLUGIN *plugin, size_t *len,
                               char *report, size_t cap) {
  size_t count;
  void *ctx = slurp(plugin->state, &count);
  void *blob = NULL;
  const size_t text_len = strlen(plugin->state);
  const size_t x = strlen(".vst3state");

  if (!ctx) {
    line(report, cap, "%s: its state won't read (%s)\n", plugin->name,
         plugin->state);
  }

  else if (text_len > x &&
           !strcmp(plugin->state + text_len - x, ".vst3state")) {
    blob = ctx;
    *len = count;
    ctx = NULL;
  }

  else if (!daw_vstpreset_read(ctx, count, NULL, &blob, len)) {
    line(report, cap, "%s: its state isn't a VST3 preset (%s)\n", plugin->name,
         plugin->state);
  }

  free(ctx);
  return blob;
}

/* "vst3." and the class id as hex, upper case (a .dawproject may write
 * it otherwise); 0 if it isn't one */
static int type_id(const char *cid, char *out, size_t cap) {
  size_t len = strlen(DAW_VST3_TYPE_PREFIX);
  size_t count = 0;

  if (cap < len + 33) {
    return 0;
  }

  memcpy(out, DAW_VST3_TYPE_PREFIX, len);
  for (const char *c = cid; *c; c++) {
    if (isxdigit((unsigned char)*c)) {
      if (count == 32) {
        return 0;
      }

      out[len + count++] = (char)toupper((unsigned char)*c);
    }

    else if (*c != '-' && *c != '{' && *c != '}' && *c != ' ') {
      return 0;
    }
  }

  out[len + count] = 0;
  return count == 32;
}

static int resolve_chain(DAW_PROJECT *project, DAW_CHAIN *chain, char *report,
                         size_t cap);

static int resolve_at(DAW_PROJECT *project, DAW_CHAIN *chain, size_t at,
                      char *report, size_t cap) {
  DAW_DEVICE *old = chain->devices[at];
  int count = 0;

  for (size_t k = 0; k < daw_rack_inner_n(old); k++) {
    count += resolve_chain(project, daw_rack_inner(old, k), report, cap);
  }

  const DAW_PLUGIN *plugin = daw_device_missing(old) ? old->data : NULL;
  char id[64];

  if (!plugin || strcmp(plugin->format, "vst3") ||
      !type_id(plugin->id, id, sizeof id) || !daw_device_type(id)) {
    return count;
  }

  size_t len = 0;
  void *state = plugin->state && plugin->state[0]
                    ? placeholder_state(plugin, &len, report, cap)
                    : NULL;
  DAW_BRIDGE_DATA *data = daw_bridge_data_add(project, state, len);
  free(state);
  DAW_DEVICE *device = data ? daw_chain_insert(chain, at, id) : NULL;

  if (!device) {
    return count;
  }

  data->fresh = 1; /* its values the state's: read back from the instance */
  device->data = data;
  device->bypass = old->bypass;
  memcpy(device->input, old->input, sizeof device->input);

  /* its lanes onto the plugin: by the parameter's index (an import's) or
   * by its id (a file's, read while the plugin wasn't scanned); an id
   * this plugin hasn't is left inert, as a file's would be */
  for (size_t i = 0; i < project->n_tracks; i++) {
    for (size_t k = 0; k < project->tracks[i]->n_envs; k++) {
      DAW_ENVELOPE *env = project->tracks[i]->envs[k];
      if (env->kind == DAW_AUTO_DEVICE && env->device == old->id) {
        env->device = device->id;
        if (env->by_id) {
          const int idx = daw_param_by_id(device->type, env->param);
          env->param = idx >= 0 ? (uint32_t)idx : UINT32_MAX;
          env->by_id = 0;
        }
      }
    }
  }

  /* the rest by its id: macros, modulators, learned controllers; its
   * knobs as picked */
  daw_control_rebind(project, old->id, device);
  for (size_t i = 0; plugin->configured && i < plugin->n_shown; i++) {
    const int idx = daw_param_by_id(device->type, plugin->shown[i]);
    if (idx >= 0 && daw_device_shown(device, (uint32_t)idx) < 0 &&
        !daw_device_show(device, (uint32_t)idx, 1)) {
      break; /* out of memory: the knobs as the plugin starts them */
    }
  }

  device->configured = plugin->configured;
  daw_chain_remove(chain, at + 1);
  return count + 1;
}

static int resolve_chain(DAW_PROJECT *project, DAW_CHAIN *chain, char *report,
                         size_t cap) {
  int count = 0;
  for (size_t i = 0; i < chain->n_devices; i++) {
    count += resolve_at(project, chain, i, report, cap);
  }

  return count;
}

int daw_plugins_resolve(DAW_PROJECT *project, char *report, size_t cap) {
  int count = resolve_chain(project, &project->master, report, cap);
  for (size_t i = 0; i < project->n_tracks; i++) {
    count += resolve_chain(project, &project->tracks[i]->chain, report, cap);
  }

  return count;
}

/* --- editors -------------------------------------------------------------- */

static DAW_BRIDGE *running(const DAW_DEVICE *device, const DAW_PLAN *plan) {
  void *state = device->type->plugin && plan
                    ? (void *)daw_plan_state(plan, device->id)
                    : NULL;
  DAW_BRIDGE *bridge = state ? daw_bridge_of(state) : NULL;
  return bridge && !dead(bridge) ? bridge : NULL;
}

int daw_plugins_editor(const DAW_DEVICE *device, const DAW_PLAN *plan, int show,
                       const char *title, char *err, size_t cap) {
  DAW_BRIDGE *bridge = running(device, plan);
  if (!bridge) {
    snprintf(err, cap, "it isn't running");
    return 0;
  }

  return daw_vst3_bridge_editor(bridge, show, title, NULL, NULL, NULL, err,
                                cap);
}

int daw_plugins_editor_shown(const DAW_DEVICE *device, const DAW_PLAN *plan) {
  DAW_BRIDGE *bridge = running(device, plan);
  return bridge && daw_vst3_bridge_editor_shown(bridge);
}

int daw_plugins_events(const DAW_PLAN *plan,
                       void (*fn)(void *user, uint32_t device,
                                  const DAW_VST3_EVENT *event),
                       void *user) {
  int total = 0;
  for (size_t i = 0; plan && i < daw_plan_instances(plan); i++) {
    uint32_t id;
    const DAW_DEVICE_TYPE *type;
    const void *data;
    void *state = daw_plan_instance(plan, i, &id, &type, &data);
    DAW_BRIDGE *bridge = type->plugin ? daw_bridge_of(state) : NULL;
    DAW_VST3_EVENT events[32];
    int count;

    while (bridge && !dead(bridge) &&
           (count = daw_vst3_bridge_events(bridge, events, 32)) > 0) {
      for (int k = 0; k < count; k++) {
        fn(user, id, &events[k]);
      }

      total += count;
    }
  }

  return total;
}

int daw_plugins_param(const DAW_DEVICE *device, uint32_t id, double norm,
                      uint32_t *index, float *plain) {
  const DAW_BRIDGE_PLUGIN *plugin = device->type->plugin;
  for (uint32_t i = 0; plugin && i < plugin->n_params; i++) {
    if (plugin->ids[i] == id) {
      norm = norm < 0 ? 0 : norm > 1 ? 1 : norm;
      *index = i;
      *plain = plugin->steps[i] > 0
                   ? (float)floor(norm * plugin->steps[i] + 0.5)
                   : (float)norm;

      return 1;
    }
  }

  return 0;
}

int daw_plugins_reread(DAW_DEVICE *device, const DAW_PLAN *plan) {
  DAW_BRIDGE *bridge = running(device, plan);
  if (!bridge ||
      !daw_vst3_bridge_get_params(bridge, device->type, device->params)) {
    return 0;
  }

  for (uint32_t i = 0; i < device->type->n_params; i++) {
    daw_plan_shadow((DAW_PLAN *)plan, device->id, i, device->params[i]);
  }

  keep(bridge, (DAW_BRIDGE_DATA *)device->data);
  return 1;
}
