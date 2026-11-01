#ifndef DAW_RT_GUARD_H
#define DAW_RT_GUARD_H

/* The realtime rules checked: every suite is linked with the allocator
 * and pthread_mutex_lock wrapped (the Makefile's RT_WRAP, -Wl,--wrap:
 * our objects' and c-µdsp's calls only, not libc's own), and while a
 * thread has daw_rt_guarded set, each call counts as a violation. A
 * suite sets it around what the realtime thread runs. */

#include <stdatomic.h>

extern _Thread_local volatile int daw_rt_guarded; /* volatile: a store
                                                   * around a malloc isn't
                                                   * dropped */
extern atomic_int daw_rt_violations;
/* every thread's calls counted while set (a pool's workers, p2) */
extern atomic_int daw_rt_guard_all;

/* the nth allocation from now on this thread returns NULL (0: none), counted
 * down by each: 0 left and still set means it fired */
extern _Thread_local volatile long daw_rt_fail_in;

#endif
