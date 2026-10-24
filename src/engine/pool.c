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
/* the longest a worker stays awake between jobs before it sleeps a
 * moment (ns): a realtime thread running RLIMIT_RTTIME (rtkit's 200 ms)
 * without blocking is killed, and a busy live pool may never wait long
 * enough to sleep on its own */
#define AWAKE_NS 50000000

/* A job: fn and arg written by the caller, then open set and gen moved
 * on (both seq_cst). A worker seeing gen move counts itself busy, then
 * reads open: set, it runs fn (fn and arg are the caller's, written
 * before); not, the job's over and it goes back. The caller clears open
 * once fn returned on its side and waits until busy is 0 -- so a worker
 * either counted itself before that (and is waited for) or sees open
 * clear: the same pair of seq_cst stores and loads as Dekker's. */
struct DAW_POOL {
  unsigned n;
  uint32_t spin_ns;
  int (*create)(void *user, pthread_t *t, void *(*fn)(void *), void *arg);
  void (*start)(void *user, unsigned i);
  void *start_user;
  _Atomic uint32_t started;  /* workers past start */
  _Atomic uint32_t gen;      /* a job's start; the futex word */
  _Atomic uint32_t open;     /* a job runs */
  _Atomic uint32_t busy;     /* workers inside one */
  _Atomic uint32_t sleepers; /* workers on the futex */
  _Atomic uint32_t resting;  /* no job soon: asleep now (daw_pool_rest) */
  _Atomic uint32_t use;      /* threads taking jobs; the rest parked on it */
  _Atomic uint32_t taken;    /* a caller has it */
  _Atomic uint32_t quit;
  void (*fn)(void *arg, unsigned i);
  void *arg;
  struct WORKER {
    DAW_POOL *pool;
    unsigned i;
    pthread_t thread;
    _Atomic int tid;
  } *workers;
};

static void futex_wait(_Atomic uint32_t *w, uint32_t old) {
  syscall(SYS_futex, (uint32_t *)w, FUTEX_WAIT_PRIVATE, old, NULL, NULL, 0);
}

static void futex_wake_all(_Atomic uint32_t *w) {
  syscall(SYS_futex, (uint32_t *)w, FUTEX_WAKE_PRIVATE, INT_MAX, NULL, NULL, 0);
}

static void nap(void) {
  const struct timespec ts = {0, 20000};
  nanosleep(&ts, NULL);
}

static void *work(void *v) {
  struct WORKER *w = v;
  DAW_POOL *p = w->pool;
  atomic_store(&w->tid, (int)syscall(SYS_gettid));
  if (p->start) {
    p->start(p->start_user, w->i);
  }
  uint32_t seen = atomic_load(&p->gen);
  atomic_fetch_add(&p->started, 1);
  uint64_t slept = daw_pool_now(); /* the last time it blocked */
  while (!atomic_load(&p->quit)) {
    const uint32_t use = atomic_load(&p->use);
    if (w->i >= use) {
      /* not in use: parked until daw_pool_use, the jobs meanwhile not
       * its own */
      futex_wait(&p->use, use);
      slept = daw_pool_now();
      seen = atomic_load(&p->gen);
      continue;
    }
    /* the next job: spinning a while, then asleep */
    uint64_t t0 = 0;
    int parked = 0;
    for (unsigned k = 0; atomic_load(&p->gen) == seen; k++) {
      if (atomic_load_explicit(&p->quit, memory_order_relaxed)) {
        return NULL;
      }
      daw_pool_pause();
      if ((k & 63) == 0) {
        if (w->i >= atomic_load_explicit(&p->use, memory_order_relaxed)) {
          parked = 1;
          break;
        }
        const uint64_t t = daw_pool_now();
        if (t - slept > AWAKE_NS) {
          nap(); /* RLIMIT_RTTIME's count starts again */
          slept = daw_pool_now();
        }
        if (!t0) {
          t0 = t;
        } else if (t - t0 > p->spin_ns ||
                   atomic_load_explicit(&p->resting, memory_order_relaxed)) {
          atomic_fetch_add(&p->sleepers, 1);
          if (atomic_load(&p->gen) == seen && !atomic_load(&p->quit)) {
            futex_wait(&p->gen, seen);
          }
          atomic_fetch_sub(&p->sleepers, 1);
          slept = daw_pool_now();
          t0 = 0; /* woken: a job, or a wake to spin for one */
        }
      }
    }
    if (parked) {
      continue;
    }
    seen = atomic_load(&p->gen);
    atomic_fetch_add(&p->busy, 1);
    if (atomic_load(&p->open) && !atomic_load(&p->quit) &&
        w->i < atomic_load(&p->use)) {
      p->fn(p->arg, w->i);
    }
    atomic_fetch_sub(&p->busy, 1);
  }
  return NULL;
}

DAW_POOL *daw_pool_new(unsigned threads) {
  return daw_pool_new_with(threads, NULL);
}

DAW_POOL *daw_pool_new_with(unsigned threads, const DAW_POOL_OPTS *o) {
  DAW_POOL *p = calloc(1, sizeof(*p));
  if (!p) {
    return NULL;
  }
  p->n = threads ? threads : 1;
  atomic_store(&p->use, p->n);
  p->spin_ns = o && o->spin_ns ? o->spin_ns : SPIN_NS;
  p->create = o ? o->create : NULL;
  p->start = o ? o->start : NULL;
  p->start_user = o ? o->user : NULL;
  p->workers = calloc(p->n, sizeof(*p->workers));
  if (!p->workers) {
    free(p);
    return NULL;
  }
  for (unsigned i = 1; i < p->n; i++) {
    p->workers[i] = (struct WORKER){.pool = p, .i = i};
    if (p->create ? p->create(p->start_user, &p->workers[i].thread, work,
                              &p->workers[i])
                  : pthread_create(&p->workers[i].thread, NULL, work,
                                   &p->workers[i])) {
      p->n = i; /* the ones started are stopped by free */
      daw_pool_free(p);
      return NULL;
    }
  }
  while (atomic_load(&p->started) < p->n - 1) {
    nap();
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
  futex_wake_all(&p->use);
  for (unsigned i = 1; i < p->n; i++) {
    pthread_join(p->workers[i].thread, NULL);
  }
  free(p->workers);
  free(p);
}

pthread_t daw_pool_thread(const DAW_POOL *p, unsigned i) {
  return p->workers[i].thread;
}

int daw_pool_tid(const DAW_POOL *p, unsigned i) {
  return atomic_load(&p->workers[i].tid);
}

void daw_pool_wake(DAW_POOL *p) {
  if (!p) {
    return;
  }
  atomic_store_explicit(&p->resting, 0, memory_order_relaxed);
  if (atomic_load(&p->sleepers)) {
    futex_wake_all(&p->gen);
  }
}

void daw_pool_rest(DAW_POOL *p) {
  if (p) {
    atomic_store_explicit(&p->resting, 1, memory_order_relaxed);
  }
}

void daw_pool_sleep(_Atomic uint32_t *w, uint32_t old) { futex_wait(w, old); }

void daw_pool_ring(_Atomic uint32_t *w) { futex_wake_all(w); }

unsigned daw_pool_threads(const DAW_POOL *p) { return p ? p->n : 1; }

unsigned daw_pool_run(DAW_POOL *p, void (*fn)(void *arg, unsigned i),
                      void *arg) {
  const uint32_t use = p ? atomic_load(&p->use) : 1;
  if (use < 2 || atomic_exchange(&p->taken, 1)) {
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
  return use;
}

void daw_pool_use(DAW_POOL *p, unsigned threads) {
  if (!p) {
    return;
  }
  const uint32_t use = threads < 1 ? 1 : threads > p->n ? p->n : threads;
  if (atomic_exchange(&p->use, use) < use) {
    futex_wake_all(&p->use); /* the parked ones wanted again */
  }
}

unsigned daw_pool_using(const DAW_POOL *p) {
  return p ? atomic_load_explicit(&p->use, memory_order_relaxed) : 1;
}
