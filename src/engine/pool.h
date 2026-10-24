#ifndef DAW_POOL_H
#define DAW_POOL_H

/* Threads for the plan's ops (ctui-wm's notes/daw-threads.md p2): a
 * pool made once on the UI side, a job run on it from one thread at a
 * time -- a function called on the caller (thread 0) and every worker
 * (1 .. n - 1) at once, returning when every one has returned. The
 * workers spin a while after a job (the next block comes soon), then
 * sleep on a futex; nothing is allocated or locked while a job runs.
 * A job asked while another runs runs on the caller alone. */

#include <stdatomic.h>
#include <stdint.h>

typedef struct DAW_POOL DAW_POOL;

/* threads in all, the caller among them (1: no workers); NULL out of
 * memory or a thread that won't start. Free once nothing runs on it. */
DAW_POOL *daw_pool_new(unsigned threads);
void daw_pool_free(DAW_POOL *pool);
/* its threads, the caller's among them (1 for NULL) */
unsigned daw_pool_threads(const DAW_POOL *pool);

/* fn(arg, i) on thread i, 0 the caller's, the others as they wake; how
 * many threads it ran on (1: alone, the pool busy or NULL). fn returns
 * when there's nothing left for it: a worker that comes late finds that
 * at once. */
unsigned daw_pool_run(DAW_POOL *pool, void (*fn)(void *arg, unsigned i),
                      void *arg);

/* a spin's pause (the CPU's hint) */
static inline void daw_pool_pause(void) {
#if defined(__x86_64__) || defined(__i386__)
  __builtin_ia32_pause();
#elif defined(__aarch64__)
  __asm__ volatile("yield");
#endif
}

#endif
