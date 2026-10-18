#include "lists.h"

#include <stdlib.h>
#include <string.h>

/* the lists live in the instance's own struct: no counting */
static Steinberg_uint32 no_ref(void *self) {
  (void)self;
  return 1;
}

/* --- events --------------------------------------------------------------- */

static Steinberg_tresult ev_qi(void *self, const Steinberg_TUID iid,
                               void **obj) {
  if (daw_vst3_tuid_eq(iid, Steinberg_FUnknown_iid) ||
      daw_vst3_tuid_eq(iid, Steinberg_Vst_IEventList_iid)) {
    *obj = self;
    return Steinberg_kResultOk;
  }
  *obj = NULL;
  return Steinberg_kNoInterface;
}

static Steinberg_int32 ev_count(void *self) {
  return ((DAW_VST3_EVENTS *)self)->n;
}

static Steinberg_tresult ev_get(void *self, Steinberg_int32 i,
                                struct Steinberg_Vst_Event *e) {
  DAW_VST3_EVENTS *l = self;
  if (i < 0 || i >= l->n || !e) {
    return Steinberg_kInvalidArgument;
  }
  *e = l->ev[i];
  return Steinberg_kResultOk;
}

static Steinberg_tresult ev_add(void *self, struct Steinberg_Vst_Event *e) {
  DAW_VST3_EVENTS *l = self;
  if (!e || l->n >= l->cap) {
    return Steinberg_kResultFalse;
  }
  l->ev[l->n++] = *e;
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IEventListVtbl ev_vt = {
    ev_qi, no_ref, no_ref, ev_count, ev_get, ev_add,
};

int daw_vst3_events_init(DAW_VST3_EVENTS *e, int32_t cap) {
  memset(e, 0, sizeof(*e));
  e->lpVtbl = &ev_vt;
  e->ev = calloc((size_t)cap, sizeof(*e->ev));
  e->cap = e->ev ? cap : 0;
  return e->ev != NULL;
}

void daw_vst3_events_free(DAW_VST3_EVENTS *e) {
  free(e->ev);
  memset(e, 0, sizeof(*e));
}

void daw_vst3_events_from(DAW_VST3_EVENTS *e, const DAW_BRIDGE_SHM *s) {
  e->n = 0;
  for (uint32_t k = 0; k < s->n_notes && e->n < e->cap; k++) {
    const DAW_NOTE_AT *a = &s->notes[k];
    struct Steinberg_Vst_Event *v = &e->ev[e->n];
    memset(v, 0, sizeof(*v));
    v->sampleOffset = (Steinberg_int32)a->offset;
    if (a->ev.on == 1) {
      v->type = Steinberg_Vst_Event_EventTypes_kNoteOnEvent;
      v->Steinberg_Vst_Event_noteOn.pitch = a->ev.pitch;
      v->Steinberg_Vst_Event_noteOn.velocity = a->ev.velocity;
      v->Steinberg_Vst_Event_noteOn.noteId = -1;
    } else if (a->ev.on == 0) {
      v->type = Steinberg_Vst_Event_EventTypes_kNoteOffEvent;
      v->Steinberg_Vst_Event_noteOff.pitch = a->ev.pitch;
      v->Steinberg_Vst_Event_noteOff.velocity = a->ev.velocity;
      v->Steinberg_Vst_Event_noteOff.noteId = -1;
    } else {
      continue; /* a choke came as note-offs (bridge.c) */
    }
    e->n++;
  }
}

/* --- parameter queues ----------------------------------------------------- */

static Steinberg_tresult q_qi(void *self, const Steinberg_TUID iid,
                              void **obj) {
  if (daw_vst3_tuid_eq(iid, Steinberg_FUnknown_iid) ||
      daw_vst3_tuid_eq(iid, Steinberg_Vst_IParamValueQueue_iid)) {
    *obj = self;
    return Steinberg_kResultOk;
  }
  *obj = NULL;
  return Steinberg_kNoInterface;
}

static Steinberg_Vst_ParamID q_id(void *self) {
  return ((DAW_VST3_QUEUE *)self)->id;
}

static Steinberg_int32 q_count(void *self) {
  return ((DAW_VST3_QUEUE *)self)->n;
}

static Steinberg_tresult q_get(void *self, Steinberg_int32 i,
                               Steinberg_int32 *offset,
                               Steinberg_Vst_ParamValue *value) {
  DAW_VST3_QUEUE *q = self;
  if (i < 0 || i >= q->n) {
    return Steinberg_kInvalidArgument;
  }
  if (offset) {
    *offset = q->offset[i];
  }
  if (value) {
    *value = q->value[i];
  }
  return Steinberg_kResultOk;
}

/* a point at its offset: one at the same offset replaced, kept in order */
static Steinberg_tresult q_add(void *self, Steinberg_int32 offset,
                               Steinberg_Vst_ParamValue value,
                               Steinberg_int32 *index) {
  DAW_VST3_QUEUE *q = self;
  int32_t at = q->n;
  while (at > 0 && q->offset[at - 1] > offset) {
    at--;
  }
  if (at > 0 && q->offset[at - 1] == offset) {
    q->value[at - 1] = value;
    if (index) {
      *index = at - 1;
    }
    return Steinberg_kResultOk;
  }
  if (q->n >= q->cap) {
    return Steinberg_kResultFalse;
  }
  memmove(&q->offset[at + 1], &q->offset[at],
          (size_t)(q->n - at) * sizeof(*q->offset));
  memmove(&q->value[at + 1], &q->value[at],
          (size_t)(q->n - at) * sizeof(*q->value));
  q->offset[at] = offset;
  q->value[at] = value;
  q->n++;
  if (index) {
    *index = at;
  }
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IParamValueQueueVtbl q_vt = {
    q_qi, no_ref, no_ref, q_id, q_count, q_get, q_add,
};

static Steinberg_tresult ch_qi(void *self, const Steinberg_TUID iid,
                               void **obj) {
  if (daw_vst3_tuid_eq(iid, Steinberg_FUnknown_iid) ||
      daw_vst3_tuid_eq(iid, Steinberg_Vst_IParameterChanges_iid)) {
    *obj = self;
    return Steinberg_kResultOk;
  }
  *obj = NULL;
  return Steinberg_kNoInterface;
}

static Steinberg_int32 ch_count(void *self) {
  return ((DAW_VST3_CHANGES *)self)->n;
}

static struct Steinberg_Vst_IParamValueQueue *ch_get(void *self,
                                                     Steinberg_int32 i) {
  DAW_VST3_CHANGES *c = self;
  return i >= 0 && i < c->n ? (struct Steinberg_Vst_IParamValueQueue *)&c->q[i]
                            : NULL;
}

/* id's queue this block, made on its first point; NULL past the room */
static DAW_VST3_QUEUE *queue(DAW_VST3_CHANGES *c, Steinberg_Vst_ParamID id,
                             int32_t *index) {
  uint32_t h = (id * 2654435761u) & (c->n_slots - 1);
  while (c->slot_id[h]) {
    if (c->slot_id[h] == id + 1u) {
      if (index) {
        *index = c->slot_q[h];
      }
      return &c->q[c->slot_q[h]];
    }
    h = (h + 1) & (c->n_slots - 1);
  }
  if (c->n >= c->cap || id == UINT32_MAX) {
    return NULL;
  }
  DAW_VST3_QUEUE *q = &c->q[c->n];
  q->id = id;
  q->n = 0;
  c->slot_id[h] = id + 1u;
  c->slot_q[h] = c->n;
  if (index) {
    *index = c->n;
  }
  c->n++;
  return q;
}

static struct Steinberg_Vst_IParamValueQueue *
ch_add(void *self, const Steinberg_Vst_ParamID *id, Steinberg_int32 *index) {
  return id ? (struct Steinberg_Vst_IParamValueQueue *)queue(self, *id, index)
            : NULL;
}

static struct Steinberg_Vst_IParameterChangesVtbl ch_vt = {
    ch_qi, no_ref, no_ref, ch_count, ch_get, ch_add,
};

int daw_vst3_changes_init(DAW_VST3_CHANGES *c, int32_t queues, int32_t points) {
  memset(c, 0, sizeof(*c));
  c->lpVtbl = &ch_vt;
  c->n_slots = 1;
  while (c->n_slots < (uint32_t)queues * 2) {
    c->n_slots <<= 1;
  }
  c->q = calloc((size_t)queues, sizeof(*c->q));
  c->slot_id = calloc(c->n_slots, sizeof(*c->slot_id));
  c->slot_q = calloc(c->n_slots, sizeof(*c->slot_q));
  if (!c->q || !c->slot_id || !c->slot_q) {
    daw_vst3_changes_free(c);
    return 0;
  }
  c->cap = queues;
  c->points = points;
  for (int32_t i = 0; i < queues; i++) {
    DAW_VST3_QUEUE *q = &c->q[i];
    q->lpVtbl = &q_vt;
    q->offset = calloc((size_t)points, sizeof(*q->offset));
    q->value = calloc((size_t)points, sizeof(*q->value));
    if (!q->offset || !q->value) {
      daw_vst3_changes_free(c);
      return 0;
    }
    q->cap = points;
  }
  return 1;
}

void daw_vst3_changes_free(DAW_VST3_CHANGES *c) {
  for (int32_t i = 0; c->q && i < c->cap; i++) {
    free(c->q[i].offset);
    free(c->q[i].value);
  }
  free(c->q);
  free(c->slot_id);
  free(c->slot_q);
  memset(c, 0, sizeof(*c));
}

void daw_vst3_changes_clear(DAW_VST3_CHANGES *c) {
  for (int32_t i = 0; i < c->n; i++) {
    uint32_t h = (c->q[i].id * 2654435761u) & (c->n_slots - 1);
    while (c->slot_id[h] != c->q[i].id + 1u) {
      h = (h + 1) & (c->n_slots - 1);
    }
    /* every slot in use is emptied, so no probe of the next block
     * meets one left behind (the walk above passes the emptied ones) */
    c->slot_id[h] = 0;
  }
  c->n = 0;
}

void daw_vst3_changes_from(DAW_VST3_CHANGES *c, const DAW_BRIDGE_SHM *s) {
  daw_vst3_changes_clear(c);
  for (uint32_t k = 0; k < s->n_changes; k++) {
    const DAW_BRIDGE_CHANGE *x = &s->changes[k];
    DAW_VST3_QUEUE *q = queue(c, x->id, NULL);
    if (q) {
      q_add(q, (Steinberg_int32)x->offset, x->value, NULL);
    }
  }
}
