#include "edit.h"

#include <stdlib.h>
#include <string.h>

#include "undo.h"

/* The history is ctui's undo engine (vendor/ctui/src/undo/, libc only):
 * the data steps are its own; the structure steps (an object put in or
 * taken out, a device grouped) are its custom steps, run by the attach /
 * detach calls below. */

struct DAW_HISTORY {
  CTUI_UNDO *u;
  DAW_PROJECT *p;
};

/* --- structure: an object put in or taken out -------------------------- */

typedef enum {
  PLACE_DEVICE,
  PLACE_CHAIN,
  PLACE_RETURN, /* a rack's return chain (d5b) */
  PLACE_TRACK,
  PLACE_CLIP,
  PLACE_TAKE,
} PLACE_KIND;

/* obj put in (1) or taken out (0) of owner (a chain, a rack, the project,
 * a track) at at. Nothing taken out is freed while a command can bring it
 * back: an undo puts the same object back (its id, so the engine keeps
 * its instance), and its pointer stays valid for the steps after it. */
typedef struct {
  PLACE_KIND kind;
  int insert;
  void *owner;
  size_t at;
  void *obj;
} PLACE;

static void free_obj(PLACE_KIND kind, void *obj) {
  switch (kind) {
  case PLACE_DEVICE:
    daw_device_free(obj);
    break;
  case PLACE_CHAIN:
  case PLACE_RETURN:
    daw_chain_free(obj);
    break;
  case PLACE_TRACK:
  case PLACE_TAKE:
    daw_track_free(obj);
    break;
  case PLACE_CLIP:
    daw_clip_free(obj);
    break;
  }
}

static int put(PLACE *s) {
  switch (s->kind) {
  case PLACE_DEVICE:
    return daw_chain_attach(s->owner, s->at, s->obj);
  case PLACE_CHAIN:
    return daw_rack_attach_chain(s->owner, s->at, s->obj);
  case PLACE_RETURN:
    return daw_rack_attach_return(s->owner, s->at, s->obj);
  case PLACE_TRACK:
    return daw_track_attach(s->owner, s->at, s->obj);
  case PLACE_CLIP:
    return daw_clip_attach(s->owner, s->at, s->obj);
  case PLACE_TAKE:
    return daw_take_attach(s->owner, s->at, s->obj);
  }
  return 0;
}

static int take(PLACE *s) {
  void *got = NULL;
  switch (s->kind) {
  case PLACE_DEVICE:
    got = daw_chain_detach(s->owner, s->at);
    break;
  case PLACE_CHAIN:
    got = daw_rack_detach_chain(s->owner, s->at);
    break;
  case PLACE_RETURN:
    got = daw_rack_detach_return(s->owner, s->at);
    break;
  case PLACE_TRACK:
    got = daw_track_detach(s->owner, s->at);
    break;
  case PLACE_CLIP:
    got = daw_clip_detach(s->owner, s->at);
    break;
  case PLACE_TAKE:
    got = daw_take_detach(s->owner, s->at);
    break;
  }
  return got == s->obj;
}

static int place_run(void *data, int forward) {
  PLACE *s = data;
  return (forward == s->insert ? put(s) : take(s)) ? 0 : -1;
}

/* what's out of the model is the step's alone, and goes with it */
static void place_drop(void *data, int applied) {
  PLACE *s = data;
  if (applied != s->insert) {
    free_obj(s->kind, s->obj);
  }
}

static const CTUI_UNDO_OPS place_ops = {place_run, place_drop};

static int structure(DAW_HISTORY *h, PLACE_KIND kind, int insert, void *owner,
                     size_t at, void *obj) {
  PLACE s = {kind, insert, owner, at, obj};
  return obj && ctui_undo_custom(h->u, &place_ops, &s, sizeof s) == 0;
}

/* --- structure: a device grouped into a rack --------------------------- */

typedef struct {
  DAW_CHAIN *c;
  size_t at;
  DAW_DEVICE *rack, *inner;
} GROUP;

static int group_run(void *data, int forward) {
  GROUP *s = data;
  DAW_CHAIN *in = s->rack->chains[0];
  if (forward) {
    in->devices[0] = s->inner;
    in->n_devices = 1;
    s->c->devices[s->at] = s->rack;
  } else {
    s->c->devices[s->at] = s->inner;
    in->n_devices = 0;
  }
  return 0;
}

static void group_drop(void *data, int applied) {
  GROUP *s = data;
  if (!applied) {
    daw_device_free(s->rack); /* the rack, emptied when undone */
  }
}

static const CTUI_UNDO_OPS group_ops = {group_run, group_drop};

/* --- the history -------------------------------------------------------- */

DAW_HISTORY *daw_history_new(DAW_PROJECT *p, size_t limit) {
  DAW_HISTORY *h = calloc(1, sizeof(*h));
  if (h && !(h->u = ctui_undo_new(limit))) {
    free(h);
    return NULL;
  }
  if (h) {
    h->p = p;
  }
  return h;
}

void daw_history_free(DAW_HISTORY *h) {
  if (!h) {
    return;
  }
  ctui_undo_free(h->u);
  free(h);
}

void daw_edit_begin(DAW_HISTORY *h, const char *label, uint64_t merge) {
  ctui_undo_begin(h->u, label, merge);
}

int daw_edit_end(DAW_HISTORY *h) { return ctui_undo_end(h->u); }

void daw_edit_cancel(DAW_HISTORY *h) { ctui_undo_cancel(h->u); }

/* --- data --------------------------------------------------------------- */

void daw_edit_touch(DAW_HISTORY *h, void *addr, size_t size) {
  ctui_undo_touch(h->u, addr, size);
}

void daw_edit_touch_params(DAW_HISTORY *h, DAW_DEVICE *d) {
  daw_edit_touch(h, d->params, d->type->n_params * sizeof(*d->params));
  for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
    const DAW_CHAIN *c = daw_rack_inner(d, k);
    for (size_t i = 0; i < c->n_devices; i++) {
      daw_edit_touch_params(h, c->devices[i]);
    }
  }
}

void daw_edit_touch_array(DAW_HISTORY *h, void *items, size_t *n, size_t *cap,
                          size_t elem) {
  ctui_undo_touch_array(h->u, items, n, cap, elem);
}

static void touch_racks(DAW_HISTORY *h, DAW_CHAIN *c) {
  for (size_t i = 0; i < c->n_devices; i++) {
    DAW_DEVICE *d = c->devices[i];
    if (d->type->role == DAW_ROLE_RACK) {
      daw_edit_touch_array(h, &d->maps, &d->n_maps, &d->cap_maps,
                           sizeof(*d->maps));
      daw_edit_touch_array(h, &d->routes, &d->n_routes, &d->cap_routes,
                           sizeof(*d->routes));
    }
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      touch_racks(h, daw_rack_inner(d, k));
    }
  }
}

void daw_edit_touch_mappings(DAW_HISTORY *h) {
  DAW_PROJECT *p = h->p;
  for (size_t i = 0; i < p->n_tracks; i++) {
    touch_racks(h, &p->tracks[i]->chain);
  }
  touch_racks(h, &p->master);
  daw_edit_touch_array(h, &p->learn, &p->n_learn, &p->cap_learn,
                       sizeof(*p->learn));
}

int daw_edit_name(DAW_HISTORY *h, char **field, const char *s) {
  return ctui_undo_string(h->u, field, s) == 0;
}

/* --- structure ---------------------------------------------------------- */

/* which part of a chain a device belongs to */
static int chain_part(const DAW_DEVICE *d) {
  const DAW_ROLE r = d->type->role;
  if (daw_type_midi(d->type)) {
    return 0;
  }
  return r == DAW_ROLE_INSTRUMENT ||
                 (r == DAW_ROLE_RACK && strcmp(d->type->id, DAW_EFFECT_RACK))
             ? 1
             : 2;
}

void daw_edit_device_range(const DAW_CHAIN *c, size_t at, size_t *lo,
                           size_t *hi) {
  *lo = *hi = at;
  if (at >= c->n_devices) {
    return;
  }
  const int part = chain_part(c->devices[at]);
  while (*lo > 0 && chain_part(c->devices[*lo - 1]) == part) {
    --*lo;
  }
  while (*hi + 1 < c->n_devices && chain_part(c->devices[*hi + 1]) == part) {
    ++*hi;
  }
}

int daw_edit_device_move(DAW_HISTORY *h, DAW_CHAIN *c, size_t from, size_t to) {
  if (from >= c->n_devices || to >= c->n_devices || from == to) {
    return 0;
  }
  DAW_DEVICE *d = c->devices[from];
  size_t lo, hi;
  daw_edit_device_range(c, from, &lo, &hi);
  if (to < lo || to > hi) {
    return 0;
  }
  daw_edit_touch_array(h, &c->devices, &c->n_devices, NULL, sizeof *c->devices);
  if (from < to) {
    memmove(&c->devices[from], &c->devices[from + 1],
            (to - from) * sizeof *c->devices);
  } else {
    memmove(&c->devices[to + 1], &c->devices[to],
            (from - to) * sizeof *c->devices);
  }
  c->devices[to] = d;
  return 1;
}

int daw_edit_inserted(DAW_HISTORY *h, DAW_CHAIN *c, size_t at) {
  if (at >= c->n_devices) {
    return 0;
  }
  if (!structure(h, PLACE_DEVICE, 1, c, at, c->devices[at])) {
    /* unrecorded, it couldn't be undone: taken back out */
    daw_device_free(daw_chain_detach(c, at));
    return 0;
  }
  return 1;
}

DAW_DEVICE *daw_edit_insert(DAW_HISTORY *h, DAW_CHAIN *c, size_t at,
                            const char *id) {
  DAW_DEVICE *d = daw_chain_insert(c, at, id);
  if (!d) {
    return NULL;
  }
  at = at > c->n_devices - 1 ? c->n_devices - 1 : at;
  return daw_edit_inserted(h, c, at) ? d : NULL;
}

int daw_edit_remove(DAW_HISTORY *h, DAW_CHAIN *c, size_t at) {
  if (at >= c->n_devices || !ctui_undo_busy(h->u)) {
    return 0;
  }
  daw_edit_touch_mappings(h);
  DAW_DEVICE *d = c->devices[at];
  if (!structure(h, PLACE_DEVICE, 0, c, at, d)) {
    return 0;
  }
  daw_chain_detach(c, at);
  daw_project_prune(h->p);
  return 1;
}

DAW_DEVICE *daw_edit_group(DAW_HISTORY *h, DAW_CHAIN *c, size_t at) {
  if (at >= c->n_devices || !ctui_undo_busy(h->u)) {
    return NULL;
  }
  DAW_DEVICE *d = c->devices[at];
  DAW_DEVICE *rack = daw_chain_group(c, at);
  GROUP s = {c, at, rack, d};
  if (!rack || ctui_undo_custom(h->u, &group_ops, &s, sizeof s) < 0) {
    if (rack) { /* back as it was */
      c->devices[at] = d;
      rack->chains[0]->n_devices = 0;
      daw_device_free(rack);
    }
    return NULL;
  }
  return rack;
}

int daw_edit_chain_added(DAW_HISTORY *h, DAW_DEVICE *rack, size_t at) {
  if (at >= rack->n_chains) {
    return 0;
  }
  if (!structure(h, PLACE_CHAIN, 1, rack, at, rack->chains[at])) {
    daw_chain_free(daw_rack_detach_chain(rack, at));
    return 0;
  }
  return 1;
}

int daw_edit_chain_remove(DAW_HISTORY *h, DAW_DEVICE *rack, size_t at) {
  if (at >= rack->n_chains || !ctui_undo_busy(h->u)) {
    return 0;
  }
  DAW_CHAIN *c = rack->chains[at];
  if (!structure(h, PLACE_CHAIN, 0, rack, at, c)) {
    return 0;
  }
  daw_rack_detach_chain(rack, at);
  daw_project_prune(h->p);
  return 1;
}

int daw_edit_return_added(DAW_HISTORY *h, DAW_DEVICE *rack, size_t at) {
  if (at >= rack->n_returns) {
    return 0;
  }
  if (!structure(h, PLACE_RETURN, 1, rack, at, rack->returns[at])) {
    daw_chain_free(daw_rack_detach_return(rack, at));
    return 0;
  }
  return 1;
}

int daw_edit_return_remove(DAW_HISTORY *h, DAW_DEVICE *rack, size_t at) {
  if (at >= rack->n_returns || !ctui_undo_busy(h->u)) {
    return 0;
  }
  DAW_CHAIN *c = rack->returns[at];
  if (!structure(h, PLACE_RETURN, 0, rack, at, c)) {
    return 0;
  }
  daw_rack_detach_return(rack, at);
  daw_project_prune(h->p);
  return 1;
}

int daw_edit_track_added(DAW_HISTORY *h, size_t at) {
  DAW_PROJECT *p = h->p;
  if (at >= p->n_tracks) {
    return 0;
  }
  if (!structure(h, PLACE_TRACK, 1, p, at, p->tracks[at])) {
    DAW_TRACK *t = daw_track_detach(p, at);
    if (t) {
      daw_track_free(t);
    }
    return 0;
  }
  return 1;
}

int daw_edit_track_remove(DAW_HISTORY *h, size_t at) {
  DAW_PROJECT *p = h->p;
  if (at >= p->n_tracks || !ctui_undo_busy(h->u)) {
    return 0;
  }
  for (size_t i = 0; i < p->n_tracks; i++) {
    if (p->tracks[i]->parent == (int)at) {
      return 0; /* a group with tracks in it */
    }
  }
  daw_edit_touch_mappings(h);
  DAW_TRACK *t = p->tracks[at];
  if (!structure(h, PLACE_TRACK, 0, p, at, t)) {
    return 0;
  }
  daw_track_detach(p, at);
  daw_project_prune(p);
  return 1;
}

int daw_edit_clip_added(DAW_HISTORY *h, DAW_TRACK *t, size_t at) {
  if (at >= t->n_clips) {
    return 0;
  }
  if (!structure(h, PLACE_CLIP, 1, t, at, t->clips[at])) {
    daw_clip_free(daw_clip_detach(t, at));
    return 0;
  }
  return 1;
}

int daw_edit_clip_remove(DAW_HISTORY *h, DAW_TRACK *t, size_t at) {
  if (at >= t->n_clips || !structure(h, PLACE_CLIP, 0, t, at, t->clips[at])) {
    return 0;
  }
  daw_clip_detach(t, at);
  return 1;
}

int daw_edit_take_added(DAW_HISTORY *h, DAW_TRACK *t, size_t at) {
  if (at >= t->n_takes) {
    return 0;
  }
  if (!structure(h, PLACE_TAKE, 1, t, at, t->takes[at])) {
    daw_track_free(daw_take_detach(t, at));
    return 0;
  }
  return 1;
}

int daw_edit_take_remove(DAW_HISTORY *h, DAW_TRACK *t, size_t at) {
  if (at >= t->n_takes || !structure(h, PLACE_TAKE, 0, t, at, t->takes[at])) {
    return 0;
  }
  daw_take_detach(t, at);
  return 1;
}

/* --- undo, redo --------------------------------------------------------- */

const char *daw_history_undo(DAW_HISTORY *h) { return ctui_undo_undo(h->u); }
const char *daw_history_redo(DAW_HISTORY *h) { return ctui_undo_redo(h->u); }

const char *daw_history_next_undo(const DAW_HISTORY *h) {
  return ctui_undo_next_undo(h->u);
}

const char *daw_history_next_redo(const DAW_HISTORY *h) {
  return ctui_undo_next_redo(h->u);
}

size_t daw_history_undos(const DAW_HISTORY *h) { return ctui_undo_undos(h->u); }
size_t daw_history_redos(const DAW_HISTORY *h) { return ctui_undo_redos(h->u); }

void daw_history_saved(DAW_HISTORY *h) { ctui_undo_saved(h->u); }
int daw_history_dirty(const DAW_HISTORY *h) { return ctui_undo_dirty(h->u); }
void daw_history_unsaved(DAW_HISTORY *h) { ctui_undo_unsaved(h->u); }
uint64_t daw_history_serial(const DAW_HISTORY *h) {
  return ctui_undo_serial(h->u);
}
int daw_history_busy(const DAW_HISTORY *h) { return ctui_undo_busy(h->u); }
