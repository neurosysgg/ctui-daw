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

static int put(PLACE *place) {
  switch (place->kind) {
  case PLACE_DEVICE:
    return daw_chain_attach(place->owner, place->at, place->obj);
  case PLACE_CHAIN:
    return daw_rack_attach_chain(place->owner, place->at, place->obj);
  case PLACE_RETURN:
    return daw_rack_attach_return(place->owner, place->at, place->obj);
  case PLACE_TRACK:
    return daw_track_attach(place->owner, place->at, place->obj);
  case PLACE_CLIP:
    return daw_clip_attach(place->owner, place->at, place->obj);
  case PLACE_TAKE:
    return daw_take_attach(place->owner, place->at, place->obj);
  }

  return 0;
}

static int take(PLACE *place) {
  void *got = NULL;
  switch (place->kind) {
  case PLACE_DEVICE:
    got = daw_chain_detach(place->owner, place->at);
    break;
  case PLACE_CHAIN:
    got = daw_rack_detach_chain(place->owner, place->at);
    break;
  case PLACE_RETURN:
    got = daw_rack_detach_return(place->owner, place->at);
    break;
  case PLACE_TRACK:
    got = daw_track_detach(place->owner, place->at);
    break;
  case PLACE_CLIP:
    got = daw_clip_detach(place->owner, place->at);
    break;
  case PLACE_TAKE:
    got = daw_take_detach(place->owner, place->at);
    break;
  }

  return got == place->obj;
}

static int place_run(void *data, int forward) {
  PLACE *place = data;
  return (forward == place->insert ? put(place) : take(place)) ? 0 : -1;
}

/* what's out of the model is the step's alone, and goes with it */
static void place_drop(void *data, int applied) {
  PLACE *place = data;
  if (applied != place->insert) {
    free_obj(place->kind, place->obj);
  }
}

static const CTUI_UNDO_OPS place_ops = {place_run, place_drop};

static int structure(DAW_HISTORY *history, PLACE_KIND kind, int insert,
                     void *owner, size_t at, void *obj) {
  PLACE place = {kind, insert, owner, at, obj};
  return obj &&
         ctui_undo_custom(history->u, &place_ops, &place, sizeof place) == 0;
}

/* --- structure: a device grouped into a rack --------------------------- */

typedef struct {
  DAW_CHAIN *c;
  size_t at;
  DAW_DEVICE *rack, *inner;
} GROUP;

static int group_run(void *data, int forward) {
  GROUP *group = data;
  DAW_CHAIN *in = group->rack->chains[0];

  if (forward) {
    in->devices[0] = group->inner;
    in->n_devices = 1;
    group->c->devices[group->at] = group->rack;
  }

  else {
    group->c->devices[group->at] = group->inner;
    in->n_devices = 0;
  }

  return 0;
}

static void group_drop(void *data, int applied) {
  GROUP *group = data;
  if (!applied) {
    daw_device_free(group->rack); /* the rack, emptied when undone */
  }
}

static const CTUI_UNDO_OPS group_ops = {group_run, group_drop};

/* --- the history -------------------------------------------------------- */

DAW_HISTORY *daw_history_new(DAW_PROJECT *project, size_t limit) {
  DAW_HISTORY *history = calloc(1, sizeof(*history));
  if (history && !(history->u = ctui_undo_new(limit))) {
    free(history);
    return NULL;
  }

  if (history) {
    history->p = project;
  }

  return history;
}

void daw_history_free(DAW_HISTORY *history) {
  if (!history) {
    return;
  }

  ctui_undo_free(history->u);
  free(history);
}

void daw_edit_begin(DAW_HISTORY *history, const char *label, uint64_t merge) {
  ctui_undo_begin(history->u, label, merge);
}

int daw_edit_end(DAW_HISTORY *history) { return ctui_undo_end(history->u); }

void daw_edit_cancel(DAW_HISTORY *history) { ctui_undo_cancel(history->u); }

/* --- data --------------------------------------------------------------- */

void daw_edit_touch(DAW_HISTORY *history, void *addr, size_t size) {
  ctui_undo_touch(history->u, addr, size);
}

void daw_edit_touch_params(DAW_HISTORY *history, DAW_DEVICE *device) {
  daw_edit_touch(history, device->params,
                 device->type->n_params * sizeof(*device->params));
  for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
    const DAW_CHAIN *chain = daw_rack_inner(device, k);
    for (size_t i = 0; i < chain->n_devices; i++) {
      daw_edit_touch_params(history, chain->devices[i]);
    }
  }
}

void daw_edit_touch_array(DAW_HISTORY *history, void *items, size_t *len,
                          size_t *cap, size_t elem) {
  ctui_undo_touch_array(history->u, items, len, cap, elem);
}

static void touch_racks(DAW_HISTORY *history, DAW_CHAIN *chain) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    DAW_DEVICE *device = chain->devices[i];
    if (device->type->role == DAW_ROLE_RACK) {
      daw_edit_touch_array(history, &device->maps, &device->n_maps,
                           &device->cap_maps, sizeof(*device->maps));
      daw_edit_touch_array(history, &device->routes, &device->n_routes,
                           &device->cap_routes, sizeof(*device->routes));
    }

    for (size_t k = 0; k < daw_rack_inner_n(device); k++) {
      touch_racks(history, daw_rack_inner(device, k));
    }
  }
}

void daw_edit_touch_mappings(DAW_HISTORY *history) {
  DAW_PROJECT *project = history->p;
  for (size_t i = 0; i < project->n_tracks; i++) {
    touch_racks(history, &project->tracks[i]->chain);
  }

  touch_racks(history, &project->master);
  daw_edit_touch_array(history, &project->learn, &project->n_learn,
                       &project->cap_learn, sizeof(*project->learn));
}

int daw_edit_name(DAW_HISTORY *history, char **field, const char *text) {
  return ctui_undo_string(history->u, field, text) == 0;
}

/* --- structure ---------------------------------------------------------- */

/* which part of a chain a device belongs to */
static int chain_part(const DAW_DEVICE *device) {
  const DAW_ROLE role = device->type->role;
  if (daw_type_midi(device->type)) {
    return 0;
  }

  return role == DAW_ROLE_INSTRUMENT ||
                 (role == DAW_ROLE_RACK &&
                  strcmp(device->type->id, DAW_EFFECT_RACK))
             ? 1
             : 2;
}

void daw_edit_device_range(const DAW_CHAIN *chain, size_t at, size_t *lo,
                           size_t *hi) {
  *lo = *hi = at;
  if (at >= chain->n_devices) {
    return;
  }

  const int part = chain_part(chain->devices[at]);
  while (*lo > 0 && chain_part(chain->devices[*lo - 1]) == part) {
    --*lo;
  }

  while (*hi + 1 < chain->n_devices &&
         chain_part(chain->devices[*hi + 1]) == part) {
    ++*hi;
  }
}

int daw_edit_device_move(DAW_HISTORY *history, DAW_CHAIN *chain, size_t from,
                         size_t to) {
  if (from >= chain->n_devices || to >= chain->n_devices || from == to) {
    return 0;
  }

  DAW_DEVICE *device = chain->devices[from];
  size_t lo;
  size_t hi;
  daw_edit_device_range(chain, from, &lo, &hi);

  if (to < lo || to > hi) {
    return 0;
  }

  daw_edit_touch_array(history, &chain->devices, &chain->n_devices, NULL,
                       sizeof *chain->devices);
  if (from < to) {
    memmove(&chain->devices[from], &chain->devices[from + 1],
            (to - from) * sizeof *chain->devices);
  }

  else {
    memmove(&chain->devices[to + 1], &chain->devices[to],
            (from - to) * sizeof *chain->devices);
  }

  chain->devices[to] = device;
  return 1;
}

int daw_edit_inserted(DAW_HISTORY *history, DAW_CHAIN *chain, size_t at) {
  if (at >= chain->n_devices) {
    return 0;
  }

  if (!structure(history, PLACE_DEVICE, 1, chain, at, chain->devices[at])) {
    /* unrecorded, it couldn't be undone: taken back out */
    daw_device_free(daw_chain_detach(chain, at));
    return 0;
  }

  return 1;
}

DAW_DEVICE *daw_edit_insert(DAW_HISTORY *history, DAW_CHAIN *chain, size_t at,
                            const char *id) {
  DAW_DEVICE *device = daw_chain_insert(chain, at, id);
  if (!device) {
    return NULL;
  }

  at = at > chain->n_devices - 1 ? chain->n_devices - 1 : at;
  return daw_edit_inserted(history, chain, at) ? device : NULL;
}

int daw_edit_remove(DAW_HISTORY *history, DAW_CHAIN *chain, size_t at) {
  if (at >= chain->n_devices || !ctui_undo_busy(history->u)) {
    return 0;
  }

  daw_edit_touch_mappings(history);
  DAW_DEVICE *device = chain->devices[at];

  if (!structure(history, PLACE_DEVICE, 0, chain, at, device)) {
    return 0;
  }

  daw_chain_detach(chain, at);
  daw_project_prune(history->p);
  return 1;
}

DAW_DEVICE *daw_edit_group(DAW_HISTORY *history, DAW_CHAIN *chain, size_t at) {
  if (at >= chain->n_devices || !ctui_undo_busy(history->u)) {
    return NULL;
  }

  DAW_DEVICE *device = chain->devices[at];
  DAW_DEVICE *rack = daw_chain_group(chain, at);
  GROUP group = {chain, at, rack, device};

  if (!rack ||
      ctui_undo_custom(history->u, &group_ops, &group, sizeof group) < 0) {
    if (rack) {
      /* back as it was */
      chain->devices[at] = device;
      rack->chains[0]->n_devices = 0;
      daw_device_free(rack);
    }

    return NULL;
  }

  return rack;
}

int daw_edit_chain_added(DAW_HISTORY *history, DAW_DEVICE *rack, size_t at) {
  if (at >= rack->n_chains) {
    return 0;
  }

  if (!structure(history, PLACE_CHAIN, 1, rack, at, rack->chains[at])) {
    daw_chain_free(daw_rack_detach_chain(rack, at));
    return 0;
  }

  return 1;
}

int daw_edit_chain_remove(DAW_HISTORY *history, DAW_DEVICE *rack, size_t at) {
  if (at >= rack->n_chains || !ctui_undo_busy(history->u)) {
    return 0;
  }

  DAW_CHAIN *chain = rack->chains[at];
  if (!structure(history, PLACE_CHAIN, 0, rack, at, chain)) {
    return 0;
  }

  daw_rack_detach_chain(rack, at);
  daw_project_prune(history->p);
  return 1;
}

int daw_edit_return_added(DAW_HISTORY *history, DAW_DEVICE *rack, size_t at) {
  if (at >= rack->n_returns) {
    return 0;
  }

  if (!structure(history, PLACE_RETURN, 1, rack, at, rack->returns[at])) {
    daw_chain_free(daw_rack_detach_return(rack, at));
    return 0;
  }

  return 1;
}

int daw_edit_return_remove(DAW_HISTORY *history, DAW_DEVICE *rack, size_t at) {
  if (at >= rack->n_returns || !ctui_undo_busy(history->u)) {
    return 0;
  }

  DAW_CHAIN *chain = rack->returns[at];
  if (!structure(history, PLACE_RETURN, 0, rack, at, chain)) {
    return 0;
  }

  daw_rack_detach_return(rack, at);
  daw_project_prune(history->p);
  return 1;
}

int daw_edit_track_added(DAW_HISTORY *history, size_t at) {
  DAW_PROJECT *project = history->p;
  if (at >= project->n_tracks) {
    return 0;
  }

  if (!structure(history, PLACE_TRACK, 1, project, at, project->tracks[at])) {
    DAW_TRACK *track = daw_track_detach(project, at);
    if (track) {
      daw_track_free(track);
    }

    return 0;
  }

  return 1;
}

int daw_edit_track_remove(DAW_HISTORY *history, size_t at) {
  DAW_PROJECT *project = history->p;
  if (at >= project->n_tracks || !ctui_undo_busy(history->u)) {
    return 0;
  }

  for (size_t i = 0; i < project->n_tracks; i++) {
    if (project->tracks[i]->parent == (int)at) {
      return 0; /* a group with tracks in it */
    }
  }

  daw_edit_touch_mappings(history);
  DAW_TRACK *track = project->tracks[at];

  if (!structure(history, PLACE_TRACK, 0, project, at, track)) {
    return 0;
  }

  daw_track_detach(project, at);
  daw_project_prune(project);
  return 1;
}

int daw_edit_clip_added(DAW_HISTORY *history, DAW_TRACK *track, size_t at) {
  if (at >= track->n_clips) {
    return 0;
  }

  if (!structure(history, PLACE_CLIP, 1, track, at, track->clips[at])) {
    daw_clip_free(daw_clip_detach(track, at));
    return 0;
  }

  return 1;
}

int daw_edit_clip_remove(DAW_HISTORY *history, DAW_TRACK *track, size_t at) {
  if (at >= track->n_clips ||
      !structure(history, PLACE_CLIP, 0, track, at, track->clips[at])) {
    return 0;
  }

  daw_clip_detach(track, at);
  return 1;
}

int daw_edit_take_added(DAW_HISTORY *history, DAW_TRACK *track, size_t at) {
  if (at >= track->n_takes) {
    return 0;
  }

  if (!structure(history, PLACE_TAKE, 1, track, at, track->takes[at])) {
    daw_track_free(daw_take_detach(track, at));
    return 0;
  }

  return 1;
}

int daw_edit_take_remove(DAW_HISTORY *history, DAW_TRACK *track, size_t at) {
  if (at >= track->n_takes ||
      !structure(history, PLACE_TAKE, 0, track, at, track->takes[at])) {
    return 0;
  }

  daw_take_detach(track, at);
  return 1;
}

/* --- undo, redo --------------------------------------------------------- */

const char *daw_history_undo(DAW_HISTORY *history) {
  return ctui_undo_undo(history->u);
}
const char *daw_history_redo(DAW_HISTORY *history) {
  return ctui_undo_redo(history->u);
}

const char *daw_history_next_undo(const DAW_HISTORY *history) {
  return ctui_undo_next_undo(history->u);
}

const char *daw_history_next_redo(const DAW_HISTORY *history) {
  return ctui_undo_next_redo(history->u);
}

size_t daw_history_undos(const DAW_HISTORY *history) {
  return ctui_undo_undos(history->u);
}
size_t daw_history_redos(const DAW_HISTORY *history) {
  return ctui_undo_redos(history->u);
}

void daw_history_saved(DAW_HISTORY *history) { ctui_undo_saved(history->u); }
int daw_history_dirty(const DAW_HISTORY *history) {
  return ctui_undo_dirty(history->u);
}
void daw_history_unsaved(DAW_HISTORY *history) {
  ctui_undo_unsaved(history->u);
}
uint64_t daw_history_serial(const DAW_HISTORY *history) {
  return ctui_undo_serial(history->u);
}
int daw_history_busy(const DAW_HISTORY *history) {
  return ctui_undo_busy(history->u);
}
