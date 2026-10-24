#define _GNU_SOURCE /* syscall() */
#include "pool.h"

#include <limits.h>
#include <linux/futex.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/* how long a worker spins for the next job before it sleeps (ns): a
 * block's next process comes within a block's time while rendering */
#define SPIN_NS 200000

/* A job: fn and arg written by the caller, then open set and gen moved
 * on (both seq_cst). A worker seeing gen move counts itself busy, then
 * reads open: set, it runs fn (fn and arg are the caller's, written
 * before); not, the job's over and it goes back. The caller clears open
 * once fn returned on its side and waits until busy is 0 -- so a worker
 * either counted itself before that (and is waited for) or sees open
 * clear: the same pair of seq_cst stores and loads as Dekker's. */
struct DAW_POOL {
  unsigned n;
  _Atomic uint32_t gen;      /* a job's start; the futex word */
  _Atomic uint32_t open;     /* a job runs */
  _Atomic uint32_t busy;     /* workers inside one */
  _Atomic uint32_t sleepers; /* workers on the futex */
  _Atomic uint32_t taken;    /* a caller has it */
  _Atomic uint32_t quit;
  void (*fn)(void *arg, unsigned i);
  void *arg;
  struct WORKER {
    DAW_POOL *pool;
    unsigned i;
    pthread_t thread;
  } *workers;
};

static uint64_t now_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

static void futex_wait(_Atomic uint32_t *w, uint32_t old) {
  syscall(SYS_futex, (uint32_t *)w, FUTEX_WAIT_PRIVATE, old, NULL, NULL, 0);
}

static void futex_wake_all(_Atomic uint32_t *w) {
  syscall(SYS_futex, (uint32_t *)w, FUTEX_WAKE_PRIVATE, INT_MAX, NULL, NULL, 0);
}

static void *work(void *v) {
  struct WORKER *w = v;
  DAW_POOL *p = w->pool;
  uint32_t seen = atomic_load(&p->gen);
  while (!atomic_load(&p->quit)) {
    /* the next job: spinning a while, then asleep */
    uint64_t t0 = 0;
    for (unsigned k = 0; atomic_load(&p->gen) == seen; k++) {
      if (atomic_load_explicit(&p->quit, memory_order_relaxed)) {
        return NULL;
      }
      daw_pool_pause();
      if ((k & 63) == 0) {
        const uint64_t t = now_ns();
        if (!t0) {
          t0 = t;
        } else if (t - t0 > SPIN_NS) {
          atomic_fetch_add(&p->sleepers, 1);
          if (atomic_load(&p->gen) == seen && !atomic_load(&p->quit)) {
            futex_wait(&p->gen, seen);
          }
          atomic_fetch_sub(&p->sleepers, 1);
          t0 = 0;
        }
      }
    }
    seen = atomic_load(&p->gen);
    atomic_fetch_add(&p->busy, 1);
    if (atomic_load(&p->open) && !atomic_load(&p->quit)) {
      p->fn(p->arg, w->i);
    }
    atomic_fetch_sub(&p->busy, 1);
  }
  return NULL;
}

DAW_POOL *daw_pool_new(unsigned threads) {
  DAW_POOL *p = calloc(1, sizeof(*p));
  if (!p) {
    return NULL;
  }
  p->n = threads ? threads : 1;
  p->workers = calloc(p->n, sizeof(*p->workers));
  if (!p->workers) {
    free(p);
    return NULL;
  }
  for (unsigned i = 1; i < p->n; i++) {
    p->workers[i] = (struct WORKER){.pool = p, .i = i};
    if (pthread_create(&p->workers[i].thread, NULL, work, &p->workers[i])) {
      p->n = i; /* the ones started are stopped by free */
      daw_pool_free(p);
      return NULL;
    }
  }
  return p;
}

void daw_pool_free(DAW_POOL *p) {
  if (!p) {
    return;
  }
  atomic_store(&p->quit, 1);
  atomic_fetch_add(&p->gen, 1);
  futex_wake_all(&p->gen);
  for (unsigned i = 1; i < p->n; i++) {
    pthread_join(p->workers[i].thread, NULL);
  }
  free(p->workers);
  free(p);
}

unsigned daw_pool_threads(const DAW_POOL *p) { return p ? p->n : 1; }

unsigned daw_pool_run(DAW_POOL *p, void (*fn)(void *arg, unsigned i),
                      void *arg) {
  if (!p || p->n < 2 || atomic_exchange(&p->taken, 1)) {
    fn(arg, 0);
    return 1;
  }
  p->fn = fn;
  p->arg = arg;
  atomic_store(&p->open, 1);
  atomic_fetch_add(&p->gen, 1);
  if (atomic_load(&p->sleepers)) {
    futex_wake_all(&p->gen);
  }
  fn(arg, 0);
  atomic_store(&p->open, 0);
  while (atomic_load(&p->busy)) {
    daw_pool_pause();
  }
  atomic_store(&p->taken, 0);
  return p->n;
}
