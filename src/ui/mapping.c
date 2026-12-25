#include "mapping.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "engine/control.h"
#include "ui/keys.h"

/* the innermost rack holding the device with id in `chain` (inside the
 * rack `around`, NULL none yet); *found once it's seen */
static DAW_DEVICE *rack_of(DAW_CHAIN *chain, uint32_t id, DAW_DEVICE *around,
                           int *found) {
  for (size_t i = 0; i < chain->n_devices && !*found; i++) {
    DAW_DEVICE *device = chain->devices[i];
    if (device->id == id) {
      *found = 1;
      return around;
    }

    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      DAW_DEVICE *rack = rack_of(daw_rack_inner(device, k), id, device, found);
      if (*found) {
        return rack;
      }
    }
  }

  return NULL;
}

DAW_DEVICE *daw_ui_map_rack(DAW_PROJECT *project, DAW_DEVICE *device,
                            uint32_t param) {
  if (device->type->role == DAW_ROLE_RACK && daw_rack_own(param)) {
    return device;
  }

  int found = 0;
  DAW_DEVICE *rack = NULL;

  for (size_t i = 0; i < project->n_tracks && !found; i++) {
    rack = rack_of(&project->tracks[i]->chain, device->id, NULL, &found);
  }

  if (!found) {
    rack = rack_of(&project->master, device->id, NULL, &found);
  }

  return rack;
}

int daw_ui_macro_key(DAW_PROJECT *project, DAW_DEVICE *device, uint32_t param,
                     uint32_t macro, char *msg, size_t len) {
  DAW_DEVICE *rack = daw_ui_map_rack(project, device, param);
  const DAW_PARAM_INFO *info = &device->type->params[param];

  if (!rack) {
    snprintf(msg, len, "No rack around it: group it into one (G) first.");
    return 0;
  }

  DAW_DEVICE *in;
  const DAW_MACRO_MAP *mapped = daw_macro_of(project, device->id, param, &in);

  if (mapped && in == rack && mapped->macro == macro) {
    daw_macro_unmap(project, device->id, param);
    snprintf(msg, len, "%s off Macro %u.", info->name, macro + 1);
    return 2;
  }

  if (!daw_macro_map(project, rack, macro, device, param)) {
    snprintf(msg, len, "%s can't be on a macro.", info->name);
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
        (float)(daw_param_to_norm(info, device->params[param]) * 127.0);
  }

  snprintf(msg, len, "%s on Macro %u of %s.", info->name, macro + 1,
           rack->type->name);
  return 1;
}

DAW_UI_MAP_KIND daw_ui_mapping(DAW_PROJECT *project, const DAW_DEVICE *device,
                               uint32_t param, int *count, char *buf,
                               size_t len) {
  const DAW_MACRO_MAP *mapped = daw_macro_of(project, device->id, param, NULL);
  if (mapped) {
    *count = (int)mapped->macro + 1;
    return DAW_UI_MAP_MACRO;
  }

  const DAW_LEARN *learn = daw_learn_of(project, device->id, param);
  if (learn) {
    daw_learn_name(learn, buf, len);
    return DAW_UI_MAP_LEARNED;
  }

  return DAW_UI_MAP_NONE;
}

/* the knob's mapping's min and max */
static float *range(DAW_PROJECT *project, const DAW_DEVICE *device,
                    uint32_t param, float **max) {
  DAW_MACRO_MAP *mapped = daw_macro_of(project, device->id, param, NULL);
  DAW_LEARN *learn = mapped ? NULL : daw_learn_of(project, device->id, param);

  *max = mapped ? &mapped->max : learn ? &learn->max : NULL;
  return mapped ? &mapped->min : learn ? &learn->min : NULL;
}

int daw_ui_range_text(DAW_PROJECT *project, const DAW_DEVICE *device,
                      uint32_t param, char *buf, size_t len) {
  float *max;
  float *min = range(project, device, param, &max);

  if (!min) {
    return 0;
  }

  const DAW_PARAM_INFO *info = &device->type->params[param];
  char lo_text[32];
  char hi_text[32];

  daw_param_text(info, *min, lo_text, sizeof lo_text);
  daw_param_text(info, *max, hi_text, sizeof hi_text);
  snprintf(buf, len, "%s .. %s", lo_text, hi_text);

  return 1;
}

/* text without the spaces around it */
static void trim(char *text) {
  size_t len = strlen(text);
  while (len && text[len - 1] == ' ') {
    text[--len] = '\0';
  }

  size_t lead = strspn(text, " ");
  memmove(text, text + lead, len - lead + 1);
}

int daw_ui_range_set(DAW_PROJECT *project, const DAW_DEVICE *device,
                     uint32_t param, const char *text) {
  float *max;
  float *min = range(project, device, param, &max);
  const char *dots = strstr(text, "..");

  if (!min || !dots) {
    return 0;
  }

  const DAW_PARAM_INFO *info = &device->type->params[param];
  char lo_text[64];
  char hi_text[64];

  snprintf(lo_text, sizeof lo_text, "%.*s", (int)(dots - text), text);
  snprintf(hi_text, sizeof hi_text, "%s", dots + 2);
  trim(lo_text);
  trim(hi_text);
  float lo = *min;
  float hi = *max;

  if ((lo_text[0] && !daw_param_parse(info, lo_text, &lo)) ||
      (hi_text[0] && !daw_param_parse(info, hi_text, &hi))) {
    return 0;
  }

  *min = daw_param_clamp(info, lo);
  *max = daw_param_clamp(info, hi);
  return 1;
}

int daw_ui_slot_move(DAW_PROJECT *project, const DAW_UI_LAYOUT *layout, int i,
                     float value) {
  const DAW_UI_SLOT *slot = &layout->slot[i];
  DAW_DEVICE *device = layout->panel[slot->panel].dev;

  if (!device) {
    return daw_ui_slot_set(layout, i, value); /* a mixer's */
  }

  return daw_ui_param_move(project, device, slot->param, value);
}

int daw_ui_param_move(DAW_PROJECT *project, DAW_DEVICE *device, uint32_t param,
                      float value) {
  if (daw_macro_of(project, device->id, param, NULL)) {
    return -1;
  }

  value = daw_param_clamp(&device->type->params[param], value);
  if (value == device->params[param]) {
    return 0;
  }

  daw_control_move(project, device, param, value, NULL, NULL);
  return 1;
}

/* a learned controller's moves: the first -- the controller's own
 * target -- told on (d5c3) */
typedef struct {
  int told;
  DAW_MOVED fn;
  void *user;
} LEARNED;

static void learned_moved(void *user, DAW_DEVICE *device, uint32_t index,
                          float value) {
  LEARNED *learned = user;
  if (learned->fn && !learned->told) {
    learned->told = 1;
    learned->fn(learned->user, device, index, value);
  }
}

void daw_ui_learned(DAW_PROJECT *project, const DAW_MIDI_EVENT *event,
                    DAW_MOVED moved, void *user) {
  LEARNED learned = {0, moved, user};
  daw_learn_apply(project, event, learned_moved, &learned);
}

/* a macro setting notes: its first target, its semitones */
static const DAW_MACRO_MAP *note_map(DAW_PROJECT *project,
                                     const DAW_DEVICE *device, uint32_t i,
                                     DAW_DEVICE **to, int *steps) {
  if (device->type->role != DAW_ROLE_RACK || i < DAW_RACK_MACRO(0) ||
      i >= DAW_RACK_MACRO(DAW_MACROS) ||
      !(device->macro_notes & (1u << (i - DAW_RACK_MACRO(0))))) {
    return NULL;
  }

  for (size_t k = 0; k < device->n_maps; k++) {
    const DAW_MACRO_MAP *mapped = &device->maps[k];
    if (DAW_RACK_MACRO(mapped->macro) == i && !mapped->by_id &&
        mapped->min > 0.0f && mapped->max > 0.0f) {
      *to = daw_project_device(project, mapped->device);
      *steps = (int)lroundf(12.0f * fabsf(log2f(mapped->max / mapped->min)));
      return *to && *steps > 0 ? mapped : NULL;
    }
  }

  return NULL;
}

float daw_ui_macro_snap(DAW_PROJECT *project, const DAW_DEVICE *device,
                        uint32_t i, float value) {
  DAW_DEVICE *to;
  int steps;

  if (!note_map(project, device, i, &to, &steps)) {
    return value;
  }

  return roundf(value / 127.0f * (float)steps) * 127.0f / (float)steps;
}

int daw_ui_macro_note(DAW_PROJECT *project, const DAW_DEVICE *device,
                      uint32_t i, float value, char *buf, size_t cap) {
  DAW_DEVICE *to;
  int steps;
  const DAW_MACRO_MAP *mapped = note_map(project, device, i, &to, &steps);

  if (!mapped) {
    return 0;
  }

  const DAW_PARAM_INFO *info = &to->type->params[mapped->param];
  const double a = daw_param_to_norm(info, mapped->min);
  const double b = daw_param_to_norm(info, mapped->max);
  const double hz =
      daw_param_from_norm(info, a + (double)value / 127.0 * (b - a));

  daw_keys_name((int)lround(69.0 + 12.0 * log2(hz / 440.0)), buf, cap);
  return 1;
}

int daw_ui_macro_note_parse(DAW_PROJECT *project, const DAW_DEVICE *device,
                            uint32_t i, const char *text, float *values) {
  DAW_DEVICE *to;
  int steps;

  if (!note_map(project, device, i, &to, &steps)) {
    return 0;
  }

  for (int k = 0; k <= steps; k++) {
    const float at = (float)k * 127.0f / (float)steps;
    char name[8];

    daw_ui_macro_note(project, device, i, at, name, sizeof name);
    /* with its octave, or the first of its name */
    if (!strcasecmp(text, name) || (!strncasecmp(text, name, strlen(text)) &&
                                    strlen(text) + 1 >= strlen(name))) {
      *values = at;
      return 1;
    }
  }

  return 0;
}

const char *daw_ui_param_label(const DAW_DEVICE *device, uint32_t i) {
  if (device->type->role == DAW_ROLE_RACK && i >= DAW_RACK_MACRO(0) &&
      i < DAW_RACK_MACRO(DAW_MACROS) &&
      device->macro_name[i - DAW_RACK_MACRO(0)][0]) {
    return device->macro_name[i - DAW_RACK_MACRO(0)];
  }

  return daw_ui_label(&device->type->params[i]);
}
