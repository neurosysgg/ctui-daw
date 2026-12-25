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

static size_t taker_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(TAKER_ST);
}

static void taker_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)state, (void)setup, (void)data;
}

static void taker_set(void *state, uint32_t i, float value) {
  (void)state, (void)i, (void)value;
}

/* what the left channel says: a note on 1000 + its pitch, an off 2000 +
 * it (the right its id's low 16 bits); an event 10000 * (1 + its kind) +
 * its number (the right its value, a poly pressure's plus its note's id's low
 * 16 bits); a change 100000 (the right its value) */
static void taker_process(void *state, const DAW_PROCESS *proc) {
  TAKER_ST *taker_st = state;
  memset(proc->io, 0, (size_t)proc->frames * 2 * sizeof(float));

  for (uint32_t k = 0; k < proc->n_notes; k++) {
    const DAW_NOTE_AT *note_at = &proc->notes[k];
    if (taker_st->n_notes < TAKER_LOG) {
      taker_st->notes[taker_st->n_notes++] = *note_at;
    }

    proc->io[2 * note_at->offset] =
        (float)((note_at->ev.on ? 1000 : 2000) + note_at->ev.pitch);
    proc->io[2 * note_at->offset + 1] = (float)(note_at->ev.id & 0xffff);
  }

  for (uint32_t k = 0; k < proc->n_ctls; k++) {
    const DAW_CTL_AT *ctl_at = &proc->ctls[k];
    if (taker_st->n_ctls < TAKER_LOG) {
      taker_st->ctls[taker_st->n_ctls++] = *ctl_at;
    }

    proc->io[2 * ctl_at->offset] =
        (float)(10000 * (1 + ctl_at->ev.kind) + ctl_at->ev.number);
    proc->io[2 * ctl_at->offset + 1] =
        ctl_at->ev.value + (ctl_at->ev.kind == DAW_EV_POLY_PRESSURE
                                ? (float)(ctl_at->ev.id & 0xffff)
                                : 0.0f);
  }

  for (uint32_t k = 0; k < proc->n_params; k++) {
    const DAW_PARAM_AT *param_at = &proc->params[k];
    if (taker_st->n_params < TAKER_LOG) {
      taker_st->params[taker_st->n_params++] = *param_at;
    }

    proc->io[2 * param_at->offset] = 100000.0f;
    proc->io[2 * param_at->offset + 1] = param_at->value;
  }
}

static int taker_midi(const DAW_DEVICE_TYPE *type, uint32_t controller) {
  (void)type;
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

static inline DAW_DEVICE *taker(DAW_CHAIN *chain) {
  DAW_DEVICE *voice = daw_chain_add(chain, "utrk.voice");
  voice->type = &TAKER;
  return voice;
}

#endif
