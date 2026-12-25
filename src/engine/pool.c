#include "pool.h"

#include <pthread.h>
#include <stdlib.h>
#include <time.h>

#include "os/thread.h"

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
  int (*create)(void *user, pthread_t *thread, void *(*fn)(void *), void *arg);
  void (*start)(void *user, unsigned worker);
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
  void (*fn)(void *arg, unsigned worker);
  void *arg;
  struct WORKER {
    DAW_POOL *pool;
    unsigned i;
    pthread_t thread;
    _Atomic int tid;
  } *workers;
};

static void nap(void) {
  const struct timespec now = {0, 20000};
  nanosleep(&now, NULL);
}

static void *work(void *data) {
  struct WORKER *w = data;
  DAW_POOL *pool = w->pool;

  atomic_store(&w->tid, daw_os_tid());
  if (pool->start) {
    pool->start(pool->start_user, w->i);
  }

  uint32_t seen = atomic_load(&pool->gen);
  atomic_fetch_add(&pool->started, 1);
  uint64_t slept = daw_pool_now(); /* the last time it blocked */

  while (!atomic_load(&pool->quit)) {
    const uint32_t use = atomic_load(&pool->use);
    if (w->i >= use) {
      /* not in use: parked until daw_pool_use, the jobs meanwhile not
       * its own */
      daw_os_futex_wait(&pool->use, use);
      slept = daw_pool_now();
      seen = atomic_load(&pool->gen);
      continue;
    }

    /* the next job: spinning a while, then asleep */
    uint64_t start = 0;
    int parked = 0;

    for (unsigned k = 0; atomic_load(&pool->gen) == seen; k++) {
      if (atomic_load_explicit(&pool->quit, memory_order_relaxed)) {
        return NULL;
      }

      daw_pool_pause();
      if ((k & 63) == 0) {
        if (w->i >= atomic_load_explicit(&pool->use, memory_order_relaxed)) {
          parked = 1;
          break;
        }

        const uint64_t started = daw_pool_now();
        if (started - slept > AWAKE_NS) {
          nap(); /* RLIMIT_RTTIME's count starts again */
          slept = daw_pool_now();
        }

        if (!start) {
          start = started;
        }

        else if (started - start > pool->spin_ns ||
                 atomic_load_explicit(&pool->resting, memory_order_relaxed)) {
          atomic_fetch_add(&pool->sleepers, 1);
          if (atomic_load(&pool->gen) == seen && !atomic_load(&pool->quit)) {
            daw_os_futex_wait(&pool->gen, seen);
          }

          atomic_fetch_sub(&pool->sleepers, 1);
          slept = daw_pool_now();
          start = 0; /* woken: a job, or a wake to spin for one */
        }
      }
    }

    if (parked) {
      continue;
    }

    seen = atomic_load(&pool->gen);
    atomic_fetch_add(&pool->busy, 1);

    if (atomic_load(&pool->open) && !atomic_load(&pool->quit) &&
        w->i < atomic_load(&pool->use)) {
      pool->fn(pool->arg, w->i);
    }

    atomic_fetch_sub(&pool->busy, 1);
  }

  return NULL;
}

DAW_POOL *daw_pool_new(unsigned threads) {
  return daw_pool_new_with(threads, NULL);
}

DAW_POOL *daw_pool_new_with(unsigned threads, const DAW_POOL_OPTS *pool_opts) {
  DAW_POOL *pool = calloc(1, sizeof(*pool));
  if (!pool) {
    return NULL;
  }

  pool->n = threads ? threads : 1;
  atomic_store(&pool->use, pool->n);
  pool->spin_ns =
      pool_opts && pool_opts->spin_ns ? pool_opts->spin_ns : SPIN_NS;
  pool->create = pool_opts ? pool_opts->create : NULL;
  pool->start = pool_opts ? pool_opts->start : NULL;
  pool->start_user = pool_opts ? pool_opts->user : NULL;
  pool->workers = calloc(pool->n, sizeof(*pool->workers));

  if (!pool->workers) {
    free(pool);
    return NULL;
  }

  for (unsigned i = 1; i < pool->n; i++) {
    pool->workers[i] = (struct WORKER){.pool = pool, .i = i};
    if (pool->create ? pool->create(pool->start_user, &pool->workers[i].thread,
                                    work, &pool->workers[i])
                     : pthread_create(&pool->workers[i].thread, NULL, work,
                                      &pool->workers[i])) {
      pool->n = i; /* the ones started are stopped by free */
      daw_pool_free(pool);
      return NULL;
    }
  }

  while (atomic_load(&pool->started) < pool->n - 1) {
    nap();
  }

  return pool;
}

void daw_pool_free(DAW_POOL *pool) {
  if (!pool) {
    return;
  }

  atomic_store(&pool->quit, 1);
  atomic_fetch_add(&pool->gen, 1);
  daw_os_futex_wake_all(&pool->gen);
  daw_os_futex_wake_all(&pool->use);

  for (unsigned i = 1; i < pool->n; i++) {
    pthread_join(pool->workers[i].thread, NULL);
  }

  free(pool->workers);
  free(pool);
}

pthread_t daw_pool_thread(const DAW_POOL *pool, unsigned i) {
  return pool->workers[i].thread;
}

int daw_pool_tid(const DAW_POOL *pool, unsigned i) {
  return atomic_load(&pool->workers[i].tid);
}

void daw_pool_wake(DAW_POOL *pool) {
  if (!pool) {
    return;
  }

  atomic_store_explicit(&pool->resting, 0, memory_order_relaxed);
  if (atomic_load(&pool->sleepers)) {
    daw_os_futex_wake_all(&pool->gen);
  }
}

void daw_pool_rest(DAW_POOL *pool) {
  if (pool) {
    atomic_store_explicit(&pool->resting, 1, memory_order_relaxed);
  }
}

void daw_pool_sleep(_Atomic uint32_t *w, uint32_t old) {
  daw_os_futex_wait(w, old);
}

void daw_pool_ring(_Atomic uint32_t *w) { daw_os_futex_wake_all(w); }

unsigned daw_pool_threads(const DAW_POOL *pool) { return pool ? pool->n : 1; }

unsigned daw_pool_run(DAW_POOL *pool, void (*fn)(void *arg, unsigned worker),
                      void *arg) {
  const uint32_t use = pool ? atomic_load(&pool->use) : 1;
  if (use < 2 || atomic_exchange(&pool->taken, 1)) {
    fn(arg, 0);
    return 1;
  }

  pool->fn = fn;
  pool->arg = arg;
  atomic_store(&pool->open, 1);
  atomic_fetch_add(&pool->gen, 1);

  if (atomic_load(&pool->sleepers)) {
    daw_os_futex_wake_all(&pool->gen);
  }

  fn(arg, 0);
  atomic_store(&pool->open, 0);

  while (atomic_load(&pool->busy)) {
    daw_pool_pause();
  }

  atomic_store(&pool->taken, 0);
  return use;
}

void daw_pool_use(DAW_POOL *pool, unsigned threads) {
  if (!pool) {
    return;
  }

  const uint32_t use = threads < 1 ? 1 : threads > pool->n ? pool->n : threads;
  if (atomic_exchange(&pool->use, use) < use) {
    daw_os_futex_wake_all(&pool->use); /* the parked ones wanted again */
  }
}

unsigned daw_pool_using(const DAW_POOL *pool) {
  return pool ? atomic_load_explicit(&pool->use, memory_order_relaxed) : 1;
}
