/* MPE played (the MIDI update's m7 e2-e3): a note's curves as the score's
 * DAW_EV_EXPR events -- its value at the on, after the on at that frame,
 * then each change on the grid where a segment moves, none past its off,
 * none in a lane's chase -- and a locate's chase giving a held note's own;
 * the plan handing them to the instrument by the note's id, through the
 * MIDI effects (a chord's copies and an arpeggio's steps carry their
 * source's id), under rt_guard; the Synth bending the voice (a +12 curve
 * as the channel's bend of +12, to the bit) and its note pressure source moving
 * the amp. */
#define _DEFAULT_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/capture.h"
#include "engine/edit.h"
#include "engine/engine.h"
#include "engine/instruments/synth.h"
#include "engine/render.h"
#include "engine/score.h"
#include "import/project.h"
#include "rt_guard.h"
#include "ui/inputs.h"
#include "ui/record.h"

#define RATE 48000
#define FPT 25 /* frames a tick at 120 BPM */

/* --- an instrument logging what it gets -------------------------------- */

typedef struct {
  int64_t frame;
  int ctl;
  DAW_NOTE_EVENT ev;
  DAW_CTL_EVENT c;
} EV;

static EV logged[8192];
static size_t n_logged;

static size_t log_size(const DAW_SETUP *setup) {
  (void)setup;
  return 1;
}

static void log_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)state, (void)setup, (void)data;
}

static void log_set(void *state, uint32_t i, float value) {
  (void)state, (void)i, (void)value;
}

/* its notes and controllers merged by offset, notes first at one */
static void log_process(void *state, const DAW_PROCESS *proc) {
  (void)state;
  uint32_t a = 0;
  uint32_t b = 0;

  while ((a < proc->n_notes || b < proc->n_ctls) && n_logged < 8192) {
    const int note =
        a < proc->n_notes &&
        (b >= proc->n_ctls || proc->notes[a].offset <= proc->ctls[b].offset);
    EV *event = &logged[n_logged++];

    memset(event, 0, sizeof *event);
    if (note) {
      *event = (EV){proc->transport->frame + proc->notes[a].offset,
                    0,
                    proc->notes[a].ev,
                    {0}};
      a++;
    }

    else {
      event->frame = proc->transport->frame + proc->ctls[b].offset;
      event->ctl = 1;
      event->c = proc->ctls[b].ev;
      b++;
    }
  }

  memset(proc->io, 0, (size_t)proc->frames * 2 * sizeof(float));
}

static const DAW_DEVICE_TYPE LOG_TYPE = {.id = "test.log",
                                         .name = "Log",
                                         .role = DAW_ROLE_INSTRUMENT,
                                         .size = log_size,
                                         .init = log_init,
                                         .set_param = log_set,
                                         .process = log_process};

static DAW_DEVICE *log_device(DAW_CHAIN *chain) {
  DAW_DEVICE *voice = daw_chain_add(chain, "utrk.voice");
  voice->type = &LOG_TYPE;
  return voice;
}

/* a track (fx ahead of the log, "" none): a note at beat 2 a beat long,
 * its pitch 0 to +12 over its first half, its timbre held at 0.5 */
static DAW_PROJECT *song(const char *fx, int log) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track =
      project ? daw_track_add(project, "t", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *clip = track ? daw_clip_add(track, 0, 4 * DAW_PPQN) : NULL;

  if (!clip) {
    daw_project_free(project);
    return NULL;
  }

  project->length = 4 * DAW_PPQN;
  if (fx[0]) {
    daw_chain_add(&track->chain, fx);
  }

  if (log) {
    log_device(&track->chain);
  }

  daw_clip_note(clip, DAW_PPQN, DAW_PPQN, 60, 0.8f);
  const uint32_t idx = daw_note_ex_key(clip, 0);

  daw_note_ex_add(clip, idx, DAW_EXPR_PITCH, 0, 0.0f);
  daw_note_ex_add(clip, idx, DAW_EXPR_PITCH, DAW_PPQN / 2, 12.0f);
  daw_note_ex_add(clip, idx, DAW_EXPR_TIMBRE, 0, 0.5f);

  return project;
}

static void test_score(void) {
  DAW_PROJECT *project = song("", 1);
  char err[128];
  DAW_SCORE *score = project ? daw_score_build(project, err, sizeof err) : NULL;

  if (!score) {
    DAW_TEST_ASSERT(0, "built");
    daw_project_free(project);
    return;
  }

  const int64_t on = DAW_PPQN * FPT;
  const int64_t off = 2 * DAW_PPQN * FPT;
  size_t pitches = 0;
  size_t timbres = 0;
  size_t before = 0;
  size_t after = 0;
  size_t order = 0;
  float last = -1.0f;
  int rising = 1;
  uint32_t id = 0;

  for (size_t i = 0; i < score->n_events; i++) {
    const DAW_EVENT *event = &score->events[i];
    if (!event->ctl) {
      id = event->ev.on ? event->ev.id : id;
      continue;
    }

    if (event->c.kind != DAW_EV_EXPR) {
      continue;
    }

    before += event->frame < on;
    after += event->frame >= off;
    order += event->frame == on && (i == 0 || score->events[i - 1].ctl == 0 ||
                                    score->events[i - 1].c.kind == DAW_EV_EXPR);

    if (event->c.number == DAW_EXPR_PITCH) {
      pitches++;
      rising &= event->c.value > last && event->c.id == id;
      last = event->c.value;
    }

    timbres += event->c.number == DAW_EXPR_TIMBRE && event->c.value == 0.5f;
  }

  /* 0, then a grid step (15 ticks) on to 480: 33 values */
  DAW_TEST_ASSERT(pitches == 33 && last == 12.0f && rising && timbres == 1 &&
                      !before && !after && order == 2,
                  "the curves: the pitch's 33 rising to 12 on the grid, the "
                  "timbre once, after the on at its frame, none past the off "
                  "(%zu %zu %zu %zu %zu)",
                  pitches, timbres, before, after, order);
  /* a locate halfway up: no lane holds them, the held note's own do */
  const int64_t at = on + 240 * FPT;
  DAW_CTL_EVENT events[64];
  DAW_CTL_EVENT event[8];
  uint32_t ct[64];
  uint32_t xt[8];
  const size_t nc = daw_score_ctls(score, at, events, ct, 64);
  DAW_NOTE_EVENT held[64];
  uint32_t tracks[64];
  const size_t new_h = daw_score_held(score, at, held, tracks);
  const size_t next =
      daw_score_expr(score, at, held, tracks, new_h, event, xt, 8);
  int got = next == 2;

  for (size_t i = 0; got && i < next; i++) {
    got = event[i].kind == DAW_EV_EXPR && event[i].id == held[0].id &&
          (event[i].number == DAW_EXPR_PITCH
               ? event[i].value > 5.5f && event[i].value < 6.0f
               : event[i].value == 0.5f);
  }

  DAW_TEST_ASSERT(!nc && new_h == 1 && got,
                  "a chase halfway up: no lane's, the note's pitch just under "
                  "6 and its timbre (%zu %zu %zu)",
                  nc, new_h, next);
  daw_score_free(score);
  daw_project_free(project);
}

static size_t render_log(const DAW_PROJECT *project) {
  char err[128];
  DAW_RENDER render;

  n_logged = 0;
  if (!daw_render_open(&render, project, 0, err, sizeof err)) {
    return 0;
  }

  float buf[DAW_MAX_BLOCK * 2];
  while (daw_render_next(&render, buf, 256) > 0) {
  }

  daw_render_close(&render);
  return n_logged;
}

/* every expression logged after an on carrying its id; how many */
static size_t carried(size_t *ons, int *ok) {
  size_t count = 0;
  *ons = 0;
  *ok = 1;
  uint32_t ids[16];
  size_t note_id = 0;

  for (size_t i = 0; i < n_logged; i++) {
    const EV *event = &logged[i];
    if (!event->ctl && event->ev.on == 1) {
      (*ons)++;
      if (note_id < 16) {
        ids[note_id++] = event->ev.id;
      }
    }

    else if (event->ctl && event->c.kind == DAW_EV_EXPR) {
      int known = 0;
      for (size_t k = 0; k < note_id; k++) {
        known |= ids[k] == event->c.id && event->c.id;
      }

      *ok &= known;
      count++;
    }
  }

  return count;
}

static void test_plan(void) {
  DAW_PROJECT *project = song("", 1);
  size_t ons;
  int ok;
  render_log(project);
  const size_t plain = carried(&ons, &ok);
  DAW_TEST_ASSERT(plain == 34 && ons == 1 && ok,
                  "rendered: the 34 expressions to the instrument after the "
                  "note's on, its id (%zu %zu)",
                  plain, ons);
  /* the engine: the same, guarded */
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);
  n_logged = 0;
  const int in = daw_engine_install(engine, project, err, sizeof err);
  daw_engine_play(engine);
  float buf[333 * 2];
  const int was = atomic_load(&daw_rt_violations);

  for (int64_t frame = 0; in && frame < 4 * DAW_PPQN * FPT; frame += 333) {
    daw_rt_guarded = 1;
    daw_engine_process(engine, buf, 333);
    daw_rt_guarded = 0;
  }

  daw_engine_free(engine);
  const size_t live = carried(&ons, &ok);

  DAW_TEST_ASSERT(in && live == plain && ok &&
                      atomic_load(&daw_rt_violations) == was,
                  "played by the engine: the same, nothing allocated or "
                  "locked (%zu)",
                  live);
  daw_project_free(project);
  /* through a chord (a fifth up): its copies carry the id */
  project = song("daw.chord", 1);
  DAW_DEVICE *device = project ? project->tracks[0]->chain.devices[0] : NULL;
  const int at = device ? daw_param_index(device->type, "shift 1") : -1;

  if (at >= 0) {
    device->params[at] = 7;
  }

  render_log(project);
  size_t len = carried(&ons, &ok);
  uint32_t a = 0;
  uint32_t b = 0;

  for (size_t i = 0; i < n_logged; i++) {
    if (!logged[i].ctl && logged[i].ev.on == 1) {
      if (a) {
        b = logged[i].ev.id;
      }

      else {
        a = logged[i].ev.id;
      }
    }
  }

  DAW_TEST_ASSERT(at >= 0 && ons == 2 && a && a == b && len == plain && ok,
                  "through a chord: both its notes the source's id, the "
                  "expressions once (%zu %zu)",
                  ons, len);
  daw_project_free(project);
  /* an arpeggio: each step the held key's id */
  project = song("daw.arpeggiator", 1);
  render_log(project);
  len = carried(&ons, &ok);
  int same = ons > 1;

  for (size_t i = 0; i < n_logged; i++) {
    if (!logged[i].ctl && logged[i].ev.on == 1) {
      same &= logged[i].ev.id == logged[0].ev.id && logged[i].ev.id;
    }
  }

  DAW_TEST_ASSERT(same && ok && len == plain,
                  "an arpeggio: its %zu steps the key's id", ons);
  daw_project_free(project);
}

/* the Synth's render of `project`, frames frames into out */
static int render(const DAW_PROJECT *project, float *out, size_t frames) {
  char err[128];
  DAW_RENDER render;

  if (!out || !daw_render_open(&render, project, 0, err, sizeof err)) {
    return 0;
  }

  size_t len = 0;
  size_t got;

  while (len < frames &&
         (got = daw_render_next(&render, out + 2 * len,
                                frames - len < 512 ? frames - len : 512)) > 0) {
    len += got;
  }

  daw_render_close(&render);
  return len == frames;
}

static DAW_PROJECT *synth_song(int pitch, float bend, float pressure) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track =
      project ? daw_track_add(project, "t", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *clip = track ? daw_clip_add(track, 0, 2 * DAW_PPQN) : NULL;

  if (!clip || !daw_chain_add(&track->chain, "daw.synth")) {
    daw_project_free(project);
    return NULL;
  }

  project->length = 2 * DAW_PPQN;
  daw_clip_note(clip, 0, 2 * DAW_PPQN, (uint8_t)pitch, 0.8f);
  const uint32_t idx = daw_note_ex_key(clip, 0);

  if (bend != 0.0f) {
    daw_note_ex_add(clip, idx, DAW_EXPR_PITCH, 0, bend);
  }

  if (pressure >= 0.0f) {
    DAW_DEVICE *device = track->chain.devices[0];
    /* the knob takes it (its range the list's) */
    device->params[SYN_MOD1_SRC] = daw_param_clamp(
        &device->type->params[SYN_MOD1_SRC], SYN_SRC_NOTE_PRESSURE);
    device->params[SYN_MOD1_DST] = SYN_DST_AMP;
    device->params[SYN_MOD1_AMT] = -1.0f; /* full pressure: silent */
    daw_note_ex_add(clip, idx, DAW_EXPR_PRESSURE, 0, pressure);
  }

  return project;
}

static double energy(const float *x, size_t count) {
  double e = 0;
  for (size_t i = 0; x && i < 2 * count; i++) {
    e += (double)x[i] * x[i];
  }

  return e;
}

static void test_synth(void) {
  const size_t len = 2 * DAW_PPQN * FPT;
  float *a = malloc(len * 2 * sizeof *a);
  float *band = malloc(len * 2 * sizeof *band);
  /* against the channel's bend of +12 (the key tracking the note's both
   * ways) */
  DAW_PROJECT *up = synth_song(60, 12.0f, -1.0f);
  DAW_PROJECT *oct = synth_song(60, 0, -1);
  DAW_DEVICE *track = oct ? oct->tracks[0]->chain.devices[0] : NULL;

  if (track) {
    track->params[SYN_BEND] = 1.0f;
    track->params[SYN_BEND_RANGE] = 12.0f;
  }

  const int ok =
      a && band && up && oct && render(up, a, len) && render(oct, band, len);
  DAW_TEST_ASSERT(ok && !memcmp(a, band, len * 2 * sizeof *a) &&
                      energy(a, len) > 1,
                  "the Synth: C4's curve at +12 from its start sounds as the "
                  "channel's bend of +12, to the bit");
  daw_project_free(up);
  daw_project_free(oct);
  DAW_PROJECT *none = synth_song(60, 0, 0.0f);
  DAW_PROJECT *full = synth_song(60, 0, 1.0f);
  const int ok2 =
      none && full && render(none, a, len) && render(full, band, len);
  const double energy_at = ok2 ? energy(a, len) : 0;
  const double ef = ok2 ? energy(band, len) : 1;

  DAW_TEST_ASSERT(ok2 && energy_at > 1 && ef < energy_at * 0.01,
                  "its note pressure onto amp at -1: no pressure sounds, full "
                  "is silent (%g against %g)",
                  ef, energy_at);
  daw_project_free(none);
  daw_project_free(full);
  free(a);
  free(band);
}

/* a one-note song on an instrument of type id (a sample's, data: a
 * keymap or a sample made here); its curve's pitch bend, pressure,
 * timbre (< 0 none); the device's knobs as set[] says (name, value) */
static DAW_PROJECT *one(const char *id, float bend, float pressure,
                        float timbre, const char *const *names,
                        const float *values, int n_set) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track =
      project ? daw_track_add(project, "t", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *clip = track ? daw_clip_add(track, 0, 2 * DAW_PPQN) : NULL;
  DAW_DEVICE *device = clip ? daw_chain_add(&track->chain, id) : NULL;

  if (!device) {
    daw_project_free(project);
    return NULL;
  }

  project->length = 2 * DAW_PPQN;
  if (strcmp(id, "daw.fm")) {
    /* a second of a 440 Hz sine */
    float *frame = malloc(RATE * sizeof *frame);
    for (int i = 0; frame && i < RATE; i++) {
      frame[i] = 0.5f * (float)sin(2.0 * M_PI * 440.0 * i / RATE);
    }

    DAW_SAMPLE *sample = daw_sample_add(project, "sine", frame, RATE, RATE, 1);
    if (!strcmp(id, "daw.sampler")) {
      DAW_KEYMAP *keymap = sample ? daw_keymap_add(project, "sine") : NULL;
      DAW_REGION *region = keymap ? daw_keymap_region(keymap, sample) : NULL;

      if (region) {
        region->root = 69;
      }

      device->data = keymap;
    }

    else {
      device->data = sample;
    }
  }

  for (int i = 0; i < n_set; i++) {
    const int param = daw_param_index(device->type, names[i]);
    if (param >= 0) {
      device->params[param] = values[i];
    }
  }

  daw_clip_note(clip, 0, 2 * DAW_PPQN, 60, 0.8f);
  const uint32_t key = daw_note_ex_key(clip, 0);

  if (bend != 0.0f) {
    daw_note_ex_add(clip, key, DAW_EXPR_PITCH, 0, bend);
  }

  if (pressure >= 0.0f) {
    daw_note_ex_add(clip, key, DAW_EXPR_PRESSURE, 0, pressure);
  }

  if (timbre >= 0.0f) {
    daw_note_ex_add(clip, key, DAW_EXPR_TIMBRE, 0, timbre);
  }

  return project;
}

/* FM, the Sampler, Granular: a +12 curve as the channel's bend of +12 to
 * the bit; full pressure +6 dB on the level; the Sampler's timbre opening
 * its filter two octaves */
static void test_others(void) {
  static const char *const IDS[] = {"daw.fm", "daw.sampler", "daw.granular"};
  static const char *const BEND[] = {"pitch bend", "bend range"};
  static const float ON[] = {1.0f, 12.0f};
  const size_t len = 2 * DAW_PPQN * FPT;
  float *a = malloc(len * 2 * sizeof *a);
  float *band = malloc(len * 2 * sizeof *band);

  for (int k = 0; k < 3 && a && band; k++) {
    DAW_PROJECT *other = one(IDS[k], 12.0f, -1, -1, NULL, NULL, 0);
    DAW_PROJECT *second_project = one(IDS[k], 0, -1, -1, BEND, ON, 2);
    const int ok = other && second_project && render(other, a, len) &&
                   render(second_project, band, len);

    DAW_TEST_ASSERT(ok && energy(a, len) > 1 &&
                        !memcmp(a, band, len * 2 * sizeof *a),
                    "%s: a +12 curve sounds as the channel's bend of +12, to "
                    "the bit",
                    IDS[k]);
    daw_project_free(other);
    daw_project_free(second_project);
    DAW_PROJECT *soft = one(IDS[k], 0, 0.0f, -1, NULL, NULL, 0);
    DAW_PROJECT *hard = one(IDS[k], 0, 1.0f, -1, NULL, NULL, 0);
    const int ok2 =
        soft && hard && render(soft, a, len) && render(hard, band, len);
    const double r = ok2 ? energy(band, len) / energy(a, len) : 0;

    DAW_TEST_ASSERT(ok2 && r > 3.9 && r < 4.1,
                    "%s: full pressure twice the level (%.3f the energy)",
                    IDS[k], r);
    daw_project_free(soft);
    daw_project_free(hard);
  }

  /* the Sampler's low pass at 220 Hz on 440: timbre 1 opens it to 880 */
  static const char *const LP[] = {"filter mode", "cutoff"};
  static const float AT[] = {1.0f, 220.0f};
  DAW_PROJECT *dull = one("daw.sampler", 0, -1, 0.0f, LP, AT, 2);
  DAW_PROJECT *open = one("daw.sampler", 0, -1, 1.0f, LP, AT, 2);
  const int ok = a && band && dull && open && render(dull, a, len) &&
                 render(open, band, len);
  const double r = ok ? energy(band, len) / energy(a, len) : 0;

  DAW_TEST_ASSERT(ok && r > 2.0,
                  "the Sampler's timbre opens its filter "
                  "(%.2f the energy)",
                  r);
  daw_project_free(dull);
  daw_project_free(open);
  free(a);
  free(band);
}

/* --- MPE in (e5a) ------------------------------------------------------ */

static DAW_MIDI_EVENT mev(uint32_t at, uint8_t kind, uint8_t ch, uint8_t data1,
                          float value) {
  return (DAW_MIDI_EVENT){at, kind, ch, data1, value, 0, 0, NULL};
}

/* the logged expression of note id in dimension dim with `value` */
static int got_expr(uint32_t id, int dim, float value) {
  for (size_t i = 0; i < n_logged; i++) {
    const DAW_CTL_EVENT *event = &logged[i].c;
    if (logged[i].ctl && event->kind == DAW_EV_EXPR && event->id == id &&
        event->number == dim && fabsf(event->value - value) < 1e-4f) {
      return 1;
    }
  }

  return 0;
}

/* the logged on of pitch's id, 0 none */
static uint32_t on_id(uint8_t pitch) {
  for (size_t i = 0; i < n_logged; i++) {
    if (!logged[i].ctl && logged[i].ev.on == 1 && logged[i].ev.pitch == pitch) {
      return logged[i].ev.id;
    }
  }

  return 0;
}

/* a lower zone played live and recorded: the values sent before a note
 * its start, a note channel's bend (48 semitones), pressure and CC 74 its
 * own, the master's bend the track's, two notes apart; the take's curves
 * on its notes, thinned */
static void test_live(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);

  log_device(&track->chain);
  project->length = 16 * DAW_PPQN;
  char err[128];
  DAW_ENGINE *engine = daw_engine_new(RATE);
  daw_engine_install(engine, project, err, sizeof err);
  const DAW_ENGINE_LISTENER listener = {track->id, DAW_MIDI_PORT_ANY, 0,
                                        1,         DAW_MPE_LOWER,     0};
  daw_engine_midi_listen(engine, &listener, 1);
  DAW_CAPTURE *capture = daw_capture_new(0, 1);

  capture->midi_track[0] = track->id;
  capture->n_midi = 1;
  daw_engine_record(engine, capture);
  daw_engine_play(engine);
  static float out[512];
  const int before = daw_rt_violations;
  n_logged = 0;
  /* cycle k's events, then the cycle */
  const DAW_MIDI_EVENT events[][4] = {
      {mev(0, DAW_MIDI_BEND, 1, 0, 0.25f), mev(0, DAW_MIDI_CC, 1, 74, 0.5f),
       mev(10, DAW_MIDI_NOTE_ON, 1, 60, 1.0f)},
      {mev(0, DAW_MIDI_BEND, 1, 0, 0.5f), mev(0, DAW_MIDI_PRESSURE, 1, 0, 0.7f),
       mev(5, DAW_MIDI_BEND, 0, 0, 0.1f)},
      {mev(0, DAW_MIDI_NOTE_ON, 2, 64, 1.0f),
       mev(5, DAW_MIDI_BEND, 2, 0, -0.25f)},
      {mev(0, DAW_MIDI_NOTE_OFF, 1, 60, 0.0f),
       mev(0, DAW_MIDI_NOTE_OFF, 2, 64, 0.0f)}};
  const uint32_t nev[] = {3, 3, 2, 2};

  for (int i = 0; i < 12; i++) {
    daw_rt_guarded = 1;
    if (i >= 4 && i < 8) {
      daw_engine_midi(engine, events[i - 4], nev[i - 4]);
    }

    daw_engine_process(engine, out, 256);
    daw_rt_guarded = 0;
  }

  daw_engine_stop(engine);
  daw_engine_process(engine, out, 256);
  DAW_TEST_ASSERT(daw_rt_violations == before,
                  "nothing allocated or locked on the way");
  const uint32_t a = on_id(60);
  const uint32_t b = on_id(64);

  DAW_TEST_ASSERT(a && b && a != b && got_expr(a, DAW_EXPR_PITCH, 12.0f) &&
                      got_expr(a, DAW_EXPR_TIMBRE, 0.5f),
                  "what its channel sent before it: its start (+12, timbre "
                  "0.5)");
  DAW_TEST_ASSERT(got_expr(a, DAW_EXPR_PITCH, 24.0f) &&
                      got_expr(a, DAW_EXPR_PRESSURE, 0.7f) &&
                      got_expr(b, DAW_EXPR_PITCH, -12.0f) &&
                      !got_expr(a, DAW_EXPR_PITCH, -12.0f),
                  "each note's channel its own: +24 and 0.7 the first's, -12 "
                  "the second's alone");
  size_t bends = 0;
  size_t master = 0;

  for (size_t i = 0; i < n_logged; i++) {
    if (logged[i].ctl && logged[i].c.kind == DAW_EV_BEND) {
      bends++;
      master += logged[i].c.channel == 0;
    }
  }

  DAW_TEST_ASSERT(bends == 1 && master == 1,
                  "the master's bend the track's, no note channel's (%zu)",
                  bends);
  daw_engine_free(engine);

  DAW_HISTORY *history = daw_history_new(project, 10);
  daw_edit_begin(history, "Record", 0);
  const int count =
      daw_ui_take_notes(history, project, track, capture, NULL, NULL);
  daw_edit_end(history);
  const DAW_CLIP *clip = track->n_clips ? track->clips[0] : NULL;
  const DAW_NOTE *note = NULL;
  const DAW_NOTE *nb = NULL;

  for (size_t i = 0; clip && i < clip->n_notes; i++) {
    note = clip->notes[i].pitch == 60 ? &clip->notes[i] : note;
    nb = clip->notes[i].pitch == 64 ? &clip->notes[i] : nb;
  }

  size_t first;
  const size_t pa =
      note ? daw_note_ex_lane(clip, note->ex, DAW_EXPR_PITCH, &first) : 0;

  DAW_TEST_ASSERT(
      count > 0 && note && nb && pa == 2 && clip->ex[first].tick == 0 &&
          clip->ex[first].value == 12.0f && clip->ex[first + 1].value == 24.0f,
      "the take: the first note's pitch from its start, +12 then "
      "+24 (%zu points)",
      pa);
  DAW_TEST_ASSERT(
      note && nb &&
          daw_note_ex_value(clip, note, DAW_EXPR_PRESSURE, 1000) ==
              (double)0.7f &&
          daw_note_ex_value(clip, note, DAW_EXPR_TIMBRE, 0) == 0.5 &&
          daw_note_ex_value(clip, nb, DAW_EXPR_PITCH, 1000) == -12.0,
      "its pressure and timbre, the second's own pitch");
  daw_history_undo(history);
  DAW_TEST_ASSERT(track->n_clips == 0, "one undo");
  daw_history_free(history);
  daw_capture_free(capture);
  daw_project_free(project);
}

/* a take's curves thinned: a straight ramp and a flat stretch to their
 * corners, a pressure that never left its rest none */
static void test_thin(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);
  daw_clip_add(track, 0, 4 * DAW_PPQN);
  DAW_CAPTURE *capture = daw_capture_new(0, 1);

  capture->midi_track[0] = track->id;
  capture->n_midi = 1;
  daw_capture_note(capture, 0, 100, 1, 60, 1.0f);

  for (int k = 0; k <= 140; k++) {
    /* 0 to 9 over 900 ticks, then held */
    const int64_t tick = 100 + 10 * k;
    const float value = k <= 90 ? (float)k * 0.1f : 9.0f;

    daw_capture_expr(capture, 0, tick, 60, DAW_EXPR_PITCH, value);
    daw_capture_expr(capture, 0, tick, 60, DAW_EXPR_PRESSURE, 0.001f);
  }

  daw_capture_note(capture, 0, 1600, 0, 60, 0.0f);
  DAW_HISTORY *history = daw_history_new(project, 10);

  daw_edit_begin(history, "Record", 0);
  daw_ui_take_notes(history, project, track, capture, NULL, NULL);
  daw_edit_end(history);
  const DAW_CLIP *clip = track->clips[0];
  size_t first;
  const size_t len = clip->n_notes ? daw_note_ex_lane(clip, clip->notes[0].ex,
                                                      DAW_EXPR_PITCH, &first)
                                   : 0;
  size_t pf;
  DAW_TEST_ASSERT(len == 3 && clip->ex[first + 1].tick == 900 &&
                      daw_note_ex_lane(clip, clip->notes[0].ex,
                                       DAW_EXPR_PRESSURE, &pf) == 0,
                  "282 points to 3 (the ramp's corner at 900), the pressure "
                  "at rest none (%zu)",
                  len);
  daw_history_free(history);
  daw_capture_free(capture);
  daw_project_free(project);
}

/* MPE's configuration from a controller: RPN 6 on a master channel (the
 * zone, 0 off), RPN 0 on a note channel (the bend range); a track's zone
 * saved and read back */
static void test_config(void) {
  DAW_UI_MPE_SEEN st;
  memset(&st, 0, sizeof st);

  uint8_t zone = 9;
  uint8_t count = 9;
  const DAW_MIDI_EVENT six = mev(0, DAW_MIDI_CC, 0, 6, 15.0f / 127.0f);
  DAW_TEST_ASSERT(daw_ui_mpe_seen(&st, &six, &zone, &count) == DAW_UI_MPE_NONE,
                  "a data entry with no RPN selected: nothing");
  const DAW_MIDI_EVENT sel[] = {mev(0, DAW_MIDI_CC, 0, 101, 0.0f),
                                mev(0, DAW_MIDI_CC, 0, 100, 6.0f / 127.0f)};

  daw_ui_mpe_seen(&st, &sel[0], &zone, &count);
  daw_ui_mpe_seen(&st, &sel[1], &zone, &count);
  DAW_TEST_ASSERT(daw_ui_mpe_seen(&st, &six, &zone, &count) ==
                          DAW_UI_MPE_ZONE &&
                      zone == DAW_MPE_LOWER && count == 15,
                  "RPN 6 on channel 1: the lower zone, 15 note channels");
  DAW_TRACK track = {.kind = DAW_TRACK_MIDI};
  DAW_TEST_ASSERT(daw_ui_mpe_apply(&track, DAW_UI_MPE_ZONE, zone, count) &&
                      track.midi_mpe == DAW_MPE_LOWER &&
                      !daw_ui_mpe_apply(&track, DAW_UI_MPE_ZONE, zone, count),
                  "onto a track: once");
  const DAW_MIDI_EVENT bsel[] = {mev(0, DAW_MIDI_CC, 3, 101, 0.0f),
                                 mev(0, DAW_MIDI_CC, 3, 100, 0.0f),
                                 mev(0, DAW_MIDI_CC, 3, 6, 24.0f / 127.0f)};

  daw_ui_mpe_seen(&st, &bsel[0], &zone, &count);
  daw_ui_mpe_seen(&st, &bsel[1], &zone, &count);
  DAW_TEST_ASSERT(daw_ui_mpe_seen(&st, &bsel[2], &zone, &count) ==
                          DAW_UI_MPE_BEND &&
                      count == 24 &&
                      daw_ui_mpe_apply(&track, DAW_UI_MPE_BEND, zone, count) &&
                      track.mpe_bend == 24,
                  "RPN 0 on a note channel: its bend range, 24");
  const DAW_MIDI_EVENT up[] = {mev(0, DAW_MIDI_CC, 15, 101, 0.0f),
                               mev(0, DAW_MIDI_CC, 15, 100, 6.0f / 127.0f),
                               mev(0, DAW_MIDI_CC, 15, 6, 0.0f)};

  for (int i = 0; i < 2; i++) {
    daw_ui_mpe_seen(&st, &up[i], &zone, &count);
  }

  DAW_TEST_ASSERT(
      daw_ui_mpe_seen(&st, &up[2], &zone, &count) == DAW_UI_MPE_ZONE &&
          zone == DAW_MPE_UPPER && count == 0 &&
          !daw_ui_mpe_apply(&track, DAW_UI_MPE_ZONE, zone, count) &&
          daw_ui_mpe_apply(&track, DAW_UI_MPE_ZONE, DAW_MPE_LOWER, 0) &&
          track.midi_mpe == DAW_MPE_OFF,
      "a zone off: the other zone's track kept, its own's off");

  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track_t = daw_track_add(project, "t", DAW_TRACK_MIDI, -1);

  track_t->midi_mpe = DAW_MPE_UPPER;
  track_t->mpe_bend = 24;
  char err[128];
  char *text = daw_project_text(project, NULL, err, sizeof err);
  DAW_PROJECT *reloaded =
      text ? daw_project_parse(text, NULL, 0, err, sizeof err, NULL, 0) : NULL;

  DAW_TEST_ASSERT(reloaded && reloaded->n_tracks == 1 &&
                      reloaded->tracks[0]->midi_mpe == DAW_MPE_UPPER &&
                      reloaded->tracks[0]->mpe_bend == 24 &&
                      strstr(text, "\"mpe\""),
                  "saved and read back: the upper zone, 24 semitones");
  free(text);
  daw_project_free(reloaded);
  daw_project_free(project);
}

int main(void) {
  test_live();
  test_thin();
  test_config();
  test_score();
  test_plan();
  test_synth();
  test_others();

  return daw_test_summary();
}
