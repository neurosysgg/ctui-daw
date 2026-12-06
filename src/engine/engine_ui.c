#include "engine_internal.h"

static void preview_free(DAW_PREVIEW *p) {
  if (p) {
    free(p->frames);
    free(p);
  }
}

static void song_free(SONG *s) {
  if (s) {
    daw_plan_free(s->plan);
    daw_plan_free(s->ahead);
    free(s->slots);
    free(s->ring);
    free(s->rec_meters);
    daw_score_free(s->score);
    free(s->held);
    free(s->held_ahead);
    free(s);
  }
}

DAW_ENGINE *daw_engine_new(uint32_t rate) {
  DAW_ENGINE *e = calloc(1, sizeof(*e));
  if (!e) {
    return NULL;
  }
  e->rate = rate;
  if (!daw_ring_init(&e->cmds, sizeof(CMD), CMD_RING) ||
      !daw_ring_init(&e->garbage, sizeof(SONG *), GARBAGE_RING) ||
      !daw_ring_init(&e->seen, sizeof(DAW_MIDI_EVENT), SEEN_RING) ||
      !daw_ring_init(&e->played, sizeof(DAW_PREVIEW *), PREVIEW_RING) ||
      !daw_ring_init(&e->a.in, sizeof(CMD), CMD_RING) ||
      !daw_ring_init(&e->recs, sizeof(REC), REC_RING) ||
      !daw_ring_init(&e->sx_seen, 1, DAW_ENGINE_SYSEX_SEEN) ||
      !daw_ring_init(&e->sx_seen_len, sizeof(SX_SEEN), 1024)) {
    daw_ring_fini(&e->sx_seen);
    daw_ring_fini(&e->sx_seen_len);
    daw_ring_fini(&e->cmds);
    daw_ring_fini(&e->garbage);
    daw_ring_fini(&e->seen);
    daw_ring_fini(&e->played);
    daw_ring_fini(&e->a.in);
    daw_ring_fini(&e->recs);
    free(e);
    return NULL;
  }
  daw_seqlock_init(&e->state, &e->state_words, sizeof(e->state_words));
  udsp_osc_init(&e->click, UDSP_OSC_SINE, 1);
  udsp_ramp_init(&e->click_env, rate * CLICK_MS / 1000);
  return e;
}

uint32_t daw_engine_rate(const DAW_ENGINE *e) { return e->rate; }

DAW_PLAN *daw_engine_plan(DAW_ENGINE *e) {
  return e->latest ? e->latest->plan : NULL;
}

void daw_engine_set_host(DAW_ENGINE *e, const struct DAW_HOST *host) {
  e->host = host;
}

void daw_engine_set_pool(DAW_ENGINE *e, struct DAW_POOL *pool) {
  e->pool = pool;
}

/* the ahead side's thread: records made up to what the live side
 * wants, asleep in between */
static void *ahead_main(void *arg) {
  DAW_ENGINE *e = arg;
  if (e->thread_start) {
    e->thread_start();
  }
  while (!atomic_load(&e->quit)) {
    const uint32_t bell = atomic_load(&e->bell);
    const uint64_t want = atomic_load_explicit(&e->want, memory_order_acquire);
    const uint64_t before = e->a.made, seq = e->a.seq;
    daw_engine_ahead_run(e, want);
    atomic_store_explicit(&e->made, e->a.made, memory_order_release);
    /* nothing to do, or nothing could be done (the rings full): until
     * the live side's next ring */
    if (e->a.made == before && e->a.seq == seq && !atomic_load(&e->quit)) {
      daw_pool_sleep(&e->bell, bell);
    }
  }
  return NULL;
}

static void ahead_stop(DAW_ENGINE *e) {
  if (e->threaded) {
    atomic_store(&e->quit, 1);
    atomic_fetch_add(&e->bell, 1);
    daw_pool_ring(&e->bell);
    pthread_join(e->thread, NULL);
    e->threaded = 0;
  }
}

void daw_engine_set_thread_start(DAW_ENGINE *e, void (*start)(void)) {
  e->thread_start = start;
}

int daw_engine_set_ahead(DAW_ENGINE *e, int on, uint32_t ms) {
  ahead_stop(e);
  e->ahead_on = on;
  ms = ms < AHEAD_MAX_MS ? ms : AHEAD_MAX_MS;
  e->window = on ? (uint32_t)((uint64_t)e->rate * ms / 1000) : 0;
  if (!e->window) {
    return 1;
  }
  atomic_store(&e->quit, 0);
  atomic_store(&e->want, e->taken + e->window);
  e->threaded = 1; /* before it starts: it reads it */
  if (pthread_create(&e->thread, NULL, ahead_main, e) != 0) {
    e->threaded = 0;
    e->window = 0;
  }
  return e->threaded;
}

int daw_engine_ahead_ready(DAW_ENGINE *e) {
  return atomic_load_explicit(&e->made, memory_order_acquire) >=
         atomic_load_explicit(&e->want, memory_order_relaxed);
}

uint32_t daw_engine_window(const DAW_ENGINE *e) { return e->window; }

void daw_engine_keep_live(DAW_ENGINE *e, uint32_t track_id) {
  e->ui_keep = track_id;
}

/* the song's plans: one, or split (the tracks that can, ahead -- none:
 * one); 0 with the reason in err */
static int plans_build(DAW_ENGINE *e, SONG *s, const DAW_PROJECT *p, char *err,
                       size_t errlen) {
  DAW_PLAN *prev = e->latest ? e->latest->plan : NULL;
  DAW_PLAN *prev_ahead = e->latest ? e->latest->ahead : NULL;
  uint8_t *ahead =
      e->ahead_on ? calloc(p->n_tracks ? p->n_tracks : 1, 1) : NULL;
  int any = 0;
  if (ahead) {
    daw_plan_ahead_tracks(p, e->ui_keep, ahead);
    if (e->window && e->latest) {
      /* a track live in the song before stays live: the ahead side,
       * a window ahead, can't take an instance the live side is still
       * playing (notes/daw-threads.md a4) -- one live because
       * it was played on the keyboard (ui_keep), armed, learned */
      for (size_t i = 0; i < p->n_tracks; i++) {
        size_t t;
        const uint32_t id = p->tracks[i]->id;
        if (daw_engine_track_index(e->latest, id, &t) &&
            !daw_plan_ahead_has(prev_ahead, id)) {
          ahead[i] = 0;
        }
      }
      daw_plan_ahead_settle(p, ahead);
    }
    for (size_t i = 0; i < p->n_tracks; i++) {
      any |= ahead[i];
    }
  }
  if (any) {
    /* a track moving sides keeps what it had (the other plan's) */
    s->ahead = daw_plan_build_ahead(p, prev_ahead, prev, e->host, 1, ahead, err,
                                    errlen);
    s->plan = s->ahead ? daw_plan_build_around(p, prev, prev_ahead, e->host, 1,
                                               s->ahead, err, errlen)
                       : NULL;
    s->slots = s->plan ? calloc(daw_plan_slots(s->ahead) + 1, sizeof(*s->slots))
                       : NULL;
    if (s->plan && !s->slots) {
      snprintf(err, errlen, "out of memory");
    }
  } else if (!e->ahead_on || ahead) {
    s->plan =
        daw_plan_build_live_from(p, prev, prev_ahead, e->host, err, errlen);
  } else {
    snprintf(err, errlen, "out of memory");
  }
  free(ahead);
  if (!s->plan || (s->ahead && !s->slots)) {
    return 0;
  }
  if (s->ahead) {
    /* the slots' frames between the sides: the window's longest and
     * two blocks more (AHEAD_MAX_MS), a power of two a slot; a row of
     * the ahead plan's meters per record */
    uint32_t rf = 1;
    while (rf < (uint64_t)e->rate * AHEAD_MAX_MS / 1000 + 4 * DAW_MAX_BLOCK) {
      rf <<= 1;
    }
    size_t nm;
    daw_plan_meters(s->ahead, &nm);
    s->ring_frames = rf;
    s->ring = calloc((daw_plan_slots(s->ahead) ? daw_plan_slots(s->ahead) : 1) *
                         (size_t)rf * 2,
                     sizeof(float));
    s->meter_n = nm * DAW_METER_VALUES;
    s->rec_meters =
        calloc((size_t)REC_RING * (s->meter_n ? s->meter_n : 1), sizeof(float));
    if (!s->ring || !s->rec_meters) {
      snprintf(err, errlen, "out of memory");
      return 0;
    }
  }
  DAW_PLAN *const both[2] = {s->plan, s->ahead};
  for (int k = 0; k < 2 && both[k]; k++) {
    daw_plan_sleep(both[k], DAW_PLAN_SLEEP_DB);
    /* out of memory for the pool's state: on the one thread; the ahead
     * plan on its own thread none (the realtime workers are the live
     * side's) */
    (void)daw_plan_pool(both[k], k == 1 && e->window ? NULL : e->pool);
  }
  return 1;
}

/* plans_build; failing, the instances a plan built by then took go back: the
 * song playing still plays them */
static int song_plans(DAW_ENGINE *e, SONG *s, const DAW_PROJECT *p, char *err,
                      size_t errlen) {
  if (plans_build(e, s, p, err, errlen)) {
    return 1;
  }
  DAW_PLAN *prev = e->latest ? e->latest->plan : NULL;
  DAW_PLAN *prev_ahead = e->latest ? e->latest->ahead : NULL;
  daw_plan_hand_back(s->ahead, prev_ahead, prev);
  daw_plan_hand_back(s->plan, prev, prev_ahead);
  return 0;
}

void daw_engine_free(DAW_ENGINE *e) {
  if (!e) {
    return;
  }
  ahead_stop(e);
  daw_engine_collect(e);
  const CMD *c;
  while ((c = daw_ring_peek(&e->cmds))) {
    if (c->kind == CMD_SONG) {
      song_free(c->song);
    } else if (c->kind == CMD_PREVIEW) {
      preview_free(c->preview);
    }
    daw_ring_pop(&e->cmds);
  }
  /* the songs on the way between the two sides: forwarded, switched to
   * by the ahead side (its own and those in its records), the live
   * side's -- each once */
  while ((c = daw_ring_peek(&e->a.in))) {
    if (c->kind == CMD_SONG) {
      song_free(c->song);
    }
    daw_ring_pop(&e->a.in);
  }
  SONG *last = e->song;
  const REC *r;
  while ((r = daw_ring_peek(&e->recs))) {
    if (r->song && r->song != last && r->song != e->a.song) {
      last = r->song;
      song_free(last);
    }
    daw_ring_pop(&e->recs);
  }
  if (e->a.song != e->song) {
    song_free(e->a.song);
  }
  song_free(e->song);
  preview_free(e->preview);
  daw_ring_fini(&e->a.in);
  daw_ring_fini(&e->recs);
  daw_ring_fini(&e->cmds);
  daw_ring_fini(&e->garbage);
  daw_ring_fini(&e->seen);
  daw_ring_fini(&e->played);
  daw_ring_fini(&e->sx_seen);
  daw_ring_fini(&e->sx_seen_len);
  if (e->sx_job) {
    atomic_store(&e->sx_job->done, 1);
  }
  free(e);
}

void daw_engine_collect(DAW_ENGINE *e) {
  SONG *const *s;
  while ((s = daw_ring_peek(&e->garbage))) {
    /* the songs come back in the order they were installed */
    e->retired = (*s)->generation > e->retired ? (*s)->generation : e->retired;
    song_free(*s);
    daw_ring_pop(&e->garbage);
  }
  DAW_PREVIEW *const *p;
  while ((p = daw_ring_peek(&e->played))) {
    preview_free(*p);
    daw_ring_pop(&e->played);
  }
}

static int send(DAW_ENGINE *e, CMD c) { return daw_ring_push(&e->cmds, &c); }

int daw_engine_preview(DAW_ENGINE *e, DAW_PREVIEW *p) {
  daw_engine_collect(e);
  if (!send(e, (CMD){.kind = CMD_PREVIEW, .preview = p})) {
    preview_free(p);
    return 0;
  }
  return 1;
}

uint32_t daw_engine_generation(const DAW_ENGINE *e) { return e->generation; }

uint32_t daw_engine_retired(const DAW_ENGINE *e) { return e->retired; }

int daw_engine_install(DAW_ENGINE *e, const DAW_PROJECT *p, char *err,
                       size_t errlen) {
  daw_engine_collect(e);
  if (p->rate != e->rate) {
    snprintf(err, errlen, "the project is at %u Hz, the engine at %u Hz",
             p->rate, e->rate);
    return 0;
  }
  /* the push below can't fail once there's room: one producer */
  if (daw_ring_space(&e->cmds) == 0) {
    snprintf(err, errlen, "the engine is busy");
    return 0;
  }
  SONG *s = calloc(1, sizeof(*s));
  if (!s) {
    snprintf(err, errlen, "out of memory");
    return 0;
  }
  /* before the plans: nothing past them may fail, they've taken the playing
   * song's instances */
  s->held = calloc(p->n_tracks ? p->n_tracks : 1, sizeof(*s->held));
  s->held_ahead = calloc(p->n_tracks ? p->n_tracks : 1, sizeof(*s->held_ahead));
  if (!s->held || !s->held_ahead) {
    snprintf(err, errlen, "out of memory");
    song_free(s);
    return 0;
  }
  s->score = daw_score_build(p, err, errlen);
  if (!s->score || !song_plans(e, s, p, err, errlen)) {
    song_free(s);
    return 0;
  }
  s->generation = ++e->generation;
  send(e, (CMD){.kind = CMD_SONG, .song = s});
  e->latest = s;
  return 1;
}

int daw_engine_play(DAW_ENGINE *e) { return daw_engine_play_count(e, 0); }

int daw_engine_play_count(DAW_ENGINE *e, uint32_t bars) {
  return send(e, (CMD){.kind = CMD_PLAY, .a = bars});
}

int daw_engine_record(DAW_ENGINE *e, DAW_CAPTURE *c) {
  return send(e, (CMD){.kind = CMD_RECORD, .capture = c});
}

int daw_engine_stop(DAW_ENGINE *e) { return send(e, (CMD){.kind = CMD_STOP}); }

int daw_engine_locate(DAW_ENGINE *e, int64_t tick) {
  return send(e, (CMD){.kind = CMD_LOCATE, .a = tick});
}

int daw_engine_loop(DAW_ENGINE *e, int on, int64_t start, int64_t end) {
  return send(
      e,
      (CMD){.kind = CMD_LOOP, .on = on && end > start, .a = start, .b = end});
}

int daw_engine_threads(DAW_ENGINE *e, unsigned threads, int adapt) {
  return send(e, (CMD){.kind = CMD_THREADS,
                       .index = threads,
                       .on = adapt,
                       .pool = e->pool});
}

int daw_engine_metronome(DAW_ENGINE *e, int on) {
  return send(e, (CMD){.kind = CMD_METRONOME, .on = on});
}

int daw_engine_note(DAW_ENGINE *e, uint32_t track_id, DAW_NOTE_EVENT ev) {
  return send(e, (CMD){.kind = CMD_NOTE, .track_id = track_id, .ev = ev});
}

/* a listener a command, staged (index); the last (k of them, index k -
 * 1; none: index 0, k 0) puts them in place at once */
int daw_engine_midi_listen(DAW_ENGINE *e, const DAW_ENGINE_LISTENER *l,
                           size_t n) {
  n = n < DAW_ENGINE_LISTENERS ? n : DAW_ENGINE_LISTENERS;
  if (daw_ring_space(&e->cmds) < (n ? n : 1)) {
    return 0;
  }
  for (size_t i = 0; i < n; i++) {
    send(e, (CMD){.kind = CMD_MIDI_LISTEN,
                  .track_id = l[i].track_id,
                  .index = (uint32_t)i,
                  .k = (uint32_t)n,
                  .on = l[i].port | l[i].channel << 8 | (l[i].play != 0) << 16 |
                        (l[i].mpe & 3) << 17 | (l[i].bend & 0x7f) << 19});
  }
  return n || send(e, (CMD){.kind = CMD_MIDI_LISTEN});
}

int daw_engine_sysex_send(DAW_ENGINE *e, DAW_ENGINE_SYSEX *s) {
  atomic_store(&s->sent, 0);
  atomic_store(&s->done, 0);
  return send(e, (CMD){.kind = CMD_SYSEX, .sysex = s});
}

size_t daw_engine_sysex_seen(DAW_ENGINE *e, uint8_t *buf, size_t cap,
                             uint8_t *port) {
  const SX_SEEN *h = daw_ring_peek(&e->sx_seen_len);
  if (!h) {
    return 0;
  }
  const SX_SEEN m = *h;
  for (uint32_t i = 0; i < m.len; i++) {
    const uint8_t *b = daw_ring_peek(&e->sx_seen);
    if (b && i < cap) {
      buf[i] = *b;
    }
    daw_ring_pop(&e->sx_seen);
  }
  daw_ring_pop(&e->sx_seen_len);
  if (port) {
    *port = m.port;
  }
  return m.len < cap ? m.len : cap;
}

int daw_engine_midi_track(DAW_ENGINE *e, uint32_t track_id) {
  const DAW_ENGINE_LISTENER l = {track_id, DAW_MIDI_PORT_ANY, 0, 1, 0, 0};
  return daw_engine_midi_listen(e, &l, track_id ? 1 : 0);
}

size_t daw_engine_midi_seen(DAW_ENGINE *e, DAW_MIDI_EVENT *out, size_t max) {
  size_t n = 0;
  const DAW_MIDI_EVENT *ev;
  while (n < max && (ev = daw_ring_peek(&e->seen))) {
    out[n++] = *ev;
    daw_ring_pop(&e->seen);
  }
  return n;
}

int daw_engine_param(DAW_ENGINE *e, uint32_t device_id, uint32_t index,
                     float value) {
  if (!send(e, (CMD){.kind = CMD_PARAM,
                     .track_id = device_id,
                     .index = index,
                     .value = value})) {
    return 0;
  }
  /* the song after this one knows the instance has it */
  if (e->latest) {
    daw_plan_shadow(e->latest->plan, device_id, index, value);
  }
  return 1;
}

int daw_engine_mixer(DAW_ENGINE *e, uint32_t track_id, float volume,
                     float pan) {
  return send(e, (CMD){.kind = CMD_MIXER,
                       .track_id = track_id,
                       .value = volume,
                       .pan = pan});
}

int daw_engine_send(DAW_ENGINE *e, uint32_t track_id, uint32_t k, float gain) {
  return send(
      e,
      (CMD){.kind = CMD_SEND, .track_id = track_id, .index = k, .value = gain});
}

int daw_engine_track(DAW_ENGINE *e, uint32_t track_id, int mute, int solo) {
  return send(
      e,
      (CMD){.kind = CMD_TRACK, .track_id = track_id, .on = mute, .solo = solo});
}

int daw_engine_chain(DAW_ENGINE *e, uint32_t rack_id, uint32_t index,
                     const DAW_MIXER *m) {
  return send(e, (CMD){.kind = CMD_CHAIN,
                       .track_id = rack_id,
                       .index = index,
                       .value = m->volume,
                       .pan = m->pan,
                       .on = m->mute,
                       .solo = m->solo});
}

int daw_engine_chain_send(DAW_ENGINE *e, uint32_t rack_id, uint32_t index,
                          uint32_t k, float gain) {
  return send(e, (CMD){.kind = CMD_CHAIN_SEND,
                       .track_id = rack_id,
                       .index = index,
                       .k = k,
                       .value = gain});
}

int daw_engine_state(DAW_ENGINE *e, DAW_ENGINE_STATE *st) {
  return daw_seqlock_read(&e->state, st);
}

static float load_f(_Atomic uint32_t *w) {
  uint32_t u = atomic_load_explicit(w, memory_order_relaxed);
  float f;
  memcpy(&f, &u, sizeof(f));
  return f;
}

DAW_METER daw_engine_input_meter(DAW_ENGINE *e, size_t track) {
  DAW_METER m = {{0, 0}, {0, 0}};
  if (track < DAW_ENGINE_METERS - 1) {
    m.peak[0] = load_f(&e->in_meters[track][0]);
    m.peak[1] = load_f(&e->in_meters[track][1]);
  }
  return m;
}

DAW_METER daw_engine_meter(DAW_ENGINE *e, size_t i) {
  DAW_METER m = {{0, 0}, {0, 0}};
  if (i < DAW_ENGINE_METERS) {
    m.peak[0] = load_f(&e->meters[i][0]);
    m.peak[1] = load_f(&e->meters[i][1]);
    m.rms[0] = load_f(&e->meters[i][2]);
    m.rms[1] = load_f(&e->meters[i][3]);
  }
  return m;
}
