#include "control.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

float daw_map_value(const DAW_PARAM_INFO *p, float min, float max, double t) {
  t = t < 0.0 ? 0.0 : t > 1.0 ? 1.0 : t;
  const double n0 = daw_param_to_norm(p, min), n1 = daw_param_to_norm(p, max);
  return daw_param_clamp(p, daw_param_from_norm(p, n0 + (n1 - n0) * t));
}

static uint8_t seven(float v) {
  const float x = v * 127.0f + 0.5f;
  return (uint8_t)(x < 0.0f ? 0 : x > 127.0f ? 127 : (int)x);
}

int daw_learn_take(DAW_LEARN *l, const DAW_MIDI_EVENT *ev,
                   const DAW_PARAM_INFO *p, float current, float *out) {
  if (ev->channel != l->channel) {
    return 0;
  }
  double t;
  switch (l->kind) {
  case DAW_LEARN_CC:
    if (ev->kind != DAW_MIDI_CC || ev->data1 != l->number) {
      return 0;
    }
    t = ev->value;
    break;
  case DAW_LEARN_CC14:
    if (ev->kind != DAW_MIDI_CC) {
      return 0;
    }
    if (ev->data1 == l->number) {
      /* the MSB alone: its LSB comes next, or never (a 7-bit sender) */
      l->msb = seven(ev->value);
      t = (double)(l->msb << 7) / 16383.0;
    } else if (ev->data1 == l->number + 32) {
      t = (double)((l->msb << 7) | seven(ev->value)) / 16383.0;
    } else {
      return 0;
    }
    break;
  case DAW_LEARN_NOTE:
    if ((ev->kind != DAW_MIDI_NOTE_ON && ev->kind != DAW_MIDI_NOTE_OFF) ||
        ev->data1 != l->number) {
      return 0;
    }
    *out = current;
    if (ev->kind == DAW_MIDI_NOTE_ON) {
      /* to whichever end it's further from */
      const double c = daw_param_to_norm(p, current);
      const double lo = daw_param_to_norm(p, l->min);
      const double hi = daw_param_to_norm(p, l->max);
      *out = fabs(c - hi) < fabs(c - lo) ? daw_param_clamp(p, l->min)
                                         : daw_param_clamp(p, l->max);
    }
    return 1;
  default:
    return 0;
  }
  *out = daw_map_value(p, l->min, l->max, t);
  return 1;
}

/* --- the model --------------------------------------------------------- */

void daw_control_move(DAW_PROJECT *p, DAW_DEVICE *d, uint32_t index, float v,
                      DAW_MOVED fn, void *user) {
  if (index >= d->type->n_params) {
    return;
  }
  v = daw_param_clamp(&d->type->params[index], v);
  d->params[index] = v;
  if (fn) {
    fn(user, d, index, v);
  }
  if (d->type->role != DAW_ROLE_RACK || index < DAW_RACK_MACRO(0) ||
      index >= DAW_RACK_MACRO(DAW_MACROS)) {
    return;
  }
  /* the macro's mappings: they go deeper each time (a mapping's target
   * is inside its rack, or the rack's own selector), so this ends */
  const uint32_t macro = index - DAW_RACK_MACRO(0);
  const double t = v / 127.0;
  for (size_t m = 0; m < d->n_maps; m++) {
    const DAW_MACRO_MAP mp = d->maps[m];
    DAW_DEVICE *to = mp.device == d->id ? d : daw_project_device(p, mp.device);
    if (mp.macro != macro || !to || mp.param >= to->type->n_params ||
        (to == d && !daw_rack_own(mp.param))) {
      continue;
    }
    daw_control_move(
        p, to, mp.param,
        daw_map_value(&to->type->params[mp.param], mp.min, mp.max, t), fn,
        user);
  }
}

/* the racks of a chain, depth first, until fn says stop (non-NULL) */
typedef DAW_MACRO_MAP *(*RACK_FN)(DAW_DEVICE *rack, uint32_t id,
                                  uint32_t param);

static DAW_MACRO_MAP *each_rack(DAW_CHAIN *c, RACK_FN fn, uint32_t id,
                                uint32_t param, DAW_DEVICE **rack) {
  for (size_t i = 0; i < c->n_devices; i++) {
    DAW_DEVICE *d = c->devices[i];
    DAW_MACRO_MAP *m = d->type->role == DAW_ROLE_RACK ? fn(d, id, param) : NULL;
    if (m) {
      *rack = d;
      return m;
    }
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      m = each_rack(daw_rack_inner(d, k), fn, id, param, rack);
      if (m) {
        return m;
      }
    }
  }
  return NULL;
}

static DAW_MACRO_MAP *map_in(DAW_DEVICE *rack, uint32_t id, uint32_t param) {
  for (size_t m = 0; m < rack->n_maps; m++) {
    if (rack->maps[m].device == id && rack->maps[m].param == param &&
        !rack->maps[m].by_id) {
      return &rack->maps[m];
    }
  }
  return NULL;
}

DAW_MACRO_MAP *daw_macro_of(DAW_PROJECT *p, uint32_t id, uint32_t param,
                            DAW_DEVICE **rack) {
  DAW_DEVICE *r = NULL;
  DAW_MACRO_MAP *m = NULL;
  for (size_t i = 0; i < p->n_tracks && !m; i++) {
    m = each_rack(&p->tracks[i]->chain, map_in, id, param, &r);
  }
  if (!m) {
    m = each_rack(&p->master, map_in, id, param, &r);
  }
  if (rack) {
    *rack = m ? r : NULL;
  }
  return m;
}

int daw_macro_unmap(DAW_PROJECT *p, uint32_t id, uint32_t param) {
  DAW_DEVICE *rack;
  DAW_MACRO_MAP *m = daw_macro_of(p, id, param, &rack);
  if (!m) {
    return 0;
  }
  const size_t at = (size_t)(m - rack->maps);
  memmove(m, m + 1, (rack->n_maps - at - 1) * sizeof(*m));
  rack->n_maps--;
  return 1;
}

/* a free slot at the end of rack's mappings (routes); NULL out of memory */
static DAW_MACRO_MAP *map_push(DAW_DEVICE *rack) {
  if (rack->n_maps == rack->cap_maps) {
    size_t cap = rack->cap_maps ? rack->cap_maps * 2 : 4;
    DAW_MACRO_MAP *n = realloc(rack->maps, cap * sizeof(*n));
    if (!n) {
      return NULL;
    }
    rack->maps = n;
    rack->cap_maps = cap;
  }
  return &rack->maps[rack->n_maps++];
}

static DAW_MOD_ROUTE *route_push(DAW_DEVICE *rack) {
  if (rack->n_routes == rack->cap_routes) {
    size_t cap = rack->cap_routes ? rack->cap_routes * 2 : 4;
    DAW_MOD_ROUTE *n = realloc(rack->routes, cap * sizeof(*n));
    if (!n) {
      return NULL;
    }
    rack->routes = n;
    rack->cap_routes = cap;
  }
  return &rack->routes[rack->n_routes++];
}

static int automatable(const DAW_DEVICE *d, uint32_t param) {
  return param < d->type->n_params &&
         (d->type->params[param].flags & DAW_PARAM_AUTOMATE);
}

DAW_MACRO_MAP *daw_macro_map(DAW_PROJECT *p, DAW_DEVICE *rack, uint32_t macro,
                             const DAW_DEVICE *target, uint32_t param) {
  const int own = target == rack && daw_rack_own(param);
  if (rack->type->role != DAW_ROLE_RACK || macro >= DAW_MACROS ||
      !automatable(target, param) ||
      (!own && !daw_rack_holds(rack, target->id))) {
    return NULL;
  }
  daw_macro_unmap(p, target->id, param);
  daw_learn_remove(p, target->id, param);
  DAW_MACRO_MAP *m = map_push(rack);
  if (m) {
    const DAW_PARAM_INFO *pi = &target->type->params[param];
    *m = (DAW_MACRO_MAP){macro, target->id, param, pi->min, pi->max, 0};
  }
  return m;
}

DAW_MACRO_MAP *daw_macro_map_by_id(DAW_DEVICE *rack, uint32_t macro,
                                   const DAW_DEVICE *target, uint32_t id,
                                   float min, float max) {
  if (rack->type->role != DAW_ROLE_RACK || macro >= DAW_MACROS ||
      !daw_type_missing(target->type) || !daw_rack_holds(rack, target->id)) {
    return NULL;
  }
  DAW_MACRO_MAP *m = map_push(rack);
  if (m) {
    *m = (DAW_MACRO_MAP){macro, target->id, id, min, max, 1};
  }
  return m;
}

DAW_MOD_ROUTE *daw_mod_route_of(DAW_DEVICE *rack, uint32_t mod, uint32_t id,
                                uint32_t param) {
  for (size_t m = 0; m < rack->n_routes; m++) {
    DAW_MOD_ROUTE *r = &rack->routes[m];
    if (r->mod == mod && r->device == id && r->param == param && !r->by_id) {
      return r;
    }
  }
  return NULL;
}

DAW_MOD_ROUTE *daw_mod_route(DAW_DEVICE *rack, uint32_t mod,
                             const DAW_DEVICE *target, uint32_t param,
                             float depth) {
  const int own = target == rack && daw_rack_own_mod(param);
  if (rack->type->role != DAW_ROLE_RACK || mod >= DAW_RACK_MODS ||
      !automatable(target, param) ||
      (target->type->params[param].flags & DAW_PARAM_REBUILD) ||
      (!own && !daw_rack_holds(rack, target->id))) {
    return NULL;
  }
  depth = depth < -1.0f ? -1.0f : depth > 1.0f ? 1.0f : depth;
  DAW_MOD_ROUTE *r = daw_mod_route_of(rack, mod, target->id, param);
  if (r) {
    r->depth = depth;
    return r;
  }
  r = route_push(rack);
  if (r) {
    *r = (DAW_MOD_ROUTE){mod, target->id, param, depth, 0};
  }
  return r;
}

DAW_MOD_ROUTE *daw_mod_route_by_id(DAW_DEVICE *rack, uint32_t mod,
                                   const DAW_DEVICE *target, uint32_t id,
                                   float depth) {
  if (rack->type->role != DAW_ROLE_RACK || mod >= DAW_RACK_MODS ||
      !daw_type_missing(target->type) || !daw_rack_holds(rack, target->id)) {
    return NULL;
  }
  DAW_MOD_ROUTE *r = route_push(rack);
  if (r) {
    depth = depth < -1.0f ? -1.0f : depth > 1.0f ? 1.0f : depth;
    *r = (DAW_MOD_ROUTE){mod, target->id, id, depth, 1};
  }
  return r;
}

int daw_mod_unroute(DAW_DEVICE *rack, uint32_t mod, uint32_t id,
                    uint32_t param) {
  DAW_MOD_ROUTE *r = daw_mod_route_of(rack, mod, id, param);
  if (!r) {
    return 0;
  }
  const size_t at = (size_t)(r - rack->routes);
  memmove(r, r + 1, (rack->n_routes - at - 1) * sizeof(*r));
  rack->n_routes--;
  return 1;
}

typedef struct {
  uint32_t id, param;
  DAW_ROUTE_FN fn;
  void *user;
  size_t n;
} ROUTES_ON;

static void routes_in(DAW_CHAIN *c, ROUTES_ON *q) {
  for (size_t i = 0; i < c->n_devices; i++) {
    DAW_DEVICE *d = c->devices[i];
    for (size_t m = 0; d->type->role == DAW_ROLE_RACK && m < d->n_routes; m++) {
      const DAW_MOD_ROUTE *r = &d->routes[m];
      if (r->device == q->id && r->param == q->param && !r->by_id) {
        q->n++;
        if (q->fn) {
          q->fn(q->user, d, r);
        }
      }
    }
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      routes_in(daw_rack_inner(d, k), q);
    }
  }
}

size_t daw_mod_routes_on(DAW_PROJECT *p, uint32_t id, uint32_t param,
                         DAW_ROUTE_FN fn, void *user) {
  ROUTES_ON q = {id, param, fn, user, 0};
  for (size_t i = 0; i < p->n_tracks; i++) {
    routes_in(&p->tracks[i]->chain, &q);
  }
  routes_in(&p->master, &q);
  return q.n;
}

DAW_LEARN *daw_learn_of(DAW_PROJECT *p, uint32_t id, uint32_t param) {
  for (size_t i = 0; i < p->n_learn; i++) {
    if (p->learn[i].device == id && p->learn[i].param == param &&
        !p->learn[i].by_id) {
      return &p->learn[i];
    }
  }
  return NULL;
}

int daw_learn_remove(DAW_PROJECT *p, uint32_t id, uint32_t param) {
  DAW_LEARN *l = daw_learn_of(p, id, param);
  if (!l) {
    return 0;
  }
  const size_t at = (size_t)(l - p->learn);
  memmove(l, l + 1, (p->n_learn - at - 1) * sizeof(*l));
  p->n_learn--;
  return 1;
}

DAW_LEARN *daw_learn_set(DAW_PROJECT *p, const DAW_DEVICE *d, uint32_t param,
                         const DAW_MIDI_EVENT *ev, int *pair) {
  if (pair) {
    *pair = 0;
  }
  const int cc = ev->kind == DAW_MIDI_CC && ev->data1 < 120;
  if ((!cc && ev->kind != DAW_MIDI_NOTE_ON) || !automatable(d, param) ||
      daw_macro_of(p, d->id, param, NULL)) {
    return NULL;
  }
  DAW_LEARN *l = daw_learn_of(p, d->id, param);
  /* the LSB of the pair it's learning: one 14-bit controller */
  if (l && cc && l->kind == DAW_LEARN_CC && l->channel == ev->channel &&
      ev->data1 >= 32 && ev->data1 < 64 && l->number == ev->data1 - 32) {
    l->kind = DAW_LEARN_CC14;
    if (pair) {
      *pair = 1;
    }
    return l;
  }
  if (l) {
    daw_learn_remove(p, d->id, param);
  }
  if (p->n_learn == p->cap_learn) {
    size_t cap = p->cap_learn ? p->cap_learn * 2 : 8;
    DAW_LEARN *n = realloc(p->learn, cap * sizeof(*n));
    if (!n) {
      return NULL;
    }
    p->learn = n;
    p->cap_learn = cap;
  }
  const DAW_PARAM_INFO *pi = &d->type->params[param];
  l = &p->learn[p->n_learn++];
  *l = (DAW_LEARN){.kind = cc ? DAW_LEARN_CC : DAW_LEARN_NOTE,
                   .channel = ev->channel & 15,
                   .number = ev->data1 & 127,
                   .device = d->id,
                   .param = param,
                   .min = pi->min,
                   .max = pi->max};
  return l;
}

int daw_learn_apply(DAW_PROJECT *p, const DAW_MIDI_EVENT *ev, DAW_MOVED fn,
                    void *user) {
  int took = 0;
  for (size_t i = 0; i < p->n_learn; i++) {
    DAW_LEARN *l = &p->learn[i];
    DAW_DEVICE *d = daw_project_device(p, l->device);
    float v;
    if (!d || l->param >= d->type->n_params ||
        !daw_learn_take(l, ev, &d->type->params[l->param], d->params[l->param],
                        &v)) {
      continue;
    }
    took = 1;
    if (v != d->params[l->param]) {
      daw_control_move(p, d, l->param, v, fn, user);
    }
  }
  return took;
}

void daw_learn_name(const DAW_LEARN *l, char *buf, size_t len) {
  static const char *const names[12] = {"C",  "C#", "D",  "D#", "E",  "F",
                                        "F#", "G",  "G#", "A",  "A#", "B"};
  char ch[8] = "";
  if (l->channel) {
    snprintf(ch, sizeof ch, " ch %u", l->channel + 1u);
  }
  switch (l->kind) {
  case DAW_LEARN_CC14:
    snprintf(buf, len, "CC %u/%u%s", l->number, l->number + 32u, ch);
    break;
  case DAW_LEARN_NOTE:
    /* Ableton's octaves: C3 is 60 */
    snprintf(buf, len, "Note %s%d%s", names[l->number % 12], l->number / 12 - 2,
             ch);
    break;
  default:
    snprintf(buf, len, "CC %u%s", l->number, ch);
    break;
  }
}

/* --- a placeholder's plugin turning up ------------------------------------ */

/* a by_id parameter onto d's index: -1 when d has no such id, or it can't
 * take what's on it (automatable, and no new instance for a route) */
static int rebound(const DAW_DEVICE *d, uint32_t id, int route) {
  const int idx = daw_param_by_id(d->type, id);
  return idx >= 0 && automatable(d, (uint32_t)idx) &&
                 !(route && (d->type->params[idx].flags & DAW_PARAM_REBUILD))
             ? idx
             : -1;
}

static void rebind_chain(DAW_CHAIN *c, uint32_t old, const DAW_DEVICE *d) {
  for (size_t i = 0; i < c->n_devices; i++) {
    DAW_DEVICE *r = c->devices[i];
    size_t n = 0;
    for (size_t m = 0; m < r->n_maps; m++) {
      DAW_MACRO_MAP mp = r->maps[m];
      if (mp.device == old) {
        const int idx = mp.by_id ? rebound(d, mp.param, 0) : (int)mp.param;
        if (idx < 0) {
          continue;
        }
        if (mp.by_id) {
          const DAW_PARAM_INFO *pi = &d->type->params[idx];
          mp.min = daw_param_clamp(pi, mp.min);
          mp.max = daw_param_clamp(pi, mp.max);
        }
        mp = (DAW_MACRO_MAP){mp.macro, d->id, (uint32_t)idx, mp.min, mp.max, 0};
      }
      r->maps[n++] = mp;
    }
    r->n_maps = n;
    n = 0;
    for (size_t m = 0; m < r->n_routes; m++) {
      DAW_MOD_ROUTE rt = r->routes[m];
      if (rt.device == old) {
        const int idx = rt.by_id ? rebound(d, rt.param, 1) : (int)rt.param;
        if (idx < 0) {
          continue;
        }
        rt = (DAW_MOD_ROUTE){rt.mod, d->id, (uint32_t)idx, rt.depth, 0};
      }
      r->routes[n++] = rt;
    }
    r->n_routes = n;
    for (size_t k = 0; k < daw_rack_inner_n(r); k++) {
      rebind_chain(daw_rack_inner(r, k), old, d);
    }
  }
}

void daw_control_rebind(DAW_PROJECT *p, uint32_t old, const DAW_DEVICE *d) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    rebind_chain(&p->tracks[i]->chain, old, d);
  }
  rebind_chain(&p->master, old, d);
  size_t n = 0;
  for (size_t i = 0; i < p->n_learn; i++) {
    DAW_LEARN l = p->learn[i];
    if (l.device == old) {
      const int idx = l.by_id ? rebound(d, l.param, 0) : (int)l.param;
      if (idx < 0) {
        continue;
      }
      if (l.by_id) {
        const DAW_PARAM_INFO *pi = &d->type->params[idx];
        l.min = daw_param_clamp(pi, l.min);
        l.max = daw_param_clamp(pi, l.max);
      }
      l.by_id = 0;
      l.device = d->id;
      l.param = (uint32_t)idx;
    }
    p->learn[n++] = l;
  }
  p->n_learn = n;
}
