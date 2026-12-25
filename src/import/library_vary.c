#define _POSIX_C_SOURCE 200809L

/* The library, l4: what differs between a candidate's variants, the
 * parameters that move together gathered into macros, and a candidate
 * saved as a preset with them (notes/daw-library.md). */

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

static int slot_chain(SLOTS *slots, const CTUI_JSON *chain);

static int slot_device(SLOTS *slots, const CTUI_JSON *value) {
  if (!daw_project_grow(&slots->v, &slots->cap, slots->n, sizeof(*slots->v))) {
    return 0;
  }

  slots->v[slots->n++] = value;
  const CTUI_JSON *chains = ctui_json_get(value, "chains");

  for (int i = 0;
       chains && chains->type == CTUI_JSON_ARRAY && i < chains->count; i++) {
    if (!slot_chain(slots, &chains->items[i])) {
      return 0;
    }
  }

  return 1;
}

static int slot_chain(SLOTS *slots, const CTUI_JSON *chain) {
  const CTUI_JSON *devices = ctui_json_get(chain, "devices");
  for (int i = 0;
       devices && devices->type == CTUI_JSON_ARRAY && i < devices->count; i++) {
    if (!slot_device(slots, &devices->items[i])) {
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

  const CTUI_JSON *tracks = ctui_json_get(root, "tracks");
  const CTUI_JSON *item =
      track < 0 ? ctui_json_get(root, "master")
      : tracks && tracks->type == CTUI_JSON_ARRAY && track < tracks->count
          ? ctui_json_get(&tracks->items[track], "chain")
          : NULL;

  for (int i = 0; item && i < depth; i++) {
    const CTUI_JSON *a = ctui_json_get(item, i % 2 ? "chains" : "devices");
    item = a && a->type == CTUI_JSON_ARRAY && path[i] < (size_t)a->count
               ? &a->items[path[i]]
               : NULL;
    *array = a;
    *index = path[i];
  }

  *is_chain = depth % 2 == 0;
  return item;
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

static int movable(const DAW_PARAM_INFO *info) {
  return (info->flags & DAW_PARAM_AUTOMATE) &&
         !(info->flags &
           (DAW_PARAM_HIDDEN | DAW_PARAM_EDITOR | DAW_PARAM_REBUILD));
}

static float value_of(const CTUI_JSON *device, const DAW_PARAM_INFO *info) {
  char id[16];
  snprintf(id, sizeof id, "%u", info->id);
  const CTUI_JSON *value = ctui_json_get(ctui_json_get(device, "params"), id);

  return value ? daw_reader_float(value, info->def) : info->def;
}

/* the first variant's slots as the table's rows; 0 out of memory */
static int table_rows(TABLE *table, const SLOTS *slots) {
  for (size_t i = 0; i < slots->n; i++) {
    const DAW_DEVICE_TYPE *type =
        daw_device_type(ctui_json_str(ctui_json_get(slots->v[i], "type"), ""));
    for (uint32_t param = 0; type && !type->plugin && param < type->n_params;
         param++) {
      if (!movable(&type->params[param])) {
        continue;
      }

      if (!daw_project_grow(&table->r, &table->cap, table->n,
                            sizeof(*table->r))) {
        return 0;
      }

      float *values = calloc(MAX_VARIANTS, sizeof(*values));
      if (!values) {
        return 0;
      }

      table->r[table->n++] =
          (ROW){(uint32_t)i, param, &type->params[param], values, -1};
    }
  }

  return 1;
}

/* variant `idx`'s values into the table: 0 when its shape isn't the rows' */
static void table_fill(TABLE *table, const SLOTS *slots, size_t idx) {
  for (size_t i = 0; i < table->n; i++) {
    ROW *row = &table->r[i];
    row->values[idx] = row->slot < slots->n
                           ? value_of(slots->v[row->slot], row->pi)
                           : row->pi->def;
  }
}

static int read_variants(const DAW_LIB_CANDIDATE *candidate, TABLE *table,
                         char *err, size_t errlen) {
  uint64_t seen[MAX_VARIANTS];
  size_t count = 0;

  for (size_t u = 0; u < candidate->n_uses && count < MAX_VARIANTS; u++) {
    const DAW_LIB_USE *use = &candidate->uses[u];
    size_t idx = 0;

    while (idx < count && seen[idx] != use->exact) {
      idx++;
    }

    if (idx < count) {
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
    const CTUI_JSON *value = node_at(root, use->at, &chain, &array, &index);
    SLOTS slots = {0};
    int ok = value &&
             (chain ? slot_chain(&slots, value) : slot_device(&slots, value));

    for (int i = 1; ok && i < use->run; i++) {
      /* a run: the next ones (none: it changed since the scan) */
      ok = array && index + (size_t)i < (size_t)array->count &&
           slot_device(&slots, &array->items[index + (size_t)i]);
    }

    if (ok && !count) {
      ok = table_rows(table, &slots);
      if (!ok) {
        snprintf(err, errlen, "out of memory");
      }
    }

    if (ok) {
      table_fill(table, &slots, count);
      seen[count] = use->exact;
      table->weight[count] = (float)use->same;
      count++;
    }

    free(slots.v);
    ctui_json_free(root);

    if (!ok && !count && err[0]) {
      return 0;
    }
  }

  table->n_variants = count;
  if (!count) {
    snprintf(err, errlen, "none of its projects reads any more");
  }

  return count > 0;
}

/* --- moving together ------------------------------------------------------ */

static int is_pitch(const DAW_PARAM_INFO *info) {
  return info->scale == DAW_SCALE_LOG && !strcmp(info->unit, "Hz");
}

static int varies(const ROW *row, size_t count) {
  float lo = row->values[0];
  float hi = lo;

  for (size_t i = 1; i < count; i++) {
    lo = row->values[i] < lo ? row->values[i] : lo;
    hi = row->values[i] > hi ? row->values[i] : hi;
  }

  return hi - lo > SAME_VALUE * (row->pi->max - row->pi->min);
}

/* a value's distance to b on a circle of 1 */
static double circle(double a, double b) {
  const double d = fabs(a - b);
  return fmin(fmod(d, 1.0), 1.0 - fmod(d, 1.0));
}

/* whether two rows' pitches keep their distance, octaves aside */
static int same_key(const ROW *a, const ROW *b, size_t count) {
  double first = 0.0;
  for (size_t i = 0; i < count; i++) {
    if (a->values[i] <= 0.0f || b->values[i] <= 0.0f) {
      return 0;
    }

    const double d = log2((double)a->values[i] / b->values[i]);
    if (!i) {
      first = d;
    }

    else if (circle(d, first) > PITCH_DRIFT) {
      return 0;
    }
  }

  return 1;
}

static int same_values(const ROW *a, const ROW *b, size_t count) {
  for (size_t i = 0; i < count; i++) {
    const double span = fabs(a->pi->max - a->pi->min) + 1e-9;
    if (fabs((double)a->values[i] - b->values[i]) > SAME_VALUE * span) {
      return 0;
    }
  }

  return 1;
}

/* two variants always "keep their distance": only three or more tell */
static int together(const ROW *a, const ROW *b, size_t count) {
  if (is_pitch(a->pi) && is_pitch(b->pi)) {
    return count >= 3 ? same_key(a, b, count) : same_values(a, b, count);
  }

  return same_values(a, b, count);
}

/* the value most uses have (by weight) of a row */
static float mode_of(const float *values, const float *w, size_t count,
                     size_t *most) {
  float best = 0.0f;
  float top = -1.0f;

  for (size_t i = 0; i < count; i++) {
    float sum = 0.0f;
    for (size_t k = 0; k < count; k++) {
      sum += values[k] == values[i] ? w[k] : 0.0f;
    }

    if (sum > top) {
      top = sum;
      best = values[i];
    }
  }

  *most = (size_t)top;
  return best;
}

static int note_of(double hz) {
  return (int)lround(69.0 + 12.0 * log2(hz / 440.0));
}

static double hz_of(int note) { return 440.0 * pow(2.0, (note - 69) / 12.0); }

static void macro_plain(DAW_LIB_MACRO *lib_macro, const ROW *const *rows,
                        size_t count, const float *w) {
  for (size_t i = 0; i < lib_macro->n_targets; i++) {
    const ROW *row = rows[i];
    float lo = row->values[0];
    float hi = lo;

    for (size_t k = 1; k < count; k++) {
      lo = row->values[k] < lo ? row->values[k] : lo;
      hi = row->values[k] > hi ? row->values[k] : hi;
    }

    size_t most;
    const float value = mode_of(row->values, w, count, &most);

    lib_macro->targets[i] =
        (DAW_LIB_TARGET){row->slot, row->param, lo, hi, value};
    lib_macro->uses = most > lib_macro->uses ? most : lib_macro->uses;
  }
}

/* notes: the first target's, at least an octave of them; the others a
 * whole number of semitones from it, the distance most uses have */
static void macro_pitch(DAW_LIB_MACRO *lib_macro, const ROW *const *rows,
                        size_t total, const float *w) {
  float notes[MAX_VARIANTS] = {0};
  int lo = 127;
  int hi = 0;

  for (size_t k = 0; k < total; k++) {
    const int note = note_of(rows[0]->values[k]);
    notes[k] = (float)note;
    lo = note < lo ? note : lo;
    hi = note > hi ? note : hi;
  }

  hi = hi - lo < 12 ? lo + 12 : hi;
  size_t most;
  const int common = (int)mode_of(notes, w, total, &most);

  lib_macro->pitch = 1;
  lib_macro->semitones = hi - lo;
  lib_macro->uses = most;

  for (size_t i = 0; i < lib_macro->n_targets; i++) {
    float off[MAX_VARIANTS] = {0};
    for (size_t k = 0; k < total; k++) {
      off[k] = roundf(12.0f * log2f(rows[i]->values[k] / rows[0]->values[k]));
    }

    size_t count;
    const int octaves = (int)mode_of(off, w, total, &count);
    const DAW_PARAM_INFO *info = rows[i]->pi;

    lib_macro->targets[i] =
        (DAW_LIB_TARGET){rows[i]->slot, rows[i]->param,
                         daw_param_clamp(info, (float)hz_of(lo + octaves)),
                         daw_param_clamp(info, (float)hz_of(hi + octaves)),
                         daw_param_clamp(info, (float)hz_of(common + octaves))};
  }
}

/* what best earns a macro: pitches that move together (a key), others
 * that do, then what differs the most */
static int by_worth(const void *a, const void *b) {
  const DAW_LIB_MACRO *x = a;
  const DAW_LIB_MACRO *y = b;
  const int kx = x->pitch && x->n_targets > 1;
  const int ky = y->pitch && y->n_targets > 1;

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

static int make_macros(const TABLE *table, DAW_LIB_VARY *out) {
  const size_t n_variants = table->n_variants;
  int clusters = 0;

  for (size_t i = 0; i < table->n; i++) {
    ROW *row = &table->r[i];
    if (!varies(row, n_variants)) {
      continue;
    }

    out->varying++;
    for (size_t k = 0; k < i && row->cluster < 0; k++) {
      if (table->r[k].cluster >= 0 && together(&table->r[k], row, n_variants)) {
        row->cluster = table->r[k].cluster;
      }
    }

    row->cluster = row->cluster < 0 ? clusters++ : row->cluster;
  }

  out->m = calloc((size_t)clusters + 1, sizeof(*out->m));
  const ROW **rows = calloc(table->n + 1, sizeof(*rows));

  if (!out->m || !rows) {
    free(rows);
    return 0;
  }

  float total = 0.0f;
  for (size_t k = 0; k < n_variants; k++) {
    total += table->weight[k];
  }

  for (int c = 0; c < clusters; c++) {
    size_t count = 0;
    for (size_t i = 0; i < table->n; i++) {
      if (table->r[i].cluster == c) {
        rows[count++] = &table->r[i];
      }
    }

    DAW_LIB_MACRO *lib_macro = &out->m[out->n];
    lib_macro->targets = calloc(count, sizeof(*lib_macro->targets));

    if (!lib_macro->targets) {
      free(rows);
      return 0;
    }

    lib_macro->n_targets = count;
    out->n++;

    if (is_pitch(rows[0]->pi)) {
      macro_pitch(lib_macro, rows, n_variants, table->weight);
      snprintf(lib_macro->name, sizeof lib_macro->name, "%s",
               count > 1 ? "Key" : "Pitch");
    }

    else {
      macro_plain(lib_macro, rows, n_variants, table->weight);
      snprintf(lib_macro->name, sizeof lib_macro->name, "%s",
               rows[0]->pi->name);
    }

    lib_macro->spread = (size_t)total - lib_macro->uses;
    if (total >= SETTLED_USES && lib_macro->spread < SETTLED_SPREAD) {
      out->settled += count;
      free(lib_macro->targets);
      memset(lib_macro, 0, sizeof(*lib_macro));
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

int daw_library_vary(const DAW_LIB_CANDIDATE *candidate, DAW_LIB_VARY *out,
                     char *err, size_t errlen) {
  memset(out, 0, sizeof(*out));
  err[0] = '\0';
  float weight[MAX_VARIANTS];
  TABLE table = {.weight = weight};
  int ok = read_variants(candidate, &table, err, errlen);

  out->params = table.n;
  if (ok && !make_macros(&table, out)) {
    snprintf(err, errlen, "out of memory");
    ok = 0;
  }

  for (size_t i = 0; i < table.n; i++) {
    free(table.r[i].values);
  }

  free(table.r);
  if (!ok) {
    daw_library_vary_free(out);
  }

  return ok;
}

void daw_library_vary_free(DAW_LIB_VARY *vary) {
  for (size_t i = 0; i < vary->n; i++) {
    free(vary->m[i].targets);
  }

  free(vary->m);
  memset(vary, 0, sizeof(*vary));
}

/* --- saved as a preset ---------------------------------------------------- */

/* the devices below the chain or device, depth first, each one's place
 * in the top chain */
typedef struct {
  DAW_DEVICE **d;
  size_t *top;
  size_t n, cap, cap_top;
} LIVE;

static int live_chain(LIVE *live, DAW_CHAIN *chain, ptrdiff_t top);

static int live_device(LIVE *live, DAW_DEVICE *device, size_t top) {
  if (!daw_project_grow(&live->d, &live->cap, live->n, sizeof(*live->d)) ||
      !daw_project_grow(&live->top, &live->cap_top, live->n,
                        sizeof(*live->top))) {
    return 0;
  }

  live->d[live->n] = device;
  live->top[live->n++] = top;

  for (size_t i = 0; i < device->n_chains; i++) {
    if (!live_chain(live, device->chains[i], (ptrdiff_t)top)) {
      return 0;
    }
  }

  return 1;
}

static int live_chain(LIVE *live, DAW_CHAIN *chain, ptrdiff_t top) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    if (!live_device(live, chain->devices[i], top < 0 ? i : (size_t)top)) {
      return 0;
    }
  }

  return 1;
}

static int wrappable(const DAW_DEVICE *device) {
  return device->type->role == DAW_ROLE_EFFECT ||
         !strcmp(device->type->id, DAW_EFFECT_RACK);
}

/* chain's devices lo .. hi moved into one rack in their place */
static DAW_DEVICE *wrap_range(DAW_CHAIN *chain, size_t lo, size_t hi) {
  DAW_DEVICE *rack = daw_chain_group(chain, lo);
  if (!rack) {
    return NULL;
  }

  DAW_CHAIN *in = rack->chains[0];
  for (size_t i = lo; i < hi; i++) {
    DAW_DEVICE *device = daw_chain_detach(chain, lo + 1);
    if (!device || !daw_chain_attach(in, in->n_devices, device)) {
      return NULL;
    }
  }

  return rack;
}

/* the effects of chain the macros' targets are on, as one rack; NULL when
 * there are none */
static DAW_DEVICE *wrap(DAW_CHAIN *chain, const DAW_LIB_VARY *vary,
                        const LIVE *live) {
  size_t lo = chain->n_devices;
  size_t hi = 0;

  for (size_t count = 0; count < vary->n && count < DAW_MACROS; count++) {
    for (size_t target_at = 0; target_at < vary->m[count].n_targets;
         target_at++) {
      const uint32_t slot = vary->m[count].targets[target_at].slot;
      if (slot < live->n && wrappable(chain->devices[live->top[slot]])) {
        lo = live->top[slot] < lo ? live->top[slot] : lo;
        hi = live->top[slot] > hi ? live->top[slot] : hi;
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

static int macro_free(const DAW_DEVICE *rack, uint32_t idx) {
  for (size_t i = 0; i < rack->n_maps; i++) {
    if (rack->maps[i].macro == idx) {
      return 0;
    }
  }

  return 1;
}

/* `vary`'s values and macros onto the devices; what didn't fit a line in warn
 * */
static void apply(DAW_PROJECT *other, DAW_DEVICE *rack,
                  const DAW_LIB_VARY *vary, const LIVE *live, char *warn,
                  size_t warnlen) {
  size_t left = 0;
  uint32_t idx = 0;

  for (size_t i = 0; i < vary->n; i++) {
    const DAW_LIB_MACRO *lib_macro = &vary->m[i];
    while (rack && idx < DAW_MACROS && !macro_free(rack, idx)) {
      idx++;
    }

    const int room = rack && idx < DAW_MACROS;
    int mapped = 0;

    for (size_t target_at = 0; target_at < lib_macro->n_targets; target_at++) {
      const DAW_LIB_TARGET *lib_target = &lib_macro->targets[target_at];
      if (lib_target->slot >= live->n) {
        continue;
      }

      DAW_DEVICE *device = live->d[lib_target->slot];
      device->params[lib_target->param] = lib_target->value;

      if (!room || daw_macro_of(other, device->id, lib_target->param, NULL)) {
        continue;
      }

      DAW_MACRO_MAP *other_mapped =
          daw_macro_map(other, rack, idx, device, lib_target->param);
      if (!other_mapped) {
        continue; /* not inside the rack: stays at its value */
      }

      other_mapped->min = lib_target->min;
      other_mapped->max = lib_target->max;

      if (!mapped++) {
        const DAW_PARAM_INFO *info = &device->type->params[lib_target->param];
        const double a = daw_param_to_norm(info, lib_target->min);
        const double b = daw_param_to_norm(info, lib_target->max);
        const double at = daw_param_to_norm(info, lib_target->value);

        rack->params[DAW_RACK_MACRO(idx)] =
            b != a ? (float)((at - a) / (b - a) * 127.0) : 0.0f;
      }
    }

    if (mapped) {
      snprintf(rack->macro_name[idx], sizeof rack->macro_name[idx], "%.15s",
               lib_macro->name);
      rack->macro_notes |= lib_macro->pitch ? (uint8_t)(1u << idx) : 0;
      idx++;
    }

    else {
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

int daw_library_save(const DAW_LIB_CANDIDATE *candidate,
                     const DAW_LIB_VARY *vary, const char *dir,
                     const char *name, char *path, size_t cap, char *err,
                     size_t errlen, char *warn, size_t warnlen) {
  if (warnlen) {
    warn[0] = '\0';
  }

  const DAW_LIB_USE *use = &candidate->uses[0];
  int track;
  size_t at[LIB_AT];
  const int depth = daw_project_at(use->at, &track, at, LIB_AT);
  DAW_PROJECT *other = daw_project_new(SCRATCH_RATE);

  if (!other || depth < 0) {
    snprintf(err, errlen, "%s", other ? "not where it was" : "out of memory");
    daw_project_free(other);
    return 0;
  }

  int ok = 0;
  LIVE live = {0};
  char ignored[2048];

  if (candidate->kind == DAW_LIB_RUN) {
    DAW_TRACK **added = NULL;
    const size_t which = (size_t)track;
    const int count =
        daw_project_import_sound(other, use->dir, &which, 1, SCRATCH_HEAD,
                                 &added, err, errlen, ignored, sizeof ignored);
    DAW_CHAIN *chain = count > 0 ? &added[0]->chain : NULL;
    const size_t first = at[depth - 1];
    const size_t len = (size_t)use->run;

    if (chain && first + len <= chain->n_devices) {
      for (size_t i = 0; i < len; i++) {
        ok = live_device(&live, chain->devices[first + i], first);
        if (!ok) {
          break;
        }
      }

      DAW_DEVICE *rack = ok ? wrap_range(chain, first, first + len - 1) : NULL;
      ok = rack != NULL;

      if (ok) {
        apply(other, rack, vary, &live, warn, warnlen);
        ok = daw_preset_save(rack, dir, name, path, cap, err, errlen);
      }
    }

    else if (count > 0) {
      snprintf(err, errlen, "not where it was");
    }

    free(added);
  }

  else if (candidate->kind == DAW_LIB_TRACK) {
    DAW_TRACK **added = NULL;
    const size_t which = (size_t)track;
    const int count =
        daw_project_import_sound(other, use->dir, &which, 1, SCRATCH_HEAD,
                                 &added, err, errlen, ignored, sizeof ignored);

    if (count > 0) {
      DAW_CHAIN *chain = &added[0]->chain;
      ok = live_chain(&live, chain, -1);
      DAW_DEVICE *rack = ok && vary->n ? wrap(chain, vary, &live) : NULL;

      if (ok) {
        apply(other, rack, vary, &live, warn, warnlen);
      }

      const size_t top = (size_t)daw_track_index(other, added[0]);
      ok = ok && daw_track_preset_save(other, &top, 1, dir, name, path, cap,
                                       err, errlen);
    }

    free(added);
  }

  else {
    DAW_TRACK *scratch_track =
        daw_track_add(other, "scratch", DAW_TRACK_MIDI, -1);
    DAW_DEVICE *device = scratch_track
                             ? daw_project_import_device(
                                   other, use->dir, track, at, (size_t)depth,
                                   &scratch_track->chain, 0, SCRATCH_HEAD, err,
                                   errlen, ignored, sizeof ignored)
                             : NULL;

    if (device) {
      ok = live_device(&live, device, 0);
      DAW_DEVICE *rack = device->n_chains ? device : NULL;

      if (ok && !rack && vary->n) {
        rack = wrap(&scratch_track->chain, vary, &live);
      }

      if (ok) {
        apply(other, rack, vary, &live, warn, warnlen);
        DAW_DEVICE *top = scratch_track->chain.devices[0];

        ok = daw_preset_save(top, dir, name, path, cap, err, errlen);
      }
    }
  }

  free(live.d);
  free(live.top);
  daw_project_free(other);

  return ok;
}
