#include "edit.h"

#include <stdlib.h>
#include <string.h>

typedef enum {
  STEP_BYTES, /* a region: before / after */
  STEP_ARRAY, /* an array of plain elements: its contents before / after */
  STEP_NAME,  /* a string field: the two strings */
  STEP_DEVICE,
  STEP_CHAIN,
  STEP_TRACK,
  STEP_CLIP,
  STEP_TAKE,
  STEP_GROUP,
  STEP_RETURN, /* a rack's return chain (d5b) */
} STEP_KIND;

typedef struct {
  STEP_KIND kind;
  /* data: the region (BYTES), the array's field (ARRAY), the string's */
  void *addr;
  size_t size;
  size_t *n, *cap, elem;
  unsigned char *before, *after;
  size_t n_before, n_after; /* ARRAY: elements */
  char *s_before, *s_after;
  /* structure: put in (1) or taken out (0) of owner (a chain, a rack,
   * the project, a track) at at; GROUP: rack (obj) around inner */
  int insert;
  void *owner;
  size_t at;
  void *obj;
  DAW_DEVICE *inner;
} STEP;

typedef struct {
  char *label;
  uint64_t merge, serial;
  STEP *steps;
  size_t n, cap;
} CMD;

typedef struct {
  CMD *cmds;
  size_t n, cap;
} STACK;

struct DAW_HISTORY {
  DAW_PROJECT *p;
  size_t limit;
  STACK undo, redo; /* the next to take is each one's last */
  CMD cur;
  int open;
  /* the state now is its top undo's serial (0 none); saved, the one on
   * disk's */
  uint64_t next_serial, saved;
};

static char *dup(const char *s) {
  size_t n = strlen(s ? s : "") + 1;
  char *d = malloc(n);
  if (d) {
    memcpy(d, s ? s : "", n);
  }
  return d;
}

static void *copy(const void *src, size_t n) {
  void *d = malloc(n ? n : 1);
  if (d && n) {
    memcpy(d, src, n);
  }
  return d;
}

/* --- a step's two directions ------------------------------------------- */

static void free_obj(STEP_KIND kind, void *obj) {
  switch (kind) {
  case STEP_DEVICE:
  case STEP_GROUP:
    daw_device_free(obj);
    break;
  case STEP_CHAIN:
  case STEP_RETURN:
    daw_chain_free(obj);
    break;
  case STEP_TRACK:
  case STEP_TAKE:
    daw_track_free(obj);
    break;
  case STEP_CLIP:
    daw_clip_free(obj);
    break;
  default:
    break;
  }
}

/* a step let go of; applied: its after is the model's (else its before).
 * What's out of the model is the step's alone, and goes with it. */
static void step_free(STEP *s, int applied) {
  free(s->before);
  free(s->after);
  switch (s->kind) {
  case STEP_NAME:
    free(applied ? s->s_before : s->s_after);
    break;
  case STEP_GROUP:
    if (!applied) {
      free_obj(s->kind, s->obj); /* the rack, emptied when undone */
    }
    break;
  case STEP_DEVICE:
  case STEP_CHAIN:
  case STEP_RETURN:
  case STEP_TRACK:
  case STEP_CLIP:
  case STEP_TAKE:
    if (applied != s->insert) {
      free_obj(s->kind, s->obj);
    }
    break;
  default:
    break;
  }
}

static void cmd_free(CMD *c, int applied) {
  for (size_t i = 0; i < c->n; i++) {
    step_free(&c->steps[i], applied);
  }
  free(c->steps);
  free(c->label);
  memset(c, 0, sizeof(*c));
}

static int set_array(STEP *s, const unsigned char *data, size_t count) {
  void **items = s->addr;
  size_t room = s->cap ? *s->cap : *s->n;
  if (count > room) {
    void *a = realloc(*items, count * s->elem);
    if (!a) {
      return 0;
    }
    *items = a;
    if (s->cap) {
      *s->cap = count;
    }
  }
  if (count) {
    memcpy(*items, data, count * s->elem);
  }
  *s->n = count;
  return 1;
}

static int put(STEP *s) {
  switch (s->kind) {
  case STEP_DEVICE:
    return daw_chain_attach(s->owner, s->at, s->obj);
  case STEP_CHAIN:
    return daw_rack_attach_chain(s->owner, s->at, s->obj);
  case STEP_RETURN:
    return daw_rack_attach_return(s->owner, s->at, s->obj);
  case STEP_TRACK:
    return daw_track_attach(s->owner, s->at, s->obj);
  case STEP_CLIP:
    return daw_clip_attach(s->owner, s->at, s->obj);
  case STEP_TAKE:
    return daw_take_attach(s->owner, s->at, s->obj);
  default:
    return 0;
  }
}

static int take(STEP *s) {
  void *got = NULL;
  switch (s->kind) {
  case STEP_DEVICE:
    got = daw_chain_detach(s->owner, s->at);
    break;
  case STEP_CHAIN:
    got = daw_rack_detach_chain(s->owner, s->at);
    break;
  case STEP_RETURN:
    got = daw_rack_detach_return(s->owner, s->at);
    break;
  case STEP_TRACK:
    got = daw_track_detach(s->owner, s->at);
    break;
  case STEP_CLIP:
    got = daw_clip_detach(s->owner, s->at);
    break;
  case STEP_TAKE:
    got = daw_take_detach(s->owner, s->at);
    break;
  default:
    break;
  }
  return got == s->obj;
}

/* the step's after (forward) or its before into the model */
static int step_run(STEP *s, int forward) {
  switch (s->kind) {
  case STEP_BYTES:
    memcpy(s->addr, forward ? s->after : s->before, s->size);
    return 1;
  case STEP_ARRAY:
    return forward ? set_array(s, s->after, s->n_after)
                   : set_array(s, s->before, s->n_before);
  case STEP_NAME:
    *(char **)s->addr = forward ? s->s_after : s->s_before;
    return 1;
  case STEP_GROUP: {
    DAW_CHAIN *c = s->owner;
    DAW_DEVICE *rack = s->obj;
    DAW_CHAIN *in = rack->chains[0];
    if (forward) {
      in->devices[0] = s->inner;
      in->n_devices = 1;
      c->devices[s->at] = rack;
    } else {
      c->devices[s->at] = s->inner;
      in->n_devices = 0;
    }
    return 1;
  }
  default:
    return forward == s->insert ? put(s) : take(s);
  }
}

/* c's steps, forward or backwards; 0 if one failed (out of memory: what
 * ran is run back) */
static int cmd_run(CMD *c, int forward) {
  for (size_t k = 0; k < c->n; k++) {
    size_t i = forward ? k : c->n - 1 - k;
    if (!step_run(&c->steps[i], forward)) {
      while (k--) {
        i = forward ? k : c->n - 1 - k;
        step_run(&c->steps[i], !forward);
      }
      return 0;
    }
  }
  return 1;
}

/* --- the stacks -------------------------------------------------------- */

static int push(STACK *st, CMD *c) {
  if (st->n == st->cap) {
    size_t cap = st->cap ? st->cap * 2 : 16;
    CMD *a = realloc(st->cmds, cap * sizeof(*a));
    if (!a) {
      return 0;
    }
    st->cmds = a;
    st->cap = cap;
  }
  st->cmds[st->n++] = *c;
  memset(c, 0, sizeof(*c));
  return 1;
}

static void drop_redo(DAW_HISTORY *h) {
  while (h->redo.n) {
    cmd_free(&h->redo.cmds[--h->redo.n], 0);
  }
}

DAW_HISTORY *daw_history_new(DAW_PROJECT *p, size_t limit) {
  DAW_HISTORY *h = calloc(1, sizeof(*h));
  if (h) {
    h->p = p;
    h->limit = limit ? limit : 1;
    h->next_serial = 1;
  }
  return h;
}

void daw_history_free(DAW_HISTORY *h) {
  if (!h) {
    return;
  }
  if (h->open) {
    daw_edit_cancel(h);
  }
  drop_redo(h);
  while (h->undo.n) {
    cmd_free(&h->undo.cmds[--h->undo.n], 1);
  }
  free(h->undo.cmds);
  free(h->redo.cmds);
  free(h);
}

/* --- recording ---------------------------------------------------------- */

void daw_edit_begin(DAW_HISTORY *h, const char *label, uint64_t merge) {
  if (h->open) {
    daw_edit_end(h); /* a command never nests */
  }
  memset(&h->cur, 0, sizeof(h->cur));
  h->cur.label = dup(label);
  h->cur.merge = merge;
  h->open = 1;
}

static STEP *step_new(DAW_HISTORY *h, STEP_KIND kind) {
  CMD *c = &h->cur;
  if (!h->open) {
    return NULL;
  }
  if (c->n == c->cap) {
    size_t cap = c->cap ? c->cap * 2 : 8;
    STEP *a = realloc(c->steps, cap * sizeof(*a));
    if (!a) {
      return NULL;
    }
    c->steps = a;
    c->cap = cap;
  }
  STEP *s = &c->steps[c->n++];
  memset(s, 0, sizeof(*s));
  s->kind = kind;
  return s;
}

static int touched(const DAW_HISTORY *h, STEP_KIND kind, const void *addr) {
  for (size_t i = 0; i < h->cur.n; i++) {
    if (h->cur.steps[i].kind == kind && h->cur.steps[i].addr == addr) {
      return 1;
    }
  }
  return 0;
}

void daw_edit_touch(DAW_HISTORY *h, void *addr, size_t size) {
  if (!size || touched(h, STEP_BYTES, addr)) {
    return;
  }
  unsigned char *before = copy(addr, size);
  STEP *s = before ? step_new(h, STEP_BYTES) : NULL;
  if (!s) {
    free(before);
    return;
  }
  s->addr = addr;
  s->size = size;
  s->before = before;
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
  if (touched(h, STEP_ARRAY, items)) {
    return;
  }
  unsigned char *before = copy(*(void **)items, *n * elem);
  STEP *s = before ? step_new(h, STEP_ARRAY) : NULL;
  if (!s) {
    free(before);
    return;
  }
  s->addr = items;
  s->n = n;
  s->cap = cap;
  s->elem = elem;
  s->before = before;
  s->n_before = *n;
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
  char *now = s ? dup(s) : NULL;
  STEP *st = now || !s ? step_new(h, STEP_NAME) : NULL;
  if (!st) {
    free(now);
    return 0;
  }
  st->addr = field;
  st->s_before = *field;
  st->s_after = now;
  *field = now;
  return 1;
}

static int structure(DAW_HISTORY *h, STEP_KIND kind, int insert, void *owner,
                     size_t at, void *obj) {
  STEP *s = obj ? step_new(h, kind) : NULL;
  if (!s) {
    return 0;
  }
  s->insert = insert;
  s->owner = owner;
  s->at = at;
  s->obj = obj;
  return 1;
}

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

int daw_edit_device_move(DAW_HISTORY *h, DAW_CHAIN *c, size_t from, size_t to) {
  if (from >= c->n_devices || to >= c->n_devices || from == to) {
    return 0;
  }
  DAW_DEVICE *d = c->devices[from];
  const int part = chain_part(d);
  const size_t lo = from < to ? from : to, hi = from < to ? to : from;
  for (size_t i = lo; i <= hi; i++) {
    if (chain_part(c->devices[i]) != part) {
      return 0;
    }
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
  if (!structure(h, STEP_DEVICE, 1, c, at, c->devices[at])) {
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
  if (at >= c->n_devices || !h->open) {
    return 0;
  }
  daw_edit_touch_mappings(h);
  DAW_DEVICE *d = c->devices[at];
  if (!structure(h, STEP_DEVICE, 0, c, at, d)) {
    return 0;
  }
  daw_chain_detach(c, at);
  daw_project_prune(h->p);
  return 1;
}

DAW_DEVICE *daw_edit_group(DAW_HISTORY *h, DAW_CHAIN *c, size_t at) {
  if (at >= c->n_devices || !h->open) {
    return NULL;
  }
  DAW_DEVICE *d = c->devices[at];
  DAW_DEVICE *rack = daw_chain_group(c, at);
  STEP *s = rack ? step_new(h, STEP_GROUP) : NULL;
  if (!s) {
    if (rack) { /* back as it was */
      c->devices[at] = d;
      rack->chains[0]->n_devices = 0;
      daw_device_free(rack);
    }
    return NULL;
  }
  s->owner = c;
  s->at = at;
  s->obj = rack;
  s->inner = d;
  return rack;
}

int daw_edit_chain_added(DAW_HISTORY *h, DAW_DEVICE *rack, size_t at) {
  if (at >= rack->n_chains) {
    return 0;
  }
  if (!structure(h, STEP_CHAIN, 1, rack, at, rack->chains[at])) {
    daw_chain_free(daw_rack_detach_chain(rack, at));
    return 0;
  }
  return 1;
}

int daw_edit_chain_remove(DAW_HISTORY *h, DAW_DEVICE *rack, size_t at) {
  if (at >= rack->n_chains || !h->open) {
    return 0;
  }
  DAW_CHAIN *c = rack->chains[at];
  if (!structure(h, STEP_CHAIN, 0, rack, at, c)) {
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
  if (!structure(h, STEP_RETURN, 1, rack, at, rack->returns[at])) {
    daw_chain_free(daw_rack_detach_return(rack, at));
    return 0;
  }
  return 1;
}

int daw_edit_return_remove(DAW_HISTORY *h, DAW_DEVICE *rack, size_t at) {
  if (at >= rack->n_returns || !h->open) {
    return 0;
  }
  DAW_CHAIN *c = rack->returns[at];
  if (!structure(h, STEP_RETURN, 0, rack, at, c)) {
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
  if (!structure(h, STEP_TRACK, 1, p, at, p->tracks[at])) {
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
  if (at >= p->n_tracks || !h->open) {
    return 0;
  }
  for (size_t i = 0; i < p->n_tracks; i++) {
    if (p->tracks[i]->parent == (int)at) {
      return 0; /* a group with tracks in it */
    }
  }
  daw_edit_touch_mappings(h);
  DAW_TRACK *t = p->tracks[at];
  if (!structure(h, STEP_TRACK, 0, p, at, t)) {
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
  if (!structure(h, STEP_CLIP, 1, t, at, t->clips[at])) {
    daw_clip_free(daw_clip_detach(t, at));
    return 0;
  }
  return 1;
}

int daw_edit_clip_remove(DAW_HISTORY *h, DAW_TRACK *t, size_t at) {
  if (at >= t->n_clips || !structure(h, STEP_CLIP, 0, t, at, t->clips[at])) {
    return 0;
  }
  daw_clip_detach(t, at);
  return 1;
}

int daw_edit_take_added(DAW_HISTORY *h, DAW_TRACK *t, size_t at) {
  if (at >= t->n_takes) {
    return 0;
  }
  if (!structure(h, STEP_TAKE, 1, t, at, t->takes[at])) {
    daw_track_free(daw_take_detach(t, at));
    return 0;
  }
  return 1;
}

int daw_edit_take_remove(DAW_HISTORY *h, DAW_TRACK *t, size_t at) {
  if (at >= t->n_takes || !structure(h, STEP_TAKE, 0, t, at, t->takes[at])) {
    return 0;
  }
  daw_take_detach(t, at);
  return 1;
}

/* the data steps' afters taken; the unchanged ones dropped */
static void settle(CMD *c) {
  size_t kept = 0;
  for (size_t i = 0; i < c->n; i++) {
    STEP *s = &c->steps[i];
    int same = 0;
    if (s->kind == STEP_BYTES) {
      same = !memcmp(s->addr, s->before, s->size);
      s->after = same ? NULL : copy(s->addr, s->size);
      same = same || !s->after; /* out of memory: as if unchanged */
    } else if (s->kind == STEP_ARRAY) {
      const void *now = *(void **)s->addr;
      same = *s->n == s->n_before &&
             (!*s->n || !memcmp(now, s->before, *s->n * s->elem));
      s->n_after = *s->n;
      s->after = same ? NULL : copy(now, *s->n * s->elem);
      same = same || !s->after;
    }
    if (same) {
      step_free(s, 1);
    } else {
      c->steps[kept++] = *s;
    }
  }
  c->n = kept;
}

/* c joins the last command: both only data, over the same things */
static int merged(DAW_HISTORY *h, CMD *c) {
  CMD *top = h->undo.n ? &h->undo.cmds[h->undo.n - 1] : NULL;
  if (!top || !c->merge || top->merge != c->merge || top->n != c->n) {
    return 0;
  }
  for (size_t i = 0; i < c->n; i++) {
    const STEP *a = &top->steps[i], *b = &c->steps[i];
    if ((a->kind != STEP_BYTES && a->kind != STEP_ARRAY) ||
        a->kind != b->kind || a->addr != b->addr) {
      return 0;
    }
  }
  for (size_t i = 0; i < c->n; i++) {
    STEP *a = &top->steps[i], *b = &c->steps[i];
    free(a->after);
    a->after = b->after;
    a->n_after = b->n_after;
    b->after = NULL;
  }
  top->serial = h->next_serial++;
  cmd_free(c, 1);
  return 1;
}

int daw_edit_end(DAW_HISTORY *h) {
  if (!h->open) {
    return 0;
  }
  h->open = 0;
  CMD *c = &h->cur;
  settle(c);
  if (!c->n) {
    cmd_free(c, 1);
    return 0;
  }
  drop_redo(h);
  if (merged(h, c)) {
    return 1;
  }
  c->serial = h->next_serial++;
  if (h->undo.n == h->limit) {
    cmd_free(&h->undo.cmds[0], 1);
    memmove(&h->undo.cmds[0], &h->undo.cmds[1],
            (h->undo.n - 1) * sizeof(*h->undo.cmds));
    h->undo.n--;
  }
  if (!push(&h->undo, c)) {
    cmd_free(c, 1); /* applied, kept, but not undoable */
  }
  return 1;
}

void daw_edit_cancel(DAW_HISTORY *h) {
  if (!h->open) {
    return;
  }
  h->open = 0;
  settle(&h->cur);
  cmd_run(&h->cur, 0);
  cmd_free(&h->cur, 0);
}

/* --- undo, redo --------------------------------------------------------- */

const char *daw_history_undo(DAW_HISTORY *h) {
  if (h->open) {
    daw_edit_end(h);
  }
  if (!h->undo.n) {
    return NULL;
  }
  CMD *c = &h->undo.cmds[h->undo.n - 1];
  if (!cmd_run(c, 0)) {
    return NULL;
  }
  CMD moved = *c;
  if (!push(&h->redo, &moved)) {
    cmd_run(c, 1);
    return NULL;
  }
  h->undo.n--;
  return h->redo.cmds[h->redo.n - 1].label;
}

const char *daw_history_redo(DAW_HISTORY *h) {
  if (h->open) {
    daw_edit_end(h);
  }
  if (!h->redo.n) {
    return NULL;
  }
  CMD *c = &h->redo.cmds[h->redo.n - 1];
  if (!cmd_run(c, 1)) {
    return NULL;
  }
  CMD moved = *c;
  if (!push(&h->undo, &moved)) {
    cmd_run(c, 0);
    return NULL;
  }
  h->redo.n--;
  return h->undo.cmds[h->undo.n - 1].label;
}

const char *daw_history_next_undo(const DAW_HISTORY *h) {
  return h->undo.n ? h->undo.cmds[h->undo.n - 1].label : NULL;
}

const char *daw_history_next_redo(const DAW_HISTORY *h) {
  return h->redo.n ? h->redo.cmds[h->redo.n - 1].label : NULL;
}

size_t daw_history_undos(const DAW_HISTORY *h) { return h->undo.n; }
size_t daw_history_redos(const DAW_HISTORY *h) { return h->redo.n; }

static uint64_t state(const DAW_HISTORY *h) {
  return h->undo.n ? h->undo.cmds[h->undo.n - 1].serial : 0;
}

void daw_history_saved(DAW_HISTORY *h) { h->saved = state(h); }

int daw_history_dirty(const DAW_HISTORY *h) { return state(h) != h->saved; }

void daw_history_unsaved(DAW_HISTORY *h) { h->saved = UINT64_MAX; }

uint64_t daw_history_serial(const DAW_HISTORY *h) { return state(h); }

int daw_history_busy(const DAW_HISTORY *h) { return h->open; }
