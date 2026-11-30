#include "lists.h"

#include <math.h>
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

/* --- note expressions (m7 e5c) ------------------------------------------- */

/* e5c2: the channels' way, if ctl's IMidiMapping gives each of channels
 * 2-16 a bend parameter of its own */
static void nx_channels(DAW_VST3_NX *x,
                        struct Steinberg_Vst_IEditController *ctl) {
  static const Steinberg_Vst_CtrlNumber CC[3] = {
      Steinberg_Vst_ControllerNumbers_kPitchBend,
      Steinberg_Vst_ControllerNumbers_kAfterTouch, 74};
  struct Steinberg_Vst_IMidiMapping *m =
      ctl ? daw_vst3_query(ctl, Steinberg_Vst_IMidiMapping_iid) : NULL;
  int ok = m != NULL;
  for (int ch = 0; ch < 16; ch++) {
    for (int d = 0; d < 3; d++) {
      /* the dimensions' order: pitch, pressure, timbre */
      Steinberg_Vst_ParamID id = 0;
      x->param[ch][d] = m && ch > 0 &&
                                m->lpVtbl->getMidiControllerAssignment(
                                    m, 0, (Steinberg_int16)ch, CC[d], &id) ==
                                    Steinberg_kResultOk
                            ? id
                            : DAW_VST3_NX_NONE;
      x->sent[ch][d] = NAN;
    }
    ok &= ch == 0 || x->param[ch][0] != DAW_VST3_NX_NONE;
    for (int k = 1; ok && ch > 1 && k < ch; k++) {
      ok = x->param[k][0] != x->param[ch][0];
    }
  }
  daw_vst3_release(m);
  x->chans = ok;
}

void daw_vst3_nx_ask(DAW_VST3_NX *x,
                     struct Steinberg_Vst_IEditController *ctl) {
  memset(x, 0, sizeof *x);
  x->type[0] = x->type[1] = x->type[2] = -1;
  struct Steinberg_Vst_INoteExpressionController *nc =
      ctl ? daw_vst3_query(ctl, Steinberg_Vst_INoteExpressionController_iid)
          : NULL;
  const int32_t n = nc ? nc->lpVtbl->getNoteExpressionCount(nc, 0, 0) : 0;
  int tuning = 0, brightness = 0;
  for (int32_t i = 0; i < n; i++) {
    struct Steinberg_Vst_NoteExpressionTypeInfo info;
    memset(&info, 0, sizeof info);
    if (nc->lpVtbl->getNoteExpressionInfo(nc, 0, 0, i, &info) ==
        Steinberg_kResultOk) {
      tuning |=
          info.typeId == Steinberg_Vst_NoteExpressionTypeIDs_kTuningTypeID;
      brightness |=
          info.typeId == Steinberg_Vst_NoteExpressionTypeIDs_kBrightnessTypeID;
    }
  }
  daw_vst3_release(nc);
  if (n <= 0) {
    nx_channels(x, ctl);
    return;
  }
  x->on = 1;
  struct Steinberg_Vst_PhysicalUIMap map[3] = {
      {Steinberg_Vst_PhysicalUITypeIDs_kPUIXMovement,
       Steinberg_Vst_NoteExpressionTypeIDs_kInvalidTypeID},
      {Steinberg_Vst_PhysicalUITypeIDs_kPUIYMovement,
       Steinberg_Vst_NoteExpressionTypeIDs_kInvalidTypeID},
      {Steinberg_Vst_PhysicalUITypeIDs_kPUIPressure,
       Steinberg_Vst_NoteExpressionTypeIDs_kInvalidTypeID}};
  struct Steinberg_Vst_PhysicalUIMapList list = {3, map};
  struct Steinberg_Vst_INoteExpressionPhysicalUIMapping *pm =
      daw_vst3_query(ctl, Steinberg_Vst_INoteExpressionPhysicalUIMapping_iid);
  if (!pm || pm->lpVtbl->getPhysicalUIMapping(pm, 0, 0, &list) !=
                 Steinberg_kResultOk) {
    for (int i = 0; i < 3; i++) {
      map[i].noteExpressionTypeID =
          Steinberg_Vst_NoteExpressionTypeIDs_kInvalidTypeID;
    }
  }
  daw_vst3_release(pm);
  const Steinberg_Vst_NoteExpressionTypeID none =
      Steinberg_Vst_NoteExpressionTypeIDs_kInvalidTypeID;
  const int64_t tun =
      tuning ? (int64_t)Steinberg_Vst_NoteExpressionTypeIDs_kTuningTypeID : -1;
  const int64_t bri =
      brightness
          ? (int64_t)Steinberg_Vst_NoteExpressionTypeIDs_kBrightnessTypeID
          : -1;
  x->type[DAW_EXPR_PITCH] = map[0].noteExpressionTypeID != none
                                ? (int64_t)map[0].noteExpressionTypeID
                                : tun;
  x->type[DAW_EXPR_TIMBRE] = map[1].noteExpressionTypeID != none
                                 ? (int64_t)map[1].noteExpressionTypeID
                                 : bri;
  x->type[DAW_EXPR_PRESSURE] = map[2].noteExpressionTypeID != none
                                   ? (int64_t)map[2].noteExpressionTypeID
                                   : -1;
}

double daw_vst3_nx_value(int64_t t, int d, float v) {
  double n = v;
  if (d == DAW_EXPR_PITCH) {
    n = t == Steinberg_Vst_NoteExpressionTypeIDs_kTuningTypeID
            ? 0.5 + (double)v / 240.0
            : 0.5 + (double)v / (2.0 * DAW_EXPR_PITCH_MAX);
  }
  return n < 0.0 ? 0.0 : n > 1.0 ? 1.0 : n;
}

/* the note an off ends: its id's and pitch's (a chord's copies share
 * their source's id), else -- an off of no id, the bridge's own -- its
 * pitch's; x->n none */
static uint32_t nx_find(const DAW_VST3_NX *x, uint32_t id, uint8_t pitch) {
  uint32_t by_pitch = x->n;
  for (uint32_t k = 0; k < x->n; k++) {
    if (x->note[k].pitch == pitch) {
      if (x->note[k].id == id) {
        return k;
      }
      by_pitch = by_pitch == x->n && !id ? k : by_pitch;
    }
  }
  return by_pitch;
}

static struct Steinberg_Vst_Event *ev_next(DAW_VST3_EVENTS *e,
                                           uint32_t offset) {
  if (e->n >= e->cap) {
    return NULL;
  }
  struct Steinberg_Vst_Event *v = &e->ev[e->n++];
  memset(v, 0, sizeof(*v));
  v->sampleOffset = (Steinberg_int32)offset;
  return v;
}

/* expression a onto every note of its id */
static void nx_expr(DAW_VST3_EVENTS *e, const DAW_VST3_NX *x,
                    const DAW_BRIDGE_EVENT *a) {
  for (uint32_t k = 0; a->dim < 3 && k < x->n; k++) {
    if (x->note[k].id != a->id) {
      continue;
    }
    struct Steinberg_Vst_Event *v = ev_next(e, a->offset);
    if (!v) {
      return;
    }
    const int64_t t = x->type[a->dim];
    if (t >= 0) {
      v->type = Steinberg_Vst_Event_EventTypes_kNoteExpressionValueEvent;
      v->Steinberg_Vst_Event_noteExpressionValue.typeId =
          (Steinberg_Vst_NoteExpressionTypeID)t;
      v->Steinberg_Vst_Event_noteExpressionValue.noteId = x->note[k].vst;
      v->Steinberg_Vst_Event_noteExpressionValue.value =
          daw_vst3_nx_value(t, (int)a->dim, a->value);
    } else if (a->dim == DAW_EXPR_PRESSURE) {
      v->type = Steinberg_Vst_Event_EventTypes_kPolyPressureEvent;
      v->Steinberg_Vst_Event_polyPressure.pitch = x->note[k].pitch;
      v->Steinberg_Vst_Event_polyPressure.pressure = a->value < 0.0f ? 0.0f
                                                     : a->value > 1.0f
                                                         ? 1.0f
                                                         : a->value;
      v->Steinberg_Vst_Event_polyPressure.noteId = x->note[k].vst;
    } else {
      e->n--; /* a dimension it takes nothing for */
    }
  }
}

/* e5c2: dimension d's value v on channel ch, unless it's there already */
static void ch_put(DAW_VST3_NX *x, DAW_VST3_CHANGES *c, uint32_t offset,
                   uint8_t ch, int d, float v);

/* e5c2: the channel a note with expressions goes on */
static uint8_t ch_pick(const DAW_VST3_NX *x) {
  uint8_t best = 1;
  for (uint8_t ch = 2; ch < 16; ch++) {
    if (x->busy[ch] < x->busy[best] ||
        (x->busy[ch] == x->busy[best] && x->stamp[ch] < x->stamp[best])) {
      best = ch;
    }
  }
  return best;
}

/* one of the block's other events: an expression as the plugin takes it
 * (nx: as note expressions; chans: the channels' way; else none), a poly
 * pressure (its note's noteId and channel where it has them), a SysEx as
 * a data event of its bytes inside F0 .. F7 (JUCE's way: it adds them) */
static void other(DAW_VST3_EVENTS *e, const DAW_BRIDGE_SHM *s, DAW_VST3_NX *x,
                  DAW_VST3_CHANGES *c, int nx, int chans,
                  const DAW_BRIDGE_EVENT *b) {
  if (b->kind == DAW_EV_EXPR) {
    if (nx) {
      nx_expr(e, x, b);
    }
    for (uint32_t f = 0; chans && f < x->n; f++) {
      if (x->note[f].id == b->id && b->dim < 3) {
        ch_put(x, c, b->offset, x->note[f].ch, (int)b->dim, b->value);
      }
    }
  } else if (b->kind == DAW_EV_POLY_PRESSURE && b->dim < 128) {
    struct Steinberg_Vst_Event *v = ev_next(e, b->offset);
    if (!v) {
      return;
    }
    int32_t id = -1;
    uint8_t ch = 0;
    for (uint32_t f = 0; x && f < x->n; f++) {
      if (x->note[f].pitch == b->dim && (!b->id || x->note[f].id == b->id)) {
        id = x->note[f].vst;
        ch = x->note[f].ch;
        break;
      }
    }
    v->type = Steinberg_Vst_Event_EventTypes_kPolyPressureEvent;
    v->Steinberg_Vst_Event_polyPressure.channel = ch;
    v->Steinberg_Vst_Event_polyPressure.pitch = (Steinberg_int16)b->dim;
    v->Steinberg_Vst_Event_polyPressure.pressure = b->value < 0.0f   ? 0.0f
                                                   : b->value > 1.0f ? 1.0f
                                                                     : b->value;
    v->Steinberg_Vst_Event_polyPressure.noteId = id;
  } else if (b->kind == DAW_EV_SYSEX && b->dim >= 2 &&
             b->id < DAW_BRIDGE_SYSEX && b->dim <= DAW_BRIDGE_SYSEX - b->id &&
             s->sx[b->id] == 0xf0 && s->sx[b->id + b->dim - 1] == 0xf7) {
    struct Steinberg_Vst_Event *v = ev_next(e, b->offset);
    if (!v) {
      return;
    }
    v->type = Steinberg_Vst_Event_EventTypes_kDataEvent;
    v->Steinberg_Vst_Event_data.type =
        Steinberg_Vst_DataEvent_DataTypes_kMidiSysEx;
    v->Steinberg_Vst_Event_data.size = b->dim - 2;
    v->Steinberg_Vst_Event_data.bytes = s->sx + b->id + 1;
  }
}

void daw_vst3_events_from(DAW_VST3_EVENTS *e, const DAW_BRIDGE_SHM *s,
                          DAW_VST3_NX *x, DAW_VST3_CHANGES *c) {
  e->n = 0;
  const int nx = x && x->on;
  const int chans = x && !x->on && x->chans && c;
  const uint32_t nn =
      s->n_notes <= DAW_BRIDGE_NOTES ? s->n_notes : DAW_BRIDGE_NOTES;
  const uint32_t ne =
      s->n_events <= DAW_BRIDGE_EVENTS ? s->n_events : DAW_BRIDGE_EVENTS;
  uint32_t j = 0;
  for (uint32_t k = 0; k <= nn; k++) {
    /* the other events before this note's offset (all of them, past the
     * last note) */
    for (; j < ne && (k == nn || s->events[j].offset < s->notes[k].offset);
         j++) {
      other(e, s, x, c, nx, chans, &s->events[j]);
    }
    if (k == nn) {
      break;
    }
    const DAW_NOTE_AT *a = &s->notes[k];
    if (a->ev.on > 1) {
      continue; /* a choke came as note-offs (bridge.c) */
    }
    struct Steinberg_Vst_Event *v = ev_next(e, a->offset);
    if (!v) {
      break;
    }
    int32_t id = -1;
    uint8_t ch = 0;
    if (a->ev.on && (nx || chans) && x->n < DAW_VST3_NX_NOTES) {
      /* the channels' way: only a note its expressions start with */
      float start[3] = {0.0f, 0.0f, 0.0f};
      int with = nx;
      for (uint32_t q = j; chans && q < ne && s->events[q].offset == a->offset;
           q++) {
        const DAW_BRIDGE_EVENT *b = &s->events[q];
        if (b->kind == DAW_EV_EXPR && b->id == a->ev.id && a->ev.id &&
            b->dim < 3) {
          start[b->dim] = b->value;
          with = 1;
        }
      }
      if (with) {
        if (nx) {
          id = x->next;
          x->next = x->next == INT32_MAX ? 0 : x->next + 1;
        } else {
          ch = ch_pick(x);
          x->busy[ch]++;
          x->stamp[ch] = ++x->clock;
          for (int d = 0; d < 3; d++) {
            ch_put(x, c, a->offset, ch, d, start[d]);
          }
        }
        x->note[x->n].id = a->ev.id;
        x->note[x->n].vst = id;
        x->note[x->n].pitch = a->ev.pitch;
        x->note[x->n].ch = ch;
        x->n++;
      }
    } else if (!a->ev.on && (nx || chans)) {
      const uint32_t f = nx_find(x, a->ev.id, a->ev.pitch);
      if (f < x->n) {
        id = x->note[f].vst;
        ch = x->note[f].ch;
        if (ch) {
          x->busy[ch]--;
          x->stamp[ch] = ++x->clock;
        }
        x->note[f] = x->note[--x->n];
      }
    }
    if (a->ev.on == 1) {
      v->type = Steinberg_Vst_Event_EventTypes_kNoteOnEvent;
      v->Steinberg_Vst_Event_noteOn.channel = ch;
      v->Steinberg_Vst_Event_noteOn.pitch = a->ev.pitch;
      v->Steinberg_Vst_Event_noteOn.velocity = a->ev.velocity;
      v->Steinberg_Vst_Event_noteOn.noteId = id;
    } else {
      v->type = Steinberg_Vst_Event_EventTypes_kNoteOffEvent;
      v->Steinberg_Vst_Event_noteOff.channel = ch;
      v->Steinberg_Vst_Event_noteOff.pitch = a->ev.pitch;
      v->Steinberg_Vst_Event_noteOff.velocity = a->ev.velocity;
      v->Steinberg_Vst_Event_noteOff.noteId = id;
    }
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

/* e5c2: dimension d's value v on channel ch as its parameter's change
 * (bend 0.5 + v / 96, the others v), unless it's what the channel has */
static void ch_put(DAW_VST3_NX *x, DAW_VST3_CHANGES *c, uint32_t offset,
                   uint8_t ch, int d, float v) {
  const uint32_t id = x->param[ch][d];
  const double n = daw_vst3_nx_value(-1, d, v);
  if (id == DAW_VST3_NX_NONE || x->sent[ch][d] == n) {
    return;
  }
  DAW_VST3_QUEUE *q = queue(c, id, NULL);
  if (q && q_add(q, (Steinberg_int32)offset, n, NULL) == Steinberg_kResultOk) {
    x->sent[ch][d] = n;
  }
}
