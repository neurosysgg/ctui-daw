/* MIDI files out (the MIDI update's m6b, import/smf/smf_write.c): format 1
 * at DAW_PPQN, the conductor (tempos exact where the tempo is, meters,
 * markers, a ramp's steps), a track a MIDI track on its channel (its MIDI
 * Out's, its input's, else 1), muted clips and audio tracks left out and
 * said, MIDI effects said; read back through m6a's reader, the score the
 * same event for event; learned automation as its CC, other lanes said;
 * the loop's range and one clip; nothing to write refused. */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/automation.h"
#include "engine/scale.h"
#include "engine/score.h"
#include "import/smf/smf.h"

#define RATE 48000
#define BAR (4 * DAW_PPQN)

static const uint8_t SYSEX[] = {0xf0, 0x41, 0x10, 0x42, 0x12, 0x00, 0xf7};

/* Bass on a MIDI Out's channel 3: two notes back to back, one past its
 * clip's end, a CC 74 ramp, a bend, a program, a 14-bit mod wheel, an
 * NRPN's ramp, RPN 0, a data entry CC of its own, a SysEx, a muted clip;
 * Keys on its input's channel 5 behind an arpeggiator; an audio track with
 * a clip; 120 BPM, 3/4 from bar 3, a marker */
static DAW_PROJECT *song(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  if (!p) {
    return NULL;
  }
  p->length = 8 * BAR;
  daw_tempo_map_set_meter(&p->tempo, 2 * BAR, daw_tempo_bpm(120000, RATE), 3,
                          4);
  daw_marker_add(p, BAR, "Verse");
  DAW_TRACK *bass = daw_track_add(p, "Bass", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *out = bass ? daw_chain_add(&bass->chain, "daw.midi_out") : NULL;
  DAW_CLIP *c = bass ? daw_clip_add(bass, 0, 2 * BAR) : NULL;
  DAW_CLIP *m = bass ? daw_clip_add(bass, 4 * BAR, BAR) : NULL;
  DAW_TRACK *keys = daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1);
  DAW_CLIP *k = keys ? daw_clip_add(keys, BAR, BAR) : NULL;
  DAW_TRACK *audio = daw_track_add(p, "Drums", DAW_TRACK_AUDIO, -1);
  DAW_SAMPLE *smp = daw_sample_add(p, "x.wav", NULL, 0, RATE, 1);
  DAW_CLIP *a = audio && smp ? daw_clip_add(audio, 0, BAR) : NULL;
  if (!out || !c || !m || !k || !a ||
      !daw_chain_add(&keys->chain, "daw.arpeggiator")) {
    daw_project_free(p);
    return NULL;
  }
  a->sample = smp;
  out->params[0] = 3;
  keys->midi_channel = 5;
  daw_clip_note(c, 0, DAW_PPQN, 36, 0.8f);
  daw_clip_note(c, DAW_PPQN, DAW_PPQN, 36, 1.0f);
  daw_clip_note(c, BAR + 3 * DAW_PPQN, 2 * DAW_PPQN, 43, 0.5f); /* cut */
  daw_clip_ctl_add(c, DAW_EV_CC, 74, 0, 0.0f);
  daw_clip_ctl_add(c, DAW_EV_CC, 74, DAW_PPQN, 1.0f);
  daw_clip_ctl_add(c, DAW_EV_BEND, 0, 0, 0.5f);
  daw_clip_ctl_add(c, DAW_EV_BEND, 0, 2 * DAW_PPQN, 0.25f);
  daw_clip_ctl_add(c, DAW_EV_PROGRAM, 0, 0, 5.0f / 127.0f);
  daw_clip_ctl_add(c, DAW_EV_CC14, 1, 0, 1000.0f / 16383.0f);
  daw_clip_ctl_add(c, DAW_EV_CC14, 1, BAR, 9000.0f / 16383.0f);
  daw_clip_ctl_add(c, DAW_EV_NRPN, 1234, 0, 0.0f);
  daw_clip_ctl_add(c, DAW_EV_NRPN, 1234, DAW_PPQN, 1.0f);
  daw_clip_ctl_add(c, DAW_EV_RPN, 0, 0, 1536.0f / 16383.0f);
  daw_clip_ctl_add(c, DAW_EV_CC, 6, 0, 0.5f);
  daw_clip_ctl_add(c, DAW_EV_CC, 6, BAR, 1.0f);
  daw_clip_sysex_add(c, DAW_PPQN / 2, SYSEX, sizeof SYSEX);
  daw_clip_note(m, 0, DAW_PPQN, 50, 0.5f);
  m->muted = 1;
  daw_clip_note(k, 0, DAW_PPQN, 60, 0.6f);
  daw_clip_note(k, DAW_PPQN, DAW_PPQN, 64, 0.6f);
  return p;
}

/* the channel of track t's first channel message, -1 none */
static int channel(const DAW_SMF *s, size_t t) {
  for (size_t i = 0; i < s->tracks[t].n; i++) {
    const uint8_t st = s->tracks[t].ev[i].status;
    if (st >= 0x80 && st < 0xf0) {
      return st & 0x0f;
    }
  }
  return -1;
}

/* whether two scores send the same events (velocities as MIDI's 7 bits,
 * the notes' ids aside) */
static int same_score(const DAW_SCORE *a, const DAW_SCORE *b, char *why,
                      size_t cap) {
  if (a->n_events != b->n_events) {
    snprintf(why, cap, "%zu events against %zu", a->n_events, b->n_events);
    return 0;
  }
  for (size_t i = 0; i < a->n_events; i++) {
    const DAW_EVENT *x = &a->events[i], *y = &b->events[i];
    int same = x->frame == y->frame && x->track == y->track && x->ctl == y->ctl;
    if (same && !x->ctl) {
      same = x->ev.on == y->ev.on && x->ev.pitch == y->ev.pitch &&
             (!x->ev.on || (int)(x->ev.velocity * 127.0f + 0.5f) ==
                               (int)(y->ev.velocity * 127.0f + 0.5f));
    } else if (same) {
      same = x->c.kind == y->c.kind && x->c.number == y->c.number &&
             x->c.value == y->c.value && x->c.len == y->c.len &&
             (!x->c.len || !memcmp(x->c.data, y->c.data, x->c.len));
    }
    if (!same) {
      snprintf(why, cap, "event %zu: frame %lld against %lld", i,
               (long long)x->frame, (long long)y->frame);
      return 0;
    }
  }
  return 1;
}

static void test_song(void) {
  DAW_PROJECT *p = song();
  uint8_t *b = NULL;
  size_t n = 0;
  char err[256], warn[1024];
  if (!p ||
      !daw_smf_write(p, NULL, &b, &n, err, sizeof err, warn, sizeof warn)) {
    DAW_TEST_ASSERT(0, "written: %s", p ? err : "the song");
    daw_project_free(p);
    return;
  }
  DAW_TEST_ASSERT(!strcmp(warn, "MIDI effects not applied: Keys\n"
                                "1 muted clip left out\n"
                                "1 audio track left out\n"),
                  "what's left out said (%s)", warn);
  DAW_SMF s;
  const int ok = daw_smf_parse(b, n, &s, err, sizeof err);
  DAW_TEST_ASSERT(ok && s.format == 1 && s.division == DAW_PPQN &&
                      s.n_tracks == 3 && !s.skipped && !s.cut,
                  "format 1, 960 a quarter, the conductor and two tracks");
  if (!ok) {
    free(b);
    daw_project_free(p);
    return;
  }
  DAW_TEST_ASSERT(channel(&s, 0) == -1 && channel(&s, 1) == 2 &&
                      channel(&s, 2) == 4,
                  "Bass on its MIDI Out's channel 3, Keys on its input's 5");
  /* the conductor: 4/4 and 120 at 0, 3/4 at bar 3, the marker */
  const DAW_SMF_TRACK *t = &s.tracks[0];
  int tempos = 0, meters = 0, markers = 0;
  for (size_t i = 0; i < t->n; i++) {
    tempos += t->ev[i].d1 == DAW_SMF_META_TEMPO;
    meters += t->ev[i].d1 == DAW_SMF_META_METER;
    markers += t->ev[i].d1 == DAW_SMF_META_MARKER && t->ev[i].tick == BAR;
  }
  DAW_TEST_ASSERT(tempos == 1 && meters == 2 && markers == 1,
                  "the conductor: one tempo, two meters, the marker (%d %d %d)",
                  tempos, meters, markers);
  /* a back to back pair: its off before the next on */
  const DAW_SMF_TRACK *bt = &s.tracks[1];
  int order = 0;
  for (size_t i = 0; i + 1 < bt->n; i++) {
    order |= bt->ev[i].tick == DAW_PPQN && (bt->ev[i].status & 0xf0) == 0x80 &&
             (bt->ev[i + 1].status & 0xf0) == 0x90;
  }
  DAW_TEST_ASSERT(order, "an off before an on at one tick");
  /* read back: the score the same */
  DAW_PROJECT *q =
      daw_smf_project(&s, RATE, err, sizeof err, warn, sizeof warn);
  DAW_SCORE *sa = daw_score_build(p, err, sizeof err);
  DAW_SCORE *sb = q ? daw_score_build(q, err, sizeof err) : NULL;
  char why[128] = "";
  DAW_TEST_ASSERT(q && sa && sb && same_score(sa, sb, why, sizeof why) &&
                      q->tempo.n == 2 && q->tempo.segs[1].tick == 2 * BAR &&
                      q->tempo.segs[1].beats_per_bar == 3 &&
                      q->tempo.segs[0].rate.num * p->tempo.segs[0].rate.den ==
                          p->tempo.segs[0].rate.num *
                              q->tempo.segs[0].rate.den &&
                      q->n_markers == 1 && !strcmp(q->tracks[0]->name, "Bass"),
                  "read back: the same score, tempo map and marker (%s)", why);
  const DAW_CLIP *qc =
      q && q->tracks[0]->n_clips ? q->tracks[0]->clips[0] : NULL;
  size_t wide = 0, lsb = 0, nrpn = 0, rpn = 0, data = 0, parts = 0;
  for (size_t i = 0; qc && i < qc->n_ctls; i++) {
    const DAW_CLIP_CTL *k = &qc->ctls[i];
    wide += k->kind == DAW_EV_CC14 && k->number == 1;
    lsb += k->kind == DAW_EV_CC && k->number == 33;
    nrpn += k->kind == DAW_EV_NRPN && k->number == 1234;
    rpn += k->kind == DAW_EV_RPN && k->number == 0;
    data += k->kind == DAW_EV_CC && k->number == 6;
    parts += k->kind == DAW_EV_CC && (k->number == 38 || k->number >= 98);
  }
  DAW_TEST_ASSERT(nrpn >= 2 && rpn == 1 && data >= 2 && !parts,
                  "NRPN 1234's ramp (%zu steps) and RPN 0 read back as "
                  "their lanes, CC 6 as its own (%zu), none of the number's "
                  "CCs (%zu)",
                  nrpn, data, parts);
  DAW_TEST_ASSERT(
      wide >= 2 && !lsb,
      "the 14-bit lane read back as one (its ramp's %zu steps; %zu CC 33)",
      wide, lsb);
  daw_score_free(sa);
  daw_score_free(sb);
  daw_project_free(q);
  daw_smf_free(&s);
  free(b);
  daw_project_free(p);
}

/* a ramp: its steps' tempos, each the step's rate to a microsecond; read
 * back, a frame lost a point at most (a point's start is floored, a
 * ramp's steps aren't) */
static void test_ramp(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = p ? daw_track_add(p, "T", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *c = t ? daw_clip_add(t, 0, 4 * BAR) : NULL;
  if (!c) {
    DAW_TEST_ASSERT(0, "made");
    daw_project_free(p);
    return;
  }
  p->length = 4 * BAR;
  daw_tempo_map_set(&p->tempo, BAR, daw_tempo_bpm(140000, RATE), 4);
  daw_tempo_map_set_ramp(&p->tempo, 0, 1);
  for (int i = 0; i < 16; i++) {
    daw_clip_note(c, (int64_t)i * DAW_PPQN, DAW_PPQN / 2, 60, 0.5f);
  }
  uint8_t *b = NULL;
  size_t n = 0;
  char err[256], warn[256];
  DAW_SMF s;
  const int ok =
      daw_smf_write(p, NULL, &b, &n, err, sizeof err, warn, sizeof warn) &&
      daw_smf_parse(b, n, &s, err, sizeof err);
  int tempos = 0;
  for (size_t i = 0; ok && i < s.tracks[0].n; i++) {
    tempos += s.tracks[0].ev[i].d1 == DAW_SMF_META_TEMPO;
  }
  DAW_PROJECT *q =
      ok ? daw_smf_project(&s, RATE, err, sizeof err, NULL, 0) : NULL;
  int64_t worst = 0, rates = 1;
  for (size_t i = 0; q && q->tempo.n == p->tempo.n && i < q->tempo.n; i++) {
    const double a =
        (double)p->tempo.segs[i].rate.num / (double)p->tempo.segs[i].rate.den;
    const double r =
        (double)q->tempo.segs[i].rate.num / (double)q->tempo.segs[i].rate.den;
    rates &= q->tempo.segs[i].tick == p->tempo.segs[i].tick &&
             r / a > 1 - 2e-6 && r / a < 1 + 2e-6;
  }
  for (int64_t tick = 0; q && tick <= 4 * BAR; tick += DAW_PPQN / 4) {
    const int64_t d = daw_tempo_map_frame(&q->tempo, tick) -
                      daw_tempo_map_frame(&p->tempo, tick);
    worst = d < 0 ? (-d > worst ? -d : worst) : (d > worst ? d : worst);
  }
  DAW_TEST_ASSERT(q && tempos > 30 && q->tempo.n == p->tempo.n && rates &&
                      worst <= tempos,
                  "a ramp: %d tempos, each its step's, read back within %lld "
                  "frames",
                  tempos, (long long)worst);
  daw_project_free(q);
  if (ok) {
    daw_smf_free(&s);
  }
  free(b);
  daw_project_free(p);
}

/* automation: a lane on a parameter learned from CC 20 on channel 2 as
 * that CC there, over the learn's range; an unlearned one said */
static void test_learn(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = p ? daw_track_add(p, "Lead", DAW_TRACK_MIDI, -1) : NULL;
  DAW_DEVICE *d = t ? daw_chain_add(&t->chain, "daw.synth") : NULL;
  const int cut = d ? daw_param_index(d->type, "cutoff") : -1;
  const int res = d ? daw_param_index(d->type, "res") : -1;
  DAW_ENVELOPE *e =
      cut >= 0 ? daw_env_get(t, DAW_AUTO_DEVICE, d->id, (uint32_t)cut) : NULL;
  DAW_ENVELOPE *u =
      res >= 0 ? daw_env_get(t, DAW_AUTO_DEVICE, d->id, (uint32_t)res) : NULL;
  if (p) {
    p->learn = e && u ? calloc(1, sizeof *p->learn) : NULL;
  }
  if (!p || !p->learn) {
    DAW_TEST_ASSERT(0, "made");
    daw_project_free(p);
    return;
  }
  const DAW_PARAM_INFO *info = &d->type->params[cut];
  p->length = BAR;
  p->n_learn = p->cap_learn = 1;
  p->learn[0] = (DAW_LEARN){.kind = DAW_LEARN_CC,
                            .channel = 1,
                            .number = 20,
                            .device = d->id,
                            .param = (uint32_t)cut,
                            .min = info->min,
                            .max = info->max};
  /* held at the bottom, then at the top from beat 2 */
  daw_env_insert(e, 0, 0.0f);
  e->points[0].shape = DAW_AUTO_HOLD;
  daw_env_insert(e, DAW_PPQN, 1.0f);
  daw_env_insert(u, 0, 0.5f);
  uint8_t *b = NULL;
  size_t n = 0;
  char err[256], warn[256];
  DAW_SMF s;
  const int ok =
      daw_smf_write(p, NULL, &b, &n, err, sizeof err, warn, sizeof warn) &&
      daw_smf_parse(b, n, &s, err, sizeof err);
  int at0 = -1, at1 = -1, others = 0;
  for (size_t i = 0; ok && s.n_tracks == 2 && i < s.tracks[1].n; i++) {
    const DAW_SMF_EVENT *v = &s.tracks[1].ev[i];
    if (v->status == 0xb1 && v->d1 == 20) {
      at0 = v->tick == 0 ? v->d2 : at0;
      at1 = v->tick == DAW_PPQN ? v->d2 : at1;
    } else if (v->status != 0xff) {
      others++;
    }
  }
  DAW_TEST_ASSERT(ok && at0 == 0 && at1 == 127 && !others,
                  "the learned lane as CC 20 on channel 2: 0, then 127 at "
                  "beat 2 (%d %d %d: %s)",
                  at0, at1, others, ok ? "" : err);
  DAW_TEST_ASSERT(ok && !strcmp(warn, "1 automation lane with no learned CC "
                                      "left out\n"),
                  "the other said (%s)", warn);
  /* half the range: the top of the lane is the CC's middle */
  p->learn[0].max = daw_param_from_norm(info, 0.5);
  free(b);
  if (ok) {
    daw_smf_free(&s);
  }
  const int ok2 = daw_smf_write(p, NULL, &b, &n, err, sizeof err, NULL, 0) &&
                  daw_smf_parse(b, n, &s, err, sizeof err);
  int top = -1;
  for (size_t i = 0; ok2 && i < s.tracks[1].n; i++) {
    const DAW_SMF_EVENT *v = &s.tracks[1].ev[i];
    top = v->status == 0xb1 && v->tick == DAW_PPQN ? v->d2 : top;
  }
  DAW_TEST_ASSERT(top == 127,
                  "a learn over half the travel: the lane's top "
                  "past it at 127 (%d)",
                  top);
  if (ok2) {
    daw_smf_free(&s);
  }
  free(b);
  daw_project_free(p);
}

/* a range (bars 2-3): what starts in it, from 0, the lane's value at its
 * start; one clip alone from its start, named by it; nothing refused */
static void test_parts(void) {
  DAW_PROJECT *p = song();
  if (!p) {
    DAW_TEST_ASSERT(0, "made");
    return;
  }
  uint8_t *b = NULL;
  size_t n = 0;
  char err[256], warn[1024];
  DAW_SMF s;
  const DAW_SMF_OUT range = {BAR, 2 * BAR, NULL};
  int ok =
      daw_smf_write(p, &range, &b, &n, err, sizeof err, warn, sizeof warn) &&
      daw_smf_parse(b, n, &s, err, sizeof err);
  int notes = 0, cc74 = -1, markers = 0;
  for (size_t t = 0; ok && t < s.n_tracks; t++) {
    for (size_t i = 0; i < s.tracks[t].n; i++) {
      const DAW_SMF_EVENT *v = &s.tracks[t].ev[i];
      notes += (v->status & 0xf0) == 0x90;
      cc74 = (v->status & 0xf0) == 0xb0 && v->d1 == 74 && v->tick == 0 ? v->d2
                                                                       : cc74;
      markers +=
          v->status == 0xff && v->d1 == DAW_SMF_META_MARKER && v->tick == 0;
    }
  }
  /* Bass's cut note and Keys' two */
  DAW_TEST_ASSERT(ok && s.n_tracks == 3 && notes == 3 && cc74 == 127 &&
                      markers == 1,
                  "bars 2-3: three notes, CC 74 held at 127 at its start, "
                  "the marker at 0 (%d %d %d)",
                  notes, cc74, markers);
  if (ok) {
    daw_smf_free(&s);
  }
  free(b);
  /* one clip: Keys' from 0, its name its track's */
  const DAW_SMF_OUT one = {0, 0, p->tracks[1]->clips[0]};
  ok = daw_smf_write(p, &one, &b, &n, err, sizeof err, warn, sizeof warn) &&
       daw_smf_parse(b, n, &s, err, sizeof err);
  int first = -1;
  char name[16] = "";
  for (size_t i = 0; ok && s.n_tracks == 2 && i < s.tracks[1].n; i++) {
    const DAW_SMF_EVENT *v = &s.tracks[1].ev[i];
    first = first < 0 && (v->status & 0xf0) == 0x90 ? (int)v->tick : first;
    if (v->status == 0xff && v->d1 == DAW_SMF_META_NAME && v->len < 16) {
      memcpy(name, s.bytes + v->at, v->len);
    }
  }
  DAW_TEST_ASSERT(ok && first == 0 && !strcmp(name, "Keys") &&
                      !strcmp(warn, "MIDI effects not applied: Keys\n"),
                  "one clip: from 0, named, its MIDI effects said (%d %s)",
                  first, name);
  if (ok) {
    daw_smf_free(&s);
  }
  free(b);
  /* an audio clip and an empty song: refused */
  const DAW_SMF_OUT au = {0, 0, p->tracks[2]->clips[0]};
  DAW_TEST_ASSERT(!daw_smf_write(p, &au, &b, &n, err, sizeof err, NULL, 0),
                  "an audio clip refused (%s)", err);
  daw_project_free(p);
  p = daw_project_new(RATE);
  DAW_TEST_ASSERT(
      p && !daw_smf_write(p, NULL, &b, &n, err, sizeof err, NULL, 0) && !b,
      "an empty song refused (%s)", err);
  daw_project_free(p);
}

/* a gap past a delta's four bytes (2^28 - 1 ticks): split, read back
 * whole (the fuzzer's) */
static void test_gap(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = p ? daw_track_add(p, "T", DAW_TRACK_MIDI, -1) : NULL;
  const int64_t far = (int64_t)401596350;
  DAW_CLIP *c = t ? daw_clip_add(t, 0, far + BAR) : NULL;
  if (!c || !daw_clip_note(c, far, 1, 19, 0.5f)) {
    DAW_TEST_ASSERT(0, "made");
    daw_project_free(p);
    return;
  }
  p->length = far + BAR;
  uint8_t *b = NULL;
  size_t n = 0;
  char err[256];
  DAW_SMF s;
  const int ok = daw_smf_write(p, NULL, &b, &n, err, sizeof err, NULL, 0) &&
                 daw_smf_parse(b, n, &s, err, sizeof err);
  int64_t on = -1;
  for (size_t i = 0; ok && s.n_tracks == 2 && i < s.tracks[1].n; i++) {
    on = s.tracks[1].ev[i].status == 0x90 ? s.tracks[1].ev[i].tick : on;
  }
  DAW_TEST_ASSERT(ok && !s.skipped && on == far,
                  "a note 401596350 ticks in: read back there (%lld)",
                  (long long)on);
  if (ok) {
    daw_smf_free(&s);
  }
  free(b);
  daw_project_free(p);
}

/* m7 e5b: a track with note curves out as MPE (the configuration, its
 * controllers on channel 1, its notes each on a channel of 2-16 with its
 * bend, pressure and CC 74) and back in as the notes' curves: written
 * again, the same bytes */
static int has3(const DAW_SMF_TRACK *t, int64_t tick, uint8_t a, uint8_t b,
                uint8_t c) {
  for (size_t i = 0; i < t->n; i++) {
    const DAW_SMF_EVENT *e = &t->ev[i];
    if (e->tick == tick && e->status == a && e->d1 == b && e->d2 == c) {
      return 1;
    }
  }
  return 0;
}

static void test_mpe(void) {
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *t = p ? daw_track_add(p, "Lead", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *c = t ? daw_clip_add(t, 0, BAR) : NULL;
  if (!c) {
    DAW_TEST_ASSERT(0, "made");
    daw_project_free(p);
    return;
  }
  p->length = BAR;
  daw_clip_note(c, 0, 2 * DAW_PPQN, 60, 0.8f);
  daw_clip_note(c, 0, DAW_PPQN, 64, 0.8f);
  daw_clip_note(c, 2 * DAW_PPQN, DAW_PPQN, 67, 0.8f);
  daw_clip_ctl_add(c, DAW_EV_CC, 7, 0, 0.5f);
  uint32_t k = daw_note_ex_key(c, 0);
  daw_note_ex_add(c, k, DAW_EXPR_PITCH, 0, 0.0f);
  daw_note_ex_add(c, k, DAW_EXPR_PITCH, DAW_PPQN, 12.0f);
  daw_note_ex_add(c, k, DAW_EXPR_PRESSURE, 0, 0.5f);
  k = daw_note_ex_key(c, 2);
  daw_note_ex_add(c, k, DAW_EXPR_TIMBRE, 0, 0.25f);
  uint8_t *b = NULL, *b2 = NULL;
  size_t n = 0, n2 = 0;
  char err[256], warn[1024];
  DAW_SMF s;
  int ok = daw_smf_write(p, NULL, &b, &n, err, sizeof err, warn, sizeof warn);
  DAW_TEST_ASSERT(ok && strstr(warn, "1 track with note expressions written "
                                     "as MPE"),
                  "written, said (%s)", ok ? warn : err);
  ok = ok && daw_smf_parse(b, n, &s, err, sizeof err);
  if (!ok) {
    free(b);
    daw_project_free(p);
    return;
  }
  const DAW_SMF_TRACK *mt = &s.tracks[1];
  DAW_TEST_ASSERT(has3(mt, 0, 0xb0, 101, 0) && has3(mt, 0, 0xb0, 100, 6) &&
                      has3(mt, 0, 0xb0, 6, 15) && has3(mt, 0, 0xb1, 100, 0) &&
                      has3(mt, 0, 0xb1, 6, 48),
                  "the configuration: 15 note channels, their bend 48");
  DAW_TEST_ASSERT(has3(mt, 0, 0xb0, 7, 64), "the lane on the master channel");
  DAW_TEST_ASSERT(has3(mt, 0, 0x91, 60, 102) && has3(mt, 0, 0xd1, 64, 0) &&
                      has3(mt, DAW_PPQN, 0xe1, 0, 0x50) &&
                      has3(mt, 0, 0x92, 64, 102) &&
                      has3(mt, 2 * DAW_PPQN, 0xb3, 74, 32) &&
                      has3(mt, 2 * DAW_PPQN, 0x93, 67, 102),
                  "each note on a channel of its own, its curves there: 60's "
                  "bend to +12 of 48, 67's timbre on the one never used");
  DAW_PROJECT *q =
      daw_smf_project(&s, RATE, err, sizeof err, warn, sizeof warn);
  const DAW_CLIP *qc = q && q->n_tracks == 1 && q->tracks[0]->n_clips == 1
                           ? q->tracks[0]->clips[0]
                           : NULL;
  DAW_TEST_ASSERT(
      qc && strstr(warn, "MPE (lower zone, 15 note channels)") &&
          qc->n_notes == 3 && qc->n_ctls == 1 && qc->ctls[0].number == 7,
      "read back: one track, its CC 7 lane alone, said (%s)", q ? warn : err);
  if (qc) {
    const DAW_NOTE *a = &qc->notes[0], *e = &qc->notes[1], *g = &qc->notes[2];
    DAW_TEST_ASSERT(
        a->pitch == 60 && daw_note_ex_value(qc, a, DAW_EXPR_PITCH, 0) == 0.0 &&
            daw_note_ex_value(qc, a, DAW_EXPR_PITCH, DAW_PPQN) == 12.0 &&
            daw_note_ex_value(qc, a, DAW_EXPR_PITCH, DAW_PPQN / 2) > 5.9 &&
            daw_note_ex_value(qc, a, DAW_EXPR_PITCH, DAW_PPQN / 2) < 6.1 &&
            fabs(daw_note_ex_value(qc, a, DAW_EXPR_PRESSURE, 0) - 0.5) < 0.005,
        "60's curves back: 0 to +12 semitones, its pressure");
    DAW_TEST_ASSERT(
        e->pitch == 64 && !daw_note_ex_has(qc, e) && g->pitch == 67 &&
            fabs(daw_note_ex_value(qc, g, DAW_EXPR_TIMBRE, 0) - 0.25) < 0.005 &&
            !daw_note_ex_value(qc, g, DAW_EXPR_PITCH, 0),
        "64 at rest has none; 67's timbre alone");
    ok = daw_smf_write(q, NULL, &b2, &n2, err, sizeof err, NULL, 0);

    DAW_TEST_ASSERT(ok && n2 == n && !memcmp(b, b2, n),
                    "written again: the same bytes (%zu against %zu)", n2, n);
  }
  free(b2);
  daw_project_free(q);
  daw_smf_free(&s);
  free(b);
  daw_project_free(p);
}

/* the song's key: every root, Major and Minor, out as a key signature and
 * back the same; another scale writes none and reads back as none; a
 * file's later key change said, its first key kept */
static void test_key(void) {
  const int major = daw_scale_find("Major"), minor = daw_scale_find("Minor");
  int same = 0, metas = 0;
  for (int k = 0; k < 26; k++) {
    DAW_PROJECT *p = daw_project_new(RATE);
    DAW_TRACK *t = p ? daw_track_add(p, "T", DAW_TRACK_MIDI, -1) : NULL;
    DAW_CLIP *c = t ? daw_clip_add(t, 0, BAR) : NULL;
    if (!c) {
      DAW_TEST_ASSERT(0, "made");
      daw_project_free(p);
      return;
    }
    p->length = BAR;
    daw_clip_note(c, 0, DAW_PPQN, 60, 0.5f);
    p->key_root = k % 12;
    p->key_scale = k < 12 ? major : k < 24 ? minor : daw_scale_find("Dorian");
    uint8_t *b = NULL;
    size_t n = 0;
    char err[256], warn[256];
    DAW_SMF s;
    const int ok =
        daw_smf_write(p, NULL, &b, &n, err, sizeof err, warn, sizeof warn) &&
        daw_smf_parse(b, n, &s, err, sizeof err);
    for (size_t i = 0; ok && i < s.tracks[0].n; i++) {
      metas += s.tracks[0].ev[i].d1 == DAW_SMF_META_KEY;
    }
    DAW_PROJECT *q =
        ok ? daw_smf_project(&s, RATE, err, sizeof err, NULL, 0) : NULL;
    same += q &&
            (k < 24 ? q->key_root == p->key_root && q->key_scale == p->key_scale
                    : q->key_scale == 0);
    daw_project_free(q);
    if (ok) {
      daw_smf_free(&s);
    }
    free(b);
    daw_project_free(p);
  }
  DAW_TEST_ASSERT(same == 26 && metas == 24,
                  "the key: %d of 26 back the same, %d of 24 written", same,
                  metas);

  /* C minor (3 flats), a note, then G major (1 sharp) */
  static const uint8_t F[] = {
      'M',  'T',  'h',  'd', 0,   0,    0,    6,    0,    0,    0,    1,
      0,    0x60, 'M',  'T', 'r', 'k',  0,    0,    0,    0x18, 0,    0xff,
      0x59, 2,    0xfd, 1,   0,   0x90, 0x3c, 0x40, 0x60, 0x80, 0x3c, 0,
      0,    0xff, 0x59, 2,   1,   0,    0,    0xff, 0x2f, 0};
  char err[256], warn[256] = "";
  DAW_SMF s;
  const int ok = daw_smf_parse(F, sizeof F, &s, err, sizeof err);
  DAW_PROJECT *q =
      ok ? daw_smf_project(&s, RATE, err, sizeof err, warn, sizeof warn) : NULL;
  DAW_TEST_ASSERT(q && q->key_root == 0 && q->key_scale == minor &&
                      strstr(warn, "1 key change"),
                  "a key change: the first kept (C minor), said: \"%s\"", warn);
  daw_project_free(q);
  if (ok) {
    daw_smf_free(&s);
  }
}

int main(void) {
  test_song();
  test_key();
  test_ramp();
  test_learn();
  test_parts();
  test_gap();
  test_mpe();
  return daw_test_summary();
}
