#include "plan_internal.h"

/* --- macros and learned controllers ------------------------------------ */

typedef struct {
  RACK r;
  const DAW_DEVICE *d;
} RACK_AT;

static int rack_cmp(const void *a, const void *b) {
  const uint32_t x = ((const RACK_AT *)a)->r.id, y = ((const RACK_AT *)b)->r.id;
  return x < y ? -1 : x > y;
}

/* every rack in chain c (heard or not: its macros still have values),
 * depth racks around it */
static int racks_in(const DAW_CHAIN *c, RACK_AT **out, size_t *n, size_t *cap,
                    uint32_t depth) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    if (d->type->role == DAW_ROLE_RACK) {
      if (!daw_plan_grow(out, cap, *n, sizeof(RACK_AT))) {
        return 0;
      }
      RACK_AT *ra = &(*out)[(*n)++];
      memset(ra, 0, sizeof(*ra));
      ra->r.id = d->id;
      ra->r.type = d->type;
      ra->r.depth = depth;
      ra->d = d;
      const uint32_t np = d->type->n_params < DAW_RACK_ALL_FX
                              ? d->type->n_params
                              : DAW_RACK_ALL_FX;
      memcpy(ra->r.live, d->params, np * sizeof(float));
      memcpy(ra->r.now, d->params, np * sizeof(float));
    }
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      if (!racks_in(daw_rack_inner(d, k), out, n, cap,
                    depth + (d->type->role == DAW_ROLE_RACK))) {
        return 0;
      }
    }
  }
  return 1;
}

/* the earliest in_lat of d's instances (a rack's inner ones, its split
 * points'), INT64_MAX none */
static int64_t rack_lat(const DAW_PLAN *pl, const DAW_DEVICE *d) {
  int64_t lat = INT64_MAX;
  const INST *in = daw_plan_find(pl, d->id);
  if (!in && d->type->role == DAW_ROLE_RACK) {
    in = daw_plan_find(pl, BANDS_ID(d->id));
  }
  if (in) {
    lat = in->in_lat;
  }
  for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
    const DAW_CHAIN *c = daw_rack_inner(d, k);
    for (size_t i = 0; i < c->n_devices; i++) {
      const int64_t l = rack_lat(pl, c->devices[i]);
      lat = l < lat ? l : lat;
    }
  }
  return lat;
}

RACK *daw_plan_find_rack(const DAW_PLAN *pl, uint32_t id) {
  size_t lo = 0, hi = pl->n_racks;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (pl->racks[mid].id < id) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return lo < pl->n_racks && pl->racks[lo].id == id ? &pl->racks[lo] : NULL;
}

/* the device with id's parameter as a target: an instance or a rack;
 * 0 if it isn't in the plan (a muted chain's) or has no such parameter */
static int target(const DAW_PLAN *pl, uint32_t id, uint32_t param, uint32_t *at,
                  int *to_rack, const DAW_PARAM_INFO **info) {
  INST *in = daw_plan_find(pl, id);
  if (in && param < in->type->n_params) {
    *at = (uint32_t)(in - pl->inst);
    *to_rack = 0;
    *info = &in->type->params[param];
    return 1;
  }
  RACK *r = daw_plan_find_rack(pl, id);
  if (r && param < r->type->n_params && param < DAW_RACK_ALL_FX) {
    *at = (uint32_t)(r - pl->racks);
    *to_rack = 1;
    *info = &r->type->params[param];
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
  const ROUTE_AT *x = a, *y = b;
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

static uint32_t **modt_of(DAW_PLAN *pl, const ROUTE_AT *e, uint32_t *n) {
  if (e->to_rack) {
    *n = DAW_RACK_ALL_FX;
    return &pl->racks[e->target].modt;
  }
  *n = pl->inst[e->target].type->n_params;
  return &pl->inst[e->target].modt;
}

/* the racks' routes into modts[] and modr[], each modulated parameter
 * marked on its target; the racks with routes given their modulators'
 * state (prev's, by the rack's id) and the plan a clock; the instances'
 * queues grown for what a block's ticks may give them */
static int modulation(const RACK_AT *ra, size_t n, DAW_PLAN *pl, DAW_PLAN *prev,
                      DAW_PLAN *other) {
  size_t routes = 0;
  for (size_t i = 0; i < n; i++) {
    routes += ra[i].d->n_routes;
  }
  if (!routes) {
    return 1;
  }
  ROUTE_AT *at = malloc(routes * sizeof(*at));
  pl->modts = malloc(routes * sizeof(MODT));
  pl->modr = malloc(routes * sizeof(MODR));
  if (!at || !pl->modts || !pl->modr) {
    free(at);
    return 0;
  }
  size_t m = 0;
  for (size_t i = 0; i < n; i++) {
    const DAW_DEVICE *d = ra[i].d;
    for (size_t k = 0; k < d->n_routes; k++) {
      const DAW_MOD_ROUTE *r = &d->routes[k];
      ROUTE_AT e = {.r = {(uint32_t)i, r->mod, r->depth}, .seq = (uint32_t)m};
      if (r->mod < DAW_RACK_MODS &&
          target(pl, r->device, r->param, &e.target, &e.to_rack, &e.info) &&
          !(e.info->flags & DAW_PARAM_REBUILD)) {
        e.param = r->param;
        e.depth = e.to_rack ? pl->racks[e.target].depth : 0;
        at[m++] = e;
      }
    }
  }
  qsort(at, m, sizeof(*at), route_cmp);
  int ok = 1;
  for (size_t k = 0; k < m && ok; k++) {
    const ROUTE_AT *e = &at[k];
    const ROUTE_AT *before = k ? &at[k - 1] : NULL;
    if (!before || before->to_rack != e->to_rack ||
        before->target != e->target || before->param != e->param) {
      uint32_t np;
      uint32_t **modt = modt_of(pl, e, &np);
      if (!*modt && !(*modt = calloc(np, sizeof(uint32_t)))) {
        ok = 0;
        break;
      }
      const float base = e->to_rack ? pl->racks[e->target].live[e->param]
                                    : pl->inst[e->target].live[e->param];
      pl->modts[pl->n_modts] = (MODT){.target = e->target,
                                      .param = e->param,
                                      .to_rack = e->to_rack,
                                      .info = e->info,
                                      .base = base,
                                      .sent = base,
                                      .dirty = 1,
                                      .r0 = (uint32_t)pl->n_modr};
      (*modt)[e->param] = (uint32_t)++pl->n_modts;
    }
    pl->modr[pl->n_modr++] = e->r;
    pl->modts[pl->n_modts - 1].n_r++;
    RACK *r = &pl->racks[e->r.rack];
    if (!r->mods) {
      RACK *old = prev ? daw_plan_find_rack(prev, r->id) : NULL;
      int w = 0;
      if ((!old || !old->mods || old->given) && other) {
        old = daw_plan_find_rack(other, r->id); /* its track moved sides */
        w = 1;
      }
      if (old && old->mods && !old->given) {
        r->mods = old->mods;
        r->borrowed = 1;
        r->other = w;
        r->from = (uint32_t)(old - (w ? other : prev)->racks);
        old->given = 1; /* undone on failure */
      } else if ((r->mods = malloc(sizeof(DAW_MODS)))) {
        /* seeded by its place in the tree, not its id (a process-wide
         * count): the same project, the same bits, whatever was loaded
         * before it */
        daw_mods_init(r->mods, (uint32_t)e->r.rack);
      } else {
        ok = 0;
      }
    }
  }
  free(at);
  if (ok) {
    ok = (pl->shown = calloc(pl->n_modts + 2 * DAW_RACK_MODS * pl->n_racks,
                             sizeof(*pl->shown))) != NULL;
    for (size_t k = 0; ok && k < pl->n_modts; k++) {
      atomic_init(&pl->shown[k], bits_of(pl->modts[k].sent));
    }
  }
  if (ok && !pl->clock) {
    if (prev && prev->clock && !prev->clock_given) {
      pl->clock = prev->clock;
      pl->clock_borrowed = 1;
      prev->clock_given = 1;
    } else {
      ok = (pl->clock = calloc(1, sizeof(MOD_CLOCK))) != NULL;
    }
  }
  /* a block's ticks into the queues: a modulated parameter's, and --
   * once a rack's parameter is modulated (a macro: its fan-out each
   * tick) -- every mapped one's */
  int racks_moved = 0;
  for (size_t k = 0; k < pl->n_modts; k++) {
    racks_moved |= pl->modts[k].to_rack;
    if (!pl->modts[k].to_rack) {
      pl->inst[pl->modts[k].target].param_cap += MOD_TICKS;
      pl->inst[pl->modts[k].target].reached = 1;
    }
  }
  for (size_t k = 0; racks_moved && k < pl->n_maps; k++) {
    if (!pl->maps[k].to_rack) {
      pl->inst[pl->maps[k].target].param_cap += MOD_TICKS;
      pl->inst[pl->maps[k].target].reached = 1;
    }
  }
  for (size_t k = 0; k < pl->n_racks && racks_moved; k++) {
    for (int dry = 0; dry < 2; dry++) { /* its split points, a dry's too */
      INST *in = daw_plan_find(pl, dry ? DRY_ID(pl->racks[k].id)
                                       : BANDS_ID(pl->racks[k].id));
      if (in) {
        in->param_cap += MOD_TICKS * (DAW_RACK_BANDS_MAX - 1);
        in->reached = 1;
      }
    }
    INST *in = daw_plan_find(pl, MIX_ID(pl->racks[k].id));
    if (in) { /* its dry / wet and gain */
      in->param_cap += MOD_TICKS * RACKMIX_PARAMS;
      in->reached = 1;
    }
  }
  /* room for a lane's move every control period of a block (automate):
   * on its device, or on what its rack's macro maps */
  const uint32_t moves = DAW_MAX_BLOCK / DAW_FX_STEP + 1;
  for (size_t i = 0; i < pl->n_autos; i++) {
    const AUTO *a = &pl->autos[i];
    uint32_t to;
    int to_rack;
    const DAW_PARAM_INFO *info;
    if (a->mixer || !target(pl, a->device, a->param, &to, &to_rack, &info)) {
      continue;
    }
    if (!to_rack) {
      pl->inst[to].param_cap += moves;
      continue;
    }
    const RACK *r = &pl->racks[to];
    if (daw_rack_split_param(a->param) || a->param >= DAW_RACK_ALL) {
      INST *in = daw_plan_find(
          pl, daw_rack_split_param(a->param) ? BANDS_ID(r->id) : MIX_ID(r->id));
      if (in) {
        in->param_cap += moves;
      }
      in = daw_rack_split_param(a->param) ? daw_plan_find(pl, DRY_ID(r->id))
                                          : NULL;
      if (in) {
        in->param_cap += moves;
      }
      continue;
    }
    for (uint32_t j = r->map0; j < r->map0 + r->n_maps; j++) {
      if (!pl->maps[j].to_rack) {
        pl->inst[pl->maps[j].target].param_cap += moves;
      }
    }
  }
  return ok && daw_plan_queues(pl);
}

int daw_plan_controls(const DAW_PROJECT *p, DAW_PLAN *pl, DAW_PLAN *prev,
                      DAW_PLAN *other) {
  RACK_AT *ra = NULL;
  size_t n = 0, cap = 0;
  int ok = 1;
  for (size_t i = 0; i < p->n_tracks && ok; i++) {
    ok = racks_in(&p->tracks[i]->chain, &ra, &n, &cap, 0);
  }
  ok = ok && racks_in(&p->master, &ra, &n, &cap, 0);
  size_t maps = 0;
  for (size_t i = 0; ok && i < n; i++) {
    maps += ra[i].d->n_maps;
  }
  if (ok && n) {
    qsort(ra, n, sizeof(*ra), rack_cmp);
    pl->racks = malloc(n * sizeof(RACK));
    pl->maps = malloc((maps ? maps : 1) * sizeof(MAP));
    ok = pl->racks && pl->maps;
  }
  for (size_t i = 0; ok && i < n; i++) {
    pl->racks[i] = ra[i].r;
  }
  pl->n_racks = ok ? n : 0;
  for (size_t i = 0; ok && i < n; i++) {
    RACK *r = &pl->racks[i];
    r->map0 = (uint32_t)pl->n_maps;
    for (size_t m = 0; m < ra[i].d->n_maps; m++) {
      const DAW_MACRO_MAP *mp = &ra[i].d->maps[m];
      MAP c = {.macro = mp->macro, .min = mp->min, .max = mp->max};
      if (mp->macro < DAW_MACROS &&
          target(pl, mp->device, mp->param, &c.target, &c.to_rack, &c.info)) {
        c.param = mp->param;
        pl->maps[pl->n_maps++] = c;
      }
    }
    r->n_maps = (uint32_t)pl->n_maps - r->map0;
  }
  ok = ok && modulation(ra, n, pl, prev, other);
  for (size_t i = 0; ok && i < n; i++) {
    const int64_t lat = rack_lat(pl, ra[i].d);
    pl->racks[i].shift = lat == INT64_MAX ? 0 : lat;
  }
  for (size_t k = 0; ok && k < pl->n_ears; k++) { /* d13b */
    RACK *r = daw_plan_find_rack(pl, pl->ears[k].rack_id);
    if (r && r->mods) {
      pl->ears[k].rack = (int)(r - pl->racks);
      if (!r->heard && !(r->heard = malloc(NOTE_QUEUE * sizeof(DAW_NOTE_AT)))) {
        ok = 0;
      }
    }
  }
  free(ra);
  if (ok && p->n_learn) {
    pl->learn = malloc(p->n_learn * sizeof(LEARN));
    ok = pl->learn != NULL;
  }
  for (size_t i = 0; ok && i < p->n_learn; i++) {
    LEARN c = {.l = p->learn[i]};
    c.l.msb = 0;
    if (target(pl, c.l.device, c.l.param, &c.target, &c.to_rack, &c.info)) {
      pl->learn[pl->n_learn++] = c;
    }
  }
  if (ok) {
    pl->work = malloc((pl->n_maps + 1) * sizeof(WORK));
    ok = pl->work != NULL;
  }
  return ok;
}

/* the tracks' automation lanes with points, not overridden, compiled
 * (d5c): before the faders' ramps are made (a lane may make a GAIN) */
void daw_plan_automation(BUILD *b) {
  const DAW_PROJECT *p = b->p;
  DAW_PLAN *pl = b->pl;
  for (size_t i = 0; i < p->n_tracks && !b->failed; i++) {
    const DAW_TRACK *t = p->tracks[i];
    for (size_t k = 0; k < t->n_envs && !b->failed; k++) {
      const DAW_ENVELOPE *e = t->envs[k];
      const DAW_PARAM_INFO *info = daw_env_info(p, t, e, NULL);
      /* a frozen track's devices' lanes are in its file (d9e) */
      if (!e->n_points || e->off || !info ||
          (t->frozen && e->kind != DAW_AUTO_MIXER)) {
        continue;
      }
      if (!daw_plan_grow(&pl->autos, &pl->cap_autos, pl->n_autos,
                         sizeof(AUTO))) {
        daw_plan_fail(b, "out of memory");
        return;
      }
      AUTO *a = &pl->autos[pl->n_autos++];
      *a = (AUTO){.mixer = e->kind == DAW_AUTO_MIXER,
                  .device = e->device,
                  .param = e->param,
                  .info = info,
                  .n = e->n_points};
      if (a->mixer) {
        const uint32_t which =
            e->param < DAW_MIXER_SEND ? 0 : 1 + (e->param - DAW_MIXER_SEND);
        a->gain = daw_plan_gain_of(b, t->id, which, &t->chain.mixer, 0);
        a->shift = pl->heard[i].lat;
      } else {
        for (size_t m = 0; m < pl->n_inst; m++) {
          if (pl->inst[m].id == e->device) {
            a->shift = pl->inst[m].in_lat;
          }
        }
      }
      a->frame = malloc(e->n_points * sizeof(*a->frame));
      a->value = malloc(e->n_points * sizeof(*a->value));
      a->curve = malloc(e->n_points * sizeof(*a->curve));
      a->shape = malloc(e->n_points * sizeof(*a->shape));
      if (!a->frame || !a->value || !a->curve || !a->shape) {
        daw_plan_fail(b, "out of memory");
        return;
      }
      for (size_t j = 0; j < e->n_points; j++) {
        a->frame[j] = daw_tempo_map_frame(&p->tempo, e->points[j].tick);
        a->value[j] = e->points[j].value;
        a->curve[j] = e->points[j].curve;
        a->shape[j] = e->points[j].shape;
      }
    }
  }
  size_t mixer = 0;
  for (size_t i = 0; i < pl->n_autos; i++) {
    mixer += (size_t)pl->autos[i].mixer;
  }
  pl->cap_gev = mixer * (DAW_MAX_BLOCK / DAW_FX_STEP + 2);
  pl->gev = pl->cap_gev ? malloc(pl->cap_gev * sizeof(*pl->gev)) : NULL;
  if (pl->cap_gev && !pl->gev) {
    daw_plan_fail(b, "out of memory");
  }
  pl->auto_next = -1;
}

/* a change into the instance's queue for its next block, at offset; a
 * later change to the same parameter at the same offset replaces the one
 * queued. The lanes' (every control period) come before modulation's
 * ticks (d13): each goes in at its offset, the queue sorted by it. */
void daw_plan_put_at(DAW_PLAN *pl, INST *in, uint32_t index, float v,
                     uint32_t offset) {
  /* a MIDI effect's: it's run before the ticks (the notes its envelopes
   * hear come from it) -- its change a block late, at its start */
  offset = in->type->role == DAW_ROLE_MIDI ? 0 : offset;
  /* after every change at or before offset: the queue sorted by it */
  uint32_t k = in->n_params;
  while (k > 0 && in->params[k - 1].offset > offset) {
    k--;
  }
  for (uint32_t i = k; i-- > 0 && in->params[i].offset == offset;) {
    if (in->params[i].index == index) {
      in->params[i].value = v;
      return;
    }
  }
  if (in->n_params == in->param_cap) {
    pl->dropped++;
    return;
  }
  memmove(in->params + k + 1, in->params + k,
          (in->n_params - k) * sizeof(*in->params));
  in->params[k] = (DAW_PARAM_AT){offset, index, v};
  in->n_params++;
}

/* a parameter set (a knob, a lane, a macro, a learned controller): queued
 * at offset, or -- modulated -- its base, given with its modulation at
 * the next tick */
void daw_plan_set_at(DAW_PLAN *pl, INST *in, uint32_t index, float v,
                     uint32_t offset) {
  in->live[index] = v;
  if (in->modt && in->modt[index]) {
    MODT *t = &pl->modts[in->modt[index] - 1];
    t->base = v;
    t->dirty = 1;
    return;
  }
  daw_plan_put_at(pl, in, index, v, offset);
}

/* a rack's parameter set at offset, and what its macro moves: through
 * the work list, breadth by breadth, never recursing (a macro's targets
 * are deeper racks, so it ends; a list too short drops and counts). A
 * modulated one (d13) is its base, given with its modulation at the next
 * tick -- unless it's that being given (modulated: the first one). */
void daw_plan_rack_move(DAW_PLAN *pl, uint32_t rack, uint32_t index, float v,
                        uint32_t offset, int modulated) {
  size_t n = 0;
  pl->work[n++] = (WORK){rack, index, v};
  while (n) {
    const WORK w = pl->work[--n];
    RACK *r = &pl->racks[w.rack];
    if (!modulated) {
      r->live[w.index] = w.v;
      if (r->modt && r->modt[w.index]) {
        MODT *t = &pl->modts[r->modt[w.index] - 1];
        t->base = w.v;
        t->dirty = 1;
        continue;
      }
    }
    modulated = 0;
    r->now[w.index] = w.v;
    if (w.index < DAW_RACK_MACRO(0)) {
      daw_plan_chains_heard(pl, r->id, w.v); /* the selector (d9a) */
      continue;
    }
    if (daw_rack_split_param(w.index)) {  /* a split point: its bands' */
      for (int dry = 0; dry < 2; dry++) { /* and a dry's copy of them */
        INST *in = daw_plan_find(pl, dry ? DRY_ID(r->id) : BANDS_ID(r->id));
        if (in) {
          daw_plan_set_at(pl, in, w.index - DAW_RACK_SPLIT(0), w.v, offset);
        }
      }
      continue;
    }
    if (w.index >= DAW_RACK_ALL) { /* its dry / wet or gain: its mix's */
      INST *in = daw_plan_find(pl, MIX_ID(r->id));
      if (in) {
        daw_plan_set_at(pl, in, w.index - DAW_RACK_MIX, w.v, offset);
      }
      continue;
    }
    if (w.index >= DAW_RACK_PARAMS) {
      continue; /* a modulator's: read at its ticks */
    }
    const uint32_t macro = w.index - DAW_RACK_MACRO(0);
    for (uint32_t m = r->map0; m < r->map0 + r->n_maps; m++) {
      const MAP *mp = &pl->maps[m];
      if (mp->macro != macro) {
        continue;
      }
      const float to = daw_map_value(mp->info, mp->min, mp->max, w.v / 127.0);
      if (!mp->to_rack) {
        daw_plan_set_at(pl, &pl->inst[mp->target], mp->param, to, offset);
      } else if (n < pl->n_maps + 1) {
        pl->work[n++] = (WORK){mp->target, mp->param, to};
      } else {
        pl->dropped++;
      }
    }
  }
}

int daw_plan_param_at(DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                      float value, uint32_t offset) {
  uint32_t at;
  int to_rack;
  const DAW_PARAM_INFO *info;
  if (!target(pl, device_id, index, &at, &to_rack, &info)) {
    return 0;
  }
  value = daw_param_clamp(info, value);
  if (to_rack) {
    daw_plan_rack_move(pl, at, index, value, offset, 0);
  } else {
    daw_plan_set_at(pl, &pl->inst[at], index, value, offset);
  }
  return 1;
}

int daw_plan_param(DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                   float value) {
  return daw_plan_param_at(pl, device_id, index, value, 0);
}

int daw_plan_learn(DAW_PLAN *pl, const DAW_MIDI_EVENT *ev) {
  int took = 0;
  for (size_t i = 0; i < pl->n_learn; i++) {
    LEARN *c = &pl->learn[i];
    const float now = c->to_rack ? pl->racks[c->target].live[c->l.param]
                                 : pl->inst[c->target].live[c->l.param];
    float v;
    if (!daw_learn_take(&c->l, ev, c->info, now, &v)) {
      continue;
    }
    took = 1;
    if (v == now) {
      continue;
    }
    if (c->to_rack) {
      daw_plan_rack_move(pl, c->target, c->l.param, v, 0, 0);
    } else {
      daw_plan_queue_param(pl, &pl->inst[c->target], c->l.param, v);
    }
  }
  return took;
}

int daw_plan_modulated(const DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                       float *out) {
  uint32_t at;
  int to_rack;
  const DAW_PARAM_INFO *info;
  if (!target(pl, device_id, index, &at, &to_rack, &info)) {
    return 0;
  }
  const uint32_t *modt = to_rack ? pl->racks[at].modt : pl->inst[at].modt;
  if (modt && modt[index]) {
    *out = pl->modts[modt[index] - 1].sent;
    return 2;
  }
  *out = to_rack ? pl->racks[at].live[index] : pl->inst[at].live[index];
  return 1;
}

int daw_plan_mod_now(const DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                     float *out) {
  uint32_t at;
  int to_rack;
  const DAW_PARAM_INFO *info;
  if (!pl || !pl->shown ||
      !target(pl, device_id, index, &at, &to_rack, &info)) {
    return pl && pl->with && daw_plan_mod_now(pl->with, device_id, index, out);
  }
  const uint32_t *modt = to_rack ? pl->racks[at].modt : pl->inst[at].modt;
  if (!modt || !modt[index]) {
    return 0;
  }
  *out = float_of(
      atomic_load_explicit(&pl->shown[modt[index] - 1], memory_order_relaxed));
  return 1;
}

int daw_plan_rack_mod(const DAW_PLAN *pl, uint32_t rack_id, int k, float *value,
                      float *phase) {
  const RACK *r = pl && pl->shown && k >= 0 && k < DAW_RACK_MODS
                      ? daw_plan_find_rack(pl, rack_id)
                      : NULL;
  if (!r || !r->mods) {
    return pl && pl->with &&
           daw_plan_rack_mod(pl->with, rack_id, k, value, phase);
  }
  const _Atomic uint32_t *at =
      pl->shown + pl->n_modts +
      2 * (DAW_RACK_MODS * (size_t)(r - pl->racks) + (size_t)k);
  *value = float_of(atomic_load_explicit(&at[0], memory_order_relaxed));
  *phase = float_of(atomic_load_explicit(&at[1], memory_order_relaxed));
  return 1;
}

int daw_plan_value(const DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                   float *out) {
  uint32_t at;
  int to_rack;
  const DAW_PARAM_INFO *info;
  if (!target(pl, device_id, index, &at, &to_rack, &info)) {
    return 0;
  }
  *out = to_rack ? pl->racks[at].live[index] : pl->inst[at].live[index];
  return 1;
}

/* ev at offset as the parameter in's type maps it to (midi_param); 0 if
 * it maps none */
static int mapped(DAW_PLAN *pl, INST *in, uint32_t offset,
                  const DAW_CTL_EVENT *ev) {
  float value;
  const int controller = daw_ctl_controller(ev, &value);
  const int k = controller >= 0 && in->type->midi_param
                    ? in->type->midi_param(in->type, (uint32_t)controller)
                    : -1;
  if (k < 0 || (uint32_t)k >= in->type->n_params) {
    return 0;
  }
  const DAW_PARAM_INFO *pi = &in->type->params[k];
  /* a bend (-1..1) onto a parameter of 0..1 or so (a plugin's normalized
   * one): its middle at rest */
  if (controller == DAW_CTL_BEND && pi->min >= 0.0f) {
    value = pi->min + (value + 1.0f) * 0.5f * (pi->max - pi->min);
  }
  daw_plan_set_at(pl, in, (uint32_t)k, daw_param_clamp(pi, value), offset);
  return 1;
}

/* ev at offset into an instance's queue, after those at or before it */
static void queue_ctl(DAW_PLAN *pl, INST *in, uint32_t offset,
                      const DAW_CTL_EVENT *ev) {
  if (in->n_ctls == CTL_QUEUE) {
    pl->dropped++;
    return;
  }
  uint32_t k = in->n_ctls++;
  while (k > 0 && in->ctls[k - 1].offset > offset) {
    in->ctls[k] = in->ctls[k - 1];
    k--;
  }
  in->ctls[k] = (DAW_CTL_AT){offset, *ev};
}

void daw_plan_ctl_at(DAW_PLAN *pl, size_t track, uint32_t offset,
                     const DAW_CTL_EVENT *ev) {
  const int poly = ev->kind == DAW_EV_POLY_PRESSURE;
  /* a MIDI Out takes them as they come, beside the instruments */
  for (size_t i = 0; i < pl->n_nodes; i++) {
    const TARGET *t = &pl->nodes[i];
    INST *in = &pl->inst[t->inst];
    if (t->track == track && in->type->sends_midi &&
        !(poly && (ev->number < t->key_lo || ev->number > t->key_hi))) {
      queue_ctl(pl, in, offset, ev);
    }
  }
  for (size_t i = 0; i < pl->n_targets; i++) {
    const TARGET *t = &pl->targets[i];
    if (t->track != track ||
        (poly && (ev->number < t->key_lo || ev->number > t->key_hi))) {
      continue;
    }
    /* an instrument behind several zones of one track: once (a poly
     * pressure goes to each zone its key is in, played as the zone plays
     * it) */
    int seen = 0;
    for (size_t j = 0; !poly && !seen && j < i; j++) {
      seen = pl->targets[j].track == track && pl->targets[j].inst == t->inst;
    }
    INST *in = &pl->inst[t->inst];
    if (seen || mapped(pl, in, offset, ev)) {
      continue;
    }
    DAW_CTL_EVENT e = *ev;
    if (poly && t->play >= 0) {
      e.number = (uint16_t)t->play;
    }
    queue_ctl(pl, in, offset, &e);
  }
}

void daw_plan_ctl(DAW_PLAN *pl, size_t track, const DAW_CTL_EVENT *ev) {
  daw_plan_ctl_at(pl, track, 0, ev);
}

void daw_plan_shadow(DAW_PLAN *pl, uint32_t device_id, uint32_t index,
                     float value) {
  INST *in = daw_plan_find(pl, device_id);
  if (!in && pl->with) {
    daw_plan_shadow(pl->with, device_id, index, value);
  } else if (in && index < in->type->n_params) {
    in->shadow[index] = daw_param_clamp(&in->type->params[index], value);
  }
}

uint32_t daw_plan_dropped(const DAW_PLAN *pl) { return pl->dropped; }

const DAW_PLAN_MIDI *daw_plan_midi_out(const DAW_PLAN *pl, size_t *n) {
  *n = pl->n_mout;
  return pl->mout;
}

uint32_t daw_plan_midi_dropped(const DAW_PLAN *pl) { return pl->mout_dropped; }

int daw_plan_sends(const DAW_PLAN *pl, uint32_t device, uint32_t slot) {
  for (size_t i = 0; pl && i < pl->n_nodes; i++) {
    if (pl->nodes[i].out_slot == slot + 1 &&
        pl->inst[pl->nodes[i].inst].id == device) {
      return 1;
    }
  }
  for (size_t i = 0; pl && i < pl->n_inst; i++) {
    if (pl->inst[i].out_slot == slot + 1 && pl->inst[i].id == device) {
      return 1; /* an instrument's (m4c) */
    }
  }
  return 0;
}
