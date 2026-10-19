#ifndef DAW_LATE_DEVICE_H
#define DAW_LATE_DEVICE_H

/* LATE (d9b): a pure delay of LATE_N frames that says so -- a voice
 * through it on one path and straight on another must come out as the
 * voice alone once the plan compensates. A type outside the registry:
 * late() swaps it into a device on a chain. */

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

#define LATE_N 100

typedef struct {
  uint32_t pos;
  float ring[LATE_N * 2];
} LATE_ST;

static size_t late_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(LATE_ST);
}

static void late_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)st, (void)s, (void)data;
}

static void late_set(void *st, uint32_t i, float v) {
  (void)st, (void)i, (void)v;
}

static void late_process(void *st, const DAW_PROCESS *p) {
  LATE_ST *l = st;
  for (uint32_t i = 0; i < p->frames; i++) {
    for (int c = 0; c < 2; c++) {
      const float x = p->io[2 * i + c];
      p->io[2 * i + c] = l->ring[2 * l->pos + c];
      l->ring[2 * l->pos + c] = x;
    }
    l->pos = (l->pos + 1) % LATE_N;
  }
}

static uint32_t late_latency(const void *st) {
  (void)st;
  return LATE_N;
}

static const DAW_DEVICE_TYPE LATE = {.id = "test.late",
                                     .name = "Late",
                                     .role = DAW_ROLE_EFFECT,
                                     .size = late_size,
                                     .init = late_init,
                                     .set_param = late_set,
                                     .process = late_process,
                                     .latency = late_latency};

static inline DAW_DEVICE *late(DAW_CHAIN *c) {
  DAW_DEVICE *d = daw_chain_add(c, "udsp.clip");
  d->type = &LATE;
  return d;
}

#endif
