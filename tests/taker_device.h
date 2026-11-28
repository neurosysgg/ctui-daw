#ifndef DAW_TAKER_DEVICE_H
#define DAW_TAKER_DEVICE_H

/* TAKER (the MIDI update's m1): an instrument that keeps what reaches it
 * -- its notes (with their ids), its other MIDI events, its parameter
 * changes, each at its offset -- in its state, and writes each into its
 * output at its frame (left: what it was, right: its value), silence
 * elsewhere, so a test without the plan's states reads it off the audio.
 * Its type maps CC 74 to its parameter (midi_param). A type outside the
 * registry: taker() swaps it into a device on a chain. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "engine/model.h"

#define TAKER_LOG 32
#define TAKER_CC 74

typedef struct {
  uint32_t n_ctls, n_notes, n_params;
  DAW_CTL_AT ctls[TAKER_LOG];
  DAW_NOTE_AT notes[TAKER_LOG];
  DAW_PARAM_AT params[TAKER_LOG];
} TAKER_ST;

static const DAW_PARAM_INFO TAKER_INFO[] = {
    {.id = 0,
     .name = "cutoff",
     .unit = "",
     .max = 1,
     .flags = DAW_PARAM_AUTOMATE},
};

static size_t taker_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(TAKER_ST);
}

static void taker_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)st, (void)s, (void)data;
}

static void taker_set(void *st, uint32_t i, float v) {
  (void)st, (void)i, (void)v;
}

/* what the left channel says: a note on 1000 + its pitch, an off 2000 +
 * it (the right its id's low 16 bits); an event 10000 * (1 + its kind) +
 * its number (the right its value, a poly pressure's plus its note's id's low
 * 16 bits); a change 100000 (the right its value) */
static void taker_process(void *st, const DAW_PROCESS *p) {
  TAKER_ST *t = st;
  memset(p->io, 0, (size_t)p->frames * 2 * sizeof(float));
  for (uint32_t k = 0; k < p->n_notes; k++) {
    const DAW_NOTE_AT *a = &p->notes[k];
    if (t->n_notes < TAKER_LOG) {
      t->notes[t->n_notes++] = *a;
    }
    p->io[2 * a->offset] = (float)((a->ev.on ? 1000 : 2000) + a->ev.pitch);
    p->io[2 * a->offset + 1] = (float)(a->ev.id & 0xffff);
  }
  for (uint32_t k = 0; k < p->n_ctls; k++) {
    const DAW_CTL_AT *a = &p->ctls[k];
    if (t->n_ctls < TAKER_LOG) {
      t->ctls[t->n_ctls++] = *a;
    }
    p->io[2 * a->offset] = (float)(10000 * (1 + a->ev.kind) + a->ev.number);
    p->io[2 * a->offset + 1] = a->ev.value + (a->ev.kind == DAW_EV_POLY_PRESSURE
                                                  ? (float)(a->ev.id & 0xffff)
                                                  : 0.0f);
  }
  for (uint32_t k = 0; k < p->n_params; k++) {
    const DAW_PARAM_AT *a = &p->params[k];
    if (t->n_params < TAKER_LOG) {
      t->params[t->n_params++] = *a;
    }
    p->io[2 * a->offset] = 100000.0f;
    p->io[2 * a->offset + 1] = a->value;
  }
}

static int taker_midi(const DAW_DEVICE_TYPE *t, uint32_t controller) {
  (void)t;
  return controller == TAKER_CC ? 0 : -1;
}

static const DAW_DEVICE_TYPE TAKER = {.id = "test.taker",
                                      .name = "Taker",
                                      .role = DAW_ROLE_INSTRUMENT,
                                      .n_params = 1,
                                      .params = TAKER_INFO,
                                      .size = taker_size,
                                      .init = taker_init,
                                      .set_param = taker_set,
                                      .process = taker_process,
                                      .midi_param = taker_midi};

static inline DAW_DEVICE *taker(DAW_CHAIN *c) {
  DAW_DEVICE *d = daw_chain_add(c, "utrk.voice");
  d->type = &TAKER;
  return d;
}

#endif
