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

static int midi_param(const DAW_DEVICE_TYPE *t, uint32_t controller) {
  return controller <= DAW_CTL_BEND ? ((const VTYPE *)t)->ctl[controller] : -1;
}

/* a unit's index among c's, -1 none */
static int unit_at(const DAW_VST3_CLASS *c, int32_t id) {
  for (uint32_t k = 0; k < c->n_units; k++) {
    if (c->units[k].id == id) {
      return (int)k;
    }
  }
  return -1;
}

/* unit k's path from the root, its parents' names first */
static char *unit_path(const DAW_VST3_CLASS *c, uint32_t k) {
  const char *part[16];
  int n = 0;
  for (int at = (int)k; at >= 0 && n < 16 && c->units[at].id != 0;
       at = unit_at(c, c->units[at].parent)) {
    part[n++] = c->units[at].name ? c->units[at].name : "";
  }
  size_t len = 1;
  for (int i = 0; i < n; i++) {
    len += strlen(part[i]) + 3;
  }
  char *out = malloc(len);
  if (out) {
    out[0] = 0;
    for (int i = n - 1; i >= 0; i--) {
      strcat(out, part[i]);
      if (i) {
        strcat(out, " / ");
      }
    }
  }
  return out;
}

static uint32_t buses(DAW_BUS_INFO *out, char **names, const DAW_VST3_BUS *b,
                      uint32_t n) {
  uint32_t k = 0;
  for (uint32_t i = 0; i < n && k < DAW_MAX_BUSES; i++) {
    names[k] = strdup(b[i].name ? b[i].name : "");
    out[k] = (DAW_BUS_INFO){names[k] ? names[k] : "",
                            b[i].aux ? DAW_BUS_AUX : DAW_BUS_MAIN, 2,
                            b[i].active ? DAW_BUS_DEFAULT_ACTIVE : 0};
    k++;
  }
  return k;
}

DAW_DEVICE_TYPE *daw_vst3_type_new(const DAW_VST3_BUNDLE *b,
                                   const DAW_VST3_CLASS *c) {
  if (c->error) {
    return NULL;
  }
  VTYPE *v = calloc(1, sizeof(*v));
  if (!v) {
    return NULL;
  }
  const uint32_t n = c->n_params;
  size_t idlen = strlen(DAW_VST3_TYPE_PREFIX) + strlen(c->cid) + 1;
  v->id = malloc(idlen);
  v->name = strdup(c->name ? c->name : "");
  v->vendor = strdup(c->vendor && *c->vendor ? c->vendor
                     : b->vendor             ? b->vendor
                                             : "");
  v->bundle = strdup(b->path ? b->path : "");
  v->cid = strdup(c->cid);
  v->params = calloc(n ? n : 1, sizeof(*v->params));
  v->strings = calloc(n ? (size_t)n * 3 : 1, sizeof(*v->strings));
  v->ids = calloc(n ? n : 1, sizeof(*v->ids));
  v->steps = calloc(n ? n : 1, sizeof(*v->steps));
  v->send = calloc(n ? n : 1, 1);
  if (!v->id || !v->name || !v->vendor || !v->bundle || !v->cid || !v->params ||
      !v->strings || !v->ids || !v->steps || !v->send) {
    daw_vst3_type_free(&v->t);
    return NULL;
  }
  snprintf(v->id, idlen, "%s%s", DAW_VST3_TYPE_PREFIX, c->cid);
  v->t.n_params = n; /* what daw_vst3_type_free walks */
  /* the root first (units 0 and the unknown), then the rest by path */
  v->groups = calloc((size_t)c->n_units + 1, sizeof(*v->groups));
  if (!v->groups) {
    daw_vst3_type_free(&v->t);
    return NULL;
  }
  v->groups[v->n_groups++] = strdup("");
  for (uint32_t k = 0; k < c->n_units; k++) {
    if (c->units[k].id != 0) {
      v->groups[v->n_groups++] = unit_path(c, k);
    }
  }
  for (uint32_t g = 0; g < v->n_groups; g++) {
    if (!v->groups[g]) {
      daw_vst3_type_free(&v->t);
      return NULL;
    }
  }
  for (uint32_t i = 0; i < n; i++) {
    const DAW_VST3_PARAM *q = &c->params[i];
    DAW_PARAM_INFO *p = &v->params[i];
    char **s = &v->strings[(size_t)i * 3];
    s[0] = strdup(q->title ? q->title : "");
    s[1] = q->short_title && *q->short_title ? strdup(q->short_title) : NULL;
    s[2] = strdup(q->units ? q->units : "");
    if (!s[0] || !s[2]) {
      daw_vst3_type_free(&v->t);
      return NULL;
    }
    p->id = q->id;
    p->name = s[0];
    p->short_name = s[1];
    p->unit = s[2];
    p->min = 0;
    if (q->steps <= 0) {
      p->scale = DAW_SCALE_LINEAR;
      p->max = 1;
      p->def = (float)q->def;
    } else {
      p->scale = q->steps == 1 ? DAW_SCALE_TOGGLE : DAW_SCALE_INT;
      p->max = (float)q->steps;
      p->def = (float)floor(q->def * q->steps + 0.5);
    }
    p->flags =
        (q->flags & DAW_VST3_CAN_AUTOMATE ? DAW_PARAM_AUTOMATE : 0) |
        (q->flags & (DAW_VST3_HIDDEN | DAW_VST3_READ_ONLY) ? DAW_PARAM_HIDDEN
                                                           : 0);
    /* its unit's group: the units past the root in order, 0 the root */
    for (uint32_t k = 0, g = 1; k < c->n_units; k++) {
      if (c->units[k].id == 0) {
        continue;
      }
      if (c->units[k].id == q->unit) {
        p->group = g;
        break;
      }
      g++;
    }
    v->ids[i] = q->id;
    v->steps[i] = q->steps > 0 ? q->steps : 0;
    v->send[i] = !(q->flags & DAW_VST3_READ_ONLY);
    /* a controller's stand-in (JUCE's "MIDI CC" ones): off the panel,
     * sent only as a live controller moves it */
    for (uint32_t k = 0; k < c->n_midi; k++) {
      if (c->midi[k].id == q->id) {
        p->flags = DAW_PARAM_HIDDEN;
        v->send[i] = DAW_BRIDGE_CONTROLLER;
        break;
      }
    }
  }
  int32_t program = -1;
  for (uint32_t i = 0; i < n && program < 0; i++) {
    program = c->params[i].flags & DAW_VST3_PROGRAM_CHANGE &&
                      c->params[i].steps > 0 && v->send[i] == 1
                  ? (int32_t)i
                  : -1;
  }
  v->pl = (DAW_BRIDGE_PLUGIN){v->bundle, v->cid,   v->vendor, n,
                              v->ids,    v->steps, v->send,   program};
  DAW_DEVICE_TYPE *t = &v->t;
  t->id = v->id;
  t->name = v->name;
  /* m8b: a note effect -- events in and out, no audio out -- a MIDI
   * effect, its notes out passed on */
  t->role = c->instrument               ? DAW_ROLE_INSTRUMENT
            : daw_vst3_class_note_fx(c) ? DAW_ROLE_MIDI
                                        : DAW_ROLE_EFFECT;
  t->n_params = n;
  t->params = v->params;
  t->size = daw_bridge_size;
  t->init = daw_bridge_init;
  t->set_param = daw_bridge_set_param;
  t->process = daw_bridge_process;
  t->start = daw_bridge_start;
  t->ready = daw_bridge_ready;
  t->finish = daw_bridge_finish;
  t->latency = daw_bridge_latency;
  t->tail = daw_bridge_tail;
  t->fini = daw_bridge_fini;
  t->n_inputs = buses(v->in, v->bus_names, c->inputs, c->n_inputs);
  t->inputs = v->in;
  t->n_outputs =
      buses(v->out, v->bus_names + DAW_MAX_BUSES, c->outputs, c->n_outputs);
  /* none: the default (one main output) */
  t->outputs = t->n_outputs ? v->out : NULL;
  t->plugin = &v->pl;
  /* the controllers' parameters: channel 1's mappings first, then any
   * channel's for a controller channel 1 leaves out (the DAW's live
   * controllers come without one) */
  for (uint32_t k = 0; k <= DAW_CTL_BEND; k++) {
    v->ctl[k] = -1;
  }
  for (int pass = 0; pass < 2; pass++) {
    for (uint32_t k = 0; k < c->n_midi; k++) {
      const DAW_VST3_MIDI *m = &c->midi[k];
      if (m->controller > DAW_CTL_BEND || v->ctl[m->controller] >= 0 ||
          (pass == 0 && m->channel != 0)) {
        continue;
      }
      for (uint32_t i = 0; i < n; i++) {
        if (v->ids[i] == m->id) {
          v->ctl[m->controller] = (int32_t)i;
          break;
        }
      }
    }
  }
  t->midi_param = c->n_midi ? midi_param : NULL;
  t->groups = (const char *const *)v->groups;
  t->n_groups = v->n_groups;
  return t;
}

void daw_vst3_type_free(DAW_DEVICE_TYPE *t) {
  VTYPE *v = (VTYPE *)t;
  if (!v) {
    return;
  }
  for (uint32_t i = 0; v->strings && i < v->t.n_params * 3; i++) {
    free(v->strings[i]);
  }
  for (size_t i = 0; i < 2 * DAW_MAX_BUSES; i++) {
    free(v->bus_names[i]);
  }
  for (uint32_t g = 0; v->groups && g < v->n_groups; g++) {
    free(v->groups[g]);
  }
  free(v->groups);
  free(v->strings);
  free(v->params);
  free(v->ids);
  free(v->steps);
  free(v->send);
  free(v->id);
  free(v->name);
  free(v->vendor);
  free(v->bundle);
  free(v->cid);
  free(v);
}
