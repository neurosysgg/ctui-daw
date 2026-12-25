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
                                struct Steinberg_Vst_Event *event) {
  DAW_VST3_EVENTS *events = self;
  if (i < 0 || i >= events->n || !event) {
    return Steinberg_kInvalidArgument;
  }

  *event = events->ev[i];
  return Steinberg_kResultOk;
}

static Steinberg_tresult ev_add(void *self, struct Steinberg_Vst_Event *event) {
  DAW_VST3_EVENTS *events = self;
  if (!event || events->n >= events->cap) {
    return Steinberg_kResultFalse;
  }

  events->ev[events->n++] = *event;
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IEventListVtbl ev_vt = {
    ev_qi, no_ref, no_ref, ev_count, ev_get, ev_add,
};

int daw_vst3_events_init(DAW_VST3_EVENTS *events, int32_t cap) {
  memset(events, 0, sizeof(*events));
  events->lpVtbl = &ev_vt;
  events->ev = calloc((size_t)cap, sizeof(*events->ev));
  events->cap = events->ev ? cap : 0;

  return events->ev != NULL;
}

void daw_vst3_events_free(DAW_VST3_EVENTS *events) {
  free(events->ev);
  memset(events, 0, sizeof(*events));
}

/* --- note expressions (m7 e5c) ------------------------------------------- */

/* e5c2: the channels' way, if `controller`'s IMidiMapping gives each of
 * channels 2-16 a bend parameter of its own */
static void nx_channels(DAW_VST3_NX *next,
                        struct Steinberg_Vst_IEditController *controller) {
  static const Steinberg_Vst_CtrlNumber CC[3] = {
      Steinberg_Vst_ControllerNumbers_kPitchBend,
      Steinberg_Vst_ControllerNumbers_kAfterTouch, 74};
  struct Steinberg_Vst_IMidiMapping *mapping =
      controller ? daw_vst3_query(controller, Steinberg_Vst_IMidiMapping_iid)
                 : NULL;
  int ok = mapping != NULL;

  for (int ch = 0; ch < 16; ch++) {
    for (int dim = 0; dim < 3; dim++) {
      /* the dimensions' order: pitch, pressure, timbre */
      Steinberg_Vst_ParamID id = 0;
      next->param[ch][dim] =
          mapping && ch > 0 &&
                  mapping->lpVtbl->getMidiControllerAssignment(
                      mapping, 0, (Steinberg_int16)ch, CC[dim], &id) ==
                      Steinberg_kResultOk
              ? id
              : DAW_VST3_NX_NONE;
      next->sent[ch][dim] = NAN;
    }

    ok &= ch == 0 || next->param[ch][0] != DAW_VST3_NX_NONE;
    for (int k = 1; ok && ch > 1 && k < ch; k++) {
      ok = next->param[k][0] != next->param[ch][0];
    }
  }

  daw_vst3_release(mapping);
  next->chans = ok;
}

void daw_vst3_nx_ask(DAW_VST3_NX *next,
                     struct Steinberg_Vst_IEditController *controller) {
  memset(next, 0, sizeof *next);
  next->type[0] = next->type[1] = next->type[2] = -1;
  struct Steinberg_Vst_INoteExpressionController *nc =
      controller ? daw_vst3_query(controller,
                                  Steinberg_Vst_INoteExpressionController_iid)
                 : NULL;
  const int32_t count = nc ? nc->lpVtbl->getNoteExpressionCount(nc, 0, 0) : 0;
  int tuning = 0;
  int brightness = 0;

  for (int32_t i = 0; i < count; i++) {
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
  if (count <= 0) {
    nx_channels(next, controller);
    return;
  }

  next->on = 1;
  struct Steinberg_Vst_PhysicalUIMap map[3] = {
      {Steinberg_Vst_PhysicalUITypeIDs_kPUIXMovement,
       Steinberg_Vst_NoteExpressionTypeIDs_kInvalidTypeID},
      {Steinberg_Vst_PhysicalUITypeIDs_kPUIYMovement,
       Steinberg_Vst_NoteExpressionTypeIDs_kInvalidTypeID},
      {Steinberg_Vst_PhysicalUITypeIDs_kPUIPressure,
       Steinberg_Vst_NoteExpressionTypeIDs_kInvalidTypeID}};
  struct Steinberg_Vst_PhysicalUIMapList list = {3, map};
  struct Steinberg_Vst_INoteExpressionPhysicalUIMapping *pm = daw_vst3_query(
      controller, Steinberg_Vst_INoteExpressionPhysicalUIMapping_iid);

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

  next->type[DAW_EXPR_PITCH] = map[0].noteExpressionTypeID != none
                                   ? (int64_t)map[0].noteExpressionTypeID
                                   : tun;
  next->type[DAW_EXPR_TIMBRE] = map[1].noteExpressionTypeID != none
                                    ? (int64_t)map[1].noteExpressionTypeID
                                    : bri;
  next->type[DAW_EXPR_PRESSURE] = map[2].noteExpressionTypeID != none
                                      ? (int64_t)map[2].noteExpressionTypeID
                                      : -1;
}

double daw_vst3_nx_value(int64_t tick, int dim, float value) {
  double n = value;
  if (dim == DAW_EXPR_PITCH) {
    n = tick == Steinberg_Vst_NoteExpressionTypeIDs_kTuningTypeID
            ? 0.5 + (double)value / 240.0
            : 0.5 + (double)value / (2.0 * DAW_EXPR_PITCH_MAX);
  }

  return n < 0.0 ? 0.0 : n > 1.0 ? 1.0 : n;
}

/* the note an off ends: its id's and pitch's (a chord's copies share
 * their source's id), else -- an off of no id, the bridge's own -- its
 * pitch's; next->n none */
static uint32_t nx_find(const DAW_VST3_NX *next, uint32_t id, uint8_t pitch) {
  uint32_t by_pitch = next->n;
  for (uint32_t k = 0; k < next->n; k++) {
    if (next->note[k].pitch == pitch) {
      if (next->note[k].id == id) {
        return k;
      }

      by_pitch = by_pitch == next->n && !id ? k : by_pitch;
    }
  }

  return by_pitch;
}

static struct Steinberg_Vst_Event *ev_next(DAW_VST3_EVENTS *events,
                                           uint32_t offset) {
  if (events->n >= events->cap) {
    return NULL;
  }

  struct Steinberg_Vst_Event *event = &events->ev[events->n++];
  memset(event, 0, sizeof(*event));
  event->sampleOffset = (Steinberg_int32)offset;

  return event;
}

/* expression a onto every note of its id */
static void nx_expr(DAW_VST3_EVENTS *events, const DAW_VST3_NX *next,
                    const DAW_BRIDGE_EVENT *bridge_event) {
  for (uint32_t k = 0; bridge_event->dim < 3 && k < next->n; k++) {
    if (next->note[k].id != bridge_event->id) {
      continue;
    }

    struct Steinberg_Vst_Event *event = ev_next(events, bridge_event->offset);
    if (!event) {
      return;
    }

    const int64_t type = next->type[bridge_event->dim];
    if (type >= 0) {
      event->type = Steinberg_Vst_Event_EventTypes_kNoteExpressionValueEvent;
      event->Steinberg_Vst_Event_noteExpressionValue.typeId =
          (Steinberg_Vst_NoteExpressionTypeID)type;
      event->Steinberg_Vst_Event_noteExpressionValue.noteId = next->note[k].vst;
      event->Steinberg_Vst_Event_noteExpressionValue.value =
          daw_vst3_nx_value(type, (int)bridge_event->dim, bridge_event->value);
    }

    else if (bridge_event->dim == DAW_EXPR_PRESSURE) {
      event->type = Steinberg_Vst_Event_EventTypes_kPolyPressureEvent;
      event->Steinberg_Vst_Event_polyPressure.pitch = next->note[k].pitch;
      event->Steinberg_Vst_Event_polyPressure.pressure =
          bridge_event->value < 0.0f   ? 0.0f
          : bridge_event->value > 1.0f ? 1.0f
                                       : bridge_event->value;
      event->Steinberg_Vst_Event_polyPressure.noteId = next->note[k].vst;
    }

    else {
      events->n--; /* a dimension it takes nothing for */
    }
  }
}

/* e5c2: dimension `dim`'s `value` on channel ch, unless it's there already */
static void ch_put(DAW_VST3_NX *next, DAW_VST3_CHANGES *changes,
                   uint32_t offset, uint8_t ch, int dim, float value);

/* e5c2: the channel a note with expressions goes on */
static uint8_t ch_pick(const DAW_VST3_NX *next) {
  uint8_t best = 1;
  for (uint8_t ch = 2; ch < 16; ch++) {
    if (next->busy[ch] < next->busy[best] ||
        (next->busy[ch] == next->busy[best] &&
         next->stamp[ch] < next->stamp[best])) {
      best = ch;
    }
  }

  return best;
}

/* one of the block's other events: an expression as the plugin takes it
 * (nx: as note expressions; chans: the channels' way; else none), a poly
 * pressure (its note's noteId and channel where it has them), a SysEx as
 * a data event of its bytes inside F0 .. F7 (JUCE's way: it adds them) */
static void other(DAW_VST3_EVENTS *events, const DAW_BRIDGE_SHM *shm,
                  DAW_VST3_NX *next, DAW_VST3_CHANGES *changes, int nx,
                  int chans, const DAW_BRIDGE_EVENT *bridge_event) {
  if (bridge_event->kind == DAW_EV_EXPR) {
    if (nx) {
      nx_expr(events, next, bridge_event);
    }

    for (uint32_t note_idx = 0; chans && note_idx < next->n; note_idx++) {
      if (next->note[note_idx].id == bridge_event->id &&
          bridge_event->dim < 3) {
        ch_put(next, changes, bridge_event->offset, next->note[note_idx].ch,
               (int)bridge_event->dim, bridge_event->value);
      }
    }
  }

  else if (bridge_event->kind == DAW_EV_POLY_PRESSURE &&
           bridge_event->dim < 128) {
    struct Steinberg_Vst_Event *event = ev_next(events, bridge_event->offset);
    if (!event) {
      return;
    }

    int32_t id = -1;
    uint8_t ch = 0;

    for (uint32_t note_idx = 0; next && note_idx < next->n; note_idx++) {
      if (next->note[note_idx].pitch == bridge_event->dim &&
          (!bridge_event->id || next->note[note_idx].id == bridge_event->id)) {
        id = next->note[note_idx].vst;
        ch = next->note[note_idx].ch;
        break;
      }
    }

    event->type = Steinberg_Vst_Event_EventTypes_kPolyPressureEvent;
    event->Steinberg_Vst_Event_polyPressure.channel = ch;
    event->Steinberg_Vst_Event_polyPressure.pitch =
        (Steinberg_int16)bridge_event->dim;
    event->Steinberg_Vst_Event_polyPressure.pressure =
        bridge_event->value < 0.0f   ? 0.0f
        : bridge_event->value > 1.0f ? 1.0f
                                     : bridge_event->value;
    event->Steinberg_Vst_Event_polyPressure.noteId = id;
  }

  else if (bridge_event->kind == DAW_EV_SYSEX && bridge_event->dim >= 2 &&
           bridge_event->id < DAW_BRIDGE_SYSEX &&
           bridge_event->dim <= DAW_BRIDGE_SYSEX - bridge_event->id &&
           shm->sx[bridge_event->id] == 0xf0 &&
           shm->sx[bridge_event->id + bridge_event->dim - 1] == 0xf7) {
    struct Steinberg_Vst_Event *event = ev_next(events, bridge_event->offset);
    if (!event) {
      return;
    }

    event->type = Steinberg_Vst_Event_EventTypes_kDataEvent;
    event->Steinberg_Vst_Event_data.type =
        Steinberg_Vst_DataEvent_DataTypes_kMidiSysEx;
    event->Steinberg_Vst_Event_data.size = bridge_event->dim - 2;
    event->Steinberg_Vst_Event_data.bytes = shm->sx + bridge_event->id + 1;
  }
}

void daw_vst3_events_from(DAW_VST3_EVENTS *events, const DAW_BRIDGE_SHM *shm,
                          DAW_VST3_NX *next, DAW_VST3_CHANGES *changes) {
  events->n = 0;
  const int nx = next && next->on;
  const int chans = next && !next->on && next->chans && changes;
  const uint32_t n_notes =
      shm->n_notes <= DAW_BRIDGE_NOTES ? shm->n_notes : DAW_BRIDGE_NOTES;
  const uint32_t n_events =
      shm->n_events <= DAW_BRIDGE_EVENTS ? shm->n_events : DAW_BRIDGE_EVENTS;
  uint32_t j = 0;

  for (uint32_t k = 0; k <= n_notes; k++) {
    /* the other events before this note's offset (all of them, past the
     * last note) */
    for (; j < n_events &&
           (k == n_notes || shm->events[j].offset < shm->notes[k].offset);
         j++) {
      other(events, shm, next, changes, nx, chans, &shm->events[j]);
    }

    if (k == n_notes) {
      break;
    }

    const DAW_NOTE_AT *note_at = &shm->notes[k];
    if (note_at->ev.on > 1) {
      continue; /* a choke came as note-offs (bridge.c) */
    }

    struct Steinberg_Vst_Event *event = ev_next(events, note_at->offset);
    if (!event) {
      break;
    }

    int32_t id = -1;
    uint8_t ch = 0;

    if (note_at->ev.on && (nx || chans) && next->n < DAW_VST3_NX_NOTES) {
      /* the channels' way: only a note its expressions start with */
      float start[3] = {0.0f, 0.0f, 0.0f};
      int with = nx;

      for (uint32_t q = j;
           chans && q < n_events && shm->events[q].offset == note_at->offset;
           q++) {
        const DAW_BRIDGE_EVENT *bridge_event = &shm->events[q];
        if (bridge_event->kind == DAW_EV_EXPR &&
            bridge_event->id == note_at->ev.id && note_at->ev.id &&
            bridge_event->dim < 3) {
          start[bridge_event->dim] = bridge_event->value;
          with = 1;
        }
      }

      if (with) {
        if (nx) {
          id = next->next;
          next->next = next->next == INT32_MAX ? 0 : next->next + 1;
        }

        else {
          ch = ch_pick(next);
          next->busy[ch]++;
          next->stamp[ch] = ++next->clock;

          for (int dim = 0; dim < 3; dim++) {
            ch_put(next, changes, note_at->offset, ch, dim, start[dim]);
          }
        }

        next->note[next->n].id = note_at->ev.id;
        next->note[next->n].vst = id;
        next->note[next->n].pitch = note_at->ev.pitch;
        next->note[next->n].ch = ch;
        next->n++;
      }
    }

    else if (!note_at->ev.on && (nx || chans)) {
      const uint32_t at = nx_find(next, note_at->ev.id, note_at->ev.pitch);
      if (at < next->n) {
        id = next->note[at].vst;
        ch = next->note[at].ch;

        if (ch) {
          next->busy[ch]--;
          next->stamp[ch] = ++next->clock;
        }

        next->note[at] = next->note[--next->n];
      }
    }

    if (note_at->ev.on == 1) {
      event->type = Steinberg_Vst_Event_EventTypes_kNoteOnEvent;
      event->Steinberg_Vst_Event_noteOn.channel = ch;
      event->Steinberg_Vst_Event_noteOn.pitch = note_at->ev.pitch;
      event->Steinberg_Vst_Event_noteOn.velocity = note_at->ev.velocity;
      event->Steinberg_Vst_Event_noteOn.noteId = id;
    }

    else {
      event->type = Steinberg_Vst_Event_EventTypes_kNoteOffEvent;
      event->Steinberg_Vst_Event_noteOff.channel = ch;
      event->Steinberg_Vst_Event_noteOff.pitch = note_at->ev.pitch;
      event->Steinberg_Vst_Event_noteOff.velocity = note_at->ev.velocity;
      event->Steinberg_Vst_Event_noteOff.noteId = id;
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
  DAW_VST3_QUEUE *queue = self;
  if (i < 0 || i >= queue->n) {
    return Steinberg_kInvalidArgument;
  }

  if (offset) {
    *offset = queue->offset[i];
  }

  if (value) {
    *value = queue->value[i];
  }

  return Steinberg_kResultOk;
}

/* a point at its offset: one at the same offset replaced, kept in order */
static Steinberg_tresult q_add(void *self, Steinberg_int32 offset,
                               Steinberg_Vst_ParamValue value,
                               Steinberg_int32 *index) {
  DAW_VST3_QUEUE *queue = self;
  int32_t at = queue->n;

  while (at > 0 && queue->offset[at - 1] > offset) {
    at--;
  }

  if (at > 0 && queue->offset[at - 1] == offset) {
    queue->value[at - 1] = value;
    if (index) {
      *index = at - 1;
    }

    return Steinberg_kResultOk;
  }

  if (queue->n >= queue->cap) {
    return Steinberg_kResultFalse;
  }

  memmove(&queue->offset[at + 1], &queue->offset[at],
          (size_t)(queue->n - at) * sizeof(*queue->offset));
  memmove(&queue->value[at + 1], &queue->value[at],
          (size_t)(queue->n - at) * sizeof(*queue->value));
  queue->offset[at] = offset;
  queue->value[at] = value;
  queue->n++;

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
  DAW_VST3_CHANGES *changes = self;
  return i >= 0 && i < changes->n
             ? (struct Steinberg_Vst_IParamValueQueue *)&changes->q[i]
             : NULL;
}

/* id's queue this block, made on its first point; NULL past the room */
static DAW_VST3_QUEUE *queue(DAW_VST3_CHANGES *changes,
                             Steinberg_Vst_ParamID id, int32_t *index) {
  uint32_t slot = (id * 2654435761u) & (changes->n_slots - 1);
  while (changes->slot_id[slot]) {
    if (changes->slot_id[slot] == id + 1u) {
      if (index) {
        *index = changes->slot_q[slot];
      }

      return &changes->q[changes->slot_q[slot]];
    }

    slot = (slot + 1) & (changes->n_slots - 1);
  }

  if (changes->n >= changes->cap || id == UINT32_MAX) {
    return NULL;
  }

  DAW_VST3_QUEUE *queue = &changes->q[changes->n];
  queue->id = id;
  queue->n = 0;
  changes->slot_id[slot] = id + 1u;
  changes->slot_q[slot] = changes->n;

  if (index) {
    *index = changes->n;
  }

  changes->n++;
  return queue;
}

static struct Steinberg_Vst_IParamValueQueue *
ch_add(void *self, const Steinberg_Vst_ParamID *id, Steinberg_int32 *index) {
  return id ? (struct Steinberg_Vst_IParamValueQueue *)queue(self, *id, index)
            : NULL;
}

static struct Steinberg_Vst_IParameterChangesVtbl ch_vt = {
    ch_qi, no_ref, no_ref, ch_count, ch_get, ch_add,
};

int daw_vst3_changes_init(DAW_VST3_CHANGES *changes, int32_t queues,
                          int32_t points) {
  memset(changes, 0, sizeof(*changes));
  changes->lpVtbl = &ch_vt;
  changes->n_slots = 1;

  while (changes->n_slots < (uint32_t)queues * 2) {
    changes->n_slots <<= 1;
  }

  changes->q = calloc((size_t)queues, sizeof(*changes->q));
  changes->slot_id = calloc(changes->n_slots, sizeof(*changes->slot_id));
  changes->slot_q = calloc(changes->n_slots, sizeof(*changes->slot_q));

  if (!changes->q || !changes->slot_id || !changes->slot_q) {
    daw_vst3_changes_free(changes);
    return 0;
  }

  changes->cap = queues;
  changes->points = points;

  for (int32_t i = 0; i < queues; i++) {
    DAW_VST3_QUEUE *queue = &changes->q[i];
    queue->lpVtbl = &q_vt;
    queue->offset = calloc((size_t)points, sizeof(*queue->offset));
    queue->value = calloc((size_t)points, sizeof(*queue->value));

    if (!queue->offset || !queue->value) {
      daw_vst3_changes_free(changes);
      return 0;
    }

    queue->cap = points;
  }

  return 1;
}

void daw_vst3_changes_free(DAW_VST3_CHANGES *changes) {
  for (int32_t i = 0; changes->q && i < changes->cap; i++) {
    free(changes->q[i].offset);
    free(changes->q[i].value);
  }

  free(changes->q);
  free(changes->slot_id);
  free(changes->slot_q);
  memset(changes, 0, sizeof(*changes));
}

void daw_vst3_changes_clear(DAW_VST3_CHANGES *changes) {
  for (int32_t i = 0; i < changes->n; i++) {
    uint32_t slot = (changes->q[i].id * 2654435761u) & (changes->n_slots - 1);
    while (changes->slot_id[slot] != changes->q[i].id + 1u) {
      slot = (slot + 1) & (changes->n_slots - 1);
    }

    /* every slot in use is emptied, so no probe of the next block
     * meets one left behind (the walk above passes the emptied ones) */
    changes->slot_id[slot] = 0;
  }

  changes->n = 0;
}

void daw_vst3_changes_from(DAW_VST3_CHANGES *changes,
                           const DAW_BRIDGE_SHM *shm) {
  daw_vst3_changes_clear(changes);
  for (uint32_t k = 0; k < shm->n_changes; k++) {
    const DAW_BRIDGE_CHANGE *x = &shm->changes[k];
    DAW_VST3_QUEUE *the_queue = queue(changes, x->id, NULL);

    if (the_queue) {
      q_add(the_queue, (Steinberg_int32)x->offset, x->value, NULL);
    }
  }
}

/* e5c2: dimension `dim`'s `value` on channel ch as its parameter's change
 * (bend 0.5 + value / 96, the others `value`), unless it's what the channel
 * has */
static void ch_put(DAW_VST3_NX *next, DAW_VST3_CHANGES *changes,
                   uint32_t offset, uint8_t ch, int dim, float value) {
  const uint32_t id = next->param[ch][dim];
  const double n = daw_vst3_nx_value(-1, dim, value);

  if (id == DAW_VST3_NX_NONE || next->sent[ch][dim] == n) {
    return;
  }

  DAW_VST3_QUEUE *the_queue = queue(changes, id, NULL);
  if (the_queue && q_add(the_queue, (Steinberg_int32)offset, n, NULL) ==
                       Steinberg_kResultOk) {
    next->sent[ch][dim] = n;
  }
}
