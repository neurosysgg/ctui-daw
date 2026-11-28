#include "midifx.h"

#include <string.h>

#include "engine/midi.h"

/* daw.midi_out (m4a): the notes and controllers it gets out to its port
 * (the device's, DAW_DEVICE.port) as MIDI 1.0 on its channel, the notes
 * passed on as they came. At one offset: its parameters' changes, then
 * the controllers, then the offs, then the ons -- a note that only
 * touches the next ends before it starts; one that overlaps it (a TD-3's
 * slide) ends after, as it came. It keeps what it holds sounding, so a
 * channel moved ends those notes on the old one, and a choke (a stop's
 * panic) ends them all. */

enum { MO_CHANNEL, MO_DELAY, MO_PARAMS };

static const DAW_PARAM_INFO MO_INFO[MO_PARAMS] = {
    {1, "channel", "", 1, 16, 1, DAW_SCALE_INT, NULL, 0, 0, "chan"},
    {2, "delay", "ms", -100, 100, 0, DAW_SCALE_LINEAR, NULL, 0, 0, NULL},
};

typedef struct {
  uint32_t rate;
  uint8_t channel; /* 0-15 */
  int32_t late;    /* frames */
  uint8_t held[128];
} MO;

static size_t mo_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(MO);
}

static void mo_set(void *st, uint32_t index, float value) {
  MO *m = st;
  if (index == MO_CHANNEL) {
    const int c = (int)value - 1;
    m->channel = (uint8_t)(c < 0 ? 0 : c > 15 ? 15 : c);
  } else if (index == MO_DELAY) {
    const double f = (double)value * m->rate / 1000.0;
    m->late = (int32_t)(f < 0 ? f - 0.5 : f + 0.5);
  }
}

static void mo_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  MO *m = st;
  m->rate = s->rate ? s->rate : 48000;
}

static void put(MO *m, DAW_MIDI_OUT *out, uint32_t offset,
                const DAW_MIDI_MSG *msg, size_t n) {
  for (size_t i = 0; out && i < n; i++) {
    if (out->n == out->cap) {
      out->dropped++;
      continue;
    }
    DAW_MIDI_OUT_AT *a = &out->at[out->n++];
    a->offset = offset;
    a->late = m->late;
    a->len = msg[i].len;
    memcpy(a->b, msg[i].b, sizeof a->b);
  }
}

/* every note it holds off, on its channel */
static void all_off(MO *m, DAW_MIDI_OUT *out, uint32_t offset) {
  for (int p = 0; p < 128; p++) {
    for (; m->held[p]; m->held[p]--) {
      DAW_MIDI_MSG msg = {0};
      const DAW_NOTE_EVENT off = {0, (uint8_t)p, 0.0f, 0};
      daw_midi_note_bytes(&off, m->channel, &msg);
      put(m, out, offset, &msg, 1);
    }
  }
}

static void note(MO *m, DAW_MIDI_OUT *out, uint32_t offset,
                 const DAW_NOTE_EVENT *ev) {
  if (ev->on == DAW_NOTE_CHOKE) {
    all_off(m, out, offset);
    return;
  }
  if (ev->pitch > 127 || (!ev->on && !m->held[ev->pitch])) {
    return; /* an off for a note it never sent (held from before it was
             * put in): the hardware never heard its on */
  }
  if (ev->on) {
    m->held[ev->pitch] += m->held[ev->pitch] < UINT8_MAX;
  } else {
    m->held[ev->pitch]--;
  }
  DAW_MIDI_MSG msg = {0};
  put(m, out, offset, &msg, daw_midi_note_bytes(ev, m->channel, &msg));
}

static void mo_process(void *st, const DAW_PROCESS *p) {
  MO *m = st;
  DAW_MIDI_OUT *out = p->midi_out;
  uint32_t ip = 0, ic = 0, in = 0;
  while (ip < p->n_params || ic < p->n_ctls || in < p->n_notes) {
    uint32_t at = UINT32_MAX;
    at = ip < p->n_params && p->params[ip].offset < at ? p->params[ip].offset
                                                       : at;
    at = ic < p->n_ctls && p->ctls[ic].offset < at ? p->ctls[ic].offset : at;
    at = in < p->n_notes && p->notes[in].offset < at ? p->notes[in].offset : at;
    for (; ip < p->n_params && p->params[ip].offset == at; ip++) {
      const uint8_t was = m->channel;
      mo_set(m, p->params[ip].index, p->params[ip].value);
      if (m->channel != was) {
        const uint8_t now = m->channel;
        m->channel = was;
        all_off(m, out, at);
        m->channel = now;
      }
    }
    for (; ic < p->n_ctls && p->ctls[ic].offset == at; ic++) {
      DAW_MIDI_MSG msg[DAW_MIDI_MSGS] = {{0}};
      put(m, out, at, msg,
          daw_midi_ctl_bytes(&p->ctls[ic].ev, m->channel, msg));
    }
    const uint32_t first = in;
    for (; in < p->n_notes && p->notes[in].offset == at; in++) {
      if (p->notes[in].ev.on != 1) {
        note(m, out, at, &p->notes[in].ev);
      }
    }
    for (uint32_t k = first; k < in; k++) {
      if (p->notes[k].ev.on == 1) {
        note(m, out, at, &p->notes[k].ev);
      }
    }
    /* passed on as they came */
    for (uint32_t k = first; p->notes_out && k < in; k++) {
      daw_notes_put(p->notes_out, at, p->notes[k].ev);
    }
  }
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
