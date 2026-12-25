#ifndef DAW_BRIDGE_H
#define DAW_BRIDGE_H

/* A plugin in a process of its own (notes/daw.md "d6+: the
 * calls": isolated, a helper per instance), as a device: what the
 * engine's side of the bridge is -- memory and atomics, no syscalls. The
 * host (DAW_HOST's bridge_open, src/io/plugins/vst3host.c) starts the helper
 * (ctui-daw-vst3 host) with the plugin loaded, maps the block they
 * share and gives the wake and the wait; the device's process() writes a
 * block into it, wakes the helper and waits for its answer:
 *
 *   the DAW                             the helper
 *   inputs, notes, changes, transport
 *   request = seq, wake  ------------>  process(ProcessData)
 *   wait for done == seq  <-----------  outputs; done = seq, wake
 *   outputs read
 *
 * Synchronous (no latency added: Bitwig's way) and the one wait the
 * realtime side does, bounded live by the bridge's deadline -- a block
 * the helper misses is the device's input (an effect) or silence (an
 * instrument), the next block waits for the late answer first -- and
 * unbounded offline, so a render is the same bits every time. A helper
 * that's gone (crashed, killed) leaves the device that way for good. */

#include <stddef.h>
#include <stdint.h>

#include "device.h"

#define DAW_BRIDGE_MAGIC 0x33545356u /* "VST3" */
#define DAW_BRIDGE_VERSION 6
#define DAW_BRIDGE_NOTES 256    /* note events a block carries */
#define DAW_BRIDGE_CHANGES 1024 /* parameter changes a block carries */
#define DAW_BRIDGE_EVENTS 512   /* other events a block carries */
#define DAW_BRIDGE_SYSEX 65536  /* their SysEx's bytes, all told */
#define DAW_BRIDGE_CHANNELS 8   /* a bus's channels the block holds */
#define DAW_BRIDGE_CONTROLLER 2 /* DAW_BRIDGE_PLUGIN.send's: a stand-in */

typedef enum {
  DAW_BRIDGE_STARTING, /* the helper loading the plugin */
  DAW_BRIDGE_READY,    /* the buses below negotiated: blocks may come */
  DAW_BRIDGE_FAILED,   /* it wouldn't load: error says why */
  DAW_BRIDGE_QUIT,     /* the DAW's: the helper ends */
} DAW_BRIDGE_STATE;

/* a parameter change: the plugin's own id, its normalized value */
typedef struct {
  uint32_t offset;
  uint32_t id;
  double value;
} DAW_BRIDGE_CHANGE;

/* an event beside the notes, kind a DAW_EV_KIND: a note's expression (m7
 * e5c; DAW_EV_EXPR: id its note's, dim its dimension, value semitones or
 * 0..1), a poly pressure (m8a; DAW_EV_POLY_PRESSURE: id the note's, dim
 * its pitch, value 0..1), a SysEx (m8a; DAW_EV_SYSEX: F0 .. F7 whole, its
 * bytes at id in the block's sx, dim of them) */
typedef struct {
  uint32_t offset;
  uint32_t kind;
  uint32_t id;
  uint32_t dim;
  float value;
} DAW_BRIDGE_EVENT;

/* the shared block, at the start of the mapping, the audio after it */
typedef struct {
  uint32_t magic, version;
  /* the DAW's, before the helper starts */
  uint32_t rate, max_block;
  uint32_t offline; /* VST3's kOffline processing: an export, a test */
  /* the helper's, before READY */
  _Atomic uint32_t state;
  uint32_t n_in, n_out; /* audio buses (DAW_MAX_BUSES at most) */
  uint32_t in_ch[DAW_MAX_BUSES], out_ch[DAW_MAX_BUSES]; /* channels */
  /* frames (tail: DAW_TAIL_FOREVER); again after a restart (d9c) */
  _Atomic uint32_t latency, tail;
  char error[256];
  /* the handoff: seq numbers, futex words */
  _Atomic uint32_t request, done;
  /* a block: the DAW's */
  uint32_t frames;
  DAW_TRANSPORT transport;
  uint32_t in_active[DAW_MAX_BUSES];
  uint32_t n_notes;
  DAW_NOTE_AT notes[DAW_BRIDGE_NOTES];
  uint32_t n_changes;
  DAW_BRIDGE_CHANGE changes[DAW_BRIDGE_CHANGES];
  /* the other events, in offset order: at one offset after the notes
   * (the helper's to send as the plugin takes them), the SysEx's bytes */
  uint32_t n_events;
  DAW_BRIDGE_EVENT events[DAW_BRIDGE_EVENTS];
  uint32_t n_sx;
  uint8_t sx[DAW_BRIDGE_SYSEX];
  /* the answer: the helper's */
  uint64_t out_silence[DAW_MAX_BUSES];
  /* m8b: the notes the plugin sent (its event output), in offset order:
   * a MIDI effect's, passed on (read as untrusted: checked) */
  uint32_t n_out_notes;
  DAW_NOTE_AT out_notes[DAW_BRIDGE_NOTES];
} DAW_BRIDGE_SHM;

/* the bytes a block for max_block frames maps */
size_t daw_bridge_shm_size(uint32_t max_block);
/* channel ch of an input / output bus: max_block planar floats */
float *daw_bridge_in(DAW_BRIDGE_SHM *shm, uint32_t bus, uint32_t ch);
float *daw_bridge_out(DAW_BRIDGE_SHM *shm, uint32_t bus, uint32_t ch);

/* --- a bridged plugin as a run-time device type -------------------------- */

/* what a type made from a plugin (src/io/plugins/vst3dev.c) carries in its
 * `plugin`: what the helper loads, and its parameters as the plugin
 * knows them */
typedef struct {
  const char *bundle;  /* the .vst3 */
  const char *cid;     /* the class, 32 hex digits */
  const char *vendor;  /* the class's, else its bundle's ("" unknown) */
  uint32_t n_params;   /* the type's */
  const uint32_t *ids; /* the plugin's id for each */
  /* VST3's stepCount for each: 0 continuous (the plain value is the
   * normalized one), n a list or a switch (the plain value k is k / n) */
  const int32_t *steps;
  /* 0: read-only, never sent; 1 sent; DAW_BRIDGE_CONTROLLER: a MIDI
   * controller's stand-in (IMidiMapping's: JUCE's "MIDI CC" ones) --
   * sent only as a block's own change (a live controller moved it),
   * never from the model (its value there is no patch's) */
  const uint8_t *send;
  /* m8a: the parameter VST3 flags kIsProgramChange (a list of the
   * programs), a program change's; -1 none */
  int32_t program;
} DAW_BRIDGE_PLUGIN;

/* a bridged device's data (DAW_DEVICE.data, init's; the project's,
 * model.h's daw_bridge_data_add): the state its plugin starts from
 * (io/plugins/vst3proto.h's blob: VST3's component and controller states), NULL
 * / 0 none; fresh while the device's values are still the plugin's own
 * to read back (a plugin just added: the scan's defaults aren't its
 * patch) -- its instance takes no set_param then */
typedef struct {
  void *state;
  size_t state_len;
  int fresh;
} DAW_BRIDGE_DATA;

typedef struct DAW_BRIDGE DAW_BRIDGE;

typedef struct {
  /* the helper told a block is there (the realtime side's) */
  void (*wake)(DAW_BRIDGE *bridge);
  /* until done reaches seq, within the deadline: 1 answered, 0 late, -1
   * the helper's gone (the realtime side's) */
  int (*wait)(DAW_BRIDGE *bridge, uint32_t seq);
  /* whether the helper's gone, at once (a late one's asked each block) */
  int (*gone)(DAW_BRIDGE *bridge);
} DAW_BRIDGE_OPS;

/* an instance's bridge, the host's (bridge_open made it, with the
 * helper started and READY) */
struct DAW_BRIDGE {
  DAW_BRIDGE_SHM *shm;
  const DAW_BRIDGE_OPS *ops;
  /* the parameters as the device was last told them (plain), and those
   * not sent yet (set_param's, a late block's): marked, and listed */
  float *value;
  /* value holds what the plugin has (the host read it back when it
   * started): a set_param equal to it sends nothing */
  int known;
  uint8_t *dirty;
  uint32_t *dirty_list;
  uint32_t n_dirty;
  /* what the realtime side goes by, the host's copies: the shared block sits
   * in the plugin's address space, where a stray write can reach it, so
   * nothing of its layout is read from there once it's up */
  uint32_t max_block, offline;
  uint32_t n_in, n_out;
  uint32_t in_ch[DAW_MAX_BUSES], out_ch[DAW_MAX_BUSES];
  uint32_t frames; /* the block in flight's */
  /* the realtime side's */
  _Atomic uint32_t ready;  /* loaded: blocks go to it (0: as unanswered) */
  _Atomic uint32_t dead;   /* the helper's gone: silent for good */
  _Atomic uint32_t late;   /* blocks it missed */
  _Atomic uint32_t blocks; /* blocks it answered */
};

/* the buses the helper negotiated copied into `bridge`, clamped to what the
 * block has room for; before it's ready, with its max_block and offline set
 * */
void daw_bridge_take_buses(DAW_BRIDGE *bridge);

/* the device functions a bridged type has (vst3dev.c fills a
 * DAW_DEVICE_TYPE with them) */
size_t daw_bridge_size(const DAW_SETUP *setup);
void daw_bridge_init(void *state, const DAW_SETUP *setup, const void *data);
void daw_bridge_set_param(void *state, uint32_t index, float value);
void daw_bridge_process(void *state, const DAW_PROCESS *proc);
/* process in two (device.h's start / ready / finish; p4) */
int daw_bridge_start(void *state, const DAW_PROCESS *proc);
int daw_bridge_ready(const void *state);
void daw_bridge_finish(void *state, const DAW_PROCESS *proc);
uint32_t daw_bridge_latency(const void *state);
uint32_t daw_bridge_tail(const void *state);
void daw_bridge_fini(void *state);

/* an instance's bridge (NULL: it didn't start) */
DAW_BRIDGE *daw_bridge_of(void *state);

#endif
