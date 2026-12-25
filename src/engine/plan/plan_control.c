#include "plan_internal.h"

/* --- macros and learned controllers ------------------------------------ */

typedef struct {
  RACK r;
  const DAW_DEVICE *d;
} RACK_AT;

static int rack_cmp(const void *a, const void *b) {
  const uint32_t x = ((const RACK_AT *)a)->r.id;
  const uint32_t y = ((const RACK_AT *)b)->r.id;
  return x < y ? -1 : x > y;
}

/* every rack in `chain` (heard or not: its macros still have values),
 * depth racks around it */
static int racks_in(const DAW_CHAIN *chain, RACK_AT **out, size_t *count,
                    size_t *cap, uint32_t depth) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    const DAW_DEVICE *device = chain->devices[i];
    if (device->type->role == DAW_ROLE_RACK) {
      if (!daw_plan_grow(out, cap, *count, sizeof(RACK_AT))) {
        return 0;
      }

      RACK_AT *rack_at = &(*out)[(*count)++];
      memset(rack_at, 0, sizeof(*rack_at));
      rack_at->r.id = device->id;
      rack_at->r.type = device->type;
      rack_at->r.depth = depth;
      rack_at->d = device;
      const uint32_t n_params = device->type->n_params < DAW_RACK_ALL_FX
                                    ? device->type->n_params
                                    : DAW_RACK_ALL_FX;

      memcpy(rack_at->r.live, device->params, n_params * sizeof(float));
      memcpy(rack_at->r.now, device->params, n_params * sizeof(float));
    }

    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      if (!racks_in(daw_rack_inner(device, k), out, count, cap,
                    depth + (device->type->role == DAW_ROLE_RACK))) {
        return 0;
      }
    }
  }

  return 1;
}

/* the earliest in_lat of `device`'s instances (a rack's inner ones, its split
 * points'), INT64_MAX none */
static int64_t rack_lat(const DAW_PLAN *plan, const DAW_DEVICE *device) {
  int64_t lat = INT64_MAX;
  const INST *in = daw_plan_find(plan, device->id);

  if (!in && device->type->role == DAW_ROLE_RACK) {
    in = daw_plan_find(plan, BANDS_ID(device->id));
  }

  if (in) {
    lat = in->in_lat;
  }

  for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
    const DAW_CHAIN *chain = daw_rack_inner(device, k);
    for (size_t i = 0; i < chain->n_devices; i++) {
      const int64_t latency = rack_lat(plan, chain->devices[i]);
      lat = latency < lat ? latency : lat;
    }
  }

  return lat;
}

RACK *daw_plan_find_rack(const DAW_PLAN *plan, uint32_t id) {
  size_t lo = 0;
  size_t hi = plan->n_racks;

  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (plan->racks[mid].id < id) {
      lo = mid + 1;
    }

    else {
      hi = mid;
    }
  }

  return lo < plan->n_racks && plan->racks[lo].id == id ? &plan->racks[lo]
                                                        : NULL;
}

/* the device with id's parameter as a target: an instance or a rack;
 * 0 if it isn't in the plan (a muted chain's) or has no such parameter */
static int target(const DAW_PLAN *plan, uint32_t id, uint32_t param,
                  uint32_t *at, int *to_rack, const DAW_PARAM_INFO **info) {
  INST *in = daw_plan_find(plan, id);
  if (in && param < in->type->n_params) {
    *at = (uint32_t)(in - plan->inst);
    *to_rack = 0;
    *info = &in->type->params[param];

    return 1;
  }

  RACK *rack = daw_plan_find_rack(plan, id);
  if (rack && param < rack->type->n_params && param < DAW_RACK_ALL_FX) {
    *at = (uint32_t)(rack - plan->racks);
    *to_rack = 1;
    *info = &rack->type->params[param];

    return 1;
  }

  return 0;
}

/* --- modulators (d13) ------------------------------------------------- */

/* a route compiled, before its parameter's MODT is made: sorted so the
 * racks' parameters come first, outer racks' first, then the instances';
 * a parameter's routes together, in the project's order */
typedef struct {
  int to_rack;
  uint32_t depth; /* a rack target's */
  uint32_t target, param;
  const DAW_PARAM_INFO *info;
  MODR r;
  uint32_t seq;
} ROUTE_AT;

static int route_cmp(const void *a, const void *b) {
  const ROUTE_AT *x = a;
  const ROUTE_AT *y = b;

  if (x->to_rack != y->to_rack) {
    return x->to_rack ? -1 : 1;
  }

  if (x->depth != y->depth) {
    return x->depth < y->depth ? -1 : 1;
  }

  if (x->target != y->target) {
    return x->target < y->target ? -1 : 1;
  }

  if (x->param != y->param) {
    return x->param < y->param ? -1 : 1;
  }

  return x->seq < y->seq ? -1 : x->seq > y->seq;
}

/* the ticks a block holds at most: what a modulated parameter may queue */
#define MOD_TICKS (DAW_MAX_BLOCK / DAW_MOD_CR + 1)

static uint32_t **modt_of(DAW_PLAN *plan, const ROUTE_AT *route_at,
                          uint32_t *count) {
  if (route_at->to_rack) {
    *count = DAW_RACK_ALL_FX;
    return &plan->racks[route_at->target].modt;
  }

  *count = plan->inst[route_at->target].type->n_params;
  return &plan->inst[route_at->target].modt;
}

/* the racks' routes into modts[] and modr[], each modulated parameter
 * marked on its target; the racks with routes given their modulators'
 * state (prev's, by the rack's id) and the plan a clock; the instances'
 * queues grown for what a block's ticks may give them */
static int modulation(const RACK_AT *rack_at, size_t count, DAW_PLAN *plan,
                      DAW_PLAN *prev, DAW_PLAN *other) {
  size_t routes = 0;
  for (size_t i = 0; i < count; i++) {
    routes += rack_at[i].d->n_routes;
  }

  if (!routes) {
    return 1;
  }

  ROUTE_AT *at = malloc(routes * sizeof(*at));
  plan->modts = malloc(routes * sizeof(MODT));
  plan->modr = malloc(routes * sizeof(MODR));

  if (!at || !plan->modts || !plan->modr) {
    free(at);
    return 0;
  }

  size_t total = 0;
  for (size_t i = 0; i < count; i++) {
    const DAW_DEVICE *device = rack_at[i].d;
    for (size_t k = 0; k < device->n_routes; k++) {
      const DAW_MOD_ROUTE *route = &device->routes[k];
      ROUTE_AT route_at = {.r = {(uint32_t)i, route->mod, route->depth},
                           .seq = (uint32_t)total};

      if (route->mod < DAW_RACK_MODS &&
          target(plan, route->device, route->param, &route_at.target,
                 &route_at.to_rack, &route_at.info) &&
          !(route_at.info->flags & DAW_PARAM_REBUILD)) {
        route_at.param = route->param;
        route_at.depth =
            route_at.to_rack ? plan->racks[route_at.target].depth : 0;
        at[total++] = route_at;
      }
    }
  }

  qsort(at, total, sizeof(*at), route_cmp);
  int ok = 1;

  for (size_t k = 0; k < total && ok; k++) {
    const ROUTE_AT *route_at = &at[k];
    const ROUTE_AT *before = k ? &at[k - 1] : NULL;

    if (!before || before->to_rack != route_at->to_rack ||
        before->target != route_at->target ||
        before->param != route_at->param) {
      uint32_t param_count;
      uint32_t **modt = modt_of(plan, route_at, &param_count);

      if (!*modt && !(*modt = calloc(param_count, sizeof(uint32_t)))) {
        ok = 0;
        break;
      }

      const float base =
          route_at->to_rack
              ? plan->racks[route_at->target].live[route_at->param]
              : plan->inst[route_at->target].live[route_at->param];
      plan->modts[plan->n_modts] = (MODT){.target = route_at->target,
                                          .param = route_at->param,
                                          .to_rack = route_at->to_rack,
                                          .info = route_at->info,
                                          .base = base,
                                          .sent = base,
                                          .dirty = 1,
                                          .r0 = (uint32_t)plan->n_modr};
      (*modt)[route_at->param] = (uint32_t)++plan->n_modts;
    }

    plan->modr[plan->n_modr++] = route_at->r;
    plan->modts[plan->n_modts - 1].n_r++;
    RACK *rack = &plan->racks[route_at->r.rack];

    if (!rack->mods) {
      RACK *old = prev ? daw_plan_find_rack(prev, rack->id) : NULL;
      int w = 0;

      if ((!old || !old->mods || old->given) && other) {
        old = daw_plan_find_rack(other, rack->id); /* its track moved sides */
        w = 1;
      }

      if (old && old->mods && !old->given) {
        rack->mods = old->mods;
        rack->borrowed = 1;
        rack->other = w;
        rack->from = (uint32_t)(old - (w ? other : prev)->racks);
        old->given = 1; /* undone on failure */
      }

      else if ((rack->mods = malloc(sizeof(DAW_MODS)))) {
        /* seeded by its place in the tree, not its id (a process-wide
         * count): the same project, the same bits, whatever was loaded
         * before it */
        daw_mods_init(rack->mods, (uint32_t)route_at->r.rack);
      }

      else {
        ok = 0;
      }
    }
  }

  free(at);
  if (ok) {
    ok =
        (plan->shown = calloc(plan->n_modts + 2 * DAW_RACK_MODS * plan->n_racks,
                              sizeof(*plan->shown))) != NULL;
    for (size_t k = 0; ok && k < plan->n_modts; k++) {
      atomic_init(&plan->shown[k], bits_of(plan->modts[k].sent));
    }
  }

  if (ok && !plan->clock) {
    if (prev && prev->clock && !prev->clock_given) {
      plan->clock = prev->clock;
      plan->clock_borrowed = 1;
      prev->clock_given = 1;
    }

    else {
      ok = (plan->clock = calloc(1, sizeof(MOD_CLOCK))) != NULL;
    }
  }

  /* a block's ticks into the queues: a modulated parameter's, and --
   * once a rack's parameter is modulated (a macro: its fan-out each
   * tick) -- every mapped one's */
  int racks_moved = 0;
  for (size_t k = 0; k < plan->n_modts; k++) {
    racks_moved |= plan->modts[k].to_rack;
    if (!plan->modts[k].to_rack) {
      plan->inst[plan->modts[k].target].param_cap += MOD_TICKS;
      plan->inst[plan->modts[k].target].reached = 1;
    }
  }

  for (size_t k = 0; racks_moved && k < plan->n_maps; k++) {
    if (!plan->maps[k].to_rack) {
      plan->inst[plan->maps[k].target].param_cap += MOD_TICKS;
      plan->inst[plan->maps[k].target].reached = 1;
    }
  }

  for (size_t k = 0; k < plan->n_racks && racks_moved; k++) {
    for (int dry = 0; dry < 2; dry++) {
      /* its split points, a dry's too */
      INST *in = daw_plan_find(plan, dry ? DRY_ID(plan->racks[k].id)
                                         : BANDS_ID(plan->racks[k].id));
      if (in) {
        in->param_cap += MOD_TICKS * (DAW_RACK_BANDS_MAX - 1);
        in->reached = 1;
      }
    }

    INST *in = daw_plan_find(plan, MIX_ID(plan->racks[k].id));
    if (in) {
      /* its dry / wet and gain */
      in->param_cap += MOD_TICKS * RACKMIX_PARAMS;
      in->reached = 1;
    }
  }

  /* room for a lane's move every control period of a block (automate):
   * on its device, or on what its rack's macro maps */
  const uint32_t moves = DAW_MAX_BLOCK / DAW_FX_STEP + 1;
  for (size_t i = 0; i < plan->n_autos; i++) {
    const AUTO *lane = &plan->autos[i];
    uint32_t to;
    int to_rack;
    const DAW_PARAM_INFO *info;

    if (lane->mixer ||
        !target(plan, lane->device, lane->param, &to, &to_rack, &info)) {
      continue;
    }

    if (!to_rack) {
      plan->inst[to].param_cap += moves;
      continue;
    }

    const RACK *rack = &plan->racks[to];
    if (daw_rack_split_param(lane->param) || lane->param >= DAW_RACK_ALL) {
      INST *in = daw_plan_find(plan, daw_rack_split_param(lane->param)
                                         ? BANDS_ID(rack->id)
                                         : MIX_ID(rack->id));
      if (in) {
        in->param_cap += moves;
      }

      in = daw_rack_split_param(lane->param)
               ? daw_plan_find(plan, DRY_ID(rack->id))
               : NULL;
      if (in) {
        in->param_cap += moves;
      }

      continue;
    }

    for (uint32_t j = rack->map0; j < rack->map0 + rack->n_maps; j++) {
      if (!plan->maps[j].to_rack) {
        plan->inst[plan->maps[j].target].param_cap += moves;
      }
    }
  }

  return ok && daw_plan_queues(plan);
}

int daw_plan_controls(const DAW_PROJECT *project, DAW_PLAN *plan,
                      DAW_PLAN *prev, DAW_PLAN *other) {
  RACK_AT *rack_at = NULL;
  size_t len = 0;
  size_t cap = 0;
  int ok = 1;

  for (size_t i = 0; i < project->n_tracks && ok; i++) {
    ok = racks_in(&project->tracks[i]->chain, &rack_at, &len, &cap, 0);
  }

  ok = ok && racks_in(&project->master, &rack_at, &len, &cap, 0);
  size_t maps = 0;

  for (size_t i = 0; ok && i < len; i++) {
    maps += rack_at[i].d->n_maps;
  }

  if (ok && len) {
    qsort(rack_at, len, sizeof(*rack_at), rack_cmp);
    plan->racks = malloc(len * sizeof(RACK));
    plan->maps = malloc((maps ? maps : 1) * sizeof(MAP));
    ok = plan->racks && plan->maps;
  }

  for (size_t i = 0; ok && i < len; i++) {
    plan->racks[i] = rack_at[i].r;
  }

  plan->n_racks = ok ? len : 0;
  for (size_t i = 0; ok && i < len; i++) {
    RACK *rack = &plan->racks[i];
    rack->map0 = (uint32_t)plan->n_maps;

    for (size_t count = 0; count < rack_at[i].d->n_maps; count++) {
      const DAW_MACRO_MAP *mapped = &rack_at[i].d->maps[count];
      MAP map = {
          .macro = mapped->macro, .min = mapped->min, .max = mapped->max};

      if (mapped->macro < DAW_MACROS &&
          target(plan, mapped->device, mapped->param, &map.target, &map.to_rack,
                 &map.info)) {
        map.param = mapped->param;
        plan->maps[plan->n_maps++] = map;
      }
    }

    rack->n_maps = (uint32_t)plan->n_maps - rack->map0;
  }

  ok = ok && modulation(rack_at, len, plan, prev, other);
  for (size_t i = 0; ok && i < len; i++) {
    const int64_t lat = rack_lat(plan, rack_at[i].d);
    plan->racks[i].shift = lat == INT64_MAX ? 0 : lat;
  }

  for (size_t k = 0; ok && k < plan->n_ears; k++) {
    /* d13b */
    RACK *rack = daw_plan_find_rack(plan, plan->ears[k].rack_id);
    if (rack && rack->mods) {
      plan->ears[k].rack = (int)(rack - plan->racks);
      if (!rack->heard &&
          !(rack->heard = malloc(NOTE_QUEUE * sizeof(DAW_NOTE_AT)))) {
        ok = 0;
      }
    }
  }

  free(rack_at);
  if (ok && project->n_learn) {
    plan->learn = malloc(project->n_learn * sizeof(LEARN));
    ok = plan->learn != NULL;
  }

  for (size_t i = 0; ok && i < project->n_learn; i++) {
    LEARN learn = {.l = project->learn[i]};
    learn.l.msb = 0;

    if (target(plan, learn.l.device, learn.l.param, &learn.target,
               &learn.to_rack, &learn.info)) {
      plan->learn[plan->n_learn++] = learn;
    }
  }

  if (ok) {
    plan->work = malloc((plan->n_maps + 1) * sizeof(WORK));
    ok = plan->work != NULL;
  }

  return ok;
}

/* the tracks' automation lanes with points, not overridden, compiled
 * (d5c): before the faders' ramps are made (a lane may make a GAIN) */
void daw_plan_automation(BUILD *build) {
  const DAW_PROJECT *project = build->p;
  DAW_PLAN *plan = build->pl;

  for (size_t i = 0; i < project->n_tracks && !build->failed; i++) {
    const DAW_TRACK *track = project->tracks[i];
    for (size_t k = 0; k < track->n_envs && !build->failed; k++) {
      const DAW_ENVELOPE *env = track->envs[k];
      const DAW_PARAM_INFO *info = daw_env_info(project, track, env, NULL);

      /* a frozen track's devices' lanes are in its file (d9e) */
      if (!env->n_points || env->off || !info ||
          (track->frozen && env->kind != DAW_AUTO_MIXER)) {
        continue;
      }

      if (!daw_plan_grow(&plan->autos, &plan->cap_autos, plan->n_autos,
                         sizeof(AUTO))) {
        daw_plan_fail(build, "out of memory");
        return;
      }

      AUTO *lane = &plan->autos[plan->n_autos++];
      *lane = (AUTO){.mixer = env->kind == DAW_AUTO_MIXER,
                     .device = env->device,
                     .param = env->param,
                     .info = info,
                     .n = env->n_points};

      if (lane->mixer) {
        const uint32_t which =
            env->param < DAW_MIXER_SEND ? 0 : 1 + (env->param - DAW_MIXER_SEND);
        lane->gain =
            daw_plan_gain_of(build, track->id, which, &track->chain.mixer, 0);
        lane->shift = plan->heard[i].lat;
      }

      else {
        for (size_t count = 0; count < plan->n_inst; count++) {
          if (plan->inst[count].id == env->device) {
            lane->shift = plan->inst[count].in_lat;
          }
        }
      }

      lane->frame = malloc(env->n_points * sizeof(*lane->frame));
      lane->value = malloc(env->n_points * sizeof(*lane->value));
      lane->curve = malloc(env->n_points * sizeof(*lane->curve));
      lane->shape = malloc(env->n_points * sizeof(*lane->shape));

      if (!lane->frame || !lane->value || !lane->curve || !lane->shape) {
        daw_plan_fail(build, "out of memory");
        return;
      }

      for (size_t j = 0; j < env->n_points; j++) {
        lane->frame[j] =
            daw_tempo_map_frame(&project->tempo, env->points[j].tick);
        lane->value[j] = env->points[j].value;
        lane->curve[j] = env->points[j].curve;
        lane->shape[j] = env->points[j].shape;
      }
    }
  }

  size_t mixer = 0;
  for (size_t i = 0; i < plan->n_autos; i++) {
    mixer += (size_t)plan->autos[i].mixer;
  }

  plan->cap_gev = mixer * (DAW_MAX_BLOCK / DAW_FX_STEP + 2);
  plan->gev = plan->cap_gev ? malloc(plan->cap_gev * sizeof(*plan->gev)) : NULL;

  if (plan->cap_gev && !plan->gev) {
    daw_plan_fail(build, "out of memory");
  }

  plan->auto_next = -1;
}

/* a change into the instance's queue for its next block, at offset; a
 * later change to the same parameter at the same offset replaces the one
 * queued. The lanes' (every control period) come before modulation's
 * ticks (d13): each goes in at its offset, the queue sorted by it. */
void daw_plan_put_at(DAW_PLAN *plan, INST *in, uint32_t index, float value,
                     uint32_t offset) {
  /* a MIDI effect's: it's run before the ticks (the notes its envelopes
   * hear come from it) -- its change a block late, at its start */
  offset = in->type->role == DAW_ROLE_MIDI ? 0 : offset;
  /* after every change at or before offset: the queue sorted by it */
  uint32_t n_params = in->n_params;

  while (n_params > 0 && in->params[n_params - 1].offset > offset) {
    n_params--;
  }

  for (uint32_t i = n_params; i-- > 0 && in->params[i].offset == offset;) {
    if (in->params[i].index == index) {
      in->params[i].value = value;
      return;
    }
  }

  if (in->n_params == in->param_cap) {
    plan->dropped++;
    return;
  }

  memmove(in->params + n_params + 1, in->params + n_params,
          (in->n_params - n_params) * sizeof(*in->params));
  in->params[n_params] = (DAW_PARAM_AT){offset, index, value};
  in->n_params++;
}

/* a parameter set (a knob, a lane, a macro, a learned controller): queued
 * at offset, or -- modulated -- its base, given with its modulation at
 * the next tick */
void daw_plan_set_at(DAW_PLAN *plan, INST *in, uint32_t index, float value,
                     uint32_t offset) {
  in->live[index] = value;
  if (in->modt && in->modt[index]) {
    MODT *modulated = &plan->modts[in->modt[index] - 1];
    modulated->base = value;
    modulated->dirty = 1;

    return;
  }

  daw_plan_put_at(plan, in, index, value, offset);
}

/* a rack's parameter set at offset, and what its macro moves: through
 * the work list, breadth by breadth, never recursing (a macro's targets
 * are deeper racks, so it ends; a list too short drops and counts). A
 * modulated one (d13) is its base, given with its modulation at the next
 * tick -- unless it's that being given (modulated: the first one). */
void daw_plan_rack_move(DAW_PLAN *plan, uint32_t rack, uint32_t index,
                        float value, uint32_t offset, int modulated) {
  size_t count = 0;
  plan->work[count++] = (WORK){rack, index, value};

  while (count) {
    const WORK w = plan->work[--count];
    RACK *other_rack = &plan->racks[w.rack];

    if (!modulated) {
      other_rack->live[w.index] = w.v;
      if (other_rack->modt && other_rack->modt[w.index]) {
        MODT *modt = &plan->modts[other_rack->modt[w.index] - 1];
        modt->base = w.v;
        modt->dirty = 1;
        continue;
      }
    }

    modulated = 0;
    other_rack->now[w.index] = w.v;

    if (w.index < DAW_RACK_MACRO(0)) {
      daw_plan_chains_heard(plan, other_rack->id, w.v); /* the selector (d9a) */
      continue;
    }

    if (daw_rack_split_param(w.index)) {
      /* a split point: its bands' */
      for (int dry = 0; dry < 2; dry++) {
        /* and a dry's copy of them */
        INST *in = daw_plan_find(plan, dry ? DRY_ID(other_rack->id)
                                           : BANDS_ID(other_rack->id));
        if (in) {
          daw_plan_set_at(plan, in, w.index - DAW_RACK_SPLIT(0), w.v, offset);
        }
      }

      continue;
    }

    if (w.index >= DAW_RACK_ALL) {
      /* its dry / wet or gain: its mix's */
      INST *in = daw_plan_find(plan, MIX_ID(other_rack->id));
      if (in) {
        daw_plan_set_at(plan, in, w.index - DAW_RACK_MIX, w.v, offset);
      }

      continue;
    }

    if (w.index >= DAW_RACK_PARAMS) {
      continue; /* a modulator's: read at its ticks */
    }

    const uint32_t macro = w.index - DAW_RACK_MACRO(0);
    for (uint32_t map0 = other_rack->map0;
         map0 < other_rack->map0 + other_rack->n_maps; map0++) {
      const MAP *map = &plan->maps[map0];
      if (map->macro != macro) {
        continue;
      }

      const float to =
          daw_map_value(map->info, map->min, map->max, w.v / 127.0);
      if (!map->to_rack) {
        daw_plan_set_at(plan, &plan->inst[map->target], map->param, to, offset);
      }

      else if (count < plan->n_maps + 1) {
        plan->work[count++] = (WORK){map->target, map->param, to};
      }

      else {
        plan->dropped++;
      }
    }
  }
}

int daw_plan_param_at(DAW_PLAN *plan, uint32_t device_id, uint32_t index,
                      float value, uint32_t offset) {
  uint32_t at;
  int to_rack;
  const DAW_PARAM_INFO *info;

  if (!target(plan, device_id, index, &at, &to_rack, &info)) {
    return 0;
  }

  value = daw_param_clamp(info, value);
  if (to_rack) {
    daw_plan_rack_move(plan, at, index, value, offset, 0);
  }

  else {
    daw_plan_set_at(plan, &plan->inst[at], index, value, offset);
  }

  return 1;
}

int daw_plan_param(DAW_PLAN *plan, uint32_t device_id, uint32_t index,
                   float value) {
  return daw_plan_param_at(plan, device_id, index, value, 0);
}

int daw_plan_learn(DAW_PLAN *plan, const DAW_MIDI_EVENT *event) {
  int took = 0;
  for (size_t i = 0; i < plan->n_learn; i++) {
    LEARN *learn = &plan->learn[i];
    const float now = learn->to_rack
                          ? plan->racks[learn->target].live[learn->l.param]
                          : plan->inst[learn->target].live[learn->l.param];
    float value;

    if (!daw_learn_take(&learn->l, event, learn->info, now, &value)) {
      continue;
    }

    took = 1;
    if (value == now) {
      continue;
    }

    if (learn->to_rack) {
      daw_plan_rack_move(plan, learn->target, learn->l.param, value, 0, 0);
    }

    else {
      daw_plan_queue_param(plan, &plan->inst[learn->target], learn->l.param,
                           value);
    }
  }

  return took;
}

int daw_plan_modulated(const DAW_PLAN *plan, uint32_t device_id, uint32_t index,
                       float *out) {
  uint32_t at;
  int to_rack;
  const DAW_PARAM_INFO *info;

  if (!target(plan, device_id, index, &at, &to_rack, &info)) {
    return 0;
  }

  const uint32_t *modt = to_rack ? plan->racks[at].modt : plan->inst[at].modt;
  if (modt && modt[index]) {
    *out = plan->modts[modt[index] - 1].sent;
    return 2;
  }

  *out = to_rack ? plan->racks[at].live[index] : plan->inst[at].live[index];
  return 1;
}

int daw_plan_mod_now(const DAW_PLAN *plan, uint32_t device_id, uint32_t index,
                     float *out) {
  uint32_t at;
  int to_rack;
  const DAW_PARAM_INFO *info;

  if (!plan || !plan->shown ||
      !target(plan, device_id, index, &at, &to_rack, &info)) {
    return plan && plan->with &&
           daw_plan_mod_now(plan->with, device_id, index, out);
  }

  const uint32_t *modt = to_rack ? plan->racks[at].modt : plan->inst[at].modt;
  if (!modt || !modt[index]) {
    return 0;
  }

  *out = float_of(atomic_load_explicit(&plan->shown[modt[index] - 1],
                                       memory_order_relaxed));
  return 1;
}

int daw_plan_rack_mod(const DAW_PLAN *plan, uint32_t rack_id, int idx,
                      float *value, float *phase) {
  const RACK *rack = plan && plan->shown && idx >= 0 && idx < DAW_RACK_MODS
                         ? daw_plan_find_rack(plan, rack_id)
                         : NULL;
  if (!rack || !rack->mods) {
    return plan && plan->with &&
           daw_plan_rack_mod(plan->with, rack_id, idx, value, phase);
  }

  const _Atomic uint32_t *at =
      plan->shown + plan->n_modts +
      2 * (DAW_RACK_MODS * (size_t)(rack - plan->racks) + (size_t)idx);
  *value = float_of(atomic_load_explicit(&at[0], memory_order_relaxed));
  *phase = float_of(atomic_load_explicit(&at[1], memory_order_relaxed));

  return 1;
}

int daw_plan_value(const DAW_PLAN *plan, uint32_t device_id, uint32_t index,
                   float *out) {
  uint32_t at;
  int to_rack;
  const DAW_PARAM_INFO *info;

  if (!target(plan, device_id, index, &at, &to_rack, &info)) {
    return 0;
  }

  *out = to_rack ? plan->racks[at].live[index] : plan->inst[at].live[index];
  return 1;
}

/* `event` at offset as the parameter in's type maps it to (midi_param); 0 if
 * it maps none */
static int mapped(DAW_PLAN *plan, INST *in, uint32_t offset,
                  const DAW_CTL_EVENT *event) {
  float value;
  const int controller = daw_ctl_controller(event, &value);
  const int param = controller >= 0 && in->type->midi_param
                        ? in->type->midi_param(in->type, (uint32_t)controller)
                        : -1;

  if (param < 0 || (uint32_t)param >= in->type->n_params) {
    return 0;
  }

  const DAW_PARAM_INFO *info = &in->type->params[param];
  /* a bend (-1..1) onto a parameter of 0..1 or so (a plugin's normalized
   * one): its middle at rest */
  if (controller == DAW_CTL_BEND && info->min >= 0.0f) {
    value = info->min + (value + 1.0f) * 0.5f * (info->max - info->min);
  }

  daw_plan_set_at(plan, in, (uint32_t)param, daw_param_clamp(info, value),
                  offset);
  return 1;
}

/* `event` at offset into an instance's queue, after those at or before it */
static void queue_ctl(DAW_PLAN *plan, INST *in, uint32_t offset,
                      const DAW_CTL_EVENT *event) {
  if (in->n_ctls == CTL_QUEUE) {
    plan->dropped++;
    return;
  }

  uint32_t n_ctls = in->n_ctls++;
  while (n_ctls > 0 && in->ctls[n_ctls - 1].offset > offset) {
    in->ctls[n_ctls] = in->ctls[n_ctls - 1];
    n_ctls--;
  }

  in->ctls[n_ctls] = (DAW_CTL_AT){offset, *event};
}

void daw_plan_ctl_at(DAW_PLAN *plan, size_t track, uint32_t offset,
                     const DAW_CTL_EVENT *event) {
  const int poly = event->kind == DAW_EV_POLY_PRESSURE;
  /* a MIDI Out takes them as they come, beside the instruments */
  for (size_t i = 0; i < plan->n_nodes; i++) {
    const TARGET *target = &plan->nodes[i];
    INST *in = &plan->inst[target->inst];

    if (target->track == track && in->type->sends_midi &&
        !(poly &&
          (event->number < target->key_lo || event->number > target->key_hi))) {
      queue_ctl(plan, in, offset, event);
    }
  }

  for (size_t i = 0; i < plan->n_targets; i++) {
    const TARGET *target = &plan->targets[i];
    if (target->track != track || (poly && (event->number < target->key_lo ||
                                            event->number > target->key_hi))) {
      continue;
    }

    /* an instrument behind several zones of one track: once (a poly
     * pressure goes to each zone its key is in, played as the zone plays
     * it) */
    int seen = 0;
    for (size_t j = 0; !poly && !seen && j < i; j++) {
      seen = plan->targets[j].track == track &&
             plan->targets[j].inst == target->inst;
    }

    INST *in = &plan->inst[target->inst];
    if (seen || mapped(plan, in, offset, event)) {
      continue;
    }

    DAW_CTL_EVENT incoming = *event;
    if (poly && target->play >= 0) {
      incoming.number = (uint16_t)target->play;
    }

    queue_ctl(plan, in, offset, &incoming);
  }
}

void daw_plan_ctl(DAW_PLAN *plan, size_t track, const DAW_CTL_EVENT *event) {
  daw_plan_ctl_at(plan, track, 0, event);
}

void daw_plan_shadow(DAW_PLAN *plan, uint32_t device_id, uint32_t index,
                     float value) {
  INST *in = daw_plan_find(plan, device_id);
  if (!in && plan->with) {
    daw_plan_shadow(plan->with, device_id, index, value);
  }

  else if (in && index < in->type->n_params) {
    in->shadow[index] = daw_param_clamp(&in->type->params[index], value);
  }
}

uint32_t daw_plan_dropped(const DAW_PLAN *plan) { return plan->dropped; }

const DAW_PLAN_MIDI *daw_plan_midi_out(const DAW_PLAN *plan, size_t *count) {
  *count = plan->n_mout;
  return plan->mout;
}

int daw_plan_sends(const DAW_PLAN *plan, uint32_t device, uint32_t slot) {
  for (size_t i = 0; plan && i < plan->n_nodes; i++) {
    if (plan->nodes[i].out_slot == slot + 1 &&
        plan->inst[plan->nodes[i].inst].id == device) {
      return 1;
    }
  }

  for (size_t i = 0; plan && i < plan->n_inst; i++) {
    if (plan->inst[i].out_slot == slot + 1 && plan->inst[i].id == device) {
      return 1; /* an instrument's (m4c) */
    }
  }

  return 0;
}
