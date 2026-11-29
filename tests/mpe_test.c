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
#include "engine/engine.h"
#include "engine/instruments/synth.h"
#include "engine/render.h"
#include "engine/score.h"
#include "rt_guard.h"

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

static size_t log_size(const DAW_SETUP *s) {
  (void)s;
  return 1;
}

static void log_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)st, (void)s, (void)data;
}

static void log_set(void *st, uint32_t i, float v) {
  (void)st, (void)i, (void)v;
}

/* its notes and controllers merged by offset, notes first at one */
static void log_process(void *st, const DAW_PROCESS *p) {
  (void)st;
  uint32_t a = 0, b = 0;
  while ((a < p->n_notes || b < p->n_ctls) && n_logged < 8192) {
    const int note =
        a < p->n_notes &&
        (b >= p->n_ctls || p->notes[a].offset <= p->ctls[b].offset);
    EV *e = &logged[n_logged++];
    memset(e, 0, sizeof *e);
    if (note) {
      *e = (EV){
          p->transport->frame + p->notes[a].offset, 0, p->notes[a].ev, {0}};
      a++;
    } else {
      e->frame = p->transport->frame + p->ctls[b].offset;
      e->ctl = 1;
      e->c = p->ctls[b].ev;
      b++;
    }
  }
  memset(p->io, 0, (size_t)p->frames * 2 * sizeof(float));
}

static const DAW_DEVICE_TYPE LOG_TYPE = {.id = "test.log",
                                         .name = "Log",
                                         .role = DAW_ROLE_INSTRUMENT,
                                         .size = log_size,
                                         .init = log_init,
                                         .set_param = log_set,
                                         .process = log_process};

static DAW_DEVICE *log_device(DAW_CHAIN *c) {
  DAW_DEVICE *d = daw_chain_add(c, "utrk.voice");
  d->type = &LOG_TYPE;
  return d;
}

/* a track (fx ahead of the log, "" none): a note at beat 2 a beat long,
 * its pitch 0 to +12 over its first half, its timbre held at 0.5 */
static DAW_PROJECT *song(const char *fx, int log) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = p ? daw_track_add(p, "t", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *c = t ? daw_clip_add(t, 0, 4 * DAW_PPQN) : NULL;
  if (!c) {
    daw_project_free(p);
    return NULL;
  }
  p->length = 4 * DAW_PPQN;
  if (fx[0]) {
    daw_chain_add(&t->chain, fx);
  }
  if (log) {
    log_device(&t->chain);
  }
  daw_clip_note(c, DAW_PPQN, DAW_PPQN, 60, 0.8f);
  const uint32_t k = daw_note_ex_key(c, 0);
  daw_note_ex_add(c, k, DAW_EXPR_PITCH, 0, 0.0f);
  daw_note_ex_add(c, k, DAW_EXPR_PITCH, DAW_PPQN / 2, 12.0f);
  daw_note_ex_add(c, k, DAW_EXPR_TIMBRE, 0, 0.5f);
  return p;
}

static void test_score(void) {
  DAW_PROJECT *p = song("", 1);
  char err[128];
  DAW_SCORE *s = p ? daw_score_build(p, err, sizeof err) : NULL;
  if (!s) {
    DAW_TEST_ASSERT(0, "built");
    daw_project_free(p);
    return;
  }
  const int64_t on = DAW_PPQN * FPT, off = 2 * DAW_PPQN * FPT;
  size_t pitches = 0, timbres = 0, before = 0, after = 0, order = 0;
  float last = -1.0f;
  int rising = 1;
  uint32_t id = 0;
  for (size_t i = 0; i < s->n_events; i++) {
    const DAW_EVENT *e = &s->events[i];
    if (!e->ctl) {
      id = e->ev.on ? e->ev.id : id;
      continue;
    }
    if (e->c.kind != DAW_EV_EXPR) {
      continue;
    }
    before += e->frame < on;
    after += e->frame >= off;
    order += e->frame == on && (i == 0 || s->events[i - 1].ctl == 0 ||
                                s->events[i - 1].c.kind == DAW_EV_EXPR);
    if (e->c.number == DAW_EXPR_PITCH) {
      pitches++;
      rising &= e->c.value > last && e->c.id == id;
      last = e->c.value;
    }
    timbres += e->c.number == DAW_EXPR_TIMBRE && e->c.value == 0.5f;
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
  DAW_CTL_EVENT c[64], x[8];
  uint32_t ct[64], xt[8];
  const size_t nc = daw_score_ctls(s, at, c, ct, 64);
  DAW_NOTE_EVENT held[64];
  uint32_t tracks[64];
  const size_t nh = daw_score_held(s, at, held, tracks);
  const size_t nx = daw_score_expr(s, at, held, tracks, nh, x, xt, 8);
  int got = nx == 2;
  for (size_t i = 0; got && i < nx; i++) {
    got =
        x[i].kind == DAW_EV_EXPR && x[i].id == held[0].id &&
        (x[i].number == DAW_EXPR_PITCH ? x[i].value > 5.5f && x[i].value < 6.0f
                                       : x[i].value == 0.5f);
  }
  DAW_TEST_ASSERT(!nc && nh == 1 && got,
                  "a chase halfway up: no lane's, the note's pitch just under "
                  "6 and its timbre (%zu %zu %zu)",
                  nc, nh, nx);
  daw_score_free(s);
  daw_project_free(p);
}

static size_t render_log(const DAW_PROJECT *p) {
  char err[128];
  DAW_RENDER r;
  n_logged = 0;
  if (!daw_render_open(&r, p, 0, err, sizeof err)) {
    return 0;
  }
  float buf[DAW_MAX_BLOCK * 2];
  while (daw_render_next(&r, buf, 256) > 0) {
  }
  daw_render_close(&r);
  return n_logged;
}

/* every expression logged after an on carrying its id; how many */
static size_t carried(size_t *ons, int *ok) {
  size_t n = 0;
  *ons = 0;
  *ok = 1;
  uint32_t ids[16];
  size_t nid = 0;
  for (size_t i = 0; i < n_logged; i++) {
    const EV *e = &logged[i];
    if (!e->ctl && e->ev.on == 1) {
      (*ons)++;
      if (nid < 16) {
        ids[nid++] = e->ev.id;
      }
    } else if (e->ctl && e->c.kind == DAW_EV_EXPR) {
      int known = 0;
      for (size_t k = 0; k < nid; k++) {
        known |= ids[k] == e->c.id && e->c.id;
      }
      *ok &= known;
      n++;
    }
  }
  return n;
}

static void test_plan(void) {
  DAW_PROJECT *p = song("", 1);
  size_t ons;
  int ok;
  render_log(p);
  const size_t plain = carried(&ons, &ok);
  DAW_TEST_ASSERT(plain == 34 && ons == 1 && ok,
                  "rendered: the 34 expressions to the instrument after the "
                  "note's on, its id (%zu %zu)",
                  plain, ons);
  /* the engine: the same, guarded */
  char err[128];
  DAW_ENGINE *e = daw_engine_new(RATE);
  n_logged = 0;
  const int in = daw_engine_install(e, p, err, sizeof err);
  daw_engine_play(e);
  float buf[333 * 2];
  const int was = atomic_load(&daw_rt_violations);
  for (int64_t f = 0; in && f < 4 * DAW_PPQN * FPT; f += 333) {
    daw_rt_guarded = 1;
    daw_engine_process(e, buf, 333);
    daw_rt_guarded = 0;
  }
  daw_engine_free(e);
  const size_t live = carried(&ons, &ok);
  DAW_TEST_ASSERT(in && live == plain && ok &&
                      atomic_load(&daw_rt_violations) == was,
                  "played by the engine: the same, nothing allocated or "
                  "locked (%zu)",
                  live);
  daw_project_free(p);
  /* through a chord (a fifth up): its copies carry the id */
  p = song("daw.chord", 1);
  DAW_DEVICE *ch = p ? p->tracks[0]->chain.devices[0] : NULL;
  const int sh = ch ? daw_param_index(ch->type, "shift 1") : -1;
  if (sh >= 0) {
    ch->params[sh] = 7;
  }
  render_log(p);
  size_t n = carried(&ons, &ok);
  uint32_t a = 0, b = 0;
  for (size_t i = 0; i < n_logged; i++) {
    if (!logged[i].ctl && logged[i].ev.on == 1) {
      if (a) {
        b = logged[i].ev.id;
      } else {
        a = logged[i].ev.id;
      }
    }
  }
  DAW_TEST_ASSERT(sh >= 0 && ons == 2 && a && a == b && n == plain && ok,
                  "through a chord: both its notes the source's id, the "
                  "expressions once (%zu %zu)",
                  ons, n);
  daw_project_free(p);
  /* an arpeggio: each step the held key's id */
  p = song("daw.arpeggiator", 1);
  render_log(p);
  n = carried(&ons, &ok);
  int same = ons > 1;
  for (size_t i = 0; i < n_logged; i++) {
    if (!logged[i].ctl && logged[i].ev.on == 1) {
      same &= logged[i].ev.id == logged[0].ev.id && logged[i].ev.id;
    }
  }
  DAW_TEST_ASSERT(same && ok && n == plain,
                  "an arpeggio: its %zu steps the key's id", ons);
  daw_project_free(p);
}

/* the Synth's render of p, frames frames into out */
static int render(const DAW_PROJECT *p, float *out, size_t frames) {
  char err[128];
  DAW_RENDER r;
  if (!out || !daw_render_open(&r, p, 0, err, sizeof err)) {
    return 0;
  }
  size_t n = 0, got;
  while (n < frames &&
         (got = daw_render_next(&r, out + 2 * n,
                                frames - n < 512 ? frames - n : 512)) > 0) {
    n += got;
  }
  daw_render_close(&r);
  return n == frames;
}

static DAW_PROJECT *synth_song(int pitch, float bend, float pressure) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = p ? daw_track_add(p, "t", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *c = t ? daw_clip_add(t, 0, 2 * DAW_PPQN) : NULL;
  if (!c || !daw_chain_add(&t->chain, "daw.synth")) {
    daw_project_free(p);
    return NULL;
  }
  p->length = 2 * DAW_PPQN;
  daw_clip_note(c, 0, 2 * DAW_PPQN, (uint8_t)pitch, 0.8f);
  const uint32_t k = daw_note_ex_key(c, 0);
  if (bend != 0.0f) {
    daw_note_ex_add(c, k, DAW_EXPR_PITCH, 0, bend);
  }
  if (pressure >= 0.0f) {
    DAW_DEVICE *d = t->chain.devices[0];
    /* the knob takes it (its range the list's) */
    d->params[SYN_MOD1_SRC] =
        daw_param_clamp(&d->type->params[SYN_MOD1_SRC], SYN_SRC_NOTE_PRESSURE);
    d->params[SYN_MOD1_DST] = SYN_DST_AMP;
    d->params[SYN_MOD1_AMT] = -1.0f; /* full pressure: silent */
    daw_note_ex_add(c, k, DAW_EXPR_PRESSURE, 0, pressure);
  }
  return p;
}

static double energy(const float *x, size_t n) {
  double e = 0;
  for (size_t i = 0; x && i < 2 * n; i++) {
    e += (double)x[i] * x[i];
  }
  return e;
}

static void test_synth(void) {
  const size_t n = 2 * DAW_PPQN * FPT;
  float *a = malloc(n * 2 * sizeof *a), *b = malloc(n * 2 * sizeof *b);
  /* against the channel's bend of +12 (the key tracking the note's both
   * ways) */
  DAW_PROJECT *up = synth_song(60, 12.0f, -1.0f), *oct = synth_song(60, 0, -1);
  DAW_DEVICE *sd = oct ? oct->tracks[0]->chain.devices[0] : NULL;
  if (sd) {
    sd->params[SYN_BEND] = 1.0f;
    sd->params[SYN_BEND_RANGE] = 12.0f;
  }
  const int ok = a && b && up && oct && render(up, a, n) && render(oct, b, n);
  DAW_TEST_ASSERT(ok && !memcmp(a, b, n * 2 * sizeof *a) && energy(a, n) > 1,
                  "the Synth: C4's curve at +12 from its start sounds as the "
                  "channel's bend of +12, to the bit");
  daw_project_free(up);
  daw_project_free(oct);
  DAW_PROJECT *none = synth_song(60, 0, 0.0f), *full = synth_song(60, 0, 1.0f);
  const int ok2 = none && full && render(none, a, n) && render(full, b, n);
  const double en = ok2 ? energy(a, n) : 0, ef = ok2 ? energy(b, n) : 1;
  DAW_TEST_ASSERT(ok2 && en > 1 && ef < en * 0.01,
                  "its note pressure onto amp at -1: no pressure sounds, full "
                  "is silent (%g against %g)",
                  ef, en);
  daw_project_free(none);
  daw_project_free(full);
  free(a);
  free(b);
}

/* a one-note song on an instrument of type id (a sample's, data: a
 * keymap or a sample made here); its curve's pitch bend, pressure,
 * timbre (< 0 none); the device's knobs as set[] says (name, value) */
static DAW_PROJECT *one(const char *id, float bend, float pressure,
                        float timbre, const char *const *names,
                        const float *values, int n_set) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = p ? daw_track_add(p, "t", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *c = t ? daw_clip_add(t, 0, 2 * DAW_PPQN) : NULL;
  DAW_DEVICE *d = c ? daw_chain_add(&t->chain, id) : NULL;
  if (!d) {
    daw_project_free(p);
    return NULL;
  }
  p->length = 2 * DAW_PPQN;
  if (strcmp(id, "daw.fm")) { /* a second of a 440 Hz sine */
    float *f = malloc(RATE * sizeof *f);
    for (int i = 0; f && i < RATE; i++) {
      f[i] = 0.5f * (float)sin(2.0 * M_PI * 440.0 * i / RATE);
    }
    DAW_SAMPLE *smp = daw_sample_add(p, "sine", f, RATE, RATE, 1);
    if (!strcmp(id, "daw.sampler")) {
      DAW_KEYMAP *k = smp ? daw_keymap_add(p, "sine") : NULL;
      DAW_REGION *r = k ? daw_keymap_region(k, smp) : NULL;
      if (r) {
        r->root = 69;
      }
      d->data = k;
    } else {
      d->data = smp;
    }
  }
  for (int i = 0; i < n_set; i++) {
    const int k = daw_param_index(d->type, names[i]);
    if (k >= 0) {
      d->params[k] = values[i];
    }
  }
  daw_clip_note(c, 0, 2 * DAW_PPQN, 60, 0.8f);
  const uint32_t key = daw_note_ex_key(c, 0);
  if (bend != 0.0f) {
    daw_note_ex_add(c, key, DAW_EXPR_PITCH, 0, bend);
  }
  if (pressure >= 0.0f) {
    daw_note_ex_add(c, key, DAW_EXPR_PRESSURE, 0, pressure);
  }
  if (timbre >= 0.0f) {
    daw_note_ex_add(c, key, DAW_EXPR_TIMBRE, 0, timbre);
  }
  return p;
}

/* FM, the Sampler, Granular: a +12 curve as the channel's bend of +12 to
 * the bit; full pressure +6 dB on the level; the Sampler's timbre opening
 * its filter two octaves */
static void test_others(void) {
  static const char *const IDS[] = {"daw.fm", "daw.sampler", "daw.granular"};
  static const char *const BEND[] = {"pitch bend", "bend range"};
  static const float ON[] = {1.0f, 12.0f};
  const size_t n = 2 * DAW_PPQN * FPT;
  float *a = malloc(n * 2 * sizeof *a), *b = malloc(n * 2 * sizeof *b);
  for (int k = 0; k < 3 && a && b; k++) {
    DAW_PROJECT *x = one(IDS[k], 12.0f, -1, -1, NULL, NULL, 0);
    DAW_PROJECT *y = one(IDS[k], 0, -1, -1, BEND, ON, 2);
    const int ok = x && y && render(x, a, n) && render(y, b, n);
    DAW_TEST_ASSERT(ok && energy(a, n) > 1 && !memcmp(a, b, n * 2 * sizeof *a),
                    "%s: a +12 curve sounds as the channel's bend of +12, to "
                    "the bit",
                    IDS[k]);
    daw_project_free(x);
    daw_project_free(y);
    DAW_PROJECT *soft = one(IDS[k], 0, 0.0f, -1, NULL, NULL, 0);
    DAW_PROJECT *hard = one(IDS[k], 0, 1.0f, -1, NULL, NULL, 0);
    const int ok2 = soft && hard && render(soft, a, n) && render(hard, b, n);
    const double r = ok2 ? energy(b, n) / energy(a, n) : 0;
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
  const int ok =
      a && b && dull && open && render(dull, a, n) && render(open, b, n);
  const double r = ok ? energy(b, n) / energy(a, n) : 0;
  DAW_TEST_ASSERT(ok && r > 2.0,
                  "the Sampler's timbre opens its filter "
                  "(%.2f the energy)",
                  r);
  daw_project_free(dull);
  daw_project_free(open);
  free(a);
  free(b);
}

int main(void) {
  test_score();
  test_plan();
  test_synth();
  test_others();
  return daw_test_summary();
}
