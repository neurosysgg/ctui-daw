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

void daw_take_free(DAW_TAKE *take) {
  if (take) {
    for (int k = 0; k < DAW_CAPTURE_LANES; k++) {
      free(take->path[k]);
    }

    daw_capture_free(take->capture);
    free(take);
  }
}

static void close_all(SLOT *slot) {
  DAW_TAKE *take = slot->take;
  for (uint32_t k = 0; k < DAW_CAPTURE_LANES; k++) {
    if (slot->w[k] && !daw_wav_close(slot->w[k]) && !take->failed) {
      take->failed = 1;
      snprintf(take->err, sizeof take->err, "%.200s: not written whole",
               take->path[k]);
    }

    slot->w[k] = NULL;
  }
}

/* a slot's lanes drained; done once the engine's let go and nothing's
 * left */
static void drain(DAW_RECORDER *recorder, SLOT *slot) {
  DAW_TAKE *take = slot->take;
  DAW_CAPTURE *capture = take->capture;
  const int done =
      atomic_load_explicit(&capture->done, memory_order_acquire) != 0;

  for (uint32_t k = 0; k < capture->n_lanes; k++) {
    size_t len;
    while ((len = daw_capture_read(capture, k, recorder->buf, CHUNK)) > 0) {
      if (slot->w[k] && !daw_wav_write(slot->w[k], recorder->buf, len) &&
          !take->failed) {
        take->failed = 1;
        snprintf(take->err, sizeof take->err,
                 "%.200s: a write failed (the disk?)", take->path[k]);
      }

      take->frames[k] += (int64_t)len;
    }
  }

  if (done) {
    close_all(slot);
    atomic_store_explicit(&slot->state, SLOT_DONE, memory_order_release);
  }
}

void daw_recorder_pump(DAW_RECORDER *recorder) {
  for (int i = 0; i < TAKES; i++) {
    if (atomic_load_explicit(&recorder->slot[i].state, memory_order_acquire) ==
        SLOT_WRITING) {
      drain(recorder, &recorder->slot[i]);
    }
  }
}

static void *run(void *arg) {
  DAW_RECORDER *recorder = arg;
  const struct timespec now = {0, 10 * 1000000};

  while (!atomic_load(&recorder->stop)) {
    daw_recorder_pump(recorder);
    nanosleep(&now, NULL);
  }

  return NULL;
}

int daw_recorder_start(DAW_RECORDER *recorder) {
  recorder->started =
      pthread_create(&recorder->thread, NULL, run, recorder) == 0;
  return recorder->started;
}

void daw_recorder_free(DAW_RECORDER *recorder) {
  if (!recorder) {
    return;
  }

  if (recorder->started) {
    atomic_store(&recorder->stop, 1);
    pthread_join(recorder->thread, NULL);
  }

  for (int i = 0; i < TAKES; i++) {
    SLOT *slot = &recorder->slot[i];
    if (atomic_load(&slot->state) == SLOT_WRITING) {
      drain(recorder, slot);
      close_all(slot); /* never done: what came is kept */
    }

    if (atomic_load(&slot->state) != SLOT_FREE) {
      daw_take_free(slot->take);
    }
  }

  free(recorder);
}

DAW_TAKE *daw_recorder_add(DAW_RECORDER *recorder, DAW_CAPTURE *capture,
                           const char *const *paths, uint32_t rate, char *err,
                           size_t errlen) {
  SLOT *slot = NULL;
  for (int i = 0; i < TAKES && !slot; i++) {
    if (atomic_load_explicit(&recorder->slot[i].state, memory_order_acquire) ==
        SLOT_FREE) {
      slot = &recorder->slot[i];
    }
  }

  if (!slot) {
    snprintf(err, errlen, "%d takes still being written", TAKES);
    return NULL;
  }

  DAW_TAKE *take = calloc(1, sizeof(*take));
  if (!take) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }

  memset(slot->w, 0, sizeof slot->w);
  for (uint32_t k = 0; k < capture->n_lanes; k++) {
    take->path[k] = strdup(paths[k]);
    slot->w[k] =
        take->path[k]
            ? daw_wav_create_channels(paths[k], rate, capture->lane[k].channels,
                                      DAW_WAV_FLOAT, err, errlen)
            : NULL;

    if (!slot->w[k]) {
      if (!take->path[k]) {
        snprintf(err, errlen, "out of memory");
      }

      for (uint32_t j = 0; j < k; j++) {
        daw_wav_close(slot->w[j]);
        remove(paths[j]);
      }

      for (uint32_t j = 0; j <= k; j++) {
        free(take->path[j]);
      }

      free(take);
      return NULL;
    }
  }

  take->capture = capture;
  slot->take = take;
  atomic_store_explicit(&slot->state, SLOT_WRITING, memory_order_release);

  return take;
}

DAW_TAKE *daw_recorder_collect(DAW_RECORDER *recorder) {
  for (int i = 0; i < TAKES; i++) {
    SLOT *slot = &recorder->slot[i];
    if (atomic_load_explicit(&slot->state, memory_order_acquire) == SLOT_DONE) {
      DAW_TAKE *take = slot->take;
      slot->take = NULL;
      atomic_store_explicit(&slot->state, SLOT_FREE, memory_order_release);

      return take;
    }
  }

  return NULL;
}
