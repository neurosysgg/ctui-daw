#include "mapping.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "engine/control.h"
#include "ui/keys.h"

/* the innermost rack holding the device with id in chain c (inside the
 * rack `around`, NULL none yet); *found once it's seen */
static DAW_DEVICE *rack_of(DAW_CHAIN *c, uint32_t id, DAW_DEVICE *around,
                           int *found) {
  for (size_t i = 0; i < c->n_devices && !*found; i++) {
    DAW_DEVICE *d = c->devices[i];
    if (d->id == id) {
      *found = 1;
      return around;
    }
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      DAW_DEVICE *r = rack_of(daw_rack_inner(d, k), id, d, found);
      if (*found) {
        return r;
      }
    }
  }
  return NULL;
}

DAW_DEVICE *daw_ui_map_rack(DAW_PROJECT *p, DAW_DEVICE *d, uint32_t param) {
  if (d->type->role == DAW_ROLE_RACK && daw_rack_own(param)) {
    return d;
  }
  int found = 0;
  DAW_DEVICE *r = NULL;
  for (size_t i = 0; i < p->n_tracks && !found; i++) {
    r = rack_of(&p->tracks[i]->chain, d->id, NULL, &found);
  }
  if (!found) {
    r = rack_of(&p->master, d->id, NULL, &found);
  }
  return r;
}

int daw_ui_macro_key(DAW_PROJECT *p, DAW_DEVICE *d, uint32_t param,
                     uint32_t macro, char *msg, size_t len) {
  DAW_DEVICE *rack = daw_ui_map_rack(p, d, param);
  const DAW_PARAM_INFO *pi = &d->type->params[param];
  if (!rack) {
    snprintf(msg, len, "No rack around it: group it into one (G) first.");
    return 0;
  }
  DAW_DEVICE *in;
  const DAW_MACRO_MAP *m = daw_macro_of(p, d->id, param, &in);
  if (m && in == rack && m->macro == macro) {
    daw_macro_unmap(p, d->id, param);
    snprintf(msg, len, "%s off Macro %u.", pi->name, macro + 1);
    return 2;
  }
  if (!daw_macro_map(p, rack, macro, d, param)) {
    snprintf(msg, len, "%s can't be on a macro.", pi->name);
    return 0;
  }
  /* a macro's first mapping: the macro turned to where the knob is, so
   * nothing jumps when it moves (its range the whole travel) */
  size_t on = 0;
  for (size_t k = 0; k < rack->n_maps; k++) {
    on += rack->maps[k].macro == macro;
  }
  if (on == 1) {
    rack->params[DAW_RACK_MACRO(macro)] =
        (float)(daw_param_to_norm(pi, d->params[param]) * 127.0);
  }
  snprintf(msg, len, "%s on Macro %u of %s.", pi->name, macro + 1,
           rack->type->name);
  return 1;
}

DAW_UI_MAP_KIND daw_ui_mapping(DAW_PROJECT *p, const DAW_DEVICE *d,
                               uint32_t param, int *n, char *buf, size_t len) {
  const DAW_MACRO_MAP *m = daw_macro_of(p, d->id, param, NULL);
  if (m) {
    *n = (int)m->macro + 1;
    return DAW_UI_MAP_MACRO;
  }
  const DAW_LEARN *l = daw_learn_of(p, d->id, param);
  if (l) {
    daw_learn_name(l, buf, len);
    return DAW_UI_MAP_LEARNED;
  }
  return DAW_UI_MAP_NONE;
}

/* the knob's mapping's min and max */
static float *range(DAW_PROJECT *p, const DAW_DEVICE *d, uint32_t param,
                    float **max) {
  DAW_MACRO_MAP *m = daw_macro_of(p, d->id, param, NULL);
  DAW_LEARN *l = m ? NULL : daw_learn_of(p, d->id, param);
  *max = m ? &m->max : l ? &l->max : NULL;
  return m ? &m->min : l ? &l->min : NULL;
}

int daw_ui_range_text(DAW_PROJECT *p, const DAW_DEVICE *d, uint32_t param,
                      char *buf, size_t len) {
  float *max, *min = range(p, d, param, &max);
  if (!min) {
    return 0;
  }
  const DAW_PARAM_INFO *pi = &d->type->params[param];
  char a[32], b[32];
  daw_param_text(pi, *min, a, sizeof a);
  daw_param_text(pi, *max, b, sizeof b);
  snprintf(buf, len, "%s .. %s", a, b);
  return 1;
}

/* text without the spaces around it */
static void trim(char *s) {
  size_t n = strlen(s);
  while (n && s[n - 1] == ' ') {
    s[--n] = '\0';
  }
  size_t lead = strspn(s, " ");
  memmove(s, s + lead, n - lead + 1);
}

int daw_ui_range_set(DAW_PROJECT *p, const DAW_DEVICE *d, uint32_t param,
                     const char *text) {
  float *max, *min = range(p, d, param, &max);
  const char *dots = strstr(text, "..");
  if (!min || !dots) {
    return 0;
  }
  const DAW_PARAM_INFO *pi = &d->type->params[param];
  char a[64], b[64];
  snprintf(a, sizeof a, "%.*s", (int)(dots - text), text);
  snprintf(b, sizeof b, "%s", dots + 2);
  trim(a);
  trim(b);
  float lo = *min, hi = *max;
  if ((a[0] && !daw_param_parse(pi, a, &lo)) ||
      (b[0] && !daw_param_parse(pi, b, &hi))) {
    return 0;
  }
  *min = daw_param_clamp(pi, lo);
  *max = daw_param_clamp(pi, hi);
  return 1;
}

int daw_ui_slot_move(DAW_PROJECT *p, const DAW_UI_LAYOUT *lo, int i, float v) {
  const DAW_UI_SLOT *s = &lo->slot[i];
  DAW_DEVICE *d = lo->panel[s->panel].dev;
  if (!d) {
    return daw_ui_slot_set(lo, i, v); /* a mixer's */
  }
  return daw_ui_param_move(p, d, s->param, v);
}

int daw_ui_param_move(DAW_PROJECT *p, DAW_DEVICE *d, uint32_t param, float v) {
  if (daw_macro_of(p, d->id, param, NULL)) {
    return -1;
  }
  v = daw_param_clamp(&d->type->params[param], v);
  if (v == d->params[param]) {
    return 0;
  }
  daw_control_move(p, d, param, v, NULL, NULL);
  return 1;
}

/* a learned controller's moves: the first -- the controller's own
 * target -- told on (d5c3) */
typedef struct {
  int told;
  DAW_MOVED fn;
  void *user;
} LEARNED;

static void learned_moved(void *user, DAW_DEVICE *d, uint32_t index,
                          float value) {
  LEARNED *l = user;
  if (l->fn && !l->told) {
    l->told = 1;
    l->fn(l->user, d, index, value);
  }
}

void daw_ui_learned(DAW_PROJECT *p, const DAW_MIDI_EVENT *ev, DAW_MOVED moved,
                    void *user) {
  LEARNED l = {0, moved, user};
  daw_learn_apply(p, ev, learned_moved, &l);
}

/* a macro setting notes: its first target, its semitones */
static const DAW_MACRO_MAP *note_map(DAW_PROJECT *p, const DAW_DEVICE *d,
                                     uint32_t i, DAW_DEVICE **to, int *steps) {
  if (d->type->role != DAW_ROLE_RACK || i < DAW_RACK_MACRO(0) ||
      i >= DAW_RACK_MACRO(DAW_MACROS) ||
      !(d->macro_notes & (1u << (i - DAW_RACK_MACRO(0))))) {
    return NULL;
  }
  for (size_t k = 0; k < d->n_maps; k++) {
    const DAW_MACRO_MAP *m = &d->maps[k];
    if (DAW_RACK_MACRO(m->macro) == i && !m->by_id && m->min > 0.0f &&
        m->max > 0.0f) {
      *to = daw_project_device(p, m->device);
      *steps = (int)lroundf(12.0f * fabsf(log2f(m->max / m->min)));
      return *to && *steps > 0 ? m : NULL;
    }
  }
  return NULL;
}

float daw_ui_macro_snap(DAW_PROJECT *p, const DAW_DEVICE *d, uint32_t i,
                        float v) {
  DAW_DEVICE *to;
  int steps;
  if (!note_map(p, d, i, &to, &steps)) {
    return v;
  }
  return roundf(v / 127.0f * (float)steps) * 127.0f / (float)steps;
}

int daw_ui_macro_note(DAW_PROJECT *p, const DAW_DEVICE *d, uint32_t i, float v,
                      char *buf, size_t cap) {
  DAW_DEVICE *to;
  int steps;
  const DAW_MACRO_MAP *m = note_map(p, d, i, &to, &steps);
  if (!m) {
    return 0;
  }
  const DAW_PARAM_INFO *pi = &to->type->params[m->param];
  const double a = daw_param_to_norm(pi, m->min),
               b = daw_param_to_norm(pi, m->max);
  const double hz = daw_param_from_norm(pi, a + (double)v / 127.0 * (b - a));
  daw_keys_name((int)lround(69.0 + 12.0 * log2(hz / 440.0)), buf, cap);
  return 1;
}

int daw_ui_macro_note_parse(DAW_PROJECT *p, const DAW_DEVICE *d, uint32_t i,
                            const char *text, float *v) {
  DAW_DEVICE *to;
  int steps;
  if (!note_map(p, d, i, &to, &steps)) {
    return 0;
  }
  for (int k = 0; k <= steps; k++) {
    const float at = (float)k * 127.0f / (float)steps;
    char name[8];
    daw_ui_macro_note(p, d, i, at, name, sizeof name);
    /* with its octave, or the first of its name */
    if (!strcasecmp(text, name) || (!strncasecmp(text, name, strlen(text)) &&
                                    strlen(text) + 1 >= strlen(name))) {
      *v = at;
      return 1;
    }
  }
  return 0;
}

const char *daw_ui_param_label(const DAW_DEVICE *d, uint32_t i) {
  if (d->type->role == DAW_ROLE_RACK && i >= DAW_RACK_MACRO(0) &&
      i < DAW_RACK_MACRO(DAW_MACROS) &&
      d->macro_name[i - DAW_RACK_MACRO(0)][0]) {
    return d->macro_name[i - DAW_RACK_MACRO(0)];
  }
  return daw_ui_label(&d->type->params[i]);
}
