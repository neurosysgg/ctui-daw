#include "rackmod.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/control.h"
#include "engine/instruments/synth.h"
#include "engine/modulator.h"
#include "synth/lfo.h"

int daw_ui_rack_mod_kind(const DAW_DEVICE *rack, int idx) {
  if (rack->type->role != DAW_ROLE_RACK || idx < 0 || idx >= DAW_RACK_MODS ||
      rack->type->n_params < DAW_RACK_ALL) {
    return DAW_MOD_OFF;
  }

  const int kind = (int)rack->params[DAW_RACK_MOD(idx, DAW_MOD_KIND)];
  return kind > DAW_MOD_OFF && kind < DAW_MOD_KINDS_N ? kind : DAW_MOD_OFF;
}

int daw_ui_rack_mod_knob(const DAW_DEVICE *rack, uint32_t i) {
  const int idx = daw_rack_mod_of(i);
  const int kind = daw_ui_rack_mod_kind(rack, idx);

  if (kind == DAW_MOD_OFF) {
    return 0;
  }

  const int sync = rack->params[DAW_RACK_MOD(idx, DAW_MOD_SYNC)] >= 0.5f;
  const DAW_MOD_FIELD mod_field = (DAW_MOD_FIELD)(i - DAW_RACK_MOD(idx, 0));

  if (kind == DAW_MOD_ENV) {
    /* d13b: its four, their slopes */
    return mod_field == DAW_MOD_ATTACK || mod_field == DAW_MOD_DECAY ||
           mod_field == DAW_MOD_SUSTAIN || mod_field == DAW_MOD_RELEASE ||
           mod_field == DAW_MOD_A_SLOPE || mod_field == DAW_MOD_D_SLOPE ||
           mod_field == DAW_MOD_R_SLOPE;
  }

  switch (mod_field) {
  case DAW_MOD_SHAPE:
  case DAW_MOD_PHASE:
    return kind == DAW_MOD_LFO;
  case DAW_MOD_SMOOTH:
    return kind == DAW_MOD_RANDOM;
  case DAW_MOD_RATE:
    return !sync;
  case DAW_MOD_DIV:
    return sync;
  case DAW_MOD_SYNC:
  case DAW_MOD_UNIPOLAR:
  case DAW_MOD_RETRIG:
    return 1;
  default:
    return 0;
  }
}

int daw_ui_rack_mod_free(const DAW_DEVICE *rack) {
  for (int k = 0; rack->type->role == DAW_ROLE_RACK && k < DAW_RACK_MODS; k++) {
    if (daw_ui_rack_mod_kind(rack, k) == DAW_MOD_OFF) {
      return k;
    }
  }

  return -1;
}

const char *daw_ui_rack_mod_name(const DAW_DEVICE *rack, int idx, char *buf,
                                 size_t len) {
  const int kind = daw_ui_rack_mod_kind(rack, idx);
  snprintf(buf, len, "%s %d",
           kind == DAW_MOD_LFO      ? "LFO"
           : kind == DAW_MOD_RANDOM ? "Random"
           : kind == DAW_MOD_ENV    ? "Env"
                                    : "Mod",
           idx + 1);
  return buf;
}

void daw_ui_rack_mod_shape(const DAW_DEVICE *rack, int idx, float *y,
                           int count) {
  const int kind = daw_ui_rack_mod_kind(rack, idx);
  const float *frame = rack->params + DAW_RACK_MOD(idx < 0 ? 0 : idx, 0);
  const int uni = kind == DAW_MOD_ENV ||
                  (kind != DAW_MOD_OFF && frame[DAW_MOD_UNIPOLAR] >= 0.5f);
  /* an envelope's: its four on a log time scale, the sustain held for a
   * fifth of the width (0..1 already) */
  const double ta = log1p(frame[DAW_MOD_ATTACK]);
  const double td = log1p(frame[DAW_MOD_DECAY]);
  const double tr = log1p(frame[DAW_MOD_RELEASE]);
  const double sum = ta + td + tr;
  const double hold = 0.2;
  const double scale = (1.0 - hold) / (sum > 0.0 ? sum : 1.0);
  const float sus = frame[DAW_MOD_SUSTAIN] * 0.01f;
  /* a random one's steps: the same every time it's drawn */
  static const float STEPS[] = {0.6f, -0.3f, 0.9f, -0.8f,
                                0.1f, -0.5f, 0.4f, -0.1f};

  for (int x = 0; x < count; x++) {
    const double t = (double)x / count; /* [0, 1) of a turn */
    float value = 0.0f;

    if (kind == DAW_MOD_LFO) {
      int shape = (int)frame[DAW_MOD_SHAPE];
      shape = shape < 0 || shape >= DAW_MOD_SHAPES_N ? 0 : shape;
      const double turn = fmod(t + frame[DAW_MOD_PHASE] / 360.0, 1.0);

      if (shape == DAW_MOD_DRAWN) {
        value = daw_synth_points_at(frame, DAW_MOD_POINTS, turn);
        y[x] = frame[DAW_MOD_UNIPOLAR] >= 0.5f ? (value + 1.0f) * 0.5f : value;
        continue;
      }

      const UDSP_LFO lfo = {.shape = (UDSP_LFO_SHAPE)shape,
                            .phase = (uint32_t)(turn * 4294967295.0),
                            .rng = 1};
      value = udsp_lfo_value(&lfo);
    }

    else if (kind == DAW_MOD_ENV) {
      const double a = ta * scale;
      const double dd = a + td * scale;
      const double h = dd + hold;

      value = t < a    ? daw_mod_bend((float)(t / a), frame[DAW_MOD_A_SLOPE])
              : t < dd ? 1.0f - (1.0f - sus) *
                                    daw_mod_bend((float)((t - a) / (dd - a)),
                                                 frame[DAW_MOD_D_SLOPE])
              : t < h ? sus
                      : sus * (1.0f - daw_mod_bend((float)((t - h) / (1.0 - h)),
                                                   frame[DAW_MOD_R_SLOPE]));
    }

    else if (kind == DAW_MOD_RANDOM) {
      const double at = t * 8.0;
      int s = (int)at;
      s = s > 7 ? 7 : s;
      const float to = STEPS[s];
      const float from = STEPS[(s + 7) % 8];
      const float smooth = frame[DAW_MOD_SMOOTH] * 0.01f;
      const float u = smooth > 0.0f ? (float)(at - s) / smooth : 1.0f;

      value = from + (to - from) * (u > 1.0f ? 1.0f : u);
    }

    y[x] = uni ? (value + 1.0f) * 0.5f : value;
  }
}

int daw_ui_notes_sources(DAW_PROJECT *project, const DAW_DEVICE *rack,
                         uint32_t *out, int cap) {
  size_t at;
  int own = -1;
  int count = 0;

  daw_project_find(project, rack, &at, &own);
  for (size_t i = 0; i < project->n_tracks && count < cap; i++) {
    if (project->tracks[i]->kind == DAW_TRACK_MIDI && (int)i != own) {
      out[count++] = project->tracks[i]->id;
    }
  }

  return count;
}

int daw_ui_mod_racks(DAW_PROJECT *project, DAW_DEVICE *device, uint32_t param,
                     DAW_DEVICE **out, int cap) {
  int count = 0;
  if (device->type->role == DAW_ROLE_RACK && daw_rack_own_mod(param) &&
      param < device->type->n_params && count < cap) {
    out[count++] = device;
  }

  for (DAW_DEVICE *at = device; at && count < cap;) {
    size_t i;
    size_t idx;
    int track;
    DAW_CHAIN *chain = daw_project_find(project, at, &i, &track);

    at = chain ? daw_project_chain_rack(project, &chain->mixer, &idx) : NULL;
    if (at) {
      out[count++] = at;
    }
  }

  return count;
}

int daw_ui_mod_reaches(DAW_PROJECT *project, DAW_DEVICE *rack,
                       DAW_DEVICE *device, uint32_t param) {
  (void)project;
  if (rack->type->role != DAW_ROLE_RACK || param >= device->type->n_params) {
    return 0;
  }

  const DAW_PARAM_INFO *info = &device->type->params[param];
  if (!(info->flags & DAW_PARAM_AUTOMATE) ||
      (info->flags & DAW_PARAM_REBUILD)) {
    return 0;
  }

  return device == rack ? daw_rack_own_mod(param)
                        : daw_rack_holds(rack, device->id);
}

typedef struct {
  double lo, hi;
  int any;
} SWEEP;

static void sweep_one(void *user, DAW_DEVICE *rack,
                      const DAW_MOD_ROUTE *route) {
  SWEEP *w = user;
  const int mod = (int)route->mod;

  if (daw_ui_rack_mod_kind(rack, mod) == DAW_MOD_OFF) {
    return;
  }

  const double depth = route->depth;
  if (daw_ui_rack_mod_kind(rack, mod) == DAW_MOD_ENV ||
      rack->params[DAW_RACK_MOD(mod, DAW_MOD_UNIPOLAR)] >= 0.5f) {
    w->lo += depth < 0.0 ? depth : 0.0;
    w->hi += depth > 0.0 ? depth : 0.0;
  }

  else {
    w->lo -= fabs(depth);
    w->hi += fabs(depth);
  }

  w->any = 1;
}

int daw_ui_mod_sweep(DAW_PROJECT *project, const DAW_DEVICE *device,
                     uint32_t param, double norm, double *lo, double *hi) {
  SWEEP w = {0.0, 0.0, 0};
  daw_mod_routes_on(project, device->id, param, sweep_one, &w);

  if (!w.any) {
    return 0;
  }

  *lo = norm + w.lo < 0.0 ? 0.0 : (norm + w.lo > 1.0 ? 1.0 : norm + w.lo);
  *hi = norm + w.hi < 0.0 ? 0.0 : (norm + w.hi > 1.0 ? 1.0 : norm + w.hi);
  return 1;
}

int daw_ui_mod_route(DAW_PROJECT *project, DAW_DEVICE *rack, int idx,
                     DAW_DEVICE *device, uint32_t param, float depth) {
  if (idx < 0 || !daw_ui_mod_reaches(project, rack, device, param)) {
    return 0;
  }

  const int had =
      daw_mod_route_of(rack, (uint32_t)idx, device->id, param) != NULL;
  if (!daw_mod_route(rack, (uint32_t)idx, device, param, depth)) {
    return 0;
  }

  return had ? 2 : 1;
}

int daw_ui_depth_parse(const char *text, float *depth) {
  char *end;
  const double value = strtod(text, &end);

  while (*end == ' ') {
    end++;
  }

  if (end == text || (*end && strcmp(end, "%"))) {
    return 0;
  }

  *depth = (float)(value / 100.0);
  *depth = *depth < -1.0f ? -1.0f : *depth > 1.0f ? 1.0f : *depth;
  return 1;
}

DAW_MOD_ROUTE *daw_ui_mod_route_on(DAW_PROJECT *project, DAW_DEVICE *device,
                                   uint32_t param, uint32_t prefer, int idx,
                                   DAW_DEVICE **rack) {
  DAW_DEVICE *racks[8];
  const int count = daw_ui_mod_racks(project, device, param, racks, 8);

  for (int i = 0; i < count && prefer && idx >= 0; i++) {
    DAW_MOD_ROUTE *route =
        racks[i]->id == prefer
            ? daw_mod_route_of(racks[i], (uint32_t)idx, device->id, param)
            : NULL;
    if (route) {
      *rack = racks[i];
      return route;
    }
  }

  for (int i = 0; i < count; i++) {
    for (size_t j = 0; j < racks[i]->n_routes; j++) {
      DAW_MOD_ROUTE *route = &racks[i]->routes[j];
      if (route->device == device->id && route->param == param) {
        *rack = racks[i];
        return route;
      }
    }
  }

  return NULL;
}

float daw_ui_depth_drag(float depth0, int dy, int px, int fine) {
  double value = depth0 - (double)dy / (px > 0 ? px : 1) / (fine ? 10.0 : 1.0);
  value = value < -1.0 ? -1.0 : value > 1.0 ? 1.0 : value;
  return (float)value;
}

int daw_ui_rack_mod_add(DAW_DEVICE *rack, int idx, int kind) {
  if (rack->type->role != DAW_ROLE_RACK || idx < 0 || idx >= DAW_RACK_MODS ||
      kind <= DAW_MOD_OFF || kind >= DAW_MOD_KINDS_N ||
      rack->type->n_params < DAW_RACK_ALL ||
      daw_ui_rack_mod_kind(rack, idx) == kind) {
    return 0;
  }

  const int was = daw_ui_rack_mod_kind(rack, idx);
  for (uint32_t frame = 0; was == DAW_MOD_OFF && frame < DAW_MOD_FIELDS;
       frame++) {
    rack->params[DAW_RACK_MOD(idx, frame)] =
        rack->type->params[DAW_RACK_MOD(idx, frame)].def;
  }

  rack->params[DAW_RACK_MOD(idx, DAW_MOD_KIND)] = (float)kind;
  return 1;
}

int daw_ui_rack_mod_remove(DAW_DEVICE *rack, int idx) {
  if (daw_ui_rack_mod_kind(rack, idx) == DAW_MOD_OFF) {
    return 0;
  }

  rack->params[DAW_RACK_MOD(idx, DAW_MOD_KIND)] = DAW_MOD_OFF;
  size_t count = 0;

  for (size_t total = 0; total < rack->n_routes; total++) {
    if (rack->routes[total].mod != (uint32_t)idx) {
      rack->routes[count++] = rack->routes[total];
    }
  }

  rack->n_routes = count;
  return 1;
}
