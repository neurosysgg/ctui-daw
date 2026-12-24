#define _DEFAULT_SOURCE /* M_PI */

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32) /* built for tools/winhost too */
#include <windows.h>
#define pause() Sleep(1000)
#define usleep(us) Sleep((DWORD)(us) / 1000)
typedef unsigned useconds_t;
#else
#include <unistd.h>
#endif

#ifndef M_PI /* mingw's math.h under -std=c11 */
#define M_PI 3.14159265358979323846
#endif

#include "vst3_c_api.h"

/* The suites' VST3 plugin, in C on Steinberg's C API: what the bridge
 * is tested against without a third-party plugin (notes/daw.md
 * "d6+: the calls"). Two audio classes, each of the shapes
 * a host meets:
 *
 * - "Test Gain", an effect with a controller of its own class, the two
 *   connected (a message made through the host's IHostApplication goes
 *   from the component to the controller), a sidechain bus; its
 *   parameters: Gain (x2 at the top), Bypass, Crash and Hang (process()
 *   aborts / never returns once they're on: the bridge's crash and
 *   deadline cases), and Linked, read-only and hidden, whose default
 *   tells the host what it did (1/3 the component's state given to the
 *   controller, 2/3 the message delivered, 1 both).
 * - "Test Sine", an instrument that is its own controller (a "single
 *   component" plugin): one voice of a sine, notes from its event bus,
 *   Level, Stall (hidden: a block it's set in takes 50 ms more -- a late
 *   block, once), note expressions (m7 e5c: tuning bends its note,
 *   brightness taken unheard, a pressure of its own -- or poly pressure --
 *   takes its level down to half; a finger's X, Y and pressure mapped
 *   onto the three; $DAW_TEST_PLUGIN_MPE set, none, but each channel's
 *   bend, aftertouch and CC 74 a parameter of its own, JUCE's way, the
 *   note's channel's bend and aftertouch its tuning and pressure), and
 *   "MIDI CC 7", Program (m8a; hidden: VST3's program change, three, its
 *   output divided by 1 + the program; a SysEx 7D 01 vv sets its level to
 *   vv / 127), the parameter its IMidiMapping gives
 *   CC 7 (and pitch bend) on every channel, as JUCE's plugins have 2080
 *   of: its volume (1 until a change of it comes). Initialized, it ticks
 *   a timer on the host context's run loop (setHostContext's IRunLoop,
 *   as Serum 2 does everything); Ticks, hidden and read-only, is on
 *   once it has ticked three times. Late (hidden: d9c), switched on
 *   or off, asks the host for a restart (kLatencyChanged) from its
 *   process(), and once reactivated it says it's 64 frames late (only
 *   says: the figures are what's tested); a state's second double sets
 *   it, the figure said at once, no restart asked for -- or, 2, asked
 *   for at its timer's next tick (Serum 2's way).
 *
 * The gain's controller has an editor (d6d): an X11 (Windows: HWND) view
 * drawing nothing that, attached, asks its frame for the run loop, ticks a
 * timer on it and resizes itself to 320 x 200 (its first size 200 x 100);
 * ticking, it moves its Gain as a hand would (tick 5), resizes itself
 * to 360 x 240 (10) and loads a "preset" (15: the values changed);
 * what a host's window, run loop and resizeView are tested with.
 *
 * - "Test Fifth" (m8b), a note effect: MIDI in and out, no audio, no
 *   controller -- each note sent on with a fifth above it.
 *
 * DAW_TEST_PLUGIN_CRASH / _HANG build a variant whose component aborts /
 * hangs in initialize(): what a scan must survive. $DAW_TEST_PLUGIN_SLOW
 * (milliseconds) holds any build's initialize() back that long: a load
 * the suites can be sure is still going. */

#define SELF(T, m, p) ((T *)((char *)(p) - offsetof(T, m)))
#define EQ(a, b) (memcmp((a), (b), 16) == 0)

static const Steinberg_TUID CID_GAIN =
    SMTG_INLINE_UID(0xC7D1A0E1, 0x6A2B4C3D, 0x9E8F7061, 0x52433A01);
static const Steinberg_TUID CID_GAIN_CTL =
    SMTG_INLINE_UID(0xC7D1A0E1, 0x6A2B4C3D, 0x9E8F7061, 0x52433A02);
static const Steinberg_TUID CID_SINE =
    SMTG_INLINE_UID(0xC7D1A0E1, 0x6A2B4C3D, 0x9E8F7061, 0x52433A03);
static const Steinberg_TUID CID_FIFTH =
    SMTG_INLINE_UID(0xC7D1A0E1, 0x6A2B4C3D, 0x9E8F7061, 0x52433A04);

#define STEREO 3 /* SpeakerArr::kStereo: L | R */

enum { P_GAIN, P_BYPASS, P_CRASH, P_HANG, P_LINKED, N_GAIN_PARAMS };
#define P_LEVEL 10 /* the sine's parameters' ids */
#define P_STALL 11
#define P_CC7 12 /* CC 7's stand-in, JUCE's way (IMidiMapping) */
/* $DAW_TEST_PLUGIN_MPE's channels' parameters, + the channel (e5c2) */
#define CH_BEND 100
#define CH_PRESS 120
#define CH_TIMBRE 140
/* the sine's pressure, a note expression of its own (m7 e5c) */
#define NX_PRESSURE                                                            \
  ((Steinberg_Vst_NoteExpressionTypeID)                                        \
       Steinberg_Vst_NoteExpressionTypeIDs_kCustomStart)
#define P_TICKS 13
#define P_LATE 14
#define P_PROGRAM 16 /* m8a: VST3's program change, three programs */
#define SINE_LATE 64 /* the frames it says Late is */

static struct Steinberg_FUnknown *host_context;

static void str16(Steinberg_char16 *out, const char *s, size_t cap) {
  size_t i = 0;
  for (; s[i] && i + 1 < cap; i++) {
    out[i] = (Steinberg_char16)(unsigned char)s[i];
  }
  out[i] = 0;
}

static void str8(char *out, const char *s, size_t cap) {
  snprintf(out, cap, "%s", s);
}

static void bus_info(struct Steinberg_Vst_BusInfo *b, Steinberg_int32 media,
                     Steinberg_int32 dir, int channels, const char *name,
                     int aux, int active) {
  memset(b, 0, sizeof(*b));
  b->mediaType = media;
  b->direction = dir;
  b->channelCount = channels;
  str16(b->name, name, 128);
  b->busType = aux ? Steinberg_Vst_BusTypes_kAux : Steinberg_Vst_BusTypes_kMain;
  b->flags = active ? Steinberg_Vst_BusInfo_BusFlags_kDefaultActive : 0;
}

static Steinberg_uint32 no_ref(void *self) {
  (void)self;
  return 1;
}

static void before_initialize(void) {
#if defined(DAW_TEST_PLUGIN_CRASH)
  abort();
#elif defined(DAW_TEST_PLUGIN_HANG)
  for (;;) {
    pause();
  }
#endif
  const char *slow = getenv("DAW_TEST_PLUGIN_SLOW");
  if (slow) {
    usleep((useconds_t)atoi(slow) * 1000);
  }
}

/* a stream's whole read; 0 if it came short */
static int read_all(struct Steinberg_IBStream *s, void *to, int32_t n) {
  int32_t got = 0;
  return s->lpVtbl->read(s, to, n, &got) == Steinberg_kResultOk && got == n;
}

/* the last value of each queue for an id in the block, or -1 */
static double last_value(struct Steinberg_Vst_IParameterChanges *ch,
                         Steinberg_Vst_ParamID id) {
  double v = -1;
  int32_t n = ch ? ch->lpVtbl->getParameterCount(ch) : 0;
  for (int32_t i = 0; i < n; i++) {
    struct Steinberg_Vst_IParamValueQueue *q =
        ch->lpVtbl->getParameterData(ch, i);
    int32_t pts = q ? q->lpVtbl->getPointCount(q) : 0;
    if (q && pts > 0 && q->lpVtbl->getParameterId(q) == id) {
      int32_t off;
      q->lpVtbl->getPoint(q, pts - 1, &off, &v);
    }
  }
  return v;
}

/* --- the gain's component ------------------------------------------------- */

typedef struct {
  struct Steinberg_Vst_IComponent comp;
  struct Steinberg_Vst_IAudioProcessor proc;
  struct Steinberg_Vst_IConnectionPoint conn;
  uint32_t refs;
  double gain, bypass, crash, hang; /* normalized */
  struct Steinberg_Vst_IConnectionPoint *peer;
} GAIN;

static Steinberg_tresult gain_qi(GAIN *g, const Steinberg_TUID iid,
                                 void **obj) {
  if (EQ(iid, Steinberg_FUnknown_iid) || EQ(iid, Steinberg_IPluginBase_iid) ||
      EQ(iid, Steinberg_Vst_IComponent_iid)) {
    *obj = &g->comp;
  } else if (EQ(iid, Steinberg_Vst_IAudioProcessor_iid)) {
    *obj = &g->proc;
  } else if (EQ(iid, Steinberg_Vst_IConnectionPoint_iid)) {
    *obj = &g->conn;
  } else {
    *obj = NULL;
    return Steinberg_kNoInterface;
  }
  g->refs++;
  return Steinberg_kResultOk;
}

static Steinberg_uint32 gain_release(GAIN *g) {
  if (--g->refs) {
    return g->refs;
  }
  free(g);
  return 0;
}

static Steinberg_tresult gc_qi(void *s, const Steinberg_TUID iid, void **o) {
  return gain_qi(SELF(GAIN, comp, s), iid, o);
}
static Steinberg_uint32 gc_ref(void *s) { return ++SELF(GAIN, comp, s)->refs; }
static Steinberg_uint32 gc_rel(void *s) {
  return gain_release(SELF(GAIN, comp, s));
}

static Steinberg_tresult gc_init(void *s, struct Steinberg_FUnknown *ctx) {
  (void)s;
  before_initialize();
  return ctx ? Steinberg_kResultOk : Steinberg_kInvalidArgument;
}

static Steinberg_tresult ok0(void *s) {
  (void)s;
  return Steinberg_kResultOk;
}

static Steinberg_tresult gc_ctl_cid(void *s, Steinberg_TUID cid) {
  (void)s;
  memcpy(cid, CID_GAIN_CTL, 16);
  return Steinberg_kResultOk;
}

static Steinberg_tresult gc_io_mode(void *s, Steinberg_Vst_IoMode m) {
  (void)s;
  (void)m;
  return Steinberg_kResultOk;
}

/* its outputs: one, or $DAW_TEST_PLUGIN_OUTS (aux ones past the first,
 * Multipass-like: more than the DAW takes) */
static Steinberg_int32 outs(void) {
  const char *e = getenv("DAW_TEST_PLUGIN_OUTS");
  const int n = e ? atoi(e) : 1;
  return n < 1 ? 1 : n > 64 ? 64 : n;
}

static Steinberg_int32 gc_bus_count(void *s, Steinberg_Vst_MediaType t,
                                    Steinberg_Vst_BusDirection d) {
  (void)s;
  if (t != Steinberg_Vst_MediaTypes_kAudio) {
    return 0;
  }
  return d == Steinberg_Vst_BusDirections_kInput ? 2 : outs();
}

static Steinberg_tresult gc_bus_info(void *s, Steinberg_Vst_MediaType t,
                                     Steinberg_Vst_BusDirection d,
                                     Steinberg_int32 i,
                                     struct Steinberg_Vst_BusInfo *b) {
  if (i < 0 || i >= gc_bus_count(s, t, d)) {
    return Steinberg_kInvalidArgument;
  }
  if (d == Steinberg_Vst_BusDirections_kOutput) {
    bus_info(b, t, d, 2, i ? "Aux Out" : "Output", i, !i);
  } else {
    bus_info(b, t, d, 2, i ? "Sidechain" : "Input", i, !i);
  }
  return Steinberg_kResultOk;
}

static Steinberg_tresult gc_routing(void *s,
                                    struct Steinberg_Vst_RoutingInfo *in,
                                    struct Steinberg_Vst_RoutingInfo *out) {
  (void)s;
  (void)in;
  (void)out;
  return Steinberg_kNotImplemented;
}

static Steinberg_tresult gc_activate_bus(void *s, Steinberg_Vst_MediaType t,
                                         Steinberg_Vst_BusDirection d,
                                         Steinberg_int32 i,
                                         Steinberg_TBool on) {
  (void)on;
  return i >= 0 && i < gc_bus_count(s, t, d) ? Steinberg_kResultOk
                                             : Steinberg_kInvalidArgument;
}

static Steinberg_tresult gc_set_active(void *s, Steinberg_TBool on) {
  (void)s;
  (void)on;
  return Steinberg_kResultOk;
}

/* the state: gain and bypass, two doubles */
static Steinberg_tresult gc_set_state(void *s, struct Steinberg_IBStream *st) {
  GAIN *g = SELF(GAIN, comp, s);
  double v[2];
  if (!st || !read_all(st, v, sizeof v)) {
    return Steinberg_kResultFalse;
  }
  g->gain = v[0];
  g->bypass = v[1];
  return Steinberg_kResultOk;
}

static Steinberg_tresult gc_get_state(void *s, struct Steinberg_IBStream *st) {
  GAIN *g = SELF(GAIN, comp, s);
  double v[2] = {g->gain, g->bypass};
  int32_t wrote = 0;
  return st &&
                 st->lpVtbl->write(st, v, sizeof v, &wrote) ==
                     Steinberg_kResultOk &&
                 wrote == (int32_t)sizeof v
             ? Steinberg_kResultOk
             : Steinberg_kResultFalse;
}

static struct Steinberg_Vst_IComponentVtbl gain_comp_vt = {
    gc_qi,           gc_ref,        gc_rel,       gc_init,      ok0,
    gc_ctl_cid,      gc_io_mode,    gc_bus_count, gc_bus_info,  gc_routing,
    gc_activate_bus, gc_set_active, gc_set_state, gc_get_state,
};

static Steinberg_tresult gp_qi(void *s, const Steinberg_TUID iid, void **o) {
  return gain_qi(SELF(GAIN, proc, s), iid, o);
}
static Steinberg_uint32 gp_ref(void *s) { return ++SELF(GAIN, proc, s)->refs; }
static Steinberg_uint32 gp_rel(void *s) {
  return gain_release(SELF(GAIN, proc, s));
}

static Steinberg_tresult
arrangements(void *s, Steinberg_Vst_SpeakerArrangement *in, Steinberg_int32 ni,
             Steinberg_Vst_SpeakerArrangement *out, Steinberg_int32 no) {
  (void)s;
  for (Steinberg_int32 i = 0; i < ni; i++) {
    if (in[i] != STEREO) {
      return Steinberg_kResultFalse;
    }
  }
  for (Steinberg_int32 i = 0; i < no; i++) {
    if (out[i] != STEREO) {
      return Steinberg_kResultFalse;
    }
  }
  return Steinberg_kResultOk;
}

static Steinberg_tresult get_arrangement(void *s, Steinberg_Vst_BusDirection d,
                                         Steinberg_int32 i,
                                         Steinberg_Vst_SpeakerArrangement *a) {
  (void)s;
  (void)d;
  (void)i;
  *a = STEREO;
  return Steinberg_kResultOk;
}

static Steinberg_tresult can_size(void *s, Steinberg_int32 size) {
  (void)s;
  return size == Steinberg_Vst_SymbolicSampleSizes_kSample32
             ? Steinberg_kResultOk
             : Steinberg_kResultFalse;
}

static Steinberg_uint32 zero_samples(void *s) {
  (void)s;
  return 0;
}

static Steinberg_tresult setup(void *s, struct Steinberg_Vst_ProcessSetup *p) {
  (void)s;
  return p && p->symbolicSampleSize ==
                     Steinberg_Vst_SymbolicSampleSizes_kSample32
             ? Steinberg_kResultOk
             : Steinberg_kResultFalse;
}

static Steinberg_tresult set_processing(void *s, Steinberg_TBool on) {
  (void)s;
  (void)on;
  return Steinberg_kResultOk;
}

/* a queue's value at frame i, walking its points (*at the next) */
static void step_queue(struct Steinberg_Vst_IParamValueQueue *q, int32_t *at,
                       int32_t frame, double *value) {
  int32_t n = q->lpVtbl->getPointCount(q);
  while (*at < n) {
    int32_t off;
    double v;
    q->lpVtbl->getPoint(q, *at, &off, &v);
    if (off > frame) {
      break;
    }
    *value = v;
    (*at)++;
  }
}

static Steinberg_tresult gp_process(void *s,
                                    struct Steinberg_Vst_ProcessData *d) {
  GAIN *g = SELF(GAIN, proc, s);
  struct Steinberg_Vst_IParameterChanges *ch = d->inputParameterChanges;
  struct Steinberg_Vst_IParamValueQueue *q[N_GAIN_PARAMS] = {0};
  int32_t at[N_GAIN_PARAMS] = {0};
  int32_t n = ch ? ch->lpVtbl->getParameterCount(ch) : 0;
  for (int32_t i = 0; i < n; i++) {
    struct Steinberg_Vst_IParamValueQueue *pq =
        ch->lpVtbl->getParameterData(ch, i);
    Steinberg_Vst_ParamID id = pq ? pq->lpVtbl->getParameterId(pq) : 99;
    if (id < N_GAIN_PARAMS) {
      q[id] = pq;
    }
  }
  double *v[N_GAIN_PARAMS] = {&g->gain, &g->bypass, &g->crash, &g->hang, NULL};
  int32_t frames = d->numSamples;
  /* a block without audio carries only parameter changes */
  if (frames <= 0 || d->numOutputs < 1 || d->numInputs < 1) {
    for (int p = 0; p < P_LINKED; p++) {
      if (q[p]) {
        step_queue(q[p], &at[p], INT32_MAX, v[p]);
      }
    }
    return Steinberg_kResultOk;
  }
  float **in = d->inputs[0].Steinberg_Vst_AudioBusBuffers_channelBuffers32;
  float **out = d->outputs[0].Steinberg_Vst_AudioBusBuffers_channelBuffers32;
  for (int32_t i = 0; i < frames; i++) {
    for (int p = 0; p < P_LINKED; p++) {
      if (q[p]) {
        step_queue(q[p], &at[p], i, v[p]);
      }
    }
    if (g->crash > 0.5) {
      abort();
    }
    while (g->hang > 0.5) {
      pause();
    }
    float k = g->bypass > 0.5 ? 1.0f : (float)(g->gain * 2.0);
    for (int c = 0; c < 2; c++) {
      out[c][i] = in[c][i] * k;
    }
    /* the aux outputs written whatever's asked: every bus's buffers must
     * be there */
    for (int32_t b = 1; b < d->numOutputs; b++) {
      float **o = d->outputs[b].Steinberg_Vst_AudioBusBuffers_channelBuffers32;
      for (int c = 0; c < d->outputs[b].numChannels; c++) {
        o[c][i] = 9.0f;
      }
    }
  }
  d->outputs[0].silenceFlags = 0;
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IAudioProcessorVtbl gain_proc_vt = {
    gp_qi,           gp_ref,     gp_rel,       arrangements,
    get_arrangement, can_size,   zero_samples, setup,
    set_processing,  gp_process, zero_samples,
};

static Steinberg_tresult gx_qi(void *s, const Steinberg_TUID iid, void **o) {
  return gain_qi(SELF(GAIN, conn, s), iid, o);
}
static Steinberg_uint32 gx_ref(void *s) { return ++SELF(GAIN, conn, s)->refs; }
static Steinberg_uint32 gx_rel(void *s) {
  return gain_release(SELF(GAIN, conn, s));
}

/* connected: a hello to the controller, in a message the host made */
static Steinberg_tresult gx_connect(void *s,
                                    struct Steinberg_Vst_IConnectionPoint *o) {
  GAIN *g = SELF(GAIN, conn, s);
  g->peer = o;
  struct Steinberg_Vst_IHostApplication *app = NULL;
  if (!host_context || host_context->lpVtbl->queryInterface(
                           host_context, Steinberg_Vst_IHostApplication_iid,
                           (void **)&app) != Steinberg_kResultOk) {
    return Steinberg_kResultOk;
  }
  Steinberg_TUID cid, iid;
  memcpy(cid, Steinberg_Vst_IMessage_iid, 16);
  memcpy(iid, Steinberg_Vst_IMessage_iid, 16);
  struct Steinberg_Vst_IMessage *m = NULL;
  if (app->lpVtbl->createInstance(app, cid, iid, (void **)&m) ==
          Steinberg_kResultOk &&
      m) {
    m->lpVtbl->setMessageID(m, "ctui-daw-test.hello");
    struct Steinberg_Vst_IAttributeList *a = m->lpVtbl->getAttributes(m);
    a->lpVtbl->setInt(a, "n", 42);
    Steinberg_char16 hi[8];
    str16(hi, "hi", 8);
    a->lpVtbl->setString(a, "s", hi);
    o->lpVtbl->notify(o, m);
    m->lpVtbl->release(m);
  }
  app->lpVtbl->release(app);
  return Steinberg_kResultOk;
}

static Steinberg_tresult
gx_disconnect(void *s, struct Steinberg_Vst_IConnectionPoint *o) {
  (void)o;
  SELF(GAIN, conn, s)->peer = NULL;
  return Steinberg_kResultOk;
}

static Steinberg_tresult gx_notify(void *s, struct Steinberg_Vst_IMessage *m) {
  (void)s;
  (void)m;
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IConnectionPointVtbl gain_conn_vt = {
    gx_qi, gx_ref, gx_rel, gx_connect, gx_disconnect, gx_notify,
};

static void *gain_new(void) {
  GAIN *g = calloc(1, sizeof(*g));
  if (g) {
    g->comp.lpVtbl = &gain_comp_vt;
    g->proc.lpVtbl = &gain_proc_vt;
    g->conn.lpVtbl = &gain_conn_vt;
    g->refs = 1;
    g->gain = 0.5;
  }
  return g ? &g->comp : NULL;
}

/* --- the gain's controller ------------------------------------------------ */

typedef struct {
  struct Steinberg_Vst_IEditController ctl;
  struct Steinberg_Vst_IConnectionPoint conn;
  uint32_t refs;
  double value[N_GAIN_PARAMS];
  int linked; /* 1 the component's state came, 2 its message did */
  struct Steinberg_Vst_IComponentHandler *handler;
} GAINCTL;

static Steinberg_tresult ctl_qi(GAINCTL *c, const Steinberg_TUID iid,
                                void **obj) {
  if (EQ(iid, Steinberg_FUnknown_iid) || EQ(iid, Steinberg_IPluginBase_iid) ||
      EQ(iid, Steinberg_Vst_IEditController_iid)) {
    *obj = &c->ctl;
  } else if (EQ(iid, Steinberg_Vst_IConnectionPoint_iid)) {
    *obj = &c->conn;
  } else {
    *obj = NULL;
    return Steinberg_kNoInterface;
  }
  c->refs++;
  return Steinberg_kResultOk;
}

static Steinberg_uint32 ctl_release(GAINCTL *c) {
  if (--c->refs) {
    return c->refs;
  }
  free(c);
  return 0;
}

static Steinberg_tresult ec_qi(void *s, const Steinberg_TUID iid, void **o) {
  return ctl_qi(SELF(GAINCTL, ctl, s), iid, o);
}
static Steinberg_uint32 ec_ref(void *s) {
  return ++SELF(GAINCTL, ctl, s)->refs;
}
static Steinberg_uint32 ec_rel(void *s) {
  return ctl_release(SELF(GAINCTL, ctl, s));
}

static Steinberg_tresult ec_init(void *s, struct Steinberg_FUnknown *ctx) {
  (void)s;
  return ctx ? Steinberg_kResultOk : Steinberg_kInvalidArgument;
}

static Steinberg_tresult ec_comp_state(void *s, struct Steinberg_IBStream *st) {
  GAINCTL *c = SELF(GAINCTL, ctl, s);
  double v[2];
  if (!st || !read_all(st, v, sizeof v)) {
    return Steinberg_kResultFalse;
  }
  c->value[P_GAIN] = v[0];
  c->value[P_BYPASS] = v[1];
  c->linked |= 1;
  return Steinberg_kResultOk;
}

static Steinberg_tresult ec_state(void *s, struct Steinberg_IBStream *st) {
  (void)s;
  (void)st;
  return Steinberg_kResultOk;
}

static Steinberg_int32 ec_count(void *s) {
  (void)s;
  return N_GAIN_PARAMS;
}

static Steinberg_tresult ec_info(void *s, Steinberg_int32 i,
                                 struct Steinberg_Vst_ParameterInfo *p) {
  GAINCTL *c = SELF(GAINCTL, ctl, s);
  static const char *const names[] = {"Gain", "Bypass", "Crash", "Hang",
                                      "Linked"};
  if (i < 0 || i >= N_GAIN_PARAMS) {
    return Steinberg_kInvalidArgument;
  }
  memset(p, 0, sizeof(*p));
  p->id = (Steinberg_Vst_ParamID)i;
  str16(p->title, names[i], 128);
  str16(p->shortTitle, i == P_GAIN ? "Gn" : names[i], 128);
  str16(p->units, i == P_GAIN ? "dB" : "", 128);
  p->stepCount = i == P_GAIN ? 0 : 1;
  p->defaultNormalizedValue = i == P_GAIN     ? 0.5
                              : i == P_LINKED ? c->linked / 3.0
                                              : 0;
  p->flags = i == P_LINKED
                 ? Steinberg_Vst_ParameterInfo_ParameterFlags_kIsReadOnly |
                       Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden
             : i == P_BYPASS
                 ? Steinberg_Vst_ParameterInfo_ParameterFlags_kCanAutomate |
                       Steinberg_Vst_ParameterInfo_ParameterFlags_kIsBypass
                 : Steinberg_Vst_ParameterInfo_ParameterFlags_kCanAutomate;
  return Steinberg_kResultOk;
}

/* the gain as dB: 20 log10(2 v) */
static Steinberg_tresult ec_to_string(void *s, Steinberg_Vst_ParamID id,
                                      Steinberg_Vst_ParamValue v,
                                      Steinberg_Vst_String128 out) {
  (void)s;
  char t[64];
  if (id >= N_GAIN_PARAMS) {
    return Steinberg_kInvalidArgument;
  }
  if (id != P_GAIN) {
    snprintf(t, sizeof t, "%s", v > 0.5 ? "On" : "Off");
  } else if (v <= 0) {
    snprintf(t, sizeof t, "-inf");
  } else {
    snprintf(t, sizeof t, "%.1f", 20 * log10(2 * v));
  }
  str16(out, t, 128);
  return Steinberg_kResultOk;
}

static Steinberg_tresult ec_from_string(void *s, Steinberg_Vst_ParamID id,
                                        Steinberg_Vst_TChar *in,
                                        Steinberg_Vst_ParamValue *v) {
  (void)s;
  char t[64];
  size_t i = 0;
  for (; in[i] && i + 1 < sizeof t; i++) {
    t[i] = (char)in[i];
  }
  t[i] = 0;
  char *end;
  double db = strtod(t, &end);
  if (id != P_GAIN || end == t) {
    return Steinberg_kResultFalse;
  }
  *v = pow(10, db / 20) / 2;
  *v = *v > 1 ? 1 : *v;
  return Steinberg_kResultOk;
}

static Steinberg_Vst_ParamValue ec_to_plain(void *s, Steinberg_Vst_ParamID id,
                                            Steinberg_Vst_ParamValue v) {
  (void)s;
  return id == P_GAIN ? v * 2 : v;
}

static Steinberg_Vst_ParamValue ec_to_norm(void *s, Steinberg_Vst_ParamID id,
                                           Steinberg_Vst_ParamValue v) {
  (void)s;
  return id == P_GAIN ? v / 2 : v;
}

static Steinberg_Vst_ParamValue ec_get(void *s, Steinberg_Vst_ParamID id) {
  GAINCTL *c = SELF(GAINCTL, ctl, s);
  return id < N_GAIN_PARAMS ? c->value[id] : 0;
}

static Steinberg_tresult ec_set(void *s, Steinberg_Vst_ParamID id,
                                Steinberg_Vst_ParamValue v) {
  GAINCTL *c = SELF(GAINCTL, ctl, s);
  if (id >= N_GAIN_PARAMS) {
    return Steinberg_kInvalidArgument;
  }
  c->value[id] = v;
  return Steinberg_kResultOk;
}

static Steinberg_tresult ec_handler(void *s,
                                    struct Steinberg_Vst_IComponentHandler *h) {
  SELF(GAINCTL, ctl, s)->handler = h;
  return Steinberg_kResultOk;
}

/* --- the gain's editor ---------------------------------------------------- */

typedef struct {
  struct Steinberg_IPlugView view;
  struct Steinberg_Linux_ITimerHandler timer;
  uint32_t refs;
  GAINCTL *ctl;
  struct Steinberg_IPlugFrame *frame;
  struct Steinberg_Linux_IRunLoop *loop;
  int w, h, ticks;
#if defined(_WIN32)
  HWND win; /* a child of the host's window, its timer the ticks */
#endif
} VIEW;

static Steinberg_tresult view_qi(VIEW *v, const Steinberg_TUID iid,
                                 void **obj) {
  if (EQ(iid, Steinberg_FUnknown_iid) || EQ(iid, Steinberg_IPlugView_iid)) {
    *obj = &v->view;
  } else if (EQ(iid, Steinberg_Linux_ITimerHandler_iid)) {
    *obj = &v->timer;
  } else {
    *obj = NULL;
    return Steinberg_kNoInterface;
  }
  v->refs++;
  return Steinberg_kResultOk;
}

static Steinberg_uint32 view_release(VIEW *v) {
  if (--v->refs) {
    return v->refs;
  }
  ctl_release(v->ctl);
  free(v);
  return 0;
}

static Steinberg_tresult pv_qi(void *s, const Steinberg_TUID iid, void **o) {
  return view_qi(SELF(VIEW, view, s), iid, o);
}
static Steinberg_uint32 pv_ref(void *s) { return ++SELF(VIEW, view, s)->refs; }
static Steinberg_uint32 pv_rel(void *s) {
  return view_release(SELF(VIEW, view, s));
}

static Steinberg_tresult pv_platform(void *s, Steinberg_FIDString type) {
  (void)s;
#if defined(_WIN32)
  const char *ours = Steinberg_kPlatformTypeHWND;
#else
  const char *ours = Steinberg_kPlatformTypeX11EmbedWindowID;
#endif
  return type && !strcmp(type, ours) ? Steinberg_kResultOk
                                     : Steinberg_kResultFalse;
}

#if defined(_WIN32)
static void tm_tick(void *s);

/* WM_APP + 7: a message loop of the plugin's own, as a dialog of its runs
 * one, until WM_APP + 8 (its window's text "in" meanwhile) */
static LRESULT CALLBACK view_proc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
  if (m == WM_APP + 7) {
    MSG msg;
    SetWindowTextA(w, "in");
    while (GetMessageA(&msg, NULL, 0, 0) > 0 && msg.message != WM_APP + 8) {
      DispatchMessageA(&msg);
    }
    SetWindowTextA(w, "");
    return 0;
  }
  return DefWindowProcA(w, m, wp, lp);
}

static void CALLBACK view_timer(HWND w, UINT m, UINT_PTR id, DWORD t) {
  (void)m;
  (void)id;
  (void)t;
  VIEW *v = (VIEW *)GetWindowLongPtrA(w, GWLP_USERDATA);
  if (v) {
    tm_tick(&v->timer);
  }
}
#endif

static Steinberg_tresult pv_attached(void *s, void *parent,
                                     Steinberg_FIDString type) {
  VIEW *v = SELF(VIEW, view, s);
  if (!parent || pv_platform(s, type) != Steinberg_kResultOk || !v->frame) {
    return Steinberg_kResultFalse;
  }
#if defined(_WIN32)
  v->win = CreateWindowExA(0, "STATIC", "", WS_CHILD | WS_VISIBLE, 0, 0, 320,
                           200, parent, NULL, NULL, NULL);
  if (!v->win) {
    return Steinberg_kResultFalse;
  }
  SetWindowLongPtrA(v->win, GWLP_USERDATA, (LONG_PTR)v);
  SetWindowLongPtrA(v->win, GWLP_WNDPROC, (LONG_PTR)view_proc);
  SetTimer(v->win, 1, 20, view_timer);
#endif
  void *loop = NULL;
  if (v->frame->lpVtbl->queryInterface(v->frame, Steinberg_Linux_IRunLoop_iid,
                                       &loop) == Steinberg_kResultOk) {
    v->loop = loop;
    v->loop->lpVtbl->registerTimer(v->loop, &v->timer, 20);
  }
  struct Steinberg_ViewRect r = {0, 0, 320, 200};
  return v->frame->lpVtbl->resizeView(v->frame, &v->view, &r);
}

static Steinberg_tresult pv_removed(void *s) {
  VIEW *v = SELF(VIEW, view, s);
#if defined(_WIN32)
  if (v->win) {
    DestroyWindow(v->win); /* its timer with it */
    v->win = NULL;
  }
#endif
  if (v->loop) {
    v->loop->lpVtbl->unregisterTimer(v->loop, &v->timer);
    v->loop->lpVtbl->release(v->loop);
    v->loop = NULL;
  }
  return Steinberg_kResultOk;
}

static Steinberg_tresult pv_wheel(void *s, float d) {
  (void)s;
  (void)d;
  return Steinberg_kResultFalse;
}

static Steinberg_tresult pv_key(void *s, Steinberg_char16 k, Steinberg_int16 c,
                                Steinberg_int16 m) {
  (void)s;
  (void)k;
  (void)c;
  (void)m;
  return Steinberg_kResultFalse;
}

static Steinberg_tresult pv_size(void *s, struct Steinberg_ViewRect *r) {
  VIEW *v = SELF(VIEW, view, s);
  *r = (struct Steinberg_ViewRect){0, 0, v->w, v->h};
  return Steinberg_kResultOk;
}

static Steinberg_tresult pv_on_size(void *s, struct Steinberg_ViewRect *r) {
  VIEW *v = SELF(VIEW, view, s);
  v->w = r->right - r->left;
  v->h = r->bottom - r->top;
  return Steinberg_kResultOk;
}

static Steinberg_tresult pv_focus(void *s, Steinberg_TBool on) {
  (void)s;
  (void)on;
  return Steinberg_kResultOk;
}

static Steinberg_tresult pv_frame(void *s, struct Steinberg_IPlugFrame *f) {
  SELF(VIEW, view, s)->frame = f;
  return Steinberg_kResultOk;
}

static Steinberg_tresult pv_no(void *s) {
  (void)s;
  return Steinberg_kResultFalse;
}

static Steinberg_tresult pv_constrain(void *s, struct Steinberg_ViewRect *r) {
  (void)s;
  (void)r;
  return Steinberg_kResultOk;
}

static struct Steinberg_IPlugViewVtbl view_vt = {
    pv_qi,      pv_ref,   pv_rel,   pv_platform, pv_attached,
    pv_removed, pv_wheel, pv_key,   pv_key,      pv_size,
    pv_on_size, pv_focus, pv_frame, pv_no,       pv_constrain};

static Steinberg_tresult tm_qi(void *s, const Steinberg_TUID iid, void **o) {
  return view_qi(SELF(VIEW, timer, s), iid, o);
}
static Steinberg_uint32 tm_ref(void *s) { return ++SELF(VIEW, timer, s)->refs; }
static Steinberg_uint32 tm_rel(void *s) {
  return view_release(SELF(VIEW, timer, s));
}

/* a while after it's shown: a hand on its Gain (a gesture: begun, two
 * steps, ended), it resizes itself (a plugin's zoom), then a preset of
 * its own loaded (Gain at 0.1: the values changed) */
static void tm_tick(void *s) {
  VIEW *v = SELF(VIEW, timer, s);
  struct Steinberg_Vst_IComponentHandler *h = v->ctl->handler;
  ++v->ticks;
  if (v->ticks == 5 && h) {
    h->lpVtbl->beginEdit(h, P_GAIN);
    v->ctl->value[P_GAIN] = 0.3;
    h->lpVtbl->performEdit(h, P_GAIN, 0.3);
    v->ctl->value[P_GAIN] = 0.35;
    h->lpVtbl->performEdit(h, P_GAIN, 0.35);
    h->lpVtbl->endEdit(h, P_GAIN);
  }
  if (v->ticks == 10 && v->frame) {
    struct Steinberg_ViewRect r = {0, 0, 360, 240};
    v->frame->lpVtbl->resizeView(v->frame, &v->view, &r);
  }
  if (v->ticks == 15 && h) {
    v->ctl->value[P_GAIN] = 0.1;
    h->lpVtbl->restartComponent(h,
                                Steinberg_Vst_RestartFlags_kParamValuesChanged);
  }
}

static struct Steinberg_Linux_ITimerHandlerVtbl timer_vt = {tm_qi, tm_ref,
                                                            tm_rel, tm_tick};

static struct Steinberg_IPlugView *ec_view(void *s, Steinberg_FIDString n) {
  GAINCTL *c = SELF(GAINCTL, ctl, s);
  VIEW *v = n && !strcmp(n, "editor") ? calloc(1, sizeof(*v)) : NULL;
  if (!v) {
    return NULL;
  }
  v->view.lpVtbl = &view_vt;
  v->timer.lpVtbl = &timer_vt;
  v->refs = 1;
  v->ctl = c;
  c->refs++;
  v->w = 200;
  v->h = 100;
  return &v->view;
}

/* the sine has no editor */
static struct Steinberg_IPlugView *no_view(void *s, Steinberg_FIDString n) {
  (void)s;
  (void)n;
  return NULL;
}

static struct Steinberg_Vst_IEditControllerVtbl gain_ctl_vt = {
    ec_qi,       ec_ref,     ec_rel,   ec_init, ok0,          ec_comp_state,
    ec_state,    ec_state,   ec_count, ec_info, ec_to_string, ec_from_string,
    ec_to_plain, ec_to_norm, ec_get,   ec_set,  ec_handler,   ec_view,
};

static Steinberg_tresult cx_qi(void *s, const Steinberg_TUID iid, void **o) {
  return ctl_qi(SELF(GAINCTL, conn, s), iid, o);
}
static Steinberg_uint32 cx_ref(void *s) {
  return ++SELF(GAINCTL, conn, s)->refs;
}
static Steinberg_uint32 cx_rel(void *s) {
  return ctl_release(SELF(GAINCTL, conn, s));
}

static Steinberg_tresult cx_connect(void *s,
                                    struct Steinberg_Vst_IConnectionPoint *o) {
  (void)s;
  (void)o;
  return Steinberg_kResultOk;
}

/* the component's hello: its id, its int, its string, all as sent */
static Steinberg_tresult cx_notify(void *s, struct Steinberg_Vst_IMessage *m) {
  GAINCTL *c = SELF(GAINCTL, conn, s);
  const char *id = m ? m->lpVtbl->getMessageID(m) : NULL;
  struct Steinberg_Vst_IAttributeList *a =
      m ? m->lpVtbl->getAttributes(m) : NULL;
  Steinberg_int64 n = 0;
  Steinberg_char16 str[8] = {0};
  if (id && strcmp(id, "ctui-daw-test.hello") == 0 && a &&
      a->lpVtbl->getInt(a, "n", &n) == Steinberg_kResultOk && n == 42 &&
      a->lpVtbl->getString(a, "s", str, sizeof str) == Steinberg_kResultOk &&
      str[0] == 'h' && str[1] == 'i' && str[2] == 0) {
    c->linked |= 2;
  }
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IConnectionPointVtbl ctl_conn_vt = {
    cx_qi, cx_ref, cx_rel, cx_connect, cx_connect, cx_notify,
};

static void *gain_ctl_new(void) {
  GAINCTL *c = calloc(1, sizeof(*c));
  if (c) {
    c->ctl.lpVtbl = &gain_ctl_vt;
    c->conn.lpVtbl = &ctl_conn_vt;
    c->refs = 1;
    c->value[P_GAIN] = 0.5;
  }
  return c ? &c->ctl : NULL;
}

/* --- the sine: component, processor and controller in one ---------------- */

typedef struct {
  struct Steinberg_Vst_IComponent comp;
  struct Steinberg_Vst_IAudioProcessor proc;
  struct Steinberg_Vst_IEditController ctl;
  struct Steinberg_Vst_IMidiMapping midi;
  struct Steinberg_Vst_INoteExpressionController nx;
  struct Steinberg_Vst_INoteExpressionPhysicalUIMapping pui;
  struct Steinberg_Linux_ITimerHandler timer;
  struct Steinberg_Linux_IRunLoop *loop; /* the host context's */
  struct Steinberg_Vst_IComponentHandler *handler;
  uint32_t refs;
  double rate, level, volume, cc7_shown;
  int on, pitch, ticks;
  double phase, velocity;
  /* its note's id and expressions (m7 e5c): tuning in semitones, pressure
   * 0..1 (the level times 1 - pressure / 2) */
  int32_t note_id;
  double tune, press;
  /* $DAW_TEST_PLUGIN_MPE (e5c2): no note expressions, JUCE's MIDI
   * channels instead -- each channel's bend (+-48) and aftertouch its
   * note's, through the parameters its IMidiMapping gives them (CH_BEND +
   * channel, CH_PRESS + channel), as the block last sets them */
  int chans, ch;
  double ch_bend[16], ch_press[16];
  int program;       /* m8a: its output divided by 1 + it */
  int late, latency; /* Late as processed; the frames it says, as active */
  int late_tick;     /* a state's Late, asked for at the next tick */
} SINE;

static Steinberg_tresult sine_qi(SINE *n, const Steinberg_TUID iid,
                                 void **obj) {
  if (EQ(iid, Steinberg_FUnknown_iid) || EQ(iid, Steinberg_IPluginBase_iid) ||
      EQ(iid, Steinberg_Vst_IComponent_iid)) {
    *obj = &n->comp;
  } else if (EQ(iid, Steinberg_Vst_IAudioProcessor_iid)) {
    *obj = &n->proc;
  } else if (EQ(iid, Steinberg_Vst_IEditController_iid)) {
    *obj = &n->ctl;
  } else if (EQ(iid, Steinberg_Vst_IMidiMapping_iid)) {
    *obj = &n->midi;
  } else if (EQ(iid, Steinberg_Vst_INoteExpressionController_iid) &&
             !n->chans) {
    *obj = &n->nx;
  } else if (EQ(iid, Steinberg_Vst_INoteExpressionPhysicalUIMapping_iid) &&
             !n->chans) {
    *obj = &n->pui;
  } else if (EQ(iid, Steinberg_Linux_ITimerHandler_iid)) {
    *obj = &n->timer;
  } else {
    *obj = NULL;
    return Steinberg_kNoInterface;
  }
  n->refs++;
  return Steinberg_kResultOk;
}

#if defined(_WIN32)
static SINE *timed; /* late_timer()'s */
#endif

static Steinberg_uint32 sine_release(SINE *n) {
  if (--n->refs) {
    return n->refs;
  }
#if defined(_WIN32)
  if (timed == n) {
    timed = NULL;
  }
#endif
  free(n);
  return 0;
}

static Steinberg_tresult sc_qi(void *s, const Steinberg_TUID iid, void **o) {
  return sine_qi(SELF(SINE, comp, s), iid, o);
}
static Steinberg_uint32 sc_ref(void *s) { return ++SELF(SINE, comp, s)->refs; }
static Steinberg_uint32 sc_rel(void *s) {
  return sine_release(SELF(SINE, comp, s));
}

/* the run loop from the host's context, a timer on it (it holds us
 * until terminate() takes it off) */
static Steinberg_tresult sc_init(void *s, struct Steinberg_FUnknown *ctx) {
  SINE *n = SELF(SINE, comp, s);
  before_initialize();
  void *loop = NULL;
  if (!n->loop && host_context &&
      host_context->lpVtbl->queryInterface(host_context,
                                           Steinberg_Linux_IRunLoop_iid,
                                           &loop) == Steinberg_kResultOk) {
    n->loop = loop;
    n->loop->lpVtbl->registerTimer(n->loop, &n->timer, 10);
  }
  return ctx ? Steinberg_kResultOk : Steinberg_kInvalidArgument;
}

static Steinberg_tresult sc_term(void *s) {
  SINE *n = SELF(SINE, comp, s);
  if (n->loop) {
    n->loop->lpVtbl->unregisterTimer(n->loop, &n->timer);
    n->loop->lpVtbl->release(n->loop);
    n->loop = NULL;
  }
  return Steinberg_kResultOk;
}

static Steinberg_tresult sc_no_ctl(void *s, Steinberg_TUID cid) {
  (void)s;
  (void)cid;
  return Steinberg_kResultFalse;
}

static Steinberg_int32 sc_bus_count(void *s, Steinberg_Vst_MediaType t,
                                    Steinberg_Vst_BusDirection d) {
  (void)s;
  return (t == Steinberg_Vst_MediaTypes_kEvent) ==
                 (d == Steinberg_Vst_BusDirections_kInput)
             ? 1
             : 0;
}

static Steinberg_tresult sc_bus_info(void *s, Steinberg_Vst_MediaType t,
                                     Steinberg_Vst_BusDirection d,
                                     Steinberg_int32 i,
                                     struct Steinberg_Vst_BusInfo *b) {
  if (i != 0 || !sc_bus_count(s, t, d)) {
    return Steinberg_kInvalidArgument;
  }
  if (t == Steinberg_Vst_MediaTypes_kEvent) {
    bus_info(b, t, d, 1, "MIDI In", 0, 1);
  } else {
    bus_info(b, t, d, 2, "Output", 0, 1);
  }
  return Steinberg_kResultOk;
}

/* Late said now: the frames it adds, a restart asked for */
static void late_now(SINE *n) {
  n->late_tick = 0;
  n->late = 1;
  n->handler->lpVtbl->restartComponent(
      n->handler, Steinberg_Vst_RestartFlags_kLatencyChanged);
}

#if defined(_WIN32)
/* under wine the tick a timer of the thread that took the state: its
 * message dispatched, as Kilohearts' sample loads are (one instance a
 * helper) */
static void CALLBACK late_timer(HWND w, UINT m, UINT_PTR id, DWORD t) {
  (void)w;
  (void)m;
  (void)t;
  KillTimer(NULL, id);
  if (timed && timed->late_tick && timed->handler) {
    late_now(timed);
  }
}
#endif

static Steinberg_tresult sc_set_state(void *s, struct Steinberg_IBStream *st) {
  SINE *n = SELF(SINE, comp, s);
  double v;
  if (!st || !read_all(st, &v, sizeof v)) {
    return Steinberg_kResultFalse;
  }
  n->level = v;
  /* a second figure, Late's: a latency the state moves, said at once
   * with no restart asked for, as Multipass and Snap Heap do */
  if (read_all(st, &v, sizeof v)) {
    if (v >= 1.5) {
      n->late_tick = 1; /* as Serum 2: asked from its run loop, later */
#if defined(_WIN32)
      timed = n;
      SetTimer(NULL, 0, 10, late_timer);
#endif
    } else {
      n->late = v >= 0.5;
      n->latency = n->late ? SINE_LATE : 0;
    }
  }
  return Steinberg_kResultOk;
}

static Steinberg_tresult sc_get_state(void *s, struct Steinberg_IBStream *st) {
  SINE *n = SELF(SINE, comp, s);
  int32_t wrote = 0;
  return st && st->lpVtbl->write(st, &n->level, sizeof n->level, &wrote) ==
                     Steinberg_kResultOk
             ? Steinberg_kResultOk
             : Steinberg_kResultFalse;
}

/* activated: Late's figure taken up (VST3's way: a latency changes
 * between setActive(false) and setActive(true)) */
static Steinberg_tresult sc_set_active(void *s, Steinberg_TBool on) {
  SINE *n = SELF(SINE, comp, s);
  if (on) {
    n->latency = n->late ? SINE_LATE : 0;
  }
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IComponentVtbl sine_comp_vt = {
    sc_qi,           sc_ref,        sc_rel,       sc_init,      sc_term,
    sc_no_ctl,       gc_io_mode,    sc_bus_count, sc_bus_info,  gc_routing,
    gc_activate_bus, sc_set_active, sc_set_state, sc_get_state,
};

static Steinberg_tresult sp_qi(void *s, const Steinberg_TUID iid, void **o) {
  return sine_qi(SELF(SINE, proc, s), iid, o);
}
static Steinberg_uint32 sp_ref(void *s) { return ++SELF(SINE, proc, s)->refs; }
static Steinberg_uint32 sp_rel(void *s) {
  return sine_release(SELF(SINE, proc, s));
}

static Steinberg_tresult sp_setup(void *s,
                                  struct Steinberg_Vst_ProcessSetup *p) {
  SINE *n = SELF(SINE, proc, s);
  if (setup(s, p) != Steinberg_kResultOk) {
    return Steinberg_kResultFalse;
  }
  n->rate = p->sampleRate;
  return Steinberg_kResultOk;
}

static Steinberg_tresult sp_process(void *s,
                                    struct Steinberg_Vst_ProcessData *d) {
  SINE *n = SELF(SINE, proc, s);
  double lv = last_value(d->inputParameterChanges, P_LEVEL);
  if (lv >= 0) {
    n->level = lv;
  }
  const double cc7 = last_value(d->inputParameterChanges, P_CC7);
  if (cc7 >= 0) {
    n->volume = cc7; /* CC 7 through its stand-in: the volume */
  }
  const double prog = last_value(d->inputParameterChanges, P_PROGRAM);
  if (prog >= 0) {
    n->program = (int)(prog * 2 + 0.5);
  }
  if (last_value(d->inputParameterChanges, P_STALL) > 0.5) {
    usleep(50000);
  }
  const double late = last_value(d->inputParameterChanges, P_LATE);
  if (late >= 0 && (late >= 0.5) != n->late) {
    n->late = late >= 0.5;
    if (n->handler) { /* from here, as some plugins do */
      n->handler->lpVtbl->restartComponent(
          n->handler, Steinberg_Vst_RestartFlags_kLatencyChanged);
    }
  }
  if (d->numSamples <= 0 || d->numOutputs < 1) {
    return Steinberg_kResultOk;
  }
  for (int c = 1; n->chans && c < 16; c++) {
    const double b = last_value(d->inputParameterChanges, CH_BEND + c);
    const double a = last_value(d->inputParameterChanges, CH_PRESS + c);
    n->ch_bend[c] = b >= 0 ? (b - 0.5) * 96 : n->ch_bend[c];
    n->ch_press[c] = a >= 0 ? a : n->ch_press[c];
  }
  struct Steinberg_Vst_IEventList *ev = d->inputEvents;
  int32_t ne = ev ? ev->lpVtbl->getEventCount(ev) : 0, e = 0;
  float **out = d->outputs[0].Steinberg_Vst_AudioBusBuffers_channelBuffers32;
  for (int32_t i = 0; i < d->numSamples; i++) {
    struct Steinberg_Vst_Event x;
    while (e < ne && ev->lpVtbl->getEvent(ev, e, &x) == Steinberg_kResultOk &&
           x.sampleOffset <= i) {
      if (x.type == Steinberg_Vst_Event_EventTypes_kNoteOnEvent) {
        n->on = 1;
        n->pitch = x.Steinberg_Vst_Event_noteOn.pitch;
        n->velocity = x.Steinberg_Vst_Event_noteOn.velocity;
        n->note_id = x.Steinberg_Vst_Event_noteOn.noteId;
        n->ch = x.Steinberg_Vst_Event_noteOn.channel & 15;
        n->tune = n->press = 0;
        n->phase = 0;
      } else if (x.type ==
                     Steinberg_Vst_Event_EventTypes_kNoteExpressionValueEvent &&
                 x.Steinberg_Vst_Event_noteExpressionValue.noteId ==
                     n->note_id &&
                 n->note_id != -1) {
        const double v = x.Steinberg_Vst_Event_noteExpressionValue.value;
        const Steinberg_Vst_NoteExpressionTypeID t =
            x.Steinberg_Vst_Event_noteExpressionValue.typeId;
        if (t == Steinberg_Vst_NoteExpressionTypeIDs_kTuningTypeID) {
          n->tune = (v - 0.5) * 240;
        } else if (t == NX_PRESSURE) {
          n->press = v;
        }
      } else if (x.type == Steinberg_Vst_Event_EventTypes_kDataEvent &&
                 x.Steinberg_Vst_Event_data.type ==
                     Steinberg_Vst_DataEvent_DataTypes_kMidiSysEx &&
                 x.Steinberg_Vst_Event_data.size == 3 &&
                 x.Steinberg_Vst_Event_data.bytes[0] == 0x7d &&
                 x.Steinberg_Vst_Event_data.bytes[1] == 0x01) {
        /* m8a: its SysEx (inside F0 .. F7): 7D 01 vv, the level vv / 127 */
        n->level = x.Steinberg_Vst_Event_data.bytes[2] / 127.0;
      } else if (x.type == Steinberg_Vst_Event_EventTypes_kPolyPressureEvent &&
                 x.Steinberg_Vst_Event_polyPressure.pitch == n->pitch) {
        n->press = x.Steinberg_Vst_Event_polyPressure.pressure;
      } else if (x.type == Steinberg_Vst_Event_EventTypes_kNoteOffEvent &&
                 x.Steinberg_Vst_Event_noteOff.pitch == n->pitch) {
        n->on = 0;
      }
      e++;
    }
    float y = 0;
    if (n->chans && n->ch) {
      n->tune = n->ch_bend[n->ch];
      n->press = n->ch_press[n->ch];
    }
    if (n->on && n->rate > 0) {
      y = (float)(n->level * n->volume * n->velocity * (1 - n->press / 2) /
                  (1 + n->program) * sin(n->phase));
      n->phase +=
          2 * M_PI * 440 * pow(2, (n->pitch + n->tune - 69) / 12.0) / n->rate;
    }
    out[0][i] = out[1][i] = y;
  }
  d->outputs[0].silenceFlags = 0;
  return Steinberg_kResultOk;
}

static Steinberg_uint32 sp_latency(void *s) {
  return (Steinberg_uint32)SELF(SINE, proc, s)->latency;
}

static struct Steinberg_Vst_IAudioProcessorVtbl sine_proc_vt = {
    sp_qi,           sp_ref,     sp_rel,       arrangements,
    get_arrangement, can_size,   sp_latency,   sp_setup,
    set_processing,  sp_process, zero_samples,
};

static Steinberg_tresult se_qi(void *s, const Steinberg_TUID iid, void **o) {
  return sine_qi(SELF(SINE, ctl, s), iid, o);
}
static Steinberg_uint32 se_ref(void *s) { return ++SELF(SINE, ctl, s)->refs; }
static Steinberg_uint32 se_rel(void *s) {
  return sine_release(SELF(SINE, ctl, s));
}

static Steinberg_int32 se_count(void *s) {
  (void)s;
  return 6;
}

static Steinberg_tresult se_info(void *s, Steinberg_int32 i,
                                 struct Steinberg_Vst_ParameterInfo *p) {
  (void)s;
  if (i < 0 || i > 5) {
    return Steinberg_kInvalidArgument;
  }
  memset(p, 0, sizeof(*p));
  if (i == 5) {
    p->id = P_PROGRAM;
    str16(p->title, "Program", 128);
    p->stepCount = 2;
    p->flags = Steinberg_Vst_ParameterInfo_ParameterFlags_kIsProgramChange |
               Steinberg_Vst_ParameterInfo_ParameterFlags_kIsList |
               Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden;
    return Steinberg_kResultOk;
  }
  if (i == 4) {
    p->id = P_LATE;
    str16(p->title, "Late", 128);
    p->stepCount = 1;
    p->flags = Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden;
    return Steinberg_kResultOk;
  }
  if (i == 3) {
    p->id = P_TICKS;
    str16(p->title, "Ticks", 128);
    p->stepCount = 1;
    p->flags = Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden |
               Steinberg_Vst_ParameterInfo_ParameterFlags_kIsReadOnly;
    return Steinberg_kResultOk;
  }
  if (i == 2) {
    p->id = P_CC7;
    str16(p->title, "MIDI CC 7", 128);
    return Steinberg_kResultOk;
  }
  p->id = i ? P_STALL : P_LEVEL;
  str16(p->title, i ? "Stall" : "Level", 128);
  str16(p->shortTitle, i ? "Stall" : "Lvl", 128);
  p->stepCount = i;
  p->defaultNormalizedValue = i ? 0 : 0.5;
  p->flags = i ? Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden
               : Steinberg_Vst_ParameterInfo_ParameterFlags_kCanAutomate;
  return Steinberg_kResultOk;
}

static Steinberg_tresult se_to_string(void *s, Steinberg_Vst_ParamID id,
                                      Steinberg_Vst_ParamValue v,
                                      Steinberg_Vst_String128 out) {
  (void)s;
  char t[32];
  if (id != P_LEVEL) {
    return Steinberg_kInvalidArgument;
  }
  snprintf(t, sizeof t, "%.0f%%", v * 100);
  str16(out, t, 128);
  return Steinberg_kResultOk;
}

static Steinberg_tresult se_from_string(void *s, Steinberg_Vst_ParamID id,
                                        Steinberg_Vst_TChar *in,
                                        Steinberg_Vst_ParamValue *v) {
  (void)s;
  (void)id;
  (void)in;
  (void)v;
  return Steinberg_kResultFalse;
}

static Steinberg_Vst_ParamValue same(void *s, Steinberg_Vst_ParamID id,
                                     Steinberg_Vst_ParamValue v) {
  (void)s;
  (void)id;
  return v;
}

static Steinberg_Vst_ParamValue se_get(void *s, Steinberg_Vst_ParamID id) {
  const SINE *n = SELF(SINE, ctl, s);
  return id == P_LEVEL   ? n->level
         : id == P_CC7   ? n->cc7_shown
         : id == P_TICKS ? n->ticks >= 3
                         : 0;
}

static Steinberg_tresult se_set(void *s, Steinberg_Vst_ParamID id,
                                Steinberg_Vst_ParamValue v) {
  if (id == P_CC7) { /* the controller's view of it, as a host tells it */
    SELF(SINE, ctl, s)->cc7_shown = v;
    return Steinberg_kResultOk;
  }
  if (id != P_LEVEL) {
    return Steinberg_kInvalidArgument;
  }
  SELF(SINE, ctl, s)->level = v;
  return Steinberg_kResultOk;
}

static Steinberg_tresult se_handler(void *s,
                                    struct Steinberg_Vst_IComponentHandler *h) {
  SELF(SINE, ctl, s)->handler = h;
  return Steinberg_kResultOk;
}

static Steinberg_tresult se_init(void *s, struct Steinberg_FUnknown *ctx) {
  (void)s;
  return ctx ? Steinberg_kResultOk : Steinberg_kInvalidArgument;
}

static struct Steinberg_Vst_IEditControllerVtbl sine_ctl_vt = {
    se_qi,    se_ref,   se_rel,   se_init, ok0,          ec_state,
    ec_state, ec_state, se_count, se_info, se_to_string, se_from_string,
    same,     same,     se_get,   se_set,  se_handler,   no_view,
};

static Steinberg_tresult sm_qi(void *s, const Steinberg_TUID iid, void **o) {
  return sine_qi(SELF(SINE, midi, s), iid, o);
}
static Steinberg_uint32 sm_ref(void *s) { return ++SELF(SINE, midi, s)->refs; }
static Steinberg_uint32 sm_rel(void *s) {
  return sine_release(SELF(SINE, midi, s));
}

static Steinberg_tresult sm_assign(void *s, Steinberg_int32 bus,
                                   Steinberg_int16 channel,
                                   Steinberg_Vst_CtrlNumber cc,
                                   Steinberg_Vst_ParamID *id) {
  SINE *n = SELF(SINE, midi, s);
  /* e5c2: a channel of its own's bend, aftertouch and CC 74 (JUCE's) */
  if (n->chans && bus == 0 && channel >= 1 && channel <= 15 &&
      (cc == Steinberg_Vst_ControllerNumbers_kPitchBend ||
       cc == Steinberg_Vst_ControllerNumbers_kAfterTouch || cc == 74)) {
    *id =
        (Steinberg_Vst_ParamID)((cc == Steinberg_Vst_ControllerNumbers_kPitchBend
                                     ? CH_BEND
                                 : cc == 74 ? CH_TIMBRE
                                            : CH_PRESS) +
                                channel);
    return Steinberg_kResultOk;
  }
  /* CC 7, and pitch bend too (its middle heard as half: what a host's
   * bend onto a normalized parameter must give) */
  if (bus != 0 || channel < 0 || channel > 15 ||
      (cc != 7 && cc != Steinberg_Vst_ControllerNumbers_kPitchBend)) {
    return Steinberg_kResultFalse;
  }
  *id = P_CC7;
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IMidiMappingVtbl sine_midi_vt = {
    sm_qi,
    sm_ref,
    sm_rel,
    sm_assign,
};

/* its note expressions (m7 e5c): tuning, brightness (taken, unheard) and
 * a pressure of its own; a finger's X, Y and pressure mapped onto them */
static Steinberg_tresult snx_qi(void *s, const Steinberg_TUID iid, void **o) {
  return sine_qi(SELF(SINE, nx, s), iid, o);
}
static Steinberg_uint32 snx_ref(void *s) { return ++SELF(SINE, nx, s)->refs; }
static Steinberg_uint32 snx_rel(void *s) {
  return sine_release(SELF(SINE, nx, s));
}

static const Steinberg_Vst_NoteExpressionTypeID NX_TYPES[] = {
    Steinberg_Vst_NoteExpressionTypeIDs_kTuningTypeID,
    Steinberg_Vst_NoteExpressionTypeIDs_kBrightnessTypeID, NX_PRESSURE};

static Steinberg_int32 snx_count(void *s, Steinberg_int32 bus,
                                 Steinberg_int16 channel) {
  (void)s;
  (void)channel;
  return bus == 0 ? 3 : 0;
}

static Steinberg_tresult
snx_info(void *s, Steinberg_int32 bus, Steinberg_int16 channel,
         Steinberg_int32 i, struct Steinberg_Vst_NoteExpressionTypeInfo *x) {
  (void)s;
  (void)channel;
  if (bus != 0 || i < 0 || i > 2 || !x) {
    return Steinberg_kInvalidArgument;
  }
  memset(x, 0, sizeof *x);
  static const char *const names[] = {"Tuning", "Brightness", "Pressure"};
  x->typeId = NX_TYPES[i];
  str16(x->title, names[i], 128);
  str16(x->shortTitle, names[i], 128);
  x->valueDesc.defaultValue = i == 0 ? 0.5 : 0.0;
  x->valueDesc.maximum = 1.0;
  x->associatedParameterId = (Steinberg_Vst_ParamID)-1;
  x->flags =
      i == 0
          ? Steinberg_Vst_NoteExpressionTypeInfo_NoteExpressionTypeFlags_kIsBipolar
          : 0;
  return Steinberg_kResultOk;
}

static Steinberg_tresult snx_str(void *s, Steinberg_int32 bus,
                                 Steinberg_int16 channel,
                                 Steinberg_Vst_NoteExpressionTypeID id,
                                 Steinberg_Vst_NoteExpressionValue v,
                                 Steinberg_Vst_String128 out) {
  (void)s;
  (void)bus;
  (void)channel;
  (void)id;
  char t[32];
  snprintf(t, sizeof t, "%.3f", v);
  str16(out, t, 128);
  return Steinberg_kResultOk;
}

static Steinberg_tresult snx_val(void *s, Steinberg_int32 bus,
                                 Steinberg_int16 channel,
                                 Steinberg_Vst_NoteExpressionTypeID id,
                                 const Steinberg_Vst_TChar *str,
                                 Steinberg_Vst_NoteExpressionValue *v) {
  (void)s;
  (void)bus;
  (void)channel;
  (void)id;
  (void)str;
  (void)v;
  return Steinberg_kResultFalse;
}

static struct Steinberg_Vst_INoteExpressionControllerVtbl sine_nx_vt = {
    snx_qi, snx_ref, snx_rel, snx_count, snx_info, snx_str, snx_val};

static Steinberg_tresult spu_qi(void *s, const Steinberg_TUID iid, void **o) {
  return sine_qi(SELF(SINE, pui, s), iid, o);
}
static Steinberg_uint32 spu_ref(void *s) { return ++SELF(SINE, pui, s)->refs; }
static Steinberg_uint32 spu_rel(void *s) {
  return sine_release(SELF(SINE, pui, s));
}

static Steinberg_tresult spu_map(void *s, Steinberg_int32 bus,
                                 Steinberg_int16 channel,
                                 struct Steinberg_Vst_PhysicalUIMapList *l) {
  (void)s;
  (void)channel;
  if (bus != 0 || !l) {
    return Steinberg_kInvalidArgument;
  }
  for (Steinberg_uint32 i = 0; i < l->count; i++) {
    const Steinberg_Vst_PhysicalUITypeID u = l->map[i].physicalUITypeID;
    l->map[i].noteExpressionTypeID =
        u == Steinberg_Vst_PhysicalUITypeIDs_kPUIXMovement
            ? Steinberg_Vst_NoteExpressionTypeIDs_kTuningTypeID
        : u == Steinberg_Vst_PhysicalUITypeIDs_kPUIYMovement
            ? Steinberg_Vst_NoteExpressionTypeIDs_kBrightnessTypeID
        : u == Steinberg_Vst_PhysicalUITypeIDs_kPUIPressure
            ? NX_PRESSURE
            : Steinberg_Vst_NoteExpressionTypeIDs_kInvalidTypeID;
  }
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_INoteExpressionPhysicalUIMappingVtbl sine_pui_vt = {
    spu_qi, spu_ref, spu_rel, spu_map};

static Steinberg_tresult st_qi(void *s, const Steinberg_TUID iid, void **o) {
  return sine_qi(SELF(SINE, timer, s), iid, o);
}
static Steinberg_uint32 st_ref(void *s) { return ++SELF(SINE, timer, s)->refs; }
static Steinberg_uint32 st_rel(void *s) {
  return sine_release(SELF(SINE, timer, s));
}
static void st_tick(void *s) {
  SINE *n = SELF(SINE, timer, s);
  n->ticks++;
  if (n->late_tick && n->handler) {
    late_now(n);
  }
}

static struct Steinberg_Linux_ITimerHandlerVtbl sine_timer_vt = {
    st_qi, st_ref, st_rel, st_tick};

static void *sine_new(void) {
  SINE *n = calloc(1, sizeof(*n));
  if (n) {
    n->comp.lpVtbl = &sine_comp_vt;
    n->proc.lpVtbl = &sine_proc_vt;
    n->ctl.lpVtbl = &sine_ctl_vt;
    n->midi.lpVtbl = &sine_midi_vt;
    n->nx.lpVtbl = &sine_nx_vt;
    n->pui.lpVtbl = &sine_pui_vt;
    n->note_id = -1;
    n->chans = getenv("DAW_TEST_PLUGIN_MPE") != NULL;
    n->timer.lpVtbl = &sine_timer_vt;
    n->refs = 1;
    n->level = 0.5;
    n->volume = 1;
  }
  return n ? &n->comp : NULL;
}

/* --- the fifth: a note effect (m8b) --------------------------------------
 * MIDI in, MIDI out, no audio and no controller: each note it's given
 * sent on, and a fifth above it, at its offset. */

typedef struct {
  struct Steinberg_Vst_IComponent comp;
  struct Steinberg_Vst_IAudioProcessor proc;
  uint32_t refs;
} FIFTH;

static Steinberg_tresult fifth_qi(FIFTH *f, const Steinberg_TUID iid,
                                  void **obj) {
  if (EQ(iid, Steinberg_FUnknown_iid) || EQ(iid, Steinberg_IPluginBase_iid) ||
      EQ(iid, Steinberg_Vst_IComponent_iid)) {
    *obj = &f->comp;
  } else if (EQ(iid, Steinberg_Vst_IAudioProcessor_iid)) {
    *obj = &f->proc;
  } else {
    *obj = NULL;
    return Steinberg_kNoInterface;
  }
  f->refs++;
  return Steinberg_kResultOk;
}

static Steinberg_uint32 fifth_release(FIFTH *f) {
  if (--f->refs) {
    return f->refs;
  }
  free(f);
  return 0;
}

static Steinberg_tresult fc_qi(void *s, const Steinberg_TUID iid, void **o) {
  return fifth_qi(SELF(FIFTH, comp, s), iid, o);
}
static Steinberg_uint32 fc_ref(void *s) { return ++SELF(FIFTH, comp, s)->refs; }
static Steinberg_uint32 fc_rel(void *s) {
  return fifth_release(SELF(FIFTH, comp, s));
}

static Steinberg_tresult fc_init(void *s, struct Steinberg_FUnknown *ctx) {
  (void)s;
  return ctx ? Steinberg_kResultOk : Steinberg_kInvalidArgument;
}

static Steinberg_tresult fc_term(void *s) {
  (void)s;
  return Steinberg_kResultOk;
}

static Steinberg_int32 fc_bus_count(void *s, Steinberg_Vst_MediaType t,
                                    Steinberg_Vst_BusDirection d) {
  (void)s;
  (void)d;
  return t == Steinberg_Vst_MediaTypes_kEvent ? 1 : 0;
}

static Steinberg_tresult fc_bus_info(void *s, Steinberg_Vst_MediaType t,
                                     Steinberg_Vst_BusDirection d,
                                     Steinberg_int32 i,
                                     struct Steinberg_Vst_BusInfo *b) {
  if (i != 0 || !fc_bus_count(s, t, d)) {
    return Steinberg_kInvalidArgument;
  }
  bus_info(b, t, d, 1,
           d == Steinberg_Vst_BusDirections_kInput ? "MIDI In" : "MIDI Out", 0,
           1);
  return Steinberg_kResultOk;
}

static Steinberg_tresult fc_activate_bus(void *s, Steinberg_Vst_MediaType t,
                                         Steinberg_Vst_BusDirection d,
                                         Steinberg_int32 i,
                                         Steinberg_TBool on) {
  (void)on;
  return i == 0 && fc_bus_count(s, t, d) ? Steinberg_kResultOk
                                         : Steinberg_kInvalidArgument;
}

static Steinberg_tresult fc_state(void *s, struct Steinberg_IBStream *st) {
  (void)s;
  (void)st;
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IComponentVtbl fifth_comp_vt = {
    fc_qi,           fc_ref,        fc_rel,       fc_init,     fc_term,
    sc_no_ctl,       gc_io_mode,    fc_bus_count, fc_bus_info, gc_routing,
    fc_activate_bus, gc_set_active, fc_state,     fc_state,
};

static Steinberg_tresult fp_qi(void *s, const Steinberg_TUID iid, void **o) {
  return fifth_qi(SELF(FIFTH, proc, s), iid, o);
}
static Steinberg_uint32 fp_ref(void *s) { return ++SELF(FIFTH, proc, s)->refs; }
static Steinberg_uint32 fp_rel(void *s) {
  return fifth_release(SELF(FIFTH, proc, s));
}

static Steinberg_tresult fp_process(void *s,
                                    struct Steinberg_Vst_ProcessData *d) {
  (void)s;
  struct Steinberg_Vst_IEventList *in = d->inputEvents, *out = d->outputEvents;
  const int32_t n = in ? in->lpVtbl->getEventCount(in) : 0;
  for (int32_t i = 0; out && i < n; i++) {
    struct Steinberg_Vst_Event e;
    if (in->lpVtbl->getEvent(in, i, &e) != Steinberg_kResultOk) {
      continue;
    }
    const int on = e.type == Steinberg_Vst_Event_EventTypes_kNoteOnEvent;
    if (!on && e.type != Steinberg_Vst_Event_EventTypes_kNoteOffEvent) {
      continue;
    }
    out->lpVtbl->addEvent(out, &e);
    if (on) {
      e.Steinberg_Vst_Event_noteOn.pitch += 7;
    } else {
      e.Steinberg_Vst_Event_noteOff.pitch += 7;
    }
    out->lpVtbl->addEvent(out, &e);
  }
  return Steinberg_kResultOk;
}

static Steinberg_uint32 fp_latency(void *s) {
  (void)s;
  return 0;
}

static struct Steinberg_Vst_IAudioProcessorVtbl fifth_proc_vt = {
    fp_qi,      fp_ref, fp_rel,         arrangements, get_arrangement, can_size,
    fp_latency, setup,  set_processing, fp_process,   zero_samples,
};

static void *fifth_new(void) {
  FIFTH *f = calloc(1, sizeof(*f));
  if (f) {
    f->comp.lpVtbl = &fifth_comp_vt;
    f->proc.lpVtbl = &fifth_proc_vt;
    f->refs = 1;
  }
  return f ? &f->comp : NULL;
}

/* --- the factory ---------------------------------------------------------- */

static const struct {
  const char *cid;
  const char *category, *name, *sub;
  void *(*make)(void);
} CLASSES[] = {
    {CID_GAIN, "Audio Module Class", "ctui-daw Test Gain", "Fx|Tools",
     gain_new},
    {CID_GAIN_CTL, "Component Controller Class", "ctui-daw Test Gain", "",
     gain_ctl_new},
    {CID_SINE, "Audio Module Class", "ctui-daw Test Sine", "Instrument|Synth",
     sine_new},
    {CID_FIFTH, "Audio Module Class", "ctui-daw Test Fifth", "Fx", fifth_new},
};
#define N_CLASSES ((int)(sizeof CLASSES / sizeof CLASSES[0]))

static Steinberg_tresult f_qi(void *s, const Steinberg_TUID iid, void **o) {
  if (EQ(iid, Steinberg_FUnknown_iid) ||
      EQ(iid, Steinberg_IPluginFactory_iid) ||
      EQ(iid, Steinberg_IPluginFactory2_iid) ||
      EQ(iid, Steinberg_IPluginFactory3_iid)) {
    *o = s;
    return Steinberg_kResultOk;
  }
  *o = NULL;
  return Steinberg_kNoInterface;
}

static Steinberg_tresult f_info(void *s, struct Steinberg_PFactoryInfo *i) {
  (void)s;
  memset(i, 0, sizeof(*i));
  str8(i->vendor, "ctui-daw tests", sizeof i->vendor);
  return Steinberg_kResultOk;
}

static Steinberg_int32 f_count(void *s) {
  (void)s;
  return N_CLASSES;
}

static Steinberg_tresult f_class(void *s, Steinberg_int32 i,
                                 struct Steinberg_PClassInfo *c) {
  (void)s;
  if (i < 0 || i >= N_CLASSES) {
    return Steinberg_kInvalidArgument;
  }
  memset(c, 0, sizeof(*c));
  memcpy(c->cid, CLASSES[i].cid, 16);
  c->cardinality = Steinberg_PClassInfo_ClassCardinality_kManyInstances;
  str8(c->category, CLASSES[i].category, sizeof c->category);
  str8(c->name, CLASSES[i].name, sizeof c->name);
  return Steinberg_kResultOk;
}

static Steinberg_tresult f_class2(void *s, Steinberg_int32 i,
                                  struct Steinberg_PClassInfo2 *c) {
  struct Steinberg_PClassInfo c1;
  if (f_class(s, i, &c1) != Steinberg_kResultOk) {
    return Steinberg_kInvalidArgument;
  }
  memset(c, 0, sizeof(*c));
  memcpy(c->cid, c1.cid, 16);
  c->cardinality = c1.cardinality;
  memcpy(c->category, c1.category, sizeof c->category);
  memcpy(c->name, c1.name, sizeof c->name);
  str8(c->subCategories, CLASSES[i].sub, sizeof c->subCategories);
  str8(c->vendor, "ctui-daw tests", sizeof c->vendor);
  str8(c->version, "1.0.0", sizeof c->version);
  str8(c->sdkVersion, "VST 3.8.1", sizeof c->sdkVersion);
  return Steinberg_kResultOk;
}

static Steinberg_tresult f_create(void *s, Steinberg_FIDString cid,
                                  Steinberg_FIDString iid, void **obj) {
  (void)s;
  *obj = NULL;
  for (int i = 0; i < N_CLASSES; i++) {
    if (EQ(cid, CLASSES[i].cid)) {
      struct Steinberg_FUnknown *u = CLASSES[i].make();
      if (!u) {
        return Steinberg_kOutOfMemory;
      }
      Steinberg_tresult r = u->lpVtbl->queryInterface(u, iid, obj);
      u->lpVtbl->release(u);
      return r;
    }
  }
  return Steinberg_kNoInterface;
}

static Steinberg_tresult f_unicode(void *s, Steinberg_int32 i,
                                   struct Steinberg_PClassInfoW *c) {
  (void)s;
  (void)i;
  (void)c;
  return Steinberg_kNotImplemented;
}

static Steinberg_tresult f_context(void *s, struct Steinberg_FUnknown *ctx) {
  (void)s;
  host_context = ctx;
  return Steinberg_kResultOk;
}

static struct Steinberg_IPluginFactory3Vtbl factory_vt = {
    f_qi,    no_ref,   no_ref,   f_info,    f_count,
    f_class, f_create, f_class2, f_unicode, f_context,
};

static struct Steinberg_IPluginFactory3 factory = {&factory_vt};

bool ModuleEntry(void *handle);
bool ModuleExit(void);
struct Steinberg_IPluginFactory *GetPluginFactory(void);

bool ModuleEntry(void *handle) {
  (void)handle;
  return true;
}

bool ModuleExit(void) {
  host_context = NULL;
  return true;
}

struct Steinberg_IPluginFactory *GetPluginFactory(void) {
  return (struct Steinberg_IPluginFactory *)&factory;
}
