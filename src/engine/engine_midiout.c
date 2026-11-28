#include "engine_internal.h"

/* --- MIDI going out (m4a) --------------------------------------------------
 * The live plan's MIDI Outs send at their frames in its processes; what
 * they send waits here on the output's clock (the frames the engine has
 * processed) until its frame: the song's latency later (its audio is
 * held back that much to the master) and the graph's output latency
 * (from the node to the speaker), plus each message's own trim -- so the
 * hardware sounds with what's heard. An External Instrument's (m4c) go
 * at once: the synth's audio coming back is what the plan waits for. A note's
 * off never goes before its on (a latency or a trim moved while it's held), and
 * what a slot's hardware sounds is kept, by device: a MIDI Out gone from the
 * song (or sending elsewhere) has its notes ended at the switch. */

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

/* what everything sent is held back by: the song's latency and the
 * graph's */
static int64_t held_back(DAW_ENGINE *e, const DAW_PLAN *pl) {
  return daw_plan_latency(pl) +
         atomic_load_explicit(&e->mout_delay, memory_order_relaxed);
}

void daw_engine_mout_take(DAW_ENGINE *e, const DAW_PLAN *pl, uint64_t at) {
  size_t n;
  const DAW_PLAN_MIDI *m = daw_plan_midi_out(pl, &n);
  const int64_t base = held_back(e, pl);
  for (size_t i = 0; i < n; i++) {
    /* an instrument's (m4c) at once: what comes back is its latency */
    const int64_t d = (m[i].direct ? 0 : base) + m[i].at.late;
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

/* --- the clock (m4b) ------------------------------------------------------
 * 24 clocks a quarter note on the tempo map's ticks, the plan's frames
 * held back as its notes are (so the hardware's sequencer is in time
 * with what's heard). Each slot it goes to is started on a sixteenth --
 * a start at the song's beginning, else its song position and a continue
 * -- the first clock right after (a device plays that position on it); a
 * jump (a locate, the loop's wrap) is a stop, then the same at the next
 * sixteenth; a stop where the transport stops, or where a slot is taken
 * off. Nothing while stopped or counting in. */

#define CLOCK_TICKS (DAW_PPQN / DAW_MIDI_CLOCKS_QN)
#define SIXTEENTH (DAW_PPQN / 4)

static void clock_to(DAW_ENGINE *e, uint32_t slots, uint64_t due,
                     DAW_MIDI_MSG m) {
  for (uint8_t k = 0; k < DAW_ENGINE_MIDI_OUTS; k++) {
    if (slots >> k & 1) {
      push(e, (MOUT){due, 0, k, m.len, {m.b[0], m.b[1], m.b[2]}});
    }
  }
}

void daw_engine_mout_clock(DAW_ENGINE *e, const DAW_PLAN *pl,
                           const DAW_TEMPO_MAP *map, int rolling, int64_t pos,
                           uint32_t frames, uint64_t at) {
  const int64_t late = held_back(e, pl);
  const uint64_t base = at + (uint64_t)(late > 0 ? late : 0);
  const uint32_t want =
      rolling ? atomic_load_explicit(&e->clk_slots, memory_order_relaxed) &
                    ((1u << DAW_ENGINE_MIDI_OUTS) - 1)
              : 0;
  if (!rolling) {
    e->clk_placed = 0;
  }
  const uint32_t stop = e->clk_on & (e->clk_placed ? ~want : ~0u);
  if (stop) {
    clock_to(e, stop, base, (DAW_MIDI_MSG){1, {DAW_MIDI_STOP}});
    e->clk_on &= ~stop;
  }
  if (!want) {
    e->clk_placed = 0; /* a slot turned on finds the playhead again */
    return;
  }
  if (!e->clk_placed) {
    const int64_t tick = daw_tempo_map_tick(map, pos);
    e->clk_next = (tick > 0 ? (tick + SIXTEENTH - 1) / SIXTEENTH : 0) *
                  SIXTEENTH / CLOCK_TICKS;
    e->clk_placed = 1;
  }
  int64_t f = daw_tempo_map_frame(map, e->clk_next * CLOCK_TICKS);
  if (f < pos) {
    /* the tempo moved under it (a new song's map): on from the playhead,
     * the clocks between dropped */
    const int64_t tick = daw_tempo_map_tick(map, pos);
    e->clk_next = (tick + CLOCK_TICKS - 1) / CLOCK_TICKS;
    f = daw_tempo_map_frame(map, e->clk_next * CLOCK_TICKS);
  }
  const int64_t per16 = SIXTEENTH / CLOCK_TICKS;
  for (; f < pos + (int64_t)frames;
       f = daw_tempo_map_frame(map, ++e->clk_next * CLOCK_TICKS)) {
    const uint64_t due = base + (uint64_t)(f > pos ? f - pos : 0);
    const uint32_t join = want & ~e->clk_on;
    if (join && e->clk_next % per16 == 0) {
      if (e->clk_next == 0) {
        clock_to(e, join, due, (DAW_MIDI_MSG){1, {DAW_MIDI_START}});
      } else {
        clock_to(e, join, due, daw_midi_song_position(e->clk_next / per16));
        clock_to(e, join, due, (DAW_MIDI_MSG){1, {DAW_MIDI_CONTINUE}});
      }
      e->clk_on |= join;
    }
    clock_to(e, e->clk_on, due, (DAW_MIDI_MSG){1, {DAW_MIDI_CLOCK}});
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

void daw_engine_midi_clock(DAW_ENGINE *e, uint32_t slots) {
  atomic_store_explicit(&e->clk_slots, slots, memory_order_relaxed);
}
