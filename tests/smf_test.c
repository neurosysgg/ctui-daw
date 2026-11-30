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

/* a file: the header, then tracks of n bytes each */
static size_t file(uint8_t *out, int format, uint16_t division,
                   const uint8_t *const *tracks, const size_t *n, int ntr) {
  static const uint8_t h[] = {'M', 'T', 'h', 'd', 0, 0, 0, 6};
  size_t k = 0;
  memcpy(out, h, sizeof h);
  k += sizeof h;
  const uint8_t w[] = {0,
                       (uint8_t)format,
                       0,
                       (uint8_t)ntr,
                       (uint8_t)(division >> 8),
                       (uint8_t)division};
  memcpy(out + k, w, sizeof w);
  k += sizeof w;
  for (int t = 0; t < ntr; t++) {
    memcpy(out + k, "MTrk", 4);
    out[k + 4] = (uint8_t)(n[t] >> 24);
    out[k + 5] = (uint8_t)(n[t] >> 16);
    out[k + 6] = (uint8_t)(n[t] >> 8);
    out[k + 7] = (uint8_t)n[t];
    memcpy(out + k + 8, tracks[t], n[t]);
    k += 8 + n[t];
  }
  return k;
}

static void test_reader(void) {
  DAW_SMF s;
  char err[256];
  static uint8_t b[4096];
  DAW_TEST_ASSERT(!daw_smf_parse((const uint8_t *)"RIFF0000WAVEfmt ", 16, &s,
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
  size_t n = sizeof t0;
  size_t len = file(b, 0, 96, tr, &n, 1);
  int ok = daw_smf_parse(b, len, &s, err, sizeof err);
  const DAW_SMF_TRACK *t = ok ? &s.tracks[0] : NULL;
  DAW_TEST_ASSERT(ok && s.n_tracks == 1 && t->n == 6 &&
                      t->ev[0].status == 0x90 && t->ev[0].d2 == 100 &&
                      t->ev[1].status == 0xff && t->ev[2].status == 0x90 &&
                      t->ev[2].d2 == 0 && t->ev[2].tick == 960,
                  "running status across a meta, the file's 96 a beat as "
                  "960 (%zu events)",
                  t ? t->n : 0);
  static const uint8_t want[] = {0xf0, 0x41, 0x10, 0x42, 0x12, 0xf7};
  DAW_TEST_ASSERT(t && t->n == 6 && t->ev[3].status == 0xf0 &&
                      t->ev[3].len == sizeof want &&
                      !memcmp(s.bytes + t->ev[3].at, want, sizeof want) &&
                      t->ev[4].status == 0xc3 && t->ev[4].d1 == 9 &&
                      s.skipped == 2 && !s.cut,
                  "a SysEx in two packets joined; the escape and the stray "
                  "byte skipped (%zu)",
                  s.skipped);
  daw_smf_free(&s);
  /* cut short: its length past the file */
  len = file(b, 0, 96, tr, &n, 1);
  ok = daw_smf_parse(b, len - 12, &s, err, sizeof err);
  DAW_TEST_ASSERT(ok && s.cut == 1 && s.tracks[0].n >= 2,
                  "cut short: what came before kept, said once");
  daw_smf_free(&s);
  /* rounded: division 1000, a tick at 1 is 0.96 of ours */
  static const uint8_t t1[] = {0x01, 0x90, 60, 1, 0x83, 0x73, 0x80, 60, 0};
  tr[0] = t1;
  n = sizeof t1;
  len = file(b, 1, 1000, tr, &n, 1);
  ok = daw_smf_parse(b, len, &s, err, sizeof err);
  DAW_TEST_ASSERT(ok && s.tracks[0].n == 2 && s.tracks[0].ev[0].tick == 1 &&
                      s.tracks[0].ev[1].tick == 480,
                  "ticks rounded to ours: 1 -> 1, 500 -> 480");
  daw_smf_free(&s);
  /* SMPTE: 25 fps of 40 ticks, a second is two beats at 120 */
  static const uint8_t t2[] = {0x00, 0x90, 60, 100, 0x87, 0x68, 0x80, 60, 0};
  tr[0] = t2;
  n = sizeof t2;
  len = file(b, 0, (uint16_t)(0xe7 << 8 | 40), tr, &n, 1);
  ok = daw_smf_parse(b, len, &s, err, sizeof err);
  DAW_TEST_ASSERT(ok && s.smpte && s.tracks[0].ev[1].tick == 2 * DAW_PPQN,
                  "SMPTE: a second (1000 ticks) two beats");
  daw_smf_free(&s);
  b[9] = 3; /* format 3 */
  DAW_TEST_ASSERT(!daw_smf_parse(b, len, &s, err, sizeof err),
                  "a format it can't read: refused (%s)", err);
}

/* the file read and made a project of */
static DAW_PROJECT *project_of(const uint8_t *b, size_t n, char *warn,
                               size_t wl) {
  DAW_SMF s;
  char err[256];
  if (!daw_smf_parse(b, n, &s, err, sizeof err)) {
    DAW_TEST_ASSERT(0, "read: %s", err);
    return NULL;
  }
  DAW_PROJECT *p = daw_smf_project(&s, RATE, err, sizeof err, warn, wl);
  daw_smf_free(&s);
  DAW_TEST_ASSERT(p != NULL, "made: %s", p ? "" : err);
  return p;
}

static void test_build(void) {
  static uint8_t b[4096];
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
  const size_t n[] = {sizeof cond, sizeof two};
  char warn[1024];
  size_t len = file(b, 1, 96, tr, n, 2);
  DAW_PROJECT *p = project_of(b, len, warn, sizeof warn);
  if (!p) {
    return;
  }
  const DAW_TEMPO_SEG *g = &p->tempo.segs[0];
  DAW_TEST_ASSERT(p->tempo.n == 1 && g->rate.num * 1 == 30 * g->rate.den &&
                      g->beats_per_bar == 3 && p->n_markers == 1 &&
                      !strcmp(p->markers[0].name, "AB"),
                  "0.6 s a beat at 48 kHz: 30 frames a tick exactly; 3/4; "
                  "the marker");
  DAW_TEST_ASSERT(
      p->n_tracks == 1 && !strcmp(p->tracks[0]->name, "Pno") &&
          p->tracks[0]->chain.n_devices == 1 &&
          !strcmp(p->tracks[0]->chain.devices[0]->type->id, "daw.synth") &&
          strstr(warn, "channels played as one"),
      "format 1: the conductor no track, the other its name and "
      "a Synth, its two channels one (said)");
  const DAW_CLIP *c = p->tracks[0]->clips[0];
  DAW_TEST_ASSERT(c->n_notes == 3 && c->notes[0].pitch == 50 &&
                      c->notes[1].pitch == 60 && c->notes[1].length == 960 &&
                      c->notes[2].start == 160 && c->notes[2].length == 1280,
                  "first on, first off: the first 60 a beat, the second to "
                  "a beat and a half");
  size_t f;
  DAW_TEST_ASSERT(daw_clip_ctl_lane(c, DAW_EV_CC, 74, &f) == 1 &&
                      c->ctls[f].value == 1.0f &&
                      c->ctls[f].shape == DAW_AUTO_HOLD &&
                      daw_clip_ctl_lane(c, DAW_EV_BEND, 0, &f) == 1 &&
                      c->ctls[f].value > 0.5f && c->ctls[f].value < 0.5001f,
                  "CC 74 and the bend at rest, held lanes");
  DAW_TEST_ASSERT(c->start == 0 && c->length == 3 * DAW_PPQN &&
                      p->length == c->length,
                  "the clip: a bar of 3/4 (its last event inside it)");
  daw_project_free(p);

  /* format 0: split by channel; the pedal; all notes off; poly pressure */
  static const uint8_t f0[] = {
      0x00, 0xb0, 64, 127, 0x00, 0x90, 40,   100, /* pedal down, 40 */
      0x10, 0x80, 40, 0,                          /* released: held */
      0x10, 0x90, 40, 90,                         /* struck again: ends it */
      0x10, 0x80, 40, 0,   0x20, 0xb0, 64,   0,   /* pedal up: ends it */
      0x00, 0x99, 36, 100, 0x10, 0xb9, 123,  0,   /* ch 10, all off */
      0x00, 0xa9, 36, 20,  0x00, 0xff, 0x2f, 0};
  tr[0] = f0;
  len = file(b, 0, 96, tr, &(size_t){sizeof f0}, 1);
  p = project_of(b, len, warn, sizeof warn);
  if (!p) {
    return;
  }
  const DAW_CLIP *a = p->n_tracks == 2 ? p->tracks[0]->clips[0] : NULL;
  const DAW_CLIP *d = p->n_tracks == 2 ? p->tracks[1]->clips[0] : NULL;
  DAW_TEST_ASSERT(a && d && !strcmp(p->tracks[0]->name, "Channel 1") &&
                      !strcmp(p->tracks[1]->name, "Channel 10"),
                  "format 0: a track a channel");
  DAW_TEST_ASSERT(a && a->n_notes == 2 && a->notes[0].length == 320 &&
                      a->notes[1].start == 320 && a->notes[1].length == 480 &&
                      daw_clip_ctl_lane(a, DAW_EV_CC, 64, &f) == 0,
                  "the pedal held into the notes, struck again ending one, "
                  "no CC 64 lane");
  DAW_TEST_ASSERT(d && d->n_notes == 1 && d->notes[0].length == 160 &&
                      strstr(warn, "1 poly pressure"),
                  "all notes off ends ch 10's; poly pressure left out (said)");
  daw_project_free(p);
}

/* the summary the golden holds: the tempo map, the markers, each track's
 * name, devices, clip, notes, lanes and SysEx */
static char *summary(const DAW_PROJECT *p) {
  size_t cap = 1 << 16, k = 0;
  char *o = malloc(cap);
#define PUT(...) k += (size_t)snprintf(o + k, cap - k, __VA_ARGS__)
  PUT("length %lld\n", (long long)p->length);
  for (size_t i = 0; i < p->tempo.n; i++) {
    const DAW_TEMPO_SEG *g = &p->tempo.segs[i];
    PUT("tempo %lld %llu/%llu %u/%u\n", (long long)g->tick,
        (unsigned long long)g->rate.num, (unsigned long long)g->rate.den,
        g->beats_per_bar, g->beat_unit);
  }
  for (size_t i = 0; i < p->n_markers; i++) {
    PUT("marker %lld %s\n", (long long)p->markers[i].tick, p->markers[i].name);
  }
  for (size_t t = 0; t < p->n_tracks; t++) {
    const DAW_TRACK *tr = p->tracks[t];
    PUT("track %s:", tr->name);
    for (size_t i = 0; i < tr->chain.n_devices; i++) {
      PUT(" %s", tr->chain.devices[i]->type->id);
    }
    PUT("\n");
    for (size_t ci = 0; ci < tr->n_clips; ci++) {
      const DAW_CLIP *c = tr->clips[ci];
      PUT(" clip %lld %lld\n", (long long)c->start, (long long)c->length);
      for (size_t i = 0; i < c->n_notes; i++) {
        PUT("  note %lld %lld %u %.4f\n", (long long)c->notes[i].start,
            (long long)c->notes[i].length, c->notes[i].pitch,
            (double)c->notes[i].velocity);
      }
      for (size_t i = 0; i < c->n_ctls; i++) {
        PUT("  ctl %s %u %lld %.4f\n", daw_clip_ctl_kind_id(c->ctls[i].kind),
            c->ctls[i].number, (long long)c->ctls[i].tick,
            (double)c->ctls[i].value);
      }
      for (size_t i = 0; i < c->n_sysex; i++) {
        PUT("  sysex %lld", (long long)c->sysex[i].tick);
        for (uint32_t j = 0; j < c->sysex[i].len; j++) {
          PUT(" %02X", daw_clip_sysex_bytes(c, i)[j]);
        }
        PUT("\n");
      }
    }
  }
#undef PUT
  return o;
}

static void test_golden(void) {
  char err[256], warn[1024];
  DAW_PROJECT *p = daw_smf_import("data/smf/song.mid", RATE, err, sizeof err,
                                  warn, sizeof warn);
  if (!p) {
    DAW_TEST_ASSERT(0, "song.mid: %s", err);
    return;
  }
  char *got = summary(p);
  size_t n = 0;
  char *want = daw_file_bytes("data/smf/song.txt", 1 << 20, &n, "the golden",
                              err, sizeof err);
  const int same = want && !strcmp(got, want);
  if (!same) {
    FILE *f = fopen("../build/test-out/smf_song.txt", "w");
    if (f) {
      fputs(got, f);
      fclose(f);
    }
  }
  DAW_TEST_ASSERT(same, "song.mid as its golden says (got: "
                        "build/test-out/smf_song.txt)");
  DAW_TEST_ASSERT(!strcmp(warn, "1 poly pressure event left out\n"),
                  "its one warning (%s)", warn);
  /* the project's own file: the same after a round trip */
  char *text = daw_project_text(p, NULL, err, sizeof err);
  DAW_PROJECT *q = text ? daw_project_parse(text, NULL, 0, err, sizeof err,
                                            warn, sizeof warn)
                        : NULL;
  char *again = q ? summary(q) : NULL;
  DAW_TEST_ASSERT(again && !strcmp(got, again),
                  "saved and read back: the same");
  free(again);
  free(text);
  daw_project_free(q);
  free(want);
  free(got);
  daw_project_free(p);
}

/* into a song: one track's onto the selected MIDI track at a tick (a
 * Synth on it, it being empty), more tracks' new ones; undone */
static void test_into(void) {
  char err[256], warn[1024];
  DAW_PROJECT *from = daw_smf_import("data/smf/song.mid", RATE, err, sizeof err,
                                     warn, sizeof warn);
  DAW_PROJECT *p = daw_project_new(RATE);
  DAW_TRACK *keys = p ? daw_track_add(p, "Keys", DAW_TRACK_MIDI, -1) : NULL;
  if (!from || !keys) {
    DAW_TEST_ASSERT(0, "made: %s", err);
    daw_project_free(p);
    daw_project_free(from);
    return;
  }
  p->length = 4 * DAW_PPQN;
  daw_tempo_map_set(&p->tempo, 0, daw_tempo_bpm(90000, RATE), 4);
  char *before = daw_project_text(p, NULL, err, sizeof err);
  DAW_HISTORY *h = daw_history_new(p, 10);
  daw_edit_begin(h, "Insert", 0);
  DAW_TRACK *first;
  int n = daw_ui_midi_into(h, p, from, keys, 4 * DAW_PPQN, &first);
  daw_edit_end(h);
  DAW_TEST_ASSERT(n == 2 && p->n_tracks == 3 && first == p->tracks[1] &&
                      !strcmp(p->tracks[1]->name, "Lead ♪") &&
                      p->tracks[2]->clips[0]->start == 4 * DAW_PPQN &&
                      p->tracks[2]->chain.n_devices == 1 &&
                      keys->n_clips == 0 && p->tempo.n == 1 &&
                      p->length >= 4 * DAW_PPQN + from->length,
                  "two tracks: new ones, their clips at bar 2, the song's "
                  "tempo kept, its length grown (%d)",
                  n);
  daw_history_undo(h);
  char *undone = daw_project_text(p, NULL, err, sizeof err);
  DAW_TEST_ASSERT(before && undone && !strcmp(before, undone),
                  "undone: the text to the byte");
  free(undone);
  /* one track's: onto Keys, a Synth put on it */
  daw_track_free(from->tracks[1]);
  from->n_tracks = 1;
  daw_edit_begin(h, "Insert", 0);
  n = daw_ui_midi_into(h, p, from, keys, 0, &first);
  daw_edit_end(h);
  DAW_TEST_ASSERT(n == 1 && first == keys && p->n_tracks == 1 &&
                      keys->n_clips == 1 && keys->clips[0]->n_notes == 6 &&
                      keys->chain.n_devices == 1,
                  "one track's: onto the selected, a Synth on it");
  daw_history_undo(h);
  undone = daw_project_text(p, NULL, err, sizeof err);
  DAW_TEST_ASSERT(before && undone && !strcmp(before, undone), "undone again");
  free(undone);
  free(before);
  daw_history_free(h);
  daw_project_free(p);
  daw_project_free(from);
}

/* an on as a track's last event: a tick long, inside its clip (the
 * fuzzer's: its clip ended on it, so it never played) */
static void test_last_on(void) {
  static const uint8_t t0[] = {0x00, 0x90, 60, 100, 0x60, 0x80, 60,   0,
                               0x00, 0x90, 62, 1,   0x00, 0xff, 0x2f, 0};
  const uint8_t *tr[] = {t0};
  size_t n = sizeof t0;
  static uint8_t b[256];
  const size_t len = file(b, 0, 96, tr, &n, 1);
  DAW_SMF s;
  char err[256];
  const int ok = daw_smf_parse(b, len, &s, err, sizeof err);
  DAW_PROJECT *p =
      ok ? daw_smf_project(&s, RATE, err, sizeof err, NULL, 0) : NULL;
  const DAW_CLIP *c = p ? p->tracks[0]->clips[0] : NULL;
  const DAW_NOTE *last = c && c->n_notes == 2 ? &c->notes[1] : NULL;
  DAW_TEST_ASSERT(last && last->pitch == 62 && last->length == 1 &&
                      last->start + last->length <= c->length,
                  "an on at the track's end: a tick long, inside its clip");
  daw_project_free(p);
  if (ok) {
    daw_smf_free(&s);
  }
}

/* ticks past DAW_SMF_TICKS in DAW_PPQN, not the file's: a file at 96 a
 * quarter cut where ten times its ticks pass the most (the fuzzer's: a
 * project no file could hold) */
static void test_far(void) {
  static uint8_t t0[4 + 420 * 7 + 8], b[sizeof t0 + 64];
  size_t k = 0;
  t0[k++] = 0x00, t0[k++] = 0x90, t0[k++] = 60, t0[k++] = 100;
  for (int i = 0; i < 420; i++) { /* 2^28 - 1 file ticks each, a text */
    t0[k++] = 0xff, t0[k++] = 0xff, t0[k++] = 0xff, t0[k++] = 0x7f;
    t0[k++] = 0xff, t0[k++] = 0x01, t0[k++] = 0x00;
  }
  t0[k++] = 0x00, t0[k++] = 0x80, t0[k++] = 60, t0[k++] = 0;
  t0[k++] = 0x00, t0[k++] = 0xff, t0[k++] = 0x2f, t0[k++] = 0;
  const uint8_t *tr[] = {t0};
  const size_t len = file(b, 0, 96, tr, &k, 1);
  DAW_SMF s;
  char err[256];
  const int ok = daw_smf_parse(b, len, &s, err, sizeof err);
  int64_t last = 0;
  for (size_t i = 0; ok && i < s.tracks[0].n; i++) {
    last = s.tracks[0].ev[i].tick;
  }
  DAW_TEST_ASSERT(ok && s.cut == 1 && last <= DAW_SMF_TICKS,
                  "past the most in DAW_PPQN: cut there (%lld)",
                  (long long)last);
  if (ok) {
    daw_smf_free(&s);
  }
}

/* m7 e5b: a file with MPE's configuration -- an upper zone of three note
 * channels, their bend range 24 -- format 0: the zone's channels one
 * track, their bend, pressure (poly too) and CC 74 the notes' curves, the
 * master's controllers its lanes, the configuration none; a channel out
 * of the zone its own track, as ever */
static void test_mpe(void) {
  static uint8_t b[512];
  static const uint8_t tr[] = {
      0x00, 0xbf, 101,  0,    0x00, 0xbf, 100,  6,    0x00, 0xbf, 6,  3,
      0x00, 0xbe, 101,  0,    0x00, 0xbe, 100,  0,    0x00, 0xbe, 6,  24,
      0x00, 0x90, 48,   100,  0x00, 0xee, 0x00, 0x60, 0x00, 0x9e, 60, 100,
      0x00, 0x9d, 64,   100,  0x60, 0xad, 64,   64,   0x00, 0xbf, 7,  127,
      0x00, 0xee, 0x00, 0x40, 0x60, 0x8e, 60,   64,   0x00, 0x8d, 64, 64,
      0x00, 0x80, 48,   64,   0x00, 0xff, 0x2f, 0x00};
  const uint8_t *t[] = {tr};
  const size_t n[] = {sizeof tr};
  const size_t len = file(b, 0, 96, t, n, 1);
  char warn[512];
  DAW_PROJECT *p = project_of(b, len, warn, sizeof warn);
  if (!p) {
    return;
  }
  DAW_TEST_ASSERT(strstr(warn, "MPE (upper zone, 3 note channels)") &&
                      !strstr(warn, "poly"),
                  "the zone said, its poly pressure taken (%s)", warn);
  const DAW_CLIP *one = p->n_tracks == 2 ? p->tracks[0]->clips[0] : NULL;
  const DAW_CLIP *z = p->n_tracks == 2 ? p->tracks[1]->clips[0] : NULL;
  DAW_TEST_ASSERT(one && z && !strcmp(p->tracks[0]->name, "Channel 1") &&
                      !strcmp(p->tracks[1]->name, "MPE") && one->n_notes == 1 &&
                      !one->notes[0].ex && z->n_notes == 2,
                  "two tracks: channel 1's note, the zone's two");
  if (!z || z->n_notes != 2) {
    daw_project_free(p);
    return;
  }
  const DAW_NOTE *a = &z->notes[0], *e = &z->notes[1];
  DAW_TEST_ASSERT(
      z->n_ctls == 1 && z->ctls[0].kind == DAW_EV_CC && z->ctls[0].number == 7,
      "the master's CC 7 a lane, the configuration none (%zu)", z->n_ctls);
  DAW_TEST_ASSERT(a->pitch == 60 &&
                      daw_note_ex_value(z, a, DAW_EXPR_PITCH, 0) == 12.0 &&
                      daw_note_ex_value(z, a, DAW_EXPR_PITCH, 959) == 12.0 &&
                      daw_note_ex_value(z, a, DAW_EXPR_PITCH, 960) == 0.0 &&
                      !daw_note_ex_value(z, a, DAW_EXPR_PRESSURE, 960),
                  "60: the bend before its on its start, +12 of 24, back to "
                  "0 a beat in");
  DAW_TEST_ASSERT(e->pitch == 64 &&
                      !daw_note_ex_value(z, e, DAW_EXPR_PRESSURE, 0) &&
                      fabs(daw_note_ex_value(z, e, DAW_EXPR_PRESSURE, 960) -
                           64.0 / 127.0) < 1e-6 &&
                      !daw_note_ex_value(z, e, DAW_EXPR_PITCH, 960),
                  "64: its poly pressure its curve; 60's bend not its");
  daw_project_free(p);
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
