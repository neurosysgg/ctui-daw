#ifndef DAW_ADAPT_H
#define DAW_ADAPT_H

/* The live pool's thread count, worked out as it plays (ctui-wm's
 * notes/daw-threads.md p3, the user's call: adaptive). The threads cost
 * a core's share in spinning whatever the song, and only matter once
 * one thread comes near the deadline -- so one, until a cycle's
 * estimate passes `up` of its period: then every thread, at once.
 *
 * On the pool the estimate (its threads' summed work, engine.c) reads
 * high -- about twice the one thread's on genproj's songs at 64 frames,
 * the work spread over cores costing more than in one -- so it can't
 * say when one thread would do, only that one would fit: once a window
 * of playing had no cycle past `safe`, one thread is tried. A try that
 * goes back up before its wait is out doubles the wait (to `most_wait`);
 * one that held resets it. Stopped, nothing counts (the devices asleep
 * say nothing of the song). Arithmetic only, realtime-safe: the engine
 * gives it each cycle's estimate, the cycle's time on one thread
 * measured, on the pool its work. */

#include <stdint.h>

typedef struct {
  double up, safe;
  uint64_t window, most_wait; /* frames playing */
  /* the state: frames playing on the pool since the window began, the
   * highest estimate in it, the wait before a try; on one, frames
   * playing since the last try */
  uint64_t frames, wait, since_try;
  double peak;
  int tried;
} DAW_ADAPT;

/* up 0.5, safe 0.8, a window of 5 s at rate, the longest wait 80 s */
void daw_adapt_init(DAW_ADAPT *a, uint32_t rate);

/* a cycle of frames done, load its estimate over its period, rolling
 * whether the transport played; using the threads now, most the
 * pool's: the threads from the next cycle */
unsigned daw_adapt_cycle(DAW_ADAPT *a, double load, uint32_t frames,
                         int rolling, unsigned using, unsigned most);

#endif
