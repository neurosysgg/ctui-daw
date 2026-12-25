#ifndef DAW_DRIVER_H
#define DAW_DRIVER_H

#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

#include "engine/midi.h"

/* An audio driver: a thread of its own (realtime where the system gives
 * it) calling `process` for every cycle with the frames to fill and the
 * inputs' frames of the same cycle. The engine (src/engine/engine.h)
 * sits behind process; the driver knows nothing of it. The kinds:
 *
 * - "pipewire" (pw.c): one node with output and input ports (a
 *   pw_filter, duplex: what's played and what's captured in the same
 *   cycle), linking itself -- its outputs to the default sink, following
 *   it, its inputs to the source channels the patch names. While active
 *   it asks the graph for `quantum` frames a cycle (node.latency), and
 *   when idle gives that back (the desktop's 1024), so the DAW only
 *   holds the graph at a small quantum while it plays or records;
 * - "wasapi" and "wasapi-exclusive" (wasapi_win.c): Windows' own, shared
 *   with its other programs or not; the default output followed, a quantum
 *   that's a whole number of the device's periods, the same one idle;
 * - "null" (here): cycles paced by the clock, the output dropped, one
 *   source that's always silent -- the tests and a headless run.
 *
 * The thread flushes denormals to zero (FTZ / DAZ) before the first
 * cycle. MIDI in (midi_in: every MIDI source the system has: PipeWire's
 * linked to a node of the driver's, WinMM's opened) comes with each cycle,
 * at its frames in it. */

/* the one without another asked for, and the names --driver takes */
#ifdef _WIN32
#define DAW_DRIVER_DEFAULT "wasapi"
#define DAW_DRIVER_NAMES "wasapi|wasapi-exclusive|null"
#else
#define DAW_DRIVER_DEFAULT "pipewire"
#define DAW_DRIVER_NAMES "pipewire|null"
#endif

/* MIDI events a cycle carries at most */
#define DAW_DRIVER_MIDI 256
/* MIDI output slots (m4a): ports of the driver's, each linked to the
 * hardware port the patch names (daw_driver_midi_patch) */
#define DAW_DRIVER_MIDI_OUTS 8

/* a MIDI 1.0 message going out on a slot at its frame in the cycle */
typedef struct {
  uint32_t offset;
  uint8_t slot, len, b[3];
  /* a SysEx's piece (m5; len 0): the engine's (DAW_ENGINE_MIDI_OUT's),
   * for the cycle */
  uint32_t sx_len;
  const uint8_t *sx;
} DAW_DRIVER_MIDI_OUT;
/* input slots: the mono channels a cycle carries at most (the patch's) */
#define DAW_DRIVER_INPUTS 16

typedef struct {
  float load;     /* the cycle before: processing time over its length */
  uint32_t xruns; /* so far */
  /* the MIDI that came in, offsets into this cycle's frames (NULL, 0:
   * none) */
  const DAW_MIDI_EVENT *midi;
  uint32_t n_midi;
  /* the input slots' frames this cycle (mono each; NULL: silent -- not
   * patched, or not linked yet) */
  const float *in[DAW_DRIVER_INPUTS];
  /* the MIDI to send this cycle, process's to fill (m4a): at most
   * midi_out_cap into midi_out, by offset, *n_midi_out of them (0 when
   * it says nothing) -- sent on their slots' ports at their frames */
  DAW_DRIVER_MIDI_OUT *midi_out;
  uint32_t midi_out_cap;
  uint32_t *n_midi_out;
} DAW_DRIVER_CYCLE;

/* frames interleaved stereo into out */
typedef void (*DAW_DRIVER_PROCESS)(void *user, float *out, uint32_t frames,
                                   const DAW_DRIVER_CYCLE *cycle);

typedef struct {
  const char *name; /* the node's ("ctui-daw") */
  uint32_t rate;
  uint32_t quantum; /* frames a cycle while active */
  DAW_DRIVER_PROCESS process;
  void *user;
  /* MIDI in: the hardware's MIDI sources (and Bluetooth MIDI's) linked
   * to a MIDI port of the driver's, as they come and go */
  int midi_in;
} DAW_DRIVER_CONFIG;

typedef struct {
  uint32_t rate, quantum; /* what the last cycle ran at */
  uint64_t cycles;
  uint32_t xruns;
  float load;
  /* the latency the graph reports, frames at that rate: from a sound
   * leaving the outputs to the speaker (the sink's), and from the
   * microphone to the input slots (each slot's source; 0 unlinked) */
  uint32_t out_latency;
  uint32_t in_latency[DAW_DRIVER_INPUTS];
  /* how long after its frame in the cycle a MIDI message leaves (WinMM's
   * wait a cycle, for an even time; PipeWire's go in their own) */
  uint32_t midi_out_latency;
  /* the driver's own state, for a message: "streaming", "paused",
   * "error: ..." */
  char state[96];
} DAW_DRIVER_INFO;

/* a source of audio the system has (an interface's inputs, a
 * microphone): what a track's input names (`name`, kept in the project)
 * and the screen shows (`desc`) */
#define DAW_DRIVER_SOURCES 32
#define DAW_DRIVER_CHANNELS 32
typedef struct {
  char name[128]; /* node.name: "alsa_input.usb-Vendor_..." */
  char desc[96];  /* "USB Audio Interface" */
  uint32_t channels;
  int is_default; /* the system's default source (the desktop's mic) */
} DAW_DRIVER_SOURCE;

/* an input slot's channel: source `name`'s channel (0-based, in its
 * ports' order); an empty name: the slot unused */
typedef struct {
  char name[128];
  uint32_t channel;
} DAW_DRIVER_PATCH;

typedef struct DAW_DRIVER DAW_DRIVER;

/* kind one of DAW_DRIVER_NAMES; NULL with the reason in err. Idle (the
 * desktop's quantum) until daw_driver_active. */
DAW_DRIVER *daw_driver_open(const char *kind, const DAW_DRIVER_CONFIG *config,
                            char *err, size_t errlen);
/* process isn't called again once this returns */
void daw_driver_close(DAW_DRIVER *driver);

/* playing / armed: the small quantum asked for; or given back */
void daw_driver_active(DAW_DRIVER *driver, int active);
void daw_driver_info(DAW_DRIVER *driver, DAW_DRIVER_INFO *info);
/* the MIDI sources linked now, ", "-joined ("USB MIDI Keyboard"); "" for
 * none */
void daw_driver_midi_inputs(DAW_DRIVER *driver, char *buf, size_t len);

/* a hardware MIDI input the system has (a synth's port: a USB one's,
 * a DIN interface's) -- what a MIDI Out names (`name`, kept in the
 * project) and the screen shows (`desc`) */
#define DAW_DRIVER_PORTS 32
typedef struct {
  char name[96]; /* the port's alias: "TD-3:TD-3 MIDI 1" */
  char desc[96]; /* "TD-3 MIDI 1" */
} DAW_DRIVER_PORT;
/* the hardware MIDI inputs there are now (at most max; not Midi
 * Through); 0 without any, or a driver without MIDI out */
size_t daw_driver_midi_ports(DAW_DRIVER *driver, DAW_DRIVER_PORT *out,
                             size_t max);
/* the output slots linked as names says (count <= DAW_DRIVER_MIDI_OUTS, a
 * port's name each, "" or NULL unused), as the ports come and go */
void daw_driver_midi_patch(DAW_DRIVER *driver, const char *const *names,
                           size_t count);

/* MIDI in (m3): the hardware's MIDI outputs there are now -- a
 * keyboard's, a synth's: what a MIDI track's input names -- at most max
 * (not Midi Through); 0 without any, or a driver without MIDI in */
size_t daw_driver_midi_sources(DAW_DRIVER *driver, DAW_DRIVER_PORT *out,
                               size_t max);
/* the MIDI input slots as names says (count <= DAW_MIDI_IN_SLOTS, a port's
 * name each, "" or NULL unused), as the ports come and go: what a port
 * named sends comes in on its slot (DAW_MIDI_EVENT.port 1 + k), every
 * other port's on 0 */
void daw_driver_midi_in_patch(DAW_DRIVER *driver, const char *const *names,
                              size_t count);

/* the sources there are now (at most max); 0 without any (or a driver
 * without inputs) */
size_t daw_driver_sources(DAW_DRIVER *driver, DAW_DRIVER_SOURCE *out,
                          size_t max);
/* the input slots linked as patch says (count <= DAW_DRIVER_INPUTS, the rest
 * unused), as the sources come and go */
void daw_driver_patch(DAW_DRIVER *driver, const DAW_DRIVER_PATCH *patch,
                      size_t count);

/* the realtime thread's: denormals flushed to zero (pw.c, here) */
void daw_driver_rt_thread(void);
/* a live pool for the engine (daw_engine_set_pool; notes/daw-threads.md
 * p3): threads in all, the driver's own among
 * them, every worker made by the driver and realtime at its thread's
 * priority where the system gives it (PipeWire's module-rt: directly or
 * through rtkit; Windows' MMCSS), denormals flushed -- *realtime of them got it
 * (NULL: not told). NULL for threads < 2 or out of memory. Freed
 * (daw_pool_free) once the engine's done with it, after daw_driver_close. */
struct DAW_POOL;
struct DAW_POOL *daw_driver_pool(DAW_DRIVER *driver, unsigned threads,
                                 unsigned *realtime);
/* thread tid (a kernel thread id) scheduled realtime (FIFO, RR) now */
int daw_driver_is_realtime(int tid);

/* the drivers' own (driver.c dispatches) */
typedef struct {
  void *(*open)(const DAW_DRIVER_CONFIG *cfg, char *err, size_t errlen);
  void (*close)(void *driver);
  void (*active)(void *driver, int active);
  void (*info)(void *driver, DAW_DRIVER_INFO *info);
  void (*midi_inputs)(void *driver, char *buf, size_t len); /* NULL: none */
  /* NULL: no audio inputs */
  size_t (*sources)(void *driver, DAW_DRIVER_SOURCE *out, size_t max);
  void (*patch)(void *driver, const DAW_DRIVER_PATCH *patch, size_t count);
  /* a thread of the driver's making (a live pool's workers), asked to
   * be made realtime once it runs (whether it is: its policy, a moment
   * later); NULL: pthread_create's, never */
  int (*thread)(void *driver, pthread_t *thread, void *(*fn)(void *),
                void *arg);
  void (*realtime)(void *driver, pthread_t thread);
  /* MIDI out (m4a); NULL: none */
  size_t (*midi_ports)(void *driver, DAW_DRIVER_PORT *out, size_t max);
  void (*midi_patch)(void *driver, const char *const *names, size_t count);
  /* MIDI in's ports (m3); NULL: none */
  size_t (*midi_sources)(void *driver, DAW_DRIVER_PORT *out, size_t max);
  void (*midi_in_patch)(void *driver, const char *const *names, size_t count);
} DAW_DRIVER_KIND;

extern const DAW_DRIVER_KIND daw_driver_null;
extern const DAW_DRIVER_KIND daw_driver_pipewire;
extern const DAW_DRIVER_KIND daw_driver_wasapi;
extern const DAW_DRIVER_KIND daw_driver_wasapi_exclusive;

#endif
