#ifndef DAW_POOL_H
#define DAW_POOL_H

/* Threads for the plan's ops (notes/daw-threads.md p2): a
 * pool made once on the UI side, a job run on it from one thread at a
 * time -- a function called on the caller (thread 0) and every worker
 * (1 .. n - 1) at once, returning when every one has returned. The
 * workers spin a while after a job (the next block comes soon), then
 * sleep on a futex; nothing is allocated or locked while a job runs.
 * A job asked while another runs runs on the caller alone. */

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <time.h>

typedef struct DAW_POOL DAW_POOL;

/* threads in all, the caller among them (1: no workers); NULL out of
 * memory or a thread that won't start. Free once nothing runs on it. */
DAW_POOL *daw_pool_new(unsigned threads);

/* A live pool's (p3; the driver's daw_driver_pool): the workers' threads
 * made by create (0 made; NULL pthread_create) -- joined with
 * pthread_join --, start(user, i) called on worker i's own thread before
 * daw_pool_new_with returns (denormals flushed); spin_ns the spin after a
 * job or a wake (0: daw_pool_new's 200 us). */
typedef struct {
  int (*create)(void *user, pthread_t *thread, void *(*fn)(void *), void *arg);
  void (*start)(void *user, unsigned worker);
  void *user;
  uint32_t spin_ns;
} DAW_POOL_OPTS;
DAW_POOL *daw_pool_new_with(unsigned threads, const DAW_POOL_OPTS *pool_opts);
void daw_pool_free(DAW_POOL *pool);
/* its threads, the caller's among them (1 for NULL) */
unsigned daw_pool_threads(const DAW_POOL *pool);

/* fn(arg, i) on thread i, 0 the caller's, the others in use as they
 * wake; how many threads it ran on (1: alone, the pool busy, one in use
 * or NULL). fn returns
 * when there's nothing left for it: a worker that comes late finds that
 * at once. */
unsigned daw_pool_run(DAW_POOL *pool, void (*fn)(void *arg, unsigned worker),
                      void *arg);

/* how many of its threads take jobs from now on (1 .. threads; the
 * live pool's, adaptive: engine.h's daw_engine_threads), the rest
 * parked on a futex; a job runs on the caller alone below 2. Realtime-
 * safe (a futex wake when it grows); NULL nothing. */
void daw_pool_use(DAW_POOL *pool, unsigned threads);
/* the threads in use (1 for NULL) */
unsigned daw_pool_using(const DAW_POOL *pool);

/* the clock the pool and the plan's cost read (ns) */
static inline uint64_t daw_pool_now(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

/* worker i's thread (1 .. threads - 1), and its kernel id (what the
 * scheduler knows it by: glibc's pthread_getschedparam answers from a
 * cache, blind to rtkit's change) */
pthread_t daw_pool_thread(const DAW_POOL *pool, unsigned i);
int daw_pool_tid(const DAW_POOL *pool, unsigned i);

/* the workers asleep woken to spin for a job to come (a cycle's start,
 * ahead of its ops): a futex wake when one sleeps, nothing otherwise.
 * Realtime-safe; NULL nothing. */
void daw_pool_wake(DAW_POOL *pool);
/* no job coming soon (a cycle's end): the workers spinning go to sleep
 * now instead of after their spin. Realtime-safe; NULL nothing. */
void daw_pool_rest(DAW_POOL *pool);

/* a word to sleep on until it moves (a futex: p4's idle threads, the
 * plan's queue): asleep while *w is old, woken by daw_pool_ring (every
 * sleeper). Realtime-safe: a syscall, nothing allocated or locked */
void daw_pool_sleep(_Atomic uint32_t *w, uint32_t old);
void daw_pool_ring(_Atomic uint32_t *w);

/* a spin's pause (the CPU's hint) */
static inline void daw_pool_pause(void) {
#if defined(__x86_64__) || defined(__i386__)
  __builtin_ia32_pause();
#elif defined(__aarch64__)
  __asm__ volatile("yield");
#endif
}

#endif
