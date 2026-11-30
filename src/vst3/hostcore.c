#include "hostcore.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io/plugins/vst3proto_kinds.h"

/* --- the controller kept up ----------------------------------------------- */

static int in_gesture(uint32_t id); /* the controller's edits' (below) */

static DAW_VST3_SYNC *sync_find(const DAW_VST3_HOSTED *h, uint32_t id) {
  const uint32_t mask = h->n_sync - 1;
  for (uint32_t i = (id * 2654435761u) & mask, n = 0;
       h->n_sync && n < h->n_sync; i = (i + 1) & mask, n++) {
    if (h->sync[i].key == id + 1) {
      return &h->sync[i];
    }
    if (!h->sync[i].key) {
      return NULL;
    }
  }
  return NULL;
}

/* the controller's parameters as slots (none: no controller) */
static int sync_init(DAW_VST3_HOSTED *h) {
  struct Steinberg_Vst_IEditController *c = h->in.ctl;
  int32_t n = c ? c->lpVtbl->getParameterCount(c) : 0;
  uint32_t cap = 16;
  while (n > 0 && cap < (uint32_t)n * 2) {
    cap *= 2;
  }
  h->sync = calloc(cap, sizeof(*h->sync));
  if (!h->sync) {
    return 0;
  }
  h->n_sync = cap;
  for (int32_t i = 0; i < n; i++) {
    struct Steinberg_Vst_ParameterInfo pi;
    memset(&pi, 0, sizeof pi);
    if (c->lpVtbl->getParameterInfo(c, i, &pi) != Steinberg_kResultOk ||
        sync_find(h, pi.id)) {
      continue;
    }
    for (uint32_t k = (pi.id * 2654435761u) & (cap - 1);;
         k = (k + 1) & (cap - 1)) {
      if (!h->sync[k].key) {
        h->sync[k].key = pi.id + 1;
        break;
      }
    }
  }
  return 1;
}

/* the process thread's: a value seen (no lock, no syscall) */
static void sync_put(DAW_VST3_HOSTED *h, uint32_t id, double v) {
  DAW_VST3_SYNC *s = sync_find(h, id);
  if (s) {
    uint64_t bits;
    memcpy(&bits, &v, sizeof bits);
    atomic_store_explicit(&s->bits, bits, memory_order_relaxed);
    atomic_store_explicit(&s->dirty, 1, memory_order_release);
  }
}

/* the main thread's: what changed since, told to the controller */
void daw_vst3_core_sync(DAW_VST3_HOSTED *h) {
  struct Steinberg_Vst_IEditController *c = h->in.ctl;
  for (uint32_t i = 0; c && i < h->n_sync; i++) {
    DAW_VST3_SYNC *s = &h->sync[i];
    if (s->key &&
        atomic_exchange_explicit(&s->dirty, 0, memory_order_acquire) &&
        !in_gesture(s->key - 1)) {
      uint64_t bits = atomic_load_explicit(&s->bits, memory_order_relaxed);
      double v;
      memcpy(&v, &bits, sizeof v);
      c->lpVtbl->setParamNormalized(c, s->key - 1, v);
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

static void edit(uint32_t kind, uint32_t id, double v) {
  pthread_mutex_lock(&edits.lock);
  if (kind == DAW_VST3_EV_PERFORM && edits.n &&
      edits.q[edits.n - 1].kind == kind && edits.q[edits.n - 1].id == id) {
    edits.q[edits.n - 1].value = v; /* a drag's steps: the latest */
  } else if (edits.n < EDITS) {
    edits.q[edits.n++] = (EDIT){kind, id, v};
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
static void relatch(DAW_VST3_HOSTED *h) {
  struct Steinberg_Vst_IComponent *c = h->in.comp;
  struct Steinberg_Vst_IAudioProcessor *p = h->in.proc;
  pthread_mutex_lock(&h->proc);
  p->lpVtbl->setProcessing(p, 0);
  c->lpVtbl->setActive(c, 0);
  c->lpVtbl->setActive(c, 1);
  const uint32_t latency = p->lpVtbl->getLatencySamples(p);
  const uint32_t tail = p->lpVtbl->getTailSamples(p);
  p->lpVtbl->setProcessing(p, 1);
  pthread_mutex_unlock(&h->proc);
  atomic_store_explicit(&h->shm->tail, tail, memory_order_relaxed);
  atomic_store_explicit(&h->shm->latency, latency, memory_order_release);
}

/* the main loop's: what came told to the DAW, the gestures kept */
void daw_vst3_core_flush(DAW_VST3_HOSTED *h) {
  EDIT q[EDITS];
  pthread_mutex_lock(&edits.lock);
  uint32_t n = edits.n;
  memcpy(q, edits.q, n * sizeof(*q));
  edits.n = 0;
  pthread_mutex_unlock(&edits.lock);
  /* offline a restart is the processing thread's, after the block that
   * asked and before it's answered (daw_vst3_core_settled): taken here,
   * the answer could beat the new figure (session 108: a render's first
   * question read 0 under wine, whose main loop wakes at once) */
  if (!h->shm->offline &&
      atomic_exchange_explicit(&edits.relatch, 0, memory_order_acq_rel)) {
    relatch(h);
  }
  for (uint32_t i = 0; i < n; i++) {
    uint8_t m[12];
    memcpy(m, &q[i].id, 4);
    memcpy(m + 4, &q[i].value, 8);
    h->send(h->send_ctx, q[i].kind, m,
            q[i].kind == DAW_VST3_EV_PERFORM ? 12 : 4, NULL, 0);
    if (q[i].kind == DAW_VST3_EV_BEGIN && !in_gesture(q[i].id) &&
        edits.n_gesture < GESTURES) {
      edits.gesture[edits.n_gesture++] = q[i].id;
    } else if (q[i].kind == DAW_VST3_EV_END) {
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
                                   Steinberg_Vst_ParamValue v) {
  (void)self;
  edit(DAW_VST3_EV_PERFORM, id, v < 0 ? 0 : v > 1 ? 1 : v);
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
  int n = 0;
  for (; x; x &= x - 1) {
    n++;
  }
  return n;
}

void daw_vst3_core_fail(DAW_VST3_HOSTED *h, const char *why) {
  snprintf(h->shm->error, sizeof h->shm->error, "%s", why);
  atomic_store_explicit(&h->shm->state, DAW_BRIDGE_FAILED,
                        memory_order_release);
}

/* the buses arranged -- stereo where the plugin takes it, its own
 * arrangement otherwise -- activated, their channels in the block */
static int arrange(DAW_VST3_HOSTED *h, char *err, size_t cap) {
  struct Steinberg_Vst_IComponent *c = h->in.comp;
  struct Steinberg_Vst_IAudioProcessor *p = h->in.proc;
  int32_t ni = c->lpVtbl->getBusCount(c, Steinberg_Vst_MediaTypes_kAudio,
                                      Steinberg_Vst_BusDirections_kInput);
  int32_t no = c->lpVtbl->getBusCount(c, Steinberg_Vst_MediaTypes_kAudio,
                                      Steinberg_Vst_BusDirections_kOutput);
  if (ni < 0 || no < 0 || ni > DAW_VST3_BUSES || no > DAW_VST3_BUSES) {
    snprintf(err, cap, "%d inputs and %d outputs: past %d", ni, no,
             DAW_VST3_BUSES);
    return 0;
  }
  h->n_in = ni;
  h->n_out = no;
  Steinberg_Vst_SpeakerArrangement a_in[DAW_VST3_BUSES], a_out[DAW_VST3_BUSES];
  for (int dir = 0; dir < 2; dir++) {
    int32_t n = dir ? no : ni;
    Steinberg_Vst_SpeakerArrangement *a = dir ? a_out : a_in;
    for (int32_t i = 0; i < n; i++) {
      struct Steinberg_Vst_BusInfo bi;
      memset(&bi, 0, sizeof bi);
      c->lpVtbl->getBusInfo(c, Steinberg_Vst_MediaTypes_kAudio, dir, i, &bi);
      a[i] = bi.channelCount == 1 ? Steinberg_Vst_SpeakerArr_kMono
                                  : Steinberg_Vst_SpeakerArr_kStereo;
    }
  }
  /* refused: the plugin's own arrangements stand */
  p->lpVtbl->setBusArrangements(p, a_in, ni, a_out, no);
  for (int dir = 0; dir < 2; dir++) {
    int32_t n = dir ? no : ni;
    for (int32_t i = 0; i < n; i++) {
      Steinberg_Vst_SpeakerArrangement a = 0;
      int ch;
      if (p->lpVtbl->getBusArrangement(p, dir, i, &a) == Steinberg_kResultOk) {
        ch = popcount64(a);
      } else {
        struct Steinberg_Vst_BusInfo bi;
        memset(&bi, 0, sizeof bi);
        c->lpVtbl->getBusInfo(c, Steinberg_Vst_MediaTypes_kAudio, dir, i, &bi);
        ch = bi.channelCount;
      }
      if (ch < 0 || ch > DAW_BRIDGE_CHANNELS) {
        snprintf(err, cap, "a bus of %d channels: past %d", ch,
                 DAW_BRIDGE_CHANNELS);
        return 0;
      }
      (dir ? h->outs : h->ins)[i].numChannels = ch;
      if (i < DAW_MAX_BUSES) {
        (dir ? h->shm->out_ch : h->shm->in_ch)[i] = (uint32_t)ch;
      }
      c->lpVtbl->activateBus(c, Steinberg_Vst_MediaTypes_kAudio, dir, i,
                             i < DAW_MAX_BUSES);
    }
  }
  if ((ni > DAW_MAX_BUSES || no > DAW_MAX_BUSES) &&
      !(h->spare = calloc((size_t)h->shm->max_block * DAW_BRIDGE_CHANNELS * 2,
                          sizeof(float)))) {
    snprintf(err, cap, "out of memory");
    return 0;
  }
  int32_t ne = c->lpVtbl->getBusCount(c, Steinberg_Vst_MediaTypes_kEvent,
                                      Steinberg_Vst_BusDirections_kInput);
  if (ne > 0) {
    c->lpVtbl->activateBus(c, Steinberg_Vst_MediaTypes_kEvent,
                           Steinberg_Vst_BusDirections_kInput, 0, 1);
  }
  h->shm->n_in = (uint32_t)(ni < DAW_MAX_BUSES ? ni : DAW_MAX_BUSES);
  h->shm->n_out = (uint32_t)(no < DAW_MAX_BUSES ? no : DAW_MAX_BUSES);
  const size_t spare = (size_t)h->shm->max_block * DAW_BRIDGE_CHANNELS;
  for (int32_t i = 0; i < ni; i++) {
    for (int32_t k = 0; k < h->ins[i].numChannels; k++) {
      h->in_ptr[i][k] = i < DAW_MAX_BUSES
                            ? daw_bridge_in(h->shm, (uint32_t)i, (uint32_t)k)
                            : h->spare + (size_t)k * h->shm->max_block;
    }
    h->ins[i].Steinberg_Vst_AudioBusBuffers_channelBuffers32 = h->in_ptr[i];
  }
  for (int32_t i = 0; i < no; i++) {
    for (int32_t k = 0; k < h->outs[i].numChannels; k++) {
      h->out_ptr[i][k] = i < DAW_MAX_BUSES
                             ? daw_bridge_out(h->shm, (uint32_t)i, (uint32_t)k)
                             : h->spare + spare + (size_t)k * h->shm->max_block;
    }
    h->outs[i].Steinberg_Vst_AudioBusBuffers_channelBuffers32 = h->out_ptr[i];
  }
  return 1;
}

int daw_vst3_core_start(DAW_VST3_HOSTED *h, char *err, size_t cap) {
  /* the notes, and the expressions each fanned out to a chord's copies */
  if (!sync_init(h) ||
      !daw_vst3_events_init(&h->events,
                            DAW_BRIDGE_NOTES + 2 * DAW_BRIDGE_EVENTS) ||
      !daw_vst3_events_init(&h->out_events, 1024) ||
      !daw_vst3_changes_init(&h->changes, DAW_BRIDGE_CHANGES, 64) ||
      !daw_vst3_changes_init(&h->out_changes, 256, 64)) {
    snprintf(err, cap, "out of memory");
    return 0;
  }
  daw_vst3_nx_ask(&h->nx, h->in.ctl);
  struct Steinberg_Vst_IComponent *c = h->in.comp;
  struct Steinberg_Vst_IAudioProcessor *p = h->in.proc;
  if (!arrange(h, err, cap)) {
    return 0;
  }
  if (p->lpVtbl->canProcessSampleSize(
          p, Steinberg_Vst_SymbolicSampleSizes_kSample32) !=
      Steinberg_kResultOk) {
    snprintf(err, cap, "no 32-bit processing");
    return 0;
  }
  struct Steinberg_Vst_ProcessSetup su = {
      h->shm->offline ? Steinberg_Vst_ProcessModes_kOffline
                      : Steinberg_Vst_ProcessModes_kRealtime,
      Steinberg_Vst_SymbolicSampleSizes_kSample32,
      (Steinberg_int32)h->shm->max_block, (double)h->shm->rate};
  if (p->lpVtbl->setupProcessing(p, &su) != Steinberg_kResultOk) {
    snprintf(err, cap, "its setupProcessing refused %u Hz, %u frames",
             h->shm->rate, h->shm->max_block);
    return 0;
  }
  if (c->lpVtbl->setActive(c, 1) != Steinberg_kResultOk) {
    snprintf(err, cap, "it wouldn't activate");
    return 0;
  }
  atomic_store_explicit(&h->shm->latency, p->lpVtbl->getLatencySamples(p),
                        memory_order_relaxed);
  atomic_store_explicit(&h->shm->tail, p->lpVtbl->getTailSamples(p),
                        memory_order_relaxed);
  /* kNotImplemented is all right: setProcessing is optional for some */
  p->lpVtbl->setProcessing(p, 1);
  return 1;
}

void daw_vst3_core_stop(DAW_VST3_HOSTED *h) {
  h->in.proc->lpVtbl->setProcessing(h->in.proc, 0);
  h->in.comp->lpVtbl->setActive(h->in.comp, 0);
  daw_vst3_instance_close(&h->in);
  daw_vst3_events_free(&h->events);
  daw_vst3_events_free(&h->out_events);
  daw_vst3_changes_free(&h->changes);
  daw_vst3_changes_free(&h->out_changes);
  free(h->sync);
  h->sync = NULL;
  free(h->spare);
  h->spare = NULL;
}

/* --- processing ----------------------------------------------------------- */

static void context(DAW_VST3_HOSTED *h) {
  const DAW_TRANSPORT *t = &h->shm->transport;
  struct Steinberg_Vst_ProcessContext *x = &h->ctx;
  memset(x, 0, sizeof(*x));
  x->sampleRate = h->shm->rate;
  x->projectTimeSamples = t->frame;
  x->continousTimeSamples = t->frame;
  x->state = Steinberg_Vst_ProcessContext_StatesAndFlags_kContTimeValid;
  if (t->rate) {
    x->state |=
        Steinberg_Vst_ProcessContext_StatesAndFlags_kTempoValid |
        Steinberg_Vst_ProcessContext_StatesAndFlags_kProjectTimeMusicValid |
        Steinberg_Vst_ProcessContext_StatesAndFlags_kTimeSigValid |
        Steinberg_Vst_ProcessContext_StatesAndFlags_kBarPositionValid;
    x->tempo = t->bpm;
    x->projectTimeMusic = t->beat;
    x->timeSigNumerator =
        (Steinberg_int32)(t->beats_per_bar ? t->beats_per_bar : 4);
    x->timeSigDenominator = 4;
    long bar = (long)(t->beat / x->timeSigNumerator);
    if ((double)bar * x->timeSigNumerator > t->beat) {
      bar--; /* before the start: floor, not toward 0 */
    }
    x->barPositionMusic = (double)bar * x->timeSigNumerator;
    if (t->beat_unit) { /* the engine's: the meter's own bar */
      x->timeSigDenominator = (Steinberg_int32)t->beat_unit;
      x->barPositionMusic = t->bar_beat;
    }
  }
  if (t->playing) {
    x->state |= Steinberg_Vst_ProcessContext_StatesAndFlags_kPlaying;
  }
  if (t->recording) {
    x->state |= Steinberg_Vst_ProcessContext_StatesAndFlags_kRecording;
  }
}

void daw_vst3_core_settled(DAW_VST3_HOSTED *h) {
  if (h->shm->offline &&
      (atomic_exchange_explicit(&edits.relatch, 0, memory_order_acq_rel) ||
       h->in.proc->lpVtbl->getLatencySamples(h->in.proc) !=
           atomic_load_explicit(&h->shm->latency, memory_order_relaxed))) {
    relatch(h);
  }
}

/* m8b: the notes the plugin sent into the block's answer, in offset
 * order (a plugin's order kept at one offset); past its room, dropped */
static void out_notes(DAW_VST3_HOSTED *h, uint32_t frames) {
  DAW_BRIDGE_SHM *s = h->shm;
  uint32_t n = 0;
  for (int32_t i = 0; i < h->out_events.n && n < DAW_BRIDGE_NOTES; i++) {
    const struct Steinberg_Vst_Event *e = &h->out_events.ev[i];
    const int on = e->type == Steinberg_Vst_Event_EventTypes_kNoteOnEvent;
    if (!on && e->type != Steinberg_Vst_Event_EventTypes_kNoteOffEvent) {
      continue;
    }
    const int16_t pitch = on ? e->Steinberg_Vst_Event_noteOn.pitch
                             : e->Steinberg_Vst_Event_noteOff.pitch;
    float vel = on ? e->Steinberg_Vst_Event_noteOn.velocity
                   : e->Steinberg_Vst_Event_noteOff.velocity;
    if (pitch < 0 || pitch > 127) {
      continue;
    }
    if (on && !(vel > 0.0f)) {
      vel = 0.0f; /* VST3's on at 0 is still an on: kept one */
    }
    uint32_t at = e->sampleOffset > 0 ? (uint32_t)e->sampleOffset : 0;
    at = at < frames ? at : (frames ? frames - 1 : 0);
    uint32_t k = n++;
    while (k > 0 && s->out_notes[k - 1].offset > at) {
      s->out_notes[k] = s->out_notes[k - 1];
      k--;
    }
    s->out_notes[k] = (DAW_NOTE_AT){at, {(uint8_t)on, (uint8_t)pitch, vel, 0}};
  }
  s->n_out_notes = n;
}

void daw_vst3_core_process(DAW_VST3_HOSTED *h) {
  DAW_BRIDGE_SHM *s = h->shm;
  const uint32_t frames = s->frames <= s->max_block ? s->frames : s->max_block;
  daw_vst3_changes_from(&h->changes, s);
  daw_vst3_events_from(&h->events, s, &h->nx, &h->changes);
  h->out_events.n = 0;
  daw_vst3_changes_clear(&h->out_changes);
  context(h);
  for (int32_t i = 0; i < (int32_t)s->n_in; i++) {
    /* an input the plan doesn't route reads silence, and says so */
    h->ins[i].silenceFlags =
        s->in_active[i]
            ? 0
            : (s->in_ch[i] >= 64 ? ~0ull : (1ull << s->in_ch[i]) - 1);
    if (!s->in_active[i]) {
      for (uint32_t k = 0; k < s->in_ch[i]; k++) {
        memset(h->in_ptr[i][k], 0, frames * sizeof(float));
      }
    }
  }
  for (int32_t i = 0; i < h->n_out; i++) {
    h->outs[i].silenceFlags = 0;
  }
  struct Steinberg_Vst_ProcessData d = {
      s->offline ? Steinberg_Vst_ProcessModes_kOffline
                 : Steinberg_Vst_ProcessModes_kRealtime,
      Steinberg_Vst_SymbolicSampleSizes_kSample32,
      (Steinberg_int32)frames,
      h->n_in,
      h->n_out,
      h->ins,
      h->outs,
      (struct Steinberg_Vst_IParameterChanges *)&h->changes,
      (struct Steinberg_Vst_IParameterChanges *)&h->out_changes,
      (struct Steinberg_Vst_IEventList *)&h->events,
      (struct Steinberg_Vst_IEventList *)&h->out_events,
      &h->ctx};
  h->in.proc->lpVtbl->process(h->in.proc, &d);
  for (int32_t i = 0; i < (int32_t)s->n_out; i++) {
    s->out_silence[i] = h->outs[i].silenceFlags;
  }
  out_notes(h, frames);
  /* what the controller hasn't seen: the DAW's changes, the processor's
   * own (each queue's last point) */
  const uint32_t nc =
      s->n_changes <= DAW_BRIDGE_CHANGES ? s->n_changes : DAW_BRIDGE_CHANGES;
  for (uint32_t i = 0; i < nc; i++) {
    sync_put(h, s->changes[i].id, s->changes[i].value);
  }
  for (int32_t q = 0; q < h->out_changes.n; q++) {
    const DAW_VST3_QUEUE *o = &h->out_changes.q[q];
    if (o->n > 0) {
      sync_put(h, o->id, o->value[o->n - 1]);
    }
  }
}

/* --- the control channel ------------------------------------------------- */

static void reply(DAW_VST3_HOSTED *h, const void *a, uint32_t alen) {
  h->send(h->send_ctx, DAW_VST3_REPLY, a, alen, NULL, 0);
}

static void get_state(DAW_VST3_HOSTED *h) {
  DAW_VST3_STREAM comp, ctl;
  daw_vst3_stream_init(&comp, NULL, 0);
  daw_vst3_stream_init(&ctl, NULL, 0);
  h->in.comp->lpVtbl->getState(h->in.comp, daw_vst3_stream(&comp));
  if (h->in.ctl_own) {
    h->in.ctl->lpVtbl->getState(h->in.ctl, daw_vst3_stream(&ctl));
  }
  /* past a message's limit: none sent, the DAW keeps the one it has */
  if ((uint64_t)comp.len + ctl.len + 8 > DAW_VST3_MSG_MAX) {
    fprintf(stderr, "ctui-daw-vst3: the state is too big to hand over\n");
    reply(h, NULL, 0);
    daw_vst3_stream_free(&comp);
    daw_vst3_stream_free(&ctl);
    return;
  }
  uint32_t cl = (uint32_t)comp.len, tl = (uint32_t)ctl.len;
  size_t n = 8 + (size_t)cl + tl;
  uint8_t *blob = malloc(n);
  if (blob) {
    memcpy(blob, &cl, 4);
    if (cl) {
      memcpy(blob + 4, comp.data, cl);
    }
    memcpy(blob + 4 + cl, &tl, 4);
    if (tl) {
      memcpy(blob + 8 + cl, ctl.data, tl);
    }
  }
  reply(h, blob, blob ? (uint32_t)n : 0);
  free(blob);
  daw_vst3_stream_free(&comp);
  daw_vst3_stream_free(&ctl);
}

/* VST3's order: the component's state, the controller told it, then the
 * controller's own */
static int set_state(DAW_VST3_HOSTED *h, const uint8_t *d, uint32_t len) {
  uint32_t cl, tl;
  if (len < 8 || (memcpy(&cl, d, 4), cl > len - 8) ||
      (memcpy(&tl, d + 4 + cl, 4), tl != len - 8 - cl)) {
    return 0;
  }
  DAW_VST3_STREAM comp;
  daw_vst3_stream_init(&comp, d + 4, cl);
  int ok = h->in.comp->lpVtbl->setState(h->in.comp, daw_vst3_stream(&comp)) ==
           Steinberg_kResultOk;
  if (h->in.ctl) {
    comp.pos = 0;
    h->in.ctl->lpVtbl->setComponentState(h->in.ctl, daw_vst3_stream(&comp));
    if (h->in.ctl_own && tl) {
      DAW_VST3_STREAM ctl;
      daw_vst3_stream_init(&ctl, d + 8 + cl, tl);
      h->in.ctl->lpVtbl->setState(h->in.ctl, daw_vst3_stream(&ctl));
      daw_vst3_stream_free(&ctl);
    }
  }
  daw_vst3_stream_free(&comp);
  /* offline, a while for a latency said after (Serum 2 asks from its
   * run loop): a render's plan aligns to the figure it finds once the
   * state's taken, and takes it once */
  if (h->shm->offline && h->idle) {
    h->idle(h, DAW_VST3_SETTLE_MS);
  }
  /* a latency the state moved (Multipass' bands, Snap Heap's snap-ins):
   * read again before the reply, not later from the edits' flush */
  if (atomic_exchange_explicit(&edits.relatch, 0, memory_order_acq_rel) ||
      h->in.proc->lpVtbl->getLatencySamples(h->in.proc) !=
          atomic_load_explicit(&h->shm->latency, memory_order_relaxed)) {
    relatch(h);
  }
  return ok;
}

static void get_params(DAW_VST3_HOSTED *h) {
  struct Steinberg_Vst_IEditController *c = h->in.ctl;
  int32_t n = c ? c->lpVtbl->getParameterCount(c) : 0;
  uint8_t *out = malloc(n > 0 ? (size_t)n * 12 : 1);
  uint32_t k = 0;
  for (int32_t i = 0; out && i < n; i++) {
    struct Steinberg_Vst_ParameterInfo pi;
    memset(&pi, 0, sizeof pi);
    if (c->lpVtbl->getParameterInfo(c, i, &pi) != Steinberg_kResultOk) {
      continue;
    }
    double v = c->lpVtbl->getParamNormalized(c, pi.id);
    uint32_t id = pi.id;
    memcpy(out + k * 12, &id, 4);
    memcpy(out + k * 12 + 4, &v, 8);
    k++;
  }
  reply(h, out, out ? k * 12 : 0);
  free(out);
}

/* a value as the plugin writes it (getParamStringByValue) */
static void text(DAW_VST3_HOSTED *h, const uint8_t *d, uint32_t len) {
  char out[512] = "";
  uint32_t id;
  double v;
  if (h->in.ctl && len == 12) {
    memcpy(&id, d, 4);
    memcpy(&v, d + 4, 8);
    Steinberg_Vst_String128 s;
    memset(s, 0, sizeof s);
    if (h->in.ctl->lpVtbl->getParamStringByValue(h->in.ctl, id, v, s) ==
        Steinberg_kResultOk) {
      daw_vst3_utf8(s, 128, out, sizeof out);
    }
  }
  reply(h, out, (uint32_t)strlen(out));
}

/* a text the plugin reads as a value (getParamValueByString) */
static void parse(DAW_VST3_HOSTED *h, const uint8_t *d, uint32_t len) {
  double v = 0;
  int ok = 0;
  if (h->in.ctl && len >= 4) {
    uint32_t id;
    memcpy(&id, d, 4);
    Steinberg_Vst_String128 s;
    daw_vst3_utf16((const char *)d + 4, s, 128); /* NUL past len: recv's */
    ok = h->in.ctl->lpVtbl->getParamValueByString(h->in.ctl, id, s, &v) ==
             Steinberg_kResultOk &&
         v >= 0 && v <= 1;
  }
  reply(h, &v, ok ? sizeof v : 0);
}

void daw_vst3_core_request(DAW_VST3_HOSTED *h, uint32_t kind, void *data,
                           uint32_t len) {
  daw_vst3_core_sync(h); /* its values the processor's, before it's asked */
  if (kind == DAW_VST3_GET_STATE) {
    get_state(h);
  } else if (kind == DAW_VST3_GET_PARAMS) {
    get_params(h);
  } else if (kind == DAW_VST3_TEXT) {
    text(h, data, len);
  } else if (kind == DAW_VST3_PARSE) {
    parse(h, data, len);
  } else if (kind == DAW_VST3_SET_STATE) {
    uint32_t ok = (uint32_t)set_state(h, data, len);
    reply(h, &ok, sizeof ok);
  } else if (kind == DAW_VST3_SHOW_EDITOR && h->editor) {
    h->editor(h, data, len);
  } else if (kind == DAW_VST3_SHOW_EDITOR) {
    uint32_t open = 0;
    if (len >= 4) {
      memcpy(&open, data, 4);
    }
    uint32_t r[4] = {!open, 0, 0, 0}; /* closing one that isn't: done */
    const char *why = open ? "no editor here" : "";
    h->send(h->send_ctx, DAW_VST3_REPLY, r, sizeof r, why,
            (uint32_t)strlen(why));
  } else {
    uint32_t no = 0;
    reply(h, &no, sizeof no);
  }
}
