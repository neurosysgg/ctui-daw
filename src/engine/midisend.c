#include "midisend.h"

#include <string.h>

#include "midi.h"
#include "model.h"

void daw_midisend_init(DAW_MIDISEND *sender, uint32_t rate) {
  memset(sender, 0, sizeof *sender);
  sender->rate = rate ? rate : 48000;
  sender->voices = sender->want_voices = 15;
  sender->bend = sender->want_bend = DAW_MPE_BEND;
  memset(sender->sent, 0xff, sizeof sender->sent);
}

void daw_midisend_channel(DAW_MIDISEND *sender, float value) {
  const int c = (int)value - 1;
  sender->channel = (uint8_t)(c < 0 ? 0 : c > 15 ? 15 : c);
}

void daw_midisend_late(DAW_MIDISEND *sender, float ms) {
  const double f = (double)ms * sender->rate / 1000.0;
  sender->late = (int32_t)(f < 0 ? f - 0.5 : f + 0.5);
}

static uint8_t clamp_int(float value, int lo, int hi) {
  const int i = (int)(value + 0.5f);
  return (uint8_t)(i < lo ? lo : i > hi ? hi : i);
}

void daw_midisend_mpe(DAW_MIDISEND *sender, int what, float value) {
  if (what == DAW_MIDISEND_ZONE) {
    sender->want_mpe = clamp_int(value, DAW_MPE_OFF, DAW_MPE_UPPER);
  }

  else if (what == DAW_MIDISEND_VOICES) {
    sender->want_voices = clamp_int(value, 1, 15);
  }

  else if (what == DAW_MIDISEND_BEND) {
    sender->want_bend = clamp_int(value, 1, 96);
  }
}

static void put(DAW_MIDISEND *sender, DAW_MIDI_OUT *out, uint32_t offset,
                const DAW_MIDI_MSG *msg, size_t count) {
  for (size_t i = 0; out && i < count; i++) {
    if (out->n == out->cap) {
      out->dropped++;
      continue;
    }

    out->at[out->n++] =
        (DAW_MIDI_OUT_AT){offset,     sender->late,
                          msg[i].len, {msg[i].b[0], msg[i].b[1], msg[i].b[2]},
                          0,          NULL};
  }
}

/* --- MPE (m7 e5b) --------------------------------------------------------- */

static uint8_t master(const DAW_MIDISEND *sender) {
  return sender->mpe == DAW_MPE_UPPER ? 15 : 0;
}

/* the zone's k-th note channel (0-based) */
static uint8_t member(const DAW_MIDISEND *sender, uint32_t idx) {
  return (uint8_t)(sender->mpe == DAW_MPE_UPPER ? 14 - idx : 1 + idx);
}

static void put_cc(DAW_MIDISEND *sender, DAW_MIDI_OUT *out, uint32_t offset,
                   uint8_t ch, uint8_t cc, uint8_t value) {
  const DAW_MIDI_MSG msg = {3, {(uint8_t)(0xb0 | ch), cc, value}};
  put(sender, out, offset, &msg, 1);
}

/* RPN `count`'s data entry (its MSB, the LSB 0 where lsb) on ch, then the null
 * RPN */
static void put_rpn(DAW_MIDISEND *sender, DAW_MIDI_OUT *out, uint32_t offset,
                    uint8_t ch, uint8_t count, uint8_t value, int lsb) {
  put_cc(sender, out, offset, ch, 101, 0);
  put_cc(sender, out, offset, ch, 100, count);
  put_cc(sender, out, offset, ch, 6, value);

  if (lsb) {
    put_cc(sender, out, offset, ch, 38, 0);
  }

  put_cc(sender, out, offset, ch, 101, 127);
  put_cc(sender, out, offset, ch, 100, 127);
}

/* expression `dim`'s `value` on channel ch, unless it's what ch has */
static void put_expr(DAW_MIDISEND *sender, DAW_MIDI_OUT *out, uint32_t offset,
                     uint8_t ch, int dim, float value) {
  DAW_CTL_EVENT event = {.kind = DAW_EV_CC, .number = 74, .value = value};
  if (dim == DAW_EXPR_PITCH) {
    event.kind = DAW_EV_BEND;
    event.value = value / (float)sender->bend;
    event.value = event.value < -1.0f  ? -1.0f
                  : event.value > 1.0f ? 1.0f
                                       : event.value;
  }

  else if (dim == DAW_EXPR_PRESSURE) {
    event.kind = DAW_EV_PRESSURE;
  }

  DAW_MIDI_MSG msgs[DAW_MIDI_MSGS];
  if (daw_midi_ctl_bytes(&event, ch, msgs) != 1) {
    return;
  }

  const int16_t raw =
      (int16_t)(dim == DAW_EXPR_PITCH      ? msgs[0].b[1] | msgs[0].b[2] << 7
                : dim == DAW_EXPR_PRESSURE ? msgs[0].b[1]
                                           : msgs[0].b[2]);
  if (sender->sent[ch][dim] != raw) {
    sender->sent[ch][dim] = raw;
    put(sender, out, offset, msgs, 1);
  }
}

/* an off's note's index: its id's and pitch's (a chord's copies share
 * their source's id), else its id's, else -- id 0 -- the first of its
 * pitch; n_notes none */
static uint32_t mpe_find(const DAW_MIDISEND *sender, uint32_t id,
                         uint8_t pitch) {
  uint32_t by_id = sender->n_notes;
  for (uint32_t k = 0; k < sender->n_notes; k++) {
    if (sender->note[k].id == id && sender->note[k].pitch == pitch) {
      return k;
    }

    by_id =
        id && sender->note[k].id == id && by_id == sender->n_notes ? k : by_id;
  }

  return by_id;
}

/* the channel a new note goes on */
static uint8_t mpe_pick(const DAW_MIDISEND *sender) {
  uint8_t best = member(sender, 0);
  for (uint32_t k = 1; k < sender->voices; k++) {
    const uint8_t ch = member(sender, k);
    if (sender->on[ch] < sender->on[best] ||
        (sender->on[ch] == sender->on[best] &&
         sender->stamp[ch] < sender->stamp[best])) {
      best = ch;
    }
  }

  return best;
}

static void mpe_off(DAW_MIDISEND *sender, DAW_MIDI_OUT *out, uint32_t offset,
                    uint32_t idx, float velocity) {
  const DAW_MIDISEND_NOTE note = sender->note[idx];
  sender->note[idx] = sender->note[--sender->n_notes];
  sender->on[note.ch]--;
  sender->stamp[note.ch] = ++sender->clock;
  DAW_MIDI_MSG msg = {0};
  const DAW_NOTE_EVENT off = {0, note.pitch, velocity, 0};

  put(sender, out, offset, &msg, daw_midi_note_bytes(&off, note.ch, &msg));
}

/* an on at offset: its channel, its starting values (the expressions with
 * its id among ctl_at[0..nc), the block's at this offset; at rest without),
 * then the on */
static void mpe_on(DAW_MIDISEND *sender, DAW_MIDI_OUT *out, uint32_t offset,
                   const DAW_NOTE_EVENT *event, const DAW_CTL_AT *ctl_at,
                   uint32_t nc) {
  if (sender->n_notes == DAW_MIDISEND_NOTES) {
    return;
  }

  const uint8_t ch = mpe_pick(sender);
  sender->note[sender->n_notes++] =
      (DAW_MIDISEND_NOTE){event->id, event->pitch, ch};
  sender->on[ch]++;
  sender->stamp[ch] = ++sender->clock;
  float values[3] = {0.0f, 0.0f, 0.0f};

  for (uint32_t i = 0; event->id && i < nc; i++) {
    if (ctl_at[i].ev.kind == DAW_EV_EXPR && ctl_at[i].ev.id == event->id &&
        ctl_at[i].ev.number < 3) {
      values[ctl_at[i].ev.number] = ctl_at[i].ev.value;
    }
  }

  for (int dim = 0; dim < 3; dim++) {
    put_expr(sender, out, offset, ch, dim, values[dim]);
  }

  DAW_MIDI_MSG msg = {0};
  put(sender, out, offset, &msg, daw_midi_note_bytes(event, ch, &msg));
}

/* every note it holds off (on their channels) */
static void all_off(DAW_MIDISEND *sender, DAW_MIDI_OUT *out, uint32_t offset) {
  for (int p = 0; p < 128; p++) {
    for (; sender->held[p]; sender->held[p]--) {
      DAW_MIDI_MSG msg = {0};
      const DAW_NOTE_EVENT off = {0, (uint8_t)p, 0.0f, 0};

      daw_midi_note_bytes(&off, sender->channel, &msg);
      put(sender, out, offset, &msg, 1);
    }
  }

  while (sender->n_notes) {
    mpe_off(sender, out, offset, 0, 0.0f);
  }
}

/* the zone as set, if that's not what's out: what it holds ended, the
 * old zone said off, the new one's configuration */
static void mpe_apply(DAW_MIDISEND *sender, DAW_MIDI_OUT *out,
                      uint32_t offset) {
  if (sender->want_mpe == sender->mpe &&
      sender->want_voices == sender->voices &&
      sender->want_bend == sender->bend &&
      (sender->told || sender->mpe == DAW_MPE_OFF)) {
    return;
  }

  all_off(sender, out, offset);
  if (sender->mpe != DAW_MPE_OFF && sender->told &&
      sender->want_mpe != sender->mpe) {
    put_rpn(sender, out, offset, master(sender), 6, 0, 0);
  }

  sender->mpe = sender->want_mpe;
  sender->voices = sender->want_voices;
  sender->bend = sender->want_bend;
  sender->told = sender->mpe != DAW_MPE_OFF;
  memset(sender->sent, 0xff, sizeof sender->sent);

  if (sender->told) {
    put_rpn(sender, out, offset, master(sender), 6, sender->voices, 0);
    put_rpn(sender, out, offset, member(sender, 0), 0, sender->bend, 1);
  }
}

static void note(DAW_MIDISEND *sender, DAW_MIDI_OUT *out, uint32_t offset,
                 const DAW_NOTE_EVENT *event) {
  if (event->on == DAW_NOTE_CHOKE) {
    all_off(sender, out, offset);
    return;
  }

  if (event->pitch > 127) {
    return;
  }

  if (sender->mpe != DAW_MPE_OFF && !event->on) {
    const uint32_t at = mpe_find(sender, event->id, event->pitch);
    if (at < sender->n_notes) {
      mpe_off(sender, out, offset, at, event->velocity);
    }

    return;
  }

  if (!event->on && !sender->held[event->pitch]) {
    return; /* an off for a note it never sent (held from before it was
             * put in): the hardware never heard its on */
  }

  if (event->on) {
    sender->held[event->pitch] += sender->held[event->pitch] < UINT8_MAX;
  }

  else {
    sender->held[event->pitch]--;
  }

  DAW_MIDI_MSG msg = {0};
  put(sender, out, offset, &msg,
      daw_midi_note_bytes(event, sender->channel, &msg));
}

void daw_midisend_block(DAW_MIDISEND *sender, const DAW_PROCESS *proc,
                        uint32_t channel, void (*set)(void *, uint32_t, float),
                        void *state, DAW_NOTES *notes_out) {
  DAW_MIDI_OUT *out = proc->midi_out;
  mpe_apply(sender, out, 0);
  uint32_t ip = 0;
  uint32_t ic = 0;
  uint32_t in = 0;

  while (ip < proc->n_params || ic < proc->n_ctls || in < proc->n_notes) {
    uint32_t at = UINT32_MAX;
    at = ip < proc->n_params && proc->params[ip].offset < at
             ? proc->params[ip].offset
             : at;
    at = ic < proc->n_ctls && proc->ctls[ic].offset < at ? proc->ctls[ic].offset
                                                         : at;
    at = in < proc->n_notes && proc->notes[in].offset < at
             ? proc->notes[in].offset
             : at;

    for (; ip < proc->n_params && proc->params[ip].offset == at; ip++) {
      if (proc->params[ip].index != channel) {
        set(state, proc->params[ip].index, proc->params[ip].value);
        continue;
      }

      const uint8_t was = sender->channel;
      daw_midisend_channel(sender, proc->params[ip].value);

      if (sender->channel != was && sender->mpe == DAW_MPE_OFF) {
        const uint8_t now = sender->channel;
        sender->channel = was;
        all_off(sender, out, at);
        sender->channel = now;
      }
    }

    mpe_apply(sender, out, at);
    const uint32_t col0 = ic;

    for (; ic < proc->n_ctls && proc->ctls[ic].offset == at; ic++) {
      const DAW_CTL_EVENT *event = &proc->ctls[ic].ev;
      if (event->kind == DAW_EV_SYSEX) {
        /* m5: as it came, on no channel */
        if (out && event->data && daw_midi_sysex_ok(event->data, event->len)) {
          if (out->n == out->cap) {
            out->dropped++;
          }

          else {
            out->at[out->n++] = (DAW_MIDI_OUT_AT){
                at, sender->late, 0, {0}, event->len, event->data};
          }
        }

        continue;
      }

      if (event->kind == DAW_EV_EXPR) {
        continue; /* after the ons, below: MPE's alone */
      }

      DAW_MIDI_MSG msgs[DAW_MIDI_MSGS] = {{0}};
      put(sender, out, at, msgs,
          daw_midi_ctl_bytes(
              event, sender->mpe ? master(sender) : sender->channel, msgs));
    }

    const uint32_t first = in;
    for (; in < proc->n_notes && proc->notes[in].offset == at; in++) {
      if (proc->notes[in].ev.on != 1) {
        note(sender, out, at, &proc->notes[in].ev);
      }
    }

    for (uint32_t k = first; k < in; k++) {
      if (proc->notes[k].ev.on != 1) {
        continue;
      }

      if (sender->mpe != DAW_MPE_OFF) {
        mpe_on(sender, out, at, &proc->notes[k].ev, proc->ctls + col0,
               ic - col0);
      }

      else {
        note(sender, out, at, &proc->notes[k].ev);
      }
    }

    /* the expressions, onto every note of their id (a chord's copies) */
    for (uint32_t k = col0; sender->mpe != DAW_MPE_OFF && k < ic; k++) {
      const DAW_CTL_EVENT *event = &proc->ctls[k].ev;
      for (uint32_t j = 0; event->kind == DAW_EV_EXPR && event->id &&
                           event->number < 3 && j < sender->n_notes;
           j++) {
        if (sender->note[j].id == event->id) {
          put_expr(sender, out, at, sender->note[j].ch, event->number,
                   event->value);
        }
      }
    }

    for (uint32_t k = first; notes_out && k < in; k++) {
      daw_notes_put(notes_out, at, proc->notes[k].ev);
    }
  }
}
