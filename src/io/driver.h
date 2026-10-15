#ifndef DAW_DRIVER_H
#define DAW_DRIVER_H

#include <stddef.h>
#include <stdint.h>

/* An audio driver: a thread of its own (realtime where the system gives
 * it) calling `process` for every cycle with the frames to fill. The
 * engine (src/engine/engine.h) sits behind process; the driver knows
 * nothing of it. Two kinds:
 *
 * - "pipewire" (pw.c): a playback pw_stream, interleaved float stereo,
 *   linked to the default sink by the session manager. While active it
 *   asks the graph for `quantum` frames a cycle (node.latency), and when
 *   idle gives that back (the desktop's 1024), so the DAW only holds the
 *   graph at a small quantum while it plays;
 * - "null" (here): cycles paced by the clock, the output dropped -- the
 *   tests and a headless run.
 *
 * The thread flushes denormals to zero (FTZ / DAZ) before the first
 * cycle. Inputs (recording, d4) and MIDI (d2) join the cycle later. */

typedef struct {
  float load;     /* the cycle before: processing time over its length */
  uint32_t xruns; /* so far */
} DAW_DRIVER_CYCLE;

/* frames interleaved stereo into out */
typedef void (*DAW_DRIVER_PROCESS)(void *user, float *out, uint32_t frames,
                                   const DAW_DRIVER_CYCLE *c);

typedef struct {
  const char *name; /* the node's ("ctui-daw") */
  uint32_t rate;
  uint32_t quantum; /* frames a cycle while active */
  DAW_DRIVER_PROCESS process;
  void *user;
} DAW_DRIVER_CONFIG;

typedef struct {
  uint32_t rate, quantum; /* what the last cycle ran at */
  uint64_t cycles;
  uint32_t xruns;
  float load;
} DAW_DRIVER_INFO;

typedef struct DAW_DRIVER DAW_DRIVER;

/* kind "pipewire" or "null"; NULL with the reason in err. Idle (the
 * desktop's quantum) until daw_driver_active. */
DAW_DRIVER *daw_driver_open(const char *kind, const DAW_DRIVER_CONFIG *cfg,
                            char *err, size_t errlen);
/* process isn't called again once this returns */
void daw_driver_close(DAW_DRIVER *d);

/* playing / armed: the small quantum asked for; or given back */
void daw_driver_active(DAW_DRIVER *d, int active);
void daw_driver_info(DAW_DRIVER *d, DAW_DRIVER_INFO *info);

/* the realtime thread's: denormals flushed to zero (pw.c, here) */
void daw_driver_rt_thread(void);

/* the drivers' own (driver.c dispatches) */
typedef struct {
  void *(*open)(const DAW_DRIVER_CONFIG *cfg, char *err, size_t errlen);
  void (*close)(void *d);
  void (*active)(void *d, int active);
  void (*info)(void *d, DAW_DRIVER_INFO *info);
} DAW_DRIVER_KIND;

extern const DAW_DRIVER_KIND daw_driver_null;
extern const DAW_DRIVER_KIND daw_driver_pipewire;

#endif
