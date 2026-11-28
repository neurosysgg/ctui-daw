#define _GNU_SOURCE

#include "driver.h"

#include "engine/pool.h"

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#if defined(__SSE__) || defined(__x86_64__)
#include <xmmintrin.h>
#endif

struct DAW_DRIVER {
  const DAW_DRIVER_KIND *kind;
  void *impl;
};

DAW_DRIVER *daw_driver_open(const char *kind, const DAW_DRIVER_CONFIG *cfg,
                            char *err, size_t errlen) {
  const DAW_DRIVER_KIND *k = NULL;
  if (strcmp(kind, "null") == 0) {
    k = &daw_driver_null;
  } else if (strcmp(kind, "pipewire") == 0) {
    k = &daw_driver_pipewire;
  } else {
    snprintf(err, errlen, "no driver \"%s\" (pipewire, null)", kind);
    return NULL;
  }
  DAW_DRIVER *d = calloc(1, sizeof(*d));
  if (!d) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  d->kind = k;
  d->impl = k->open(cfg, err, errlen);
  if (!d->impl) {
    free(d);
    return NULL;
  }
  return d;
}

void daw_driver_close(DAW_DRIVER *d) {
  if (d) {
    d->kind->close(d->impl);
    free(d);
  }
}

void daw_driver_active(DAW_DRIVER *d, int active) {
  d->kind->active(d->impl, active);
}

void daw_driver_info(DAW_DRIVER *d, DAW_DRIVER_INFO *info) {
  d->kind->info(d->impl, info);
}

void daw_driver_midi_inputs(DAW_DRIVER *d, char *buf, size_t len) {
  if (len) {
    buf[0] = '\0';
  }
  if (d->kind->midi_inputs) {
    d->kind->midi_inputs(d->impl, buf, len);
  }
}

size_t daw_driver_sources(DAW_DRIVER *d, DAW_DRIVER_SOURCE *out, size_t max) {
  return d->kind->sources ? d->kind->sources(d->impl, out, max) : 0;
}

void daw_driver_patch(DAW_DRIVER *d, const DAW_DRIVER_PATCH *patch, size_t n) {
  if (d->kind->patch) {
    d->kind->patch(d->impl, patch, n);
  }
}

size_t daw_driver_midi_ports(DAW_DRIVER *d, DAW_DRIVER_PORT *out, size_t max) {
  return d->kind->midi_ports ? d->kind->midi_ports(d->impl, out, max) : 0;
}

void daw_driver_midi_patch(DAW_DRIVER *d, const char *const *names, size_t n) {
  if (d->kind->midi_patch) {
    d->kind->midi_patch(d->impl, names, n);
  }
}

size_t daw_driver_midi_sources(DAW_DRIVER *d, DAW_DRIVER_PORT *out,
                               size_t max) {
  return d->kind->midi_sources ? d->kind->midi_sources(d->impl, out, max) : 0;
}

void daw_driver_midi_in_patch(DAW_DRIVER *d, const char *const *names,
                              size_t n) {
  if (d->kind->midi_in_patch) {
    d->kind->midi_in_patch(d->impl, names, n);
  }
}

void daw_driver_rt_thread(void) {
#if defined(__SSE__) || defined(__x86_64__)
  _mm_setcsr(_mm_getcsr() | 0x8040); /* FTZ | DAZ */
#elif defined(__aarch64__)
  uint64_t fpcr;
  __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
  __asm__ volatile("msr fpcr, %0" ::"r"(fpcr | (1ull << 24))); /* FZ */
#endif
}

/* a live pool's spin after a job or the cycle's wake (ns): the cycle's
 * serial part and the gaps between its blocks, not the time between
 * cycles -- the realtime thread wakes them at each one's start */
#define LIVE_SPIN_NS 100000

static int thread(void *user, pthread_t *t, void *(*fn)(void *), void *arg) {
  DAW_DRIVER *d = user;
  return d->kind->thread(d->impl, t, fn, arg);
}

static void start(void *user, unsigned i) {
  (void)user;
  (void)i;
  daw_driver_rt_thread();
}

int daw_driver_is_realtime(int tid) {
  /* the system call: musl's sched_getscheduler is a stub */
  const long policy = syscall(SYS_sched_getscheduler, tid);
  return policy >= 0 && ((policy & ~SCHED_RESET_ON_FORK) == SCHED_FIFO ||
                         (policy & ~SCHED_RESET_ON_FORK) == SCHED_RR);
}

DAW_POOL *daw_driver_pool(DAW_DRIVER *d, unsigned threads, unsigned *realtime) {
  DAW_POOL *pool =
      threads > 1
          ? daw_pool_new_with(threads,
                              &(DAW_POOL_OPTS){d->kind->thread ? thread : NULL,
                                               start, d, LIVE_SPIN_NS})
          : NULL;
  /* every worker's running now (its thread id known) */
  for (unsigned i = 1; pool && d->kind->realtime && i < threads; i++) {
    d->kind->realtime(d->impl, daw_pool_thread(pool, i));
  }
  /* what they became, once the answers came (half a second at most) */
  unsigned rt = 0;
  for (int k = 0; pool && d->kind->realtime && k < 50; k++) {
    rt = 0;
    for (unsigned i = 1; i < threads; i++) {
      rt += (unsigned)daw_driver_is_realtime(daw_pool_tid(pool, i));
    }
    if (rt == threads - 1) {
      break;
    }
    const struct timespec ts = {0, 10000000};
    nanosleep(&ts, NULL);
  }
  if (realtime) {
    *realtime = rt;
  }
  return pool;
}

/* --- null: cycles on the clock, the output dropped --------------------- */

#define NULL_IDLE_QUANTUM 1024

typedef struct {
  DAW_DRIVER_CONFIG cfg;
  pthread_t thread;
  atomic_int stop, active;
  atomic_uint_fast64_t cycles;
  atomic_uint quantum;
  atomic_uint load_bits;
  float *buf;
} NULLDRV;

static int64_t ns_now(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void *null_run(void *arg) {
  NULLDRV *n = arg;
  daw_driver_rt_thread();
  DAW_DRIVER_CYCLE c = {0};
  /* MIDI out written and dropped */
  DAW_DRIVER_MIDI_OUT mout[DAW_DRIVER_MIDI];
  uint32_t n_mout = 0;
  c.midi_out = mout;
  c.midi_out_cap = DAW_DRIVER_MIDI;
  c.n_midi_out = &n_mout;
  int64_t due = ns_now();
  while (!atomic_load(&n->stop)) {
    n_mout = 0;
    uint32_t q = atomic_load(&n->active) ? n->cfg.quantum : NULL_IDLE_QUANTUM;
    int64_t period = (int64_t)q * 1000000000 / n->cfg.rate;
    int64_t t0 = ns_now();
    n->cfg.process(n->cfg.user, n->buf, q, &c);
    c.load = (float)(ns_now() - t0) / (float)period;
    uint32_t bits;
    memcpy(&bits, &c.load, sizeof(bits));
    atomic_store(&n->load_bits, bits);
    atomic_store(&n->quantum, q);
    atomic_fetch_add(&n->cycles, 1);
    due += period;
    struct timespec ts = {(time_t)(due / 1000000000), (long)(due % 1000000000)};
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
  }
  return NULL;
}

static void *null_open(const DAW_DRIVER_CONFIG *cfg, char *err, size_t errlen) {
  NULLDRV *n = calloc(1, sizeof(*n));
  uint32_t most =
      cfg->quantum > NULL_IDLE_QUANTUM ? cfg->quantum : NULL_IDLE_QUANTUM;
  if (n) {
    n->buf = malloc((size_t)most * 2 * sizeof(float));
  }
  if (!n || !n->buf || cfg->rate == 0 || cfg->quantum == 0) {
    snprintf(err, errlen, n && n->buf ? "no rate or quantum" : "out of memory");
    if (n) {
      free(n->buf);
    }
    free(n);
    return NULL;
  }
  n->cfg = *cfg;
  if (pthread_create(&n->thread, NULL, null_run, n) != 0) {
    snprintf(err, errlen, "no thread");
    free(n->buf);
    free(n);
    return NULL;
  }
  return n;
}

static void null_close(void *d) {
  NULLDRV *n = d;
  atomic_store(&n->stop, 1);
  pthread_join(n->thread, NULL);
  free(n->buf);
  free(n);
}

static void null_active(void *d, int active) {
  atomic_store(&((NULLDRV *)d)->active, active);
}

static void null_info(void *d, DAW_DRIVER_INFO *info) {
  NULLDRV *n = d;
  uint32_t bits = atomic_load(&n->load_bits);
  memset(info, 0, sizeof(*info));
  info->rate = n->cfg.rate;
  info->quantum = atomic_load(&n->quantum);
  info->cycles = atomic_load(&n->cycles);
  memcpy(&info->load, &bits, sizeof(info->load));
}

/* one source, always there and silent, so the screen's inputs work
 * headless (tools/screens.c) */
static size_t null_sources(void *d, DAW_DRIVER_SOURCE *out, size_t max) {
  (void)d;
  if (max == 0) {
    return 0;
  }
  memset(out, 0, sizeof *out);
  snprintf(out->name, sizeof out->name, "null");
  snprintf(out->desc, sizeof out->desc, "No device (silent)");
  out->channels = 2;
  out->is_default = 1;
  return 1;
}

static void null_patch(void *d, const DAW_DRIVER_PATCH *patch, size_t n) {
  (void)d;
  (void)patch;
  (void)n;
}

/* one MIDI port, always there, taking nothing (tools/screens.c) */
static size_t null_midi_ports(void *d, DAW_DRIVER_PORT *out, size_t max) {
  (void)d;
  if (max == 0) {
    return 0;
  }
  memset(out, 0, sizeof *out);
  snprintf(out->name, sizeof out->name, "null:No device");
  snprintf(out->desc, sizeof out->desc, "No device");
  return 1;
}

static void null_midi_patch(void *d, const char *const *names, size_t n) {
  (void)d;
  (void)names;
  (void)n;
}

/* one MIDI source, always there, sending nothing (tools/screens.c) */
static size_t null_midi_sources(void *d, DAW_DRIVER_PORT *out, size_t max) {
  (void)d;
  if (max == 0) {
    return 0;
  }
  memset(out, 0, sizeof *out);
  snprintf(out->name, sizeof out->name, "null:No keyboard");
  snprintf(out->desc, sizeof out->desc, "No keyboard");
  return 1;
}

const DAW_DRIVER_KIND daw_driver_null = {
    null_open,      null_close,      null_active,     null_info,
    NULL,           null_sources,    null_patch,      NULL,
    NULL,           null_midi_ports, null_midi_patch, null_midi_sources,
    null_midi_patch};
