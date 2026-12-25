#include "engine_internal.h"

static void preview_free(DAW_PREVIEW *preview) {
  if (preview) {
    free(preview->frames);
    free(preview);
  }
}

static void song_free(SONG *song) {
  if (song) {
    daw_plan_free(song->plan);
    daw_plan_free(song->ahead);
    free(song->slots);
    free(song->ring);
    free(song->rec_meters);
    daw_score_free(song->score);
    free(song->held);
    free(song->held_ahead);
    free(song);
  }
}

DAW_ENGINE *daw_engine_new(uint32_t rate) {
  DAW_ENGINE *engine = calloc(1, sizeof(*engine));
  if (!engine) {
    return NULL;
  }

  engine->rate = rate;
  if (!daw_ring_init(&engine->cmds, sizeof(CMD), CMD_RING) ||
      !daw_ring_init(&engine->garbage, sizeof(SONG *), GARBAGE_RING) ||
      !daw_ring_init(&engine->seen, sizeof(DAW_MIDI_EVENT), SEEN_RING) ||
      !daw_ring_init(&engine->played, sizeof(DAW_PREVIEW *), PREVIEW_RING) ||
      !daw_ring_init(&engine->a.in, sizeof(CMD), CMD_RING) ||
      !daw_ring_init(&engine->recs, sizeof(REC), REC_RING) ||
      !daw_ring_init(&engine->sx_seen, 1, DAW_ENGINE_SYSEX_SEEN) ||
      !daw_ring_init(&engine->sx_seen_len, sizeof(SX_SEEN), 1024)) {
    daw_ring_fini(&engine->sx_seen);
    daw_ring_fini(&engine->sx_seen_len);
    daw_ring_fini(&engine->cmds);
    daw_ring_fini(&engine->garbage);
    daw_ring_fini(&engine->seen);
    daw_ring_fini(&engine->played);
    daw_ring_fini(&engine->a.in);
    daw_ring_fini(&engine->recs);
    free(engine);

    return NULL;
  }

  daw_seqlock_init(&engine->state, &engine->state_words,
                   sizeof(engine->state_words));
  udsp_osc_init(&engine->click, UDSP_OSC_SINE, 1);
  udsp_ramp_init(&engine->click_env, rate * CLICK_MS / 1000);

  return engine;
}

uint32_t daw_engine_rate(const DAW_ENGINE *engine) { return engine->rate; }

DAW_PLAN *daw_engine_plan(DAW_ENGINE *engine) {
  return engine->latest ? engine->latest->plan : NULL;
}

void daw_engine_set_host(DAW_ENGINE *engine, const struct DAW_HOST *host) {
  engine->host = host;
}

void daw_engine_set_pool(DAW_ENGINE *engine, struct DAW_POOL *pool) {
  engine->pool = pool;
}

/* the ahead side's thread: records made up to what the live side
 * wants, asleep in between */
static void *ahead_main(void *arg) {
  DAW_ENGINE *engine = arg;
  if (engine->thread_start) {
    engine->thread_start();
  }

  while (!atomic_load(&engine->quit)) {
    const uint32_t bell = atomic_load(&engine->bell);
    const uint64_t want =
        atomic_load_explicit(&engine->want, memory_order_acquire);
    const uint64_t before = engine->a.made;
    const uint64_t seq = engine->a.seq;

    daw_engine_ahead_run(engine, want);
    atomic_store_explicit(&engine->made, engine->a.made, memory_order_release);

    /* nothing to do, or nothing could be done (the rings full): until
     * the live side's next ring */
    if (engine->a.made == before && engine->a.seq == seq &&
        !atomic_load(&engine->quit)) {
      daw_pool_sleep(&engine->bell, bell);
    }
  }

  return NULL;
}

static void ahead_stop(DAW_ENGINE *engine) {
  if (engine->threaded) {
    atomic_store(&engine->quit, 1);
    atomic_fetch_add(&engine->bell, 1);
    daw_pool_ring(&engine->bell);
    pthread_join(engine->thread, NULL);
    engine->threaded = 0;
  }
}

void daw_engine_set_thread_start(DAW_ENGINE *engine, void (*start)(void)) {
  engine->thread_start = start;
}

int daw_engine_set_ahead(DAW_ENGINE *engine, int on, uint32_t ms) {
  ahead_stop(engine);
  engine->ahead_on = on;
  ms = ms < AHEAD_MAX_MS ? ms : AHEAD_MAX_MS;
  engine->window = on ? (uint32_t)((uint64_t)engine->rate * ms / 1000) : 0;

  if (!engine->window) {
    return 1;
  }

  atomic_store(&engine->quit, 0);
  atomic_store(&engine->want, engine->taken + engine->window);
  engine->threaded = 1; /* before it starts: it reads it */

  if (pthread_create(&engine->thread, NULL, ahead_main, engine) != 0) {
    engine->threaded = 0;
    engine->window = 0;
  }

  return engine->threaded;
}

int daw_engine_ahead_ready(DAW_ENGINE *engine) {
  return atomic_load_explicit(&engine->made, memory_order_acquire) >=
         atomic_load_explicit(&engine->want, memory_order_relaxed);
}

uint32_t daw_engine_window(const DAW_ENGINE *engine) { return engine->window; }

void daw_engine_keep_live(DAW_ENGINE *engine, uint32_t track_id) {
  engine->ui_keep = track_id;
}

/* the song's plans: one, or split (the tracks that can, ahead -- none:
 * one); 0 with the reason in err */
static int plans_build(DAW_ENGINE *engine, SONG *song,
                       const DAW_PROJECT *project, char *err, size_t errlen) {
  DAW_PLAN *prev = engine->latest ? engine->latest->plan : NULL;
  DAW_PLAN *prev_ahead = engine->latest ? engine->latest->ahead : NULL;
  uint8_t *ahead = engine->ahead_on
                       ? calloc(project->n_tracks ? project->n_tracks : 1, 1)
                       : NULL;
  int any = 0;

  if (ahead) {
    daw_plan_ahead_tracks(project, engine->ui_keep, ahead);
    if (engine->window && engine->latest) {
      /* a track live in the song before stays live: the ahead side,
       * a window ahead, can't take an instance the live side is still
       * playing (notes/daw-threads.md a4) -- one live because
       * it was played on the keyboard (ui_keep), armed, learned */
      for (size_t i = 0; i < project->n_tracks; i++) {
        size_t track_index;
        const uint32_t id = project->tracks[i]->id;

        if (daw_engine_track_index(engine->latest, id, &track_index) &&
            !daw_plan_ahead_has(prev_ahead, id)) {
          ahead[i] = 0;
        }
      }

      daw_plan_ahead_settle(project, ahead);
    }

    for (size_t i = 0; i < project->n_tracks; i++) {
      any |= ahead[i];
    }
  }

  if (any) {
    /* a track moving sides keeps what it had (the other plan's) */
    song->ahead = daw_plan_build_ahead(project, prev_ahead, prev, engine->host,
                                       1, ahead, err, errlen);
    song->plan = song->ahead ? daw_plan_build_around(project, prev, prev_ahead,
                                                     engine->host, 1,
                                                     song->ahead, err, errlen)
                             : NULL;
    song->slots = song->plan ? calloc(daw_plan_slots(song->ahead) + 1,
                                      sizeof(*song->slots))
                             : NULL;

    if (song->plan && !song->slots) {
      snprintf(err, errlen, "out of memory");
    }
  }

  else if (!engine->ahead_on || ahead) {
    song->plan = daw_plan_build_live_from(project, prev, prev_ahead,
                                          engine->host, err, errlen);
  }

  else {
    snprintf(err, errlen, "out of memory");
  }

  free(ahead);
  if (!song->plan || (song->ahead && !song->slots)) {
    return 0;
  }

  if (song->ahead) {
    /* the slots' frames between the sides: the window's longest and
     * two blocks more (AHEAD_MAX_MS), a power of two a slot; a row of
     * the ahead plan's meters per record */
    uint32_t rf = 1;
    while (rf <
           (uint64_t)engine->rate * AHEAD_MAX_MS / 1000 + 4 * DAW_MAX_BLOCK) {
      rf <<= 1;
    }

    size_t nm;
    daw_plan_meters(song->ahead, &nm);
    song->ring_frames = rf;
    song->ring =
        calloc((daw_plan_slots(song->ahead) ? daw_plan_slots(song->ahead) : 1) *
                   (size_t)rf * 2,
               sizeof(float));
    song->meter_n = nm * DAW_METER_VALUES;
    song->rec_meters = calloc(
        (size_t)REC_RING * (song->meter_n ? song->meter_n : 1), sizeof(float));

    if (!song->ring || !song->rec_meters) {
      snprintf(err, errlen, "out of memory");
      return 0;
    }
  }

  DAW_PLAN *const both[2] = {song->plan, song->ahead};
  for (int k = 0; k < 2 && both[k]; k++) {
    daw_plan_sleep(both[k], DAW_PLAN_SLEEP_DB);
    /* out of memory for the pool's state: on the one thread; the ahead
     * plan on its own thread none (the realtime workers are the live
     * side's) */
    (void)daw_plan_pool(both[k],
                        k == 1 && engine->window ? NULL : engine->pool);
  }

  return 1;
}

/* plans_build; failing, the instances a plan built by then took go back: the
 * song playing still plays them */
static int song_plans(DAW_ENGINE *engine, SONG *song,
                      const DAW_PROJECT *project, char *err, size_t errlen) {
  if (plans_build(engine, song, project, err, errlen)) {
    return 1;
  }

  DAW_PLAN *prev = engine->latest ? engine->latest->plan : NULL;
  DAW_PLAN *prev_ahead = engine->latest ? engine->latest->ahead : NULL;

  daw_plan_hand_back(song->ahead, prev_ahead, prev);
  daw_plan_hand_back(song->plan, prev, prev_ahead);
  return 0;
}

void daw_engine_free(DAW_ENGINE *engine) {
  if (!engine) {
    return;
  }

  ahead_stop(engine);
  daw_engine_collect(engine);
  const CMD *cmd;

  while ((cmd = daw_ring_peek(&engine->cmds))) {
    if (cmd->kind == CMD_SONG) {
      song_free(cmd->song);
    }

    else if (cmd->kind == CMD_PREVIEW) {
      preview_free(cmd->preview);
    }

    daw_ring_pop(&engine->cmds);
  }

  /* the songs on the way between the two sides: forwarded, switched to
   * by the ahead side (its own and those in its records), the live
   * side's -- each once */
  while ((cmd = daw_ring_peek(&engine->a.in))) {
    if (cmd->kind == CMD_SONG) {
      song_free(cmd->song);
    }

    daw_ring_pop(&engine->a.in);
  }

  SONG *last = engine->song;
  const REC *record;

  while ((record = daw_ring_peek(&engine->recs))) {
    if (record->song && record->song != last &&
        record->song != engine->a.song) {
      last = record->song;
      song_free(last);
    }

    daw_ring_pop(&engine->recs);
  }

  if (engine->a.song != engine->song) {
    song_free(engine->a.song);
  }

  song_free(engine->song);
  preview_free(engine->preview);
  daw_ring_fini(&engine->a.in);
  daw_ring_fini(&engine->recs);
  daw_ring_fini(&engine->cmds);
  daw_ring_fini(&engine->garbage);
  daw_ring_fini(&engine->seen);
  daw_ring_fini(&engine->played);
  daw_ring_fini(&engine->sx_seen);
  daw_ring_fini(&engine->sx_seen_len);

  if (engine->sx_job) {
    atomic_store(&engine->sx_job->done, 1);
  }

  free(engine);
}

void daw_engine_collect(DAW_ENGINE *engine) {
  SONG *const *songs;
  while ((songs = daw_ring_peek(&engine->garbage))) {
    /* the songs come back in the order they were installed */
    engine->retired = (*songs)->generation > engine->retired
                          ? (*songs)->generation
                          : engine->retired;
    song_free(*songs);
    daw_ring_pop(&engine->garbage);
  }

  DAW_PREVIEW *const *previews;
  while ((previews = daw_ring_peek(&engine->played))) {
    preview_free(*previews);
    daw_ring_pop(&engine->played);
  }
}

static int send(DAW_ENGINE *engine, CMD cmd) {
  return daw_ring_push(&engine->cmds, &cmd);
}

int daw_engine_preview(DAW_ENGINE *engine, DAW_PREVIEW *preview) {
  daw_engine_collect(engine);
  if (!send(engine, (CMD){.kind = CMD_PREVIEW, .preview = preview})) {
    preview_free(preview);
    return 0;
  }

  return 1;
}

uint32_t daw_engine_generation(const DAW_ENGINE *engine) {
  return engine->generation;
}

uint32_t daw_engine_retired(const DAW_ENGINE *engine) {
  return engine->retired;
}

int daw_engine_install(DAW_ENGINE *engine, const DAW_PROJECT *project,
                       char *err, size_t errlen) {
  daw_engine_collect(engine);
  if (project->rate != engine->rate) {
    snprintf(err, errlen, "the project is at %u Hz, the engine at %u Hz",
             project->rate, engine->rate);
    return 0;
  }

  /* the push below can't fail once there's room: one producer */
  if (daw_ring_space(&engine->cmds) == 0) {
    snprintf(err, errlen, DAW_ENGINE_BUSY);
    return 0;
  }

  SONG *song = calloc(1, sizeof(*song));
  if (!song) {
    snprintf(err, errlen, "out of memory");
    return 0;
  }

  /* before the plans: nothing past them may fail, they've taken the playing
   * song's instances */
  song->held =
      calloc(project->n_tracks ? project->n_tracks : 1, sizeof(*song->held));
  song->held_ahead = calloc(project->n_tracks ? project->n_tracks : 1,
                            sizeof(*song->held_ahead));

  if (!song->held || !song->held_ahead) {
    snprintf(err, errlen, "out of memory");
    song_free(song);
    return 0;
  }

  song->score = daw_score_build(project, err, errlen);
  if (!song->score || !song_plans(engine, song, project, err, errlen)) {
    song_free(song);
    return 0;
  }

  song->generation = ++engine->generation;
  send(engine, (CMD){.kind = CMD_SONG, .song = song});
  engine->latest = song;

  return 1;
}

int daw_engine_play(DAW_ENGINE *engine) {
  return daw_engine_play_count(engine, 0);
}

int daw_engine_play_count(DAW_ENGINE *engine, uint32_t bars) {
  return send(engine, (CMD){.kind = CMD_PLAY, .a = bars});
}

int daw_engine_record(DAW_ENGINE *engine, DAW_CAPTURE *capture) {
  return send(engine, (CMD){.kind = CMD_RECORD, .capture = capture});
}

int daw_engine_stop(DAW_ENGINE *engine) {
  return send(engine, (CMD){.kind = CMD_STOP});
}

int daw_engine_locate(DAW_ENGINE *engine, int64_t tick) {
  return send(engine, (CMD){.kind = CMD_LOCATE, .a = tick});
}

int daw_engine_loop(DAW_ENGINE *engine, int on, int64_t start, int64_t end) {
  return send(
      engine,
      (CMD){.kind = CMD_LOOP, .on = on && end > start, .a = start, .b = end});
}

int daw_engine_threads(DAW_ENGINE *engine, unsigned threads, int adapt) {
  return send(engine, (CMD){.kind = CMD_THREADS,
                            .index = threads,
                            .on = adapt,
                            .pool = engine->pool});
}

int daw_engine_metronome(DAW_ENGINE *engine, int on) {
  return send(engine, (CMD){.kind = CMD_METRONOME, .on = on});
}

int daw_engine_note(DAW_ENGINE *engine, uint32_t track_id,
                    DAW_NOTE_EVENT event) {
  return send(engine,
              (CMD){.kind = CMD_NOTE, .track_id = track_id, .ev = event});
}

/* a listener a command, staged (index); the last (k of them, index k -
 * 1; none: index 0, k 0) puts them in place at once */
int daw_engine_midi_listen(DAW_ENGINE *engine,
                           const DAW_ENGINE_LISTENER *listener, size_t count) {
  count = count < DAW_ENGINE_LISTENERS ? count : DAW_ENGINE_LISTENERS;
  if (daw_ring_space(&engine->cmds) < (count ? count : 1)) {
    return 0;
  }

  for (size_t i = 0; i < count; i++) {
    send(engine, (CMD){.kind = CMD_MIDI_LISTEN,
                       .track_id = listener[i].track_id,
                       .index = (uint32_t)i,
                       .k = (uint32_t)count,
                       .on = listener[i].port | listener[i].channel << 8 |
                             (listener[i].play != 0) << 16 |
                             (listener[i].mpe & 3) << 17 |
                             (listener[i].bend & 0x7f) << 19});
  }

  return count || send(engine, (CMD){.kind = CMD_MIDI_LISTEN});
}

int daw_engine_sysex_send(DAW_ENGINE *engine, DAW_ENGINE_SYSEX *sysex) {
  atomic_store(&sysex->sent, 0);
  atomic_store(&sysex->done, 0);
  return send(engine, (CMD){.kind = CMD_SYSEX, .sysex = sysex});
}

size_t daw_engine_sysex_seen(DAW_ENGINE *engine, uint8_t *buf, size_t cap,
                             uint8_t *port) {
  const SX_SEEN *h = daw_ring_peek(&engine->sx_seen_len);
  if (!h) {
    return 0;
  }

  const SX_SEEN sx_seen = *h;
  for (uint32_t i = 0; i < sx_seen.len; i++) {
    const uint8_t *bytes = daw_ring_peek(&engine->sx_seen);
    if (bytes && i < cap) {
      buf[i] = *bytes;
    }

    daw_ring_pop(&engine->sx_seen);
  }

  daw_ring_pop(&engine->sx_seen_len);
  if (port) {
    *port = sx_seen.port;
  }

  return sx_seen.len < cap ? sx_seen.len : cap;
}

int daw_engine_midi_track(DAW_ENGINE *engine, uint32_t track_id) {
  const DAW_ENGINE_LISTENER listener = {track_id, DAW_MIDI_PORT_ANY, 0, 1, 0,
                                        0};
  return daw_engine_midi_listen(engine, &listener, track_id ? 1 : 0);
}

size_t daw_engine_midi_seen(DAW_ENGINE *engine, DAW_MIDI_EVENT *out,
                            size_t max) {
  size_t count = 0;
  const DAW_MIDI_EVENT *event;

  while (count < max && (event = daw_ring_peek(&engine->seen))) {
    out[count++] = *event;
    daw_ring_pop(&engine->seen);
  }

  return count;
}

int daw_engine_param(DAW_ENGINE *engine, uint32_t device_id, uint32_t index,
                     float value) {
  if (!send(engine, (CMD){.kind = CMD_PARAM,
                          .track_id = device_id,
                          .index = index,
                          .value = value})) {
    return 0;
  }

  /* the song after this one knows the instance has it */
  if (engine->latest) {
    daw_plan_shadow(engine->latest->plan, device_id, index, value);
  }

  return 1;
}

int daw_engine_mixer(DAW_ENGINE *engine, uint32_t track_id, float volume,
                     float pan) {
  return send(engine, (CMD){.kind = CMD_MIXER,
                            .track_id = track_id,
                            .value = volume,
                            .pan = pan});
}

int daw_engine_send(DAW_ENGINE *engine, uint32_t track_id, uint32_t idx,
                    float gain) {
  return send(engine, (CMD){.kind = CMD_SEND,
                            .track_id = track_id,
                            .index = idx,
                            .value = gain});
}

int daw_engine_track(DAW_ENGINE *engine, uint32_t track_id, int mute,
                     int solo) {
  return send(
      engine,
      (CMD){.kind = CMD_TRACK, .track_id = track_id, .on = mute, .solo = solo});
}

int daw_engine_chain(DAW_ENGINE *engine, uint32_t rack_id, uint32_t index,
                     const DAW_MIXER *mixer) {
  return send(engine, (CMD){.kind = CMD_CHAIN,
                            .track_id = rack_id,
                            .index = index,
                            .value = mixer->volume,
                            .pan = mixer->pan,
                            .on = mixer->mute,
                            .solo = mixer->solo});
}

int daw_engine_chain_send(DAW_ENGINE *engine, uint32_t rack_id, uint32_t index,
                          uint32_t idx, float gain) {
  return send(engine, (CMD){.kind = CMD_CHAIN_SEND,
                            .track_id = rack_id,
                            .index = index,
                            .k = idx,
                            .value = gain});
}

int daw_engine_state(DAW_ENGINE *engine, DAW_ENGINE_STATE *state) {
  return daw_seqlock_read(&engine->state, state);
}

static float load_f(_Atomic uint32_t *w) {
  uint32_t bits = atomic_load_explicit(w, memory_order_relaxed);
  float f;
  memcpy(&f, &bits, sizeof(f));

  return f;
}

DAW_METER daw_engine_input_meter(DAW_ENGINE *engine, size_t track) {
  DAW_METER meter = {{0, 0}, {0, 0}};
  if (track < DAW_ENGINE_METERS - 1) {
    meter.peak[0] = load_f(&engine->in_meters[track][0]);
    meter.peak[1] = load_f(&engine->in_meters[track][1]);
  }

  return meter;
}

DAW_METER daw_engine_meter(DAW_ENGINE *engine, size_t i) {
  DAW_METER meter = {{0, 0}, {0, 0}};
  if (i < DAW_ENGINE_METERS) {
    meter.peak[0] = load_f(&engine->meters[i][0]);
    meter.peak[1] = load_f(&engine->meters[i][1]);
    meter.rms[0] = load_f(&engine->meters[i][2]);
    meter.rms[1] = load_f(&engine->meters[i][3]);
  }

  return meter;
}
