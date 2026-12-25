#ifndef DAW_VST3_HOSTCORE_H
#define DAW_VST3_HOSTCORE_H

/* The helper's instance, whatever it runs on (hosting.h's Linux one,
 * hosting_win.c's under wine): the instance set up as a host does --
 * buses arranged, setupProcessing, setActive, setProcessing --, a block
 * processed from the bridge's block, the control channel's requests
 * answered, the controller kept up with the DAW's changes and its own
 * edits queued for the DAW. Portable C over the VST3 C API and pthreads;
 * how a block's wake comes, how the channel's bytes go and the editor
 * are the caller's. */

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>

#include "engine/bridge.h"
#include "instance.h"
#include "lists.h"

/* a parameter's latest value for the controller (d6d): the processor's
 * changes, as the process thread saw them, handed to the controller on
 * the main thread -- so the editor shows what the DAW set. Open
 * addressing by id + 1, made before processing starts */
typedef struct {
  uint32_t key; /* id + 1, 0 empty */
  _Atomic uint64_t bits;
  _Atomic uint32_t dirty;
} DAW_VST3_SYNC;

/* a message to the DAW on the control channel (io/plugins/vst3proto.h's
 * framing: kind, then a's and b's bytes as one); 0 if it didn't go */
typedef int (*DAW_VST3_SEND_FN)(void *ctx, uint32_t kind, const void *a,
                                uint32_t alen, const void *b, uint32_t blen);

typedef struct DAW_VST3_HOSTED DAW_VST3_HOSTED;

/* a plugin's audio buses the helper takes: the first DAW_MAX_BUSES each
 * way the DAW's, the rest left inactive (Kilohearts' Multipass has six
 * outputs, its Multi-Sampler 49) -- given silence in, their output
 * dropped */
#define DAW_VST3_BUSES 64

/* the editor shown (u32 1, the title) or closed (u32 0): the reply's
 * the caller's to send (none: "no editor here") */
typedef void (*DAW_VST3_EDITOR_FN)(DAW_VST3_HOSTED *hosted, const uint8_t *data,
                                   uint32_t len);

/* the main thread's own for about ms: the plugin's run loop served
 * (Linux), its messages (Windows) -- an offline load's settling */
typedef void (*DAW_VST3_IDLE_FN)(DAW_VST3_HOSTED *hosted, int ms);

/* what an offline load gives its plugin after setState for a latency it
 * reports late (Serum 2: from its run loop, 0-2 ms after) to come */
#define DAW_VST3_SETTLE_MS 50

struct DAW_VST3_HOSTED {
  DAW_BRIDGE_SHM *shm;
  DAW_VST3_INSTANCE in;
  DAW_VST3_EVENTS events, out_events;
  DAW_VST3_NX nx; /* what the plugin takes of notes' expressions (m7 e5c) */
  DAW_VST3_CHANGES changes, out_changes;
  struct Steinberg_Vst_AudioBusBuffers ins[DAW_VST3_BUSES],
      outs[DAW_VST3_BUSES];
  float *in_ptr[DAW_VST3_BUSES][DAW_BRIDGE_CHANNELS];
  float *out_ptr[DAW_VST3_BUSES][DAW_BRIDGE_CHANNELS];
  float *spare; /* the inactive buses': silence in, then what they give */
  struct Steinberg_Vst_ProcessContext ctx;
  int32_t n_in, n_out; /* the plugin's audio buses (the DAW's active) */
  DAW_VST3_SYNC *sync;
  uint32_t n_sync; /* a power of two */
  /* held by the process thread around a block, by the main thread
   * while it restarts the processing (d9c: a latency change) */
  pthread_mutex_t proc;
  /* the control channel's way out */
  DAW_VST3_SEND_FN send;
  void *send_ctx;
  DAW_VST3_EDITOR_FN editor;
  DAW_VST3_IDLE_FN idle;
};

/* the controller's handler (edits, restarts) for instance_open: one
 * instance a process, so its queue is the process's. wake (NULL: none)
 * is called past each edit, from whatever thread the plugin reports on:
 * the main loop's to wake for (daw_vst3_core_flush) */
struct Steinberg_Vst_IComponentHandler *
daw_vst3_core_handler(void (*wake)(void));

/* h's lists and sync slots made, the instance (opened by the caller,
 * with the handler) set up and active; 0 and why into err */
int daw_vst3_core_start(DAW_VST3_HOSTED *hosted, char *err, size_t cap);
/* failed loading: why into the block, FAILED */
void daw_vst3_core_fail(DAW_VST3_HOSTED *hosted, const char *why);
/* the block (shm's) processed: the process thread's, under hosted->proc */
void daw_vst3_core_process(DAW_VST3_HOSTED *hosted);
/* offline, after a block and before its answer: a latency it changed read
 * now, for the plan (a render aligns once) */
void daw_vst3_core_settled(DAW_VST3_HOSTED *hosted);
/* one request from the channel answered */
void daw_vst3_core_request(DAW_VST3_HOSTED *hosted, uint32_t kind, void *data,
                           uint32_t len);
/* the controller's edits told to the DAW, and a restart it asked for
 * done (kLatencyChanged; live only, offline daw_vst3_core_settled's):
 * the main loop's */
void daw_vst3_core_flush(DAW_VST3_HOSTED *hosted);
/* the controller told what the processor saw since (an editor's tick) */
void daw_vst3_core_sync(DAW_VST3_HOSTED *hosted);
/* processing stopped, the instance closed, h's lists freed */
void daw_vst3_core_stop(DAW_VST3_HOSTED *hosted);

#endif
