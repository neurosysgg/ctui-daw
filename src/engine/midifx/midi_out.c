#include "midifx.h"

#include "engine/midisend.h"

/* daw.midi_out (m4a): the notes and controllers it gets out to its port
 * (midisend.h's way), the notes passed on as they came; its delay a trim
 * on top of what the engine holds it back by. */

enum { MO_CHANNEL, MO_DELAY, MO_PARAMS };

static const DAW_PARAM_INFO MO_INFO[MO_PARAMS] = {
    {1, "channel", "", 1, 16, 1, DAW_SCALE_INT, NULL, 0, 0, "chan"},
    {2, "delay", "ms", -100, 100, 0, DAW_SCALE_LINEAR, NULL, 0, 0, NULL},
};

static size_t mo_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(DAW_MIDISEND);
}

static void mo_set(void *st, uint32_t index, float value) {
  DAW_MIDISEND *m = st;
  if (index == MO_CHANNEL) {
    daw_midisend_channel(m, value);
  } else if (index == MO_DELAY) {
    daw_midisend_late(m, value);
  }
}

static void mo_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  daw_midisend_init(st, s->rate);
}

static void mo_process(void *st, const DAW_PROCESS *p) {
  daw_midisend_block(st, p, MO_CHANNEL, mo_set, st, p->notes_out);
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
