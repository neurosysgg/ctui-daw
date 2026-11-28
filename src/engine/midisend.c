#include "midisend.h"

#include <string.h>

#include "midi.h"

void daw_midisend_init(DAW_MIDISEND *m, uint32_t rate) {
  memset(m, 0, sizeof *m);
  m->rate = rate ? rate : 48000;
}

void daw_midisend_channel(DAW_MIDISEND *m, float value) {
  const int c = (int)value - 1;
  m->channel = (uint8_t)(c < 0 ? 0 : c > 15 ? 15 : c);
}

void daw_midisend_late(DAW_MIDISEND *m, float ms) {
  const double f = (double)ms * m->rate / 1000.0;
  m->late = (int32_t)(f < 0 ? f - 0.5 : f + 0.5);
}

static void put(DAW_MIDISEND *m, DAW_MIDI_OUT *out, uint32_t offset,
                const DAW_MIDI_MSG *msg, size_t n) {
  for (size_t i = 0; out && i < n; i++) {
    if (out->n == out->cap) {
      out->dropped++;
      continue;
    }
    out->at[out->n++] = (DAW_MIDI_OUT_AT){
        offset, m->late, msg[i].len, {msg[i].b[0], msg[i].b[1], msg[i].b[2]},
        0,      NULL};
  }
}

/* every note it holds off, on its channel */
static void all_off(DAW_MIDISEND *m, DAW_MIDI_OUT *out, uint32_t offset) {
  for (int p = 0; p < 128; p++) {
    for (; m->held[p]; m->held[p]--) {
      DAW_MIDI_MSG msg = {0};
      const DAW_NOTE_EVENT off = {0, (uint8_t)p, 0.0f, 0};
      daw_midi_note_bytes(&off, m->channel, &msg);
      put(m, out, offset, &msg, 1);
    }
  }
}

static void note(DAW_MIDISEND *m, DAW_MIDI_OUT *out, uint32_t offset,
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

void daw_midisend_block(DAW_MIDISEND *m, const DAW_PROCESS *p, uint32_t channel,
                        void (*set)(void *, uint32_t, float), void *st,
                        DAW_NOTES *notes_out) {
  DAW_MIDI_OUT *out = p->midi_out;
  uint32_t ip = 0, ic = 0, in = 0;
  while (ip < p->n_params || ic < p->n_ctls || in < p->n_notes) {
    uint32_t at = UINT32_MAX;
    at = ip < p->n_params && p->params[ip].offset < at ? p->params[ip].offset
                                                       : at;
    at = ic < p->n_ctls && p->ctls[ic].offset < at ? p->ctls[ic].offset : at;
    at = in < p->n_notes && p->notes[in].offset < at ? p->notes[in].offset : at;
    for (; ip < p->n_params && p->params[ip].offset == at; ip++) {
      if (p->params[ip].index != channel) {
        set(st, p->params[ip].index, p->params[ip].value);
        continue;
      }
      const uint8_t was = m->channel;
      daw_midisend_channel(m, p->params[ip].value);
      if (m->channel != was) {
        const uint8_t now = m->channel;
        m->channel = was;
        all_off(m, out, at);
        m->channel = now;
      }
    }
    for (; ic < p->n_ctls && p->ctls[ic].offset == at; ic++) {
      const DAW_CTL_EVENT *c = &p->ctls[ic].ev;
      if (c->kind == DAW_EV_SYSEX) { /* m5: as it came, on no channel */
        if (out && c->data && daw_midi_sysex_ok(c->data, c->len)) {
          if (out->n == out->cap) {
            out->dropped++;
          } else {
            out->at[out->n++] =
                (DAW_MIDI_OUT_AT){at, m->late, 0, {0}, c->len, c->data};
          }
        }
        continue;
      }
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
    for (uint32_t k = first; notes_out && k < in; k++) {
      daw_notes_put(notes_out, at, p->notes[k].ev);
    }
  }
}
