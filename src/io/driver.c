#define _GNU_SOURCE

#include "driver.h"

#include "engine/pool.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "os/thread.h"
#if defined(__SSE__) || defined(__x86_64__)
#include <xmmintrin.h>
#endif

struct DAW_DRIVER {
  const DAW_DRIVER_KIND *kind;
  void *impl;
};

DAW_DRIVER *daw_driver_open(const char *kind, const DAW_DRIVER_CONFIG *config,
                            char *err, size_t errlen) {
  const DAW_DRIVER_KIND *other_kind = NULL;
  if (strcmp(kind, "null") == 0) {
    other_kind = &daw_driver_null;
#ifdef _WIN32
  }

  else if (strcmp(kind, "wasapi") == 0) {
    other_kind = &daw_driver_wasapi;
  }

  else if (strcmp(kind, "wasapi-exclusive") == 0) {
    other_kind = &daw_driver_wasapi_exclusive;
#else
  }

  else if (strcmp(kind, "pipewire") == 0) {
    other_kind = &daw_driver_pipewire;
#endif
  }

  else {
    snprintf(err, errlen, "no driver \"%s\" (%s)", kind, DAW_DRIVER_NAMES);
    return NULL;
  }

  DAW_DRIVER *driver = calloc(1, sizeof(*driver));
  if (!driver) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }

  driver->kind = other_kind;
  driver->impl = other_kind->open(config, err, errlen);

  if (!driver->impl) {
    free(driver);
    return NULL;
  }

  return driver;
}

void daw_driver_close(DAW_DRIVER *driver) {
  if (driver) {
    driver->kind->close(driver->impl);
    free(driver);
  }
}

void daw_driver_active(DAW_DRIVER *driver, int active) {
  driver->kind->active(driver->impl, active);
}

void daw_driver_info(DAW_DRIVER *driver, DAW_DRIVER_INFO *info) {
  driver->kind->info(driver->impl, info);
}

void daw_driver_midi_inputs(DAW_DRIVER *driver, char *buf, size_t len) {
  if (len) {
    buf[0] = '\0';
  }

  if (driver->kind->midi_inputs) {
    driver->kind->midi_inputs(driver->impl, buf, len);
  }
}

size_t daw_driver_sources(DAW_DRIVER *driver, DAW_DRIVER_SOURCE *out,
                          size_t max) {
  return driver->kind->sources ? driver->kind->sources(driver->impl, out, max)
                               : 0;
}

void daw_driver_patch(DAW_DRIVER *driver, const DAW_DRIVER_PATCH *patch,
                      size_t count) {
  if (driver->kind->patch) {
    driver->kind->patch(driver->impl, patch, count);
  }
}

size_t daw_driver_midi_ports(DAW_DRIVER *driver, DAW_DRIVER_PORT *out,
                             size_t max) {
  return driver->kind->midi_ports
             ? driver->kind->midi_ports(driver->impl, out, max)
             : 0;
}

void daw_driver_midi_patch(DAW_DRIVER *driver, const char *const *names,
                           size_t count) {
  if (driver->kind->midi_patch) {
    driver->kind->midi_patch(driver->impl, names, count);
  }
}

size_t daw_driver_midi_sources(DAW_DRIVER *driver, DAW_DRIVER_PORT *out,
                               size_t max) {
  return driver->kind->midi_sources
             ? driver->kind->midi_sources(driver->impl, out, max)
             : 0;
}

void daw_driver_midi_in_patch(DAW_DRIVER *driver, const char *const *names,
                              size_t count) {
  if (driver->kind->midi_in_patch) {
    driver->kind->midi_in_patch(driver->impl, names, count);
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

static int thread(void *user, pthread_t *pthread, void *(*fn)(void *),
                  void *arg) {
  DAW_DRIVER *driver = user;
  return driver->kind->thread(driver->impl, pthread, fn, arg);
}

static void start(void *user, unsigned i) {
  (void)user;
  (void)i;
  daw_driver_rt_thread();
}

int daw_driver_is_realtime(int tid) { return daw_os_thread_realtime(tid); }

DAW_POOL *daw_driver_pool(DAW_DRIVER *driver, unsigned threads,
                          unsigned *realtime) {
  DAW_POOL *pool =
      threads > 1
          ? daw_pool_new_with(
                threads, &(DAW_POOL_OPTS){driver->kind->thread ? thread : NULL,
                                          start, driver, LIVE_SPIN_NS})
          : NULL;
  /* every worker's running now (its thread id known) */
  for (unsigned i = 1; pool && driver->kind->realtime && i < threads; i++) {
    driver->kind->realtime(driver->impl, daw_pool_thread(pool, i));
  }

  /* what they became, once the answers came (half a second at most) */
  unsigned rt = 0;
  for (int k = 0; pool && driver->kind->realtime && k < 50; k++) {
    rt = 0;
    for (unsigned i = 1; i < threads; i++) {
      rt += (unsigned)daw_driver_is_realtime(daw_pool_tid(pool, i));
    }

    if (rt == threads - 1) {
      break;
    }

    const struct timespec now = {0, 10000000};
    nanosleep(&now, NULL);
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
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (int64_t)now.tv_sec * 1000000000 + now.tv_nsec;
}

static void *null_run(void *arg) {
  NULLDRV *null_driver = arg;
  daw_driver_rt_thread();
  DAW_DRIVER_CYCLE cycle = {0};
  /* MIDI out written and dropped */
  DAW_DRIVER_MIDI_OUT mout[DAW_DRIVER_MIDI];
  uint32_t n_mout = 0;

  cycle.midi_out = mout;
  cycle.midi_out_cap = DAW_DRIVER_MIDI;
  cycle.n_midi_out = &n_mout;
  int64_t due = ns_now();

  while (!atomic_load(&null_driver->stop)) {
    n_mout = 0;
    uint32_t q = atomic_load(&null_driver->active) ? null_driver->cfg.quantum
                                                   : NULL_IDLE_QUANTUM;
    int64_t period = (int64_t)q * 1000000000 / null_driver->cfg.rate;
    int64_t t0 = ns_now();

    null_driver->cfg.process(null_driver->cfg.user, null_driver->buf, q,
                             &cycle);
    cycle.load = (float)(ns_now() - t0) / (float)period;
    uint32_t bits;
    memcpy(&bits, &cycle.load, sizeof(bits));
    atomic_store(&null_driver->load_bits, bits);
    atomic_store(&null_driver->quantum, q);
    atomic_fetch_add(&null_driver->cycles, 1);
    due += period;
    daw_os_sleep_until(due);
  }

  return NULL;
}

static void *null_open(const DAW_DRIVER_CONFIG *config, char *err,
                       size_t errlen) {
  NULLDRV *null_driver = calloc(1, sizeof(*null_driver));
  uint32_t most =
      config->quantum > NULL_IDLE_QUANTUM ? config->quantum : NULL_IDLE_QUANTUM;

  if (null_driver) {
    null_driver->buf = malloc((size_t)most * 2 * sizeof(float));
  }

  if (!null_driver || !null_driver->buf || config->rate == 0 ||
      config->quantum == 0) {
    snprintf(err, errlen,
             null_driver && null_driver->buf ? "no rate or quantum"
                                             : "out of memory");
    if (null_driver) {
      free(null_driver->buf);
    }

    free(null_driver);
    return NULL;
  }

  null_driver->cfg = *config;
  if (pthread_create(&null_driver->thread, NULL, null_run, null_driver) != 0) {
    snprintf(err, errlen, "no thread");
    free(null_driver->buf);
    free(null_driver);

    return NULL;
  }

  return null_driver;
}

static void null_close(void *ctx) {
  NULLDRV *null_driver = ctx;
  atomic_store(&null_driver->stop, 1);
  pthread_join(null_driver->thread, NULL);
  free(null_driver->buf);
  free(null_driver);
}

static void null_active(void *ctx, int active) {
  atomic_store(&((NULLDRV *)ctx)->active, active);
}

static void null_info(void *ctx, DAW_DRIVER_INFO *info) {
  NULLDRV *null_driver = ctx;
  uint32_t bits = atomic_load(&null_driver->load_bits);

  memset(info, 0, sizeof(*info));
  info->rate = null_driver->cfg.rate;
  info->quantum = atomic_load(&null_driver->quantum);
  info->cycles = atomic_load(&null_driver->cycles);
  snprintf(info->state, sizeof info->state, "running");
  memcpy(&info->load, &bits, sizeof(info->load));
}

/* one source, always there and silent, so the screen's inputs work
 * headless (tools/screens.c) */
static size_t null_sources(void *ctx, DAW_DRIVER_SOURCE *out, size_t max) {
  (void)ctx;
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

static void null_patch(void *ctx, const DAW_DRIVER_PATCH *patch, size_t count) {
  (void)ctx;
  (void)patch;
  (void)count;
}

/* one MIDI port, always there, taking nothing (tools/screens.c) */
static size_t null_midi_ports(void *ctx, DAW_DRIVER_PORT *out, size_t max) {
  (void)ctx;
  if (max == 0) {
    return 0;
  }

  memset(out, 0, sizeof *out);
  snprintf(out->name, sizeof out->name, "null:No device");
  snprintf(out->desc, sizeof out->desc, "No device");

  return 1;
}

static void null_midi_patch(void *ctx, const char *const *names, size_t count) {
  (void)ctx;
  (void)names;
  (void)count;
}

/* one MIDI source, always there, sending nothing (tools/screens.c) */
static size_t null_midi_sources(void *ctx, DAW_DRIVER_PORT *out, size_t max) {
  (void)ctx;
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
