#include "engine_internal.h"

/* --- the realtime side: the live one --------------------------------------
 * It replays the ahead side's records (engine_ahead.c: the transport's
 * master): each record's frames through the live plan, the ahead plan's
 * outputs taken from the song's ring, the transport and its changes as
 * the record says (notes/daw-threads.md a2), cut further at
 * live MIDI; the live tracks' notes from its own cursor on the score,
 * the capture, the click, the preview, the meters, what's published. */

/* at offset frames into the live plan's next process */
static void note_at(SONG *song, uint32_t track, uint32_t offset,
                    const DAW_NOTE_EVENT *event) {
  uint64_t *h = &song->held[track][event->pitch >> 6];
  const uint64_t bit = 1ull << (event->pitch & 63);

  *h = event->on ? *h | bit : *h & ~bit;
  daw_plan_note_at(song->plan, track, offset, event);
}

static void note(SONG *song, uint32_t track, const DAW_NOTE_EVENT *event) {
  note_at(song, track, 0, event);
}

/* every held note off: a stop, a jump */
static void all_off(SONG *song) {
  for (size_t track_index = 0; song && track_index < song->score->n_tracks;
       track_index++) {
    for (int w = 0; w < 2; w++) {
      while (song->held[track_index][w]) {
        int bit = __builtin_ctzll(song->held[track_index][w]);
        DAW_NOTE_EVENT event = {0, (uint8_t)(w * 64 + bit), 0.0f, 0};

        note(song, (uint32_t)track_index, &event);
      }
    }
  }
}

/* the playhead moved: the score's next note */
static void seek(DAW_ENGINE *engine) {
  if (engine->song) {
    engine->next = daw_score_find(engine->song->score, engine->pos);
  }
}

static int bit(const uint64_t *set, uint8_t pitch) {
  return (int)((set[pitch >> 6] >> (pitch & 63)) & 1u);
}

static void bit_set(uint64_t *set, uint8_t pitch, int on) {
  const uint64_t bit = 1ull << (pitch & 63);
  set[pitch >> 6] = on ? set[pitch >> 6] | bit : set[pitch >> 6] & ~bit;
}

/* recording MIDI (capture.h): track's notes as heard while the capture
 * runs, at the tick the performer heard (the latency back, not before
 * the pass began), on the track's MIDI lane (none: not recorded) */
static void rec_note(DAW_ENGINE *engine, uint32_t track, int on, uint8_t p,
                     float velocity) {
  DAW_CAPTURE *capture = engine->cap;
  const int lane = capture ? daw_capture_midi_lane(capture, track) : -1;

  if (lane < 0 || engine->cap_state != CAP_RUN || !capture->notes ||
      !engine->song) {
    return;
  }

  uint64_t *held = engine->rec_held[lane];
  if (!on && !bit(held, p)) {
    return;
  }

  int64_t q = engine->pos - capture->midi_latency;
  q = q < engine->rec_from ? engine->rec_from : q;
  const int64_t tick = daw_tempo_map_tick(&engine->song->score->tempo, q);

  if (bit(held, p)) {
    /* struck again: its off first */
    daw_capture_note(capture, (uint32_t)lane, tick, 0, p, 0.0f);
    bit_set(held, p, 0);
  }

  if (on) {
    bit_set(held, p,
            daw_capture_note(capture, (uint32_t)lane, tick, 1, p, velocity));
    engine->rec_vel[lane][p] = velocity;
  }
}

/* recording MIDI (m2): a controller of track's as heard while the
 * capture runs, at the tick the notes would be, as its clip lane's value
 * (a SysEx, m5c, as its bytes) */
static void rec_ctl(DAW_ENGINE *engine, uint32_t track,
                    const DAW_CTL_EVENT *event) {
  DAW_CAPTURE *capture = engine->cap;
  const int lane = capture ? daw_capture_midi_lane(capture, track) : -1;

  if (lane < 0 || engine->cap_state != CAP_RUN || !capture->ctls ||
      !engine->song || event->kind == DAW_EV_POLY_PRESSURE) {
    return;
  }

  int64_t q = engine->pos - capture->midi_latency;
  q = q < engine->rec_from ? engine->rec_from : q;
  const int64_t tick = daw_tempo_map_tick(&engine->song->score->tempo, q);

  if (event->kind == DAW_EV_SYSEX) {
    /* m5c: its bytes kept */
    if (event->data) {
      daw_capture_sysex(capture, (uint32_t)lane, tick, event->data, event->len);
    }

    return;
  }

  const float value = event->kind == DAW_EV_BEND ? (event->value + 1.0f) * 0.5f
                      : event->kind == DAW_EV_PROGRAM
                          ? (float)event->number / 127.0f
                          : event->value;
  const int numbered = event->kind == DAW_EV_CC || event->kind == DAW_EV_CC14 ||
                       event->kind == DAW_EV_RPN || event->kind == DAW_EV_NRPN;

  daw_capture_ctl(capture, (uint32_t)lane, tick, event->kind,
                  numbered ? event->number : 0, value);
}

/* m7 e5a: an MPE note's expression as heard while the capture runs, at
 * the tick the notes would be -- only while its note's being recorded */
static void rec_expr(DAW_ENGINE *engine, uint32_t track, uint8_t pitch, int dim,
                     float value) {
  DAW_CAPTURE *capture = engine->cap;
  const int lane = capture ? daw_capture_midi_lane(capture, track) : -1;

  if (lane < 0 || engine->cap_state != CAP_RUN || !capture->ctls ||
      !engine->song || !bit(engine->rec_held[lane], pitch & 0x7f)) {
    return;
  }

  int64_t q = engine->pos - capture->midi_latency;
  q = q < engine->rec_from ? engine->rec_from : q;
  daw_capture_expr(capture, (uint32_t)lane,
                   daw_tempo_map_tick(&engine->song->score->tempo, q), pitch,
                   (uint8_t)dim, value);
}

/* the playhead about to jump (a loop's end, a locate, a tempo change):
 * the recorded notes sounding ended here, still held */
static void rec_cut(DAW_ENGINE *engine) {
  if (!engine->cap || !engine->cap->notes || !engine->song) {
    return;
  }

  const int64_t tick =
      daw_tempo_map_tick(&engine->song->score->tempo, engine->pos);
  for (uint32_t count = 0;
       count < engine->cap->n_midi && count < DAW_CAPTURE_MIDI; count++) {
    for (int p = 0; p < 128; p++) {
      if (bit(engine->rec_held[count], (uint8_t)p)) {
        daw_capture_note(engine->cap, count, tick, 0, (uint8_t)p, 0.0f);
      }
    }
  }
}

/* ... and struck again where it landed */
static void rec_resume(DAW_ENGINE *engine) {
  if (!engine->cap || engine->cap_state != CAP_RUN || !engine->cap->notes ||
      !engine->song) {
    memset(engine->rec_held, 0, sizeof engine->rec_held);
    return;
  }

  const int64_t tick =
      daw_tempo_map_tick(&engine->song->score->tempo, engine->pos);
  for (uint32_t count = 0;
       count < engine->cap->n_midi && count < DAW_CAPTURE_MIDI; count++) {
    for (int p = 0; p < 128; p++) {
      if (bit(engine->rec_held[count], (uint8_t)p)) {
        bit_set(engine->rec_held[count], (uint8_t)p,
                daw_capture_note(engine->cap, count, tick, 1, (uint8_t)p,
                                 engine->rec_vel[count][p]));
      }
    }
  }
}

/* the capture's next frames: where they sit on the timeline (a mark with
 * no frames after it moved instead; the marks full: the take ends
 * there) */
static void cap_stop(DAW_ENGINE *engine);

static void cap_mark(DAW_ENGINE *engine) {
  DAW_CAPTURE *capture = engine->cap;
  const uint32_t count =
      atomic_load_explicit(&capture->n_marks, memory_order_relaxed);
  const uint64_t played =
      atomic_load_explicit(&capture->played, memory_order_relaxed);

  if (count > 0 && capture->mark[count - 1].file == played) {
    capture->mark[count - 1].pos =
        engine->pos; /* the UI reads them once it's done */
  }

  else if (count == DAW_CAPTURE_MARKS) {
    cap_stop(engine);
  }

  else {
    capture->mark[count] = (DAW_CAPTURE_MARK){played, engine->pos};
    atomic_store_explicit(&capture->n_marks, count + 1, memory_order_release);
  }

  engine->rec_from = engine->pos;
}

/* the capture let go: done (release, after every frame), the UI's */
static void cap_end(DAW_ENGINE *engine) {
  memset(engine->rec_held, 0, sizeof engine->rec_held);
  if (engine->cap) {
    atomic_store_explicit(&engine->cap->done, 1, memory_order_release);
    engine->cap = NULL;
  }
}

/* no more frames played into it: its tail, then done */
static void cap_stop(DAW_ENGINE *engine) {
  rec_cut(engine); /* what's held ends at the stop */
  memset(engine->rec_held, 0, sizeof engine->rec_held);
  engine->cap_state = CAP_TAIL;
  engine->cap_tail = engine->cap->tail;

  if (engine->cap_tail == 0) {
    cap_end(engine);
  }
}

int daw_engine_same_tempo(const DAW_TEMPO_MAP *a, const DAW_TEMPO_MAP *b) {
  return a->n == b->n && memcmp(a->segs, b->segs, a->n * sizeof(*a->segs)) == 0;
}

int daw_engine_track_index(const SONG *song, uint32_t id, size_t *tick) {
  for (size_t i = 0; i < song->score->n_tracks; i++) {
    if (song->score->track_ids[i] == id) {
      *tick = i;
      return 1;
    }
  }

  return 0;
}

/* the record's song from here (R_SONG): its plan started, held notes
 * following their tracks (by id: a kept instrument still sounds them),
 * a take's notes cut in the old tempo where it moved (R_TEMPO: the
 * playhead onto its beat) and struck again there; the song it replaces
 * back to the UI (room kept when it was forwarded) */
static void switch_song(DAW_ENGINE *engine, const REC *record) {
  SONG *old = engine->song;
  SONG *song = record->song;

  daw_plan_start(song->plan);
  engine->latency = daw_plan_latency(song->plan);

  if (old) {
    for (size_t track_index = 0; track_index < old->score->n_tracks;
         track_index++) {
      size_t track_count;
      if ((old->held[track_index][0] | old->held[track_index][1]) &&
          daw_engine_track_index(song, old->score->track_ids[track_index],
                                 &track_count)) {
        song->held[track_count][0] |= old->held[track_index][0];
        song->held[track_count][1] |= old->held[track_index][1];
      }
    }
  }

  const int moved = old && (record->flags & R_TEMPO);
  if (moved && engine->cap && engine->cap_state == CAP_RUN) {
    rec_cut(engine); /* in the old tempo */
  }

  engine->song = song;
  daw_engine_mout_switch(engine, song->plan);
  engine->pos = record->pos;
  seek(engine);

  if (engine->wants && !daw_plan_ahead_has(song->ahead, engine->wants)) {
    engine->wants = 0; /* live now */
  }

  if (moved && engine->cap && engine->cap_state == CAP_RUN) {
    cap_mark(engine);
    rec_resume(engine);
  }

  if (old) {
    daw_ring_push(&engine->garbage, &old);
  }

  engine->songs_flying--;
}

/* a command for a song's plan */
void daw_engine_to_plan(DAW_PLAN *plan, const CMD *cmd) {
  switch (cmd->kind) {
  case CMD_PARAM:
    daw_plan_param(plan, cmd->track_id, cmd->index, cmd->value);
    break;
  case CMD_MIXER:
    daw_plan_mixer(plan, cmd->track_id, cmd->value, cmd->pan);
    break;
  case CMD_SEND:
    daw_plan_send(plan, cmd->track_id, cmd->index, cmd->value);
    break;
  case CMD_TRACK:
    daw_plan_track(plan, cmd->track_id, cmd->on, cmd->solo);
    break;
  case CMD_CHAIN: {
    const DAW_PLAN_CHAIN chain = {cmd->value, cmd->pan, cmd->on, cmd->solo};
    daw_plan_chain(plan, cmd->track_id, cmd->index, &chain);
    break;
  }

  case CMD_CHAIN_SEND:
    daw_plan_chain_send(plan, cmd->track_id, cmd->index, cmd->k, cmd->value);
    break;
  default:
    break;
  }
}

/* `cmd` on to the ahead side; 0 its ring's full */
static int forward(DAW_ENGINE *engine, const CMD *cmd) {
  return daw_ring_push(&engine->a.in, cmd);
}

/* the transport's alone: the ahead side's, nothing of it here */
static int transport_only(const CMD *cmd) {
  return cmd->kind == CMD_PLAY || cmd->kind == CMD_STOP ||
         cmd->kind == CMD_LOCATE || cmd->kind == CMD_LOOP ||
         cmd->kind == CMD_METRONOME;
}

static void commands(DAW_ENGINE *engine) {
  const CMD *cmd;
  /* what follows a song is for it: taken once it's switched to -- but
   * the transport's go on to the ahead side meanwhile (it has the song
   * already; their records come after the song's either way) */
  while ((cmd = daw_ring_peek(&engine->cmds)) &&
         (!engine->awaited || transport_only(cmd))) {
    switch (cmd->kind) {
    case CMD_SONG:
      /* the song it replaces goes back to be freed once the live side
       * gets to it (the UI may free it at once): room kept for each in
       * flight */
      if (daw_ring_space(&engine->garbage) <= engine->songs_flying ||
          !forward(engine, cmd)) {
        return;
      }

      engine->songs_flying++;
      engine->awaited = cmd->song;
      break;
    case CMD_PLAY:
    case CMD_STOP:
    case CMD_LOCATE:
    case CMD_LOOP:
    case CMD_METRONOME:
      /* the transport: the ahead side's, its changes coming back in the
       * records */
      if (!forward(engine, cmd)) {
        return;
      }

      break;
    case CMD_RECORD:
      /* taken back while it runs: its tail first; replaced, or never
       * begun: done now */
      if (engine->cap && !cmd->capture && engine->cap_state == CAP_RUN) {
        cap_stop(engine);
      }

      else if (engine->cap && (cmd->capture || engine->cap_state == CAP_WAIT)) {
        cap_end(engine);
      }

      if (cmd->capture) {
        engine->cap = cmd->capture;
        engine->cap_state = CAP_WAIT;
      }

      break;
    case CMD_THREADS:
      engine->rt_pool = cmd->pool;
      daw_pool_use(engine->rt_pool, cmd->index);
      engine->adapting = cmd->on && engine->rt_pool;
      daw_adapt_init(&engine->adapt, engine->rate);
      break;
    case CMD_PARAM:
    case CMD_MIXER:
    case CMD_SEND:
    case CMD_TRACK:
    case CMD_CHAIN:
    case CMD_CHAIN_SEND:
      /* to both sides' plans: a device is in one, a fader's gains (a
       * send after it, the sum before it) may be in both */
      if (!forward(engine, cmd)) {
        return;
      }

      if (engine->song) {
        daw_engine_to_plan(engine->song->plan, cmd);
      }

      break;
    case CMD_NOTE: {
      size_t track_index;
      if (!forward(engine, cmd)) {
        return;
      }

      if (engine->song &&
          daw_engine_track_index(engine->song, cmd->track_id, &track_index)) {
        /* a track hearing the keyboard with its monitoring off: recorded,
         * not played (m3) */
        int play = 1;
        for (uint32_t i = 0; i < engine->n_listen; i++) {
          play = engine->listen[i].track_id == cmd->track_id
                     ? engine->listen[i].play
                     : play;
        }

        if (play || cmd->ev.on > 1) {
          note(engine->song, (uint32_t)track_index, &cmd->ev);
        }

        if (cmd->ev.on <= 1) {
          rec_note(engine, cmd->track_id, cmd->ev.on, cmd->ev.pitch,
                   cmd->ev.velocity);
        }

        if (cmd->ev.on == 1 && engine->song->ahead &&
            daw_plan_ahead_has(engine->song->ahead, cmd->track_id)) {
          engine->wants =
              cmd->track_id; /* played while ahead: heard late (a4) */
        }
      }

      break;
    }

    case CMD_SYSEX:
      if (engine->sx_job && engine->sx_job != cmd->sysex) {
        atomic_store_explicit(&engine->sx_job->done, 1, memory_order_release);
      }

      engine->sx_job = cmd->sysex;
      break;
    case CMD_MIDI_LISTEN:
      if (cmd->k && cmd->index < DAW_ENGINE_LISTENERS) {
        engine->listen_next[cmd->index] =
            (DAW_ENGINE_LISTENER){cmd->track_id,
                                  (uint8_t)(cmd->on & 0xff),
                                  (uint8_t)((cmd->on >> 8) & 0xff),
                                  (uint8_t)((cmd->on >> 16) & 1),
                                  (uint8_t)((cmd->on >> 17) & 3),
                                  (uint8_t)((cmd->on >> 19) & 0x7f)};
      }

      if (cmd->index + 1 >= cmd->k) {
        /* the last: the list in place */
        engine->n_listen =
            cmd->k < DAW_ENGINE_LISTENERS ? cmd->k : DAW_ENGINE_LISTENERS;
        memcpy(engine->listen, engine->listen_next,
               engine->n_listen * sizeof *engine->listen);
      }

      break;
    case CMD_PREVIEW:
      /* the one playing goes back first: wait for room */
      if (engine->preview && daw_ring_space(&engine->played) == 0) {
        return;
      }

      if (engine->preview) {
        daw_ring_push(&engine->played, &engine->preview);
      }

      engine->preview = cmd->preview;
      if (engine->preview) {
        engine->preview_smp = (UDSP_SAMPLE){engine->preview->frames,
                                            engine->preview->frame_count,
                                            engine->preview->rate,
                                            engine->preview->channels,
                                            0,
                                            0,
                                            60};
        udsp_sampler_note_on(&engine->preview_voice, &engine->preview_smp, 60,
                             engine->rate);
      }

      break;
    }

    daw_ring_pop(&engine->cmds);
  }
}

static void click_start(DAW_ENGINE *engine, int bar) {
  engine->click.phase = 0;
  engine->click.inc = udsp_osc_inc_millihz(
      bar ? CLICK_BAR_MILLIHZ : CLICK_BEAT_MILLIHZ, engine->rate);
  engine->click_env.value = 1.0f;
  engine->click_env.target = 0.0f;
}

static void click_mix(DAW_ENGINE *engine, float *out, uint32_t frames) {
  if (udsp_ramp_silent(&engine->click_env)) {
    return;
  }

  udsp_osc_render(&engine->click, engine->click_mono, frames);
  for (uint32_t i = 0; i < frames; i++) {
    engine->click_buf[2 * i] = engine->click_buf[2 * i + 1] =
        engine->click_mono[i];
  }

  udsp_ramp_stereo(&engine->click_env, engine->click_buf, frames);
  udsp_mix_add(out, engine->click_buf, (size_t)frames * 2, CLICK_GAIN);
}

/* the preview into out, handed back once it's played */
static void preview_mix(DAW_ENGINE *engine, float *out, uint32_t frames) {
  if (!engine->preview) {
    return;
  }

  udsp_sampler_render(&engine->preview_voice, engine->click_buf, frames);
  udsp_mix_add(out, engine->click_buf, (size_t)frames * 2, PREVIEW_GAIN);

  if (!engine->preview_voice.playing &&
      daw_ring_push(&engine->played, &engine->preview)) {
    engine->preview = NULL;
  }
}

static void meters(DAW_ENGINE *engine, uint32_t frames) {
  size_t len = 0;
  const float *meter =
      engine->song ? daw_plan_meters(engine->song->plan, &len) : NULL;
  /* an ahead group's tracks are metered in the ahead plan, their values
   * in the records replayed (ahead_meters): each track's meter is in one
   * of the two, the other's zero */
  const float (*ma)[DAW_METER_VALUES] = engine->ahead_meters;
  const float fall =
      expf(-(float)frames * 2.302585f / (PEAK_FALL_S * engine->rate));
  const float a = 1.0f - expf(-(float)frames / (RMS_S * engine->rate));

  for (size_t i = 0; i < DAW_ENGINE_METERS; i++) {
    for (int c = 0; c < 2; c++) {
      float peak =
          i < len ? meter[i * DAW_METER_VALUES + DAW_METER_PEAK_L + c] : 0;
      float sq = i < len ? meter[i * DAW_METER_VALUES + DAW_METER_SQ_L + c] : 0;
      const float pa = ma[i][DAW_METER_PEAK_L + c];

      peak = pa > peak ? pa : peak;
      sq += ma[i][DAW_METER_SQ_L + c];
      float held = engine->peak[i][c] * fall;

      engine->peak[i][c] = peak > held ? peak : held;
      engine->ms[i][c] += (sq / (float)frames - engine->ms[i][c]) * a;
      float values[2] = {engine->peak[i][c], sqrtf(engine->ms[i][c])};

      for (int k = 0; k < 2; k++) {
        uint32_t bits;
        memcpy(&bits, &values[k], sizeof(bits));
        atomic_store_explicit(&engine->meters[i][k * 2 + c], bits,
                              memory_order_relaxed);
      }
    }
  }

  meter = engine->song ? daw_plan_input_meters(engine->song->plan, &len) : NULL;
  for (size_t i = 0; i < DAW_ENGINE_METERS - 1; i++) {
    for (int c = 0; c < 2; c++) {
      float peak = i < len ? meter[i * 2 + c] : 0;
      float held = engine->in_peak[i][c] * fall;
      engine->in_peak[i][c] = peak > held ? peak : held;
      uint32_t bits;
      memcpy(&bits, &engine->in_peak[i][c], sizeof(bits));
      atomic_store_explicit(&engine->in_meters[i][c], bits,
                            memory_order_relaxed);
    }
  }

  if (engine->song) {
    daw_plan_meters_reset(engine->song->plan);
  }

  memset(engine->ahead_meters, 0, sizeof engine->ahead_meters);
}

static void publish(DAW_ENGINE *engine) {
  /* rolling, the playhead is what's heard */
  int64_t heard = engine->pos;
  if (engine->flags & R_ROLLING) {
    heard = engine->pos - engine->latency;
    heard = heard < engine->heard_from ? engine->heard_from : heard;
  }

  DAW_ENGINE_STATE state = {
      .frame = heard,
      .latency = engine->latency,
      .song_end = engine->song ? engine->song->score->end : 0,
      .generation = engine->song ? engine->song->generation : 0,
      .playing = !!(engine->flags & R_PLAYING),
      .looping = !!(engine->flags & R_LOOPING),
      .metronome = !!(engine->flags & R_METRONOME),
      .recording = engine->cap && engine->cap_state == CAP_RUN,
      .counting = engine->counting,
      .rec_from = engine->rec_from,
      .xruns = engine->xruns,
      .load = engine->load,
      .threads = daw_pool_using(engine->rt_pool),
      .ahead = engine->window,
      .ahead_late = engine->ahead_xruns,
      .ahead_wants = engine->wants,
  };
  daw_seqlock_write(&engine->state, &state);
}

void daw_engine_input(DAW_ENGINE *engine, const float *const *in,
                      uint32_t count) {
  for (uint32_t k = 0; k < DAW_ENGINE_INPUTS; k++) {
    engine->in[k] = in && k < count ? in[k] : NULL;
  }
}

void daw_engine_midi(DAW_ENGINE *engine, const DAW_MIDI_EVENT *event,
                     uint32_t count) {
  /* in offset order (a driver's are; a stable insertion keeps a note's
   * on before its off at one frame) */
  for (uint32_t i = 0; i < count && engine->n_live < DAW_ENGINE_MIDI; i++) {
    uint32_t n_live = engine->n_live++;
    while (n_live > 0 && engine->live[n_live - 1].offset > event[i].offset) {
      engine->live[n_live] = engine->live[n_live - 1];
      n_live--;
    }

    engine->live[n_live] = event[i];
  }
}

/* a live note for track `track_index` (its index): to the live plan -- and, the
 * track ahead, to the ahead side (heard a window late meanwhile), the UI
 * asked to keep it live (ahead_wants: a4) */
static void live_note(DAW_ENGINE *engine, uint32_t track_index,
                      const DAW_NOTE_EVENT *event) {
  SONG *song = engine->song;
  note(song, track_index, event);
  const uint32_t id = song->score->track_ids[track_index];

  if (song->ahead && daw_plan_ahead_has(song->ahead, id)) {
    const CMD cmd = {.kind = CMD_NOTE, .track_id = id, .ev = *event};
    forward(engine, &cmd); /* full: that note's missed */
    engine->wants = id;
  }
}

/* whether `listener` hears what came on port and channel (0-15): an MPE
 * zone's every channel (its master and its notes') */
static int hears(const DAW_ENGINE_LISTENER *listener, uint8_t port,
                 uint8_t channel) {
  return (listener->port == DAW_MIDI_PORT_ANY || listener->port == port) &&
         (listener->mpe || listener->channel == 0 ||
          listener->channel == channel + 1);
}

/* --- MPE (m7 e5a) ------------------------------------------------------- */

/* whether channel ch (0-15) is one of `listener`'s MPE zone's notes' */
static int mpe_member(const DAW_ENGINE_LISTENER *listener, uint8_t ch) {
  return listener->mpe == DAW_MPE_LOWER   ? ch != 0
         : listener->mpe == DAW_MPE_UPPER ? ch != 15
                                          : 0;
}

/* the expression a message is on a member channel (DAW_EXPR_*), -1 none */
static int mpe_dim(const DAW_MIDI_EVENT *event) {
  switch (event->kind) {
  case DAW_MIDI_BEND:
    return DAW_EXPR_PITCH;
  case DAW_MIDI_PRESSURE:
  case DAW_MIDI_POLY_PRESSURE:
    return DAW_EXPR_PRESSURE;
  case DAW_MIDI_CC:
    return event->data1 == 74 ? DAW_EXPR_TIMBRE : -1;
  default:
    return -1;
  }
}

/* a message's value (a bend's -1..1) as `listener`'s dimension's */
static float mpe_value(const DAW_ENGINE_LISTENER *listener, int dim,
                       float value) {
  return daw_expr_clamp(
      (uint8_t)dim,
      dim == DAW_EXPR_PITCH
          ? value * (float)(listener->bend ? listener->bend : DAW_MPE_BEND)
          : value);
}

/* live note `live_note`'s expression: to its track's instruments (track index
 * `track_index`, if heard) and the take */
static void mpe_send(DAW_ENGINE *engine, const LIVE_NOTE *live_note,
                     size_t track_index, int dim, float value) {
  const DAW_CTL_EVENT event = {.kind = DAW_EV_EXPR,
                               .channel = live_note->channel,
                               .number = (uint16_t)dim,
                               .value = value,
                               .id = live_note->id};
  if (live_note->play) {
    daw_plan_ctl(engine->song->plan, track_index, &event);
  }

  rec_expr(engine, live_note->track, live_note->pitch, dim, value);
}

/* the live note of track's from port, channel and pitch; -1 none */
static int lnote_find(const DAW_ENGINE *engine, uint8_t port, uint8_t channel,
                      uint8_t pitch, uint32_t track) {
  for (uint32_t i = 0; i < engine->n_lnote; i++) {
    const LIVE_NOTE *live_note = &engine->lnote[i];
    if (live_note->port == port && live_note->channel == channel &&
        live_note->pitch == pitch && live_note->track == track) {
      return (int)i;
    }
  }

  return -1;
}

/* a live MIDI event other than a note to the instruments of the tracks
 * hearing it (recorded on those recording) -- as pe when it's an RPN or
 * NRPN put together (its kind, number and value) */
static void controller(DAW_ENGINE *engine, const DAW_MIDI_EVENT *event,
                       DAW_EV_KIND ev_kind, const DAW_CTL_EVENT *pe) {
  for (uint32_t i = 0; engine->song && i < engine->n_listen; i++) {
    const DAW_ENGINE_LISTENER *listener = &engine->listen[i];
    size_t track_index;

    if (!hears(listener, event->port, event->channel) ||
        !daw_engine_track_index(engine->song, listener->track_id,
                                &track_index)) {
      continue;
    }

    const int dim = mpe_member(listener, event->channel) ? mpe_dim(event) : -1;
    if (dim >= 0) {
      /* a note's own: to those sounding on its channel */
      for (uint32_t j = 0; j < engine->n_lnote; j++) {
        const LIVE_NOTE *live_note = &engine->lnote[j];
        if (live_note->track == listener->track_id &&
            live_note->port == event->port &&
            live_note->channel == event->channel &&
            (event->kind != DAW_MIDI_POLY_PRESSURE ||
             live_note->pitch == (event->data1 & 0x7f))) {
          mpe_send(engine, live_note, track_index, dim,
                   mpe_value(listener, dim, event->value));
        }
      }

      continue;
    }

    DAW_CTL_EVENT incoming = {.kind = (uint8_t)ev_kind,
                              .channel = event->channel,
                              .number = event->data1,
                              .value = event->value};
    if (pe) {
      incoming.kind = pe->kind;
      incoming.number = pe->number;
      incoming.value = pe->value;
    }

    if (ev_kind == DAW_EV_SYSEX) {
      /* m5: the cycle's bytes, the driver's */
      incoming.number = 0;
      incoming.len = event->len;
      incoming.data = event->data;
    }

    if (ev_kind == DAW_EV_PROGRAM) {
      incoming.id = DAW_EV_NO_BANK;
    }

    else if (ev_kind == DAW_EV_POLY_PRESSURE) {
      const int at = lnote_find(engine, event->port, event->channel,
                                event->data1 & 0x7f, listener->track_id);
      incoming.id = at >= 0 ? engine->lnote[at].id : 0;
    }

    if (listener->play) {
      daw_plan_ctl(engine->song->plan, track_index, &incoming);
    }

    rec_ctl(engine, listener->track_id, &incoming);
  }
}

/* live note i ended: its off to its track (heard there if it was), the
 * take's, and its place given up */
static void lnote_end(DAW_ENGINE *engine, uint32_t i) {
  const LIVE_NOTE lnote = engine->lnote[i];
  engine->lnote[i] = engine->lnote[--engine->n_lnote];
  size_t track_index;

  if (engine->song &&
      daw_engine_track_index(engine->song, lnote.track, &track_index)) {
    if (lnote.play) {
      DAW_NOTE_EVENT off = {0, lnote.pitch, 0.0f, lnote.id};
      live_note(engine, (uint32_t)track_index, &off);
    }

    rec_note(engine, lnote.track, 0, lnote.pitch, 0.0f);
  }
}

/* the live notes from port and channel (and pitch: < 0 every one; only
 * those its pedal holds: sustained) ended */
static void lnote_end_all(DAW_ENGINE *engine, uint8_t port, uint8_t channel,
                          int pitch, int sustained) {
  for (uint32_t i = engine->n_lnote; i-- > 0;) {
    const LIVE_NOTE *live_note = &engine->lnote[i];
    if (live_note->port == port && live_note->channel == channel &&
        (pitch < 0 || live_note->pitch == pitch) &&
        (!sustained || live_note->sustained)) {
      lnote_end(engine, i);
    }
  }
}

/* a live note on: to each track hearing it, an id each */
static void live_on(DAW_ENGINE *engine, const DAW_MIDI_EVENT *event,
                    uint8_t p) {
  /* again before its off (or sustained): restruck */
  lnote_end_all(engine, event->port, event->channel, p, 0);
  for (uint32_t i = 0; engine->song && i < engine->n_listen; i++) {
    const DAW_ENGINE_LISTENER *listener = &engine->listen[i];
    size_t track_index;

    if (!hears(listener, event->port, event->channel) ||
        engine->n_lnote == LIVE_NOTES ||
        !daw_engine_track_index(engine->song, listener->track_id,
                                &track_index)) {
      continue; /* full: that one's missed */
    }

    engine->next_live_id = (engine->next_live_id + 1) & ~DAW_NOTE_ID_LIVE;
    engine->next_live_id += !engine->next_live_id;
    LIVE_NOTE *lnote = &engine->lnote[engine->n_lnote++];

    *lnote = (LIVE_NOTE){listener->track_id,
                         DAW_NOTE_ID_LIVE | engine->next_live_id,
                         event->port,
                         event->channel,
                         p,
                         listener->play,
                         0};
    if (listener->play) {
      DAW_NOTE_EVENT on = {1, p, event->value, lnote->id};
      live_note(engine, (uint32_t)track_index, &on);
    }

    rec_note(engine, listener->track_id, 1, p, event->value);
    if (mpe_member(listener, event->channel)) {
      /* what its channel sent before it: where it starts (rest left be) */
      const uint8_t has = engine->mpe_has[event->port][event->channel];
      for (int d = 0; d < DAW_EXPRS; d++) {
        const float value = mpe_value(
            listener, d, engine->mpe_last[event->port][event->channel][d]);
        if ((has >> d & 1) && value != 0.0f) {
          mpe_send(engine, lnote, track_index, d, value);
        }
      }
    }
  }
}

/* whether a live note from port and channel sounds at pitch */
static int lnote_from(const DAW_ENGINE *engine, uint8_t port, uint8_t channel,
                      uint8_t pitch) {
  for (uint32_t i = 0; i < engine->n_lnote; i++) {
    const LIVE_NOTE *live_note = &engine->lnote[i];
    if (live_note->port == port && live_note->channel == channel &&
        live_note->pitch == pitch) {
      return 1;
    }
  }

  return 0;
}

/* ... from any port */
static int lnote_any(const DAW_ENGINE *engine, uint8_t channel, uint8_t pitch) {
  for (uint32_t i = 0; i < engine->n_lnote; i++) {
    if (engine->lnote[i].channel == channel &&
        engine->lnote[i].pitch == pitch) {
      return 1;
    }
  }

  return 0;
}

static void live_event(DAW_ENGINE *engine, const DAW_MIDI_EVENT *event) {
  DAW_MIDI_EVENT seen = *event;
  seen.data = NULL; /* the driver's bytes: gone by the time the UI looks */
  daw_ring_push(&engine->seen,
                &seen); /* full: the UI misses it, nothing else */
  const uint8_t pitch = event->data1 & 0x7f;
  const uint8_t port = event->port < LIVE_PORTS ? event->port : 0;
  const uint8_t ch = event->channel & 15;
  DAW_MIDI_EVENT incoming = *event;

  incoming.channel = ch;
  incoming.port = port;

  /* a learned controller is its mapping's alone -- but a note's off goes
   * where its on went, when that was before the note was learned */
  if (engine->song &&
      !(incoming.kind == DAW_MIDI_NOTE_OFF && lnote_any(engine, ch, pitch))) {
    /* a learned controller's device is a live track's (plan.h's
     * daw_plan_ahead_tracks) */
    if (daw_plan_learn(engine->song->plan, &incoming)) {
      return;
    }
  }

  const int dim =
      incoming.kind == DAW_MIDI_POLY_PRESSURE ? -1 : mpe_dim(&incoming);
  if (dim >= 0) {
    /* an MPE note struck next takes it */
    engine->mpe_last[port][ch][dim] = incoming.value;
    engine->mpe_has[port][ch] |= (uint8_t)(1u << dim);
  }

  const uint16_t pedal = (uint16_t)(1u << ch);
  switch (incoming.kind) {
  case DAW_MIDI_NOTE_ON:
    live_on(engine, &incoming, pitch);
    break;
  case DAW_MIDI_NOTE_OFF: {
    /* none from its port: its on came before the port moved slot (the
     * patch changed under a held key) -- the channel's pitch from any */
    const int any = !lnote_from(engine, port, ch, pitch);
    for (uint32_t i = engine->n_lnote; i-- > 0;) {
      LIVE_NOTE *live_note = &engine->lnote[i];
      if ((!any && live_note->port != port) || live_note->channel != ch ||
          live_note->pitch != pitch) {
        continue;
      }

      if (engine->sustain[port] & pedal) {
        live_note->sustained = 1;
      }

      else {
        lnote_end(engine, i);
      }
    }

    break;
  }

  case DAW_MIDI_CC:
    if (incoming.data1 == DAW_MIDI_CC_SUSTAIN) {
      if (incoming.value >= 0.5f) {
        engine->sustain[port] |= pedal;
      }

      else {
        engine->sustain[port] &= (uint16_t)~pedal;
        lnote_end_all(engine, port, ch, -1, 1);
      }
    }

    else if (incoming.data1 == DAW_MIDI_CC_ALL_NOTES_OFF ||
             incoming.data1 == DAW_MIDI_CC_ALL_SOUND_OFF) {
      engine->sustain[port] &= (uint16_t)~pedal;
      lnote_end_all(engine, port, ch, -1, 0);
    }

    else {
      DAW_CTL_EVENT pe;
      switch (daw_midi_param_in(&engine->param[port][ch], incoming.data1,
                                (uint8_t)(incoming.value * 127.0f + 0.5f),
                                &pe)) {
      case DAW_MIDI_PARAM_EVENT:
        controller(engine, &incoming, (DAW_EV_KIND)pe.kind, &pe);
        break;
      case DAW_MIDI_PARAM_CC:
        controller(engine, &incoming, DAW_EV_CC, NULL);
        break;
      default: /* a number's part: the state's alone */
        break;
      }
    }

    break;
  case DAW_MIDI_PRESSURE:
    controller(engine, &incoming, DAW_EV_PRESSURE, NULL);
    break;
  case DAW_MIDI_BEND:
    controller(engine, &incoming, DAW_EV_BEND, NULL);
    break;
  case DAW_MIDI_POLY_PRESSURE:
    controller(engine, &incoming, DAW_EV_POLY_PRESSURE, NULL);
    break;
  case DAW_MIDI_PROGRAM:
    controller(engine, &incoming, DAW_EV_PROGRAM, NULL);
    break;
  case DAW_MIDI_SYSEX:
    if (incoming.data && daw_midi_sysex_ok(incoming.data, incoming.len)) {
      /* the UI's too (m5b: a dump received), whole or not at all */
      if (daw_ring_space(&engine->sx_seen) >= incoming.len &&
          daw_ring_space(&engine->sx_seen_len) > 0) {
        for (uint32_t i = 0; i < incoming.len; i++) {
          daw_ring_push(&engine->sx_seen, &incoming.data[i]);
        }

        const SX_SEEN h = {incoming.len, port};
        daw_ring_push(&engine->sx_seen_len, &h);
      }

      controller(engine, &incoming, DAW_EV_SYSEX, NULL);
    }

    break;
  default:
    break;
  }
}

/* a record's changes, before its frames (and before the live MIDI at
 * its first): the song switched to, the transport stopped, the
 * playhead jumped or started -- the live tracks' notes off, the
 * capture's marks; the playhead where the record has it */
static void changes(DAW_ENGINE *engine, const REC *record) {
  if (record->song && record->song != engine->song) {
    switch_song(engine, record);
    if (record->song == engine->awaited) {
      engine->awaited = NULL;
      commands(engine); /* those after it: for it */
    }
  }

  if (record->flags & R_STOPPED) {
    all_off(engine->song);
    if (engine->cap && engine->cap_state == CAP_RUN) {
      cap_stop(engine);
    }

    else if (engine->cap) {
      cap_end(engine); /* stopped in its count-in: never ran */
    }
  }

  if (record->flags & R_JUMPED) {
    all_off(engine->song);
    engine->clk_placed = 0; /* the clock's song position sent again */

    if (engine->cap && engine->cap_state == CAP_RUN) {
      rec_cut(engine);
    }

    engine->pos = record->pos;
    engine->heard_from = engine->pos;
    seek(engine);

    if (engine->cap && engine->cap_state == CAP_RUN) {
      cap_mark(engine); /* the next pass, or where it landed */
      rec_resume(engine);
    }
  }

  if (record->flags & R_STARTED) {
    engine->pos = record->pos;
    engine->heard_from = engine->pos;
    seek(engine);
  }

  engine->pos = record->pos;
  engine->flags = record->flags;
  engine->counting = record->counting;

  if ((record->flags & R_CHASE) && engine->song) {
    /* the controllers' values first: a bend in place for its note */
    DAW_CTL_EVENT events[DAW_SCORE_CHASE];
    uint32_t ct[DAW_SCORE_CHASE];
    const size_t nc = daw_score_ctls(engine->song->score, record->pos, events,
                                     ct, DAW_SCORE_CHASE);

    for (size_t i = 0; i < nc; i++) {
      daw_plan_ctl(engine->song->plan, ct[i], &events[i]);
    }

    DAW_NOTE_EVENT event[DAW_SCORE_CHASE];
    uint32_t tracks[DAW_SCORE_CHASE];
    const size_t count =
        daw_score_held(engine->song->score, record->pos, event, tracks);

    for (size_t i = 0; i < count; i++) {
      note_at(engine->song, tracks[i], 0, &event[i]);
    }

    /* then their expressions (m7), their voices there now */
    DAW_CTL_EVENT incoming[DAW_SCORE_CHASE * DAW_EXPRS];
    uint32_t xt[DAW_SCORE_CHASE * DAW_EXPRS];
    const size_t next =
        daw_score_expr(engine->song->score, record->pos, event, tracks, count,
                       incoming, xt, DAW_SCORE_CHASE * DAW_EXPRS);

    for (size_t i = 0; i < next; i++) {
      daw_plan_ctl(engine->song->plan, xt[i], &incoming[i]);
    }
  }
}

/* ... and what starts at its first frame, after the live MIDI there: a
 * click, the capture running once the transport rolls */
static void starts(DAW_ENGINE *engine, const REC *record) {
  if (record->flags & R_CLICK) {
    click_start(engine, !!(record->flags & R_CLICK_BAR));
  }

  if (engine->cap && engine->cap_state == CAP_WAIT &&
      (record->flags & R_ROLLING)) {
    engine->cap_state = CAP_RUN;
    memset(engine->rec_held, 0, sizeof engine->rec_held);
    cap_mark(engine);
  }
}

/* a record replayed: the ahead plan's meters in it taken, its frames in
 * the ring given back */
static void done_with(DAW_ENGINE *engine, const REC *record) {
  const SONG *song = record->song;
  if (!song || !song->ahead) {
    return;
  }

  const float *meter =
      song->rec_meters + (record->seq % REC_RING) * song->meter_n;
  const size_t count = song->meter_n / DAW_METER_VALUES;

  for (size_t i = 0; i < count && i < DAW_ENGINE_METERS; i++) {
    for (int c = 0; c < 2; c++) {
      float *peak = &engine->ahead_meters[i][DAW_METER_PEAK_L + c];
      const float p = meter[i * DAW_METER_VALUES + DAW_METER_PEAK_L + c];

      *peak = p > *peak ? p : *peak;
      engine->ahead_meters[i][DAW_METER_SQ_L + c] +=
          meter[i * DAW_METER_VALUES + DAW_METER_SQ_L + c];
    }
  }

  atomic_store_explicit(&((SONG *)song)->ring_r,
                        record->ring_at + record->frames, memory_order_release);
}

void daw_engine_process(DAW_ENGINE *engine, float *out, uint32_t frames) {
  if (frames == 0) {
    return;
  }

  commands(engine);
  const uint64_t t_in = engine->adapting ? daw_pool_now() : 0;
  /* threaded, a.song is the other thread's: nothing here till a record */
  SONG *woken = engine->song       ? engine->song
                : engine->threaded ? NULL
                                   : engine->a.song;

  if (woken) {
    /* the workers spinning by the time the ops start */
    daw_plan_wake(woken->plan);
  }

  for (uint32_t i = 0; i < engine->n_live; i++) {
    if (engine->live[i].offset >= frames) {
      engine->live[i].offset = frames - 1; /* still in order: the last ones */
    }
  }

  uint32_t done = 0;
  while (done < frames) {
    const REC *record = daw_ring_peek(&engine->recs);
    if (!record && !engine->threaded) {
      /* the ahead side on this thread (W = 0): the next frames' records,
       * cut where the cycle's frames end as ever */
      uint32_t left = frames - done;
      left = left < DAW_MAX_BLOCK ? left : DAW_MAX_BLOCK;

      if (engine->next_live < engine->n_live &&
          engine->live[engine->next_live].offset > done &&
          engine->live[engine->next_live].offset - done < left) {
        /* blocks cut at the next live MIDI event, as one plan's were */
        left = engine->live[engine->next_live].offset - done;
      }

      daw_engine_ahead_run(engine, engine->taken + left);
      record = daw_ring_peek(&engine->recs);
    }

    if (!record) {
      /* the ahead side late (its thread), or its rings full: silence,
       * the song carrying on where it was once it's there */
      memset(out + (size_t)done * 2, 0,
             (size_t)(frames - done) * 2 * sizeof(float));
      engine->ahead_xruns += engine->song != NULL;
      break;
    }

    if (engine->rec_off == 0) {
      changes(engine, record);
    }

    if (record->frames == 0) {
      daw_ring_pop(&engine->recs);
      continue;
    }

    SONG *song = engine->song;
    while (engine->next_live < engine->n_live &&
           engine->live[engine->next_live].offset <= done) {
      live_event(engine, &engine->live[engine->next_live++]);
    }

    const int rolling = !!(record->flags & R_ROLLING);
    if (engine->rec_off == 0) {
      starts(engine, record);
    }

    int64_t span = record->frames - engine->rec_off;
    span = span < frames - done ? span : frames - done;

    if (engine->next_live < engine->n_live &&
        engine->live[engine->next_live].offset - done < span) {
      span = engine->live[engine->next_live].offset - done;
    }

    if (rolling && song) {
      /* the live tracks' notes inside it at their frames (p5): the ahead
       * side cut it to the score's capacity, nothing's cut here */
      const DAW_SCORE *score = song->score;
      const size_t to = daw_score_take(score, engine->next, engine->pos, &span,
                                       DAW_PLAN_NOTES_AT);

      for (; engine->next < to; engine->next++) {
        const DAW_EVENT *event = &score->events[engine->next];
        const uint32_t at = event->frame > engine->pos
                                ? (uint32_t)(event->frame - engine->pos)
                                : 0;

        if (event->ctl) {
          daw_plan_ctl_at(song->plan, event->track, at, &event->c);
        }

        else {
          note_at(song, event->track, at, &event->ev);
        }
      }
    }

    const uint32_t seg = (uint32_t)span;
    float *o = out + (size_t)done * 2;
    const float *in[DAW_ENGINE_INPUTS];

    for (int k = 0; k < DAW_ENGINE_INPUTS; k++) {
      in[k] = engine->in[k] ? engine->in[k] + done : NULL;
    }

    if (song) {
      DAW_TRANSPORT transport;
      daw_transport_at(&transport, &song->score->tempo, engine->rate,
                       engine->pos, (uint32_t)rolling);
      transport.looping = !!(record->flags & R_LOOPING);
      transport.loop_start = record->loop[0];
      transport.loop_end = record->loop[1];
      transport.recording = engine->cap && engine->cap_state == CAP_RUN;

      if (song->ahead) {
        /* the ahead tracks' outputs, where the record put them */
        const size_t at = record->ring_at % song->ring_frames + engine->rec_off;
        for (size_t k = 0; k < daw_plan_slots(song->ahead); k++) {
          song->slots[k] = song->ring + (k * song->ring_frames + at) * 2;
        }

        daw_plan_takes(song->plan, song->slots);
      }

      daw_plan_inputs(song->plan, in);
      daw_plan_process(song->plan, o, seg, &transport);
      daw_engine_mout_clock(engine, song->plan, &song->score->tempo, rolling,
                            engine->pos, seg, engine->clock + done);
      daw_engine_mout_take(engine, song->plan, engine->clock + done);
    }

    else {
      memset(o, 0, (size_t)seg * 2 * sizeof(float));
    }

    click_mix(engine, o, seg);
    preview_mix(engine, o, seg);

    if (engine->cap && engine->cap_state != CAP_WAIT) {
      DAW_CAPTURE *capture = engine->cap;
      if (engine->cap_state == CAP_RUN) {
        daw_capture_write(capture, in, seg);
        atomic_store_explicit(
            &capture->played,
            atomic_load_explicit(&capture->played, memory_order_relaxed) + seg,
            memory_order_release);
      }

      else {
        const uint32_t part = seg < engine->cap_tail ? seg : engine->cap_tail;
        daw_capture_write(capture, in, part);
        engine->cap_tail -= part;

        if (engine->cap_tail == 0) {
          cap_end(engine);
        }
      }
    }

    done += seg;
    engine->taken += seg;
    engine->rec_off += seg;

    if (rolling && song) {
      engine->pos += seg;
    }

    if (engine->rec_off == record->frames) {
      done_with(engine, record);
      daw_ring_pop(&engine->recs);
      engine->rec_off = 0;
    }
  }

  SONG *rest = engine->song       ? engine->song
               : engine->threaded ? NULL
                                  : engine->a.song;
  if (rest) {
    daw_plan_rest(rest->plan); /* nothing more for them this cycle */
  }

  if (engine->adapting && engine->song) {
    /* the cycle on one thread: its time, the pool's part as its work --
     * the ahead side's too while it runs here (W = 0) */
    uint64_t wall;
    uint64_t work;
    daw_plan_cost(engine->song->plan, &wall, &work);

    if (!engine->threaded && engine->a.song && engine->a.song->ahead) {
      uint64_t wa;
      uint64_t wo;
      daw_plan_cost(engine->a.song->ahead, &wa, &wo);
      wall += wa;
      work += wo;
    }

    const double est = (double)(daw_pool_now() - t_in - wall + work);
    const double period = (double)frames * 1e9 / engine->rate;
    const unsigned using = daw_pool_using(engine->rt_pool);
    const unsigned next = daw_adapt_cycle(&engine->adapt, est / period, frames,
                                          !!(engine->flags & R_PLAYING), using,
                                          daw_pool_threads(engine->rt_pool));

    if (next != using) {
      daw_pool_use(engine->rt_pool, next);
    }
  }

  if (engine->threaded) {
    /* the ahead side a window past what's been replayed, its blocks on
     * this cycle's grid */
    atomic_store_explicit(&engine->quantum, frames, memory_order_relaxed);
    atomic_store_explicit(&engine->want, engine->taken + engine->window,
                          memory_order_release);
    atomic_fetch_add(&engine->bell,
                     1); /* the word moved: a sleep after it returns */
    daw_pool_ring(&engine->bell);
  }

  engine->n_live = engine->next_live = 0;
  engine->cycle_from = engine->clock;
  engine->clock +=
      frames; /* what's due before it goes out (daw_engine_midi_out) */
  daw_engine_input(engine, NULL,
                   0); /* the driver's buffers: this cycle's only */
  meters(engine, frames);
  publish(engine);
}

void daw_engine_report(DAW_ENGINE *engine, float load, uint32_t xruns) {
  engine->load = load;
  engine->xruns = xruns;
}
