#ifndef DAW_OS_THREAD_H
#define DAW_OS_THREAD_H

/* The platform layer's threads (os.h's other half, without its files): what
 * the engine's pool may include. A futex private to the process (Linux's
 * FUTEX_*_PRIVATE, Windows' WaitOnAddress), and a thread's id. */

#include <stdatomic.h>
#include <stdint.h>

/* until *w isn't old (or a spurious wake: the caller loops) */
void daw_os_futex_wait(_Atomic uint32_t *w, uint32_t old);
/* every waiter on w woken */
void daw_os_futex_wake_all(_Atomic uint32_t *w);
/* the calling thread's id, the OS's (Linux's gettid, Windows'
 * GetCurrentThreadId) */
int daw_os_tid(void);
/* until CLOCK_MONOTONIC reads due (ns), or at once if it's past
 * (clock_nanosleep's TIMER_ABSTIME: winpthreads' takes only the realtime
 * clock's; Windows a high-resolution timer) */
void daw_os_sleep_until(int64_t due);
/* whether thread tid (daw_os_tid's) runs at a realtime priority: POSIX
 * SCHED_FIFO or SCHED_RR, Windows time-critical or MMCSS's */
int daw_os_thread_realtime(int tid);

#endif
