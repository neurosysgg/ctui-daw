#define _POSIX_C_SOURCE 200809L

/* The library, l4: what differs between a candidate's variants, the
 * parameters that move together gathered into macros, and a candidate
 * saved as a preset with them (ctui-wm's notes/daw-library.md). */

#include "library.h"
#include "library_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/control.h"
#include "engine/device.h"
#include "engine/model.h"
#include "files.h"
#include "preset.h"
#include "project.h"
#include "project_internal.h"
#include "json/json.h"

#define MAX_VARIANTS 32
/* how far two pitches may drift apart and still move together: the
 * user's dispersers were set by ear, within ±45 cents of the song's key */
#define PITCH_DRIFT 0.06
#define SAME_VALUE 1e-4
/* with this many uses, a value that differs in fewer than SETTLED_SPREAD
 * of them is a one-off tweak, no parameter of the rack's */
#define SETTLED_USES 5
#define SETTLED_SPREAD 2
/* what a preset is built with: nothing's played */
#define SCRATCH_RATE 48000u
#define SCRATCH_HEAD 4096u

/* --- the devices of a use, in order --------------------------------------- */

typedef struct {
  const CTUI_JSON **v;
  size_t n, cap;
} SLOTS;

static int slot_chain(SLOTS *s, const CTUI_JSON *chain);

static int slot_device(SLOTS *s, const CTUI_JSON *v) {
  if (!daw_project_grow(&s->v, &s->cap, s->n, sizeof(*s->v))) {
    return 0;
  }
  s->v[s->n++] = v;
  const CTUI_JSON *cs = ctui_json_get(v, "chains");
  for (int i = 0; cs && cs->type == CTUI_JSON_ARRAY && i < cs->count; i++) {
    if (!slot_chain(s, &cs->items[i])) {
      return 0;
    }
  }
  return 1;
}

static int slot_chain(SLOTS *s, const CTUI_JSON *chain) {
  const CTUI_JSON *ds = ctui_json_get(chain, "devices");
  for (int i = 0; ds && ds->type == CTUI_JSON_ARRAY && i < ds->count; i++) {
    if (!slot_device(s, &ds->items[i])) {
      return 0;
    }
  }
  return 1;
}

/* the node at `at` in the project's root: a chain (a track's) or a device;
 * the array a device is in, its index in it */
static const CTUI_JSON *node_at(const CTUI_JSON *root, const char *at,
                                int *is_chain, const CTUI_JSON **array,
                                size_t *index) {
  int track;
  size_t path[LIB_AT];
  const int depth = daw_project_at(at, &track, path, LIB_AT);
  if (depth < 0) {
    return NULL;
  }
  const CTUI_JSON *tv = ctui_json_get(root, "tracks");
  const CTUI_JSON *v = track < 0 ? ctui_json_get(root, "master")
                       : tv && tv->type == CTUI_JSON_ARRAY && track < tv->count
                           ? ctui_json_get(&tv->items[track], "chain")
                           : NULL;
  for (int i = 0; v && i < depth; i++) {
    const CTUI_JSON *a = ctui_json_get(v, i % 2 ? "chains" : "devices");
    v = a && a->type == CTUI_JSON_ARRAY && path[i] < (size_t)a->count
            ? &a->items[path[i]]
            : NULL;
    *array = a;
    *index = path[i];
  }
  *is_chain = depth % 2 == 0;
  return v;
}

/* --- a use's values ------------------------------------------------------- */

typedef struct {
  uint32_t slot, param; /* the type's index */
  const DAW_PARAM_INFO *pi;
  float *values; /* a variant's */
  int cluster;
} ROW;

typedef struct {
  ROW *r;
  size_t n, cap;
  size_t n_variants;
  float *weight;
} TABLE;

static int movable(const DAW_PARAM_INFO *pi) {
  return (pi->flags & DAW_PARAM_AUTOMATE) &&
         !(pi->flags &
           (DAW_PARAM_HIDDEN | DAW_PARAM_EDITOR | DAW_PARAM_REBUILD));
}

static float value_of(const CTUI_JSON *device, const DAW_PARAM_INFO *pi) {
  char id[16];
  snprintf(id, sizeof id, "%u", pi->id);
  const CTUI_JSON *v = ctui_json_get(ctui_json_get(device, "params"), id);
  return v ? (float)ctui_json_num(v, pi->def) : pi->def;
}

/* the first variant's slots as the table's rows; 0 out of memory */
static int table_rows(TABLE *t, const SLOTS *s) {
  for (size_t i = 0; i < s->n; i++) {
    const DAW_DEVICE_TYPE *ty =
        daw_device_type(ctui_json_str(ctui_json_get(s->v[i], "type"), ""));
    for (uint32_t p = 0; ty && !ty->plugin && p < ty->n_params; p++) {
      if (!movable(&ty->params[p])) {
        continue;
      }
      if (!daw_project_grow(&t->r, &t->cap, t->n, sizeof(*t->r))) {
        return 0;
      }
      float *values = calloc(MAX_VARIANTS, sizeof(*values));
      if (!values) {
        return 0;
      }
      t->r[t->n++] = (ROW){(uint32_t)i, p, &ty->params[p], values, -1};
    }
  }
  return 1;
}

/* variant k's values into the table: 0 when its shape isn't the rows' */
static void table_fill(TABLE *t, const SLOTS *s, size_t k) {
  for (size_t i = 0; i < t->n; i++) {
    ROW *r = &t->r[i];
    r->values[k] = r->slot < s->n ? value_of(s->v[r->slot], r->pi) : r->pi->def;
  }
}

static int read_variants(const DAW_LIB_CANDIDATE *c, TABLE *t, char *err,
                         size_t errlen) {
  uint64_t seen[MAX_VARIANTS];
  size_t n = 0;
  for (size_t u = 0; u < c->n_uses && n < MAX_VARIANTS; u++) {
    const DAW_LIB_USE *use = &c->uses[u];
    size_t k = 0;
    while (k < n && seen[k] != use->exact) {
      k++;
    }
    if (k < n) {
      continue;
    }
    char file[4200];
    snprintf(file, sizeof file, "%s/%s", use->dir, FILE_NAME);
    char why[256];
    char *text = daw_file_text(file, MAX_TEXT, "a project", why, sizeof why);
    uint32_t rate;
    CTUI_JSON *root =
        text ? daw_reader_root(text, &rate, why, sizeof why) : NULL;
    free(text);
    if (!root) {
      continue; /* changed since the scan: the others tell as much */
    }
    int chain = 0;
    const CTUI_JSON *array = NULL;
    size_t index = 0;
    const CTUI_JSON *v = node_at(root, use->at, &chain, &array, &index);
    SLOTS s = {0};
    int ok = v && (chain ? slot_chain(&s, v) : slot_device(&s, v));
    for (int i = 1; ok && i < use->run; i++) {
      /* a run: the next ones (none: it changed since the scan) */
      ok = array && index + (size_t)i < (size_t)array->count &&
           slot_device(&s, &array->items[index + (size_t)i]);
    }
    if (ok && !n) {
      ok = table_rows(t, &s);
      if (!ok) {
        snprintf(err, errlen, "out of memory");
      }
    }
    if (ok) {
      table_fill(t, &s, n);
      seen[n] = use->exact;
      t->weight[n] = (float)use->same;
      n++;
    }
    free(s.v);
    ctui_json_free(root);
    if (!ok && !n && err[0]) {
      return 0;
    }
  }
  t->n_variants = n;
  if (!n) {
    snprintf(err, errlen, "none of its projects reads any more");
  }
  return n > 0;
}

/* --- moving together ------------------------------------------------------ */

static int is_pitch(const DAW_PARAM_INFO *pi) {
  return pi->scale == DAW_SCALE_LOG && !strcmp(pi->unit, "Hz");
}

static int varies(const ROW *r, size_t n) {
  float lo = r->values[0], hi = lo;
  for (size_t i = 1; i < n; i++) {
    lo = r->values[i] < lo ? r->values[i] : lo;
    hi = r->values[i] > hi ? r->values[i] : hi;
  }
  return hi - lo > SAME_VALUE * (r->pi->max - r->pi->min);
}

/* a value's distance to b on a circle of 1 */
static double circle(double a, double b) {
  const double d = fabs(a - b);
  return fmin(fmod(d, 1.0), 1.0 - fmod(d, 1.0));
}

/* whether two rows' pitches keep their distance, octaves aside */
static int same_key(const ROW *a, const ROW *b, size_t n) {
  double first = 0.0;
  for (size_t i = 0; i < n; i++) {
    if (a->values[i] <= 0.0f || b->values[i] <= 0.0f) {
      return 0;
    }
    const double d = log2((double)a->values[i] / b->values[i]);
    if (!i) {
      first = d;
    } else if (circle(d, first) > PITCH_DRIFT) {
      return 0;
    }
  }
  return 1;
}

static int same_values(const ROW *a, const ROW *b, size_t n) {
  for (size_t i = 0; i < n; i++) {
    const double span = fabs(a->pi->max - a->pi->min) + 1e-9;
    if (fabs((double)a->values[i] - b->values[i]) > SAME_VALUE * span) {
      return 0;
    }
  }
  return 1;
}

/* two variants always "keep their distance": only three or more tell */
static int together(const ROW *a, const ROW *b, size_t n) {
  if (is_pitch(a->pi) && is_pitch(b->pi)) {
    return n >= 3 ? same_key(a, b, n) : same_values(a, b, n);
  }
  return same_values(a, b, n);
}

/* the value most uses have (by weight) of a row */
static float mode_of(const float *v, const float *w, size_t n, size_t *most) {
  float best = 0.0f;
  float top = -1.0f;
  for (size_t i = 0; i < n; i++) {
    float sum = 0.0f;
    for (size_t k = 0; k < n; k++) {
      sum += v[k] == v[i] ? w[k] : 0.0f;
    }
    if (sum > top) {
      top = sum;
      best = v[i];
    }
  }
  *most = (size_t)top;
  return best;
}

static int note_of(double hz) {
  return (int)lround(69.0 + 12.0 * log2(hz / 440.0));
}

static double hz_of(int note) { return 440.0 * pow(2.0, (note - 69) / 12.0); }

static void macro_plain(DAW_LIB_MACRO *m, const ROW *const *rows, size_t n,
                        const float *w) {
  for (size_t i = 0; i < m->n_targets; i++) {
    const ROW *r = rows[i];
    float lo = r->values[0], hi = lo;
    for (size_t k = 1; k < n; k++) {
      lo = r->values[k] < lo ? r->values[k] : lo;
      hi = r->values[k] > hi ? r->values[k] : hi;
    }
    size_t most;
    const float value = mode_of(r->values, w, n, &most);
    m->targets[i] = (DAW_LIB_TARGET){r->slot, r->param, lo, hi, value};
    m->uses = most > m->uses ? most : m->uses;
  }
}

/* notes: the first target's, at least an octave of them; the others a
 * whole number of semitones from it, the distance most uses have */
static void macro_pitch(DAW_LIB_MACRO *m, const ROW *const *rows, size_t n,
                        const float *w) {
  float notes[MAX_VARIANTS] = {0};
  int lo = 127, hi = 0;
  for (size_t k = 0; k < n; k++) {
    const int note = note_of(rows[0]->values[k]);
    notes[k] = (float)note;
    lo = note < lo ? note : lo;
    hi = note > hi ? note : hi;
  }
  hi = hi - lo < 12 ? lo + 12 : hi;
  size_t most;
  const int common = (int)mode_of(notes, w, n, &most);
  m->pitch = 1;
  m->semitones = hi - lo;
  m->uses = most;
  for (size_t i = 0; i < m->n_targets; i++) {
    float off[MAX_VARIANTS] = {0};
    for (size_t k = 0; k < n; k++) {
      off[k] = roundf(12.0f * log2f(rows[i]->values[k] / rows[0]->values[k]));
    }
    size_t count;
    const int o = (int)mode_of(off, w, n, &count);
    const DAW_PARAM_INFO *pi = rows[i]->pi;
    m->targets[i] =
        (DAW_LIB_TARGET){rows[i]->slot, rows[i]->param,
                         daw_param_clamp(pi, (float)hz_of(lo + o)),
                         daw_param_clamp(pi, (float)hz_of(hi + o)),
                         daw_param_clamp(pi, (float)hz_of(common + o))};
  }
}

/* what best earns a macro: pitches that move together (a key), others
 * that do, then what differs the most */
static int by_worth(const void *a, const void *b) {
  const DAW_LIB_MACRO *x = a, *y = b;
  const int kx = x->pitch && x->n_targets > 1,
            ky = y->pitch && y->n_targets > 1;
  if (kx != ky) {
    return ky - kx;
  }
  if (x->n_targets != y->n_targets) {
    return x->n_targets > y->n_targets ? -1 : 1;
  }
  if (x->pitch != y->pitch) {
    return y->pitch - x->pitch;
  }
  return x->spread > y->spread ? -1 : x->spread < y->spread;
}

static int make_macros(const TABLE *t, DAW_LIB_VARY *out) {
  const size_t n = t->n_variants;
  int clusters = 0;
  for (size_t i = 0; i < t->n; i++) {
    ROW *r = &t->r[i];
    if (!varies(r, n)) {
      continue;
    }
    out->varying++;
    for (size_t k = 0; k < i && r->cluster < 0; k++) {
      if (t->r[k].cluster >= 0 && together(&t->r[k], r, n)) {
        r->cluster = t->r[k].cluster;
      }
    }
    r->cluster = r->cluster < 0 ? clusters++ : r->cluster;
  }
  out->m = calloc((size_t)clusters + 1, sizeof(*out->m));
  const ROW **rows = calloc(t->n + 1, sizeof(*rows));
  if (!out->m || !rows) {
    free(rows);
    return 0;
  }
  float total = 0.0f;
  for (size_t k = 0; k < n; k++) {
    total += t->weight[k];
  }
  for (int c = 0; c < clusters; c++) {
    size_t count = 0;
    for (size_t i = 0; i < t->n; i++) {
      if (t->r[i].cluster == c) {
        rows[count++] = &t->r[i];
      }
    }
    DAW_LIB_MACRO *m = &out->m[out->n];
    m->targets = calloc(count, sizeof(*m->targets));
    if (!m->targets) {
      free(rows);
      return 0;
    }
    m->n_targets = count;
    out->n++;
    if (is_pitch(rows[0]->pi)) {
      macro_pitch(m, rows, n, t->weight);
      snprintf(m->name, sizeof m->name, "%s", count > 1 ? "Key" : "Pitch");
    } else {
      macro_plain(m, rows, n, t->weight);
      snprintf(m->name, sizeof m->name, "%s", rows[0]->pi->name);
    }
    m->spread = (size_t)total - m->uses;
    if (total >= SETTLED_USES && m->spread < SETTLED_SPREAD) {
      out->settled += count;
      free(m->targets);
      memset(m, 0, sizeof(*m));
      out->n--;
    }
  }
  free(rows);
  qsort(out->m, out->n, sizeof(*out->m), by_worth);
  /* the same names told apart, the last first: those before unchanged */
  for (size_t i = out->n; i-- > 0;) {
    int same = 1;
    for (size_t k = 0; k < i; k++) {
      same += !strcmp(out->m[k].name, out->m[i].name);
    }
    if (same > 1) {
      char name[32];
      snprintf(name, sizeof name, "%.12s %d", out->m[i].name, same);
      snprintf(out->m[i].name, sizeof out->m[i].name, "%s", name);
    }
  }
  return 1;
}

int daw_library_vary(const DAW_LIB_CANDIDATE *c, DAW_LIB_VARY *out, char *err,
                     size_t errlen) {
  memset(out, 0, sizeof(*out));
  err[0] = '\0';
  float weight[MAX_VARIANTS];
  TABLE t = {.weight = weight};
  int ok = read_variants(c, &t, err, errlen);
  out->params = t.n;
  if (ok && !make_macros(&t, out)) {
    snprintf(err, errlen, "out of memory");
    ok = 0;
  }
  for (size_t i = 0; i < t.n; i++) {
    free(t.r[i].values);
  }
  free(t.r);
  if (!ok) {
    daw_library_vary_free(out);
  }
  return ok;
}

void daw_library_vary_free(DAW_LIB_VARY *v) {
  for (size_t i = 0; i < v->n; i++) {
    free(v->m[i].targets);
  }
  free(v->m);
  memset(v, 0, sizeof(*v));
}

/* --- saved as a preset ---------------------------------------------------- */

/* the devices below the chain or device, depth first, each one's place
 * in the top chain */
typedef struct {
  DAW_DEVICE **d;
  size_t *top;
  size_t n, cap, cap_top;
} LIVE;

static int live_chain(LIVE *l, DAW_CHAIN *c, ptrdiff_t top);

static int live_device(LIVE *l, DAW_DEVICE *d, size_t top) {
  if (!daw_project_grow(&l->d, &l->cap, l->n, sizeof(*l->d)) ||
      !daw_project_grow(&l->top, &l->cap_top, l->n, sizeof(*l->top))) {
    return 0;
  }
  l->d[l->n] = d;
  l->top[l->n++] = top;
  for (size_t i = 0; i < d->n_chains; i++) {
    if (!live_chain(l, d->chains[i], (ptrdiff_t)top)) {
      return 0;
    }
  }
  return 1;
}

static int live_chain(LIVE *l, DAW_CHAIN *c, ptrdiff_t top) {
  for (size_t i = 0; i < c->n_devices; i++) {
    if (!live_device(l, c->devices[i], top < 0 ? i : (size_t)top)) {
      return 0;
    }
  }
  return 1;
}

static int wrappable(const DAW_DEVICE *d) {
  return d->type->role == DAW_ROLE_EFFECT ||
         !strcmp(d->type->id, DAW_EFFECT_RACK);
}

/* chain's devices lo .. hi moved into one rack in their place */
static DAW_DEVICE *wrap_range(DAW_CHAIN *chain, size_t lo, size_t hi) {
  DAW_DEVICE *rack = daw_chain_group(chain, lo);
  if (!rack) {
    return NULL;
  }
  DAW_CHAIN *in = rack->chains[0];
  for (size_t i = lo; i < hi; i++) {
    DAW_DEVICE *d = daw_chain_detach(chain, lo + 1);
    if (!d || !daw_chain_attach(in, in->n_devices, d)) {
      return NULL;
    }
  }
  return rack;
}

/* the effects of chain the macros' targets are on, as one rack; NULL when
 * there are none */
static DAW_DEVICE *wrap(DAW_CHAIN *chain, const DAW_LIB_VARY *v,
                        const LIVE *l) {
  size_t lo = chain->n_devices, hi = 0;
  for (size_t m = 0; m < v->n && m < DAW_MACROS; m++) {
    for (size_t t = 0; t < v->m[m].n_targets; t++) {
      const uint32_t slot = v->m[m].targets[t].slot;
      if (slot < l->n && wrappable(chain->devices[l->top[slot]])) {
        lo = l->top[slot] < lo ? l->top[slot] : lo;
        hi = l->top[slot] > hi ? l->top[slot] : hi;
      }
    }
  }
  if (lo == chain->n_devices) {
    return NULL;
  }
  /* no instrument or MIDI effect inside it */
  for (size_t i = hi; i > lo; i--) {
    if (!wrappable(chain->devices[i - 1])) {
      lo = i;
      break;
    }
  }
  return wrap_range(chain, lo, hi);
}

static int macro_free(const DAW_DEVICE *rack, uint32_t k) {
  for (size_t i = 0; i < rack->n_maps; i++) {
    if (rack->maps[i].macro == k) {
      return 0;
    }
  }
  return 1;
}

/* v's values and macros onto the devices; what didn't fit a line in warn */
static void apply(DAW_PROJECT *q, DAW_DEVICE *rack, const DAW_LIB_VARY *v,
                  const LIVE *l, char *warn, size_t warnlen) {
  size_t left = 0;
  uint32_t k = 0;
  for (size_t i = 0; i < v->n; i++) {
    const DAW_LIB_MACRO *m = &v->m[i];
    while (rack && k < DAW_MACROS && !macro_free(rack, k)) {
      k++;
    }
    const int room = rack && k < DAW_MACROS;
    int mapped = 0;
    for (size_t t = 0; t < m->n_targets; t++) {
      const DAW_LIB_TARGET *g = &m->targets[t];
      if (g->slot >= l->n) {
        continue;
      }
      DAW_DEVICE *d = l->d[g->slot];
      d->params[g->param] = g->value;
      if (!room || daw_macro_of(q, d->id, g->param, NULL)) {
        continue;
      }
      DAW_MACRO_MAP *map = daw_macro_map(q, rack, k, d, g->param);
      if (!map) {
        continue; /* not inside the rack: stays at its value */
      }
      map->min = g->min;
      map->max = g->max;
      if (!mapped++) {
        const DAW_PARAM_INFO *pi = &d->type->params[g->param];
        const double a = daw_param_to_norm(pi, g->min),
                     b = daw_param_to_norm(pi, g->max),
                     at = daw_param_to_norm(pi, g->value);
        rack->params[DAW_RACK_MACRO(k)] =
            b != a ? (float)((at - a) / (b - a) * 127.0) : 0.0f;
      }
    }
    if (mapped) {
      snprintf(rack->macro_name[k], sizeof rack->macro_name[k], "%.15s",
               m->name);
      rack->macro_notes |= m->pitch ? (uint8_t)(1u << k) : 0;
      k++;
    } else {
      left++;
    }
  }
  if (left && warnlen) {
    const size_t used = strlen(warn);
    snprintf(warn + used, warnlen - used,
             "%zu varying part%s left at the common value: no macro for it\n",
             left, left == 1 ? "" : "s");
  }
}

int daw_library_save(const DAW_LIB_CANDIDATE *c, const DAW_LIB_VARY *v,
                     const char *dir, const char *name, char *path, size_t cap,
                     char *err, size_t errlen, char *warn, size_t warnlen) {
  if (warnlen) {
    warn[0] = '\0';
  }
  const DAW_LIB_USE *use = &c->uses[0];
  int track;
  size_t at[LIB_AT];
  const int depth = daw_project_at(use->at, &track, at, LIB_AT);
  DAW_PROJECT *q = daw_project_new(SCRATCH_RATE);
  if (!q || depth < 0) {
    snprintf(err, errlen, "%s", q ? "not where it was" : "out of memory");
    daw_project_free(q);
    return 0;
  }
  int ok = 0;
  LIVE l = {0};
  char ignored[2048];
  if (c->kind == DAW_LIB_RUN) {
    DAW_TRACK **added = NULL;
    const size_t which = (size_t)track;
    const int n =
        daw_project_import_sound(q, use->dir, &which, 1, SCRATCH_HEAD, &added,
                                 err, errlen, ignored, sizeof ignored);
    DAW_CHAIN *chain = n > 0 ? &added[0]->chain : NULL;
    const size_t first = at[depth - 1], len = (size_t)use->run;
    if (chain && first + len <= chain->n_devices) {
      for (size_t i = 0; i < len; i++) {
        ok = live_device(&l, chain->devices[first + i], first);
        if (!ok) {
          break;
        }
      }
      DAW_DEVICE *rack = ok ? wrap_range(chain, first, first + len - 1) : NULL;
      ok = rack != NULL;
      if (ok) {
        apply(q, rack, v, &l, warn, warnlen);
        ok = daw_preset_save(rack, dir, name, path, cap, err, errlen);
      }
    } else if (n > 0) {
      snprintf(err, errlen, "not where it was");
    }
    free(added);
  } else if (c->kind == DAW_LIB_TRACK) {
    DAW_TRACK **added = NULL;
    const size_t which = (size_t)track;
    const int n =
        daw_project_import_sound(q, use->dir, &which, 1, SCRATCH_HEAD, &added,
                                 err, errlen, ignored, sizeof ignored);
    if (n > 0) {
      DAW_CHAIN *chain = &added[0]->chain;
      ok = live_chain(&l, chain, -1);
      DAW_DEVICE *rack = ok && v->n ? wrap(chain, v, &l) : NULL;
      if (ok) {
        apply(q, rack, v, &l, warn, warnlen);
      }
      const size_t top = (size_t)daw_track_index(q, added[0]);
      ok = ok &&
           daw_track_preset_save(q, &top, 1, dir, name, path, cap, err, errlen);
    }
    free(added);
  } else {
    DAW_TRACK *t = daw_track_add(q, "scratch", DAW_TRACK_MIDI, -1);
    DAW_DEVICE *d = t ? daw_project_import_device(
                            q, use->dir, track, at, (size_t)depth, &t->chain, 0,
                            SCRATCH_HEAD, err, errlen, ignored, sizeof ignored)
                      : NULL;
    if (d) {
      ok = live_device(&l, d, 0);
      DAW_DEVICE *rack = d->n_chains ? d : NULL;
      if (ok && !rack && v->n) {
        rack = wrap(&t->chain, v, &l);
      }
      if (ok) {
        apply(q, rack, v, &l, warn, warnlen);
        DAW_DEVICE *top = t->chain.devices[0];
        ok = daw_preset_save(top, dir, name, path, cap, err, errlen);
      }
    }
  }
  free(l.d);
  free(l.top);
  daw_project_free(q);
  return ok;
}
