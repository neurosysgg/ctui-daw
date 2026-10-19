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

/* LATER (d9c): LATE_N frames late while its parameter is on, none off
 * -- its ring written all along, so a switch jumps in time and does
 * nothing else -- saying so once the process that switched it ran (as
 * the dynamics' lookahead does) */
typedef struct {
  LATE_ST l;
  int on;
} LATER_ST;

static const DAW_PARAM_INFO LATER_INFO[] = {
    {.id = 0, .name = "late", .unit = "", .max = 1, .scale = DAW_SCALE_TOGGLE},
};

static size_t later_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(LATER_ST);
}

static void later_set(void *st, uint32_t i, float v) {
  (void)i;
  ((LATER_ST *)st)->on = v >= 0.5f;
}

static void later_process(void *st, const DAW_PROCESS *p) {
  LATER_ST *l = st;
  for (uint32_t k = 0; k < p->n_params; k++) {
    later_set(st, p->params[k].index, p->params[k].value);
  }
  for (uint32_t i = 0; i < p->frames; i++) {
    for (int c = 0; c < 2; c++) {
      const float x = p->io[2 * i + c];
      if (l->on) {
        p->io[2 * i + c] = l->l.ring[2 * l->l.pos + c];
      }
      l->l.ring[2 * l->l.pos + c] = x;
    }
    l->l.pos = (l->l.pos + 1) % LATE_N;
  }
}

static uint32_t later_latency(const void *st) {
  return ((const LATER_ST *)st)->on ? LATE_N : 0;
}

static const DAW_DEVICE_TYPE LATER = {.id = "test.later",
                                      .name = "Later",
                                      .role = DAW_ROLE_EFFECT,
                                      .n_params = 1,
                                      .params = LATER_INFO,
                                      .size = later_size,
                                      .init = late_init,
                                      .set_param = later_set,
                                      .process = later_process,
                                      .latency = later_latency};

/* a LATER on c, off; its params the model's own (one float) */
static inline DAW_DEVICE *later(DAW_CHAIN *c) {
  DAW_DEVICE *d = daw_chain_add(c, "udsp.clip");
  d->type = &LATER;
  d->params[0] = 0.0f;
  return d;
}

#endif
