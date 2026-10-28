#include "engine.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "adapt.h"
#include "capture.h"
#include "engine/plan/plan.h"
#include "fx/gain.h"
#include "pool.h"
#include "ring.h"
#include "score.h"
#include "seqlock.h"
#include "synth/osc.h"
#include "synth/ramp.h"
#include "synth/sampler.h"

#define CMD_RING 256
#define GARBAGE_RING 64
#define PREVIEW_RING 16
#define PREVIEW_GAIN 0.7f
#define SEEN_RING 512 /* MIDI back to the UI: what a slow UI drops */

/* the metronome: a sine burst falling to nothing in 30 ms, higher on a
 * bar's first beat */
#define CLICK_MS 30
#define CLICK_BAR_MILLIHZ 1500000u
#define CLICK_BEAT_MILLIHZ 1000000u
#define CLICK_GAIN 0.5f

/* the meters' ballistics: a peak falls 20 dB in 1.5 s, the RMS averages
 * over ~300 ms */
#define PEAK_FALL_S 1.5f
#define RMS_S 0.3f

/* a project as the realtime side plays it: everything allocated by the
 * UI side and only read (and its held notes written) by the realtime
 * one */
typedef struct {
  DAW_PLAN *plan;
  DAW_SCORE *score;
  uint64_t (*held)[2]; /* by track: the notes sounding, a bit a pitch */
  uint32_t generation;
} SONG;

typedef enum {
  CMD_SONG,
  CMD_PLAY,
  CMD_STOP,
  CMD_LOCATE,
  CMD_LOOP,
  CMD_METRONOME,
  CMD_NOTE,
  CMD_PARAM,
  CMD_MIDI_TRACK,
  CMD_PREVIEW,
  CMD_RECORD,
  CMD_MIXER,
  CMD_SEND,
  CMD_TRACK,
  CMD_CHAIN,
  CMD_CHAIN_SEND,
  CMD_THREADS,
} CMD_KIND;

typedef struct {
  CMD_KIND kind;
  int on;
  SONG *song;
  int64_t a, b;      /* CMD_LOCATE's tick, CMD_LOOP's range */
  uint32_t track_id; /* CMD_NOTE's, CMD_MIXER's; CMD_PARAM's device id;
                      * CMD_CHAIN's and CMD_CHAIN_SEND's rack id */
  uint32_t index;    /* CMD_PARAM's; CMD_SEND's return; a chain's */
  uint32_t k;        /* CMD_CHAIN_SEND's return */
  float value;       /* CMD_PARAM's; CMD_MIXER's and CMD_CHAIN's volume */
  float pan;         /* CMD_MIXER's, CMD_CHAIN's */
  int solo;          /* CMD_TRACK's and CMD_CHAIN's (on: mute) */
  DAW_NOTE_EVENT ev;
  DAW_PREVIEW *preview;
  DAW_CAPTURE *capture;
  struct DAW_POOL *pool; /* CMD_THREADS' */
} CMD;

struct DAW_ENGINE {
  uint32_t rate;
  DAW_RING cmds;    /* CMD, UI -> realtime */
  DAW_RING garbage; /* SONG *, realtime -> UI */
  DAW_RING seen;    /* DAW_MIDI_EVENT, realtime -> UI */
  DAW_RING played;  /* DAW_PREVIEW *, realtime -> UI: to be freed */
  DAW_SEQLOCK state;
  DAW_ENGINE_STATE state_words;
  _Atomic uint32_t meters[DAW_ENGINE_METERS][4];        /* DAW_METER's floats */
  _Atomic uint32_t in_meters[DAW_ENGINE_METERS - 1][2]; /* peaks */

  /* the UI side's */
  const struct DAW_HOST *host; /* the instances' services: streaming */
  struct DAW_POOL *pool;       /* the plans' threads */
  SONG *latest; /* the last song installed (prev for the next plan) */
  uint32_t generation;

  /* the realtime side's */
  SONG *song;
  /* the pool's count worked out as it plays (CMD_THREADS: the pool
   * with it, the UI side's own pointer being the UI's) */
  struct DAW_POOL *rt_pool;
  DAW_ADAPT adapt;
  int adapting;
  int64_t pos; /* frames: what goes into the plan */
  /* the song's plan's latency (d9b): what's heard is pos - latency, not
   * before heard_from (where the playhead last started or jumped) */
  int64_t latency, heard_from;
  size_t next; /* the score's next event */
  int playing, looping, metronome;
  int64_t loop_tick[2], loop_frame[2];
  int64_t next_click;
  int64_t rec_from; /* where the take's pass began */
  /* the count-in: frames into it and its length (0: none going), a
   * beat's frames */
  int64_t count_at, count_len, count_beat;
  uint32_t count_bar; /* beats a bar */
  /* recording: the capture written (NULL none), whether it runs (the
   * transport playing past the count-in) and the tail's frames left
   * once it doesn't */
  DAW_CAPTURE *cap;
  enum { CAP_WAIT, CAP_RUN, CAP_TAIL } cap_state;
  uint32_t cap_tail;
  /* the notes recorded and sounding (d4c), their velocities: struck
   * again after a jump */
  uint64_t rec_held[2];
  float rec_vel[128];
  UDSP_OSC click;
  UDSP_RAMP click_env;
  float load;
  uint32_t xruns;
  float peak[DAW_ENGINE_METERS][2];
  float ms[DAW_ENGINE_METERS][2];
  /* this cycle's inputs (daw_engine_input), and the inputs' peaks */
  const float *in[DAW_ENGINE_INPUTS];
  float in_peak[DAW_ENGINE_METERS - 1][2];
  float click_mono[DAW_MAX_BLOCK];
  float click_buf[DAW_MAX_BLOCK * 2];
  /* the preview playing (the UI's when it's handed back), its voice */
  DAW_PREVIEW *preview;
  UDSP_SAMPLE preview_smp;
  UDSP_SAMPLER_VOICE preview_voice;
  /* live MIDI: this cycle's events (daw_engine_midi), the track they
   * play (an id), and by pitch the track each sounding note went to, so
   * its note off follows it there; the sustain pedal's held offs */
  DAW_MIDI_EVENT live[DAW_ENGINE_MIDI];
  uint32_t n_live, next_live;
  uint32_t midi_track;
  uint32_t live_track[128];
  uint64_t live_on[2], sustained[2];
  int sustain;
};

static void preview_free(DAW_PREVIEW *p) {
  if (p) {
    free(p->frames);
    free(p);
  }
}

static void song_free(SONG *s) {
  if (s) {
    daw_plan_free(s->plan);
    daw_score_free(s->score);
    free(s->held);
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
      !daw_ring_init(&e->played, sizeof(DAW_PREVIEW *), PREVIEW_RING)) {
    daw_ring_fini(&e->cmds);
    daw_ring_fini(&e->garbage);
    daw_ring_fini(&e->seen);
    free(e);
    return NULL;
  }
  daw_seqlock_init(&e->state, &e->state_words, sizeof(e->state_words));
  udsp_osc_init(&e->click, UDSP_OSC_SINE, 1);
  udsp_ramp_init(&e->click_env, rate * CLICK_MS / 1000);
  return e;
}

DAW_PLAN *daw_engine_plan(DAW_ENGINE *e) {
  return e->latest ? e->latest->plan : NULL;
}

void daw_engine_set_host(DAW_ENGINE *e, const struct DAW_HOST *host) {
  e->host = host;
}

void daw_engine_set_pool(DAW_ENGINE *e, struct DAW_POOL *pool) {
  e->pool = pool;
}

void daw_engine_free(DAW_ENGINE *e) {
  if (!e) {
    return;
  }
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
  song_free(e->song);
  preview_free(e->preview);
  daw_ring_fini(&e->cmds);
  daw_ring_fini(&e->garbage);
  daw_ring_fini(&e->seen);
  daw_ring_fini(&e->played);
  free(e);
}

void daw_engine_collect(DAW_ENGINE *e) {
  SONG *const *s;
  while ((s = daw_ring_peek(&e->garbage))) {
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
  s->score = daw_score_build(p, err, errlen);
  if (s->score) {
    s->plan = daw_plan_build_live(p, e->latest ? e->latest->plan : NULL,
                                  e->host, err, errlen);
    if (s->plan) {
      daw_plan_sleep(s->plan, DAW_PLAN_SLEEP_DB);
      /* out of memory for the pool's state: on the one thread */
      (void)daw_plan_pool(s->plan, e->pool);
    }
  }
  s->held = calloc(p->n_tracks ? p->n_tracks : 1, sizeof(*s->held));
  if (!s->score || !s->plan || !s->held) {
    if (s->score && s->plan) {
      snprintf(err, errlen, "out of memory");
    }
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

int daw_engine_midi_track(DAW_ENGINE *e, uint32_t track_id) {
  return send(e, (CMD){.kind = CMD_MIDI_TRACK, .track_id = track_id});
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

void daw_engine_input(DAW_ENGINE *e, const float *const *in, uint32_t n) {
  for (uint32_t k = 0; k < DAW_ENGINE_INPUTS; k++) {
    e->in[k] = in && k < n ? in[k] : NULL;
  }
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

/* --- the realtime side ------------------------------------------------ */

/* at offset frames into the next process */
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
        DAW_NOTE_EVENT ev = {0, (uint8_t)(w * 64 + bit), 0.0f};
        note(s, (uint32_t)t, &ev);
      }
    }
  }
}

/* the next click at or after pos */
static void aim_click(DAW_ENGINE *e) {
  const DAW_TEMPO_MAP *m = &e->song->score->tempo;
  int bar;
  int64_t beat = daw_tempo_map_beat(m, daw_tempo_map_tick(m, e->pos), &bar);
  e->next_click = daw_tempo_map_frame(m, beat);
}

/* the playhead moved: the score's next note, the loop's frames, the
 * next click */
static void seek(DAW_ENGINE *e) {
  if (!e->song) {
    return;
  }
  const DAW_SCORE *sc = e->song->score;
  e->next = daw_score_find(sc, e->pos);
  e->loop_frame[0] = daw_tempo_map_frame(&sc->tempo, e->loop_tick[0]);
  e->loop_frame[1] = daw_tempo_map_frame(&sc->tempo, e->loop_tick[1]);
  /* a loop shorter than a frame would never move */
  if (e->loop_frame[1] <= e->loop_frame[0]) {
    e->looping = 0;
  }
  aim_click(e);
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
 * the pass began) */
static void rec_note(DAW_ENGINE *e, uint32_t track, int on, uint8_t p,
                     float velocity) {
  DAW_CAPTURE *c = e->cap;
  if (!c || e->cap_state != CAP_RUN || !c->notes || !e->song || !track ||
      track != c->midi_track || (!on && !bit(e->rec_held, p))) {
    return;
  }
  int64_t q = e->pos - c->midi_latency;
  q = q < e->rec_from ? e->rec_from : q;
  const int64_t tick = daw_tempo_map_tick(&e->song->score->tempo, q);
  if (bit(e->rec_held, p)) {
    daw_capture_note(c, tick, 0, p, 0.0f); /* struck again: its off first */
    bit_set(e->rec_held, p, 0);
  }
  if (on) {
    bit_set(e->rec_held, p, daw_capture_note(c, tick, 1, p, velocity));
    e->rec_vel[p] = velocity;
  }
}

/* the playhead about to jump (a loop's end, a locate, a tempo change):
 * the recorded notes sounding ended here, still held */
static void rec_cut(DAW_ENGINE *e) {
  if (!e->cap || !e->cap->notes || !e->song) {
    return;
  }
  const int64_t tick = daw_tempo_map_tick(&e->song->score->tempo, e->pos);
  for (int p = 0; p < 128; p++) {
    if (bit(e->rec_held, (uint8_t)p)) {
      daw_capture_note(e->cap, tick, 0, (uint8_t)p, 0.0f);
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
  for (int p = 0; p < 128; p++) {
    if (bit(e->rec_held, (uint8_t)p)) {
      bit_set(e->rec_held, (uint8_t)p,
              daw_capture_note(e->cap, tick, 1, (uint8_t)p, e->rec_vel[p]));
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

/* the count-in: bars of the metronome at the playhead's tempo before
 * the transport rolls */
static void count_in(DAW_ENGINE *e, uint32_t bars) {
  e->count_len = 0;
  if (!bars || !e->song) {
    return;
  }
  DAW_TRANSPORT tr;
  daw_transport_at(&tr, &e->song->score->tempo, e->rate, e->pos, 0);
  e->count_beat = (int64_t)llround(e->rate * 60.0 / tr.bpm * 4.0 /
                                   (tr.beat_unit ? tr.beat_unit : 4));
  e->count_bar = tr.beats_per_bar ? tr.beats_per_bar : 4;
  e->count_len = (int64_t)bars * e->count_bar * e->count_beat;
  e->count_at = 0;
}

static int same_tempo(const DAW_TEMPO_MAP *a, const DAW_TEMPO_MAP *b) {
  return a->n == b->n && memcmp(a->segs, b->segs, a->n * sizeof(*a->segs)) == 0;
}

static int track_index(const SONG *s, uint32_t id, size_t *t) {
  for (size_t i = 0; i < s->score->n_tracks; i++) {
    if (s->score->track_ids[i] == id) {
      *t = i;
      return 1;
    }
  }
  return 0;
}

/* the new song from the cycle's start: held notes follow their tracks
 * (by id: a kept instrument still sounds them), the playhead stays on
 * its beat if the tempo changed */
static void switch_song(DAW_ENGINE *e, SONG *s) {
  SONG *old = e->song;
  daw_plan_start(s->plan);
  e->latency = daw_plan_latency(s->plan);
  if (old) {
    for (size_t t = 0; t < old->score->n_tracks; t++) {
      size_t nt;
      if ((old->held[t][0] | old->held[t][1]) &&
          track_index(s, old->score->track_ids[t], &nt)) {
        s->held[nt][0] |= old->held[t][0];
        s->held[nt][1] |= old->held[t][1];
      }
    }
    if (!same_tempo(&old->score->tempo, &s->score->tempo)) {
      if (e->cap && e->cap_state == CAP_RUN) {
        rec_cut(e); /* in the old tempo */
      }
      int64_t tick = daw_tempo_map_tick(&old->score->tempo, e->pos);
      e->pos = daw_tempo_map_frame(&s->score->tempo, tick);
    }
  }
  e->song = s;
  seek(e);
  if (e->cap && e->cap_state == CAP_RUN && old &&
      !same_tempo(&old->score->tempo, &s->score->tempo)) {
    cap_mark(e); /* the playhead moved onto its beat */
    rec_resume(e);
  }
}

static void commands(DAW_ENGINE *e) {
  const CMD *c;
  while ((c = daw_ring_peek(&e->cmds))) {
    switch (c->kind) {
    case CMD_SONG: {
      /* the old one goes back to be freed once switch_song is done
       * with it (the UI may free it at once): wait for room first */
      SONG *old = e->song;
      if (old && daw_ring_space(&e->garbage) == 0) {
        return;
      }
      switch_song(e, c->song);
      if (old) {
        daw_ring_push(&e->garbage, &old);
      }
      break;
    }
    case CMD_PLAY:
      if (!e->playing) {
        count_in(e, (uint32_t)c->a);
        e->heard_from = e->pos;
      }
      e->playing = 1;
      seek(e);
      break;
    case CMD_STOP:
      e->playing = 0;
      e->count_len = 0;
      all_off(e->song);
      if (e->cap && e->cap_state == CAP_RUN) {
        cap_stop(e);
      } else if (e->cap) {
        cap_end(e); /* stopped in its count-in: never ran */
      }
      break;
    case CMD_LOCATE:
      all_off(e->song);
      if (e->cap && e->cap_state == CAP_RUN) {
        rec_cut(e);
      }
      if (e->song) {
        e->pos = daw_tempo_map_frame(&e->song->score->tempo, c->a);
      }
      e->heard_from = e->pos;
      seek(e);
      if (e->cap && e->cap_state == CAP_RUN) {
        cap_mark(e);
        rec_resume(e);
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
    case CMD_LOOP:
      e->looping = c->on;
      e->loop_tick[0] = c->a;
      e->loop_tick[1] = c->b;
      seek(e);
      break;
    case CMD_METRONOME:
      e->metronome = c->on;
      seek(e);
      break;
    case CMD_THREADS:
      e->rt_pool = c->pool;
      daw_pool_use(e->rt_pool, c->index);
      e->adapting = c->on && e->rt_pool;
      daw_adapt_init(&e->adapt, e->rate);
      break;
    case CMD_PARAM:
      if (e->song) {
        daw_plan_param(e->song->plan, c->track_id, c->index, c->value);
      }
      break;
    case CMD_MIXER:
      if (e->song) {
        daw_plan_mixer(e->song->plan, c->track_id, c->value, c->pan);
      }
      break;
    case CMD_SEND:
      if (e->song) {
        daw_plan_send(e->song->plan, c->track_id, c->index, c->value);
      }
      break;
    case CMD_TRACK:
      if (e->song) {
        daw_plan_track(e->song->plan, c->track_id, c->on, c->solo);
      }
      break;
    case CMD_CHAIN:
      if (e->song) {
        const DAW_PLAN_CHAIN ch = {c->value, c->pan, c->on, c->solo};
        daw_plan_chain(e->song->plan, c->track_id, c->index, &ch);
      }
      break;
    case CMD_CHAIN_SEND:
      if (e->song) {
        daw_plan_chain_send(e->song->plan, c->track_id, c->index, c->k,
                            c->value);
      }
      break;
    case CMD_NOTE: {
      size_t t;
      if (e->song && track_index(e->song, c->track_id, &t)) {
        note(e->song, (uint32_t)t, &c->ev);
        if (c->ev.on <= 1) {
          rec_note(e, c->track_id, c->ev.on, c->ev.pitch, c->ev.velocity);
        }
      }
      break;
    }
    case CMD_MIDI_TRACK:
      e->midi_track = c->track_id;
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

/* the frames until the next thing that has to land on its own frame */
static int64_t segment(const DAW_ENGINE *e, int64_t left) {
  const SONG *s = e->song;
  int64_t seg = left < DAW_MAX_BLOCK ? left : DAW_MAX_BLOCK;
  if (e->count_len) {
    const int64_t d = e->count_beat - e->count_at % e->count_beat;
    return d < seg ? d : seg; /* the count-in's clicks */
  }
  if (!e->playing || !s) {
    return seg;
  }
  if (e->looping && e->pos < e->loop_frame[1]) {
    int64_t d = e->loop_frame[1] - e->pos;
    seg = d < seg ? d : seg;
  }
  if (e->metronome && e->next_click + e->latency > e->pos) {
    int64_t d = e->next_click + e->latency - e->pos;
    seg = d < seg ? d : seg;
  }
  return seg;
}

static void meters(DAW_ENGINE *e, uint32_t frames) {
  size_t n = 0;
  const float *m = e->song ? daw_plan_meters(e->song->plan, &n) : NULL;
  const float fall = expf(-(float)frames * 2.302585f / (PEAK_FALL_S * e->rate));
  const float a = 1.0f - expf(-(float)frames / (RMS_S * e->rate));
  for (size_t i = 0; i < DAW_ENGINE_METERS; i++) {
    for (int c = 0; c < 2; c++) {
      float peak = i < n ? m[i * DAW_METER_VALUES + DAW_METER_PEAK_L + c] : 0;
      float sq = i < n ? m[i * DAW_METER_VALUES + DAW_METER_SQ_L + c] : 0;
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
}

static void publish(DAW_ENGINE *e) {
  /* rolling, the playhead is what's heard */
  int64_t heard = e->pos;
  if (e->playing && !e->count_len) {
    heard = e->pos - e->latency;
    heard = heard < e->heard_from ? e->heard_from : heard;
  }
  DAW_ENGINE_STATE st = {
      .frame = heard,
      .latency = e->latency,
      .song_end = e->song ? e->song->score->end : 0,
      .generation = e->song ? e->song->generation : 0,
      .playing = (uint32_t)e->playing,
      .looping = (uint32_t)e->looping,
      .metronome = (uint32_t)e->metronome,
      .recording = e->cap && e->cap_state == CAP_RUN,
      .counting =
          e->count_len
              ? (uint32_t)((e->count_len - e->count_at + e->count_beat - 1) /
                           e->count_beat)
              : 0,
      .rec_from = e->rec_from,
      .xruns = e->xruns,
      .load = e->load,
      .threads = daw_pool_using(e->rt_pool),
  };
  daw_seqlock_write(&e->state, &st);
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

/* a live controller to the MIDI track's instruments */
static void controller(DAW_ENGINE *e, uint32_t ctl, float value) {
  size_t t;
  if (e->song && track_index(e->song, e->midi_track, &t)) {
    daw_plan_controller(e->song->plan, t, ctl, value);
  }
}

/* a live note off, to the track its note on went to */
static void live_off(DAW_ENGINE *e, uint8_t pitch) {
  size_t t;
  bit_set(e->live_on, pitch, 0);
  bit_set(e->sustained, pitch, 0);
  if (e->song && track_index(e->song, e->live_track[pitch], &t)) {
    DAW_NOTE_EVENT off = {0, pitch, 0.0f};
    note(e->song, (uint32_t)t, &off);
    rec_note(e, e->live_track[pitch], 0, pitch, 0.0f);
  }
}

static void live_all_off(DAW_ENGINE *e) {
  for (int p = 0; p < 128; p++) {
    if (bit(e->live_on, (uint8_t)p)) {
      live_off(e, (uint8_t)p);
    }
  }
  e->sustain = 0;
}

static void live_event(DAW_ENGINE *e, const DAW_MIDI_EVENT *ev) {
  daw_ring_push(&e->seen, ev); /* full: the UI misses it, nothing else */
  uint8_t p = ev->data1 & 0x7f;
  /* a learned controller is its mapping's alone -- but a note's off goes
   * where its on went, when that was before the note was learned */
  if (e->song && !(ev->kind == DAW_MIDI_NOTE_OFF && bit(e->live_on, p)) &&
      daw_plan_learn(e->song->plan, ev)) {
    return;
  }
  switch (ev->kind) {
  case DAW_MIDI_NOTE_ON: {
    size_t t;
    if (bit(e->live_on, p)) {
      live_off(e, p); /* again before its off (or sustained): restruck */
    }
    if (e->song && track_index(e->song, e->midi_track, &t)) {
      DAW_NOTE_EVENT on = {1, p, ev->value};
      note(e->song, (uint32_t)t, &on);
      rec_note(e, e->midi_track, 1, p, ev->value);
      e->live_track[p] = e->midi_track;
      bit_set(e->live_on, p, 1);
    }
    break;
  }
  case DAW_MIDI_NOTE_OFF:
    if (!bit(e->live_on, p)) {
      break;
    }
    if (e->sustain) {
      bit_set(e->sustained, p, 1);
    } else {
      live_off(e, p);
    }
    break;
  case DAW_MIDI_CC:
    if (ev->data1 == DAW_MIDI_CC_SUSTAIN) {
      int down = ev->value >= 0.5f;
      if (e->sustain && !down) {
        for (int k = 0; k < 128; k++) {
          if (bit(e->sustained, (uint8_t)k)) {
            live_off(e, (uint8_t)k);
          }
        }
      }
      e->sustain = down;
    } else if (ev->data1 == DAW_MIDI_CC_ALL_NOTES_OFF ||
               ev->data1 == DAW_MIDI_CC_ALL_SOUND_OFF) {
      live_all_off(e);
    } else {
      controller(e, ev->data1, ev->value);
    }
    break;
  case DAW_MIDI_PRESSURE:
    controller(e, DAW_CTL_PRESSURE, ev->value);
    break;
  case DAW_MIDI_BEND:
    controller(e, DAW_CTL_BEND, ev->value);
    break;
  default:
    break;
  }
}

void daw_engine_process(DAW_ENGINE *e, float *out, uint32_t frames) {
  if (frames == 0) {
    return;
  }
  commands(e);
  const uint64_t t_in = e->adapting ? daw_pool_now() : 0;
  if (e->song) {
    /* the workers spinning by the time the ops start */
    daw_plan_wake(e->song->plan);
  }
  for (uint32_t i = 0; i < e->n_live; i++) {
    if (e->live[i].offset >= frames) {
      e->live[i].offset = frames - 1; /* still in order: the last ones */
    }
  }
  uint32_t done = 0;
  while (done < frames) {
    SONG *s = e->song;
    while (e->next_live < e->n_live && e->live[e->next_live].offset <= done) {
      live_event(e, &e->live[e->next_live++]);
    }
    const int rolling = e->playing && !e->count_len;
    if (e->count_len && e->count_at % e->count_beat == 0) {
      click_start(e, (e->count_at / e->count_beat) % e->count_bar == 0);
    }
    if (e->cap && e->cap_state == CAP_WAIT && rolling) {
      e->cap_state = CAP_RUN;
      memset(e->rec_held, 0, sizeof e->rec_held);
      cap_mark(e);
    }
    if (rolling && s) {
      const DAW_SCORE *sc = s->score;
      /* a beat's click sounds with the music: the latency after it
       * (d9b) */
      if (e->metronome && e->pos >= e->next_click + e->latency) {
        int bar;
        const DAW_TEMPO_MAP *m = &sc->tempo;
        daw_tempo_map_beat(m, daw_tempo_map_tick(m, e->next_click), &bar);
        click_start(e, bar);
        const int64_t heard = e->pos - e->latency;
        int64_t after = daw_tempo_map_tick(
            m, (heard > e->next_click ? heard : e->next_click) + 1);
        e->next_click =
            daw_tempo_map_frame(m, daw_tempo_map_beat(m, after, &bar));
      }
    }
    int64_t span = segment(e, frames - done);
    if (e->next_live < e->n_live &&
        e->live[e->next_live].offset - done < span) {
      span = e->live[e->next_live].offset - done;
    }
    if (rolling && s) {
      /* the notes inside it at their frames (p5) */
      const DAW_SCORE *sc = s->score;
      const size_t to =
          daw_score_take(sc, e->next, e->pos, &span, DAW_PLAN_NOTES_AT);
      for (; e->next < to; e->next++) {
        const DAW_EVENT *ev = &sc->events[e->next];
        note_at(s, ev->track,
                ev->frame > e->pos ? (uint32_t)(ev->frame - e->pos) : 0,
                &ev->ev);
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
      tr.looping = (uint32_t)e->looping;
      tr.loop_start = e->loop_frame[0];
      tr.loop_end = e->loop_frame[1];
      tr.recording = e->cap && e->cap_state == CAP_RUN;
      daw_plan_inputs(s->plan, in);
      daw_plan_process(s->plan, o, seg, &tr);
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
    if (e->count_len) {
      e->count_at += seg;
      if (e->count_at >= e->count_len) {
        e->count_len = 0; /* rolling from the next segment */
      }
    }
    if (rolling && s) {
      e->pos += seg;
      if (e->looping && e->pos == e->loop_frame[1]) {
        all_off(s);
        if (e->cap && e->cap_state == CAP_RUN) {
          rec_cut(e);
        }
        e->pos = e->loop_frame[0];
        e->heard_from = e->pos;
        seek(e);
        if (e->cap && e->cap_state == CAP_RUN) {
          cap_mark(e); /* the next pass */
          rec_resume(e);
        }
      }
    }
  }
  if (e->song) {
    daw_plan_rest(e->song->plan); /* nothing more for them this cycle */
  }
  if (e->adapting && e->song) {
    /* the cycle on one thread: its time, the pool's part as its work */
    uint64_t wall, work;
    daw_plan_cost(e->song->plan, &wall, &work);
    const double est = (double)(daw_pool_now() - t_in - wall + work);
    const double period = (double)frames * 1e9 / e->rate;
    const unsigned using = daw_pool_using(e->rt_pool);
    const unsigned next =
        daw_adapt_cycle(&e->adapt, est / period, frames, e->playing, using,
                        daw_pool_threads(e->rt_pool));
    if (next != using) {
      daw_pool_use(e->rt_pool, next);
    }
  }
  e->n_live = e->next_live = 0;
  daw_engine_input(e, NULL, 0); /* the driver's buffers: this cycle's only */
  meters(e, frames);
  publish(e);
}

void daw_engine_report(DAW_ENGINE *e, float load, uint32_t xruns) {
  e->load = load;
  e->xruns = xruns;
}
