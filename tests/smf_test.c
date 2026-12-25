/* MIDI files in (the MIDI update's m6a, import/smf/): the reader -- the
 * header's kinds, running status (across a meta), an on at 0 an off,
 * SysEx whole and in packets, an escape skipped, a track cut short, ticks
 * in DAW_PPQN (rounded; SMPTE's at 120 BPM) -- and the project made of
 * it: exact tempos, meters, markers, a track a file's track (format 0's a
 * channel), each with the Synth and one clip a bar long at least, notes
 * paired first-on first-off with the pedal held into them, the
 * controllers as held lanes, SysEx; tests/data/smf/song.mid against its
 * golden summary (song.txt); and a file put into a song (ui/midifile.h),
 * undone to the byte. */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "daw_test.h"
#include "engine/automation.h"
#include "engine/edit.h"
#include "engine/midi.h"
#include "import/files.h"
#include "import/project.h"
#include "import/smf/smf.h"
#include "ui/midifile.h"

#define RATE 48000

/* a file: the header, then tracks of `count` bytes each */
static size_t file(uint8_t *out, int format, uint16_t division,
                   const uint8_t *const *tracks, const size_t *count, int ntr) {
  static const uint8_t h[] = {'M', 'T', 'h', 'd', 0, 0, 0, 6};
  size_t idx = 0;

  memcpy(out, h, sizeof h);
  idx += sizeof h;
  const uint8_t w[] = {0,
                       (uint8_t)format,
                       0,
                       (uint8_t)ntr,
                       (uint8_t)(division >> 8),
                       (uint8_t)division};

  memcpy(out + idx, w, sizeof w);
  idx += sizeof w;

  for (int track_index = 0; track_index < ntr; track_index++) {
    memcpy(out + idx, "MTrk", 4);
    out[idx + 4] = (uint8_t)(count[track_index] >> 24);
    out[idx + 5] = (uint8_t)(count[track_index] >> 16);
    out[idx + 6] = (uint8_t)(count[track_index] >> 8);
    out[idx + 7] = (uint8_t)count[track_index];
    memcpy(out + idx + 8, tracks[track_index], count[track_index]);
    idx += 8 + count[track_index];
  }

  return idx;
}

static void test_reader(void) {
  DAW_SMF smf;
  char err[256];
  static uint8_t bytes[4096];
  DAW_TEST_ASSERT(!daw_smf_parse((const uint8_t *)"RIFF0000WAVEfmt ", 16, &smf,
                                 err, sizeof err),
                  "not one: refused (%s)", err);
  /* running status across a meta; an on at 0; SysEx in two packets; an
   * escape; a stray data byte before any status */
  static const uint8_t t0[] = {
      0x00, 0x45,                         /* a data byte: no status yet */
      0x00, 0x90, 60,   100,              /* on */
      0x00, 0xff, 0x01, 1,    'x',        /* a text meta */
      0x60, 60,   0,                      /* running: an on at 0, 96 later */
      0x00, 0xf0, 3,    0x41, 0x10, 0x42, /* F0 41 10 42 ... */
      0x05, 0xf7, 2,    0x12, 0xf7,       /* ... 12 F7 */
      0x00, 0xf7, 1,    0xfe,             /* an escape */
      0x00, 0xc3, 9,                      /* a program: one byte */
      0x00, 0xff, 0x2f, 0};
  const uint8_t *tr[] = {t0};
  size_t count = sizeof t0;
  size_t len = file(bytes, 0, 96, tr, &count, 1);
  int ok = daw_smf_parse(bytes, len, &smf, err, sizeof err);
  const DAW_SMF_TRACK *track = ok ? &smf.tracks[0] : NULL;
  DAW_TEST_ASSERT(ok && smf.n_tracks == 1 && track->n == 6 &&
                      track->ev[0].status == 0x90 && track->ev[0].d2 == 100 &&
                      track->ev[1].status == 0xff &&
                      track->ev[2].status == 0x90 && track->ev[2].d2 == 0 &&
                      track->ev[2].tick == 960,
                  "running status across a meta, the file's 96 a beat as "
                  "960 (%zu events)",
                  track ? track->n : 0);
  static const uint8_t want[] = {0xf0, 0x41, 0x10, 0x42, 0x12, 0xf7};

  DAW_TEST_ASSERT(track && track->n == 6 && track->ev[3].status == 0xf0 &&
                      track->ev[3].len == sizeof want &&
                      !memcmp(smf.bytes + track->ev[3].at, want, sizeof want) &&
                      track->ev[4].status == 0xc3 && track->ev[4].d1 == 9 &&
                      smf.skipped == 2 && !smf.cut,
                  "a SysEx in two packets joined; the escape and the stray "
                  "byte skipped (%zu)",
                  smf.skipped);
  daw_smf_free(&smf);
  /* cut short: its length past the file */
  len = file(bytes, 0, 96, tr, &count, 1);
  ok = daw_smf_parse(bytes, len - 12, &smf, err, sizeof err);
  DAW_TEST_ASSERT(ok && smf.cut == 1 && smf.tracks[0].n >= 2,
                  "cut short: what came before kept, said once");
  daw_smf_free(&smf);
  /* rounded: division 1000, a tick at 1 is 0.96 of ours */
  static const uint8_t t1[] = {0x01, 0x90, 60, 1, 0x83, 0x73, 0x80, 60, 0};

  tr[0] = t1;
  count = sizeof t1;
  len = file(bytes, 1, 1000, tr, &count, 1);
  ok = daw_smf_parse(bytes, len, &smf, err, sizeof err);
  DAW_TEST_ASSERT(ok && smf.tracks[0].n == 2 && smf.tracks[0].ev[0].tick == 1 &&
                      smf.tracks[0].ev[1].tick == 480,
                  "ticks rounded to ours: 1 -> 1, 500 -> 480");
  daw_smf_free(&smf);
  /* SMPTE: 25 fps of 40 ticks, a second is two beats at 120 */
  static const uint8_t t2[] = {0x00, 0x90, 60, 100, 0x87, 0x68, 0x80, 60, 0};

  tr[0] = t2;
  count = sizeof t2;
  len = file(bytes, 0, (uint16_t)(0xe7 << 8 | 40), tr, &count, 1);
  ok = daw_smf_parse(bytes, len, &smf, err, sizeof err);
  DAW_TEST_ASSERT(ok && smf.smpte && smf.tracks[0].ev[1].tick == 2 * DAW_PPQN,
                  "SMPTE: a second (1000 ticks) two beats");
  daw_smf_free(&smf);
  bytes[9] = 3; /* format 3 */
  DAW_TEST_ASSERT(!daw_smf_parse(bytes, len, &smf, err, sizeof err),
                  "a format it can't read: refused (%s)", err);
}

/* the file read and made a project of */
static DAW_PROJECT *project_of(const uint8_t *bytes, size_t len, char *warn,
                               size_t wl) {
  DAW_SMF smf;
  char err[256];

  if (!daw_smf_parse(bytes, len, &smf, err, sizeof err)) {
    DAW_TEST_ASSERT(0, "read: %s", err);
    return NULL;
  }

  DAW_PROJECT *project = daw_smf_project(&smf, RATE, err, sizeof err, warn, wl);
  daw_smf_free(&smf);
  DAW_TEST_ASSERT(project != NULL, "made: %s", project ? "" : err);

  return project;
}

static void test_build(void) {
  static uint8_t bytes[4096];
  /* a conductor (a tempo of 0.6 s a beat, 3/4, a marker), and two
   * channels on one track: format 0 */
  static const uint8_t cond[] = {
      0x00, 0xff, 0x51, 3,   0x09, 0x27, 0xc0, /* 600000 us */
      0x00, 0xff, 0x58, 4,   3,    2,    24,   8,    0x00,
      0xff, 0x06, 2,    'A', 'B',  0x00, 0xff, 0x2f, 0};
  static const uint8_t two[] = {
      0x00, 0xff, 0x03, 3,   'P',  'n',  'o',        /* its name */
      0x00, 0x90, 60,   100, 0x00, 0x91, 50,   64,   /* two channels */
      0x10, 0x90, 60,   90,                          /* 60 again, overlapping */
      0x50, 0x80, 60,   0,                           /* the first 60 ends */
      0x00, 0xb1, 74,   127, 0x00, 0xe1, 0x00, 0x40, /* CC 74, the bend */
      0x30, 0x80, 60,   0,                           /* the second ends */
      0x00, 0xff, 0x2f, 0};
  const uint8_t *tr[] = {cond, two};
  const size_t count[] = {sizeof cond, sizeof two};
  char warn[1024];
  size_t len = file(bytes, 1, 96, tr, count, 2);
  DAW_PROJECT *project = project_of(bytes, len, warn, sizeof warn);

  if (!project) {
    return;
  }

  const DAW_TEMPO_SEG *seg = &project->tempo.segs[0];
  DAW_TEST_ASSERT(project->tempo.n == 1 &&
                      seg->rate.num * 1 == 30 * seg->rate.den &&
                      seg->beats_per_bar == 3 && project->n_markers == 1 &&
                      !strcmp(project->markers[0].name, "AB"),
                  "0.6 s a beat at 48 kHz: 30 frames a tick exactly; 3/4; "
                  "the marker");
  DAW_TEST_ASSERT(project->n_tracks == 1 &&
                      !strcmp(project->tracks[0]->name, "Pno") &&
                      project->tracks[0]->chain.n_devices == 1 &&
                      !strcmp(project->tracks[0]->chain.devices[0]->type->id,
                              "daw.synth") &&
                      strstr(warn, "channels played as one"),
                  "format 1: the conductor no track, the other its name and "
                  "a Synth, its two channels one (said)");
  const DAW_CLIP *clip = project->tracks[0]->clips[0];
  DAW_TEST_ASSERT(
      clip->n_notes == 3 && clip->notes[0].pitch == 50 &&
          clip->notes[1].pitch == 60 && clip->notes[1].length == 960 &&
          clip->notes[2].start == 160 && clip->notes[2].length == 1280,
      "first on, first off: the first 60 a beat, the second to "
      "a beat and a half");
  size_t first;
  DAW_TEST_ASSERT(daw_clip_ctl_lane(clip, DAW_EV_CC, 74, &first) == 1 &&
                      clip->ctls[first].value == 1.0f &&
                      clip->ctls[first].shape == DAW_AUTO_HOLD &&
                      daw_clip_ctl_lane(clip, DAW_EV_BEND, 0, &first) == 1 &&
                      clip->ctls[first].value > 0.5f &&
                      clip->ctls[first].value < 0.5001f,
                  "CC 74 and the bend at rest, held lanes");
  DAW_TEST_ASSERT(clip->start == 0 && clip->length == 3 * DAW_PPQN &&
                      project->length == clip->length,
                  "the clip: a bar of 3/4 (its last event inside it)");
  daw_project_free(project);

  /* format 0: split by channel; the pedal; all notes off; poly pressure */
  static const uint8_t f0[] = {
      0x00, 0xb0, 64, 127, 0x00, 0x90, 40,   100, /* pedal down, 40 */
      0x10, 0x80, 40, 0,                          /* released: held */
      0x10, 0x90, 40, 90,                         /* struck again: ends it */
      0x10, 0x80, 40, 0,   0x20, 0xb0, 64,   0,   /* pedal up: ends it */
      0x00, 0x99, 36, 100, 0x10, 0xb9, 123,  0,   /* ch 10, all off */
      0x00, 0xa9, 36, 20,  0x00, 0xff, 0x2f, 0};
  tr[0] = f0;
  len = file(bytes, 0, 96, tr, &(size_t){sizeof f0}, 1);
  project = project_of(bytes, len, warn, sizeof warn);

  if (!project) {
    return;
  }

  const DAW_CLIP *track =
      project->n_tracks == 2 ? project->tracks[0]->clips[0] : NULL;
  const DAW_CLIP *other_clip =
      project->n_tracks == 2 ? project->tracks[1]->clips[0] : NULL;

  DAW_TEST_ASSERT(track && other_clip &&
                      !strcmp(project->tracks[0]->name, "Channel 1") &&
                      !strcmp(project->tracks[1]->name, "Channel 10"),
                  "format 0: a track a channel");
  DAW_TEST_ASSERT(
      track && track->n_notes == 2 && track->notes[0].length == 320 &&
          track->notes[1].start == 320 && track->notes[1].length == 480 &&
          daw_clip_ctl_lane(track, DAW_EV_CC, 64, &first) == 0,
      "the pedal held into the notes, struck again ending one, "
      "no CC 64 lane");
  DAW_TEST_ASSERT(other_clip && other_clip->n_notes == 1 &&
                      other_clip->notes[0].length == 160 &&
                      strstr(warn, "1 poly pressure"),
                  "all notes off ends ch 10's; poly pressure left out (said)");
  daw_project_free(project);
}

/* the summary the golden holds: the tempo map, the markers, each track's
 * name, devices, clip, notes, lanes and SysEx */
static char *summary(const DAW_PROJECT *project) {
  size_t cap = 1 << 16;
  size_t idx = 0;
  char *buf = malloc(cap);
#define PUT(...) idx += (size_t)snprintf(buf + idx, cap - idx, __VA_ARGS__)
  PUT("length %lld\n", (long long)project->length);
  for (size_t i = 0; i < project->tempo.n; i++) {
    const DAW_TEMPO_SEG *seg = &project->tempo.segs[i];
    PUT("tempo %lld %llu/%llu %u/%u\n", (long long)seg->tick,
        (unsigned long long)seg->rate.num, (unsigned long long)seg->rate.den,
        seg->beats_per_bar, seg->beat_unit);
  }

  for (size_t i = 0; i < project->n_markers; i++) {
    PUT("marker %lld %s\n", (long long)project->markers[i].tick,
        project->markers[i].name);
  }

  for (size_t track_index = 0; track_index < project->n_tracks; track_index++) {
    const DAW_TRACK *track = project->tracks[track_index];
    PUT("track %s:", track->name);

    for (size_t i = 0; i < track->chain.n_devices; i++) {
      PUT(" %s", track->chain.devices[i]->type->id);
    }

    PUT("\n");
    for (size_t ci = 0; ci < track->n_clips; ci++) {
      const DAW_CLIP *clip = track->clips[ci];
      PUT(" clip %lld %lld\n", (long long)clip->start, (long long)clip->length);

      for (size_t i = 0; i < clip->n_notes; i++) {
        PUT("  note %lld %lld %u %.4f\n", (long long)clip->notes[i].start,
            (long long)clip->notes[i].length, clip->notes[i].pitch,
            (double)clip->notes[i].velocity);
      }

      for (size_t i = 0; i < clip->n_ctls; i++) {
        PUT("  ctl %s %u %lld %.4f\n", daw_clip_ctl_kind_id(clip->ctls[i].kind),
            clip->ctls[i].number, (long long)clip->ctls[i].tick,
            (double)clip->ctls[i].value);
      }

      for (size_t i = 0; i < clip->n_sysex; i++) {
        PUT("  sysex %lld", (long long)clip->sysex[i].tick);
        for (uint32_t j = 0; j < clip->sysex[i].len; j++) {
          PUT(" %02X", daw_clip_sysex_bytes(clip, i)[j]);
        }

        PUT("\n");
      }
    }
  }
#undef PUT
  return buf;
}

static void test_golden(void) {
  char err[256];
  char warn[1024];
  DAW_PROJECT *project = daw_smf_import("data/smf/song.mid", RATE, err,
                                        sizeof err, warn, sizeof warn);

  if (!project) {
    DAW_TEST_ASSERT(0, "song.mid: %s", err);
    return;
  }

  char *got = summary(project);
  size_t len = 0;
  char *want = daw_file_bytes("data/smf/song.txt", 1 << 20, &len, "the golden",
                              err, sizeof err);
  const int same = want && !strcmp(got, want);

  if (!same) {
    FILE *file = fopen("../build/test-out/smf_song.txt", "w");
    if (file) {
      fputs(got, file);
      fclose(file);
    }
  }

  DAW_TEST_ASSERT(same, "song.mid as its golden says (got: "
                        "build/test-out/smf_song.txt)");
  DAW_TEST_ASSERT(!strcmp(warn, "1 poly pressure event left out\n"),
                  "its one warning (%s)", warn);
  /* the project's own file: the same after a round trip */
  char *text = daw_project_text(project, NULL, err, sizeof err);
  DAW_PROJECT *reloaded =
      text
          ? daw_project_parse(text, NULL, 0, err, sizeof err, warn, sizeof warn)
          : NULL;
  char *again = reloaded ? summary(reloaded) : NULL;

  DAW_TEST_ASSERT(again && !strcmp(got, again),
                  "saved and read back: the same");
  free(again);
  free(text);
  daw_project_free(reloaded);
  free(want);
  free(got);
  daw_project_free(project);
}

/* into a song: one track's onto the selected MIDI track at a tick (a
 * Synth on it, it being empty), more tracks' new ones; undone */
static void test_into(void) {
  char err[256];
  char warn[1024];
  DAW_PROJECT *from = daw_smf_import("data/smf/song.mid", RATE, err, sizeof err,
                                     warn, sizeof warn);
  DAW_PROJECT *project = daw_project_new(RATE);
  DAW_TRACK *keys =
      project ? daw_track_add(project, "Keys", DAW_TRACK_MIDI, -1) : NULL;

  if (!from || !keys) {
    DAW_TEST_ASSERT(0, "made: %s", err);
    daw_project_free(project);
    daw_project_free(from);

    return;
  }

  project->length = 4 * DAW_PPQN;
  daw_tempo_map_set(&project->tempo, 0, daw_tempo_bpm(90000, RATE), 4);
  char *before = daw_project_text(project, NULL, err, sizeof err);
  DAW_HISTORY *history = daw_history_new(project, 10);
  daw_edit_begin(history, "Insert", 0);
  DAW_TRACK *first;
  int count =
      daw_ui_midi_into(history, project, from, keys, 4 * DAW_PPQN, &first);

  daw_edit_end(history);
  DAW_TEST_ASSERT(count == 2 && project->n_tracks == 3 &&
                      first == project->tracks[1] &&
                      !strcmp(project->tracks[1]->name, "Lead ♪") &&
                      project->tracks[2]->clips[0]->start == 4 * DAW_PPQN &&
                      project->tracks[2]->chain.n_devices == 1 &&
                      keys->n_clips == 0 && project->tempo.n == 1 &&
                      project->length >= 4 * DAW_PPQN + from->length,
                  "two tracks: new ones, their clips at bar 2, the song's "
                  "tempo kept, its length grown (%d)",
                  count);
  daw_history_undo(history);
  char *undone = daw_project_text(project, NULL, err, sizeof err);

  DAW_TEST_ASSERT(before && undone && !strcmp(before, undone),
                  "undone: the text to the byte");
  free(undone);
  /* one track's: onto Keys, a Synth put on it */
  daw_track_free(from->tracks[1]);
  from->n_tracks = 1;
  daw_edit_begin(history, "Insert", 0);
  count = daw_ui_midi_into(history, project, from, keys, 0, &first);
  daw_edit_end(history);
  DAW_TEST_ASSERT(count == 1 && first == keys && project->n_tracks == 1 &&
                      keys->n_clips == 1 && keys->clips[0]->n_notes == 6 &&
                      keys->chain.n_devices == 1,
                  "one track's: onto the selected, a Synth on it");
  daw_history_undo(history);
  undone = daw_project_text(project, NULL, err, sizeof err);
  DAW_TEST_ASSERT(before && undone && !strcmp(before, undone), "undone again");
  free(undone);
  free(before);
  daw_history_free(history);
  daw_project_free(project);
  daw_project_free(from);
}

/* an on as a track's last event: a tick long, inside its clip (the
 * fuzzer's: its clip ended on it, so it never played) */
static void test_last_on(void) {
  static const uint8_t t0[] = {0x00, 0x90, 60, 100, 0x60, 0x80, 60,   0,
                               0x00, 0x90, 62, 1,   0x00, 0xff, 0x2f, 0};
  const uint8_t *tr[] = {t0};
  size_t count = sizeof t0;
  static uint8_t bytes[256];
  const size_t len = file(bytes, 0, 96, tr, &count, 1);
  DAW_SMF smf;
  char err[256];
  const int ok = daw_smf_parse(bytes, len, &smf, err, sizeof err);
  DAW_PROJECT *project =
      ok ? daw_smf_project(&smf, RATE, err, sizeof err, NULL, 0) : NULL;
  const DAW_CLIP *clip = project ? project->tracks[0]->clips[0] : NULL;
  const DAW_NOTE *last = clip && clip->n_notes == 2 ? &clip->notes[1] : NULL;

  DAW_TEST_ASSERT(last && last->pitch == 62 && last->length == 1 &&
                      last->start + last->length <= clip->length,
                  "an on at the track's end: a tick long, inside its clip");
  daw_project_free(project);

  if (ok) {
    daw_smf_free(&smf);
  }
}

/* ticks past DAW_SMF_TICKS in DAW_PPQN, not the file's: a file at 96 a
 * quarter cut where ten times its ticks pass the most (the fuzzer's: a
 * project no file could hold) */
static void test_far(void) {
  static uint8_t t0[4 + 420 * 7 + 8];
  static uint8_t bytes[sizeof t0 + 64];
  size_t count = 0;

  t0[count++] = 0x00;
  t0[count++] = 0x90;
  t0[count++] = 60;
  t0[count++] = 100;

  for (int i = 0; i < 420; i++) {
    /* 2^28 - 1 file ticks each, a text */
    t0[count++] = 0xff;
    t0[count++] = 0xff;
    t0[count++] = 0xff;
    t0[count++] = 0x7f;
    t0[count++] = 0xff;
    t0[count++] = 0x01;
    t0[count++] = 0x00;
  }

  t0[count++] = 0x00;
  t0[count++] = 0x80;
  t0[count++] = 60;
  t0[count++] = 0;
  t0[count++] = 0x00;
  t0[count++] = 0xff;
  t0[count++] = 0x2f;
  t0[count++] = 0;
  const uint8_t *tr[] = {t0};
  const size_t len = file(bytes, 0, 96, tr, &count, 1);
  DAW_SMF smf;
  char err[256];
  const int ok = daw_smf_parse(bytes, len, &smf, err, sizeof err);
  int64_t last = 0;

  for (size_t i = 0; ok && i < smf.tracks[0].n; i++) {
    last = smf.tracks[0].ev[i].tick;
  }

  DAW_TEST_ASSERT(ok && smf.cut == 1 && last <= DAW_SMF_TICKS,
                  "past the most in DAW_PPQN: cut there (%lld)",
                  (long long)last);
  if (ok) {
    daw_smf_free(&smf);
  }
}

/* m7 e5b: a file with MPE's configuration -- an upper zone of three note
 * channels, their bend range 24 -- format 0: the zone's channels one
 * track, their bend, pressure (poly too) and CC 74 the notes' curves, the
 * master's controllers its lanes, the configuration none; a channel out
 * of the zone its own track, as ever */
static void test_mpe(void) {
  static uint8_t bytes[512];
  static const uint8_t tr[] = {
      0x00, 0xbf, 101,  0,    0x00, 0xbf, 100,  6,    0x00, 0xbf, 6,  3,
      0x00, 0xbe, 101,  0,    0x00, 0xbe, 100,  0,    0x00, 0xbe, 6,  24,
      0x00, 0x90, 48,   100,  0x00, 0xee, 0x00, 0x60, 0x00, 0x9e, 60, 100,
      0x00, 0x9d, 64,   100,  0x60, 0xad, 64,   64,   0x00, 0xbf, 7,  127,
      0x00, 0xee, 0x00, 0x40, 0x60, 0x8e, 60,   64,   0x00, 0x8d, 64, 64,
      0x00, 0x80, 48,   64,   0x00, 0xff, 0x2f, 0x00};
  const uint8_t *t[] = {tr};
  const size_t count[] = {sizeof tr};
  const size_t len = file(bytes, 0, 96, t, count, 1);
  char warn[512];
  DAW_PROJECT *project = project_of(bytes, len, warn, sizeof warn);

  if (!project) {
    return;
  }

  DAW_TEST_ASSERT(strstr(warn, "MPE (upper zone, 3 note channels)") &&
                      !strstr(warn, "poly"),
                  "the zone said, its poly pressure taken (%s)", warn);
  const DAW_CLIP *one =
      project->n_tracks == 2 ? project->tracks[0]->clips[0] : NULL;
  const DAW_CLIP *clip =
      project->n_tracks == 2 ? project->tracks[1]->clips[0] : NULL;

  DAW_TEST_ASSERT(
      one && clip && !strcmp(project->tracks[0]->name, "Channel 1") &&
          !strcmp(project->tracks[1]->name, "MPE") && one->n_notes == 1 &&
          !one->notes[0].ex && clip->n_notes == 2,
      "two tracks: channel 1's note, the zone's two");
  if (!clip || clip->n_notes != 2) {
    daw_project_free(project);
    return;
  }

  const DAW_NOTE *note = &clip->notes[0];
  const DAW_NOTE *this_note = &clip->notes[1];

  DAW_TEST_ASSERT(clip->n_ctls == 1 && clip->ctls[0].kind == DAW_EV_CC &&
                      clip->ctls[0].number == 7,
                  "the master's CC 7 a lane, the configuration none (%zu)",
                  clip->n_ctls);
  DAW_TEST_ASSERT(
      note->pitch == 60 &&
          daw_note_ex_value(clip, note, DAW_EXPR_PITCH, 0) == 12.0 &&
          daw_note_ex_value(clip, note, DAW_EXPR_PITCH, 959) == 12.0 &&
          daw_note_ex_value(clip, note, DAW_EXPR_PITCH, 960) == 0.0 &&
          !daw_note_ex_value(clip, note, DAW_EXPR_PRESSURE, 960),
      "60: the bend before its on its start, +12 of 24, back to "
      "0 a beat in");
  DAW_TEST_ASSERT(
      this_note->pitch == 64 &&
          !daw_note_ex_value(clip, this_note, DAW_EXPR_PRESSURE, 0) &&
          fabs(daw_note_ex_value(clip, this_note, DAW_EXPR_PRESSURE, 960) -
               64.0 / 127.0) < 1e-6 &&
          !daw_note_ex_value(clip, this_note, DAW_EXPR_PITCH, 960),
      "64: its poly pressure its curve; 60's bend not its");
  daw_project_free(project);
}

int main(void) {
  test_reader();
  test_build();
  test_golden();
  test_into();
  test_last_on();
  test_far();
  test_mpe();

  return daw_test_summary();
}
