#include "engine_internal.h"

/* --- the ahead side ---------------------------------------------------------
 * notes/daw-threads.md "a": the transport's master. The live
 * side forwards it the transport's commands; it keeps the song position,
 * the score's cursor and the block cuts, renders the ahead plan (the
 * tracks that can be ahead of time, SONG.ahead) and hands every block to
 * the live side as a record (REC), the slots' frames through the song's
 * ring. A change of the transport is a record of its own, no frames:
 * the live side does its part (the live tracks' notes off, the capture's
 * marks, the playhead) where it comes, in order. For now it runs on the
 * realtime thread before the live side, the cycle's frames at a time
 * (W = 0, a2); a3 gives it a thread of its own, a window ahead. */

/* at offset frames into the ahead plan's next process */
static void note_at(SONG *song, uint32_t track, uint32_t offset,
                    const DAW_NOTE_EVENT *event) {
  uint64_t *h = &song->held_ahead[track][event->pitch >> 6];
  const uint64_t bit = 1ull << (event->pitch & 63);

  *h = event->on ? *h | bit : *h & ~bit;
  if (song->ahead) {
    daw_plan_note_at(song->ahead, track, offset, event);
  }
}

/* every held note off: a stop, a jump */
static void all_off(SONG *song) {
  for (size_t track_index = 0; song && track_index < song->score->n_tracks;
       track_index++) {
    for (int w = 0; w < 2; w++) {
      while (song->held_ahead[track_index][w]) {
        const int bit = __builtin_ctzll(song->held_ahead[track_index][w]);
        const DAW_NOTE_EVENT event = {0, (uint8_t)(w * 64 + bit), 0.0f, 0};

        note_at(song, (uint32_t)track_index, 0, &event);
      }
    }
  }
}

/* the notes held across the playhead, started (Ableton's chase) */
static void chase(DAW_ENGINE *engine) {
  SONG *song = engine->a.song;
  if (!song || !engine->a.playing || engine->a.count_len) {
    return;
  }

  if (song->ahead) {
    /* the controllers' values first: a bend for its note */
    DAW_CTL_EVENT events[DAW_SCORE_CHASE];
    uint32_t ct[DAW_SCORE_CHASE];
    const size_t nc =
        daw_score_ctls(song->score, engine->a.pos, events, ct, DAW_SCORE_CHASE);

    for (size_t i = 0; i < nc; i++) {
      daw_plan_ctl(song->ahead, ct[i], &events[i]);
    }
  }

  DAW_NOTE_EVENT events[DAW_SCORE_CHASE];
  uint32_t tracks[DAW_SCORE_CHASE];
  const size_t count =
      daw_score_held(song->score, engine->a.pos, events, tracks);

  for (size_t i = 0; i < count; i++) {
    note_at(song, tracks[i], 0, &events[i]);
  }

  if (song->ahead) {
    /* then their expressions (m7) */
    DAW_CTL_EVENT event[DAW_SCORE_CHASE * DAW_EXPRS];
    uint32_t xt[DAW_SCORE_CHASE * DAW_EXPRS];
    const size_t next =
        daw_score_expr(song->score, engine->a.pos, events, tracks, count, event,
                       xt, DAW_SCORE_CHASE * DAW_EXPRS);

    for (size_t i = 0; i < next; i++) {
      daw_plan_ctl(song->ahead, xt[i], &event[i]);
    }
  }
}

/* the next click at or after pos */
static void aim_click(DAW_ENGINE *engine) {
  const DAW_TEMPO_MAP *tempo_map = &engine->a.song->score->tempo;
  int bar;
  const int64_t beat = daw_tempo_map_beat(
      tempo_map, daw_tempo_map_tick(tempo_map, engine->a.pos), &bar);

  engine->a.next_click = daw_tempo_map_frame(tempo_map, beat);
}

/* the playhead moved: the score's next note, the loop's frames, the
 * next click */
static void seek(DAW_ENGINE *engine) {
  if (!engine->a.song) {
    return;
  }

  const DAW_SCORE *score = engine->a.song->score;
  engine->a.next = daw_score_find(score, engine->a.pos);
  engine->a.loop_frame[0] =
      daw_tempo_map_frame(&score->tempo, engine->a.loop_tick[0]);
  engine->a.loop_frame[1] =
      daw_tempo_map_frame(&score->tempo, engine->a.loop_tick[1]);

  /* a loop shorter than a frame would never move */
  if (engine->a.loop_frame[1] <= engine->a.loop_frame[0]) {
    engine->a.looping = 0;
  }

  aim_click(engine);
}

/* the count-in: bars of the metronome at the playhead's tempo before
 * the transport rolls */
static void count_in(DAW_ENGINE *engine, uint32_t bars) {
  engine->a.count_len = 0;
  if (!bars || !engine->a.song) {
    return;
  }

  DAW_TRANSPORT transport;
  daw_transport_at(&transport, &engine->a.song->score->tempo, engine->rate,
                   engine->a.pos, 0);

  /* a tempo with no beat to count (0, or past a frame a beat): no count-in */
  const double beat = transport.bpm > 0.0
                          ? engine->rate * 60.0 / transport.bpm * 4.0 /
                                (transport.beat_unit ? transport.beat_unit : 4)
                          : 0.0;
  if (!(beat >= 1.0 && beat < 1e12)) {
    return;
  }

  engine->a.count_beat = (int64_t)llround(beat);
  engine->a.count_bar = transport.beats_per_bar ? transport.beats_per_bar : 4;
  engine->a.count_len =
      (int64_t)bars * engine->a.count_bar * engine->a.count_beat;
  engine->a.count_at = 0;
}

/* the transport as a record's flags */
static uint32_t state(const DAW_ENGINE *engine) {
  return (engine->a.playing ? R_PLAYING : 0) |
         (engine->a.playing && !engine->a.count_len ? R_ROLLING : 0) |
         (engine->a.looping ? R_LOOPING : 0) |
         (engine->a.metronome ? R_METRONOME : 0);
}

static uint32_t counting(const DAW_ENGINE *engine) {
  return engine->a.count_len
             ? (uint32_t)((engine->a.count_len - engine->a.count_at +
                           engine->a.count_beat - 1) /
                          engine->a.count_beat)
             : 0;
}

/* a record with no frames: a change the live side does its part of
 * (room checked before) */
static void change(DAW_ENGINE *engine, uint32_t flags) {
  const REC record = {
      .song = engine->a.song,
      .pos = engine->a.pos,
      .loop = {engine->a.loop_frame[0], engine->a.loop_frame[1]},
      .seq = engine->a.seq++,
      .ring_at = engine->a.ring_w,
      .flags = flags | state(engine),
      .counting = counting(engine)};
  daw_ring_push(&engine->recs, &record);
}

/* the new song from here: held notes follow their tracks (by id: a kept
 * instrument still sounds them), the playhead stays on its beat if the
 * tempo changed */
static void switch_song(DAW_ENGINE *engine, SONG *song) {
  SONG *old = engine->a.song;
  uint32_t flags = R_SONG;

  if (song->ahead) {
    daw_plan_start(song->ahead);
  }

  engine->a.latency = daw_plan_latency(song->plan);
  if (old) {
    for (size_t track_index = 0; track_index < old->score->n_tracks;
         track_index++) {
      size_t track_count;
      if ((old->held_ahead[track_index][0] | old->held_ahead[track_index][1]) &&
          daw_engine_track_index(song, old->score->track_ids[track_index],
                                 &track_count)) {
        song->held_ahead[track_count][0] |= old->held_ahead[track_index][0];
        song->held_ahead[track_count][1] |= old->held_ahead[track_index][1];
      }
    }

    if (!daw_engine_same_tempo(&old->score->tempo, &song->score->tempo)) {
      const int64_t tick =
          daw_tempo_map_tick(&old->score->tempo, engine->a.pos);
      engine->a.pos = daw_tempo_map_frame(&song->score->tempo, tick);
      flags |= R_TEMPO;
    }
  }

  engine->a.song = song;
  engine->a.ring_w = 0; /* the song's own ring */
  seek(engine);
  change(engine, flags);
}

/* 1 when a new song was switched to (nothing after it this run: the
 * live side's commands after it come once it's there) */
static int commands(DAW_ENGINE *engine) {
  const CMD *cmd;
  while ((cmd = daw_ring_peek(&engine->a.in))) {
    SONG *song = engine->a.song;
    /* a change is a record: room for one first */
    if (daw_ring_space(&engine->recs) == 0) {
      return 0;
    }

    switch (cmd->kind) {
    case CMD_SONG:
      switch_song(engine, cmd->song);
      daw_ring_pop(&engine->a.in);
      return 1;
    case CMD_PLAY: {
      const int started = !engine->a.playing;
      if (started) {
        count_in(engine, (uint32_t)cmd->a);
      }

      engine->a.playing = 1;
      seek(engine);

      if (started) {
        chase(engine);
        change(engine, R_STARTED | (engine->a.count_len ? 0 : R_CHASE));
      }

      break;
    }

    case CMD_STOP:
      engine->a.playing = 0;
      engine->a.count_len = 0;
      all_off(song);
      change(engine, R_STOPPED);
      break;
    case CMD_LOCATE:
      all_off(song);
      if (song) {
        engine->a.pos = daw_tempo_map_frame(&song->score->tempo, cmd->a);
      }

      seek(engine);
      chase(engine);
      change(engine,
             R_JUMPED |
                 (engine->a.playing && !engine->a.count_len ? R_CHASE : 0));
      break;
    case CMD_LOOP:
      engine->a.looping = cmd->on;
      engine->a.loop_tick[0] = cmd->a;
      engine->a.loop_tick[1] = cmd->b;
      seek(engine);
      break;
    case CMD_METRONOME:
      engine->a.metronome = cmd->on;
      seek(engine);
      break;
    case CMD_NOTE: {
      size_t track_index;
      if (song && daw_engine_track_index(song, cmd->track_id, &track_index)) {
        note_at(song, (uint32_t)track_index, 0, &cmd->ev);
      }

      break;
    }

    default: /* a plan's: CMD_PARAM, CMD_MIXER, ... */
      if (song && song->ahead) {
        daw_engine_to_plan(song->ahead, cmd);
      }

      break;
    }

    daw_ring_pop(&engine->a.in);
  }

  return 0;
}

/* the frames until the next thing that has to land on its own frame */
static int64_t segment(const DAW_ENGINE *engine, int64_t left) {
  int64_t seg = left < DAW_MAX_BLOCK ? left : DAW_MAX_BLOCK;
  if (engine->a.count_len) {
    const int64_t delta =
        engine->a.count_beat - engine->a.count_at % engine->a.count_beat;
    return delta < seg ? delta : seg; /* the count-in's clicks */
  }

  if (!engine->a.playing || !engine->a.song) {
    return seg;
  }

  if (engine->a.looping && engine->a.pos < engine->a.loop_frame[1]) {
    const int64_t delta = engine->a.loop_frame[1] - engine->a.pos;
    seg = delta < seg ? delta : seg;
  }

  if (engine->a.metronome &&
      engine->a.next_click + engine->a.latency > engine->a.pos) {
    const int64_t delta =
        engine->a.next_click + engine->a.latency - engine->a.pos;
    seg = delta < seg ? delta : seg;
  }

  return seg;
}

/* room in `song`'s ring for frames more, contiguous (its write position moved
 * past the end's rest when that's too short): 0 none yet */
static int ring_room(DAW_ENGINE *engine, const SONG *song, uint32_t frames) {
  const uint64_t read_at =
      atomic_load_explicit(&song->ring_r, memory_order_acquire);
  const uint32_t at = (uint32_t)(engine->a.ring_w % song->ring_frames);
  const uint32_t skip =
      at + frames > song->ring_frames ? song->ring_frames - at : 0;

  if (engine->a.ring_w + skip + frames - read_at > song->ring_frames) {
    return 0;
  }

  engine->a.ring_w += skip;
  return 1;
}

void daw_engine_ahead_run(DAW_ENGINE *engine, uint64_t until) {
  if (commands(engine)) {
    return;
  }

  while (engine->a.made < until && daw_ring_space(&engine->recs) > 0) {
    if (engine->a.pending) {
      /* a loop's wrap the ring had no room for */
      change(engine, engine->a.pending);
      engine->a.pending = 0;
      continue;
    }

    SONG *song = engine->a.song;
    const int rolling = engine->a.playing && !engine->a.count_len;
    uint32_t flags = 0;

    if (engine->a.count_len && engine->a.count_at % engine->a.count_beat == 0) {
      const int bar =
          (engine->a.count_at / engine->a.count_beat) % engine->a.count_bar ==
          0;
      flags |= R_CLICK | (bar ? R_CLICK_BAR : 0);
    }

    if (rolling && song && engine->a.metronome &&
        engine->a.pos >= engine->a.next_click + engine->a.latency) {
      /* a beat's click sounds with the music: the latency after it (d9b) */
      int bar;
      const DAW_TEMPO_MAP *tempo_map = &song->score->tempo;

      daw_tempo_map_beat(
          tempo_map, daw_tempo_map_tick(tempo_map, engine->a.next_click), &bar);
      flags |= R_CLICK | (bar ? R_CLICK_BAR : 0);
      const int64_t heard = engine->a.pos - engine->a.latency;
      const int64_t after = daw_tempo_map_tick(
          tempo_map,
          (heard > engine->a.next_click ? heard : engine->a.next_click) + 1);

      engine->a.next_click = daw_tempo_map_frame(
          tempo_map, daw_tempo_map_beat(tempo_map, after, &bar));
    }

    int64_t left = (int64_t)(until - engine->a.made);
    const uint32_t q =
        engine->threaded
            ? atomic_load_explicit(&engine->quantum, memory_order_relaxed)
            : 0;

    if (q && (int64_t)(q - engine->a.made % q) < left) {
      left = (int64_t)(q - engine->a.made % q); /* on the live side's cycles */
    }

    int64_t span = segment(engine, left);
    if (rolling && song) {
      /* the notes inside it at their frames (p5): the score's capacity
       * cuts it, for the live side's tracks too */
      const DAW_SCORE *score = song->score;
      const size_t to = daw_score_take(score, engine->a.next, engine->a.pos,
                                       &span, DAW_PLAN_NOTES_AT);

      for (; engine->a.next < to; engine->a.next++) {
        const DAW_EVENT *event = &score->events[engine->a.next];
        const uint32_t at = event->frame > engine->a.pos
                                ? (uint32_t)(event->frame - engine->a.pos)
                                : 0;

        if (!event->ctl) {
          note_at(song, event->track, at, &event->ev);
        }

        else if (song->ahead) {
          daw_plan_ctl_at(song->ahead, event->track, at, &event->c);
        }
      }
    }

    const uint32_t seg = (uint32_t)span;
    if (song && song->ahead && !ring_room(engine, song, seg)) {
      break; /* the live side hasn't taken enough yet */
    }

    const uint64_t ring_at = engine->a.ring_w;
    if (song && song->ahead) {
      DAW_TRANSPORT transport;
      daw_transport_at(&transport, &song->score->tempo, engine->rate,
                       engine->a.pos, (uint32_t)rolling);
      transport.looping = (uint32_t)engine->a.looping;
      transport.loop_start = engine->a.loop_frame[0];
      transport.loop_end = engine->a.loop_frame[1];
      daw_plan_process(song->ahead, engine->a_out, seg, &transport);
      const uint32_t at = (uint32_t)(ring_at % song->ring_frames);

      for (size_t k = 0; k < daw_plan_slots(song->ahead); k++) {
        memcpy(song->ring + ((size_t)k * song->ring_frames + at) * 2,
               daw_plan_slot(song->ahead, k), (size_t)seg * 2 * sizeof(float));
      }

      size_t len;
      const float *meter = daw_plan_meters(song->ahead, &len);

      memcpy(song->rec_meters + (engine->a.seq % REC_RING) * song->meter_n,
             meter, song->meter_n * sizeof(float));
      daw_plan_meters_reset(song->ahead);
      engine->a.ring_w += seg;
    }

    REC record = {.song = song,
                  .pos = engine->a.pos,
                  .loop = {engine->a.loop_frame[0], engine->a.loop_frame[1]},
                  .seq = engine->a.seq++,
                  .ring_at = ring_at,
                  .frames = seg,
                  .flags = flags | state(engine)};
    engine->a.made += seg;

    if (engine->a.count_len) {
      engine->a.count_at += seg;
      if (engine->a.count_len && engine->a.count_at >= engine->a.count_len) {
        engine->a.count_len = 0; /* rolling from the next segment */
      }
    }

    record.counting = counting(engine);
    daw_ring_push(&engine->recs, &record);

    if (rolling && song) {
      engine->a.pos += seg;
      if (engine->a.looping && engine->a.pos == engine->a.loop_frame[1]) {
        all_off(song);
        engine->a.pos = engine->a.loop_frame[0];
        seek(engine);

        if (daw_ring_space(&engine->recs) > 0) {
          change(engine, R_JUMPED);
        }

        else {
          engine->a.pending |= R_JUMPED;
        }
      }
    }
  }
}
