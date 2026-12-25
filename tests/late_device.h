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

static size_t late_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(LATE_ST);
}

static void late_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)state, (void)setup, (void)data;
}

static void late_set(void *state, uint32_t i, float value) {
  (void)state, (void)i, (void)value;
}

static void late_process(void *state, const DAW_PROCESS *proc) {
  LATE_ST *late_st = state;
  for (uint32_t i = 0; i < proc->frames; i++) {
    for (int c = 0; c < 2; c++) {
      const float x = proc->io[2 * i + c];
      proc->io[2 * i + c] = late_st->ring[2 * late_st->pos + c];
      late_st->ring[2 * late_st->pos + c] = x;
    }

    late_st->pos = (late_st->pos + 1) % LATE_N;
  }
}

static uint32_t late_latency(const void *state) {
  (void)state;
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

static inline DAW_DEVICE *late(DAW_CHAIN *chain) {
  DAW_DEVICE *udsp_clip = daw_chain_add(chain, "udsp.clip");
  udsp_clip->type = &LATE;
  return udsp_clip;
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

static size_t later_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(LATER_ST);
}

static void later_set(void *state, uint32_t i, float value) {
  (void)i;
  ((LATER_ST *)state)->on = value >= 0.5f;
}

static void later_process(void *state, const DAW_PROCESS *proc) {
  LATER_ST *later_st = state;
  for (uint32_t k = 0; k < proc->n_params; k++) {
    later_set(state, proc->params[k].index, proc->params[k].value);
  }

  for (uint32_t i = 0; i < proc->frames; i++) {
    for (int c = 0; c < 2; c++) {
      const float x = proc->io[2 * i + c];
      if (later_st->on) {
        proc->io[2 * i + c] = later_st->l.ring[2 * later_st->l.pos + c];
      }

      later_st->l.ring[2 * later_st->l.pos + c] = x;
    }

    later_st->l.pos = (later_st->l.pos + 1) % LATE_N;
  }
}

static uint32_t later_latency(const void *state) {
  return ((const LATER_ST *)state)->on ? LATE_N : 0;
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

/* a LATER on `chain`, off; its params the model's own (one float) */
static inline DAW_DEVICE *later(DAW_CHAIN *chain) {
  DAW_DEVICE *udsp_clip = daw_chain_add(chain, "udsp.clip");
  udsp_clip->type = &LATER;
  udsp_clip->params[0] = 0.0f;

  return udsp_clip;
}

#endif
