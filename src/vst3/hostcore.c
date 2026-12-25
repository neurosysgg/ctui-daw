#include "hostcore.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io/plugins/vst3proto_kinds.h"

/* --- the controller kept up ----------------------------------------------- */

static int in_gesture(uint32_t id); /* the controller's edits' (below) */

static DAW_VST3_SYNC *sync_find(const DAW_VST3_HOSTED *hosted, uint32_t id) {
  const uint32_t mask = hosted->n_sync - 1;
  for (uint32_t i = (id * 2654435761u) & mask, count = 0;
       hosted->n_sync && count < hosted->n_sync; i = (i + 1) & mask, count++) {
    if (hosted->sync[i].key == id + 1) {
      return &hosted->sync[i];
    }

    if (!hosted->sync[i].key) {
      return NULL;
    }
  }

  return NULL;
}

/* the controller's parameters as slots (none: no controller) */
static int sync_init(DAW_VST3_HOSTED *hosted) {
  struct Steinberg_Vst_IEditController *controller = hosted->in.ctl;
  int32_t count =
      controller ? controller->lpVtbl->getParameterCount(controller) : 0;
  uint32_t cap = 16;

  while (count > 0 && cap < (uint32_t)count * 2) {
    cap *= 2;
  }

  hosted->sync = calloc(cap, sizeof(*hosted->sync));
  if (!hosted->sync) {
    return 0;
  }

  hosted->n_sync = cap;
  for (int32_t i = 0; i < count; i++) {
    struct Steinberg_Vst_ParameterInfo pi;
    memset(&pi, 0, sizeof pi);

    if (controller->lpVtbl->getParameterInfo(controller, i, &pi) !=
            Steinberg_kResultOk ||
        sync_find(hosted, pi.id)) {
      continue;
    }

    for (uint32_t k = (pi.id * 2654435761u) & (cap - 1);;
         k = (k + 1) & (cap - 1)) {
      if (!hosted->sync[k].key) {
        hosted->sync[k].key = pi.id + 1;
        break;
      }
    }
  }

  return 1;
}

/* the process thread's: a value seen (no lock, no syscall) */
static void sync_put(DAW_VST3_HOSTED *hosted, uint32_t id, double value) {
  DAW_VST3_SYNC *sync = sync_find(hosted, id);
  if (sync) {
    uint64_t bits;
    memcpy(&bits, &value, sizeof bits);
    atomic_store_explicit(&sync->bits, bits, memory_order_relaxed);
    atomic_store_explicit(&sync->dirty, 1, memory_order_release);
  }
}

/* the main thread's: what changed since, told to the controller */
void daw_vst3_core_sync(DAW_VST3_HOSTED *hosted) {
  struct Steinberg_Vst_IEditController *controller = hosted->in.ctl;
  for (uint32_t i = 0; controller && i < hosted->n_sync; i++) {
    DAW_VST3_SYNC *sync = &hosted->sync[i];
    if (sync->key &&
        atomic_exchange_explicit(&sync->dirty, 0, memory_order_acquire) &&
        !in_gesture(sync->key - 1)) {
      uint64_t bits = atomic_load_explicit(&sync->bits, memory_order_relaxed);
      double value;
      memcpy(&value, &bits, sizeof value);
      controller->lpVtbl->setParamNormalized(controller, sync->key - 1, value);
    }
  }
}

/* --- the component handler: edits from the controller (d6d) ------------- */

/* what the controller reported, for the main loop to tell the DAW: a
 * plugin may report from a thread of its own, so a queue under a lock,
 * the caller's wake past each. One instance a process: the handler's
 * state is the process's */
typedef struct {
  uint32_t kind, id;
  double value;
} EDIT;

#define EDITS 1024
#define GESTURES 64

static struct {
  pthread_mutex_t lock;
  EDIT q[EDITS];
  uint32_t n;
  void (*wake)(void);
  /* the parameters in a gesture now (the main loop's): their values not
   * echoed back to the controller meanwhile, as they'd lag the hand */
  uint32_t gesture[GESTURES];
  uint32_t n_gesture;
  /* a restart asked for (kLatencyChanged): the main loop's to do */
  _Atomic uint32_t relatch;
} edits = {.lock = PTHREAD_MUTEX_INITIALIZER};

static void edit(uint32_t kind, uint32_t id, double value) {
  pthread_mutex_lock(&edits.lock);
  if (kind == DAW_VST3_EV_PERFORM && edits.n &&
      edits.q[edits.n - 1].kind == kind && edits.q[edits.n - 1].id == id) {
    edits.q[edits.n - 1].value = value; /* a drag's steps: the latest */
  }

  else if (edits.n < EDITS) {
    edits.q[edits.n++] = (EDIT){kind, id, value};
  }

  pthread_mutex_unlock(&edits.lock);
  if (edits.wake) {
    edits.wake();
  }
}

static int in_gesture(uint32_t id) {
  for (uint32_t i = 0; i < edits.n_gesture; i++) {
    if (edits.gesture[i] == id) {
      return 1;
    }
  }

  return 0;
}

/* the plugin's latency changed (restartComponent's kLatencyChanged): its
 * processing restarted, as VST3 asks -- deactivated, activated -- and
 * the figure read again, for the DAW's plan to align to (d9c). A block
 * coming meanwhile waits (late: the bridge's deadline, its events kept);
 * the figures are told once it can go on. */
static void relatch(DAW_VST3_HOSTED *hosted) {
  struct Steinberg_Vst_IComponent *component = hosted->in.comp;
  struct Steinberg_Vst_IAudioProcessor *processor = hosted->in.proc;

  pthread_mutex_lock(&hosted->proc);
  processor->lpVtbl->setProcessing(processor, 0);
  component->lpVtbl->setActive(component, 0);
  component->lpVtbl->setActive(component, 1);
  const uint32_t latency = processor->lpVtbl->getLatencySamples(processor);
  const uint32_t tail = processor->lpVtbl->getTailSamples(processor);

  processor->lpVtbl->setProcessing(processor, 1);
  pthread_mutex_unlock(&hosted->proc);
  atomic_store_explicit(&hosted->shm->tail, tail, memory_order_relaxed);
  atomic_store_explicit(&hosted->shm->latency, latency, memory_order_release);
}

/* the main loop's: what came told to the DAW, the gestures kept */
void daw_vst3_core_flush(DAW_VST3_HOSTED *hosted) {
  EDIT q[EDITS];
  pthread_mutex_lock(&edits.lock);
  uint32_t count = edits.n;

  memcpy(q, edits.q, count * sizeof(*q));
  edits.n = 0;
  pthread_mutex_unlock(&edits.lock);

  /* offline a restart is the processing thread's, after the block that
   * asked and before it's answered (daw_vst3_core_settled): taken here,
   * the answer could beat the new figure (session 108: a render's first
   * question read 0 under wine, whose main loop wakes at once) */
  if (!hosted->shm->offline &&
      atomic_exchange_explicit(&edits.relatch, 0, memory_order_acq_rel)) {
    relatch(hosted);
  }

  for (uint32_t i = 0; i < count; i++) {
    uint8_t mask[12];
    memcpy(mask, &q[i].id, 4);
    memcpy(mask + 4, &q[i].value, 8);
    hosted->send(hosted->send_ctx, q[i].kind, mask,
                 q[i].kind == DAW_VST3_EV_PERFORM ? 12 : 4, NULL, 0);

    if (q[i].kind == DAW_VST3_EV_BEGIN && !in_gesture(q[i].id) &&
        edits.n_gesture < GESTURES) {
      edits.gesture[edits.n_gesture++] = q[i].id;
    }

    else if (q[i].kind == DAW_VST3_EV_END) {
      for (uint32_t k = 0; k < edits.n_gesture; k++) {
        if (edits.gesture[k] == q[i].id) {
          edits.gesture[k] = edits.gesture[--edits.n_gesture];
          break;
        }
      }
    }
  }
}

static Steinberg_tresult h_qi(void *self, const Steinberg_TUID iid,
                              void **obj) {
  if (daw_vst3_tuid_eq(iid, Steinberg_FUnknown_iid) ||
      daw_vst3_tuid_eq(iid, Steinberg_Vst_IComponentHandler_iid)) {
    *obj = self;
    return Steinberg_kResultOk;
  }

  *obj = NULL;
  return Steinberg_kNoInterface;
}

static Steinberg_uint32 h_ref(void *self) {
  (void)self;
  return 1;
}

static Steinberg_tresult h_begin(void *self, Steinberg_Vst_ParamID id) {
  (void)self;
  edit(DAW_VST3_EV_BEGIN, id, 0);
  return Steinberg_kResultOk;
}

static Steinberg_tresult h_perform(void *self, Steinberg_Vst_ParamID id,
                                   Steinberg_Vst_ParamValue value) {
  (void)self;
  edit(DAW_VST3_EV_PERFORM, id, value < 0 ? 0 : value > 1 ? 1 : value);
  return Steinberg_kResultOk;
}

static Steinberg_tresult h_end(void *self, Steinberg_Vst_ParamID id) {
  (void)self;
  edit(DAW_VST3_EV_END, id, 0);
  return Steinberg_kResultOk;
}

static Steinberg_tresult h_restart(void *self, Steinberg_int32 flags) {
  (void)self;
  if (flags & Steinberg_Vst_RestartFlags_kLatencyChanged) {
    atomic_store_explicit(&edits.relatch, 1, memory_order_release);
  }

  edit(DAW_VST3_EV_RESTART, (uint32_t)flags, 0);
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IComponentHandlerVtbl handler_vt = {
    h_qi, h_ref, h_ref, h_begin, h_perform, h_end, h_restart,
};
static struct Steinberg_Vst_IComponentHandler handler = {&handler_vt};

struct Steinberg_Vst_IComponentHandler *
daw_vst3_core_handler(void (*wake)(void)) {
  edits.wake = wake;
  return &handler;
}

/* --- setting up ----------------------------------------------------------- */

static int popcount64(uint64_t x) {
  int count = 0;
  for (; x; x &= x - 1) {
    count++;
  }

  return count;
}

void daw_vst3_core_fail(DAW_VST3_HOSTED *hosted, const char *why) {
  snprintf(hosted->shm->error, sizeof hosted->shm->error, "%s", why);
  atomic_store_explicit(&hosted->shm->state, DAW_BRIDGE_FAILED,
                        memory_order_release);
}

/* the buses arranged -- stereo where the plugin takes it, its own
 * arrangement otherwise -- activated, their channels in the block */
static int arrange(DAW_VST3_HOSTED *hosted, char *err, size_t cap) {
  struct Steinberg_Vst_IComponent *component = hosted->in.comp;
  struct Steinberg_Vst_IAudioProcessor *processor = hosted->in.proc;
  int32_t in_count =
      component->lpVtbl->getBusCount(component, Steinberg_Vst_MediaTypes_kAudio,
                                     Steinberg_Vst_BusDirections_kInput);
  int32_t out_count =
      component->lpVtbl->getBusCount(component, Steinberg_Vst_MediaTypes_kAudio,
                                     Steinberg_Vst_BusDirections_kOutput);

  if (in_count < 0 || out_count < 0 || in_count > DAW_VST3_BUSES ||
      out_count > DAW_VST3_BUSES) {
    snprintf(err, cap, "%d inputs and %d outputs: past %d", in_count, out_count,
             DAW_VST3_BUSES);
    return 0;
  }

  hosted->n_in = in_count;
  hosted->n_out = out_count;
  Steinberg_Vst_SpeakerArrangement a_in[DAW_VST3_BUSES];
  Steinberg_Vst_SpeakerArrangement a_out[DAW_VST3_BUSES];

  for (int dir = 0; dir < 2; dir++) {
    int32_t count = dir ? out_count : in_count;
    Steinberg_Vst_SpeakerArrangement *arrangement = dir ? a_out : a_in;

    for (int32_t i = 0; i < count; i++) {
      struct Steinberg_Vst_BusInfo bus_info;
      memset(&bus_info, 0, sizeof bus_info);
      component->lpVtbl->getBusInfo(component, Steinberg_Vst_MediaTypes_kAudio,
                                    dir, i, &bus_info);
      arrangement[i] = bus_info.channelCount == 1
                           ? Steinberg_Vst_SpeakerArr_kMono
                           : Steinberg_Vst_SpeakerArr_kStereo;
    }
  }

  /* refused: the plugin's own arrangements stand */
  processor->lpVtbl->setBusArrangements(processor, a_in, in_count, a_out,
                                        out_count);
  for (int dir = 0; dir < 2; dir++) {
    int32_t count = dir ? out_count : in_count;
    for (int32_t i = 0; i < count; i++) {
      Steinberg_Vst_SpeakerArrangement arrangement = 0;
      int ch;

      if (processor->lpVtbl->getBusArrangement(
              processor, dir, i, &arrangement) == Steinberg_kResultOk) {
        ch = popcount64(arrangement);
      }

      else {
        struct Steinberg_Vst_BusInfo bus_info;
        memset(&bus_info, 0, sizeof bus_info);
        component->lpVtbl->getBusInfo(
            component, Steinberg_Vst_MediaTypes_kAudio, dir, i, &bus_info);
        ch = bus_info.channelCount;
      }

      if (ch < 0 || ch > DAW_BRIDGE_CHANNELS) {
        snprintf(err, cap, "a bus of %d channels: past %d", ch,
                 DAW_BRIDGE_CHANNELS);
        return 0;
      }

      (dir ? hosted->outs : hosted->ins)[i].numChannels = ch;
      if (i < DAW_MAX_BUSES) {
        (dir ? hosted->shm->out_ch : hosted->shm->in_ch)[i] = (uint32_t)ch;
      }

      component->lpVtbl->activateBus(component, Steinberg_Vst_MediaTypes_kAudio,
                                     dir, i, i < DAW_MAX_BUSES);
    }
  }

  if ((in_count > DAW_MAX_BUSES || out_count > DAW_MAX_BUSES) &&
      !(hosted->spare =
            calloc((size_t)hosted->shm->max_block * DAW_BRIDGE_CHANNELS * 2,
                   sizeof(float)))) {
    snprintf(err, cap, "out of memory");
    return 0;
  }

  int32_t ne =
      component->lpVtbl->getBusCount(component, Steinberg_Vst_MediaTypes_kEvent,
                                     Steinberg_Vst_BusDirections_kInput);
  if (ne > 0) {
    component->lpVtbl->activateBus(component, Steinberg_Vst_MediaTypes_kEvent,
                                   Steinberg_Vst_BusDirections_kInput, 0, 1);
  }

  hosted->shm->n_in =
      (uint32_t)(in_count < DAW_MAX_BUSES ? in_count : DAW_MAX_BUSES);
  hosted->shm->n_out =
      (uint32_t)(out_count < DAW_MAX_BUSES ? out_count : DAW_MAX_BUSES);
  const size_t spare = (size_t)hosted->shm->max_block * DAW_BRIDGE_CHANNELS;

  for (int32_t i = 0; i < in_count; i++) {
    for (int32_t k = 0; k < hosted->ins[i].numChannels; k++) {
      hosted->in_ptr[i][k] =
          i < DAW_MAX_BUSES
              ? daw_bridge_in(hosted->shm, (uint32_t)i, (uint32_t)k)
              : hosted->spare + (size_t)k * hosted->shm->max_block;
    }

    hosted->ins[i].Steinberg_Vst_AudioBusBuffers_channelBuffers32 =
        hosted->in_ptr[i];
  }

  for (int32_t i = 0; i < out_count; i++) {
    for (int32_t k = 0; k < hosted->outs[i].numChannels; k++) {
      hosted->out_ptr[i][k] =
          i < DAW_MAX_BUSES
              ? daw_bridge_out(hosted->shm, (uint32_t)i, (uint32_t)k)
              : hosted->spare + spare + (size_t)k * hosted->shm->max_block;
    }

    hosted->outs[i].Steinberg_Vst_AudioBusBuffers_channelBuffers32 =
        hosted->out_ptr[i];
  }

  return 1;
}

int daw_vst3_core_start(DAW_VST3_HOSTED *hosted, char *err, size_t cap) {
  /* the notes, and the expressions each fanned out to a chord's copies */
  if (!sync_init(hosted) ||
      !daw_vst3_events_init(&hosted->events,
                            DAW_BRIDGE_NOTES + 2 * DAW_BRIDGE_EVENTS) ||
      !daw_vst3_events_init(&hosted->out_events, 1024) ||
      !daw_vst3_changes_init(&hosted->changes, DAW_BRIDGE_CHANGES, 64) ||
      !daw_vst3_changes_init(&hosted->out_changes, 256, 64)) {
    snprintf(err, cap, "out of memory");
    return 0;
  }

  daw_vst3_nx_ask(&hosted->nx, hosted->in.ctl);
  struct Steinberg_Vst_IComponent *component = hosted->in.comp;
  struct Steinberg_Vst_IAudioProcessor *processor = hosted->in.proc;

  if (!arrange(hosted, err, cap)) {
    return 0;
  }

  if (processor->lpVtbl->canProcessSampleSize(
          processor, Steinberg_Vst_SymbolicSampleSizes_kSample32) !=
      Steinberg_kResultOk) {
    snprintf(err, cap, "no 32-bit processing");
    return 0;
  }

  struct Steinberg_Vst_ProcessSetup su = {
      hosted->shm->offline ? Steinberg_Vst_ProcessModes_kOffline
                           : Steinberg_Vst_ProcessModes_kRealtime,
      Steinberg_Vst_SymbolicSampleSizes_kSample32,
      (Steinberg_int32)hosted->shm->max_block, (double)hosted->shm->rate};
  if (processor->lpVtbl->setupProcessing(processor, &su) !=
      Steinberg_kResultOk) {
    snprintf(err, cap, "its setupProcessing refused %u Hz, %u frames",
             hosted->shm->rate, hosted->shm->max_block);
    return 0;
  }

  if (component->lpVtbl->setActive(component, 1) != Steinberg_kResultOk) {
    snprintf(err, cap, "it wouldn't activate");
    return 0;
  }

  atomic_store_explicit(&hosted->shm->latency,
                        processor->lpVtbl->getLatencySamples(processor),
                        memory_order_relaxed);
  atomic_store_explicit(&hosted->shm->tail,
                        processor->lpVtbl->getTailSamples(processor),
                        memory_order_relaxed);
  /* kNotImplemented is all right: setProcessing is optional for some */
  processor->lpVtbl->setProcessing(processor, 1);

  return 1;
}

void daw_vst3_core_stop(DAW_VST3_HOSTED *hosted) {
  hosted->in.proc->lpVtbl->setProcessing(hosted->in.proc, 0);
  hosted->in.comp->lpVtbl->setActive(hosted->in.comp, 0);
  daw_vst3_instance_close(&hosted->in);
  daw_vst3_events_free(&hosted->events);
  daw_vst3_events_free(&hosted->out_events);
  daw_vst3_changes_free(&hosted->changes);
  daw_vst3_changes_free(&hosted->out_changes);
  free(hosted->sync);
  hosted->sync = NULL;
  free(hosted->spare);
  hosted->spare = NULL;
}

/* --- processing ----------------------------------------------------------- */

static void context(DAW_VST3_HOSTED *hosted) {
  const DAW_TRANSPORT *transport = &hosted->shm->transport;
  struct Steinberg_Vst_ProcessContext *x = &hosted->ctx;

  memset(x, 0, sizeof(*x));
  x->sampleRate = hosted->shm->rate;
  x->projectTimeSamples = transport->frame;
  x->continousTimeSamples = transport->frame;
  x->state = Steinberg_Vst_ProcessContext_StatesAndFlags_kContTimeValid;

  if (transport->rate) {
    x->state |=
        Steinberg_Vst_ProcessContext_StatesAndFlags_kTempoValid |
        Steinberg_Vst_ProcessContext_StatesAndFlags_kProjectTimeMusicValid |
        Steinberg_Vst_ProcessContext_StatesAndFlags_kTimeSigValid |
        Steinberg_Vst_ProcessContext_StatesAndFlags_kBarPositionValid;
    x->tempo = transport->bpm;
    x->projectTimeMusic = transport->beat;
    x->timeSigNumerator =
        (Steinberg_int32)(transport->beats_per_bar ? transport->beats_per_bar
                                                   : 4);
    x->timeSigDenominator = 4;
    long bar = (long)(transport->beat / x->timeSigNumerator);

    if ((double)bar * x->timeSigNumerator > transport->beat) {
      bar--; /* before the start: floor, not toward 0 */
    }

    x->barPositionMusic = (double)bar * x->timeSigNumerator;
    if (transport->beat_unit) {
      /* the engine's: the meter's own bar */
      x->timeSigDenominator = (Steinberg_int32)transport->beat_unit;
      x->barPositionMusic = transport->bar_beat;
    }
  }

  if (transport->playing) {
    x->state |= Steinberg_Vst_ProcessContext_StatesAndFlags_kPlaying;
  }

  if (transport->recording) {
    x->state |= Steinberg_Vst_ProcessContext_StatesAndFlags_kRecording;
  }
}

void daw_vst3_core_settled(DAW_VST3_HOSTED *hosted) {
  if (hosted->shm->offline &&
      (atomic_exchange_explicit(&edits.relatch, 0, memory_order_acq_rel) ||
       hosted->in.proc->lpVtbl->getLatencySamples(hosted->in.proc) !=
           atomic_load_explicit(&hosted->shm->latency, memory_order_relaxed))) {
    relatch(hosted);
  }
}

/* m8b: the notes the plugin sent into the block's answer, in offset
 * order (a plugin's order kept at one offset); past its room, dropped */
static void out_notes(DAW_VST3_HOSTED *hosted, uint32_t frames) {
  DAW_BRIDGE_SHM *shm = hosted->shm;
  uint32_t count = 0;

  for (int32_t i = 0; i < hosted->out_events.n && count < DAW_BRIDGE_NOTES;
       i++) {
    const struct Steinberg_Vst_Event *event = &hosted->out_events.ev[i];
    const int on = event->type == Steinberg_Vst_Event_EventTypes_kNoteOnEvent;

    if (!on && event->type != Steinberg_Vst_Event_EventTypes_kNoteOffEvent) {
      continue;
    }

    const int16_t pitch = on ? event->Steinberg_Vst_Event_noteOn.pitch
                             : event->Steinberg_Vst_Event_noteOff.pitch;
    float velocity = on ? event->Steinberg_Vst_Event_noteOn.velocity
                        : event->Steinberg_Vst_Event_noteOff.velocity;

    if (pitch < 0 || pitch > 127) {
      continue;
    }

    if (on && !(velocity > 0.0f)) {
      velocity = 0.0f; /* VST3's on at 0 is still an on: kept one */
    }

    uint32_t at = event->sampleOffset > 0 ? (uint32_t)event->sampleOffset : 0;
    at = at < frames ? at : (frames ? frames - 1 : 0);
    uint32_t idx = count++;

    while (idx > 0 && shm->out_notes[idx - 1].offset > at) {
      shm->out_notes[idx] = shm->out_notes[idx - 1];
      idx--;
    }

    shm->out_notes[idx] =
        (DAW_NOTE_AT){at, {(uint8_t)on, (uint8_t)pitch, velocity, 0}};
  }

  shm->n_out_notes = count;
}

void daw_vst3_core_process(DAW_VST3_HOSTED *hosted) {
  DAW_BRIDGE_SHM *shm = hosted->shm;
  const uint32_t frames =
      shm->frames <= shm->max_block ? shm->frames : shm->max_block;

  daw_vst3_changes_from(&hosted->changes, shm);
  daw_vst3_events_from(&hosted->events, shm, &hosted->nx, &hosted->changes);
  hosted->out_events.n = 0;
  daw_vst3_changes_clear(&hosted->out_changes);
  context(hosted);

  for (int32_t i = 0; i < (int32_t)shm->n_in; i++) {
    /* an input the plan doesn't route reads silence, and says so */
    hosted->ins[i].silenceFlags =
        shm->in_active[i]
            ? 0
            : (shm->in_ch[i] >= 64 ? ~0ull : (1ull << shm->in_ch[i]) - 1);
    if (!shm->in_active[i]) {
      for (uint32_t k = 0; k < shm->in_ch[i]; k++) {
        memset(hosted->in_ptr[i][k], 0, frames * sizeof(float));
      }
    }
  }

  for (int32_t i = 0; i < hosted->n_out; i++) {
    hosted->outs[i].silenceFlags = 0;
  }

  struct Steinberg_Vst_ProcessData data = {
      shm->offline ? Steinberg_Vst_ProcessModes_kOffline
                   : Steinberg_Vst_ProcessModes_kRealtime,
      Steinberg_Vst_SymbolicSampleSizes_kSample32,
      (Steinberg_int32)frames,
      hosted->n_in,
      hosted->n_out,
      hosted->ins,
      hosted->outs,
      (struct Steinberg_Vst_IParameterChanges *)&hosted->changes,
      (struct Steinberg_Vst_IParameterChanges *)&hosted->out_changes,
      (struct Steinberg_Vst_IEventList *)&hosted->events,
      (struct Steinberg_Vst_IEventList *)&hosted->out_events,
      &hosted->ctx};
  hosted->in.proc->lpVtbl->process(hosted->in.proc, &data);

  for (int32_t i = 0; i < (int32_t)shm->n_out; i++) {
    shm->out_silence[i] = hosted->outs[i].silenceFlags;
  }

  out_notes(hosted, frames);
  /* what the controller hasn't seen: the DAW's changes, the processor's
   * own (each queue's last point) */
  const uint32_t n_changes = shm->n_changes <= DAW_BRIDGE_CHANGES
                                 ? shm->n_changes
                                 : DAW_BRIDGE_CHANGES;

  for (uint32_t i = 0; i < n_changes; i++) {
    sync_put(hosted, shm->changes[i].id, shm->changes[i].value);
  }

  for (int32_t q = 0; q < hosted->out_changes.n; q++) {
    const DAW_VST3_QUEUE *queue = &hosted->out_changes.q[q];
    if (queue->n > 0) {
      sync_put(hosted, queue->id, queue->value[queue->n - 1]);
    }
  }
}

/* --- the control channel ------------------------------------------------- */

static void reply(DAW_VST3_HOSTED *hosted, const void *a, uint32_t alen) {
  hosted->send(hosted->send_ctx, DAW_VST3_REPLY, a, alen, NULL, 0);
}

static void get_state(DAW_VST3_HOSTED *hosted) {
  DAW_VST3_STREAM comp;
  DAW_VST3_STREAM ctl;

  daw_vst3_stream_init(&comp, NULL, 0);
  daw_vst3_stream_init(&ctl, NULL, 0);
  hosted->in.comp->lpVtbl->getState(hosted->in.comp, daw_vst3_stream(&comp));

  if (hosted->in.ctl_own) {
    hosted->in.ctl->lpVtbl->getState(hosted->in.ctl, daw_vst3_stream(&ctl));
  }

  /* past a message's limit: none sent, the DAW keeps the one it has */
  if ((uint64_t)comp.len + ctl.len + 8 > DAW_VST3_MSG_MAX) {
    fprintf(stderr, "ctui-daw-vst3: the state is too big to hand over\n");
    reply(hosted, NULL, 0);
    daw_vst3_stream_free(&comp);
    daw_vst3_stream_free(&ctl);

    return;
  }

  uint32_t len = (uint32_t)comp.len;
  uint32_t tl = (uint32_t)ctl.len;
  size_t count = 8 + (size_t)len + tl;
  uint8_t *blob = malloc(count);

  if (blob) {
    memcpy(blob, &len, 4);
    if (len) {
      memcpy(blob + 4, comp.data, len);
    }

    memcpy(blob + 4 + len, &tl, 4);
    if (tl) {
      memcpy(blob + 8 + len, ctl.data, tl);
    }
  }

  reply(hosted, blob, blob ? (uint32_t)count : 0);
  free(blob);
  daw_vst3_stream_free(&comp);
  daw_vst3_stream_free(&ctl);
}

/* VST3's order: the component's state, the controller told it, then the
 * controller's own */
static int set_state(DAW_VST3_HOSTED *hosted, const uint8_t *data,
                     uint32_t len) {
  uint32_t cluster;
  uint32_t tl;

  if (len < 8 || (memcpy(&cluster, data, 4), cluster > len - 8) ||
      (memcpy(&tl, data + 4 + cluster, 4), tl != len - 8 - cluster)) {
    return 0;
  }

  DAW_VST3_STREAM comp;
  daw_vst3_stream_init(&comp, data + 4, cluster);

  int ok = hosted->in.comp->lpVtbl->setState(
               hosted->in.comp, daw_vst3_stream(&comp)) == Steinberg_kResultOk;
  if (hosted->in.ctl) {
    comp.pos = 0;
    hosted->in.ctl->lpVtbl->setComponentState(hosted->in.ctl,
                                              daw_vst3_stream(&comp));

    if (hosted->in.ctl_own && tl) {
      DAW_VST3_STREAM ctl;
      daw_vst3_stream_init(&ctl, data + 8 + cluster, tl);
      hosted->in.ctl->lpVtbl->setState(hosted->in.ctl, daw_vst3_stream(&ctl));
      daw_vst3_stream_free(&ctl);
    }
  }

  daw_vst3_stream_free(&comp);
  /* offline, a while for a latency said after (Serum 2 asks from its
   * run loop): a render's plan aligns to the figure it finds once the
   * state's taken, and takes it once */
  if (hosted->shm->offline && hosted->idle) {
    hosted->idle(hosted, DAW_VST3_SETTLE_MS);
  }

  /* a latency the state moved (Multipass' bands, Snap Heap's snap-ins):
   * read again before the reply, not later from the edits' flush */
  if (atomic_exchange_explicit(&edits.relatch, 0, memory_order_acq_rel) ||
      hosted->in.proc->lpVtbl->getLatencySamples(hosted->in.proc) !=
          atomic_load_explicit(&hosted->shm->latency, memory_order_relaxed)) {
    relatch(hosted);
  }

  return ok;
}

static void get_params(DAW_VST3_HOSTED *hosted) {
  struct Steinberg_Vst_IEditController *controller = hosted->in.ctl;
  int32_t count =
      controller ? controller->lpVtbl->getParameterCount(controller) : 0;
  uint8_t *out = malloc(count > 0 ? (size_t)count * 12 : 1);
  uint32_t total = 0;

  for (int32_t i = 0; out && i < count; i++) {
    struct Steinberg_Vst_ParameterInfo pi;
    memset(&pi, 0, sizeof pi);

    if (controller->lpVtbl->getParameterInfo(controller, i, &pi) !=
        Steinberg_kResultOk) {
      continue;
    }

    double value = controller->lpVtbl->getParamNormalized(controller, pi.id);
    uint32_t id = pi.id;
    memcpy(out + total * 12, &id, 4);
    memcpy(out + total * 12 + 4, &value, 8);
    total++;
  }

  reply(hosted, out, out ? total * 12 : 0);
  free(out);
}

/* a value as the plugin writes it (getParamStringByValue) */
static void text(DAW_VST3_HOSTED *hosted, const uint8_t *data, uint32_t len) {
  char out[512] = "";
  uint32_t id;
  double value;

  if (hosted->in.ctl && len == 12) {
    memcpy(&id, data, 4);
    memcpy(&value, data + 4, 8);
    Steinberg_Vst_String128 string128;

    memset(string128, 0, sizeof string128);
    if (hosted->in.ctl->lpVtbl->getParamStringByValue(
            hosted->in.ctl, id, value, string128) == Steinberg_kResultOk) {
      daw_vst3_utf8(string128, 128, out, sizeof out);
    }
  }

  reply(hosted, out, (uint32_t)strlen(out));
}

/* a text the plugin reads as a value (getParamValueByString) */
static void parse(DAW_VST3_HOSTED *hosted, const uint8_t *data, uint32_t len) {
  double value = 0;
  int ok = 0;

  if (hosted->in.ctl && len >= 4) {
    uint32_t id;
    memcpy(&id, data, 4);

    Steinberg_Vst_String128 string128;
    daw_vst3_utf16((const char *)data + 4, string128,
                   128); /* NUL past len: recv's */
    ok = hosted->in.ctl->lpVtbl->getParamValueByString(
             hosted->in.ctl, id, string128, &value) == Steinberg_kResultOk &&
         value >= 0 && value <= 1;
  }

  reply(hosted, &value, ok ? sizeof value : 0);
}

void daw_vst3_core_request(DAW_VST3_HOSTED *hosted, uint32_t kind, void *data,
                           uint32_t len) {
  daw_vst3_core_sync(
      hosted); /* its values the processor's, before it's asked */
  if (kind == DAW_VST3_GET_STATE) {
    get_state(hosted);
  }

  else if (kind == DAW_VST3_GET_PARAMS) {
    get_params(hosted);
  }

  else if (kind == DAW_VST3_TEXT) {
    text(hosted, data, len);
  }

  else if (kind == DAW_VST3_PARSE) {
    parse(hosted, data, len);
  }

  else if (kind == DAW_VST3_SET_STATE) {
    uint32_t ok = (uint32_t)set_state(hosted, data, len);
    reply(hosted, &ok, sizeof ok);
  }

  else if (kind == DAW_VST3_SHOW_EDITOR && hosted->editor) {
    hosted->editor(hosted, data, len);
  }

  else if (kind == DAW_VST3_SHOW_EDITOR) {
    uint32_t open = 0;
    if (len >= 4) {
      memcpy(&open, data, 4);
    }

    uint32_t r[4] = {!open, 0, 0, 0}; /* closing one that isn't: done */
    const char *why = open ? "no editor here" : "";

    hosted->send(hosted->send_ctx, DAW_VST3_REPLY, r, sizeof r, why,
                 (uint32_t)strlen(why));
  }

  else {
    uint32_t no = 0;
    reply(hosted, &no, sizeof no);
  }
}
