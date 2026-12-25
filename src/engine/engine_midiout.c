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

static int note_on(const uint8_t *bytes, uint8_t len) {
  return len == 3 && (bytes[0] & 0xf0) == 0x90 && bytes[2];
}

static int note_off(const uint8_t *bytes, uint8_t len) {
  return len == 3 && ((bytes[0] & 0xf0) == 0x80 ||
                      ((bytes[0] & 0xf0) == 0x90 && !bytes[2]));
}

/* `midi_out` into the queue after everything due at or before it */
static void push(DAW_ENGINE *engine, MOUT midi_out) {
  if (midi_out.slot >= DAW_ENGINE_MIDI_OUTS) {
    return;
  }

  MOUT_HELD *h = &engine->held_out[midi_out.slot][midi_out.b[0] & 0x0f]
                                  [midi_out.b[1] & 0x7f];
  if (note_off(midi_out.b, midi_out.len)) {
    midi_out.due = midi_out.due > h->due ? midi_out.due : h->due;
  }

  if (engine->n_mq == MOUT_QUEUE) {
    engine->mout_dropped++;
    return;
  }

  if (note_on(midi_out.b, midi_out.len)) {
    *h = (MOUT_HELD){midi_out.device ? midi_out.device : UINT32_MAX,
                     midi_out.due};
  }

  else if (note_off(midi_out.b, midi_out.len)) {
    h->device = 0;
  }

  uint32_t n_mq = engine->n_mq++;
  while (n_mq > 0 && engine->mq[n_mq - 1].due > midi_out.due) {
    engine->mq[n_mq] = engine->mq[n_mq - 1];
    n_mq--;
  }

  engine->mq[n_mq] = midi_out;
}

/* what everything sent is held back by: the song's latency and the
 * graph's */
static int64_t held_back(DAW_ENGINE *engine, const DAW_PLAN *plan) {
  return daw_plan_latency(plan) +
         atomic_load_explicit(&engine->mout_delay, memory_order_relaxed);
}

/* a SysEx (m5) into the queue, its bytes into the pool; 0 dropped (the
 * pool or the queue full) */
static int push_sysex(DAW_ENGINE *engine, MOUT midi_out, const uint8_t *bytes,
                      uint32_t len) {
  if (midi_out.slot >= DAW_ENGINE_MIDI_OUTS || !bytes || len < 2 ||
      len > SX_POOL - engine->sx_used || engine->n_mq == MOUT_QUEUE) {
    engine->mout_dropped++;
    return 0;
  }

  memcpy(engine->sx_pool + engine->sx_used, bytes, len);
  midi_out.len = 0;
  midi_out.sx_at = engine->sx_used;
  midi_out.sx_len = len;
  midi_out.sx_begun = 0;
  engine->sx_used += len;
  engine->sx_pending++;
  engine->sx_slot_n[midi_out.slot]++;
  push(engine, midi_out);

  return 1;
}

/* the librarian's send (m5b): its next message queued once its slot's
 * last SysEx has gone and the gap after it passed; done after its last,
 * or cancelled */
static void sysex_job(DAW_ENGINE *engine) {
  DAW_ENGINE_SYSEX *sysex = engine->sx_job;
  if (!sysex) {
    return;
  }

  const uint32_t sent =
      atomic_load_explicit(&sysex->sent, memory_order_relaxed);
  if (sent >= sysex->n || sysex->slot >= DAW_ENGINE_MIDI_OUTS ||
      atomic_load_explicit(&sysex->cancel, memory_order_acquire)) {
    atomic_store_explicit(&sysex->done, 1, memory_order_release);
    engine->sx_job = NULL;
    return;
  }

  const uint8_t slot = (uint8_t)sysex->slot;
  if (engine->sx_slot_n[slot] ||
      (sent && engine->clock < engine->sx_slot_end[slot] + sysex->gap)) {
    return;
  }

  const MOUT midi_out = {engine->cycle_from, 0, slot, 0, {0}, 0, 0, 0};
  if (push_sysex(engine, midi_out, sysex->bytes + sysex->at[sent],
                 (uint32_t)sysex->len[sent])) {
    atomic_store_explicit(&sysex->sent, sent + 1, memory_order_release);
  }
}

void daw_engine_mout_take(DAW_ENGINE *engine, const DAW_PLAN *plan,
                          uint64_t at) {
  size_t len;
  const DAW_PLAN_MIDI *midi = daw_plan_midi_out(plan, &len);
  const int64_t base = held_back(engine, plan);

  for (size_t i = 0; i < len; i++) {
    /* an instrument's (m4c) at once: what comes back is its latency */
    const int64_t delta = (midi[i].direct ? 0 : base) + midi[i].at.late;
    MOUT q = {at + midi[i].at.offset + (uint64_t)(delta > 0 ? delta : 0),
              midi[i].device,
              (uint8_t)midi[i].slot,
              midi[i].at.len,
              {0},
              0,
              0,
              0};

    memcpy(q.b, midi[i].at.b, sizeof q.b);
    if (midi[i].at.sx) {
      push_sysex(engine, q, midi[i].at.sx, midi[i].at.sx_len);
    }

    else {
      push(engine, q);
    }
  }
}

void daw_engine_mout_switch(DAW_ENGINE *engine, const DAW_PLAN *plan) {
  for (uint8_t s = 0; s < DAW_ENGINE_MIDI_OUTS; s++) {
    for (uint8_t c = 0; c < 16; c++) {
      for (uint8_t p = 0; p < 128; p++) {
        const MOUT_HELD *h = &engine->held_out[s][c][p];
        if (h->device && !daw_plan_sends(plan, h->device, s)) {
          push(engine, (MOUT){engine->clock,
                              0,
                              s,
                              3,
                              {(uint8_t)(0x80 | c), p, 64},
                              0,
                              0,
                              0});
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

static void clock_to(DAW_ENGINE *engine, uint32_t slots, uint64_t due,
                     DAW_MIDI_MSG msg) {
  for (uint8_t k = 0; k < DAW_ENGINE_MIDI_OUTS; k++) {
    if (slots >> k & 1) {
      push(engine,
           (MOUT){due, 0, k, msg.len, {msg.b[0], msg.b[1], msg.b[2]}, 0, 0, 0});
    }
  }
}

void daw_engine_mout_clock(DAW_ENGINE *engine, const DAW_PLAN *plan,
                           const DAW_TEMPO_MAP *tempo_map, int rolling,
                           int64_t pos, uint32_t frames, uint64_t at) {
  const int64_t late = held_back(engine, plan);
  const uint64_t base = at + (uint64_t)(late > 0 ? late : 0);
  const uint32_t want =
      rolling ? atomic_load_explicit(&engine->clk_slots, memory_order_relaxed) &
                    ((1u << DAW_ENGINE_MIDI_OUTS) - 1)
              : 0;

  if (!rolling) {
    engine->clk_placed = 0;
  }

  const uint32_t stop = engine->clk_on & (engine->clk_placed ? ~want : ~0u);
  if (stop) {
    clock_to(engine, stop, base, (DAW_MIDI_MSG){1, {DAW_MIDI_STOP}});
    engine->clk_on &= ~stop;
  }

  if (!want) {
    engine->clk_placed = 0; /* a slot turned on finds the playhead again */
    return;
  }

  if (!engine->clk_placed) {
    const int64_t tick = daw_tempo_map_tick(tempo_map, pos);
    engine->clk_next = (tick > 0 ? (tick + SIXTEENTH - 1) / SIXTEENTH : 0) *
                       SIXTEENTH / CLOCK_TICKS;
    engine->clk_placed = 1;
  }

  int64_t frame =
      daw_tempo_map_frame(tempo_map, engine->clk_next * CLOCK_TICKS);
  if (frame < pos) {
    /* the tempo moved under it (a new song's `tempo_map`): on from the
     * playhead, the clocks between dropped */
    const int64_t tick = daw_tempo_map_tick(tempo_map, pos);
    engine->clk_next = (tick + CLOCK_TICKS - 1) / CLOCK_TICKS;
    frame = daw_tempo_map_frame(tempo_map, engine->clk_next * CLOCK_TICKS);
  }

  const int64_t per16 = SIXTEENTH / CLOCK_TICKS;
  for (; frame < pos + (int64_t)frames;
       frame =
           daw_tempo_map_frame(tempo_map, ++engine->clk_next * CLOCK_TICKS)) {
    const uint64_t due = base + (uint64_t)(frame > pos ? frame - pos : 0);
    const uint32_t join = want & ~engine->clk_on;

    if (join && engine->clk_next % per16 == 0) {
      if (engine->clk_next == 0) {
        clock_to(engine, join, due, (DAW_MIDI_MSG){1, {DAW_MIDI_START}});
      }

      else {
        clock_to(engine, join, due,
                 daw_midi_song_position(engine->clk_next / per16));
        clock_to(engine, join, due, (DAW_MIDI_MSG){1, {DAW_MIDI_CONTINUE}});
      }

      engine->clk_on |= join;
    }

    clock_to(engine, engine->clk_on, due, (DAW_MIDI_MSG){1, {DAW_MIDI_CLOCK}});
  }
}

/* a real-time message: may go inside a SysEx being sent */
static int realtime(const MOUT *midi_out) {
  return midi_out->len == 1 && midi_out->b[0] >= 0xf8;
}

/* the next piece of SysEx `midi_out` (at most the cycle's bytes, its data cut
 * in sixes but for its last: whole packets), `midi_out` moved on past it */
static uint32_t piece(const MOUT *midi_out) {
  if (midi_out->sx_len <= DAW_ENGINE_SYSEX_CYCLE) {
    return midi_out->sx_len;
  }

  const uint32_t lead = midi_out->sx_begun ? 0 : 1; /* its F0 */
  return lead + (DAW_ENGINE_SYSEX_CYCLE - 1) / 6 * 6;
}

size_t daw_engine_midi_out(DAW_ENGINE *engine, DAW_ENGINE_MIDI_OUT *midi_out,
                           size_t max) {
  /* in order of time; a slot with a SysEx part sent takes nothing else
   * but real-time messages until its end, and one piece a cycle */
  sysex_job(engine);
  size_t count = 0;
  size_t keep = 0;
  uint32_t busy = 0;

  for (uint32_t i = 0; i < engine->n_mq; i++) {
    MOUT *other_midi_out = &engine->mq[i];
    const uint32_t bit = 1u << other_midi_out->slot;
    const int due = other_midi_out->due < engine->clock;
    const int sx = other_midi_out->len == 0;

    if (!due || count == max || (busy & bit && !realtime(other_midi_out))) {
      busy |= sx && other_midi_out->sx_begun ? bit : 0;
      engine->mq[keep++] = *other_midi_out;
      continue;
    }

    const uint32_t at =
        other_midi_out->due > engine->cycle_from
            ? (uint32_t)(other_midi_out->due - engine->cycle_from)
            : 0;
    if (!sx) {
      midi_out[count++] = (DAW_ENGINE_MIDI_OUT){
          at,
          other_midi_out->slot,
          other_midi_out->len,
          {other_midi_out->b[0], other_midi_out->b[1], other_midi_out->b[2]},
          0,
          NULL};
      continue;
    }

    const uint32_t idx = piece(other_midi_out);
    midi_out[count++] =
        (DAW_ENGINE_MIDI_OUT){at,  other_midi_out->slot,
                              0,   {0},
                              idx, engine->sx_pool + other_midi_out->sx_at};

    if (idx < other_midi_out->sx_len) {
      /* the rest next cycle, the slot held */
      other_midi_out->sx_at += idx;
      other_midi_out->sx_len -= idx;
      other_midi_out->sx_begun = 1;
      busy |= bit;
      engine->mq[keep++] = *other_midi_out;
    }

    else {
      engine->sx_slot_n[other_midi_out->slot]--;
      engine->sx_slot_end[other_midi_out->slot] = engine->clock;

      if (--engine->sx_pending == 0) {
        engine->sx_used =
            0; /* read by the driver this cycle, before any push */
      }
    }
  }

  engine->n_mq = keep;
  return count;
}
void daw_engine_midi_delay(DAW_ENGINE *engine, uint32_t frames) {
  atomic_store_explicit(&engine->mout_delay, frames, memory_order_relaxed);
}

void daw_engine_midi_clock(DAW_ENGINE *engine, uint32_t slots) {
  atomic_store_explicit(&engine->clk_slots, slots, memory_order_relaxed);
}
