#define _GNU_SOURCE

#include "hosting.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__SSE__)
#include <xmmintrin.h>
#endif

#include "editor.h"
#include "engine/bridge.h"
#include "io/futex.h"
#include "io/vst3proto.h"
#include "lists.h"
#include "module.h"
#include "runloop.h"

/* a parameter's latest value for the controller (d6d): the processor's
 * changes, as the process thread saw them, handed to the controller on
 * the main thread -- so the editor shows what the DAW set. Open
 * addressing by id + 1, made before processing starts */
typedef struct {
  uint32_t key; /* id + 1, 0 empty */
  _Atomic uint64_t bits;
  _Atomic uint32_t dirty;
} SYNC;

#define EDIT_TICK_MS 30 /* the controller told what changed, an editor open */

typedef struct {
  DAW_BRIDGE_SHM *shm;
  DAW_VST3_INSTANCE in;
  DAW_VST3_EVENTS events, out_events;
  DAW_VST3_CHANGES changes, out_changes;
  struct Steinberg_Vst_AudioBusBuffers ins[DAW_MAX_BUSES], outs[DAW_MAX_BUSES];
  float *in_ptr[DAW_MAX_BUSES][DAW_BRIDGE_CHANNELS];
  float *out_ptr[DAW_MAX_BUSES][DAW_BRIDGE_CHANNELS];
  struct Steinberg_Vst_ProcessContext ctx;
  int32_t n_in, n_out; /* the plugin's audio buses (all are activated) */
  SYNC *sync;
  uint32_t n_sync; /* a power of two */
  DAW_VST3_EDITOR *editor;
  /* held by the process thread around a block, by the main thread
   * while it restarts the processing (d9c: a latency change) */
  pthread_mutex_t proc;
} HOST;

/* --- the controller kept up ----------------------------------------------- */

static int in_gesture(uint32_t id); /* the controller's edits' (below) */

static SYNC *sync_find(const HOST *h, uint32_t id) {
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
static int sync_init(HOST *h) {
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
static void sync_put(HOST *h, uint32_t id, double v) {
  SYNC *s = sync_find(h, id);
  if (s) {
    uint64_t bits;
    memcpy(&bits, &v, sizeof bits);
    atomic_store_explicit(&s->bits, bits, memory_order_relaxed);
    atomic_store_explicit(&s->dirty, 1, memory_order_release);
  }
}

/* the main thread's: what changed since, told to the controller */
static void sync_controller(HOST *h) {
  struct Steinberg_Vst_IEditController *c = h->in.ctl;
  for (uint32_t i = 0; c && i < h->n_sync; i++) {
    SYNC *s = &h->sync[i];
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
 * a pipe waking the loop. One instance a process: the handler's state
 * is the process's */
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
  int wake[2]; /* the pipe: written past an edit, read by the loop */
  /* the parameters in a gesture now (the main loop's): their values not
   * echoed back to the controller meanwhile, as they'd lag the hand */
  uint32_t gesture[GESTURES];
  uint32_t n_gesture;
  /* a restart asked for (kLatencyChanged): the main loop's to do */
  _Atomic uint32_t relatch;
} edits = {.lock = PTHREAD_MUTEX_INITIALIZER, .wake = {-1, -1}};

static void edit(uint32_t kind, uint32_t id, double v) {
  pthread_mutex_lock(&edits.lock);
  if (kind == DAW_VST3_EV_PERFORM && edits.n &&
      edits.q[edits.n - 1].kind == kind && edits.q[edits.n - 1].id == id) {
    edits.q[edits.n - 1].value = v; /* a drag's steps: the latest */
  } else if (edits.n < EDITS) {
    edits.q[edits.n++] = (EDIT){kind, id, v};
  }
  pthread_mutex_unlock(&edits.lock);
  if (edits.wake[1] >= 0) {
    ssize_t r = write(edits.wake[1], "", 1); /* full: already woken */
    (void)r;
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

/* the main loop's: what came told to the DAW, the gestures kept */
static void edits_flush(int fd) {
  char buf[256];
  while (read(edits.wake[0], buf, sizeof buf) > 0) {
  }
  EDIT q[EDITS];
  pthread_mutex_lock(&edits.lock);
  uint32_t n = edits.n;
  memcpy(q, edits.q, n * sizeof(*q));
  edits.n = 0;
  pthread_mutex_unlock(&edits.lock);
  for (uint32_t i = 0; i < n; i++) {
    uint8_t m[12];
    memcpy(m, &q[i].id, 4);
    memcpy(m + 4, &q[i].value, 8);
    daw_vst3_send(fd, q[i].kind, m, q[i].kind == DAW_VST3_EV_PERFORM ? 12 : 4,
                  NULL, 0);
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

/* --- setting up ----------------------------------------------------------- */

static int popcount64(uint64_t x) {
  int n = 0;
  for (; x; x &= x - 1) {
    n++;
  }
  return n;
}

static void fail(HOST *h, const char *why) {
  snprintf(h->shm->error, sizeof h->shm->error, "%s", why);
  atomic_store_explicit(&h->shm->state, DAW_BRIDGE_FAILED,
                        memory_order_release);
  daw_futex_wake(&h->shm->state);
}

/* the buses arranged -- stereo where the plugin takes it, its own
 * arrangement otherwise -- activated, their channels in the block */
static int arrange(HOST *h, char *err, size_t cap) {
  struct Steinberg_Vst_IComponent *c = h->in.comp;
  struct Steinberg_Vst_IAudioProcessor *p = h->in.proc;
  int32_t ni = c->lpVtbl->getBusCount(c, Steinberg_Vst_MediaTypes_kAudio,
                                      Steinberg_Vst_BusDirections_kInput);
  int32_t no = c->lpVtbl->getBusCount(c, Steinberg_Vst_MediaTypes_kAudio,
                                      Steinberg_Vst_BusDirections_kOutput);
  if (ni < 0 || no < 0 || ni > DAW_MAX_BUSES || no > DAW_MAX_BUSES) {
    snprintf(err, cap, "%d inputs and %d outputs: past %d", ni, no,
             DAW_MAX_BUSES);
    return 0;
  }
  h->n_in = ni;
  h->n_out = no;
  Steinberg_Vst_SpeakerArrangement a_in[DAW_MAX_BUSES], a_out[DAW_MAX_BUSES];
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
      (dir ? h->shm->out_ch : h->shm->in_ch)[i] = (uint32_t)ch;
      c->lpVtbl->activateBus(c, Steinberg_Vst_MediaTypes_kAudio, dir, i, 1);
    }
  }
  int32_t ne = c->lpVtbl->getBusCount(c, Steinberg_Vst_MediaTypes_kEvent,
                                      Steinberg_Vst_BusDirections_kInput);
  if (ne > 0) {
    c->lpVtbl->activateBus(c, Steinberg_Vst_MediaTypes_kEvent,
                           Steinberg_Vst_BusDirections_kInput, 0, 1);
  }
  h->shm->n_in = (uint32_t)ni;
  h->shm->n_out = (uint32_t)no;
  for (int32_t i = 0; i < ni; i++) {
    h->ins[i].numChannels = (int32_t)h->shm->in_ch[i];
    for (uint32_t k = 0; k < h->shm->in_ch[i]; k++) {
      h->in_ptr[i][k] = daw_bridge_in(h->shm, (uint32_t)i, k);
    }
    h->ins[i].Steinberg_Vst_AudioBusBuffers_channelBuffers32 = h->in_ptr[i];
  }
  for (int32_t i = 0; i < no; i++) {
    h->outs[i].numChannels = (int32_t)h->shm->out_ch[i];
    for (uint32_t k = 0; k < h->shm->out_ch[i]; k++) {
      h->out_ptr[i][k] = daw_bridge_out(h->shm, (uint32_t)i, k);
    }
    h->outs[i].Steinberg_Vst_AudioBusBuffers_channelBuffers32 = h->out_ptr[i];
  }
  return 1;
}

static int start(HOST *h, char *err, size_t cap) {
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

/* --- processing ----------------------------------------------------------- */

static void context(HOST *h) {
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

static void process(HOST *h) {
  DAW_BRIDGE_SHM *s = h->shm;
  const uint32_t frames = s->frames <= s->max_block ? s->frames : s->max_block;
  daw_vst3_events_from(&h->events, s);
  daw_vst3_changes_from(&h->changes, s);
  h->out_events.n = 0;
  daw_vst3_changes_clear(&h->out_changes);
  context(h);
  for (int32_t i = 0; i < h->n_in; i++) {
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
  for (int32_t i = 0; i < h->n_out; i++) {
    s->out_silence[i] = h->outs[i].silenceFlags;
  }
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

/* the plugin's latency changed (restartComponent's kLatencyChanged): its
 * processing restarted, as VST3 asks -- deactivated, activated -- and
 * the figure read again, for the DAW's plan to align to (d9c). A block
 * coming meanwhile waits (late: the bridge's deadline, its events kept);
 * the figures are told once it can go on. */
static void relatch(HOST *h) {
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

static void *process_thread(void *arg) {
  HOST *h = arg;
  DAW_BRIDGE_SHM *s = h->shm;
#if defined(__SSE__)
  _mm_setcsr(_mm_getcsr() | 0x8040); /* FTZ, DAZ: as the engine's thread */
#endif
  struct sched_param sp = {.sched_priority = 70};
  pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp); /* or not */
  uint32_t seen = atomic_load_explicit(&s->done, memory_order_relaxed);
  for (;;) {
    uint32_t r = atomic_load_explicit(&s->request, memory_order_acquire);
    if (atomic_load_explicit(&s->state, memory_order_acquire) ==
        DAW_BRIDGE_QUIT) {
      break;
    }
    if (r == seen) {
      daw_futex_wait(&s->request, seen, NULL);
      continue;
    }
    pthread_mutex_lock(&h->proc); /* a restart's: the block late */
    process(h);
    pthread_mutex_unlock(&h->proc);
    seen = r;
    atomic_store_explicit(&s->done, r, memory_order_release);
    daw_futex_wake(&s->done);
  }
  return NULL;
}

/* --- the control channel ------------------------------------------------- */

static void get_state(HOST *h, int fd) {
  DAW_VST3_STREAM comp, ctl;
  daw_vst3_stream_init(&comp, NULL, 0);
  daw_vst3_stream_init(&ctl, NULL, 0);
  h->in.comp->lpVtbl->getState(h->in.comp, daw_vst3_stream(&comp));
  if (h->in.ctl_own) {
    h->in.ctl->lpVtbl->getState(h->in.ctl, daw_vst3_stream(&ctl));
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
  daw_vst3_send(fd, DAW_VST3_REPLY, blob, blob ? (uint32_t)n : 0, NULL, 0);
  free(blob);
  daw_vst3_stream_free(&comp);
  daw_vst3_stream_free(&ctl);
}

/* VST3's order: the component's state, the controller told it, then the
 * controller's own */
static int set_state(HOST *h, const uint8_t *d, uint32_t len) {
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
  return ok;
}

static void get_params(HOST *h, int fd) {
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
  daw_vst3_send(fd, DAW_VST3_REPLY, out, out ? k * 12 : 0, NULL, 0);
  free(out);
}

/* a value as the plugin writes it (getParamStringByValue) */
static void text(HOST *h, int fd, const uint8_t *d, uint32_t len) {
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
  daw_vst3_send(fd, DAW_VST3_REPLY, out, (uint32_t)strlen(out), NULL, 0);
}

/* a text the plugin reads as a value (getParamValueByString) */
static void parse(HOST *h, int fd, const uint8_t *d, uint32_t len) {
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
  daw_vst3_send(fd, DAW_VST3_REPLY, &v, ok ? sizeof v : 0, NULL, 0);
}

/* the editor shown (u32 1, the title) or closed (u32 0) */
static void editor(HOST *h, int fd, const uint8_t *d, uint32_t len) {
  uint32_t open = 0;
  char err[256] = "";
  if (len >= 4) {
    memcpy(&open, d, 4);
  }
  if (open && !h->editor) {
    sync_controller(h); /* it opens on the values the DAW set */
    h->editor = daw_vst3_editor_open(
        h->in.ctl, len > 4 ? (const char *)d + 4 : "ctui-daw", err, sizeof err);
  } else if (!open && h->editor) {
    daw_vst3_editor_close(h->editor);
    h->editor = NULL;
  }
  uint32_t r[4] = {open ? h->editor != NULL : 1, 0, 0, 0};
  if (h->editor) {
    int w, ht;
    daw_vst3_editor_size(h->editor, &w, &ht);
    r[1] = (uint32_t)w;
    r[2] = (uint32_t)ht;
    r[3] = daw_vst3_editor_window(h->editor);
  }
  daw_vst3_send(fd, DAW_VST3_REPLY, r, sizeof r, err, (uint32_t)strlen(err));
}

/* one request answered */
static void request(HOST *h, int fd, uint32_t kind, void *data, uint32_t len) {
  sync_controller(h); /* its values the processor's, before it's asked */
  {
    if (kind == DAW_VST3_GET_STATE) {
      get_state(h, fd);
    } else if (kind == DAW_VST3_GET_PARAMS) {
      get_params(h, fd);
    } else if (kind == DAW_VST3_TEXT) {
      text(h, fd, data, len);
    } else if (kind == DAW_VST3_PARSE) {
      parse(h, fd, data, len);
    } else if (kind == DAW_VST3_SET_STATE) {
      uint32_t ok = (uint32_t)set_state(h, data, len);
      daw_vst3_send(fd, DAW_VST3_REPLY, &ok, sizeof ok, NULL, 0);
    } else if (kind == DAW_VST3_SHOW_EDITOR) {
      editor(h, fd, data, len);
    } else {
      uint32_t no = 0;
      daw_vst3_send(fd, DAW_VST3_REPLY, &no, sizeof no, NULL, 0);
    }
  }
}

/* the main loop: the DAW's requests, the plugin's fds and timers (its
 * run loop's, an editor open or not), with an editor open its window and
 * the controller kept up every tick -- until QUIT or the socket closes */
static void serve(HOST *h, int fd) {
  struct pollfd p[3 + 64];
  while (atomic_load_explicit(&h->shm->state, memory_order_acquire) !=
         DAW_BRIDGE_QUIT) {
    int n = 2, timeout = -1;
    p[0] = (struct pollfd){fd, POLLIN, 0};
    p[1] = (struct pollfd){edits.wake[0], POLLIN, 0};
    if (h->editor) {
      timeout = EDIT_TICK_MS;
      p[n++] = (struct pollfd){daw_vst3_editor_fd(h->editor), POLLIN, 0};
    }
    const int loop = n;
    n += daw_vst3_loop_poll(p + n, (int)(sizeof p / sizeof p[0]) - n, &timeout);
    if (poll(p, (nfds_t)n, timeout) < 0 && errno != EINTR) {
      break;
    }
    edits_flush(fd);
    if (atomic_exchange_explicit(&edits.relatch, 0, memory_order_acq_rel)) {
      relatch(h);
    }
    if (h->editor) {
      sync_controller(h);
      if (!daw_vst3_editor_dispatch(h->editor)) {
        daw_vst3_editor_close(h->editor);
        h->editor = NULL;
        daw_vst3_send(fd, DAW_VST3_EV_CLOSED, NULL, 0, NULL, 0);
      }
    }
    daw_vst3_loop_dispatch(p + loop, n - loop);
    edits_flush(fd); /* what its timers and fds reported */
    if (p[0].revents & (POLLIN | POLLHUP | POLLERR)) {
      uint32_t kind, len;
      void *data;
      if (!daw_vst3_recv(fd, &kind, &data, &len, -1)) {
        break;
      }
      request(h, fd, kind, data, len);
      free(data);
    }
  }
  daw_vst3_editor_close(h->editor);
  h->editor = NULL;
}

int daw_vst3_host_main(const char *bundle, const char *cid, int shm_fd,
                       int ctl_fd) {
  /* the DAW gone, this goes too; a plugin crashing ends it at once, no
   * core dumped (the DAW tells a crash from a hang by the process gone) */
  prctl(PR_SET_PDEATHSIG, SIGKILL);
  struct rlimit core = {0, 0};
  setrlimit(RLIMIT_CORE, &core);
  signal(SIGPIPE, SIG_IGN);
  struct stat st;
  if (fstat(shm_fd, &st) != 0 || (size_t)st.st_size < sizeof(DAW_BRIDGE_SHM)) {
    return 1;
  }
  HOST h;
  memset(&h, 0, sizeof h);
  /* the process thread (SCHED_FIFO) waits on it behind the main one */
  pthread_mutexattr_t ma;
  pthread_mutexattr_init(&ma);
  pthread_mutexattr_setprotocol(&ma, PTHREAD_PRIO_INHERIT);
  pthread_mutex_init(&h.proc, &ma);
  pthread_mutexattr_destroy(&ma);
  h.shm = mmap(NULL, (size_t)st.st_size, PROT_READ | PROT_WRITE, MAP_SHARED,
               shm_fd, 0);
  if (h.shm == MAP_FAILED) {
    return 1;
  }
  if (h.shm->magic != DAW_BRIDGE_MAGIC ||
      h.shm->version != DAW_BRIDGE_VERSION || !h.shm->max_block ||
      h.shm->max_block > 65536 ||
      daw_bridge_shm_size(h.shm->max_block) > (size_t)st.st_size) {
    return 1;
  }
  char err[256];
  DAW_VST3_MODULE m;
  Steinberg_TUID id;
  if (!daw_vst3_tuid_parse(cid, id)) {
    fail(&h, "not a class id");
    return 1;
  }
  if (!daw_vst3_module_open(&m, bundle, err, sizeof err)) {
    fail(&h, err);
    return 1;
  }
  if (!daw_vst3_instance_open(
          &h.in, m.factory, id,
          (struct Steinberg_Vst_IComponentHandler *)&handler, err,
          sizeof err)) {
    fail(&h, err);
    daw_vst3_module_close(&m);
    return 1;
  }
  int ok = pipe2(edits.wake, O_CLOEXEC | O_NONBLOCK) == 0 && sync_init(&h) &&
           daw_vst3_events_init(&h.events, DAW_BRIDGE_NOTES) &&
           daw_vst3_events_init(&h.out_events, 1024) &&
           daw_vst3_changes_init(&h.changes, DAW_BRIDGE_CHANGES, 64) &&
           daw_vst3_changes_init(&h.out_changes, 256, 64);
  if (!ok) {
    snprintf(err, sizeof err, "out of memory");
  }
  pthread_t thread;
  if (!ok || !start(&h, err, sizeof err) ||
      pthread_create(&thread, NULL, process_thread, &h) != 0) {
    fail(&h, err);
    daw_vst3_instance_close(&h.in);
    daw_vst3_module_close(&m);
    return 1;
  }
  atomic_store_explicit(&h.shm->state, DAW_BRIDGE_READY, memory_order_release);
  daw_futex_wake(&h.shm->state);
  serve(&h, ctl_fd);
  /* the socket closed or QUIT: the thread let go, the plugin shut down */
  atomic_store_explicit(&h.shm->state, DAW_BRIDGE_QUIT, memory_order_release);
  atomic_fetch_add_explicit(&h.shm->request, 1, memory_order_release);
  daw_futex_wake(&h.shm->request);
  pthread_join(thread, NULL);
  h.in.proc->lpVtbl->setProcessing(h.in.proc, 0);
  h.in.comp->lpVtbl->setActive(h.in.comp, 0);
  daw_vst3_instance_close(&h.in);
  daw_vst3_module_close(&m);
  daw_vst3_events_free(&h.events);
  daw_vst3_events_free(&h.out_events);
  daw_vst3_changes_free(&h.changes);
  daw_vst3_changes_free(&h.out_changes);
  free(h.sync);
  return 0;
}
