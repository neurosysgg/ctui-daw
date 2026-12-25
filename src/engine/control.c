#include "control.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

float daw_map_value(const DAW_PARAM_INFO *info, float min, float max,
                    double t) {
  t = t < 0.0 ? 0.0 : t > 1.0 ? 1.0 : t;
  const double n0 = daw_param_to_norm(info, min);
  const double n1 = daw_param_to_norm(info, max);

  return daw_param_clamp(info, daw_param_from_norm(info, n0 + (n1 - n0) * t));
}

static uint8_t seven(float value) {
  const float x = value * 127.0f + 0.5f;
  return (uint8_t)(x < 0.0f ? 0 : x > 127.0f ? 127 : (int)x);
}

int daw_learn_take(DAW_LEARN *learn, const DAW_MIDI_EVENT *event,
                   const DAW_PARAM_INFO *info, float current, float *out) {
  if (event->channel != learn->channel) {
    return 0;
  }

  double t;
  switch (learn->kind) {
  case DAW_LEARN_CC:
    if (event->kind != DAW_MIDI_CC || event->data1 != learn->number) {
      return 0;
    }

    t = event->value;
    break;
  case DAW_LEARN_CC14:
    if (event->kind != DAW_MIDI_CC) {
      return 0;
    }

    if (event->data1 == learn->number) {
      /* the MSB alone: its LSB comes next, or never (a 7-bit sender) */
      learn->msb = seven(event->value);
      t = (double)(learn->msb << 7) / 16383.0;
    }

    else if (event->data1 == learn->number + 32) {
      t = (double)((learn->msb << 7) | seven(event->value)) / 16383.0;
    }

    else {
      return 0;
    }

    break;
  case DAW_LEARN_NOTE:
    if ((event->kind != DAW_MIDI_NOTE_ON && event->kind != DAW_MIDI_NOTE_OFF) ||
        event->data1 != learn->number) {
      return 0;
    }

    *out = current;
    if (event->kind == DAW_MIDI_NOTE_ON) {
      /* to whichever end it's further from */
      const double c = daw_param_to_norm(info, current);
      const double lo = daw_param_to_norm(info, learn->min);
      const double hi = daw_param_to_norm(info, learn->max);

      *out = fabs(c - hi) < fabs(c - lo) ? daw_param_clamp(info, learn->min)
                                         : daw_param_clamp(info, learn->max);
    }

    return 1;
  default:
    return 0;
  }

  *out = daw_map_value(info, learn->min, learn->max, t);
  return 1;
}

/* --- the model --------------------------------------------------------- */

void daw_control_move(DAW_PROJECT *project, DAW_DEVICE *device, uint32_t index,
                      float value, DAW_MOVED fn, void *user) {
  if (index >= device->type->n_params) {
    return;
  }

  value = daw_param_clamp(&device->type->params[index], value);
  device->params[index] = value;

  if (fn) {
    fn(user, device, index, value);
  }

  if (device->type->role != DAW_ROLE_RACK || index < DAW_RACK_MACRO(0) ||
      index >= DAW_RACK_MACRO(DAW_MACROS)) {
    return;
  }

  /* the macro's mappings: they go deeper each time (a mapping's target
   * is inside its rack, or the rack's own selector), so this ends */
  const uint32_t macro = index - DAW_RACK_MACRO(0);
  const double t = value / 127.0;

  for (size_t count = 0; count < device->n_maps; count++) {
    const DAW_MACRO_MAP mapped = device->maps[count];
    DAW_DEVICE *to = mapped.device == device->id
                         ? device
                         : daw_project_device(project, mapped.device);

    if (mapped.macro != macro || !to || mapped.param >= to->type->n_params ||
        (to == device && !daw_rack_own(mapped.param))) {
      continue;
    }

    daw_control_move(project, to, mapped.param,
                     daw_map_value(&to->type->params[mapped.param], mapped.min,
                                   mapped.max, t),
                     fn, user);
  }
}

/* the racks of a chain, depth first, until fn says stop (non-NULL) */
typedef DAW_MACRO_MAP *(*RACK_FN)(DAW_DEVICE *rack, uint32_t id,
                                  uint32_t param);

static DAW_MACRO_MAP *each_rack(DAW_CHAIN *chain, RACK_FN fn, uint32_t id,
                                uint32_t param, DAW_DEVICE **rack) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    DAW_DEVICE *device = chain->devices[i];
    DAW_MACRO_MAP *mapped =
        device->type->role == DAW_ROLE_RACK ? fn(device, id, param) : NULL;

    if (mapped) {
      *rack = device;
      return mapped;
    }

    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      mapped = each_rack(daw_rack_inner(device, k), fn, id, param, rack);
      if (mapped) {
        return mapped;
      }
    }
  }

  return NULL;
}

static DAW_MACRO_MAP *map_in(DAW_DEVICE *rack, uint32_t id, uint32_t param) {
  for (size_t count = 0; count < rack->n_maps; count++) {
    if (rack->maps[count].device == id && rack->maps[count].param == param &&
        !rack->maps[count].by_id) {
      return &rack->maps[count];
    }
  }

  return NULL;
}

DAW_MACRO_MAP *daw_macro_of(DAW_PROJECT *project, uint32_t id, uint32_t param,
                            DAW_DEVICE **rack) {
  DAW_DEVICE *receive = NULL;
  DAW_MACRO_MAP *mapped = NULL;

  for (size_t i = 0; i < project->n_tracks && !mapped; i++) {
    mapped = each_rack(&project->tracks[i]->chain, map_in, id, param, &receive);
  }

  if (!mapped) {
    mapped = each_rack(&project->master, map_in, id, param, &receive);
  }

  if (rack) {
    *rack = mapped ? receive : NULL;
  }

  return mapped;
}

int daw_macro_unmap(DAW_PROJECT *project, uint32_t id, uint32_t param) {
  DAW_DEVICE *rack;
  DAW_MACRO_MAP *mapped = daw_macro_of(project, id, param, &rack);

  if (!mapped) {
    return 0;
  }

  const size_t at = (size_t)(mapped - rack->maps);
  memmove(mapped, mapped + 1, (rack->n_maps - at - 1) * sizeof(*mapped));
  rack->n_maps--;

  return 1;
}

/* a free slot at the end of rack's mappings (routes); NULL out of memory */
static DAW_MACRO_MAP *map_push(DAW_DEVICE *rack) {
  if (rack->n_maps == rack->cap_maps) {
    size_t cap = rack->cap_maps ? rack->cap_maps * 2 : 4;
    DAW_MACRO_MAP *grown = realloc(rack->maps, cap * sizeof(*grown));

    if (!grown) {
      return NULL;
    }

    rack->maps = grown;
    rack->cap_maps = cap;
  }

  return &rack->maps[rack->n_maps++];
}

static DAW_MOD_ROUTE *route_push(DAW_DEVICE *rack) {
  if (rack->n_routes == rack->cap_routes) {
    size_t cap = rack->cap_routes ? rack->cap_routes * 2 : 4;
    DAW_MOD_ROUTE *grown = realloc(rack->routes, cap * sizeof(*grown));

    if (!grown) {
      return NULL;
    }

    rack->routes = grown;
    rack->cap_routes = cap;
  }

  return &rack->routes[rack->n_routes++];
}

static int automatable(const DAW_DEVICE *device, uint32_t param) {
  return param < device->type->n_params &&
         (device->type->params[param].flags & DAW_PARAM_AUTOMATE);
}

DAW_MACRO_MAP *daw_macro_map(DAW_PROJECT *project, DAW_DEVICE *rack,
                             uint32_t macro, const DAW_DEVICE *target,
                             uint32_t param) {
  const int own = target == rack && daw_rack_own(param);
  if (rack->type->role != DAW_ROLE_RACK || macro >= DAW_MACROS ||
      !automatable(target, param) ||
      (!own && !daw_rack_holds(rack, target->id))) {
    return NULL;
  }

  daw_macro_unmap(project, target->id, param);
  daw_learn_remove(project, target->id, param);
  DAW_MACRO_MAP *mapped = map_push(rack);

  if (mapped) {
    const DAW_PARAM_INFO *info = &target->type->params[param];
    *mapped =
        (DAW_MACRO_MAP){macro, target->id, param, info->min, info->max, 0};
  }

  return mapped;
}

DAW_MACRO_MAP *daw_macro_map_by_id(DAW_DEVICE *rack, uint32_t macro,
                                   const DAW_DEVICE *target, uint32_t id,
                                   float min, float max) {
  if (rack->type->role != DAW_ROLE_RACK || macro >= DAW_MACROS ||
      !daw_type_missing(target->type) || !daw_rack_holds(rack, target->id)) {
    return NULL;
  }

  DAW_MACRO_MAP *mapped = map_push(rack);
  if (mapped) {
    *mapped = (DAW_MACRO_MAP){macro, target->id, id, min, max, 1};
  }

  return mapped;
}

DAW_MOD_ROUTE *daw_mod_route_of(DAW_DEVICE *rack, uint32_t mod, uint32_t id,
                                uint32_t param) {
  for (size_t count = 0; count < rack->n_routes; count++) {
    DAW_MOD_ROUTE *route = &rack->routes[count];
    if (route->mod == mod && route->device == id && route->param == param &&
        !route->by_id) {
      return route;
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
  DAW_MOD_ROUTE *route = daw_mod_route_of(rack, mod, target->id, param);

  if (route) {
    route->depth = depth;
    return route;
  }

  route = route_push(rack);
  if (route) {
    *route = (DAW_MOD_ROUTE){mod, target->id, param, depth, 0};
  }

  return route;
}

DAW_MOD_ROUTE *daw_mod_route_by_id(DAW_DEVICE *rack, uint32_t mod,
                                   const DAW_DEVICE *target, uint32_t id,
                                   float depth) {
  if (rack->type->role != DAW_ROLE_RACK || mod >= DAW_RACK_MODS ||
      !daw_type_missing(target->type) || !daw_rack_holds(rack, target->id)) {
    return NULL;
  }

  DAW_MOD_ROUTE *route = route_push(rack);
  if (route) {
    depth = depth < -1.0f ? -1.0f : depth > 1.0f ? 1.0f : depth;
    *route = (DAW_MOD_ROUTE){mod, target->id, id, depth, 1};
  }

  return route;
}

int daw_mod_unroute(DAW_DEVICE *rack, uint32_t mod, uint32_t id,
                    uint32_t param) {
  DAW_MOD_ROUTE *route = daw_mod_route_of(rack, mod, id, param);
  if (!route) {
    return 0;
  }

  const size_t at = (size_t)(route - rack->routes);
  memmove(route, route + 1, (rack->n_routes - at - 1) * sizeof(*route));
  rack->n_routes--;

  return 1;
}

typedef struct {
  uint32_t id, param;
  DAW_ROUTE_FN fn;
  void *user;
  size_t n;
} ROUTES_ON;

static void routes_in(DAW_CHAIN *chain, ROUTES_ON *q) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    DAW_DEVICE *device = chain->devices[i];
    for (size_t count = 0;
         device->type->role == DAW_ROLE_RACK && count < device->n_routes;
         count++) {
      const DAW_MOD_ROUTE *route = &device->routes[count];
      if (route->device == q->id && route->param == q->param && !route->by_id) {
        q->n++;
        if (q->fn) {
          q->fn(q->user, device, route);
        }
      }
    }

    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      routes_in(daw_rack_inner(device, k), q);
    }
  }
}

size_t daw_mod_routes_on(DAW_PROJECT *project, uint32_t id, uint32_t param,
                         DAW_ROUTE_FN fn, void *user) {
  ROUTES_ON q = {id, param, fn, user, 0};
  for (size_t i = 0; i < project->n_tracks; i++) {
    routes_in(&project->tracks[i]->chain, &q);
  }

  routes_in(&project->master, &q);
  return q.n;
}

DAW_LEARN *daw_learn_of(DAW_PROJECT *project, uint32_t id, uint32_t param) {
  for (size_t i = 0; i < project->n_learn; i++) {
    if (project->learn[i].device == id && project->learn[i].param == param &&
        !project->learn[i].by_id) {
      return &project->learn[i];
    }
  }

  return NULL;
}

int daw_learn_remove(DAW_PROJECT *project, uint32_t id, uint32_t param) {
  DAW_LEARN *learn = daw_learn_of(project, id, param);
  if (!learn) {
    return 0;
  }

  const size_t at = (size_t)(learn - project->learn);
  memmove(learn, learn + 1, (project->n_learn - at - 1) * sizeof(*learn));
  project->n_learn--;

  return 1;
}

DAW_LEARN *daw_learn_set(DAW_PROJECT *project, const DAW_DEVICE *device,
                         uint32_t param, const DAW_MIDI_EVENT *event,
                         int *pair) {
  if (pair) {
    *pair = 0;
  }

  const int cc = event->kind == DAW_MIDI_CC && event->data1 < 120;
  if ((!cc && event->kind != DAW_MIDI_NOTE_ON) || !automatable(device, param) ||
      daw_macro_of(project, device->id, param, NULL)) {
    return NULL;
  }

  DAW_LEARN *learn = daw_learn_of(project, device->id, param);
  /* the LSB of the pair it's learning: one 14-bit controller */
  if (learn && cc && learn->kind == DAW_LEARN_CC &&
      learn->channel == event->channel && event->data1 >= 32 &&
      event->data1 < 64 && learn->number == event->data1 - 32) {
    learn->kind = DAW_LEARN_CC14;
    if (pair) {
      *pair = 1;
    }

    return learn;
  }

  if (learn) {
    daw_learn_remove(project, device->id, param);
  }

  if (project->n_learn == project->cap_learn) {
    size_t cap = project->cap_learn ? project->cap_learn * 2 : 8;
    DAW_LEARN *grown = realloc(project->learn, cap * sizeof(*grown));

    if (!grown) {
      return NULL;
    }

    project->learn = grown;
    project->cap_learn = cap;
  }

  const DAW_PARAM_INFO *info = &device->type->params[param];
  learn = &project->learn[project->n_learn++];
  *learn = (DAW_LEARN){.kind = cc ? DAW_LEARN_CC : DAW_LEARN_NOTE,
                       .channel = event->channel & 15,
                       .number = event->data1 & 127,
                       .device = device->id,
                       .param = param,
                       .min = info->min,
                       .max = info->max};

  return learn;
}

int daw_learn_apply(DAW_PROJECT *project, const DAW_MIDI_EVENT *event,
                    DAW_MOVED fn, void *user) {
  int took = 0;
  for (size_t i = 0; i < project->n_learn; i++) {
    DAW_LEARN *learn = &project->learn[i];
    DAW_DEVICE *device = daw_project_device(project, learn->device);
    float value;

    if (!device || learn->param >= device->type->n_params ||
        !daw_learn_take(learn, event, &device->type->params[learn->param],
                        device->params[learn->param], &value)) {
      continue;
    }

    took = 1;
    if (value != device->params[learn->param]) {
      daw_control_move(project, device, learn->param, value, fn, user);
    }
  }

  return took;
}

void daw_learn_name(const DAW_LEARN *learn, char *buf, size_t len) {
  static const char *const names[12] = {"C",  "C#", "D",  "D#", "E",  "F",
                                        "F#", "G",  "G#", "A",  "A#", "B"};
  char ch[8] = "";

  if (learn->channel) {
    snprintf(ch, sizeof ch, " ch %u", learn->channel + 1u);
  }

  switch (learn->kind) {
  case DAW_LEARN_CC14:
    snprintf(buf, len, "CC %u/%u%s", learn->number, learn->number + 32u, ch);
    break;
  case DAW_LEARN_NOTE:
    /* Ableton's octaves: C3 is 60 */
    snprintf(buf, len, "Note %s%d%s", names[learn->number % 12],
             learn->number / 12 - 2, ch);
    break;
  default:
    snprintf(buf, len, "CC %u%s", learn->number, ch);
    break;
  }
}

/* --- a placeholder's plugin turning up ------------------------------------ */

/* a by_id parameter onto `device`'s index: -1 when `device` has no such id,
 * or it can't take what's on it (automatable, and no new instance for a
 * route) */
static int rebound(const DAW_DEVICE *device, uint32_t id, int route) {
  const int idx = daw_param_by_id(device->type, id);
  return idx >= 0 && automatable(device, (uint32_t)idx) &&
                 !(route &&
                   (device->type->params[idx].flags & DAW_PARAM_REBUILD))
             ? idx
             : -1;
}

static void rebind_chain(DAW_CHAIN *chain, uint32_t old,
                         const DAW_DEVICE *device) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    DAW_DEVICE *rack = chain->devices[i];
    size_t count = 0;

    for (size_t total = 0; total < rack->n_maps; total++) {
      DAW_MACRO_MAP mapped = rack->maps[total];
      if (mapped.device == old) {
        const int idx =
            mapped.by_id ? rebound(device, mapped.param, 0) : (int)mapped.param;
        if (idx < 0) {
          continue;
        }

        if (mapped.by_id) {
          const DAW_PARAM_INFO *info = &device->type->params[idx];
          mapped.min = daw_param_clamp(info, mapped.min);
          mapped.max = daw_param_clamp(info, mapped.max);
        }

        mapped = (DAW_MACRO_MAP){mapped.macro, device->id, (uint32_t)idx,
                                 mapped.min,   mapped.max, 0};
      }

      rack->maps[count++] = mapped;
    }

    rack->n_maps = count;
    count = 0;

    for (size_t total = 0; total < rack->n_routes; total++) {
      DAW_MOD_ROUTE route = rack->routes[total];
      if (route.device == old) {
        const int idx =
            route.by_id ? rebound(device, route.param, 1) : (int)route.param;
        if (idx < 0) {
          continue;
        }

        route = (DAW_MOD_ROUTE){route.mod, device->id, (uint32_t)idx,
                                route.depth, 0};
      }

      rack->routes[count++] = route;
    }

    rack->n_routes = count;
    for (size_t k = 0; k < daw_rack_inner_n(rack); k++) {
      rebind_chain(daw_rack_inner(rack, k), old, device);
    }
  }
}

void daw_control_rebind(DAW_PROJECT *project, uint32_t old,
                        const DAW_DEVICE *device) {
  for (size_t i = 0; i < project->n_tracks; i++) {
    rebind_chain(&project->tracks[i]->chain, old, device);
  }

  rebind_chain(&project->master, old, device);
  size_t count = 0;

  for (size_t i = 0; i < project->n_learn; i++) {
    DAW_LEARN learn = project->learn[i];
    if (learn.device == old) {
      const int idx =
          learn.by_id ? rebound(device, learn.param, 0) : (int)learn.param;
      if (idx < 0) {
        continue;
      }

      if (learn.by_id) {
        const DAW_PARAM_INFO *info = &device->type->params[idx];
        learn.min = daw_param_clamp(info, learn.min);
        learn.max = daw_param_clamp(info, learn.max);
      }

      learn.by_id = 0;
      learn.device = device->id;
      learn.param = (uint32_t)idx;
    }

    project->learn[count++] = learn;
  }

  project->n_learn = count;
}
