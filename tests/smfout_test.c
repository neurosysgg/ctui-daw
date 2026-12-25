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
  DAW_PROJECT *project = daw_project_new(RATE);
  if (!project) {
    return NULL;
  }

  project->length = 8 * BAR;
  daw_tempo_map_set_meter(&project->tempo, 2 * BAR, daw_tempo_bpm(120000, RATE),
                          3, 4);
  daw_marker_add(project, BAR, "Verse");
  DAW_TRACK *bass = daw_track_add(project, "Bass", DAW_TRACK_MIDI, -1);
  DAW_DEVICE *midi_out =
      bass ? daw_chain_add(&bass->chain, "daw.midi_out") : NULL;
  DAW_CLIP *clip = bass ? daw_clip_add(bass, 0, 2 * BAR) : NULL;
  DAW_CLIP *other_clip = bass ? daw_clip_add(bass, 4 * BAR, BAR) : NULL;
  DAW_TRACK *keys = daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1);
  DAW_CLIP *this_clip = keys ? daw_clip_add(keys, BAR, BAR) : NULL;
  DAW_TRACK *audio = daw_track_add(project, "Drums", DAW_TRACK_AUDIO, -1);
  DAW_SAMPLE *sample = daw_sample_add(project, "x.wav", NULL, 0, RATE, 1);
  DAW_CLIP *a = audio && sample ? daw_clip_add(audio, 0, BAR) : NULL;

  if (!midi_out || !clip || !other_clip || !this_clip || !a ||
      !daw_chain_add(&keys->chain, "daw.arpeggiator")) {
    daw_project_free(project);
    return NULL;
  }

  a->sample = sample;
  midi_out->params[0] = 3;
  keys->midi_channel = 5;
  daw_clip_note(clip, 0, DAW_PPQN, 36, 0.8f);
  daw_clip_note(clip, DAW_PPQN, DAW_PPQN, 36, 1.0f);
  daw_clip_note(clip, BAR + 3 * DAW_PPQN, 2 * DAW_PPQN, 43, 0.5f); /* cut */
  daw_clip_ctl_add(clip, DAW_EV_CC, 74, 0, 0.0f);
  daw_clip_ctl_add(clip, DAW_EV_CC, 74, DAW_PPQN, 1.0f);
  daw_clip_ctl_add(clip, DAW_EV_BEND, 0, 0, 0.5f);
  daw_clip_ctl_add(clip, DAW_EV_BEND, 0, 2 * DAW_PPQN, 0.25f);
  daw_clip_ctl_add(clip, DAW_EV_PROGRAM, 0, 0, 5.0f / 127.0f);
  daw_clip_ctl_add(clip, DAW_EV_CC14, 1, 0, 1000.0f / 16383.0f);
  daw_clip_ctl_add(clip, DAW_EV_CC14, 1, BAR, 9000.0f / 16383.0f);
  daw_clip_ctl_add(clip, DAW_EV_NRPN, 1234, 0, 0.0f);
  daw_clip_ctl_add(clip, DAW_EV_NRPN, 1234, DAW_PPQN, 1.0f);
  daw_clip_ctl_add(clip, DAW_EV_RPN, 0, 0, 1536.0f / 16383.0f);
  daw_clip_ctl_add(clip, DAW_EV_CC, 6, 0, 0.5f);
  daw_clip_ctl_add(clip, DAW_EV_CC, 6, BAR, 1.0f);
  daw_clip_sysex_add(clip, DAW_PPQN / 2, SYSEX, sizeof SYSEX);
  daw_clip_note(other_clip, 0, DAW_PPQN, 50, 0.5f);
  other_clip->muted = 1;
  daw_clip_note(this_clip, 0, DAW_PPQN, 60, 0.6f);
  daw_clip_note(this_clip, DAW_PPQN, DAW_PPQN, 64, 0.6f);

  return project;
}

/* the channel of track `track_index`'s first channel message, -1 none */
static int channel(const DAW_SMF *smf, size_t track_index) {
  for (size_t i = 0; i < smf->tracks[track_index].n; i++) {
    const uint8_t status = smf->tracks[track_index].ev[i].status;
    if (status >= 0x80 && status < 0xf0) {
      return status & 0x0f;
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
    const DAW_EVENT *x = &a->events[i];
    const DAW_EVENT *y = &b->events[i];
    int same = x->frame == y->frame && x->track == y->track && x->ctl == y->ctl;

    if (same && !x->ctl) {
      same = x->ev.on == y->ev.on && x->ev.pitch == y->ev.pitch &&
             (!x->ev.on || (int)(x->ev.velocity * 127.0f + 0.5f) ==
                               (int)(y->ev.velocity * 127.0f + 0.5f));
    }

    else if (same) {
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
  DAW_PROJECT *project = song();
  uint8_t *bytes = NULL;
  size_t len = 0;
  char err[256];
  char warn[1024];

  if (!project || !daw_smf_write(project, NULL, &bytes, &len, err, sizeof err,
                                 warn, sizeof warn)) {
    DAW_TEST_ASSERT(0, "written: %s", project ? err : "the song");
    daw_project_free(project);
    return;
  }

  DAW_TEST_ASSERT(!strcmp(warn, "MIDI effects not applied: Keys\n"
                                "1 muted clip left out\n"
                                "1 audio track left out\n"),
                  "what's left out said (%s)", warn);
  DAW_SMF smf;
  const int ok = daw_smf_parse(bytes, len, &smf, err, sizeof err);

  DAW_TEST_ASSERT(ok && smf.format == 1 && smf.division == DAW_PPQN &&
                      smf.n_tracks == 3 && !smf.skipped && !smf.cut,
                  "format 1, 960 a quarter, the conductor and two tracks");
  if (!ok) {
    free(bytes);
    daw_project_free(project);
    return;
  }

  DAW_TEST_ASSERT(channel(&smf, 0) == -1 && channel(&smf, 1) == 2 &&
                      channel(&smf, 2) == 4,
                  "Bass on its MIDI Out's channel 3, Keys on its input's 5");
  /* the conductor: 4/4 and 120 at 0, 3/4 at bar 3, the marker */
  const DAW_SMF_TRACK *track = &smf.tracks[0];
  int tempos = 0;
  int meters = 0;
  int markers = 0;

  for (size_t i = 0; i < track->n; i++) {
    tempos += track->ev[i].d1 == DAW_SMF_META_TEMPO;
    meters += track->ev[i].d1 == DAW_SMF_META_METER;
    markers +=
        track->ev[i].d1 == DAW_SMF_META_MARKER && track->ev[i].tick == BAR;
  }

  DAW_TEST_ASSERT(tempos == 1 && meters == 2 && markers == 1,
                  "the conductor: one tempo, two meters, the marker (%d %d %d)",
                  tempos, meters, markers);
  /* a back to back pair: its off before the next on */
  const DAW_SMF_TRACK *bt = &smf.tracks[1];
  int order = 0;

  for (size_t i = 0; i + 1 < bt->n; i++) {
    order |= bt->ev[i].tick == DAW_PPQN && (bt->ev[i].status & 0xf0) == 0x80 &&
             (bt->ev[i + 1].status & 0xf0) == 0x90;
  }

  DAW_TEST_ASSERT(order, "an off before an on at one tick");
  /* read back: the score the same */
  DAW_PROJECT *other =
      daw_smf_project(&smf, RATE, err, sizeof err, warn, sizeof warn);
  DAW_SCORE *score = daw_score_build(project, err, sizeof err);
  DAW_SCORE *sb = other ? daw_score_build(other, err, sizeof err) : NULL;
  char why[128] = "";
  DAW_TEST_ASSERT(
      other && score && sb && same_score(score, sb, why, sizeof why) &&
          other->tempo.n == 2 && other->tempo.segs[1].tick == 2 * BAR &&
          other->tempo.segs[1].beats_per_bar == 3 &&
          other->tempo.segs[0].rate.num * project->tempo.segs[0].rate.den ==
              project->tempo.segs[0].rate.num * other->tempo.segs[0].rate.den &&
          other->n_markers == 1 && !strcmp(other->tracks[0]->name, "Bass"),
      "read back: the same score, tempo map and marker (%s)", why);
  const DAW_CLIP *the_clip =
      other && other->tracks[0]->n_clips ? other->tracks[0]->clips[0] : NULL;
  size_t wide = 0;
  size_t lsb = 0;
  size_t nrpn = 0;
  size_t rpn = 0;
  size_t data = 0;
  size_t parts = 0;

  for (size_t i = 0; the_clip && i < the_clip->n_ctls; i++) {
    const DAW_CLIP_CTL *point = &the_clip->ctls[i];
    wide += point->kind == DAW_EV_CC14 && point->number == 1;
    lsb += point->kind == DAW_EV_CC && point->number == 33;
    nrpn += point->kind == DAW_EV_NRPN && point->number == 1234;
    rpn += point->kind == DAW_EV_RPN && point->number == 0;
    data += point->kind == DAW_EV_CC && point->number == 6;
    parts += point->kind == DAW_EV_CC &&
             (point->number == 38 || point->number >= 98);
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
  daw_score_free(score);
  daw_score_free(sb);
  daw_project_free(other);
  daw_smf_free(&smf);
  free(bytes);
  daw_project_free(project);
}

/* a ramp: its steps' tempos, each the step's rate to a microsecond; read
 * back, a frame lost a point at most (a point's start is floored, a
 * ramp's steps aren't) */
static void test_ramp(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track =
      project ? daw_track_add(project, "T", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *clip = track ? daw_clip_add(track, 0, 4 * BAR) : NULL;

  if (!clip) {
    DAW_TEST_ASSERT(0, "made");
    daw_project_free(project);
    return;
  }

  project->length = 4 * BAR;
  daw_tempo_map_set(&project->tempo, BAR, daw_tempo_bpm(140000, RATE), 4);
  daw_tempo_map_set_ramp(&project->tempo, 0, 1);

  for (int i = 0; i < 16; i++) {
    daw_clip_note(clip, (int64_t)i * DAW_PPQN, DAW_PPQN / 2, 60, 0.5f);
  }

  uint8_t *bytes = NULL;
  size_t len = 0;
  char err[256];
  char warn[256];
  DAW_SMF smf;
  const int ok = daw_smf_write(project, NULL, &bytes, &len, err, sizeof err,
                               warn, sizeof warn) &&
                 daw_smf_parse(bytes, len, &smf, err, sizeof err);
  int tempos = 0;

  for (size_t i = 0; ok && i < smf.tracks[0].n; i++) {
    tempos += smf.tracks[0].ev[i].d1 == DAW_SMF_META_TEMPO;
  }

  DAW_PROJECT *other =
      ok ? daw_smf_project(&smf, RATE, err, sizeof err, NULL, 0) : NULL;
  int64_t worst = 0;
  int64_t rates = 1;

  for (size_t i = 0;
       other && other->tempo.n == project->tempo.n && i < other->tempo.n; i++) {
    const double a = (double)project->tempo.segs[i].rate.num /
                     (double)project->tempo.segs[i].rate.den;
    const double r = (double)other->tempo.segs[i].rate.num /
                     (double)other->tempo.segs[i].rate.den;

    rates &= other->tempo.segs[i].tick == project->tempo.segs[i].tick &&
             r / a > 1 - 2e-6 && r / a < 1 + 2e-6;
  }

  for (int64_t tick = 0; other && tick <= 4 * BAR; tick += DAW_PPQN / 4) {
    const int64_t delta = daw_tempo_map_frame(&other->tempo, tick) -
                          daw_tempo_map_frame(&project->tempo, tick);
    worst = delta < 0 ? (-delta > worst ? -delta : worst)
                      : (delta > worst ? delta : worst);
  }

  DAW_TEST_ASSERT(other && tempos > 30 && other->tempo.n == project->tempo.n &&
                      rates && worst <= tempos,
                  "a ramp: %d tempos, each its step's, read back within %lld "
                  "frames",
                  tempos, (long long)worst);
  daw_project_free(other);

  if (ok) {
    daw_smf_free(&smf);
  }

  free(bytes);
  daw_project_free(project);
}

/* automation: a lane on a parameter learned from CC 20 on channel 2 as
 * that CC there, over the learn's range; an unlearned one said */
static void test_learn(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *lead_track =
      project ? daw_track_add(project, "Lead", DAW_TRACK_MIDI, -1) : NULL;
  DAW_DEVICE *synth =
      lead_track ? daw_chain_add(&lead_track->chain, "daw.synth") : NULL;
  const int cut = synth ? daw_param_index(synth->type, "cutoff") : -1;
  const int res = synth ? daw_param_index(synth->type, "res") : -1;
  DAW_ENVELOPE *env = cut >= 0 ? daw_env_get(lead_track, DAW_AUTO_DEVICE,
                                             synth->id, (uint32_t)cut)
                               : NULL;
  DAW_ENVELOPE *envelope = res >= 0 ? daw_env_get(lead_track, DAW_AUTO_DEVICE,
                                                  synth->id, (uint32_t)res)
                                    : NULL;

  if (project) {
    project->learn = env && envelope ? calloc(1, sizeof *project->learn) : NULL;
  }

  if (!project || !project->learn) {
    DAW_TEST_ASSERT(0, "made");
    daw_project_free(project);
    return;
  }

  const DAW_PARAM_INFO *info = &synth->type->params[cut];
  project->length = BAR;
  project->n_learn = project->cap_learn = 1;
  project->learn[0] = (DAW_LEARN){.kind = DAW_LEARN_CC,
                                  .channel = 1,
                                  .number = 20,
                                  .device = synth->id,
                                  .param = (uint32_t)cut,
                                  .min = info->min,
                                  .max = info->max};
  /* held at the bottom, then at the top from beat 2 */
  daw_env_insert(env, 0, 0.0f);
  env->points[0].shape = DAW_AUTO_HOLD;
  daw_env_insert(env, DAW_PPQN, 1.0f);
  daw_env_insert(envelope, 0, 0.5f);
  uint8_t *bytes = NULL;
  size_t len = 0;
  char err[256];
  char warn[256];
  DAW_SMF smf;
  const int ok = daw_smf_write(project, NULL, &bytes, &len, err, sizeof err,
                               warn, sizeof warn) &&
                 daw_smf_parse(bytes, len, &smf, err, sizeof err);
  int at0 = -1;
  int at1 = -1;
  int others = 0;

  for (size_t i = 0; ok && smf.n_tracks == 2 && i < smf.tracks[1].n; i++) {
    const DAW_SMF_EVENT *event = &smf.tracks[1].ev[i];
    if (event->status == 0xb1 && event->d1 == 20) {
      at0 = event->tick == 0 ? event->d2 : at0;
      at1 = event->tick == DAW_PPQN ? event->d2 : at1;
    }

    else if (event->status != 0xff) {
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
  project->learn[0].max = daw_param_from_norm(info, 0.5);
  free(bytes);

  if (ok) {
    daw_smf_free(&smf);
  }

  const int ok2 =
      daw_smf_write(project, NULL, &bytes, &len, err, sizeof err, NULL, 0) &&
      daw_smf_parse(bytes, len, &smf, err, sizeof err);
  int top = -1;

  for (size_t i = 0; ok2 && i < smf.tracks[1].n; i++) {
    const DAW_SMF_EVENT *event = &smf.tracks[1].ev[i];
    top = event->status == 0xb1 && event->tick == DAW_PPQN ? event->d2 : top;
  }

  DAW_TEST_ASSERT(top == 127,
                  "a learn over half the travel: the lane's top "
                  "past it at 127 (%d)",
                  top);
  if (ok2) {
    daw_smf_free(&smf);
  }

  free(bytes);
  daw_project_free(project);
}

/* a range (bars 2-3): what starts in it, from 0, the lane's value at its
 * start; one clip alone from its start, named by it; nothing refused */
static void test_parts(void) {
  DAW_PROJECT *project = song();
  if (!project) {
    DAW_TEST_ASSERT(0, "made");
    return;
  }

  uint8_t *bytes = NULL;
  size_t len = 0;
  char err[256];
  char warn[1024];
  DAW_SMF smf;
  const DAW_SMF_OUT range = {BAR, 2 * BAR, NULL};
  int ok = daw_smf_write(project, &range, &bytes, &len, err, sizeof err, warn,
                         sizeof warn) &&
           daw_smf_parse(bytes, len, &smf, err, sizeof err);
  int notes = 0;
  int cc74 = -1;
  int markers = 0;

  for (size_t track_index = 0; ok && track_index < smf.n_tracks;
       track_index++) {
    for (size_t i = 0; i < smf.tracks[track_index].n; i++) {
      const DAW_SMF_EVENT *event = &smf.tracks[track_index].ev[i];
      notes += (event->status & 0xf0) == 0x90;
      cc74 =
          (event->status & 0xf0) == 0xb0 && event->d1 == 74 && event->tick == 0
              ? event->d2
              : cc74;
      markers += event->status == 0xff && event->d1 == DAW_SMF_META_MARKER &&
                 event->tick == 0;
    }
  }

  /* Bass's cut note and Keys' two */
  DAW_TEST_ASSERT(ok && smf.n_tracks == 3 && notes == 3 && cc74 == 127 &&
                      markers == 1,
                  "bars 2-3: three notes, CC 74 held at 127 at its start, "
                  "the marker at 0 (%d %d %d)",
                  notes, cc74, markers);
  if (ok) {
    daw_smf_free(&smf);
  }

  free(bytes);
  /* one clip: Keys' from 0, its name its track's */
  const DAW_SMF_OUT one = {0, 0, project->tracks[1]->clips[0]};
  ok = daw_smf_write(project, &one, &bytes, &len, err, sizeof err, warn,
                     sizeof warn) &&
       daw_smf_parse(bytes, len, &smf, err, sizeof err);
  int first = -1;
  char name[16] = "";

  for (size_t i = 0; ok && smf.n_tracks == 2 && i < smf.tracks[1].n; i++) {
    const DAW_SMF_EVENT *event = &smf.tracks[1].ev[i];
    first =
        first < 0 && (event->status & 0xf0) == 0x90 ? (int)event->tick : first;

    if (event->status == 0xff && event->d1 == DAW_SMF_META_NAME &&
        event->len < 16) {
      memcpy(name, smf.bytes + event->at, event->len);
    }
  }

  DAW_TEST_ASSERT(ok && first == 0 && !strcmp(name, "Keys") &&
                      !strcmp(warn, "MIDI effects not applied: Keys\n"),
                  "one clip: from 0, named, its MIDI effects said (%d %s)",
                  first, name);
  if (ok) {
    daw_smf_free(&smf);
  }

  free(bytes);
  /* an audio clip and an empty song: refused */
  const DAW_SMF_OUT au = {0, 0, project->tracks[2]->clips[0]};

  DAW_TEST_ASSERT(
      !daw_smf_write(project, &au, &bytes, &len, err, sizeof err, NULL, 0),
      "an audio clip refused (%s)", err);
  daw_project_free(project);
  project = daw_project_new(RATE);
  DAW_TEST_ASSERT(project &&
                      !daw_smf_write(project, NULL, &bytes, &len, err,
                                     sizeof err, NULL, 0) &&
                      !bytes,
                  "an empty song refused (%s)", err);
  daw_project_free(project);
}

/* a gap past a delta's four bytes (2^28 - 1 ticks): split, read back
 * whole (the fuzzer's) */
static void test_gap(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *track =
      project ? daw_track_add(project, "T", DAW_TRACK_MIDI, -1) : NULL;
  const int64_t far = (int64_t)401596350;
  DAW_CLIP *clip = track ? daw_clip_add(track, 0, far + BAR) : NULL;

  if (!clip || !daw_clip_note(clip, far, 1, 19, 0.5f)) {
    DAW_TEST_ASSERT(0, "made");
    daw_project_free(project);
    return;
  }

  project->length = far + BAR;
  uint8_t *bytes = NULL;
  size_t len = 0;
  char err[256];
  DAW_SMF smf;
  const int ok =
      daw_smf_write(project, NULL, &bytes, &len, err, sizeof err, NULL, 0) &&
      daw_smf_parse(bytes, len, &smf, err, sizeof err);
  int64_t on = -1;

  for (size_t i = 0; ok && smf.n_tracks == 2 && i < smf.tracks[1].n; i++) {
    on = smf.tracks[1].ev[i].status == 0x90 ? smf.tracks[1].ev[i].tick : on;
  }

  DAW_TEST_ASSERT(ok && !smf.skipped && on == far,
                  "a note 401596350 ticks in: read back there (%lld)",
                  (long long)on);
  if (ok) {
    daw_smf_free(&smf);
  }

  free(bytes);
  daw_project_free(project);
}

/* m7 e5b: a track with note curves out as MPE (the configuration, its
 * controllers on channel 1, its notes each on a channel of 2-16 with its
 * bend, pressure and CC 74) and back in as the notes' curves: written
 * again, the same bytes */
static int has3(const DAW_SMF_TRACK *track, int64_t tick, uint8_t a, uint8_t b,
                uint8_t c) {
  for (size_t i = 0; i < track->n; i++) {
    const DAW_SMF_EVENT *event = &track->ev[i];
    if (event->tick == tick && event->status == a && event->d1 == b &&
        event->d2 == c) {
      return 1;
    }
  }

  return 0;
}

static void test_mpe(void) {
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *lead_track =
      project ? daw_track_add(project, "Lead", DAW_TRACK_MIDI, -1) : NULL;
  DAW_CLIP *clip = lead_track ? daw_clip_add(lead_track, 0, BAR) : NULL;

  if (!clip) {
    DAW_TEST_ASSERT(0, "made");
    daw_project_free(project);
    return;
  }

  project->length = BAR;
  daw_clip_note(clip, 0, 2 * DAW_PPQN, 60, 0.8f);
  daw_clip_note(clip, 0, DAW_PPQN, 64, 0.8f);
  daw_clip_note(clip, 2 * DAW_PPQN, DAW_PPQN, 67, 0.8f);
  daw_clip_ctl_add(clip, DAW_EV_CC, 7, 0, 0.5f);
  uint32_t idx = daw_note_ex_key(clip, 0);

  daw_note_ex_add(clip, idx, DAW_EXPR_PITCH, 0, 0.0f);
  daw_note_ex_add(clip, idx, DAW_EXPR_PITCH, DAW_PPQN, 12.0f);
  daw_note_ex_add(clip, idx, DAW_EXPR_PRESSURE, 0, 0.5f);
  idx = daw_note_ex_key(clip, 2);
  daw_note_ex_add(clip, idx, DAW_EXPR_TIMBRE, 0, 0.25f);
  uint8_t *bytes = NULL;
  uint8_t *b2 = NULL;
  size_t len = 0;
  size_t n2 = 0;
  char err[256];
  char warn[1024];
  DAW_SMF smf;
  int ok = daw_smf_write(project, NULL, &bytes, &len, err, sizeof err, warn,
                         sizeof warn);

  DAW_TEST_ASSERT(ok && strstr(warn, "1 track with note expressions written "
                                     "as MPE"),
                  "written, said (%s)", ok ? warn : err);
  ok = ok && daw_smf_parse(bytes, len, &smf, err, sizeof err);

  if (!ok) {
    free(bytes);
    daw_project_free(project);
    return;
  }

  const DAW_SMF_TRACK *mt = &smf.tracks[1];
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
  DAW_PROJECT *other =
      daw_smf_project(&smf, RATE, err, sizeof err, warn, sizeof warn);
  const DAW_CLIP *track =
      other && other->n_tracks == 1 && other->tracks[0]->n_clips == 1
          ? other->tracks[0]->clips[0]
          : NULL;

  DAW_TEST_ASSERT(track && strstr(warn, "MPE (lower zone, 15 note channels)") &&
                      track->n_notes == 3 && track->n_ctls == 1 &&
                      track->ctls[0].number == 7,
                  "read back: one track, its CC 7 lane alone, said (%s)",
                  other ? warn : err);
  if (track) {
    const DAW_NOTE *note = &track->notes[0];
    const DAW_NOTE *this_note = &track->notes[1];
    const DAW_NOTE *g = &track->notes[2];

    DAW_TEST_ASSERT(
        note->pitch == 60 &&
            daw_note_ex_value(track, note, DAW_EXPR_PITCH, 0) == 0.0 &&
            daw_note_ex_value(track, note, DAW_EXPR_PITCH, DAW_PPQN) == 12.0 &&
            daw_note_ex_value(track, note, DAW_EXPR_PITCH, DAW_PPQN / 2) >
                5.9 &&
            daw_note_ex_value(track, note, DAW_EXPR_PITCH, DAW_PPQN / 2) <
                6.1 &&
            fabs(daw_note_ex_value(track, note, DAW_EXPR_PRESSURE, 0) - 0.5) <
                0.005,
        "60's curves back: 0 to +12 semitones, its pressure");
    DAW_TEST_ASSERT(this_note->pitch == 64 &&
                        !daw_note_ex_has(track, this_note) && g->pitch == 67 &&
                        fabs(daw_note_ex_value(track, g, DAW_EXPR_TIMBRE, 0) -
                             0.25) < 0.005 &&
                        !daw_note_ex_value(track, g, DAW_EXPR_PITCH, 0),
                    "64 at rest has none; 67's timbre alone");
    ok = daw_smf_write(other, NULL, &b2, &n2, err, sizeof err, NULL, 0);

    DAW_TEST_ASSERT(ok && n2 == len && !memcmp(bytes, b2, len),
                    "written again: the same bytes (%zu against %zu)", n2, len);
  }

  free(b2);
  daw_project_free(other);
  daw_smf_free(&smf);
  free(bytes);
  daw_project_free(project);
}

/* the song's key: every root, Major and Minor, out as a key signature and
 * back the same; another scale writes none and reads back as none; a
 * file's later key change said, its first key kept */
static void test_key(void) {
  const int major = daw_scale_find("Major");
  const int minor = daw_scale_find("Minor");
  int same = 0;
  int metas = 0;

  for (int k = 0; k < 26; k++) {
    DAW_PROJECT *project = daw_project_new(RATE);
    DAW_TRACK *track =
        project ? daw_track_add(project, "T", DAW_TRACK_MIDI, -1) : NULL;
    DAW_CLIP *clip = track ? daw_clip_add(track, 0, BAR) : NULL;

    if (!clip) {
      DAW_TEST_ASSERT(0, "made");
      daw_project_free(project);
      return;
    }

    project->length = BAR;
    daw_clip_note(clip, 0, DAW_PPQN, 60, 0.5f);
    project->key_root = k % 12;
    project->key_scale = k < 12   ? major
                         : k < 24 ? minor
                                  : daw_scale_find("Dorian");
    uint8_t *bytes = NULL;
    size_t len = 0;
    char err[256];
    char warn[256];
    DAW_SMF smf;
    const int ok = daw_smf_write(project, NULL, &bytes, &len, err, sizeof err,
                                 warn, sizeof warn) &&
                   daw_smf_parse(bytes, len, &smf, err, sizeof err);

    for (size_t i = 0; ok && i < smf.tracks[0].n; i++) {
      metas += smf.tracks[0].ev[i].d1 == DAW_SMF_META_KEY;
    }

    DAW_PROJECT *other =
        ok ? daw_smf_project(&smf, RATE, err, sizeof err, NULL, 0) : NULL;
    same += other && (k < 24 ? other->key_root == project->key_root &&
                                   other->key_scale == project->key_scale
                             : other->key_scale == 0);
    daw_project_free(other);

    if (ok) {
      daw_smf_free(&smf);
    }

    free(bytes);
    daw_project_free(project);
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
  char err[256];
  char warn[256] = "";
  DAW_SMF smf;
  const int ok = daw_smf_parse(F, sizeof F, &smf, err, sizeof err);
  DAW_PROJECT *other =
      ok ? daw_smf_project(&smf, RATE, err, sizeof err, warn, sizeof warn)
         : NULL;

  DAW_TEST_ASSERT(other && other->key_root == 0 && other->key_scale == minor &&
                      strstr(warn, "1 key change"),
                  "a key change: the first kept (C minor), said: \"%s\"", warn);
  daw_project_free(other);

  if (ok) {
    daw_smf_free(&smf);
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
