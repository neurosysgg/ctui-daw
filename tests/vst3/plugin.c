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

static void str16(Steinberg_char16 *out, const char *text, size_t cap) {
  size_t i = 0;
  for (; text[i] && i + 1 < cap; i++) {
    out[i] = (Steinberg_char16)(unsigned char)text[i];
  }

  out[i] = 0;
}

static void str8(char *out, const char *text, size_t cap) {
  snprintf(out, cap, "%s", text);
}

static void bus_info(struct Steinberg_Vst_BusInfo *info, Steinberg_int32 media,
                     Steinberg_int32 dir, int channels, const char *name,
                     int aux, int active) {
  memset(info, 0, sizeof(*info));
  info->mediaType = media;
  info->direction = dir;
  info->channelCount = channels;
  str16(info->name, name, 128);
  info->busType =
      aux ? Steinberg_Vst_BusTypes_kAux : Steinberg_Vst_BusTypes_kMain;
  info->flags = active ? Steinberg_Vst_BusInfo_BusFlags_kDefaultActive : 0;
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
static int read_all(struct Steinberg_IBStream *stream, void *to, int32_t len) {
  int32_t got = 0;
  return stream->lpVtbl->read(stream, to, len, &got) == Steinberg_kResultOk &&
         got == len;
}

/* the last value of each queue for an id in the block, or -1 */
static double last_value(struct Steinberg_Vst_IParameterChanges *ch,
                         Steinberg_Vst_ParamID id) {
  double value = -1;
  int32_t count = ch ? ch->lpVtbl->getParameterCount(ch) : 0;

  for (int32_t i = 0; i < count; i++) {
    struct Steinberg_Vst_IParamValueQueue *q =
        ch->lpVtbl->getParameterData(ch, i);
    int32_t pts = q ? q->lpVtbl->getPointCount(q) : 0;

    if (q && pts > 0 && q->lpVtbl->getParameterId(q) == id) {
      int32_t off;
      q->lpVtbl->getPoint(q, pts - 1, &off, &value);
    }
  }

  return value;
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

static Steinberg_tresult gain_qi(GAIN *gain, const Steinberg_TUID iid,
                                 void **obj) {
  if (EQ(iid, Steinberg_FUnknown_iid) || EQ(iid, Steinberg_IPluginBase_iid) ||
      EQ(iid, Steinberg_Vst_IComponent_iid)) {
    *obj = &gain->comp;
  }

  else if (EQ(iid, Steinberg_Vst_IAudioProcessor_iid)) {
    *obj = &gain->proc;
  }

  else if (EQ(iid, Steinberg_Vst_IConnectionPoint_iid)) {
    *obj = &gain->conn;
  }

  else {
    *obj = NULL;
    return Steinberg_kNoInterface;
  }

  gain->refs++;
  return Steinberg_kResultOk;
}

static Steinberg_uint32 gain_release(GAIN *gain) {
  if (--gain->refs) {
    return gain->refs;
  }

  free(gain);
  return 0;
}

static Steinberg_tresult gc_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  return gain_qi(SELF(GAIN, comp, self), iid, object);
}
static Steinberg_uint32 gc_ref(void *self) {
  return ++SELF(GAIN, comp, self)->refs;
}
static Steinberg_uint32 gc_rel(void *self) {
  return gain_release(SELF(GAIN, comp, self));
}

static Steinberg_tresult gc_init(void *self, struct Steinberg_FUnknown *ctx) {
  (void)self;
  before_initialize();
  return ctx ? Steinberg_kResultOk : Steinberg_kInvalidArgument;
}

static Steinberg_tresult ok0(void *self) {
  (void)self;
  return Steinberg_kResultOk;
}

static Steinberg_tresult gc_ctl_cid(void *self, Steinberg_TUID cid) {
  (void)self;
  memcpy(cid, CID_GAIN_CTL, 16);
  return Steinberg_kResultOk;
}

static Steinberg_tresult gc_io_mode(void *self, Steinberg_Vst_IoMode mode) {
  (void)self;
  (void)mode;
  return Steinberg_kResultOk;
}

/* its outputs: one, or $DAW_TEST_PLUGIN_OUTS (aux ones past the first,
 * Multipass-like: more than the DAW takes) */
static Steinberg_int32 outs(void) {
  const char *env_value = getenv("DAW_TEST_PLUGIN_OUTS");
  const int value = env_value ? atoi(env_value) : 1;
  return value < 1 ? 1 : value > 64 ? 64 : value;
}

static Steinberg_int32 gc_bus_count(void *self, Steinberg_Vst_MediaType type,
                                    Steinberg_Vst_BusDirection direction) {
  (void)self;
  if (type != Steinberg_Vst_MediaTypes_kAudio) {
    return 0;
  }

  return direction == Steinberg_Vst_BusDirections_kInput ? 2 : outs();
}

static Steinberg_tresult gc_bus_info(void *self, Steinberg_Vst_MediaType type,
                                     Steinberg_Vst_BusDirection direction,
                                     Steinberg_int32 i,
                                     struct Steinberg_Vst_BusInfo *info) {
  if (i < 0 || i >= gc_bus_count(self, type, direction)) {
    return Steinberg_kInvalidArgument;
  }

  if (direction == Steinberg_Vst_BusDirections_kOutput) {
    bus_info(info, type, direction, 2, i ? "Aux Out" : "Output", i, !i);
  }

  else {
    bus_info(info, type, direction, 2, i ? "Sidechain" : "Input", i, !i);
  }

  return Steinberg_kResultOk;
}

static Steinberg_tresult gc_routing(void *self,
                                    struct Steinberg_Vst_RoutingInfo *in,
                                    struct Steinberg_Vst_RoutingInfo *out) {
  (void)self;
  (void)in;
  (void)out;

  return Steinberg_kNotImplemented;
}

static Steinberg_tresult gc_activate_bus(void *self,
                                         Steinberg_Vst_MediaType type,
                                         Steinberg_Vst_BusDirection direction,
                                         Steinberg_int32 i,
                                         Steinberg_TBool on) {
  (void)on;
  return i >= 0 && i < gc_bus_count(self, type, direction)
             ? Steinberg_kResultOk
             : Steinberg_kInvalidArgument;
}

static Steinberg_tresult gc_set_active(void *self, Steinberg_TBool on) {
  (void)self;
  (void)on;
  return Steinberg_kResultOk;
}

/* the state: gain and bypass, two doubles */
static Steinberg_tresult gc_set_state(void *self,
                                      struct Steinberg_IBStream *stream) {
  GAIN *gain = SELF(GAIN, comp, self);
  double values[2];

  if (!stream || !read_all(stream, values, sizeof values)) {
    return Steinberg_kResultFalse;
  }

  gain->gain = values[0];
  gain->bypass = values[1];
  return Steinberg_kResultOk;
}

static Steinberg_tresult gc_get_state(void *self,
                                      struct Steinberg_IBStream *stream) {
  GAIN *gain = SELF(GAIN, comp, self);
  double values[2] = {gain->gain, gain->bypass};
  int32_t wrote = 0;

  return stream &&
                 stream->lpVtbl->write(stream, values, sizeof values, &wrote) ==
                     Steinberg_kResultOk &&
                 wrote == (int32_t)sizeof values
             ? Steinberg_kResultOk
             : Steinberg_kResultFalse;
}

static struct Steinberg_Vst_IComponentVtbl gain_comp_vt = {
    gc_qi,           gc_ref,        gc_rel,       gc_init,      ok0,
    gc_ctl_cid,      gc_io_mode,    gc_bus_count, gc_bus_info,  gc_routing,
    gc_activate_bus, gc_set_active, gc_set_state, gc_get_state,
};

static Steinberg_tresult gp_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  return gain_qi(SELF(GAIN, proc, self), iid, object);
}
static Steinberg_uint32 gp_ref(void *self) {
  return ++SELF(GAIN, proc, self)->refs;
}
static Steinberg_uint32 gp_rel(void *self) {
  return gain_release(SELF(GAIN, proc, self));
}

static Steinberg_tresult arrangements(void *self,
                                      Steinberg_Vst_SpeakerArrangement *in,
                                      Steinberg_int32 in_count,
                                      Steinberg_Vst_SpeakerArrangement *out,
                                      Steinberg_int32 out_count) {
  (void)self;
  for (Steinberg_int32 i = 0; i < in_count; i++) {
    if (in[i] != STEREO) {
      return Steinberg_kResultFalse;
    }
  }

  for (Steinberg_int32 i = 0; i < out_count; i++) {
    if (out[i] != STEREO) {
      return Steinberg_kResultFalse;
    }
  }

  return Steinberg_kResultOk;
}

static Steinberg_tresult
get_arrangement(void *self, Steinberg_Vst_BusDirection direction,
                Steinberg_int32 i,
                Steinberg_Vst_SpeakerArrangement *arrangement) {
  (void)self;
  (void)direction;
  (void)i;
  *arrangement = STEREO;

  return Steinberg_kResultOk;
}

static Steinberg_tresult can_size(void *self, Steinberg_int32 size) {
  (void)self;
  return size == Steinberg_Vst_SymbolicSampleSizes_kSample32
             ? Steinberg_kResultOk
             : Steinberg_kResultFalse;
}

static Steinberg_uint32 zero_samples(void *self) {
  (void)self;
  return 0;
}

static Steinberg_tresult setup(void *self,
                               struct Steinberg_Vst_ProcessSetup *setup) {
  (void)self;
  return setup && setup->symbolicSampleSize ==
                      Steinberg_Vst_SymbolicSampleSizes_kSample32
             ? Steinberg_kResultOk
             : Steinberg_kResultFalse;
}

static Steinberg_tresult set_processing(void *self, Steinberg_TBool on) {
  (void)self;
  (void)on;
  return Steinberg_kResultOk;
}

/* a queue's value at frame i, walking its points (*at the next) */
static void step_queue(struct Steinberg_Vst_IParamValueQueue *q, int32_t *at,
                       int32_t frame, double *value) {
  int32_t count = q->lpVtbl->getPointCount(q);
  while (*at < count) {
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

static Steinberg_tresult gp_process(void *self,
                                    struct Steinberg_Vst_ProcessData *data) {
  GAIN *gain = SELF(GAIN, proc, self);
  struct Steinberg_Vst_IParameterChanges *ch = data->inputParameterChanges;
  struct Steinberg_Vst_IParamValueQueue *q[N_GAIN_PARAMS] = {0};
  int32_t at[N_GAIN_PARAMS] = {0};
  int32_t count = ch ? ch->lpVtbl->getParameterCount(ch) : 0;

  for (int32_t i = 0; i < count; i++) {
    struct Steinberg_Vst_IParamValueQueue *pq =
        ch->lpVtbl->getParameterData(ch, i);
    Steinberg_Vst_ParamID id = pq ? pq->lpVtbl->getParameterId(pq) : 99;

    if (id < N_GAIN_PARAMS) {
      q[id] = pq;
    }
  }

  double *values[N_GAIN_PARAMS] = {&gain->gain, &gain->bypass, &gain->crash,
                                   &gain->hang, NULL};
  int32_t frames = data->numSamples;

  /* a block without audio carries only parameter changes */
  if (frames <= 0 || data->numOutputs < 1 || data->numInputs < 1) {
    for (int p = 0; p < P_LINKED; p++) {
      if (q[p]) {
        step_queue(q[p], &at[p], INT32_MAX, values[p]);
      }
    }

    return Steinberg_kResultOk;
  }

  float **in = data->inputs[0].Steinberg_Vst_AudioBusBuffers_channelBuffers32;
  float **out = data->outputs[0].Steinberg_Vst_AudioBusBuffers_channelBuffers32;

  for (int32_t i = 0; i < frames; i++) {
    for (int p = 0; p < P_LINKED; p++) {
      if (q[p]) {
        step_queue(q[p], &at[p], i, values[p]);
      }
    }

    if (gain->crash > 0.5) {
      abort();
    }

    while (gain->hang > 0.5) {
      pause();
    }

    float factor = gain->bypass > 0.5 ? 1.0f : (float)(gain->gain * 2.0);
    for (int c = 0; c < 2; c++) {
      out[c][i] = in[c][i] * factor;
    }

    /* the aux outputs written whatever's asked: every bus's buffers must
     * be there */
    for (int32_t b = 1; b < data->numOutputs; b++) {
      float **o =
          data->outputs[b].Steinberg_Vst_AudioBusBuffers_channelBuffers32;
      for (int c = 0; c < data->outputs[b].numChannels; c++) {
        o[c][i] = 9.0f;
      }
    }
  }

  data->outputs[0].silenceFlags = 0;
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IAudioProcessorVtbl gain_proc_vt = {
    gp_qi,           gp_ref,     gp_rel,       arrangements,
    get_arrangement, can_size,   zero_samples, setup,
    set_processing,  gp_process, zero_samples,
};

static Steinberg_tresult gx_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  return gain_qi(SELF(GAIN, conn, self), iid, object);
}
static Steinberg_uint32 gx_ref(void *self) {
  return ++SELF(GAIN, conn, self)->refs;
}
static Steinberg_uint32 gx_rel(void *self) {
  return gain_release(SELF(GAIN, conn, self));
}

/* connected: a hello to the controller, in a message the host made */
static Steinberg_tresult
gx_connect(void *self, struct Steinberg_Vst_IConnectionPoint *point) {
  GAIN *gain = SELF(GAIN, conn, self);
  gain->peer = point;
  struct Steinberg_Vst_IHostApplication *app = NULL;

  if (!host_context || host_context->lpVtbl->queryInterface(
                           host_context, Steinberg_Vst_IHostApplication_iid,
                           (void **)&app) != Steinberg_kResultOk) {
    return Steinberg_kResultOk;
  }

  Steinberg_TUID cid;
  Steinberg_TUID iid;

  memcpy(cid, Steinberg_Vst_IMessage_iid, 16);
  memcpy(iid, Steinberg_Vst_IMessage_iid, 16);
  struct Steinberg_Vst_IMessage *message = NULL;

  if (app->lpVtbl->createInstance(app, cid, iid, (void **)&message) ==
          Steinberg_kResultOk &&
      message) {
    message->lpVtbl->setMessageID(message, "ctui-daw-test.hello");
    struct Steinberg_Vst_IAttributeList *list =
        message->lpVtbl->getAttributes(message);
    list->lpVtbl->setInt(list, "n", 42);
    Steinberg_char16 hi[8];

    str16(hi, "hi", 8);
    list->lpVtbl->setString(list, "s", hi);
    point->lpVtbl->notify(point, message);
    message->lpVtbl->release(message);
  }

  app->lpVtbl->release(app);
  return Steinberg_kResultOk;
}

static Steinberg_tresult
gx_disconnect(void *self, struct Steinberg_Vst_IConnectionPoint *point) {
  (void)point;
  SELF(GAIN, conn, self)->peer = NULL;
  return Steinberg_kResultOk;
}

static Steinberg_tresult gx_notify(void *self,
                                   struct Steinberg_Vst_IMessage *message) {
  (void)self;
  (void)message;
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IConnectionPointVtbl gain_conn_vt = {
    gx_qi, gx_ref, gx_rel, gx_connect, gx_disconnect, gx_notify,
};

static void *gain_new(void) {
  GAIN *gain = calloc(1, sizeof(*gain));
  if (gain) {
    gain->comp.lpVtbl = &gain_comp_vt;
    gain->proc.lpVtbl = &gain_proc_vt;
    gain->conn.lpVtbl = &gain_conn_vt;
    gain->refs = 1;
    gain->gain = 0.5;
  }

  return gain ? &gain->comp : NULL;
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

static Steinberg_tresult ctl_qi(GAINCTL *gainctl, const Steinberg_TUID iid,
                                void **obj) {
  if (EQ(iid, Steinberg_FUnknown_iid) || EQ(iid, Steinberg_IPluginBase_iid) ||
      EQ(iid, Steinberg_Vst_IEditController_iid)) {
    *obj = &gainctl->ctl;
  }

  else if (EQ(iid, Steinberg_Vst_IConnectionPoint_iid)) {
    *obj = &gainctl->conn;
  }

  else {
    *obj = NULL;
    return Steinberg_kNoInterface;
  }

  gainctl->refs++;
  return Steinberg_kResultOk;
}

static Steinberg_uint32 ctl_release(GAINCTL *gainctl) {
  if (--gainctl->refs) {
    return gainctl->refs;
  }

  free(gainctl);
  return 0;
}

static Steinberg_tresult ec_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  return ctl_qi(SELF(GAINCTL, ctl, self), iid, object);
}
static Steinberg_uint32 ec_ref(void *self) {
  return ++SELF(GAINCTL, ctl, self)->refs;
}
static Steinberg_uint32 ec_rel(void *self) {
  return ctl_release(SELF(GAINCTL, ctl, self));
}

static Steinberg_tresult ec_init(void *self, struct Steinberg_FUnknown *ctx) {
  (void)self;
  return ctx ? Steinberg_kResultOk : Steinberg_kInvalidArgument;
}

static Steinberg_tresult ec_comp_state(void *self,
                                       struct Steinberg_IBStream *stream) {
  GAINCTL *gainctl = SELF(GAINCTL, ctl, self);
  double values[2];

  if (!stream || !read_all(stream, values, sizeof values)) {
    return Steinberg_kResultFalse;
  }

  gainctl->value[P_GAIN] = values[0];
  gainctl->value[P_BYPASS] = values[1];
  gainctl->linked |= 1;

  return Steinberg_kResultOk;
}

static Steinberg_tresult ec_state(void *self,
                                  struct Steinberg_IBStream *stream) {
  (void)self;
  (void)stream;
  return Steinberg_kResultOk;
}

static Steinberg_int32 ec_count(void *self) {
  (void)self;
  return N_GAIN_PARAMS;
}

static Steinberg_tresult ec_info(void *self, Steinberg_int32 i,
                                 struct Steinberg_Vst_ParameterInfo *info) {
  GAINCTL *gainctl = SELF(GAINCTL, ctl, self);
  static const char *const names[] = {"Gain", "Bypass", "Crash", "Hang",
                                      "Linked"};

  if (i < 0 || i >= N_GAIN_PARAMS) {
    return Steinberg_kInvalidArgument;
  }

  memset(info, 0, sizeof(*info));
  info->id = (Steinberg_Vst_ParamID)i;
  str16(info->title, names[i], 128);
  str16(info->shortTitle, i == P_GAIN ? "Gn" : names[i], 128);
  str16(info->units, i == P_GAIN ? "dB" : "", 128);
  info->stepCount = i == P_GAIN ? 0 : 1;
  info->defaultNormalizedValue = i == P_GAIN     ? 0.5
                                 : i == P_LINKED ? gainctl->linked / 3.0
                                                 : 0;
  info->flags = i == P_LINKED
                    ? Steinberg_Vst_ParameterInfo_ParameterFlags_kIsReadOnly |
                          Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden
                : i == P_BYPASS
                    ? Steinberg_Vst_ParameterInfo_ParameterFlags_kCanAutomate |
                          Steinberg_Vst_ParameterInfo_ParameterFlags_kIsBypass
                    : Steinberg_Vst_ParameterInfo_ParameterFlags_kCanAutomate;

  return Steinberg_kResultOk;
}

/* the gain as dB: 20 log10(2 v) */
static Steinberg_tresult ec_to_string(void *self, Steinberg_Vst_ParamID id,
                                      Steinberg_Vst_ParamValue value,
                                      Steinberg_Vst_String128 out) {
  (void)self;
  char text[64];

  if (id >= N_GAIN_PARAMS) {
    return Steinberg_kInvalidArgument;
  }

  if (id != P_GAIN) {
    snprintf(text, sizeof text, "%s", value > 0.5 ? "On" : "Off");
  }

  else if (value <= 0) {
    snprintf(text, sizeof text, "-inf");
  }

  else {
    snprintf(text, sizeof text, "%.1f", 20 * log10(2 * value));
  }

  str16(out, text, 128);
  return Steinberg_kResultOk;
}

static Steinberg_tresult ec_from_string(void *self, Steinberg_Vst_ParamID id,
                                        Steinberg_Vst_TChar *in,
                                        Steinberg_Vst_ParamValue *value) {
  (void)self;
  char text[64];
  size_t i = 0;

  for (; in[i] && i + 1 < sizeof text; i++) {
    text[i] = (char)in[i];
  }

  text[i] = 0;
  char *end;
  double db = strtod(text, &end);

  if (id != P_GAIN || end == text) {
    return Steinberg_kResultFalse;
  }

  *value = pow(10, db / 20) / 2;
  *value = *value > 1 ? 1 : *value;
  return Steinberg_kResultOk;
}

static Steinberg_Vst_ParamValue ec_to_plain(void *self,
                                            Steinberg_Vst_ParamID id,
                                            Steinberg_Vst_ParamValue value) {
  (void)self;
  return id == P_GAIN ? value * 2 : value;
}

static Steinberg_Vst_ParamValue ec_to_norm(void *self, Steinberg_Vst_ParamID id,
                                           Steinberg_Vst_ParamValue value) {
  (void)self;
  return id == P_GAIN ? value / 2 : value;
}

static Steinberg_Vst_ParamValue ec_get(void *self, Steinberg_Vst_ParamID id) {
  GAINCTL *gainctl = SELF(GAINCTL, ctl, self);
  return id < N_GAIN_PARAMS ? gainctl->value[id] : 0;
}

static Steinberg_tresult ec_set(void *self, Steinberg_Vst_ParamID id,
                                Steinberg_Vst_ParamValue value) {
  GAINCTL *gainctl = SELF(GAINCTL, ctl, self);
  if (id >= N_GAIN_PARAMS) {
    return Steinberg_kInvalidArgument;
  }

  gainctl->value[id] = value;
  return Steinberg_kResultOk;
}

static Steinberg_tresult ec_handler(void *self,
                                    struct Steinberg_Vst_IComponentHandler *h) {
  SELF(GAINCTL, ctl, self)->handler = h;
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

static Steinberg_tresult view_qi(VIEW *view, const Steinberg_TUID iid,
                                 void **obj) {
  if (EQ(iid, Steinberg_FUnknown_iid) || EQ(iid, Steinberg_IPlugView_iid)) {
    *obj = &view->view;
  }

  else if (EQ(iid, Steinberg_Linux_ITimerHandler_iid)) {
    *obj = &view->timer;
  }

  else {
    *obj = NULL;
    return Steinberg_kNoInterface;
  }

  view->refs++;
  return Steinberg_kResultOk;
}

static Steinberg_uint32 view_release(VIEW *view) {
  if (--view->refs) {
    return view->refs;
  }

  ctl_release(view->ctl);
  free(view);
  return 0;
}

static Steinberg_tresult pv_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  return view_qi(SELF(VIEW, view, self), iid, object);
}
static Steinberg_uint32 pv_ref(void *self) {
  return ++SELF(VIEW, view, self)->refs;
}
static Steinberg_uint32 pv_rel(void *self) {
  return view_release(SELF(VIEW, view, self));
}

static Steinberg_tresult pv_platform(void *self, Steinberg_FIDString type) {
  (void)self;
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

static Steinberg_tresult pv_attached(void *self, void *parent,
                                     Steinberg_FIDString type) {
  VIEW *the_view = SELF(VIEW, view, self);
  if (!parent || pv_platform(self, type) != Steinberg_kResultOk ||
      !the_view->frame) {
    return Steinberg_kResultFalse;
  }
#if defined(_WIN32)
  the_view->win = CreateWindowExA(0, "STATIC", "", WS_CHILD | WS_VISIBLE, 0, 0,
                                  320, 200, parent, NULL, NULL, NULL);
  if (!the_view->win) {
    return Steinberg_kResultFalse;
  }

  SetWindowLongPtrA(the_view->win, GWLP_USERDATA, (LONG_PTR)the_view);
  SetWindowLongPtrA(the_view->win, GWLP_WNDPROC, (LONG_PTR)view_proc);
  SetTimer(the_view->win, 1, 20, view_timer);
#endif
  void *loop = NULL;

  if (the_view->frame->lpVtbl->queryInterface(the_view->frame,
                                              Steinberg_Linux_IRunLoop_iid,
                                              &loop) == Steinberg_kResultOk) {
    the_view->loop = loop;
    the_view->loop->lpVtbl->registerTimer(the_view->loop, &the_view->timer, 20);
  }

  struct Steinberg_ViewRect rect = {0, 0, 320, 200};
  return the_view->frame->lpVtbl->resizeView(the_view->frame, &the_view->view,
                                             &rect);
}

static Steinberg_tresult pv_removed(void *self) {
  VIEW *the_view = SELF(VIEW, view, self);
#if defined(_WIN32)
  if (the_view->win) {
    DestroyWindow(the_view->win); /* its timer with it */
    the_view->win = NULL;
  }
#endif
  if (the_view->loop) {
    the_view->loop->lpVtbl->unregisterTimer(the_view->loop, &the_view->timer);
    the_view->loop->lpVtbl->release(the_view->loop);
    the_view->loop = NULL;
  }

  return Steinberg_kResultOk;
}

static Steinberg_tresult pv_wheel(void *self, float depth) {
  (void)self;
  (void)depth;
  return Steinberg_kResultFalse;
}

static Steinberg_tresult pv_key(void *self, Steinberg_char16 char16,
                                Steinberg_int16 int16, Steinberg_int16 m) {
  (void)self;
  (void)char16;
  (void)int16;
  (void)m;

  return Steinberg_kResultFalse;
}

static Steinberg_tresult pv_size(void *self, struct Steinberg_ViewRect *rect) {
  VIEW *the_view = SELF(VIEW, view, self);
  *rect = (struct Steinberg_ViewRect){0, 0, the_view->w, the_view->h};
  return Steinberg_kResultOk;
}

static Steinberg_tresult pv_on_size(void *self,
                                    struct Steinberg_ViewRect *rect) {
  VIEW *the_view = SELF(VIEW, view, self);
  the_view->w = rect->right - rect->left;
  the_view->h = rect->bottom - rect->top;

  return Steinberg_kResultOk;
}

static Steinberg_tresult pv_focus(void *self, Steinberg_TBool on) {
  (void)self;
  (void)on;
  return Steinberg_kResultOk;
}

static Steinberg_tresult pv_frame(void *self,
                                  struct Steinberg_IPlugFrame *frame) {
  SELF(VIEW, view, self)->frame = frame;
  return Steinberg_kResultOk;
}

static Steinberg_tresult pv_no(void *self) {
  (void)self;
  return Steinberg_kResultFalse;
}

static Steinberg_tresult pv_constrain(void *self,
                                      struct Steinberg_ViewRect *rect) {
  (void)self;
  (void)rect;
  return Steinberg_kResultOk;
}

static struct Steinberg_IPlugViewVtbl view_vt = {
    pv_qi,      pv_ref,   pv_rel,   pv_platform, pv_attached,
    pv_removed, pv_wheel, pv_key,   pv_key,      pv_size,
    pv_on_size, pv_focus, pv_frame, pv_no,       pv_constrain};

static Steinberg_tresult tm_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  return view_qi(SELF(VIEW, timer, self), iid, object);
}
static Steinberg_uint32 tm_ref(void *self) {
  return ++SELF(VIEW, timer, self)->refs;
}
static Steinberg_uint32 tm_rel(void *self) {
  return view_release(SELF(VIEW, timer, self));
}

/* a while after it's shown: a hand on its Gain (a gesture: begun, two
 * steps, ended), it resizes itself (a plugin's zoom), then a preset of
 * its own loaded (Gain at 0.1: the values changed) */
static void tm_tick(void *self) {
  VIEW *view = SELF(VIEW, timer, self);
  struct Steinberg_Vst_IComponentHandler *h = view->ctl->handler;

  ++view->ticks;
  if (view->ticks == 5 && h) {
    h->lpVtbl->beginEdit(h, P_GAIN);
    view->ctl->value[P_GAIN] = 0.3;
    h->lpVtbl->performEdit(h, P_GAIN, 0.3);
    view->ctl->value[P_GAIN] = 0.35;
    h->lpVtbl->performEdit(h, P_GAIN, 0.35);
    h->lpVtbl->endEdit(h, P_GAIN);
  }

  if (view->ticks == 10 && view->frame) {
    struct Steinberg_ViewRect rect = {0, 0, 360, 240};
    view->frame->lpVtbl->resizeView(view->frame, &view->view, &rect);
  }

  if (view->ticks == 15 && h) {
    view->ctl->value[P_GAIN] = 0.1;
    h->lpVtbl->restartComponent(h,
                                Steinberg_Vst_RestartFlags_kParamValuesChanged);
  }
}

static struct Steinberg_Linux_ITimerHandlerVtbl timer_vt = {tm_qi, tm_ref,
                                                            tm_rel, tm_tick};

static struct Steinberg_IPlugView *ec_view(void *self,
                                           Steinberg_FIDString fidstring) {
  GAINCTL *gainctl = SELF(GAINCTL, ctl, self);
  VIEW *view = fidstring && !strcmp(fidstring, "editor")
                   ? calloc(1, sizeof(*view))
                   : NULL;

  if (!view) {
    return NULL;
  }

  view->view.lpVtbl = &view_vt;
  view->timer.lpVtbl = &timer_vt;
  view->refs = 1;
  view->ctl = gainctl;
  gainctl->refs++;
  view->w = 200;
  view->h = 100;

  return &view->view;
}

/* the sine has no editor */
static struct Steinberg_IPlugView *no_view(void *self,
                                           Steinberg_FIDString fidstring) {
  (void)self;
  (void)fidstring;
  return NULL;
}

static struct Steinberg_Vst_IEditControllerVtbl gain_ctl_vt = {
    ec_qi,       ec_ref,     ec_rel,   ec_init, ok0,          ec_comp_state,
    ec_state,    ec_state,   ec_count, ec_info, ec_to_string, ec_from_string,
    ec_to_plain, ec_to_norm, ec_get,   ec_set,  ec_handler,   ec_view,
};

static Steinberg_tresult cx_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  return ctl_qi(SELF(GAINCTL, conn, self), iid, object);
}
static Steinberg_uint32 cx_ref(void *self) {
  return ++SELF(GAINCTL, conn, self)->refs;
}
static Steinberg_uint32 cx_rel(void *self) {
  return ctl_release(SELF(GAINCTL, conn, self));
}

static Steinberg_tresult
cx_connect(void *self, struct Steinberg_Vst_IConnectionPoint *point) {
  (void)self;
  (void)point;
  return Steinberg_kResultOk;
}

/* the component's hello: its id, its int, its string, all as sent */
static Steinberg_tresult cx_notify(void *self,
                                   struct Steinberg_Vst_IMessage *message) {
  GAINCTL *gainctl = SELF(GAINCTL, conn, self);
  const char *id = message ? message->lpVtbl->getMessageID(message) : NULL;
  struct Steinberg_Vst_IAttributeList *list =
      message ? message->lpVtbl->getAttributes(message) : NULL;
  Steinberg_int64 count = 0;
  Steinberg_char16 str[8] = {0};

  if (id && strcmp(id, "ctui-daw-test.hello") == 0 && list &&
      list->lpVtbl->getInt(list, "n", &count) == Steinberg_kResultOk &&
      count == 42 &&
      list->lpVtbl->getString(list, "s", str, sizeof str) ==
          Steinberg_kResultOk &&
      str[0] == 'h' && str[1] == 'i' && str[2] == 0) {
    gainctl->linked |= 2;
  }

  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IConnectionPointVtbl ctl_conn_vt = {
    cx_qi, cx_ref, cx_rel, cx_connect, cx_connect, cx_notify,
};

static void *gain_ctl_new(void) {
  GAINCTL *gainctl = calloc(1, sizeof(*gainctl));
  if (gainctl) {
    gainctl->ctl.lpVtbl = &gain_ctl_vt;
    gainctl->conn.lpVtbl = &ctl_conn_vt;
    gainctl->refs = 1;
    gainctl->value[P_GAIN] = 0.5;
  }

  return gainctl ? &gainctl->ctl : NULL;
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

static Steinberg_tresult sine_qi(SINE *sine, const Steinberg_TUID iid,
                                 void **obj) {
  if (EQ(iid, Steinberg_FUnknown_iid) || EQ(iid, Steinberg_IPluginBase_iid) ||
      EQ(iid, Steinberg_Vst_IComponent_iid)) {
    *obj = &sine->comp;
  }

  else if (EQ(iid, Steinberg_Vst_IAudioProcessor_iid)) {
    *obj = &sine->proc;
  }

  else if (EQ(iid, Steinberg_Vst_IEditController_iid)) {
    *obj = &sine->ctl;
  }

  else if (EQ(iid, Steinberg_Vst_IMidiMapping_iid)) {
    *obj = &sine->midi;
  }

  else if (EQ(iid, Steinberg_Vst_INoteExpressionController_iid) &&
           !sine->chans) {
    *obj = &sine->nx;
  }

  else if (EQ(iid, Steinberg_Vst_INoteExpressionPhysicalUIMapping_iid) &&
           !sine->chans) {
    *obj = &sine->pui;
  }

  else if (EQ(iid, Steinberg_Linux_ITimerHandler_iid)) {
    *obj = &sine->timer;
  }

  else {
    *obj = NULL;
    return Steinberg_kNoInterface;
  }

  sine->refs++;
  return Steinberg_kResultOk;
}

#if defined(_WIN32)
static SINE *timed; /* late_timer()'s */
#endif

static Steinberg_uint32 sine_release(SINE *sine) {
  if (--sine->refs) {
    return sine->refs;
  }
#if defined(_WIN32)
  if (timed == sine) {
    timed = NULL;
  }
#endif
  free(sine);
  return 0;
}

static Steinberg_tresult sc_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  return sine_qi(SELF(SINE, comp, self), iid, object);
}
static Steinberg_uint32 sc_ref(void *self) {
  return ++SELF(SINE, comp, self)->refs;
}
static Steinberg_uint32 sc_rel(void *self) {
  return sine_release(SELF(SINE, comp, self));
}

/* the run loop from the host's context, a timer on it (it holds us
 * until terminate() takes it off) */
static Steinberg_tresult sc_init(void *self, struct Steinberg_FUnknown *ctx) {
  SINE *sine = SELF(SINE, comp, self);
  before_initialize();
  void *loop = NULL;

  if (!sine->loop && host_context &&
      host_context->lpVtbl->queryInterface(host_context,
                                           Steinberg_Linux_IRunLoop_iid,
                                           &loop) == Steinberg_kResultOk) {
    sine->loop = loop;
    sine->loop->lpVtbl->registerTimer(sine->loop, &sine->timer, 10);
  }

  return ctx ? Steinberg_kResultOk : Steinberg_kInvalidArgument;
}

static Steinberg_tresult sc_term(void *self) {
  SINE *sine = SELF(SINE, comp, self);
  if (sine->loop) {
    sine->loop->lpVtbl->unregisterTimer(sine->loop, &sine->timer);
    sine->loop->lpVtbl->release(sine->loop);
    sine->loop = NULL;
  }

  return Steinberg_kResultOk;
}

static Steinberg_tresult sc_no_ctl(void *self, Steinberg_TUID cid) {
  (void)self;
  (void)cid;
  return Steinberg_kResultFalse;
}

static Steinberg_int32 sc_bus_count(void *self, Steinberg_Vst_MediaType type,
                                    Steinberg_Vst_BusDirection direction) {
  (void)self;
  return (type == Steinberg_Vst_MediaTypes_kEvent) ==
                 (direction == Steinberg_Vst_BusDirections_kInput)
             ? 1
             : 0;
}

static Steinberg_tresult sc_bus_info(void *self, Steinberg_Vst_MediaType type,
                                     Steinberg_Vst_BusDirection direction,
                                     Steinberg_int32 i,
                                     struct Steinberg_Vst_BusInfo *info) {
  if (i != 0 || !sc_bus_count(self, type, direction)) {
    return Steinberg_kInvalidArgument;
  }

  if (type == Steinberg_Vst_MediaTypes_kEvent) {
    bus_info(info, type, direction, 1, "MIDI In", 0, 1);
  }

  else {
    bus_info(info, type, direction, 2, "Output", 0, 1);
  }

  return Steinberg_kResultOk;
}

/* Late said now: the frames it adds, a restart asked for */
static void late_now(SINE *sine) {
  sine->late_tick = 0;
  sine->late = 1;
  sine->handler->lpVtbl->restartComponent(
      sine->handler, Steinberg_Vst_RestartFlags_kLatencyChanged);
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

static Steinberg_tresult sc_set_state(void *self,
                                      struct Steinberg_IBStream *stream) {
  SINE *sine = SELF(SINE, comp, self);
  double value;

  if (!stream || !read_all(stream, &value, sizeof value)) {
    return Steinberg_kResultFalse;
  }

  sine->level = value;
  /* a second figure, Late's: a latency the state moves, said at once
   * with no restart asked for, as Multipass and Snap Heap do */
  if (read_all(stream, &value, sizeof value)) {
    if (value >= 1.5) {
      sine->late_tick = 1; /* as Serum 2: asked from its run loop, later */
#if defined(_WIN32)
      timed = sine;
      SetTimer(NULL, 0, 10, late_timer);
#endif
    }

    else {
      sine->late = value >= 0.5;
      sine->latency = sine->late ? SINE_LATE : 0;
    }
  }

  return Steinberg_kResultOk;
}

static Steinberg_tresult sc_get_state(void *self,
                                      struct Steinberg_IBStream *stream) {
  SINE *sine = SELF(SINE, comp, self);
  int32_t wrote = 0;
  return stream &&
                 stream->lpVtbl->write(stream, &sine->level, sizeof sine->level,
                                       &wrote) == Steinberg_kResultOk
             ? Steinberg_kResultOk
             : Steinberg_kResultFalse;
}

/* activated: Late's figure taken up (VST3's way: a latency changes
 * between setActive(false) and setActive(true)) */
static Steinberg_tresult sc_set_active(void *self, Steinberg_TBool on) {
  SINE *sine = SELF(SINE, comp, self);
  if (on) {
    sine->latency = sine->late ? SINE_LATE : 0;
  }

  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IComponentVtbl sine_comp_vt = {
    sc_qi,           sc_ref,        sc_rel,       sc_init,      sc_term,
    sc_no_ctl,       gc_io_mode,    sc_bus_count, sc_bus_info,  gc_routing,
    gc_activate_bus, sc_set_active, sc_set_state, sc_get_state,
};

static Steinberg_tresult sp_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  return sine_qi(SELF(SINE, proc, self), iid, object);
}
static Steinberg_uint32 sp_ref(void *self) {
  return ++SELF(SINE, proc, self)->refs;
}
static Steinberg_uint32 sp_rel(void *self) {
  return sine_release(SELF(SINE, proc, self));
}

static Steinberg_tresult
sp_setup(void *self, struct Steinberg_Vst_ProcessSetup *process_setup) {
  SINE *sine = SELF(SINE, proc, self);
  if (setup(self, process_setup) != Steinberg_kResultOk) {
    return Steinberg_kResultFalse;
  }

  sine->rate = process_setup->sampleRate;
  return Steinberg_kResultOk;
}

static Steinberg_tresult sp_process(void *self,
                                    struct Steinberg_Vst_ProcessData *data) {
  SINE *sine = SELF(SINE, proc, self);
  double level = last_value(data->inputParameterChanges, P_LEVEL);

  if (level >= 0) {
    sine->level = level;
  }

  const double cc7 = last_value(data->inputParameterChanges, P_CC7);
  if (cc7 >= 0) {
    sine->volume = cc7; /* CC 7 through its stand-in: the volume */
  }

  const double prog = last_value(data->inputParameterChanges, P_PROGRAM);
  if (prog >= 0) {
    sine->program = (int)(prog * 2 + 0.5);
  }

  if (last_value(data->inputParameterChanges, P_STALL) > 0.5) {
    usleep(50000);
  }

  const double late = last_value(data->inputParameterChanges, P_LATE);
  if (late >= 0 && (late >= 0.5) != sine->late) {
    sine->late = late >= 0.5;
    if (sine->handler) {
      /* from here, as some plugins do */
      sine->handler->lpVtbl->restartComponent(
          sine->handler, Steinberg_Vst_RestartFlags_kLatencyChanged);
    }
  }

  if (data->numSamples <= 0 || data->numOutputs < 1) {
    return Steinberg_kResultOk;
  }

  for (int c = 1; sine->chans && c < 16; c++) {
    const double b = last_value(data->inputParameterChanges, CH_BEND + c);
    const double a = last_value(data->inputParameterChanges, CH_PRESS + c);

    sine->ch_bend[c] = b >= 0 ? (b - 0.5) * 96 : sine->ch_bend[c];
    sine->ch_press[c] = a >= 0 ? a : sine->ch_press[c];
  }

  struct Steinberg_Vst_IEventList *ev = data->inputEvents;
  int32_t ne = ev ? ev->lpVtbl->getEventCount(ev) : 0;
  int32_t e = 0;
  float **out = data->outputs[0].Steinberg_Vst_AudioBusBuffers_channelBuffers32;

  for (int32_t i = 0; i < data->numSamples; i++) {
    struct Steinberg_Vst_Event x;
    while (e < ne && ev->lpVtbl->getEvent(ev, e, &x) == Steinberg_kResultOk &&
           x.sampleOffset <= i) {
      if (x.type == Steinberg_Vst_Event_EventTypes_kNoteOnEvent) {
        sine->on = 1;
        sine->pitch = x.Steinberg_Vst_Event_noteOn.pitch;
        sine->velocity = x.Steinberg_Vst_Event_noteOn.velocity;
        sine->note_id = x.Steinberg_Vst_Event_noteOn.noteId;
        sine->ch = x.Steinberg_Vst_Event_noteOn.channel & 15;
        sine->tune = sine->press = 0;
        sine->phase = 0;
      }

      else if (x.type ==
                   Steinberg_Vst_Event_EventTypes_kNoteExpressionValueEvent &&
               x.Steinberg_Vst_Event_noteExpressionValue.noteId ==
                   sine->note_id &&
               sine->note_id != -1) {
        const double value = x.Steinberg_Vst_Event_noteExpressionValue.value;
        const Steinberg_Vst_NoteExpressionTypeID t =
            x.Steinberg_Vst_Event_noteExpressionValue.typeId;

        if (t == Steinberg_Vst_NoteExpressionTypeIDs_kTuningTypeID) {
          sine->tune = (value - 0.5) * 240;
        }

        else if (t == NX_PRESSURE) {
          sine->press = value;
        }
      }

      else if (x.type == Steinberg_Vst_Event_EventTypes_kDataEvent &&
               x.Steinberg_Vst_Event_data.type ==
                   Steinberg_Vst_DataEvent_DataTypes_kMidiSysEx &&
               x.Steinberg_Vst_Event_data.size == 3 &&
               x.Steinberg_Vst_Event_data.bytes[0] == 0x7d &&
               x.Steinberg_Vst_Event_data.bytes[1] == 0x01) {
        /* m8a: its SysEx (inside F0 .. F7): 7D 01 vv, the level vv / 127 */
        sine->level = x.Steinberg_Vst_Event_data.bytes[2] / 127.0;
      }

      else if (x.type == Steinberg_Vst_Event_EventTypes_kPolyPressureEvent &&
               x.Steinberg_Vst_Event_polyPressure.pitch == sine->pitch) {
        sine->press = x.Steinberg_Vst_Event_polyPressure.pressure;
      }

      else if (x.type == Steinberg_Vst_Event_EventTypes_kNoteOffEvent &&
               x.Steinberg_Vst_Event_noteOff.pitch == sine->pitch) {
        sine->on = 0;
      }

      e++;
    }

    float y = 0;
    if (sine->chans && sine->ch) {
      sine->tune = sine->ch_bend[sine->ch];
      sine->press = sine->ch_press[sine->ch];
    }

    if (sine->on && sine->rate > 0) {
      y = (float)(sine->level * sine->volume * sine->velocity *
                  (1 - sine->press / 2) / (1 + sine->program) *
                  sin(sine->phase));
      sine->phase += 2 * M_PI * 440 *
                     pow(2, (sine->pitch + sine->tune - 69) / 12.0) /
                     sine->rate;
    }

    out[0][i] = out[1][i] = y;
  }

  data->outputs[0].silenceFlags = 0;
  return Steinberg_kResultOk;
}

static Steinberg_uint32 sp_latency(void *self) {
  return (Steinberg_uint32)SELF(SINE, proc, self)->latency;
}

static struct Steinberg_Vst_IAudioProcessorVtbl sine_proc_vt = {
    sp_qi,           sp_ref,     sp_rel,       arrangements,
    get_arrangement, can_size,   sp_latency,   sp_setup,
    set_processing,  sp_process, zero_samples,
};

static Steinberg_tresult se_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  return sine_qi(SELF(SINE, ctl, self), iid, object);
}
static Steinberg_uint32 se_ref(void *self) {
  return ++SELF(SINE, ctl, self)->refs;
}
static Steinberg_uint32 se_rel(void *self) {
  return sine_release(SELF(SINE, ctl, self));
}

static Steinberg_int32 se_count(void *self) {
  (void)self;
  return 6;
}

static Steinberg_tresult se_info(void *self, Steinberg_int32 i,
                                 struct Steinberg_Vst_ParameterInfo *info) {
  (void)self;
  if (i < 0 || i > 5) {
    return Steinberg_kInvalidArgument;
  }

  memset(info, 0, sizeof(*info));
  if (i == 5) {
    info->id = P_PROGRAM;
    str16(info->title, "Program", 128);
    info->stepCount = 2;
    info->flags = Steinberg_Vst_ParameterInfo_ParameterFlags_kIsProgramChange |
                  Steinberg_Vst_ParameterInfo_ParameterFlags_kIsList |
                  Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden;

    return Steinberg_kResultOk;
  }

  if (i == 4) {
    info->id = P_LATE;
    str16(info->title, "Late", 128);
    info->stepCount = 1;
    info->flags = Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden;

    return Steinberg_kResultOk;
  }

  if (i == 3) {
    info->id = P_TICKS;
    str16(info->title, "Ticks", 128);
    info->stepCount = 1;
    info->flags = Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden |
                  Steinberg_Vst_ParameterInfo_ParameterFlags_kIsReadOnly;

    return Steinberg_kResultOk;
  }

  if (i == 2) {
    info->id = P_CC7;
    str16(info->title, "MIDI CC 7", 128);
    return Steinberg_kResultOk;
  }

  info->id = i ? P_STALL : P_LEVEL;
  str16(info->title, i ? "Stall" : "Level", 128);
  str16(info->shortTitle, i ? "Stall" : "Lvl", 128);
  info->stepCount = i;
  info->defaultNormalizedValue = i ? 0 : 0.5;
  info->flags = i ? Steinberg_Vst_ParameterInfo_ParameterFlags_kIsHidden
                  : Steinberg_Vst_ParameterInfo_ParameterFlags_kCanAutomate;

  return Steinberg_kResultOk;
}

static Steinberg_tresult se_to_string(void *self, Steinberg_Vst_ParamID id,
                                      Steinberg_Vst_ParamValue value,
                                      Steinberg_Vst_String128 out) {
  (void)self;
  char text[32];

  if (id != P_LEVEL) {
    return Steinberg_kInvalidArgument;
  }

  snprintf(text, sizeof text, "%.0f%%", value * 100);
  str16(out, text, 128);
  return Steinberg_kResultOk;
}

static Steinberg_tresult se_from_string(void *self, Steinberg_Vst_ParamID id,
                                        Steinberg_Vst_TChar *in,
                                        Steinberg_Vst_ParamValue *value) {
  (void)self;
  (void)id;
  (void)in;
  (void)value;

  return Steinberg_kResultFalse;
}

static Steinberg_Vst_ParamValue same(void *self, Steinberg_Vst_ParamID id,
                                     Steinberg_Vst_ParamValue value) {
  (void)self;
  (void)id;
  return value;
}

static Steinberg_Vst_ParamValue se_get(void *self, Steinberg_Vst_ParamID id) {
  const SINE *sine = SELF(SINE, ctl, self);
  return id == P_LEVEL   ? sine->level
         : id == P_CC7   ? sine->cc7_shown
         : id == P_TICKS ? sine->ticks >= 3
                         : 0;
}

static Steinberg_tresult se_set(void *self, Steinberg_Vst_ParamID id,
                                Steinberg_Vst_ParamValue value) {
  if (id == P_CC7) {
    /* the controller's view of it, as a host tells it */
    SELF(SINE, ctl, self)->cc7_shown = value;
    return Steinberg_kResultOk;
  }

  if (id != P_LEVEL) {
    return Steinberg_kInvalidArgument;
  }

  SELF(SINE, ctl, self)->level = value;
  return Steinberg_kResultOk;
}

static Steinberg_tresult se_handler(void *self,
                                    struct Steinberg_Vst_IComponentHandler *h) {
  SELF(SINE, ctl, self)->handler = h;
  return Steinberg_kResultOk;
}

static Steinberg_tresult se_init(void *self, struct Steinberg_FUnknown *ctx) {
  (void)self;
  return ctx ? Steinberg_kResultOk : Steinberg_kInvalidArgument;
}

static struct Steinberg_Vst_IEditControllerVtbl sine_ctl_vt = {
    se_qi,    se_ref,   se_rel,   se_init, ok0,          ec_state,
    ec_state, ec_state, se_count, se_info, se_to_string, se_from_string,
    same,     same,     se_get,   se_set,  se_handler,   no_view,
};

static Steinberg_tresult sm_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  return sine_qi(SELF(SINE, midi, self), iid, object);
}
static Steinberg_uint32 sm_ref(void *self) {
  return ++SELF(SINE, midi, self)->refs;
}
static Steinberg_uint32 sm_rel(void *self) {
  return sine_release(SELF(SINE, midi, self));
}

static Steinberg_tresult sm_assign(void *self, Steinberg_int32 bus,
                                   Steinberg_int16 channel,
                                   Steinberg_Vst_CtrlNumber cc,
                                   Steinberg_Vst_ParamID *id) {
  SINE *sine = SELF(SINE, midi, self);
  /* e5c2: a channel of its own's bend, aftertouch and CC 74 (JUCE's) */
  if (sine->chans && bus == 0 && channel >= 1 && channel <= 15 &&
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
static Steinberg_tresult snx_qi(void *self, const Steinberg_TUID iid,
                                void **object) {
  return sine_qi(SELF(SINE, nx, self), iid, object);
}
static Steinberg_uint32 snx_ref(void *self) {
  return ++SELF(SINE, nx, self)->refs;
}
static Steinberg_uint32 snx_rel(void *self) {
  return sine_release(SELF(SINE, nx, self));
}

static const Steinberg_Vst_NoteExpressionTypeID NX_TYPES[] = {
    Steinberg_Vst_NoteExpressionTypeIDs_kTuningTypeID,
    Steinberg_Vst_NoteExpressionTypeIDs_kBrightnessTypeID, NX_PRESSURE};

static Steinberg_int32 snx_count(void *self, Steinberg_int32 bus,
                                 Steinberg_int16 channel) {
  (void)self;
  (void)channel;
  return bus == 0 ? 3 : 0;
}

static Steinberg_tresult
snx_info(void *self, Steinberg_int32 bus, Steinberg_int16 channel,
         Steinberg_int32 i, struct Steinberg_Vst_NoteExpressionTypeInfo *x) {
  (void)self;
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

static Steinberg_tresult snx_str(void *self, Steinberg_int32 bus,
                                 Steinberg_int16 channel,
                                 Steinberg_Vst_NoteExpressionTypeID id,
                                 Steinberg_Vst_NoteExpressionValue value,
                                 Steinberg_Vst_String128 out) {
  (void)self;
  (void)bus;
  (void)channel;
  (void)id;
  char text[32];

  snprintf(text, sizeof text, "%.3f", value);
  str16(out, text, 128);
  return Steinberg_kResultOk;
}

static Steinberg_tresult snx_val(void *self, Steinberg_int32 bus,
                                 Steinberg_int16 channel,
                                 Steinberg_Vst_NoteExpressionTypeID id,
                                 const Steinberg_Vst_TChar *str,
                                 Steinberg_Vst_NoteExpressionValue *value) {
  (void)self;
  (void)bus;
  (void)channel;
  (void)id;
  (void)str;
  (void)value;

  return Steinberg_kResultFalse;
}

static struct Steinberg_Vst_INoteExpressionControllerVtbl sine_nx_vt = {
    snx_qi, snx_ref, snx_rel, snx_count, snx_info, snx_str, snx_val};

static Steinberg_tresult spu_qi(void *self, const Steinberg_TUID iid,
                                void **object) {
  return sine_qi(SELF(SINE, pui, self), iid, object);
}
static Steinberg_uint32 spu_ref(void *self) {
  return ++SELF(SINE, pui, self)->refs;
}
static Steinberg_uint32 spu_rel(void *self) {
  return sine_release(SELF(SINE, pui, self));
}

static Steinberg_tresult spu_map(void *self, Steinberg_int32 bus,
                                 Steinberg_int16 channel,
                                 struct Steinberg_Vst_PhysicalUIMapList *list) {
  (void)self;
  (void)channel;

  if (bus != 0 || !list) {
    return Steinberg_kInvalidArgument;
  }

  for (Steinberg_uint32 i = 0; i < list->count; i++) {
    const Steinberg_Vst_PhysicalUITypeID u = list->map[i].physicalUITypeID;
    list->map[i].noteExpressionTypeID =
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

static Steinberg_tresult st_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  return sine_qi(SELF(SINE, timer, self), iid, object);
}
static Steinberg_uint32 st_ref(void *self) {
  return ++SELF(SINE, timer, self)->refs;
}
static Steinberg_uint32 st_rel(void *self) {
  return sine_release(SELF(SINE, timer, self));
}
static void st_tick(void *self) {
  SINE *sine = SELF(SINE, timer, self);
  sine->ticks++;

  if (sine->late_tick && sine->handler) {
    late_now(sine);
  }
}

static struct Steinberg_Linux_ITimerHandlerVtbl sine_timer_vt = {
    st_qi, st_ref, st_rel, st_tick};

static void *sine_new(void) {
  SINE *sine = calloc(1, sizeof(*sine));
  if (sine) {
    sine->comp.lpVtbl = &sine_comp_vt;
    sine->proc.lpVtbl = &sine_proc_vt;
    sine->ctl.lpVtbl = &sine_ctl_vt;
    sine->midi.lpVtbl = &sine_midi_vt;
    sine->nx.lpVtbl = &sine_nx_vt;
    sine->pui.lpVtbl = &sine_pui_vt;
    sine->note_id = -1;
    sine->chans = getenv("DAW_TEST_PLUGIN_MPE") != NULL;
    sine->timer.lpVtbl = &sine_timer_vt;
    sine->refs = 1;
    sine->level = 0.5;
    sine->volume = 1;
  }

  return sine ? &sine->comp : NULL;
}

/* --- the fifth: a note effect (m8b) --------------------------------------
 * MIDI in, MIDI out, no audio and no controller: each note it's given
 * sent on, and a fifth above it, at its offset. */

typedef struct {
  struct Steinberg_Vst_IComponent comp;
  struct Steinberg_Vst_IAudioProcessor proc;
  uint32_t refs;
} FIFTH;

static Steinberg_tresult fifth_qi(FIFTH *fifth, const Steinberg_TUID iid,
                                  void **obj) {
  if (EQ(iid, Steinberg_FUnknown_iid) || EQ(iid, Steinberg_IPluginBase_iid) ||
      EQ(iid, Steinberg_Vst_IComponent_iid)) {
    *obj = &fifth->comp;
  }

  else if (EQ(iid, Steinberg_Vst_IAudioProcessor_iid)) {
    *obj = &fifth->proc;
  }

  else {
    *obj = NULL;
    return Steinberg_kNoInterface;
  }

  fifth->refs++;
  return Steinberg_kResultOk;
}

static Steinberg_uint32 fifth_release(FIFTH *fifth) {
  if (--fifth->refs) {
    return fifth->refs;
  }

  free(fifth);
  return 0;
}

static Steinberg_tresult fc_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  return fifth_qi(SELF(FIFTH, comp, self), iid, object);
}
static Steinberg_uint32 fc_ref(void *self) {
  return ++SELF(FIFTH, comp, self)->refs;
}
static Steinberg_uint32 fc_rel(void *self) {
  return fifth_release(SELF(FIFTH, comp, self));
}

static Steinberg_tresult fc_init(void *self, struct Steinberg_FUnknown *ctx) {
  (void)self;
  return ctx ? Steinberg_kResultOk : Steinberg_kInvalidArgument;
}

static Steinberg_tresult fc_term(void *self) {
  (void)self;
  return Steinberg_kResultOk;
}

static Steinberg_int32 fc_bus_count(void *self, Steinberg_Vst_MediaType type,
                                    Steinberg_Vst_BusDirection direction) {
  (void)self;
  (void)direction;
  return type == Steinberg_Vst_MediaTypes_kEvent ? 1 : 0;
}

static Steinberg_tresult fc_bus_info(void *self, Steinberg_Vst_MediaType type,
                                     Steinberg_Vst_BusDirection direction,
                                     Steinberg_int32 i,
                                     struct Steinberg_Vst_BusInfo *info) {
  if (i != 0 || !fc_bus_count(self, type, direction)) {
    return Steinberg_kInvalidArgument;
  }

  bus_info(info, type, direction, 1,
           direction == Steinberg_Vst_BusDirections_kInput ? "MIDI In"
                                                           : "MIDI Out",
           0, 1);
  return Steinberg_kResultOk;
}

static Steinberg_tresult fc_activate_bus(void *self,
                                         Steinberg_Vst_MediaType type,
                                         Steinberg_Vst_BusDirection direction,
                                         Steinberg_int32 i,
                                         Steinberg_TBool on) {
  (void)on;
  return i == 0 && fc_bus_count(self, type, direction)
             ? Steinberg_kResultOk
             : Steinberg_kInvalidArgument;
}

static Steinberg_tresult fc_state(void *self,
                                  struct Steinberg_IBStream *stream) {
  (void)self;
  (void)stream;
  return Steinberg_kResultOk;
}

static struct Steinberg_Vst_IComponentVtbl fifth_comp_vt = {
    fc_qi,           fc_ref,        fc_rel,       fc_init,     fc_term,
    sc_no_ctl,       gc_io_mode,    fc_bus_count, fc_bus_info, gc_routing,
    fc_activate_bus, gc_set_active, fc_state,     fc_state,
};

static Steinberg_tresult fp_qi(void *self, const Steinberg_TUID iid,
                               void **object) {
  return fifth_qi(SELF(FIFTH, proc, self), iid, object);
}
static Steinberg_uint32 fp_ref(void *self) {
  return ++SELF(FIFTH, proc, self)->refs;
}
static Steinberg_uint32 fp_rel(void *self) {
  return fifth_release(SELF(FIFTH, proc, self));
}

static Steinberg_tresult fp_process(void *self,
                                    struct Steinberg_Vst_ProcessData *data) {
  (void)self;
  struct Steinberg_Vst_IEventList *in = data->inputEvents;
  struct Steinberg_Vst_IEventList *out = data->outputEvents;
  const int32_t count = in ? in->lpVtbl->getEventCount(in) : 0;

  for (int32_t i = 0; out && i < count; i++) {
    struct Steinberg_Vst_Event event;
    if (in->lpVtbl->getEvent(in, i, &event) != Steinberg_kResultOk) {
      continue;
    }

    const int on = event.type == Steinberg_Vst_Event_EventTypes_kNoteOnEvent;
    if (!on && event.type != Steinberg_Vst_Event_EventTypes_kNoteOffEvent) {
      continue;
    }

    out->lpVtbl->addEvent(out, &event);
    if (on) {
      event.Steinberg_Vst_Event_noteOn.pitch += 7;
    }

    else {
      event.Steinberg_Vst_Event_noteOff.pitch += 7;
    }

    out->lpVtbl->addEvent(out, &event);
  }

  return Steinberg_kResultOk;
}

static Steinberg_uint32 fp_latency(void *self) {
  (void)self;
  return 0;
}

static struct Steinberg_Vst_IAudioProcessorVtbl fifth_proc_vt = {
    fp_qi,      fp_ref, fp_rel,         arrangements, get_arrangement, can_size,
    fp_latency, setup,  set_processing, fp_process,   zero_samples,
};

static void *fifth_new(void) {
  FIFTH *fifth = calloc(1, sizeof(*fifth));
  if (fifth) {
    fifth->comp.lpVtbl = &fifth_comp_vt;
    fifth->proc.lpVtbl = &fifth_proc_vt;
    fifth->refs = 1;
  }

  return fifth ? &fifth->comp : NULL;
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

static Steinberg_tresult f_qi(void *self, const Steinberg_TUID iid,
                              void **object) {
  if (EQ(iid, Steinberg_FUnknown_iid) ||
      EQ(iid, Steinberg_IPluginFactory_iid) ||
      EQ(iid, Steinberg_IPluginFactory2_iid) ||
      EQ(iid, Steinberg_IPluginFactory3_iid)) {
    *object = self;
    return Steinberg_kResultOk;
  }

  *object = NULL;
  return Steinberg_kNoInterface;
}

static Steinberg_tresult f_info(void *self, struct Steinberg_PFactoryInfo *i) {
  (void)self;
  memset(i, 0, sizeof(*i));
  str8(i->vendor, "ctui-daw tests", sizeof i->vendor);

  return Steinberg_kResultOk;
}

static Steinberg_int32 f_count(void *self) {
  (void)self;
  return N_CLASSES;
}

static Steinberg_tresult f_class(void *self, Steinberg_int32 i,
                                 struct Steinberg_PClassInfo *info) {
  (void)self;
  if (i < 0 || i >= N_CLASSES) {
    return Steinberg_kInvalidArgument;
  }

  memset(info, 0, sizeof(*info));
  memcpy(info->cid, CLASSES[i].cid, 16);
  info->cardinality = Steinberg_PClassInfo_ClassCardinality_kManyInstances;
  str8(info->category, CLASSES[i].category, sizeof info->category);
  str8(info->name, CLASSES[i].name, sizeof info->name);

  return Steinberg_kResultOk;
}

static Steinberg_tresult f_class2(void *self, Steinberg_int32 i,
                                  struct Steinberg_PClassInfo2 *info2) {
  struct Steinberg_PClassInfo c1;
  if (f_class(self, i, &c1) != Steinberg_kResultOk) {
    return Steinberg_kInvalidArgument;
  }

  memset(info2, 0, sizeof(*info2));
  memcpy(info2->cid, c1.cid, 16);
  info2->cardinality = c1.cardinality;
  memcpy(info2->category, c1.category, sizeof info2->category);
  memcpy(info2->name, c1.name, sizeof info2->name);
  str8(info2->subCategories, CLASSES[i].sub, sizeof info2->subCategories);
  str8(info2->vendor, "ctui-daw tests", sizeof info2->vendor);
  str8(info2->version, "1.0.0", sizeof info2->version);
  str8(info2->sdkVersion, "VST 3.8.1", sizeof info2->sdkVersion);

  return Steinberg_kResultOk;
}

static Steinberg_tresult f_create(void *self, Steinberg_FIDString cid,
                                  Steinberg_FIDString iid, void **obj) {
  (void)self;
  *obj = NULL;

  for (int i = 0; i < N_CLASSES; i++) {
    if (EQ(cid, CLASSES[i].cid)) {
      struct Steinberg_FUnknown *funknown = CLASSES[i].make();
      if (!funknown) {
        return Steinberg_kOutOfMemory;
      }

      Steinberg_tresult rc =
          funknown->lpVtbl->queryInterface(funknown, iid, obj);
      funknown->lpVtbl->release(funknown);
      return rc;
    }
  }

  return Steinberg_kNoInterface;
}

static Steinberg_tresult f_unicode(void *self, Steinberg_int32 i,
                                   struct Steinberg_PClassInfoW *c) {
  (void)self;
  (void)i;
  (void)c;

  return Steinberg_kNotImplemented;
}

static Steinberg_tresult f_context(void *self, struct Steinberg_FUnknown *ctx) {
  (void)self;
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
