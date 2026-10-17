#define _POSIX_C_SOURCE 200809L

#include "recorder.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "wav.h"

/* the takes in flight: a slot each, its state owned in turn -- FREE and
 * DONE the UI side's (it fills a slot, then WRITING; it collects a DONE
 * one, then FREE), WRITING the writer's (DONE once the capture's done and
 * drained). No lock: the release / acquire on state hands the rest
 * over. */
#define TAKES 8
#define CHUNK 4096 /* frames a read */

enum { SLOT_FREE, SLOT_WRITING, SLOT_DONE };

typedef struct {
  _Atomic int state;
  DAW_TAKE *take;
  DAW_WAV_WRITER *w[DAW_CAPTURE_LANES];
} SLOT;

struct DAW_RECORDER {
  SLOT slot[TAKES];
  pthread_t thread;
  int started;
  atomic_int stop;
  float buf[CHUNK * 2];
};

DAW_RECORDER *daw_recorder_new(void) { return calloc(1, sizeof(DAW_RECORDER)); }

void daw_take_free(DAW_TAKE *t) {
  if (t) {
    for (int k = 0; k < DAW_CAPTURE_LANES; k++) {
      free(t->path[k]);
    }
    daw_capture_free(t->capture);
    free(t);
  }
}

static void close_all(SLOT *s) {
  DAW_TAKE *t = s->take;
  for (uint32_t k = 0; k < DAW_CAPTURE_LANES; k++) {
    if (s->w[k] && !daw_wav_close(s->w[k]) && !t->failed) {
      t->failed = 1;
      snprintf(t->err, sizeof t->err, "%.200s: not written whole", t->path[k]);
    }
    s->w[k] = NULL;
  }
}

/* a slot's lanes drained; done once the engine's let go and nothing's
 * left */
static void drain(DAW_RECORDER *r, SLOT *s) {
  DAW_TAKE *t = s->take;
  DAW_CAPTURE *c = t->capture;
  const int done = atomic_load_explicit(&c->done, memory_order_acquire) != 0;
  for (uint32_t k = 0; k < c->n_lanes; k++) {
    size_t n;
    while ((n = daw_capture_read(c, k, r->buf, CHUNK)) > 0) {
      if (s->w[k] && !daw_wav_write(s->w[k], r->buf, n) && !t->failed) {
        t->failed = 1;
        snprintf(t->err, sizeof t->err, "%.200s: a write failed (the disk?)",
                 t->path[k]);
      }
      t->frames[k] += (int64_t)n;
    }
  }
  if (done) {
    close_all(s);
    atomic_store_explicit(&s->state, SLOT_DONE, memory_order_release);
  }
}

void daw_recorder_pump(DAW_RECORDER *r) {
  for (int i = 0; i < TAKES; i++) {
    if (atomic_load_explicit(&r->slot[i].state, memory_order_acquire) ==
        SLOT_WRITING) {
      drain(r, &r->slot[i]);
    }
  }
}

static void *run(void *arg) {
  DAW_RECORDER *r = arg;
  const struct timespec ts = {0, 10 * 1000000};
  while (!atomic_load(&r->stop)) {
    daw_recorder_pump(r);
    nanosleep(&ts, NULL);
  }
  return NULL;
}

int daw_recorder_start(DAW_RECORDER *r) {
  r->started = pthread_create(&r->thread, NULL, run, r) == 0;
  return r->started;
}

void daw_recorder_free(DAW_RECORDER *r) {
  if (!r) {
    return;
  }
  if (r->started) {
    atomic_store(&r->stop, 1);
    pthread_join(r->thread, NULL);
  }
  for (int i = 0; i < TAKES; i++) {
    SLOT *s = &r->slot[i];
    if (atomic_load(&s->state) == SLOT_WRITING) {
      drain(r, s);
      close_all(s); /* never done: what came is kept */
    }
    if (atomic_load(&s->state) != SLOT_FREE) {
      daw_take_free(s->take);
    }
  }
  free(r);
}

DAW_TAKE *daw_recorder_add(DAW_RECORDER *r, DAW_CAPTURE *c,
                           const char *const *paths, uint32_t rate, char *err,
                           size_t errlen) {
  SLOT *s = NULL;
  for (int i = 0; i < TAKES && !s; i++) {
    if (atomic_load_explicit(&r->slot[i].state, memory_order_acquire) ==
        SLOT_FREE) {
      s = &r->slot[i];
    }
  }
  if (!s) {
    snprintf(err, errlen, "%d takes still being written", TAKES);
    return NULL;
  }
  DAW_TAKE *t = calloc(1, sizeof(*t));
  if (!t) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  memset(s->w, 0, sizeof s->w);
  for (uint32_t k = 0; k < c->n_lanes; k++) {
    t->path[k] = strdup(paths[k]);
    s->w[k] = t->path[k]
                  ? daw_wav_create_channels(paths[k], rate, c->lane[k].channels,
                                            DAW_WAV_FLOAT, err, errlen)
                  : NULL;
    if (!s->w[k]) {
      if (!t->path[k]) {
        snprintf(err, errlen, "out of memory");
      }
      for (uint32_t j = 0; j < k; j++) {
        daw_wav_close(s->w[j]);
        remove(paths[j]);
      }
      for (uint32_t j = 0; j <= k; j++) {
        free(t->path[j]);
      }
      free(t);
      return NULL;
    }
  }
  t->capture = c;
  s->take = t;
  atomic_store_explicit(&s->state, SLOT_WRITING, memory_order_release);
  return t;
}

DAW_TAKE *daw_recorder_collect(DAW_RECORDER *r) {
  for (int i = 0; i < TAKES; i++) {
    SLOT *s = &r->slot[i];
    if (atomic_load_explicit(&s->state, memory_order_acquire) == SLOT_DONE) {
      DAW_TAKE *t = s->take;
      s->take = NULL;
      atomic_store_explicit(&s->state, SLOT_FREE, memory_order_release);
      return t;
    }
  }
  return NULL;
}
