#define _POSIX_C_SOURCE 200809L

#include "vst3dev.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/bridge.h"

/* the type and everything it points to, freed together */
typedef struct {
  DAW_DEVICE_TYPE t; /* first: a type is one of these */
  DAW_BRIDGE_PLUGIN pl;
  char *id, *name, *vendor, *bundle, *cid;
  DAW_PARAM_INFO *params;
  char **strings; /* each parameter's name, short name and unit */
  uint32_t *ids;
  int32_t *steps;
  uint8_t *send;
  DAW_BUS_INFO in[DAW_MAX_BUSES], out[DAW_MAX_BUSES];
  char *bus_names[2 * DAW_MAX_BUSES];
  /* the plugin's units as the type's groups: "" the root, then each by
   * its path ("Scene A / Osc 1") */
  char **groups;
  uint32_t n_groups;
  /* IMidiMapping: each controller's parameter (0-127 CCs, pressure,
   * bend), -1 none */
  int32_t ctl[DAW_CTL_BEND + 1];
} VTYPE;

static int midi_param(const DAW_DEVICE_TYPE *type, uint32_t controller) {
  return controller <= DAW_CTL_BEND ? ((const VTYPE *)type)->ctl[controller]
                                    : -1;
}

/* a unit's index among `class_info`'s, -1 none */
static int unit_at(const DAW_VST3_CLASS *class_info, int32_t id) {
  for (uint32_t k = 0; k < class_info->n_units; k++) {
    if (class_info->units[k].id == id) {
      return (int)k;
    }
  }

  return -1;
}

/* unit `idx`'s path from the root, its parents' names first */
static char *unit_path(const DAW_VST3_CLASS *class_info, uint32_t idx) {
  const char *part[16];
  int count = 0;

  for (int at = (int)idx;
       at >= 0 && count < 16 && class_info->units[at].id != 0;
       at = unit_at(class_info, class_info->units[at].parent)) {
    part[count++] =
        class_info->units[at].name ? class_info->units[at].name : "";
  }

  size_t len = 1;
  for (int i = 0; i < count; i++) {
    len += strlen(part[i]) + 3;
  }

  char *out = malloc(len);
  if (out) {
    out[0] = 0;
    for (int i = count - 1; i >= 0; i--) {
      strcat(out, part[i]);
      if (i) {
        strcat(out, " / ");
      }
    }
  }

  return out;
}

static uint32_t buses(DAW_BUS_INFO *out, char **names, const DAW_VST3_BUS *bus,
                      uint32_t count) {
  uint32_t total = 0;
  for (uint32_t i = 0; i < count && total < DAW_MAX_BUSES; i++) {
    names[total] = strdup(bus[i].name ? bus[i].name : "");
    out[total] = (DAW_BUS_INFO){names[total] ? names[total] : "",
                                bus[i].aux ? DAW_BUS_AUX : DAW_BUS_MAIN, 2,
                                bus[i].active ? DAW_BUS_DEFAULT_ACTIVE : 0};
    total++;
  }

  return total;
}

DAW_DEVICE_TYPE *daw_vst3_type_new(const DAW_VST3_BUNDLE *bundle,
                                   const DAW_VST3_CLASS *class_info) {
  if (class_info->error) {
    return NULL;
  }

  VTYPE *vtype = calloc(1, sizeof(*vtype));
  if (!vtype) {
    return NULL;
  }

  const uint32_t n_params = class_info->n_params;
  size_t idlen = strlen(DAW_VST3_TYPE_PREFIX) + strlen(class_info->cid) + 1;

  vtype->id = malloc(idlen);
  vtype->name = strdup(class_info->name ? class_info->name : "");
  vtype->vendor =
      strdup(class_info->vendor && *class_info->vendor ? class_info->vendor
             : bundle->vendor                          ? bundle->vendor
                                                       : "");
  vtype->bundle = strdup(bundle->path ? bundle->path : "");
  vtype->cid = strdup(class_info->cid);
  vtype->params = calloc(n_params ? n_params : 1, sizeof(*vtype->params));
  vtype->strings =
      calloc(n_params ? (size_t)n_params * 3 : 1, sizeof(*vtype->strings));
  vtype->ids = calloc(n_params ? n_params : 1, sizeof(*vtype->ids));
  vtype->steps = calloc(n_params ? n_params : 1, sizeof(*vtype->steps));
  vtype->send = calloc(n_params ? n_params : 1, 1);

  if (!vtype->id || !vtype->name || !vtype->vendor || !vtype->bundle ||
      !vtype->cid || !vtype->params || !vtype->strings || !vtype->ids ||
      !vtype->steps || !vtype->send) {
    daw_vst3_type_free(&vtype->t);
    return NULL;
  }

  snprintf(vtype->id, idlen, "%s%s", DAW_VST3_TYPE_PREFIX, class_info->cid);
  vtype->t.n_params = n_params; /* what daw_vst3_type_free walks */
  /* the root first (units 0 and the unknown), then the rest by path */
  vtype->groups =
      calloc((size_t)class_info->n_units + 1, sizeof(*vtype->groups));

  if (!vtype->groups) {
    daw_vst3_type_free(&vtype->t);
    return NULL;
  }

  vtype->groups[vtype->n_groups++] = strdup("");
  for (uint32_t k = 0; k < class_info->n_units; k++) {
    if (class_info->units[k].id != 0) {
      vtype->groups[vtype->n_groups++] = unit_path(class_info, k);
    }
  }

  for (uint32_t g = 0; g < vtype->n_groups; g++) {
    if (!vtype->groups[g]) {
      daw_vst3_type_free(&vtype->t);
      return NULL;
    }
  }

  for (uint32_t i = 0; i < n_params; i++) {
    const DAW_VST3_PARAM *param = &class_info->params[i];
    DAW_PARAM_INFO *info = &vtype->params[i];
    char **texts = &vtype->strings[(size_t)i * 3];

    texts[0] = strdup(param->title ? param->title : "");
    texts[1] = param->short_title && *param->short_title
                   ? strdup(param->short_title)
                   : NULL;
    texts[2] = strdup(param->units ? param->units : "");

    if (!texts[0] || !texts[2]) {
      daw_vst3_type_free(&vtype->t);
      return NULL;
    }

    info->id = param->id;
    info->name = texts[0];
    info->short_name = texts[1];
    info->unit = texts[2];
    info->min = 0;

    if (param->steps <= 0) {
      info->scale = DAW_SCALE_LINEAR;
      info->max = 1;
      info->def = (float)param->def;
    }

    else {
      info->scale = param->steps == 1 ? DAW_SCALE_TOGGLE : DAW_SCALE_INT;
      info->max = (float)param->steps;
      info->def = (float)floor(param->def * param->steps + 0.5);
    }

    info->flags =
        (param->flags & DAW_VST3_CAN_AUTOMATE ? DAW_PARAM_AUTOMATE : 0) |
        (param->flags & (DAW_VST3_HIDDEN | DAW_VST3_READ_ONLY)
             ? DAW_PARAM_HIDDEN
             : 0);
    /* its unit's group: the units past the root in order, 0 the root */
    for (uint32_t k = 0, g = 1; k < class_info->n_units; k++) {
      if (class_info->units[k].id == 0) {
        continue;
      }

      if (class_info->units[k].id == param->unit) {
        info->group = g;
        break;
      }

      g++;
    }

    vtype->ids[i] = param->id;
    vtype->steps[i] = param->steps > 0 ? param->steps : 0;
    vtype->send[i] = !(param->flags & DAW_VST3_READ_ONLY);

    /* a controller's stand-in (JUCE's "MIDI CC" ones): off the panel,
     * sent only as a live controller moves it */
    for (uint32_t k = 0; k < class_info->n_midi; k++) {
      if (class_info->midi[k].id == param->id) {
        info->flags = DAW_PARAM_HIDDEN;
        vtype->send[i] = DAW_BRIDGE_CONTROLLER;
        break;
      }
    }
  }

  int32_t program = -1;
  for (uint32_t i = 0; i < n_params && program < 0; i++) {
    program = class_info->params[i].flags & DAW_VST3_PROGRAM_CHANGE &&
                      class_info->params[i].steps > 0 && vtype->send[i] == 1
                  ? (int32_t)i
                  : -1;
  }

  vtype->pl =
      (DAW_BRIDGE_PLUGIN){vtype->bundle, vtype->cid,   vtype->vendor, n_params,
                          vtype->ids,    vtype->steps, vtype->send,   program};
  DAW_DEVICE_TYPE *type = &vtype->t;

  type->id = vtype->id;
  type->name = vtype->name;
  /* m8b: a note effect -- events in and out, no audio out -- a MIDI
   * effect, its notes out passed on */
  type->role = class_info->instrument               ? DAW_ROLE_INSTRUMENT
               : daw_vst3_class_note_fx(class_info) ? DAW_ROLE_MIDI
                                                    : DAW_ROLE_EFFECT;
  type->n_params = n_params;
  type->params = vtype->params;
  type->size = daw_bridge_size;
  type->init = daw_bridge_init;
  type->set_param = daw_bridge_set_param;
  type->process = daw_bridge_process;
  type->start = daw_bridge_start;
  type->ready = daw_bridge_ready;
  type->finish = daw_bridge_finish;
  type->latency = daw_bridge_latency;
  type->tail = daw_bridge_tail;
  type->fini = daw_bridge_fini;
  type->n_inputs = buses(vtype->in, vtype->bus_names, class_info->inputs,
                         class_info->n_inputs);
  type->inputs = vtype->in;
  type->n_outputs = buses(vtype->out, vtype->bus_names + DAW_MAX_BUSES,
                          class_info->outputs, class_info->n_outputs);
  /* none: the default (one main output) */
  type->outputs = type->n_outputs ? vtype->out : NULL;
  type->plugin = &vtype->pl;

  /* the controllers' parameters: channel 1's mappings first, then any
   * channel's for a controller channel 1 leaves out (the DAW's live
   * controllers come without one) */
  for (uint32_t k = 0; k <= DAW_CTL_BEND; k++) {
    vtype->ctl[k] = -1;
  }

  for (int pass = 0; pass < 2; pass++) {
    for (uint32_t k = 0; k < class_info->n_midi; k++) {
      const DAW_VST3_MIDI *midi = &class_info->midi[k];
      if (midi->controller > DAW_CTL_BEND ||
          vtype->ctl[midi->controller] >= 0 ||
          (pass == 0 && midi->channel != 0)) {
        continue;
      }

      for (uint32_t i = 0; i < n_params; i++) {
        if (vtype->ids[i] == midi->id) {
          vtype->ctl[midi->controller] = (int32_t)i;
          break;
        }
      }
    }
  }

  type->midi_param = class_info->n_midi ? midi_param : NULL;
  type->groups = (const char *const *)vtype->groups;
  type->n_groups = vtype->n_groups;

  return type;
}

void daw_vst3_type_free(DAW_DEVICE_TYPE *type) {
  VTYPE *vtype = (VTYPE *)type;
  if (!vtype) {
    return;
  }

  for (uint32_t i = 0; vtype->strings && i < vtype->t.n_params * 3; i++) {
    free(vtype->strings[i]);
  }

  for (size_t i = 0; i < 2 * DAW_MAX_BUSES; i++) {
    free(vtype->bus_names[i]);
  }

  for (uint32_t g = 0; vtype->groups && g < vtype->n_groups; g++) {
    free(vtype->groups[g]);
  }

  free(vtype->groups);
  free(vtype->strings);
  free(vtype->params);
  free(vtype->ids);
  free(vtype->steps);
  free(vtype->send);
  free(vtype->id);
  free(vtype->name);
  free(vtype->vendor);
  free(vtype->bundle);
  free(vtype->cid);
  free(vtype);
}
