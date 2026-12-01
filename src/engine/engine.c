#include "engine_internal.h"

/* --- the realtime side: the live one --------------------------------------
 * It replays the ahead side's records (engine_ahead.c: the transport's
 * master): each record's frames through the live plan, the ahead plan's
 * outputs taken from the song's ring, the transport and its changes as
 * the record says (notes/daw-threads.md a2), cut further at
 * live MIDI; the live tracks' notes from its own cursor on the score,
 * the capture, the click, the preview, the meters, what's published. */

/* at offset frames into the live plan's next process */
static void note_at(SONG *s, uint32_t track, uint32_t offset,
                    const DAW_NOTE_EVENT *ev) {
  uint64_t *h = &s->held[track][ev->pitch >> 6];
  const uint64_t bit = 1ull << (ev->pitch & 63);
  *h = ev->on ? *h | bit : *h & ~bit;
  daw_plan_note_at(s->plan, track, offset, ev);
}

static void note(SONG *s, uint32_t track, const DAW_NOTE_EVENT *ev) {
  note_at(s, track, 0, ev);
}

/* every held note off: a stop, a jump */
static void all_off(SONG *s) {
  for (size_t t = 0; s && t < s->score->n_tracks; t++) {
    for (int w = 0; w < 2; w++) {
      while (s->held[t][w]) {
        int bit = __builtin_ctzll(s->held[t][w]);
        DAW_NOTE_EVENT ev = {0, (uint8_t)(w * 64 + bit), 0.0f, 0};
        note(s, (uint32_t)t, &ev);
      }
    }
  }
}

/* the playhead moved: the score's next note */
static void seek(DAW_ENGINE *e) {
  if (e->song) {
    e->next = daw_score_find(e->song->score, e->pos);
  }
}

static int bit(const uint64_t *set, uint8_t pitch) {
  return (int)((set[pitch >> 6] >> (pitch & 63)) & 1u);
}

static void bit_set(uint64_t *set, uint8_t pitch, int on) {
  const uint64_t b = 1ull << (pitch & 63);
  set[pitch >> 6] = on ? set[pitch >> 6] | b : set[pitch >> 6] & ~b;
}

/* recording MIDI (capture.h): track's notes as heard while the capture
 * runs, at the tick the performer heard (the latency back, not before
 * the pass began), on the track's MIDI lane (none: not recorded) */
static void rec_note(DAW_ENGINE *e, uint32_t track, int on, uint8_t p,
                     float velocity) {
  DAW_CAPTURE *c = e->cap;
  const int lane = c ? daw_capture_midi_lane(c, track) : -1;
  if (lane < 0 || e->cap_state != CAP_RUN || !c->notes || !e->song) {
    return;
  }
  uint64_t *held = e->rec_held[lane];
  if (!on && !bit(held, p)) {
    return;
  }
  int64_t q = e->pos - c->midi_latency;
  q = q < e->rec_from ? e->rec_from : q;
  const int64_t tick = daw_tempo_map_tick(&e->song->score->tempo, q);
  if (bit(held, p)) {
    /* struck again: its off first */
    daw_capture_note(c, (uint32_t)lane, tick, 0, p, 0.0f);
    bit_set(held, p, 0);
  }
  if (on) {
    bit_set(held, p, daw_capture_note(c, (uint32_t)lane, tick, 1, p, velocity));
    e->rec_vel[lane][p] = velocity;
  }
}

/* recording MIDI (m2): a controller of track's as heard while the
 * capture runs, at the tick the notes would be, as its clip lane's value
 * (a SysEx, m5c, as its bytes) */
static void rec_ctl(DAW_ENGINE *e, uint32_t track, const DAW_CTL_EVENT *ev) {
  DAW_CAPTURE *c = e->cap;
  const int lane = c ? daw_capture_midi_lane(c, track) : -1;
  if (lane < 0 || e->cap_state != CAP_RUN || !c->ctls || !e->song ||
      ev->kind == DAW_EV_POLY_PRESSURE) {
    return;
  }
  int64_t q = e->pos - c->midi_latency;
  q = q < e->rec_from ? e->rec_from : q;
  const int64_t tick = daw_tempo_map_tick(&e->song->score->tempo, q);
  if (ev->kind == DAW_EV_SYSEX) { /* m5c: its bytes kept */
    if (ev->data) {
      daw_capture_sysex(c, (uint32_t)lane, tick, ev->data, ev->len);
    }
    return;
  }
  const float v = ev->kind == DAW_EV_BEND      ? (ev->value + 1.0f) * 0.5f
                  : ev->kind == DAW_EV_PROGRAM ? (float)ev->number / 127.0f
                                               : ev->value;
  const int numbered = ev->kind == DAW_EV_CC || ev->kind == DAW_EV_CC14 ||
                       ev->kind == DAW_EV_RPN || ev->kind == DAW_EV_NRPN;
  daw_capture_ctl(c, (uint32_t)lane, tick, ev->kind, numbered ? ev->number : 0,
                  v);
}

/* m7 e5a: an MPE note's expression as heard while the capture runs, at
 * the tick the notes would be -- only while its note's being recorded */
static void rec_expr(DAW_ENGINE *e, uint32_t track, uint8_t pitch, int dim,
                     float v) {
  DAW_CAPTURE *c = e->cap;
  const int lane = c ? daw_capture_midi_lane(c, track) : -1;
  if (lane < 0 || e->cap_state != CAP_RUN || !c->ctls || !e->song ||
      !bit(e->rec_held[lane], pitch & 0x7f)) {
    return;
  }
  int64_t q = e->pos - c->midi_latency;
  q = q < e->rec_from ? e->rec_from : q;
  daw_capture_expr(c, (uint32_t)lane,
                   daw_tempo_map_tick(&e->song->score->tempo, q), pitch,
                   (uint8_t)dim, v);
}

/* the playhead about to jump (a loop's end, a locate, a tempo change):
 * the recorded notes sounding ended here, still held */
static void rec_cut(DAW_ENGINE *e) {
  if (!e->cap || !e->cap->notes || !e->song) {
    return;
  }
  const int64_t tick = daw_tempo_map_tick(&e->song->score->tempo, e->pos);
  for (uint32_t l = 0; l < e->cap->n_midi && l < DAW_CAPTURE_MIDI; l++) {
    for (int p = 0; p < 128; p++) {
      if (bit(e->rec_held[l], (uint8_t)p)) {
        daw_capture_note(e->cap, l, tick, 0, (uint8_t)p, 0.0f);
      }
    }
  }
}

/* ... and struck again where it landed */
static void rec_resume(DAW_ENGINE *e) {
  if (!e->cap || e->cap_state != CAP_RUN || !e->cap->notes || !e->song) {
    memset(e->rec_held, 0, sizeof e->rec_held);
    return;
  }
  const int64_t tick = daw_tempo_map_tick(&e->song->score->tempo, e->pos);
  for (uint32_t l = 0; l < e->cap->n_midi && l < DAW_CAPTURE_MIDI; l++) {
    for (int p = 0; p < 128; p++) {
      if (bit(e->rec_held[l], (uint8_t)p)) {
        bit_set(
            e->rec_held[l], (uint8_t)p,
            daw_capture_note(e->cap, l, tick, 1, (uint8_t)p, e->rec_vel[l][p]));
      }
    }
  }
}

/* the capture's next frames: where they sit on the timeline (a mark with
 * no frames after it moved instead; the marks full: the take ends
 * there) */
static void cap_stop(DAW_ENGINE *e);

static void cap_mark(DAW_ENGINE *e) {
  DAW_CAPTURE *c = e->cap;
  const uint32_t n = atomic_load_explicit(&c->n_marks, memory_order_relaxed);
  const uint64_t played =
      atomic_load_explicit(&c->played, memory_order_relaxed);
  if (n > 0 && c->mark[n - 1].file == played) {
    c->mark[n - 1].pos = e->pos; /* the UI reads them once it's done */
  } else if (n == DAW_CAPTURE_MARKS) {
    cap_stop(e);
  } else {
    c->mark[n] = (DAW_CAPTURE_MARK){played, e->pos};
    atomic_store_explicit(&c->n_marks, n + 1, memory_order_release);
  }
  e->rec_from = e->pos;
}

/* the capture let go: done (release, after every frame), the UI's */
static void cap_end(DAW_ENGINE *e) {
  memset(e->rec_held, 0, sizeof e->rec_held);
  if (e->cap) {
    atomic_store_explicit(&e->cap->done, 1, memory_order_release);
    e->cap = NULL;
  }
}

/* no more frames played into it: its tail, then done */
static void cap_stop(DAW_ENGINE *e) {
  rec_cut(e); /* what's held ends at the stop */
  memset(e->rec_held, 0, sizeof e->rec_held);
  e->cap_state = CAP_TAIL;
  e->cap_tail = e->cap->tail;
  if (e->cap_tail == 0) {
    cap_end(e);
  }
}

int daw_engine_same_tempo(const DAW_TEMPO_MAP *a, const DAW_TEMPO_MAP *b) {
  return a->n == b->n && memcmp(a->segs, b->segs, a->n * sizeof(*a->segs)) == 0;
}

int daw_engine_track_index(const SONG *s, uint32_t id, size_t *t) {
  for (size_t i = 0; i < s->score->n_tracks; i++) {
    if (s->score->track_ids[i] == id) {
      *t = i;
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
static void switch_song(DAW_ENGINE *e, const REC *r) {
  SONG *old = e->song, *s = r->song;
  daw_plan_start(s->plan);
  e->latency = daw_plan_latency(s->plan);
  if (old) {
    for (size_t t = 0; t < old->score->n_tracks; t++) {
      size_t nt;
      if ((old->held[t][0] | old->held[t][1]) &&
          daw_engine_track_index(s, old->score->track_ids[t], &nt)) {
        s->held[nt][0] |= old->held[t][0];
        s->held[nt][1] |= old->held[t][1];
      }
    }
  }
  const int moved = old && (r->flags & R_TEMPO);
  if (moved && e->cap && e->cap_state == CAP_RUN) {
    rec_cut(e); /* in the old tempo */
  }
  e->song = s;
  daw_engine_mout_switch(e, s->plan);
  e->pos = r->pos;
  seek(e);
  if (e->wants && !daw_plan_ahead_has(s->ahead, e->wants)) {
    e->wants = 0; /* live now */
  }
  if (moved && e->cap && e->cap_state == CAP_RUN) {
    cap_mark(e);
    rec_resume(e);
  }
  if (old) {
    daw_ring_push(&e->garbage, &old);
  }
  e->songs_flying--;
}

/* a command for a song's plan */
void daw_engine_to_plan(DAW_PLAN *pl, const CMD *c) {
  switch (c->kind) {
  case CMD_PARAM:
    daw_plan_param(pl, c->track_id, c->index, c->value);
    break;
  case CMD_MIXER:
    daw_plan_mixer(pl, c->track_id, c->value, c->pan);
    break;
  case CMD_SEND:
    daw_plan_send(pl, c->track_id, c->index, c->value);
    break;
  case CMD_TRACK:
    daw_plan_track(pl, c->track_id, c->on, c->solo);
    break;
  case CMD_CHAIN: {
    const DAW_PLAN_CHAIN ch = {c->value, c->pan, c->on, c->solo};
    daw_plan_chain(pl, c->track_id, c->index, &ch);
    break;
  }
  case CMD_CHAIN_SEND:
    daw_plan_chain_send(pl, c->track_id, c->index, c->k, c->value);
    break;
  default:
    break;
  }
}

/* c on to the ahead side; 0 its ring's full */
static int forward(DAW_ENGINE *e, const CMD *c) {
  return daw_ring_push(&e->a.in, c);
}

/* the transport's alone: the ahead side's, nothing of it here */
static int transport_only(const CMD *c) {
  return c->kind == CMD_PLAY || c->kind == CMD_STOP || c->kind == CMD_LOCATE ||
         c->kind == CMD_LOOP || c->kind == CMD_METRONOME;
}

static void commands(DAW_ENGINE *e) {
  const CMD *c;
  /* what follows a song is for it: taken once it's switched to -- but
   * the transport's go on to the ahead side meanwhile (it has the song
   * already; their records come after the song's either way) */
  while ((c = daw_ring_peek(&e->cmds)) && (!e->awaited || transport_only(c))) {
    switch (c->kind) {
    case CMD_SONG:
      /* the song it replaces goes back to be freed once the live side
       * gets to it (the UI may free it at once): room kept for each in
       * flight */
      if (daw_ring_space(&e->garbage) <= e->songs_flying || !forward(e, c)) {
        return;
      }
      e->songs_flying++;
      e->awaited = c->song;
      break;
    case CMD_PLAY:
    case CMD_STOP:
    case CMD_LOCATE:
    case CMD_LOOP:
    case CMD_METRONOME:
      /* the transport: the ahead side's, its changes coming back in the
       * records */
      if (!forward(e, c)) {
        return;
      }
      break;
    case CMD_RECORD:
      /* taken back while it runs: its tail first; replaced, or never
       * begun: done now */
      if (e->cap && !c->capture && e->cap_state == CAP_RUN) {
        cap_stop(e);
      } else if (e->cap && (c->capture || e->cap_state == CAP_WAIT)) {
        cap_end(e);
      }
      if (c->capture) {
        e->cap = c->capture;
        e->cap_state = CAP_WAIT;
      }
      break;
    case CMD_THREADS:
      e->rt_pool = c->pool;
      daw_pool_use(e->rt_pool, c->index);
      e->adapting = c->on && e->rt_pool;
      daw_adapt_init(&e->adapt, e->rate);
      break;
    case CMD_PARAM:
    case CMD_MIXER:
    case CMD_SEND:
    case CMD_TRACK:
    case CMD_CHAIN:
    case CMD_CHAIN_SEND:
      /* to both sides' plans: a device is in one, a fader's gains (a
       * send after it, the sum before it) may be in both */
      if (!forward(e, c)) {
        return;
      }
      if (e->song) {
        daw_engine_to_plan(e->song->plan, c);
      }
      break;
    case CMD_NOTE: {
      size_t t;
      if (!forward(e, c)) {
        return;
      }
      if (e->song && daw_engine_track_index(e->song, c->track_id, &t)) {
        /* a track hearing the keyboard with its monitoring off: recorded,
         * not played (m3) */
        int play = 1;
        for (uint32_t i = 0; i < e->n_listen; i++) {
          play =
              e->listen[i].track_id == c->track_id ? e->listen[i].play : play;
        }
        if (play || c->ev.on > 1) {
          note(e->song, (uint32_t)t, &c->ev);
        }
        if (c->ev.on <= 1) {
          rec_note(e, c->track_id, c->ev.on, c->ev.pitch, c->ev.velocity);
        }
        if (c->ev.on == 1 && e->song->ahead &&
            daw_plan_ahead_has(e->song->ahead, c->track_id)) {
          e->wants = c->track_id; /* played while ahead: heard late (a4) */
        }
      }
      break;
    }
    case CMD_SYSEX:
      if (e->sx_job && e->sx_job != c->sysex) {
        atomic_store_explicit(&e->sx_job->done, 1, memory_order_release);
      }
      e->sx_job = c->sysex;
      break;
    case CMD_MIDI_LISTEN:
      if (c->k && c->index < DAW_ENGINE_LISTENERS) {
        e->listen_next[c->index] =
            (DAW_ENGINE_LISTENER){c->track_id,
                                  (uint8_t)(c->on & 0xff),
                                  (uint8_t)((c->on >> 8) & 0xff),
                                  (uint8_t)((c->on >> 16) & 1),
                                  (uint8_t)((c->on >> 17) & 3),
                                  (uint8_t)((c->on >> 19) & 0x7f)};
      }
      if (c->index + 1 >= c->k) { /* the last: the list in place */
        e->n_listen = c->k < DAW_ENGINE_LISTENERS ? c->k : DAW_ENGINE_LISTENERS;
        memcpy(e->listen, e->listen_next, e->n_listen * sizeof *e->listen);
      }
      break;
    case CMD_PREVIEW:
      /* the one playing goes back first: wait for room */
      if (e->preview && daw_ring_space(&e->played) == 0) {
        return;
      }
      if (e->preview) {
        daw_ring_push(&e->played, &e->preview);
      }
      e->preview = c->preview;
      if (e->preview) {
        e->preview_smp = (UDSP_SAMPLE){e->preview->frames,
                                       e->preview->frame_count,
                                       e->preview->rate,
                                       e->preview->channels,
                                       0,
                                       0,
                                       60};
        udsp_sampler_note_on(&e->preview_voice, &e->preview_smp, 60, e->rate);
      }
      break;
    }
    daw_ring_pop(&e->cmds);
  }
}

static void click_start(DAW_ENGINE *e, int bar) {
  e->click.phase = 0;
  e->click.inc = udsp_osc_inc_millihz(
      bar ? CLICK_BAR_MILLIHZ : CLICK_BEAT_MILLIHZ, e->rate);
  e->click_env.value = 1.0f;
  e->click_env.target = 0.0f;
}

static void click_mix(DAW_ENGINE *e, float *out, uint32_t frames) {
  if (udsp_ramp_silent(&e->click_env)) {
    return;
  }
  udsp_osc_render(&e->click, e->click_mono, frames);
  for (uint32_t i = 0; i < frames; i++) {
    e->click_buf[2 * i] = e->click_buf[2 * i + 1] = e->click_mono[i];
  }
  udsp_ramp_stereo(&e->click_env, e->click_buf, frames);
  udsp_mix_add(out, e->click_buf, (size_t)frames * 2, CLICK_GAIN);
}

/* the preview into out, handed back once it's played */
static void preview_mix(DAW_ENGINE *e, float *out, uint32_t frames) {
  if (!e->preview) {
    return;
  }
  udsp_sampler_render(&e->preview_voice, e->click_buf, frames);
  udsp_mix_add(out, e->click_buf, (size_t)frames * 2, PREVIEW_GAIN);
  if (!e->preview_voice.playing && daw_ring_push(&e->played, &e->preview)) {
    e->preview = NULL;
  }
}

static void meters(DAW_ENGINE *e, uint32_t frames) {
  size_t n = 0;
  const float *m = e->song ? daw_plan_meters(e->song->plan, &n) : NULL;
  /* an ahead group's tracks are metered in the ahead plan, their values
   * in the records replayed (ahead_meters): each track's meter is in one
   * of the two, the other's zero */
  const float (*ma)[DAW_METER_VALUES] = e->ahead_meters;
  const float fall = expf(-(float)frames * 2.302585f / (PEAK_FALL_S * e->rate));
  const float a = 1.0f - expf(-(float)frames / (RMS_S * e->rate));
  for (size_t i = 0; i < DAW_ENGINE_METERS; i++) {
    for (int c = 0; c < 2; c++) {
      float peak = i < n ? m[i * DAW_METER_VALUES + DAW_METER_PEAK_L + c] : 0;
      float sq = i < n ? m[i * DAW_METER_VALUES + DAW_METER_SQ_L + c] : 0;
      const float pa = ma[i][DAW_METER_PEAK_L + c];
      peak = pa > peak ? pa : peak;
      sq += ma[i][DAW_METER_SQ_L + c];
      float held = e->peak[i][c] * fall;
      e->peak[i][c] = peak > held ? peak : held;
      e->ms[i][c] += (sq / (float)frames - e->ms[i][c]) * a;
      float v[2] = {e->peak[i][c], sqrtf(e->ms[i][c])};
      for (int k = 0; k < 2; k++) {
        uint32_t u;
        memcpy(&u, &v[k], sizeof(u));
        atomic_store_explicit(&e->meters[i][k * 2 + c], u,
                              memory_order_relaxed);
      }
    }
  }
  m = e->song ? daw_plan_input_meters(e->song->plan, &n) : NULL;
  for (size_t i = 0; i < DAW_ENGINE_METERS - 1; i++) {
    for (int c = 0; c < 2; c++) {
      float peak = i < n ? m[i * 2 + c] : 0;
      float held = e->in_peak[i][c] * fall;
      e->in_peak[i][c] = peak > held ? peak : held;
      uint32_t u;
      memcpy(&u, &e->in_peak[i][c], sizeof(u));
      atomic_store_explicit(&e->in_meters[i][c], u, memory_order_relaxed);
    }
  }
  if (e->song) {
    daw_plan_meters_reset(e->song->plan);
  }
  memset(e->ahead_meters, 0, sizeof e->ahead_meters);
}

static void publish(DAW_ENGINE *e) {
  /* rolling, the playhead is what's heard */
  int64_t heard = e->pos;
  if (e->flags & R_ROLLING) {
    heard = e->pos - e->latency;
    heard = heard < e->heard_from ? e->heard_from : heard;
  }
  DAW_ENGINE_STATE st = {
      .frame = heard,
      .latency = e->latency,
      .song_end = e->song ? e->song->score->end : 0,
      .generation = e->song ? e->song->generation : 0,
      .playing = !!(e->flags & R_PLAYING),
      .looping = !!(e->flags & R_LOOPING),
      .metronome = !!(e->flags & R_METRONOME),
      .recording = e->cap && e->cap_state == CAP_RUN,
      .counting = e->counting,
      .rec_from = e->rec_from,
      .xruns = e->xruns,
      .load = e->load,
      .threads = daw_pool_using(e->rt_pool),
      .ahead = e->window,
      .ahead_late = e->ahead_xruns,
      .ahead_wants = e->wants,
  };
  daw_seqlock_write(&e->state, &st);
}

void daw_engine_input(DAW_ENGINE *e, const float *const *in, uint32_t n) {
  for (uint32_t k = 0; k < DAW_ENGINE_INPUTS; k++) {
    e->in[k] = in && k < n ? in[k] : NULL;
  }
}

void daw_engine_midi(DAW_ENGINE *e, const DAW_MIDI_EVENT *ev, uint32_t n) {
  /* in offset order (a driver's are; a stable insertion keeps a note's
   * on before its off at one frame) */
  for (uint32_t i = 0; i < n && e->n_live < DAW_ENGINE_MIDI; i++) {
    uint32_t k = e->n_live++;
    while (k > 0 && e->live[k - 1].offset > ev[i].offset) {
      e->live[k] = e->live[k - 1];
      k--;
    }
    e->live[k] = ev[i];
  }
}

/* a live note for track t (its index): to the live plan -- and, the
 * track ahead, to the ahead side (heard a window late meanwhile), the UI
 * asked to keep it live (ahead_wants: a4) */
static void live_note(DAW_ENGINE *e, uint32_t t, const DAW_NOTE_EVENT *ev) {
  SONG *s = e->song;
  note(s, t, ev);
  const uint32_t id = s->score->track_ids[t];
  if (s->ahead && daw_plan_ahead_has(s->ahead, id)) {
    const CMD c = {.kind = CMD_NOTE, .track_id = id, .ev = *ev};
    forward(e, &c); /* full: that note's missed */
    e->wants = id;
  }
}

/* whether listener l hears what came on port and channel (0-15): an MPE
 * zone's every channel (its master and its notes') */
static int hears(const DAW_ENGINE_LISTENER *l, uint8_t port, uint8_t channel) {
  return (l->port == DAW_MIDI_PORT_ANY || l->port == port) &&
         (l->mpe || l->channel == 0 || l->channel == channel + 1);
}

/* --- MPE (m7 e5a) ------------------------------------------------------- */

/* whether channel ch (0-15) is one of l's MPE zone's notes' */
static int mpe_member(const DAW_ENGINE_LISTENER *l, uint8_t ch) {
  return l->mpe == DAW_MPE_LOWER   ? ch != 0
         : l->mpe == DAW_MPE_UPPER ? ch != 15
                                   : 0;
}

/* the expression a message is on a member channel (DAW_EXPR_*), -1 none */
static int mpe_dim(const DAW_MIDI_EVENT *m) {
  switch (m->kind) {
  case DAW_MIDI_BEND:
    return DAW_EXPR_PITCH;
  case DAW_MIDI_PRESSURE:
  case DAW_MIDI_POLY_PRESSURE:
    return DAW_EXPR_PRESSURE;
  case DAW_MIDI_CC:
    return m->data1 == 74 ? DAW_EXPR_TIMBRE : -1;
  default:
    return -1;
  }
}

/* a message's value (a bend's -1..1) as l's dimension's */
static float mpe_value(const DAW_ENGINE_LISTENER *l, int dim, float v) {
  return daw_expr_clamp((uint8_t)dim,
                        dim == DAW_EXPR_PITCH
                            ? v * (float)(l->bend ? l->bend : DAW_MPE_BEND)
                            : v);
}

/* live note n's expression: to its track's instruments (track index t,
 * if heard) and the take */
static void mpe_send(DAW_ENGINE *e, const LIVE_NOTE *n, size_t t, int dim,
                     float v) {
  const DAW_CTL_EVENT c = {.kind = DAW_EV_EXPR,
                           .channel = n->channel,
                           .number = (uint16_t)dim,
                           .value = v,
                           .id = n->id};
  if (n->play) {
    daw_plan_ctl(e->song->plan, t, &c);
  }
  rec_expr(e, n->track, n->pitch, dim, v);
}

/* the live note of track's from port, channel and pitch; -1 none */
static int lnote_find(const DAW_ENGINE *e, uint8_t port, uint8_t channel,
                      uint8_t pitch, uint32_t track) {
  for (uint32_t i = 0; i < e->n_lnote; i++) {
    const LIVE_NOTE *n = &e->lnote[i];
    if (n->port == port && n->channel == channel && n->pitch == pitch &&
        n->track == track) {
      return (int)i;
    }
  }
  return -1;
}

/* a live MIDI event other than a note to the instruments of the tracks
 * hearing it (recorded on those recording) -- as pe when it's an RPN or
 * NRPN put together (its kind, number and value) */
static void controller(DAW_ENGINE *e, const DAW_MIDI_EVENT *m, DAW_EV_KIND k,
                       const DAW_CTL_EVENT *pe) {
  for (uint32_t i = 0; e->song && i < e->n_listen; i++) {
    const DAW_ENGINE_LISTENER *l = &e->listen[i];
    size_t t;
    if (!hears(l, m->port, m->channel) ||
        !daw_engine_track_index(e->song, l->track_id, &t)) {
      continue;
    }
    const int dim = mpe_member(l, m->channel) ? mpe_dim(m) : -1;
    if (dim >= 0) { /* a note's own: to those sounding on its channel */
      for (uint32_t j = 0; j < e->n_lnote; j++) {
        const LIVE_NOTE *n = &e->lnote[j];
        if (n->track == l->track_id && n->port == m->port &&
            n->channel == m->channel &&
            (m->kind != DAW_MIDI_POLY_PRESSURE ||
             n->pitch == (m->data1 & 0x7f))) {
          mpe_send(e, n, t, dim, mpe_value(l, dim, m->value));
        }
      }
      continue;
    }
    DAW_CTL_EVENT c = {.kind = (uint8_t)k,
                       .channel = m->channel,
                       .number = m->data1,
                       .value = m->value};
    if (pe) {
      c.kind = pe->kind;
      c.number = pe->number;
      c.value = pe->value;
    }
    if (k == DAW_EV_SYSEX) { /* m5: the cycle's bytes, the driver's */
      c.number = 0;
      c.len = m->len;
      c.data = m->data;
    }
    if (k == DAW_EV_PROGRAM) {
      c.id = DAW_EV_NO_BANK;
    } else if (k == DAW_EV_POLY_PRESSURE) {
      const int n =
          lnote_find(e, m->port, m->channel, m->data1 & 0x7f, l->track_id);
      c.id = n >= 0 ? e->lnote[n].id : 0;
    }
    if (l->play) {
      daw_plan_ctl(e->song->plan, t, &c);
    }
    rec_ctl(e, l->track_id, &c);
  }
}

/* live note i ended: its off to its track (heard there if it was), the
 * take's, and its place given up */
static void lnote_end(DAW_ENGINE *e, uint32_t i) {
  const LIVE_NOTE n = e->lnote[i];
  e->lnote[i] = e->lnote[--e->n_lnote];
  size_t t;
  if (e->song && daw_engine_track_index(e->song, n.track, &t)) {
    if (n.play) {
      DAW_NOTE_EVENT off = {0, n.pitch, 0.0f, n.id};
      live_note(e, (uint32_t)t, &off);
    }
    rec_note(e, n.track, 0, n.pitch, 0.0f);
  }
}

/* the live notes from port and channel (and pitch: < 0 every one; only
 * those its pedal holds: sustained) ended */
static void lnote_end_all(DAW_ENGINE *e, uint8_t port, uint8_t channel,
                          int pitch, int sustained) {
  for (uint32_t i = e->n_lnote; i-- > 0;) {
    const LIVE_NOTE *n = &e->lnote[i];
    if (n->port == port && n->channel == channel &&
        (pitch < 0 || n->pitch == pitch) && (!sustained || n->sustained)) {
      lnote_end(e, i);
    }
  }
}

/* a live note on: to each track hearing it, an id each */
static void live_on(DAW_ENGINE *e, const DAW_MIDI_EVENT *ev, uint8_t p) {
  /* again before its off (or sustained): restruck */
  lnote_end_all(e, ev->port, ev->channel, p, 0);
  for (uint32_t i = 0; e->song && i < e->n_listen; i++) {
    const DAW_ENGINE_LISTENER *l = &e->listen[i];
    size_t t;
    if (!hears(l, ev->port, ev->channel) || e->n_lnote == LIVE_NOTES ||
        !daw_engine_track_index(e->song, l->track_id, &t)) {
      continue; /* full: that one's missed */
    }
    e->next_live_id = (e->next_live_id + 1) & ~DAW_NOTE_ID_LIVE;
    e->next_live_id += !e->next_live_id;
    LIVE_NOTE *n = &e->lnote[e->n_lnote++];
    *n = (LIVE_NOTE){l->track_id,
                     DAW_NOTE_ID_LIVE | e->next_live_id,
                     ev->port,
                     ev->channel,
                     p,
                     l->play,
                     0};
    if (l->play) {
      DAW_NOTE_EVENT on = {1, p, ev->value, n->id};
      live_note(e, (uint32_t)t, &on);
    }
    rec_note(e, l->track_id, 1, p, ev->value);
    if (mpe_member(l, ev->channel)) {
      /* what its channel sent before it: where it starts (rest left be) */
      const uint8_t has = e->mpe_has[ev->port][ev->channel];
      for (int d = 0; d < DAW_EXPRS; d++) {
        const float v = mpe_value(l, d, e->mpe_last[ev->port][ev->channel][d]);
        if ((has >> d & 1) && v != 0.0f) {
          mpe_send(e, n, t, d, v);
        }
      }
    }
  }
}

/* whether a live note from port and channel sounds at pitch */
static int lnote_from(const DAW_ENGINE *e, uint8_t port, uint8_t channel,
                      uint8_t pitch) {
  for (uint32_t i = 0; i < e->n_lnote; i++) {
    const LIVE_NOTE *n = &e->lnote[i];
    if (n->port == port && n->channel == channel && n->pitch == pitch) {
      return 1;
    }
  }
  return 0;
}

/* ... from any port */
static int lnote_any(const DAW_ENGINE *e, uint8_t channel, uint8_t pitch) {
  for (uint32_t i = 0; i < e->n_lnote; i++) {
    if (e->lnote[i].channel == channel && e->lnote[i].pitch == pitch) {
      return 1;
    }
  }
  return 0;
}

static void live_event(DAW_ENGINE *e, const DAW_MIDI_EVENT *ev) {
  DAW_MIDI_EVENT seen = *ev;
  seen.data = NULL; /* the driver's bytes: gone by the time the UI looks */
  daw_ring_push(&e->seen, &seen); /* full: the UI misses it, nothing else */
  const uint8_t p = ev->data1 & 0x7f;
  const uint8_t port = ev->port < LIVE_PORTS ? ev->port : 0;
  const uint8_t ch = ev->channel & 15;
  DAW_MIDI_EVENT m = *ev;
  m.channel = ch;
  m.port = port;
  /* a learned controller is its mapping's alone -- but a note's off goes
   * where its on went, when that was before the note was learned */
  if (e->song && !(m.kind == DAW_MIDI_NOTE_OFF && lnote_any(e, ch, p))) {
    /* a learned controller's device is a live track's (plan.h's
     * daw_plan_ahead_tracks) */
    if (daw_plan_learn(e->song->plan, &m)) {
      return;
    }
  }
  const int dim = m.kind == DAW_MIDI_POLY_PRESSURE ? -1 : mpe_dim(&m);
  if (dim >= 0) { /* an MPE note struck next takes it */
    e->mpe_last[port][ch][dim] = m.value;
    e->mpe_has[port][ch] |= (uint8_t)(1u << dim);
  }
  const uint16_t pedal = (uint16_t)(1u << ch);
  switch (m.kind) {
  case DAW_MIDI_NOTE_ON:
    live_on(e, &m, p);
    break;
  case DAW_MIDI_NOTE_OFF: {
    /* none from its port: its on came before the port moved slot (the
     * patch changed under a held key) -- the channel's pitch from any */
    const int any = !lnote_from(e, port, ch, p);
    for (uint32_t i = e->n_lnote; i-- > 0;) {
      LIVE_NOTE *n = &e->lnote[i];
      if ((!any && n->port != port) || n->channel != ch || n->pitch != p) {
        continue;
      }
      if (e->sustain[port] & pedal) {
        n->sustained = 1;
      } else {
        lnote_end(e, i);
      }
    }
    break;
  }
  case DAW_MIDI_CC:
    if (m.data1 == DAW_MIDI_CC_SUSTAIN) {
      if (m.value >= 0.5f) {
        e->sustain[port] |= pedal;
      } else {
        e->sustain[port] &= (uint16_t)~pedal;
        lnote_end_all(e, port, ch, -1, 1);
      }
    } else if (m.data1 == DAW_MIDI_CC_ALL_NOTES_OFF ||
               m.data1 == DAW_MIDI_CC_ALL_SOUND_OFF) {
      e->sustain[port] &= (uint16_t)~pedal;
      lnote_end_all(e, port, ch, -1, 0);
    } else {
      DAW_CTL_EVENT pe;
      switch (daw_midi_param_in(&e->param[port][ch], m.data1,
                                (uint8_t)(m.value * 127.0f + 0.5f), &pe)) {
      case DAW_MIDI_PARAM_EVENT:
        controller(e, &m, (DAW_EV_KIND)pe.kind, &pe);
        break;
      case DAW_MIDI_PARAM_CC:
        controller(e, &m, DAW_EV_CC, NULL);
        break;
      default: /* a number's part: the state's alone */
        break;
      }
    }
    break;
  case DAW_MIDI_PRESSURE:
    controller(e, &m, DAW_EV_PRESSURE, NULL);
    break;
  case DAW_MIDI_BEND:
    controller(e, &m, DAW_EV_BEND, NULL);
    break;
  case DAW_MIDI_POLY_PRESSURE:
    controller(e, &m, DAW_EV_POLY_PRESSURE, NULL);
    break;
  case DAW_MIDI_PROGRAM:
    controller(e, &m, DAW_EV_PROGRAM, NULL);
    break;
  case DAW_MIDI_SYSEX:
    if (m.data && daw_midi_sysex_ok(m.data, m.len)) {
      /* the UI's too (m5b: a dump received), whole or not at all */
      if (daw_ring_space(&e->sx_seen) >= m.len &&
          daw_ring_space(&e->sx_seen_len) > 0) {
        for (uint32_t i = 0; i < m.len; i++) {
          daw_ring_push(&e->sx_seen, &m.data[i]);
        }
        const SX_SEEN h = {m.len, port};
        daw_ring_push(&e->sx_seen_len, &h);
      }
      controller(e, &m, DAW_EV_SYSEX, NULL);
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
static void changes(DAW_ENGINE *e, const REC *r) {
  if (r->song && r->song != e->song) {
    switch_song(e, r);
    if (r->song == e->awaited) {
      e->awaited = NULL;
      commands(e); /* those after it: for it */
    }
  }
  if (r->flags & R_STOPPED) {
    all_off(e->song);
    if (e->cap && e->cap_state == CAP_RUN) {
      cap_stop(e);
    } else if (e->cap) {
      cap_end(e); /* stopped in its count-in: never ran */
    }
  }
  if (r->flags & R_JUMPED) {
    all_off(e->song);
    e->clk_placed = 0; /* the clock's song position sent again */
    if (e->cap && e->cap_state == CAP_RUN) {
      rec_cut(e);
    }
    e->pos = r->pos;
    e->heard_from = e->pos;
    seek(e);
    if (e->cap && e->cap_state == CAP_RUN) {
      cap_mark(e); /* the next pass, or where it landed */
      rec_resume(e);
    }
  }
  if (r->flags & R_STARTED) {
    e->pos = r->pos;
    e->heard_from = e->pos;
    seek(e);
  }
  e->pos = r->pos;
  e->flags = r->flags;
  e->counting = r->counting;
  if ((r->flags & R_CHASE) && e->song) {
    /* the controllers' values first: a bend in place for its note */
    DAW_CTL_EVENT c[DAW_SCORE_CHASE];
    uint32_t ct[DAW_SCORE_CHASE];
    const size_t nc =
        daw_score_ctls(e->song->score, r->pos, c, ct, DAW_SCORE_CHASE);
    for (size_t i = 0; i < nc; i++) {
      daw_plan_ctl(e->song->plan, ct[i], &c[i]);
    }
    DAW_NOTE_EVENT ev[DAW_SCORE_CHASE];
    uint32_t tracks[DAW_SCORE_CHASE];
    const size_t n = daw_score_held(e->song->score, r->pos, ev, tracks);
    for (size_t i = 0; i < n; i++) {
      note_at(e->song, tracks[i], 0, &ev[i]);
    }
    /* then their expressions (m7), their voices there now */
    DAW_CTL_EVENT x[DAW_SCORE_CHASE * DAW_EXPRS];
    uint32_t xt[DAW_SCORE_CHASE * DAW_EXPRS];
    const size_t nx = daw_score_expr(e->song->score, r->pos, ev, tracks, n, x,
                                     xt, DAW_SCORE_CHASE * DAW_EXPRS);
    for (size_t i = 0; i < nx; i++) {
      daw_plan_ctl(e->song->plan, xt[i], &x[i]);
    }
  }
}

/* ... and what starts at its first frame, after the live MIDI there: a
 * click, the capture running once the transport rolls */
static void starts(DAW_ENGINE *e, const REC *r) {
  if (r->flags & R_CLICK) {
    click_start(e, !!(r->flags & R_CLICK_BAR));
  }
  if (e->cap && e->cap_state == CAP_WAIT && (r->flags & R_ROLLING)) {
    e->cap_state = CAP_RUN;
    memset(e->rec_held, 0, sizeof e->rec_held);
    cap_mark(e);
  }
}

/* a record replayed: the ahead plan's meters in it taken, its frames in
 * the ring given back */
static void done_with(DAW_ENGINE *e, const REC *r) {
  const SONG *s = r->song;
  if (!s || !s->ahead) {
    return;
  }
  const float *m = s->rec_meters + (r->seq % REC_RING) * s->meter_n;
  const size_t n = s->meter_n / DAW_METER_VALUES;
  for (size_t i = 0; i < n && i < DAW_ENGINE_METERS; i++) {
    for (int c = 0; c < 2; c++) {
      float *peak = &e->ahead_meters[i][DAW_METER_PEAK_L + c];
      const float p = m[i * DAW_METER_VALUES + DAW_METER_PEAK_L + c];
      *peak = p > *peak ? p : *peak;
      e->ahead_meters[i][DAW_METER_SQ_L + c] +=
          m[i * DAW_METER_VALUES + DAW_METER_SQ_L + c];
    }
  }
  atomic_store_explicit(&((SONG *)s)->ring_r, r->ring_at + r->frames,
                        memory_order_release);
}

void daw_engine_process(DAW_ENGINE *e, float *out, uint32_t frames) {
  if (frames == 0) {
    return;
  }
  commands(e);
  const uint64_t t_in = e->adapting ? daw_pool_now() : 0;
  /* threaded, a.song is the other thread's: nothing here till a record */
  SONG *woken = e->song ? e->song : e->threaded ? NULL : e->a.song;
  if (woken) {
    /* the workers spinning by the time the ops start */
    daw_plan_wake(woken->plan);
  }
  for (uint32_t i = 0; i < e->n_live; i++) {
    if (e->live[i].offset >= frames) {
      e->live[i].offset = frames - 1; /* still in order: the last ones */
    }
  }
  uint32_t done = 0;
  while (done < frames) {
    const REC *r = daw_ring_peek(&e->recs);
    if (!r && !e->threaded) {
      /* the ahead side on this thread (W = 0): the next frames' records,
       * cut where the cycle's frames end as ever */
      uint32_t left = frames - done;
      left = left < DAW_MAX_BLOCK ? left : DAW_MAX_BLOCK;
      if (e->next_live < e->n_live && e->live[e->next_live].offset > done &&
          e->live[e->next_live].offset - done < left) {
        /* blocks cut at the next live MIDI event, as one plan's were */
        left = e->live[e->next_live].offset - done;
      }
      daw_engine_ahead_run(e, e->taken + left);
      r = daw_ring_peek(&e->recs);
    }
    if (!r) {
      /* the ahead side late (its thread), or its rings full: silence,
       * the song carrying on where it was once it's there */
      memset(out + (size_t)done * 2, 0,
             (size_t)(frames - done) * 2 * sizeof(float));
      e->ahead_xruns += e->song != NULL;
      break;
    }
    if (e->rec_off == 0) {
      changes(e, r);
    }
    if (r->frames == 0) {
      daw_ring_pop(&e->recs);
      continue;
    }
    SONG *s = e->song;
    while (e->next_live < e->n_live && e->live[e->next_live].offset <= done) {
      live_event(e, &e->live[e->next_live++]);
    }
    const int rolling = !!(r->flags & R_ROLLING);
    if (e->rec_off == 0) {
      starts(e, r);
    }
    int64_t span = r->frames - e->rec_off;
    span = span < frames - done ? span : frames - done;
    if (e->next_live < e->n_live &&
        e->live[e->next_live].offset - done < span) {
      span = e->live[e->next_live].offset - done;
    }
    if (rolling && s) {
      /* the live tracks' notes inside it at their frames (p5): the ahead
       * side cut it to the score's capacity, nothing's cut here */
      const DAW_SCORE *sc = s->score;
      const size_t to =
          daw_score_take(sc, e->next, e->pos, &span, DAW_PLAN_NOTES_AT);
      for (; e->next < to; e->next++) {
        const DAW_EVENT *ev = &sc->events[e->next];
        const uint32_t at =
            ev->frame > e->pos ? (uint32_t)(ev->frame - e->pos) : 0;
        if (ev->ctl) {
          daw_plan_ctl_at(s->plan, ev->track, at, &ev->c);
        } else {
          note_at(s, ev->track, at, &ev->ev);
        }
      }
    }
    const uint32_t seg = (uint32_t)span;
    float *o = out + (size_t)done * 2;
    const float *in[DAW_ENGINE_INPUTS];
    for (int k = 0; k < DAW_ENGINE_INPUTS; k++) {
      in[k] = e->in[k] ? e->in[k] + done : NULL;
    }
    if (s) {
      DAW_TRANSPORT tr;
      daw_transport_at(&tr, &s->score->tempo, e->rate, e->pos,
                       (uint32_t)rolling);
      tr.looping = !!(r->flags & R_LOOPING);
      tr.loop_start = r->loop[0];
      tr.loop_end = r->loop[1];
      tr.recording = e->cap && e->cap_state == CAP_RUN;
      if (s->ahead) {
        /* the ahead tracks' outputs, where the record put them */
        const size_t at = r->ring_at % s->ring_frames + e->rec_off;
        for (size_t k = 0; k < daw_plan_slots(s->ahead); k++) {
          s->slots[k] = s->ring + (k * s->ring_frames + at) * 2;
        }
        daw_plan_takes(s->plan, s->slots);
      }
      daw_plan_inputs(s->plan, in);
      daw_plan_process(s->plan, o, seg, &tr);
      daw_engine_mout_clock(e, s->plan, &s->score->tempo, rolling, e->pos, seg,
                            e->clock + done);
      daw_engine_mout_take(e, s->plan, e->clock + done);
    } else {
      memset(o, 0, (size_t)seg * 2 * sizeof(float));
    }
    click_mix(e, o, seg);
    preview_mix(e, o, seg);
    if (e->cap && e->cap_state != CAP_WAIT) {
      DAW_CAPTURE *cap = e->cap;
      if (e->cap_state == CAP_RUN) {
        daw_capture_write(cap, in, seg);
        atomic_store_explicit(
            &cap->played,
            atomic_load_explicit(&cap->played, memory_order_relaxed) + seg,
            memory_order_release);
      } else {
        const uint32_t n = seg < e->cap_tail ? seg : e->cap_tail;
        daw_capture_write(cap, in, n);
        e->cap_tail -= n;
        if (e->cap_tail == 0) {
          cap_end(e);
        }
      }
    }
    done += seg;
    e->taken += seg;
    e->rec_off += seg;
    if (rolling && s) {
      e->pos += seg;
    }
    if (e->rec_off == r->frames) {
      done_with(e, r);
      daw_ring_pop(&e->recs);
      e->rec_off = 0;
    }
  }
  SONG *rest = e->song ? e->song : e->threaded ? NULL : e->a.song;
  if (rest) {
    daw_plan_rest(rest->plan); /* nothing more for them this cycle */
  }
  if (e->adapting && e->song) {
    /* the cycle on one thread: its time, the pool's part as its work --
     * the ahead side's too while it runs here (W = 0) */
    uint64_t wall, work;
    daw_plan_cost(e->song->plan, &wall, &work);
    if (!e->threaded && e->a.song && e->a.song->ahead) {
      uint64_t wa, wo;
      daw_plan_cost(e->a.song->ahead, &wa, &wo);
      wall += wa;
      work += wo;
    }
    const double est = (double)(daw_pool_now() - t_in - wall + work);
    const double period = (double)frames * 1e9 / e->rate;
    const unsigned using = daw_pool_using(e->rt_pool);
    const unsigned next = daw_adapt_cycle(&e->adapt, est / period, frames,
                                          !!(e->flags & R_PLAYING), using,
                                          daw_pool_threads(e->rt_pool));
    if (next != using) {
      daw_pool_use(e->rt_pool, next);
    }
  }
  if (e->threaded) {
    /* the ahead side a window past what's been replayed, its blocks on
     * this cycle's grid */
    atomic_store_explicit(&e->quantum, frames, memory_order_relaxed);
    atomic_store_explicit(&e->want, e->taken + e->window, memory_order_release);
    atomic_fetch_add(&e->bell,
                     1); /* the word moved: a sleep after it returns */
    daw_pool_ring(&e->bell);
  }
  e->n_live = e->next_live = 0;
  e->cycle_from = e->clock;
  e->clock += frames; /* what's due before it goes out (daw_engine_midi_out) */
  daw_engine_input(e, NULL, 0); /* the driver's buffers: this cycle's only */
  meters(e, frames);
  publish(e);
}

void daw_engine_report(DAW_ENGINE *e, float load, uint32_t xruns) {
  e->load = load;
  e->xruns = xruns;
}
