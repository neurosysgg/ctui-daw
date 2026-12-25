#include "midifx.h"

#include "engine/midisend.h"

/* daw.midi_out (m4a): the notes and controllers it gets out to its port
 * (midisend.h's way), the notes passed on as they came; its delay a trim
 * on top of what the engine holds it back by. MPE (m7 e5b): a zone, its
 * note channels and their bend range -- the channel then not looked at. */

enum { MO_CHANNEL, MO_DELAY, MO_MPE, MO_VOICES, MO_BEND, MO_PARAMS };

static const char *const MPE_ZONES[] = {"off", "lower", "upper"};

static const DAW_PARAM_INFO MO_INFO[MO_PARAMS] = {
    {1, "channel", "", 1, 16, 1, DAW_SCALE_INT, NULL, 0, 0, "chan"},
    {2, "delay", "ms", -100, 100, 0, DAW_SCALE_LINEAR, NULL, 0, 0, NULL},
    {3, "mpe", "", 0, 2, 0, DAW_SCALE_LIST, MPE_ZONES, 0, 0, NULL},
    {4, "voices", "", 1, 15, 15, DAW_SCALE_INT, NULL, 0, 0, NULL},
    {5, "bend range", "st", 1, 96, 48, DAW_SCALE_INT, NULL, 0, 0, "bend"},
};

static size_t mo_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(DAW_MIDISEND);
}

static void mo_set(void *state, uint32_t index, float value) {
  DAW_MIDISEND *sender = state;
  if (index == MO_CHANNEL) {
    daw_midisend_channel(sender, value);
  }

  else if (index == MO_DELAY) {
    daw_midisend_late(sender, value);
  }

  else if (index == MO_MPE) {
    daw_midisend_mpe(sender, DAW_MIDISEND_ZONE, value);
  }

  else if (index == MO_VOICES) {
    daw_midisend_mpe(sender, DAW_MIDISEND_VOICES, value);
  }

  else if (index == MO_BEND) {
    daw_midisend_mpe(sender, DAW_MIDISEND_BEND, value);
  }
}

static void mo_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  daw_midisend_init(state, setup->rate);
}

static void mo_process(void *state, const DAW_PROCESS *proc) {
  daw_midisend_block(state, proc, MO_CHANNEL, mo_set, state, proc->notes_out);
}

const DAW_DEVICE_TYPE daw_midi_out_type = {
    .id = "daw.midi_out",
    .name = "MIDI Out",
    .role = DAW_ROLE_MIDI,
    .n_params = MO_PARAMS,
    .params = MO_INFO,
    .size = mo_size,
    .init = mo_init,
    .set_param = mo_set,
    .process = mo_process,
    .sends_midi = 1,
};
