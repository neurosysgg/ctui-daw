#include "midisend.h"

#include <string.h>

#include "midi.h"
#include "model.h"

void daw_midisend_init(DAW_MIDISEND *m, uint32_t rate) {
  memset(m, 0, sizeof *m);
  m->rate = rate ? rate : 48000;
  m->voices = m->want_voices = 15;
  m->bend = m->want_bend = DAW_MPE_BEND;
  memset(m->sent, 0xff, sizeof m->sent);
}

void daw_midisend_channel(DAW_MIDISEND *m, float value) {
  const int c = (int)value - 1;
  m->channel = (uint8_t)(c < 0 ? 0 : c > 15 ? 15 : c);
}

void daw_midisend_late(DAW_MIDISEND *m, float ms) {
  const double f = (double)ms * m->rate / 1000.0;
  m->late = (int32_t)(f < 0 ? f - 0.5 : f + 0.5);
}

static uint8_t clamp_int(float v, int lo, int hi) {
  const int i = (int)(v + 0.5f);
  return (uint8_t)(i < lo ? lo : i > hi ? hi : i);
}

void daw_midisend_mpe(DAW_MIDISEND *m, int what, float value) {
  if (what == DAW_MIDISEND_ZONE) {
    m->want_mpe = clamp_int(value, DAW_MPE_OFF, DAW_MPE_UPPER);
  } else if (what == DAW_MIDISEND_VOICES) {
    m->want_voices = clamp_int(value, 1, 15);
  } else if (what == DAW_MIDISEND_BEND) {
    m->want_bend = clamp_int(value, 1, 96);
  }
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

/* --- MPE (m7 e5b) --------------------------------------------------------- */

static uint8_t master(const DAW_MIDISEND *m) {
  return m->mpe == DAW_MPE_UPPER ? 15 : 0;
}

/* the zone's k-th note channel (0-based) */
static uint8_t member(const DAW_MIDISEND *m, uint32_t k) {
  return (uint8_t)(m->mpe == DAW_MPE_UPPER ? 14 - k : 1 + k);
}

static void put_cc(DAW_MIDISEND *m, DAW_MIDI_OUT *out, uint32_t offset,
                   uint8_t ch, uint8_t cc, uint8_t v) {
  const DAW_MIDI_MSG msg = {3, {(uint8_t)(0xb0 | ch), cc, v}};
  put(m, out, offset, &msg, 1);
}

/* RPN n's data entry (its MSB, the LSB 0 where lsb) on ch, then the null
 * RPN */
static void put_rpn(DAW_MIDISEND *m, DAW_MIDI_OUT *out, uint32_t offset,
                    uint8_t ch, uint8_t n, uint8_t v, int lsb) {
  put_cc(m, out, offset, ch, 101, 0);
  put_cc(m, out, offset, ch, 100, n);
  put_cc(m, out, offset, ch, 6, v);
  if (lsb) {
    put_cc(m, out, offset, ch, 38, 0);
  }
  put_cc(m, out, offset, ch, 101, 127);
  put_cc(m, out, offset, ch, 100, 127);
}

/* expression d's value v on channel ch, unless it's what ch has */
static void put_expr(DAW_MIDISEND *m, DAW_MIDI_OUT *out, uint32_t offset,
                     uint8_t ch, int d, float v) {
  DAW_CTL_EVENT ev = {.kind = DAW_EV_CC, .number = 74, .value = v};
  if (d == DAW_EXPR_PITCH) {
    ev.kind = DAW_EV_BEND;
    ev.value = v / (float)m->bend;
    ev.value = ev.value < -1.0f ? -1.0f : ev.value > 1.0f ? 1.0f : ev.value;
  } else if (d == DAW_EXPR_PRESSURE) {
    ev.kind = DAW_EV_PRESSURE;
  }
  DAW_MIDI_MSG msg[DAW_MIDI_MSGS];
  if (daw_midi_ctl_bytes(&ev, ch, msg) != 1) {
    return;
  }
  const int16_t raw =
      (int16_t)(d == DAW_EXPR_PITCH      ? msg[0].b[1] | msg[0].b[2] << 7
                : d == DAW_EXPR_PRESSURE ? msg[0].b[1]
                                         : msg[0].b[2]);
  if (m->sent[ch][d] != raw) {
    m->sent[ch][d] = raw;
    put(m, out, offset, msg, 1);
  }
}

/* an off's note's index: its id's and pitch's (a chord's copies share
 * their source's id), else its id's, else -- id 0 -- the first of its
 * pitch; n_notes none */
static uint32_t mpe_find(const DAW_MIDISEND *m, uint32_t id, uint8_t pitch) {
  uint32_t by_id = m->n_notes;
  for (uint32_t k = 0; k < m->n_notes; k++) {
    if (m->note[k].id == id && m->note[k].pitch == pitch) {
      return k;
    }
    by_id = id && m->note[k].id == id && by_id == m->n_notes ? k : by_id;
  }
  return by_id;
}

/* the channel a new note goes on */
static uint8_t mpe_pick(const DAW_MIDISEND *m) {
  uint8_t best = member(m, 0);
  for (uint32_t k = 1; k < m->voices; k++) {
    const uint8_t ch = member(m, k);
    if (m->on[ch] < m->on[best] ||
        (m->on[ch] == m->on[best] && m->stamp[ch] < m->stamp[best])) {
      best = ch;
    }
  }
  return best;
}

static void mpe_off(DAW_MIDISEND *m, DAW_MIDI_OUT *out, uint32_t offset,
                    uint32_t k, float velocity) {
  const DAW_MIDISEND_NOTE n = m->note[k];
  m->note[k] = m->note[--m->n_notes];
  m->on[n.ch]--;
  m->stamp[n.ch] = ++m->clock;
  DAW_MIDI_MSG msg = {0};
  const DAW_NOTE_EVENT off = {0, n.pitch, velocity, 0};
  put(m, out, offset, &msg, daw_midi_note_bytes(&off, n.ch, &msg));
}

/* an on at offset: its channel, its starting values (the expressions with
 * its id among c[0..nc), the block's at this offset; at rest without),
 * then the on */
static void mpe_on(DAW_MIDISEND *m, DAW_MIDI_OUT *out, uint32_t offset,
                   const DAW_NOTE_EVENT *ev, const DAW_CTL_AT *c, uint32_t nc) {
  if (m->n_notes == DAW_MIDISEND_NOTES) {
    return;
  }
  const uint8_t ch = mpe_pick(m);
  m->note[m->n_notes++] = (DAW_MIDISEND_NOTE){ev->id, ev->pitch, ch};
  m->on[ch]++;
  m->stamp[ch] = ++m->clock;
  float v[3] = {0.0f, 0.0f, 0.0f};
  for (uint32_t i = 0; ev->id && i < nc; i++) {
    if (c[i].ev.kind == DAW_EV_EXPR && c[i].ev.id == ev->id &&
        c[i].ev.number < 3) {
      v[c[i].ev.number] = c[i].ev.value;
    }
  }
  for (int d = 0; d < 3; d++) {
    put_expr(m, out, offset, ch, d, v[d]);
  }
  DAW_MIDI_MSG msg = {0};
  put(m, out, offset, &msg, daw_midi_note_bytes(ev, ch, &msg));
}

/* every note it holds off (on their channels) */
static void all_off(DAW_MIDISEND *m, DAW_MIDI_OUT *out, uint32_t offset) {
  for (int p = 0; p < 128; p++) {
    for (; m->held[p]; m->held[p]--) {
      DAW_MIDI_MSG msg = {0};
      const DAW_NOTE_EVENT off = {0, (uint8_t)p, 0.0f, 0};
      daw_midi_note_bytes(&off, m->channel, &msg);
      put(m, out, offset, &msg, 1);
    }
  }
  while (m->n_notes) {
    mpe_off(m, out, offset, 0, 0.0f);
  }
}

/* the zone as set, if that's not what's out: what it holds ended, the
 * old zone said off, the new one's configuration */
static void mpe_apply(DAW_MIDISEND *m, DAW_MIDI_OUT *out, uint32_t offset) {
  if (m->want_mpe == m->mpe && m->want_voices == m->voices &&
      m->want_bend == m->bend && (m->told || m->mpe == DAW_MPE_OFF)) {
    return;
  }
  all_off(m, out, offset);
  if (m->mpe != DAW_MPE_OFF && m->told && m->want_mpe != m->mpe) {
    put_rpn(m, out, offset, master(m), 6, 0, 0);
  }
  m->mpe = m->want_mpe;
  m->voices = m->want_voices;
  m->bend = m->want_bend;
  m->told = m->mpe != DAW_MPE_OFF;
  memset(m->sent, 0xff, sizeof m->sent);
  if (m->told) {
    put_rpn(m, out, offset, master(m), 6, m->voices, 0);
    put_rpn(m, out, offset, member(m, 0), 0, m->bend, 1);
  }
}

static void note(DAW_MIDISEND *m, DAW_MIDI_OUT *out, uint32_t offset,
                 const DAW_NOTE_EVENT *ev) {
  if (ev->on == DAW_NOTE_CHOKE) {
    all_off(m, out, offset);
    return;
  }
  if (ev->pitch > 127) {
    return;
  }
  if (m->mpe != DAW_MPE_OFF && !ev->on) {
    const uint32_t k = mpe_find(m, ev->id, ev->pitch);
    if (k < m->n_notes) {
      mpe_off(m, out, offset, k, ev->velocity);
    }
    return;
  }
  if (!ev->on && !m->held[ev->pitch]) {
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
  mpe_apply(m, out, 0);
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
      if (m->channel != was && m->mpe == DAW_MPE_OFF) {
        const uint8_t now = m->channel;
        m->channel = was;
        all_off(m, out, at);
        m->channel = now;
      }
    }
    mpe_apply(m, out, at);
    const uint32_t c0 = ic;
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
      if (c->kind == DAW_EV_EXPR) {
        continue; /* after the ons, below: MPE's alone */
      }
      DAW_MIDI_MSG msg[DAW_MIDI_MSGS] = {{0}};
      put(m, out, at, msg,
          daw_midi_ctl_bytes(c, m->mpe ? master(m) : m->channel, msg));
    }
    const uint32_t first = in;
    for (; in < p->n_notes && p->notes[in].offset == at; in++) {
      if (p->notes[in].ev.on != 1) {
        note(m, out, at, &p->notes[in].ev);
      }
    }
    for (uint32_t k = first; k < in; k++) {
      if (p->notes[k].ev.on != 1) {
        continue;
      }
      if (m->mpe != DAW_MPE_OFF) {
        mpe_on(m, out, at, &p->notes[k].ev, p->ctls + c0, ic - c0);
      } else {
        note(m, out, at, &p->notes[k].ev);
      }
    }
    /* the expressions, onto every note of their id (a chord's copies) */
    for (uint32_t k = c0; m->mpe != DAW_MPE_OFF && k < ic; k++) {
      const DAW_CTL_EVENT *c = &p->ctls[k].ev;
      for (uint32_t j = 0;
           c->kind == DAW_EV_EXPR && c->id && c->number < 3 && j < m->n_notes;
           j++) {
        if (m->note[j].id == c->id) {
          put_expr(m, out, at, m->note[j].ch, c->number, c->value);
        }
      }
    }
    for (uint32_t k = first; notes_out && k < in; k++) {
      daw_notes_put(notes_out, at, p->notes[k].ev);
    }
  }
}
