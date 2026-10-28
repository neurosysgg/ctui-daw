#include "rackmod.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/control.h"
#include "engine/instruments/synth.h"
#include "engine/modulator.h"
#include "synth/lfo.h"

int daw_ui_rack_mod_kind(const DAW_DEVICE *rack, int k) {
  if (rack->type->role != DAW_ROLE_RACK || k < 0 || k >= DAW_RACK_MODS ||
      rack->type->n_params < DAW_RACK_ALL) {
    return DAW_MOD_OFF;
  }
  const int kind = (int)rack->params[DAW_RACK_MOD(k, DAW_MOD_KIND)];
  return kind > DAW_MOD_OFF && kind < DAW_MOD_KINDS_N ? kind : DAW_MOD_OFF;
}

int daw_ui_rack_mod_knob(const DAW_DEVICE *rack, uint32_t i) {
  const int k = daw_rack_mod_of(i);
  const int kind = daw_ui_rack_mod_kind(rack, k);
  if (kind == DAW_MOD_OFF) {
    return 0;
  }
  const int sync = rack->params[DAW_RACK_MOD(k, DAW_MOD_SYNC)] >= 0.5f;
  const DAW_MOD_FIELD f = (DAW_MOD_FIELD)(i - DAW_RACK_MOD(k, 0));
  if (kind == DAW_MOD_ENV) { /* d13b: its four, their slopes */
    return f == DAW_MOD_ATTACK || f == DAW_MOD_DECAY || f == DAW_MOD_SUSTAIN ||
           f == DAW_MOD_RELEASE || f == DAW_MOD_A_SLOPE ||
           f == DAW_MOD_D_SLOPE || f == DAW_MOD_R_SLOPE;
  }
  switch (f) {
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

const char *daw_ui_rack_mod_name(const DAW_DEVICE *rack, int k, char *buf,
                                 size_t len) {
  const int kind = daw_ui_rack_mod_kind(rack, k);
  snprintf(buf, len, "%s %d",
           kind == DAW_MOD_LFO      ? "LFO"
           : kind == DAW_MOD_RANDOM ? "Random"
           : kind == DAW_MOD_ENV    ? "Env"
                                    : "Mod",
           k + 1);
  return buf;
}

void daw_ui_rack_mod_shape(const DAW_DEVICE *rack, int k, float *y, int n) {
  const int kind = daw_ui_rack_mod_kind(rack, k);
  const float *f = rack->params + DAW_RACK_MOD(k < 0 ? 0 : k, 0);
  const int uni = kind == DAW_MOD_ENV ||
                  (kind != DAW_MOD_OFF && f[DAW_MOD_UNIPOLAR] >= 0.5f);
  /* an envelope's: its four on a log time scale, the sustain held for a
   * fifth of the width (0..1 already) */
  const double ta = log1p(f[DAW_MOD_ATTACK]), td = log1p(f[DAW_MOD_DECAY]),
               tr = log1p(f[DAW_MOD_RELEASE]), sum = ta + td + tr;
  const double hold = 0.2, scale = (1.0 - hold) / (sum > 0.0 ? sum : 1.0);
  const float sus = f[DAW_MOD_SUSTAIN] * 0.01f;
  /* a random one's steps: the same every time it's drawn */
  static const float STEPS[] = {0.6f, -0.3f, 0.9f, -0.8f,
                                0.1f, -0.5f, 0.4f, -0.1f};
  for (int x = 0; x < n; x++) {
    const double t = (double)x / n; /* [0, 1) of a turn */
    float v = 0.0f;
    if (kind == DAW_MOD_LFO) {
      int shape = (int)f[DAW_MOD_SHAPE];
      shape = shape < 0 || shape >= DAW_MOD_SHAPES_N ? 0 : shape;
      const double turn = fmod(t + f[DAW_MOD_PHASE] / 360.0, 1.0);
      if (shape == DAW_MOD_DRAWN) {
        v = daw_synth_points_at(f, DAW_MOD_POINTS, turn);
        y[x] = f[DAW_MOD_UNIPOLAR] >= 0.5f ? (v + 1.0f) * 0.5f : v;
        continue;
      }
      const UDSP_LFO l = {.shape = (UDSP_LFO_SHAPE)shape,
                          .phase = (uint32_t)(turn * 4294967295.0),
                          .rng = 1};
      v = udsp_lfo_value(&l);
    } else if (kind == DAW_MOD_ENV) {
      const double a = ta * scale, dd = a + td * scale, h = dd + hold;
      v = t < a ? daw_mod_bend((float)(t / a), f[DAW_MOD_A_SLOPE])
          : t < dd
              ? 1.0f - (1.0f - sus) * daw_mod_bend((float)((t - a) / (dd - a)),
                                                   f[DAW_MOD_D_SLOPE])
          : t < h ? sus
                  : sus * (1.0f - daw_mod_bend((float)((t - h) / (1.0 - h)),
                                               f[DAW_MOD_R_SLOPE]));
    } else if (kind == DAW_MOD_RANDOM) {
      const double at = t * 8.0;
      int s = (int)at;
      s = s > 7 ? 7 : s;
      const float to = STEPS[s], from = STEPS[(s + 7) % 8];
      const float smooth = f[DAW_MOD_SMOOTH] * 0.01f;
      const float u = smooth > 0.0f ? (float)(at - s) / smooth : 1.0f;
      v = from + (to - from) * (u > 1.0f ? 1.0f : u);
    }
    y[x] = uni ? (v + 1.0f) * 0.5f : v;
  }
}

int daw_ui_notes_sources(DAW_PROJECT *p, const DAW_DEVICE *rack, uint32_t *out,
                         int cap) {
  size_t at;
  int own = -1, n = 0;
  daw_project_find(p, rack, &at, &own);
  for (size_t i = 0; i < p->n_tracks && n < cap; i++) {
    if (p->tracks[i]->kind == DAW_TRACK_MIDI && (int)i != own) {
      out[n++] = p->tracks[i]->id;
    }
  }
  return n;
}

int daw_ui_mod_racks(DAW_PROJECT *p, DAW_DEVICE *d, uint32_t param,
                     DAW_DEVICE **out, int cap) {
  int n = 0;
  if (d->type->role == DAW_ROLE_RACK && daw_rack_own_mod(param) &&
      param < d->type->n_params && n < cap) {
    out[n++] = d;
  }
  for (DAW_DEVICE *at = d; at && n < cap;) {
    size_t i, k;
    int track;
    DAW_CHAIN *c = daw_project_find(p, at, &i, &track);
    at = c ? daw_project_chain_rack(p, &c->mixer, &k) : NULL;
    if (at) {
      out[n++] = at;
    }
  }
  return n;
}

int daw_ui_mod_reaches(DAW_PROJECT *p, DAW_DEVICE *rack, DAW_DEVICE *d,
                       uint32_t param) {
  (void)p;
  if (rack->type->role != DAW_ROLE_RACK || param >= d->type->n_params) {
    return 0;
  }
  const DAW_PARAM_INFO *pi = &d->type->params[param];
  if (!(pi->flags & DAW_PARAM_AUTOMATE) || (pi->flags & DAW_PARAM_REBUILD)) {
    return 0;
  }
  return d == rack ? daw_rack_own_mod(param) : daw_rack_holds(rack, d->id);
}

typedef struct {
  double lo, hi;
  int any;
} SWEEP;

static void sweep_one(void *user, DAW_DEVICE *rack, const DAW_MOD_ROUTE *r) {
  SWEEP *w = user;
  const int k = (int)r->mod;
  if (daw_ui_rack_mod_kind(rack, k) == DAW_MOD_OFF) {
    return;
  }
  const double dp = r->depth;
  if (daw_ui_rack_mod_kind(rack, k) == DAW_MOD_ENV ||
      rack->params[DAW_RACK_MOD(k, DAW_MOD_UNIPOLAR)] >= 0.5f) {
    w->lo += dp < 0.0 ? dp : 0.0;
    w->hi += dp > 0.0 ? dp : 0.0;
  } else {
    w->lo -= fabs(dp);
    w->hi += fabs(dp);
  }
  w->any = 1;
}

int daw_ui_mod_sweep(DAW_PROJECT *p, const DAW_DEVICE *d, uint32_t param,
                     double norm, double *lo, double *hi) {
  SWEEP w = {0.0, 0.0, 0};
  daw_mod_routes_on(p, d->id, param, sweep_one, &w);
  if (!w.any) {
    return 0;
  }
  *lo = norm + w.lo < 0.0 ? 0.0 : (norm + w.lo > 1.0 ? 1.0 : norm + w.lo);
  *hi = norm + w.hi < 0.0 ? 0.0 : (norm + w.hi > 1.0 ? 1.0 : norm + w.hi);
  return 1;
}

int daw_ui_mod_route(DAW_PROJECT *p, DAW_DEVICE *rack, int k, DAW_DEVICE *d,
                     uint32_t param, float depth) {
  if (k < 0 || !daw_ui_mod_reaches(p, rack, d, param)) {
    return 0;
  }
  const int had = daw_mod_route_of(rack, (uint32_t)k, d->id, param) != NULL;
  if (!daw_mod_route(rack, (uint32_t)k, d, param, depth)) {
    return 0;
  }
  return had ? 2 : 1;
}

int daw_ui_depth_parse(const char *text, float *depth) {
  char *end;
  const double v = strtod(text, &end);
  while (*end == ' ') {
    end++;
  }
  if (end == text || (*end && strcmp(end, "%"))) {
    return 0;
  }
  *depth = (float)(v / 100.0);
  *depth = *depth < -1.0f ? -1.0f : *depth > 1.0f ? 1.0f : *depth;
  return 1;
}

DAW_MOD_ROUTE *daw_ui_mod_route_on(DAW_PROJECT *p, DAW_DEVICE *d,
                                   uint32_t param, uint32_t prefer, int k,
                                   DAW_DEVICE **rack) {
  DAW_DEVICE *racks[8];
  const int n = daw_ui_mod_racks(p, d, param, racks, 8);
  for (int i = 0; i < n && prefer && k >= 0; i++) {
    DAW_MOD_ROUTE *r =
        racks[i]->id == prefer
            ? daw_mod_route_of(racks[i], (uint32_t)k, d->id, param)
            : NULL;
    if (r) {
      *rack = racks[i];
      return r;
    }
  }
  for (int i = 0; i < n; i++) {
    for (size_t j = 0; j < racks[i]->n_routes; j++) {
      DAW_MOD_ROUTE *r = &racks[i]->routes[j];
      if (r->device == d->id && r->param == param) {
        *rack = racks[i];
        return r;
      }
    }
  }
  return NULL;
}

float daw_ui_depth_drag(float depth0, int dy, int px, int fine) {
  double v = depth0 - (double)dy / (px > 0 ? px : 1) / (fine ? 10.0 : 1.0);
  v = v < -1.0 ? -1.0 : v > 1.0 ? 1.0 : v;
  return (float)v;
}

int daw_ui_rack_mod_add(DAW_DEVICE *rack, int k, int kind) {
  if (rack->type->role != DAW_ROLE_RACK || k < 0 || k >= DAW_RACK_MODS ||
      kind <= DAW_MOD_OFF || kind >= DAW_MOD_KINDS_N ||
      rack->type->n_params < DAW_RACK_ALL ||
      daw_ui_rack_mod_kind(rack, k) == kind) {
    return 0;
  }
  const int was = daw_ui_rack_mod_kind(rack, k);
  for (uint32_t f = 0; was == DAW_MOD_OFF && f < DAW_MOD_FIELDS; f++) {
    rack->params[DAW_RACK_MOD(k, f)] =
        rack->type->params[DAW_RACK_MOD(k, f)].def;
  }
  rack->params[DAW_RACK_MOD(k, DAW_MOD_KIND)] = (float)kind;
  return 1;
}

int daw_ui_rack_mod_remove(DAW_DEVICE *rack, int k) {
  if (daw_ui_rack_mod_kind(rack, k) == DAW_MOD_OFF) {
    return 0;
  }
  rack->params[DAW_RACK_MOD(k, DAW_MOD_KIND)] = DAW_MOD_OFF;
  size_t n = 0;
  for (size_t m = 0; m < rack->n_routes; m++) {
    if (rack->routes[m].mod != (uint32_t)k) {
      rack->routes[n++] = rack->routes[m];
    }
  }
  rack->n_routes = n;
  return 1;
}
