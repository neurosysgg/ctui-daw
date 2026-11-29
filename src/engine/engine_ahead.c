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
static void note_at(SONG *s, uint32_t track, uint32_t offset,
                    const DAW_NOTE_EVENT *ev) {
  uint64_t *h = &s->held_ahead[track][ev->pitch >> 6];
  const uint64_t bit = 1ull << (ev->pitch & 63);
  *h = ev->on ? *h | bit : *h & ~bit;
  if (s->ahead) {
    daw_plan_note_at(s->ahead, track, offset, ev);
  }
}

/* every held note off: a stop, a jump */
static void all_off(SONG *s) {
  for (size_t t = 0; s && t < s->score->n_tracks; t++) {
    for (int w = 0; w < 2; w++) {
      while (s->held_ahead[t][w]) {
        const int bit = __builtin_ctzll(s->held_ahead[t][w]);
        const DAW_NOTE_EVENT ev = {0, (uint8_t)(w * 64 + bit), 0.0f, 0};
        note_at(s, (uint32_t)t, 0, &ev);
      }
    }
  }
}

/* the notes held across the playhead, started (Ableton's chase) */
static void chase(DAW_ENGINE *e) {
  SONG *s = e->a.song;
  if (!s || !e->a.playing || e->a.count_len) {
    return;
  }
  if (s->ahead) { /* the controllers' values first: a bend for its note */
    DAW_CTL_EVENT c[DAW_SCORE_CHASE];
    uint32_t ct[DAW_SCORE_CHASE];
    const size_t nc =
        daw_score_ctls(s->score, e->a.pos, c, ct, DAW_SCORE_CHASE);
    for (size_t i = 0; i < nc; i++) {
      daw_plan_ctl(s->ahead, ct[i], &c[i]);
    }
  }
  DAW_NOTE_EVENT ev[DAW_SCORE_CHASE];
  uint32_t tracks[DAW_SCORE_CHASE];
  const size_t n = daw_score_held(s->score, e->a.pos, ev, tracks);
  for (size_t i = 0; i < n; i++) {
    note_at(s, tracks[i], 0, &ev[i]);
  }
  if (s->ahead) { /* then their expressions (m7) */
    DAW_CTL_EVENT x[DAW_SCORE_CHASE * DAW_EXPRS];
    uint32_t xt[DAW_SCORE_CHASE * DAW_EXPRS];
    const size_t nx = daw_score_expr(s->score, e->a.pos, ev, tracks, n, x, xt,
                                     DAW_SCORE_CHASE * DAW_EXPRS);
    for (size_t i = 0; i < nx; i++) {
      daw_plan_ctl(s->ahead, xt[i], &x[i]);
    }
  }
}

/* the next click at or after pos */
static void aim_click(DAW_ENGINE *e) {
  const DAW_TEMPO_MAP *m = &e->a.song->score->tempo;
  int bar;
  const int64_t beat =
      daw_tempo_map_beat(m, daw_tempo_map_tick(m, e->a.pos), &bar);
  e->a.next_click = daw_tempo_map_frame(m, beat);
}

/* the playhead moved: the score's next note, the loop's frames, the
 * next click */
static void seek(DAW_ENGINE *e) {
  if (!e->a.song) {
    return;
  }
  const DAW_SCORE *sc = e->a.song->score;
  e->a.next = daw_score_find(sc, e->a.pos);
  e->a.loop_frame[0] = daw_tempo_map_frame(&sc->tempo, e->a.loop_tick[0]);
  e->a.loop_frame[1] = daw_tempo_map_frame(&sc->tempo, e->a.loop_tick[1]);
  /* a loop shorter than a frame would never move */
  if (e->a.loop_frame[1] <= e->a.loop_frame[0]) {
    e->a.looping = 0;
  }
  aim_click(e);
}

/* the count-in: bars of the metronome at the playhead's tempo before
 * the transport rolls */
static void count_in(DAW_ENGINE *e, uint32_t bars) {
  e->a.count_len = 0;
  if (!bars || !e->a.song) {
    return;
  }
  DAW_TRANSPORT tr;
  daw_transport_at(&tr, &e->a.song->score->tempo, e->rate, e->a.pos, 0);
  /* a tempo with no beat to count (0, or past a frame a beat): no count-in */
  const double beat = tr.bpm > 0.0 ? e->rate * 60.0 / tr.bpm * 4.0 /
                                         (tr.beat_unit ? tr.beat_unit : 4)
                                   : 0.0;
  if (!(beat >= 1.0 && beat < 1e12)) {
    return;
  }
  e->a.count_beat = (int64_t)llround(beat);
  e->a.count_bar = tr.beats_per_bar ? tr.beats_per_bar : 4;
  e->a.count_len = (int64_t)bars * e->a.count_bar * e->a.count_beat;
  e->a.count_at = 0;
}

/* the transport as a record's flags */
static uint32_t state(const DAW_ENGINE *e) {
  return (e->a.playing ? R_PLAYING : 0) |
         (e->a.playing && !e->a.count_len ? R_ROLLING : 0) |
         (e->a.looping ? R_LOOPING : 0) | (e->a.metronome ? R_METRONOME : 0);
}

static uint32_t counting(const DAW_ENGINE *e) {
  return e->a.count_len ? (uint32_t)((e->a.count_len - e->a.count_at +
                                      e->a.count_beat - 1) /
                                     e->a.count_beat)
                        : 0;
}

/* a record with no frames: a change the live side does its part of
 * (room checked before) */
static void change(DAW_ENGINE *e, uint32_t flags) {
  const REC r = {.song = e->a.song,
                 .pos = e->a.pos,
                 .loop = {e->a.loop_frame[0], e->a.loop_frame[1]},
                 .seq = e->a.seq++,
                 .ring_at = e->a.ring_w,
                 .flags = flags | state(e),
                 .counting = counting(e)};
  daw_ring_push(&e->recs, &r);
}

/* the new song from here: held notes follow their tracks (by id: a kept
 * instrument still sounds them), the playhead stays on its beat if the
 * tempo changed */
static void switch_song(DAW_ENGINE *e, SONG *s) {
  SONG *old = e->a.song;
  uint32_t flags = R_SONG;
  if (s->ahead) {
    daw_plan_start(s->ahead);
  }
  e->a.latency = daw_plan_latency(s->plan);
  if (old) {
    for (size_t t = 0; t < old->score->n_tracks; t++) {
      size_t nt;
      if ((old->held_ahead[t][0] | old->held_ahead[t][1]) &&
          daw_engine_track_index(s, old->score->track_ids[t], &nt)) {
        s->held_ahead[nt][0] |= old->held_ahead[t][0];
        s->held_ahead[nt][1] |= old->held_ahead[t][1];
      }
    }
    if (!daw_engine_same_tempo(&old->score->tempo, &s->score->tempo)) {
      const int64_t tick = daw_tempo_map_tick(&old->score->tempo, e->a.pos);
      e->a.pos = daw_tempo_map_frame(&s->score->tempo, tick);
      flags |= R_TEMPO;
    }
  }
  e->a.song = s;
  e->a.ring_w = 0; /* the song's own ring */
  seek(e);
  change(e, flags);
}

/* 1 when a new song was switched to (nothing after it this run: the
 * live side's commands after it come once it's there) */
static int commands(DAW_ENGINE *e) {
  const CMD *c;
  while ((c = daw_ring_peek(&e->a.in))) {
    SONG *s = e->a.song;
    /* a change is a record: room for one first */
    if (daw_ring_space(&e->recs) == 0) {
      return 0;
    }
    switch (c->kind) {
    case CMD_SONG:
      switch_song(e, c->song);
      daw_ring_pop(&e->a.in);
      return 1;
    case CMD_PLAY: {
      const int started = !e->a.playing;
      if (started) {
        count_in(e, (uint32_t)c->a);
      }
      e->a.playing = 1;
      seek(e);
      if (started) {
        chase(e);
        change(e, R_STARTED | (e->a.count_len ? 0 : R_CHASE));
      }
      break;
    }
    case CMD_STOP:
      e->a.playing = 0;
      e->a.count_len = 0;
      all_off(s);
      change(e, R_STOPPED);
      break;
    case CMD_LOCATE:
      all_off(s);
      if (s) {
        e->a.pos = daw_tempo_map_frame(&s->score->tempo, c->a);
      }
      seek(e);
      chase(e);
      change(e, R_JUMPED | (e->a.playing && !e->a.count_len ? R_CHASE : 0));
      break;
    case CMD_LOOP:
      e->a.looping = c->on;
      e->a.loop_tick[0] = c->a;
      e->a.loop_tick[1] = c->b;
      seek(e);
      break;
    case CMD_METRONOME:
      e->a.metronome = c->on;
      seek(e);
      break;
    case CMD_NOTE: {
      size_t t;
      if (s && daw_engine_track_index(s, c->track_id, &t)) {
        note_at(s, (uint32_t)t, 0, &c->ev);
      }
      break;
    }
    default: /* a plan's: CMD_PARAM, CMD_MIXER, ... */
      if (s && s->ahead) {
        daw_engine_to_plan(s->ahead, c);
      }
      break;
    }
    daw_ring_pop(&e->a.in);
  }
  return 0;
}

/* the frames until the next thing that has to land on its own frame */
static int64_t segment(const DAW_ENGINE *e, int64_t left) {
  int64_t seg = left < DAW_MAX_BLOCK ? left : DAW_MAX_BLOCK;
  if (e->a.count_len) {
    const int64_t d = e->a.count_beat - e->a.count_at % e->a.count_beat;
    return d < seg ? d : seg; /* the count-in's clicks */
  }
  if (!e->a.playing || !e->a.song) {
    return seg;
  }
  if (e->a.looping && e->a.pos < e->a.loop_frame[1]) {
    const int64_t d = e->a.loop_frame[1] - e->a.pos;
    seg = d < seg ? d : seg;
  }
  if (e->a.metronome && e->a.next_click + e->a.latency > e->a.pos) {
    const int64_t d = e->a.next_click + e->a.latency - e->a.pos;
    seg = d < seg ? d : seg;
  }
  return seg;
}

/* room in s's ring for frames more, contiguous (its write position moved
 * past the end's rest when that's too short): 0 none yet */
static int ring_room(DAW_ENGINE *e, const SONG *s, uint32_t frames) {
  const uint64_t r = atomic_load_explicit(&s->ring_r, memory_order_acquire);
  const uint32_t at = (uint32_t)(e->a.ring_w % s->ring_frames);
  const uint32_t skip = at + frames > s->ring_frames ? s->ring_frames - at : 0;
  if (e->a.ring_w + skip + frames - r > s->ring_frames) {
    return 0;
  }
  e->a.ring_w += skip;
  return 1;
}

void daw_engine_ahead_run(DAW_ENGINE *e, uint64_t until) {
  if (commands(e)) {
    return;
  }
  while (e->a.made < until && daw_ring_space(&e->recs) > 0) {
    if (e->a.pending) { /* a loop's wrap the ring had no room for */
      change(e, e->a.pending);
      e->a.pending = 0;
      continue;
    }
    SONG *s = e->a.song;
    const int rolling = e->a.playing && !e->a.count_len;
    uint32_t flags = 0;
    if (e->a.count_len && e->a.count_at % e->a.count_beat == 0) {
      const int bar = (e->a.count_at / e->a.count_beat) % e->a.count_bar == 0;
      flags |= R_CLICK | (bar ? R_CLICK_BAR : 0);
    }
    if (rolling && s && e->a.metronome &&
        e->a.pos >= e->a.next_click + e->a.latency) {
      /* a beat's click sounds with the music: the latency after it (d9b) */
      int bar;
      const DAW_TEMPO_MAP *m = &s->score->tempo;
      daw_tempo_map_beat(m, daw_tempo_map_tick(m, e->a.next_click), &bar);
      flags |= R_CLICK | (bar ? R_CLICK_BAR : 0);
      const int64_t heard = e->a.pos - e->a.latency;
      const int64_t after = daw_tempo_map_tick(
          m, (heard > e->a.next_click ? heard : e->a.next_click) + 1);
      e->a.next_click =
          daw_tempo_map_frame(m, daw_tempo_map_beat(m, after, &bar));
    }
    int64_t left = (int64_t)(until - e->a.made);
    const uint32_t q =
        e->threaded ? atomic_load_explicit(&e->quantum, memory_order_relaxed)
                    : 0;
    if (q && (int64_t)(q - e->a.made % q) < left) {
      left = (int64_t)(q - e->a.made % q); /* on the live side's cycles */
    }
    int64_t span = segment(e, left);
    if (rolling && s) {
      /* the notes inside it at their frames (p5): the score's capacity
       * cuts it, for the live side's tracks too */
      const DAW_SCORE *sc = s->score;
      const size_t to =
          daw_score_take(sc, e->a.next, e->a.pos, &span, DAW_PLAN_NOTES_AT);
      for (; e->a.next < to; e->a.next++) {
        const DAW_EVENT *ev = &sc->events[e->a.next];
        const uint32_t at =
            ev->frame > e->a.pos ? (uint32_t)(ev->frame - e->a.pos) : 0;
        if (!ev->ctl) {
          note_at(s, ev->track, at, &ev->ev);
        } else if (s->ahead) {
          daw_plan_ctl_at(s->ahead, ev->track, at, &ev->c);
        }
      }
    }
    const uint32_t seg = (uint32_t)span;
    if (s && s->ahead && !ring_room(e, s, seg)) {
      break; /* the live side hasn't taken enough yet */
    }
    const uint64_t ring_at = e->a.ring_w;
    if (s && s->ahead) {
      DAW_TRANSPORT tr;
      daw_transport_at(&tr, &s->score->tempo, e->rate, e->a.pos,
                       (uint32_t)rolling);
      tr.looping = (uint32_t)e->a.looping;
      tr.loop_start = e->a.loop_frame[0];
      tr.loop_end = e->a.loop_frame[1];
      daw_plan_process(s->ahead, e->a_out, seg, &tr);
      const uint32_t at = (uint32_t)(ring_at % s->ring_frames);
      for (size_t k = 0; k < daw_plan_slots(s->ahead); k++) {
        memcpy(s->ring + ((size_t)k * s->ring_frames + at) * 2,
               daw_plan_slot(s->ahead, k), (size_t)seg * 2 * sizeof(float));
      }
      size_t n;
      const float *m = daw_plan_meters(s->ahead, &n);
      memcpy(s->rec_meters + (e->a.seq % REC_RING) * s->meter_n, m,
             s->meter_n * sizeof(float));
      daw_plan_meters_reset(s->ahead);
      e->a.ring_w += seg;
    }
    REC r = {.song = s,
             .pos = e->a.pos,
             .loop = {e->a.loop_frame[0], e->a.loop_frame[1]},
             .seq = e->a.seq++,
             .ring_at = ring_at,
             .frames = seg,
             .flags = flags | state(e)};
    e->a.made += seg;
    if (e->a.count_len) {
      e->a.count_at += seg;
      if (e->a.count_len && e->a.count_at >= e->a.count_len) {
        e->a.count_len = 0; /* rolling from the next segment */
      }
    }
    r.counting = counting(e);
    daw_ring_push(&e->recs, &r);
    if (rolling && s) {
      e->a.pos += seg;
      if (e->a.looping && e->a.pos == e->a.loop_frame[1]) {
        all_off(s);
        e->a.pos = e->a.loop_frame[0];
        seek(e);
        if (daw_ring_space(&e->recs) > 0) {
          change(e, R_JUMPED);
        } else {
          e->a.pending |= R_JUMPED;
        }
      }
    }
  }
}
