#include "engine_internal.h"

/* --- MIDI going out (m4a) --------------------------------------------------
 * The live plan's MIDI Outs send at their frames in its processes; what
 * they send waits here on the output's clock (the frames the engine has
 * processed) until its frame: the song's latency later (its audio is
 * held back that much to the master) and the graph's output latency
 * (from the node to the speaker), plus each message's own trim -- so the
 * hardware sounds with what's heard. A note's off never goes before its
 * on (a latency or a trim moved while it's held), and what a slot's
 * hardware sounds is kept, by device: a MIDI Out gone from the song (or
 * sending elsewhere) has its notes ended at the switch. */

static int note_on(const uint8_t *b, uint8_t len) {
  return len == 3 && (b[0] & 0xf0) == 0x90 && b[2];
}

static int note_off(const uint8_t *b, uint8_t len) {
  return len == 3 &&
         ((b[0] & 0xf0) == 0x80 || ((b[0] & 0xf0) == 0x90 && !b[2]));
}

/* m into the queue after everything due at or before it */
static void push(DAW_ENGINE *e, MOUT m) {
  if (m.slot >= DAW_ENGINE_MIDI_OUTS) {
    return;
  }
  MOUT_HELD *h = &e->held_out[m.slot][m.b[0] & 0x0f][m.b[1] & 0x7f];
  if (note_off(m.b, m.len)) {
    m.due = m.due > h->due ? m.due : h->due;
  }
  if (e->n_mq == MOUT_QUEUE) {
    e->mout_dropped++;
    return;
  }
  if (note_on(m.b, m.len)) {
    *h = (MOUT_HELD){m.device ? m.device : UINT32_MAX, m.due};
  } else if (note_off(m.b, m.len)) {
    h->device = 0;
  }
  uint32_t k = e->n_mq++;
  while (k > 0 && e->mq[k - 1].due > m.due) {
    e->mq[k] = e->mq[k - 1];
    k--;
  }
  e->mq[k] = m;
}

void daw_engine_mout_take(DAW_ENGINE *e, const DAW_PLAN *pl, uint64_t at) {
  size_t n;
  const DAW_PLAN_MIDI *m = daw_plan_midi_out(pl, &n);
  const int64_t base =
      daw_plan_latency(pl) +
      atomic_load_explicit(&e->mout_delay, memory_order_relaxed);
  for (size_t i = 0; i < n; i++) {
    const int64_t d = base + m[i].at.late;
    MOUT q = {at + m[i].at.offset + (uint64_t)(d > 0 ? d : 0),
              m[i].device,
              (uint8_t)m[i].slot,
              m[i].at.len,
              {0}};
    memcpy(q.b, m[i].at.b, sizeof q.b);
    push(e, q);
  }
}

void daw_engine_mout_switch(DAW_ENGINE *e, const DAW_PLAN *pl) {
  for (uint8_t s = 0; s < DAW_ENGINE_MIDI_OUTS; s++) {
    for (uint8_t c = 0; c < 16; c++) {
      for (uint8_t p = 0; p < 128; p++) {
        const MOUT_HELD *h = &e->held_out[s][c][p];
        if (h->device && !daw_plan_sends(pl, h->device, s)) {
          push(e, (MOUT){e->clock, 0, s, 3, {(uint8_t)(0x80 | c), p, 64}});
        }
      }
    }
  }
}

size_t daw_engine_midi_out(DAW_ENGINE *e, DAW_ENGINE_MIDI_OUT *out,
                           size_t max) {
  size_t n = 0;
  while (n < e->n_mq && n < max && e->mq[n].due < e->clock) {
    const MOUT *m = &e->mq[n];
    out[n] = (DAW_ENGINE_MIDI_OUT){
        m->due > e->cycle_from ? (uint32_t)(m->due - e->cycle_from) : 0,
        m->slot,
        m->len,
        {m->b[0], m->b[1], m->b[2]}};
    n++;
  }
  memmove(e->mq, e->mq + n, (e->n_mq - n) * sizeof(MOUT));
  e->n_mq -= (uint32_t)n;
  return n;
}

void daw_engine_midi_delay(DAW_ENGINE *e, uint32_t frames) {
  atomic_store_explicit(&e->mout_delay, frames, memory_order_relaxed);
}
