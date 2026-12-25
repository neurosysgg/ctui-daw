#ifndef DAW_IMPORT_SMF_H
#define DAW_IMPORT_SMF_H

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

/* A Standard MIDI File (.mid; the MIDI update's m6): read into its tracks'
 * events (smf.c), then made a project of (smf_build.c).
 *
 * Read: the header (format 0, 1 or 2; ticks a quarter note, or SMPTE's
 * frames and ticks a frame), then every MTrk chunk -- other chunks
 * skipped, whatever the header's count says. A track's events are its
 * channel messages (running status kept, across metas too), its SysEx
 * (F0 .. F7 whole: one sent in packets, an F0 then F7s, joined; another
 * F7 escape skipped) and its metas, each at its tick in DAW_PPQN (the
 * file's rounded to the nearest; SMPTE's seconds as at 120 BPM). A track
 * cut short keeps what came before it, said in `cut`; bytes that make no
 * event (a data byte with no status, a real-time byte) are skipped and
 * counted. At most DAW_SMF_EVENTS events, ticks up to DAW_SMF_TICKS. */

#define DAW_SMF_MAX (64u << 20) /* a file's bytes at most */
#define DAW_SMF_TRACKS 1024
#define DAW_SMF_EVENTS (1u << 22)
#define DAW_SMF_TICKS ((int64_t)1 << 40)

enum {
  DAW_SMF_META_TEXT = 0x01,
  DAW_SMF_META_NAME = 0x03, /* a track's name */
  DAW_SMF_META_INSTRUMENT = 0x04,
  DAW_SMF_META_MARKER = 0x06,
  DAW_SMF_META_CHANNEL = 0x20, /* the channel prefix */
  DAW_SMF_META_END = 0x2f,
  DAW_SMF_META_TEMPO = 0x51, /* 3 bytes: microseconds a quarter note */
  DAW_SMF_META_METER = 0x58, /* numerator, log2 denominator, clocks, 32nds */
  DAW_SMF_META_KEY = 0x59,
};

typedef struct {
  int64_t tick;   /* DAW_PPQN from the start */
  uint8_t status; /* a channel message's (0x80 .. 0xEF), 0xF0 a SysEx,
                   * 0xFF a meta */
  uint8_t d1, d2; /* a channel message's data (one for 0xC0 / 0xD0); a
                   * meta's type in d1 */
  uint32_t len;   /* a SysEx's bytes (F0 .. F7) or a meta's data */
  size_t at;      /* ... in DAW_SMF's bytes */
} DAW_SMF_EVENT;

typedef struct {
  DAW_SMF_EVENT *ev;
  size_t n, cap;
} DAW_SMF_TRACK;

typedef struct {
  int format;        /* 0, 1 or 2 */
  int smpte;         /* timed in frames of a second */
  uint32_t division; /* ticks a quarter note; SMPTE: ticks a second */
  DAW_SMF_TRACK *tracks;
  size_t n_tracks, cap_tracks;
  uint8_t *bytes; /* the SysEx and metas' data */
  size_t n_bytes, cap_bytes;
  size_t skipped; /* bytes that made no event */
  size_t cut;     /* tracks cut short (the file's end, too many events) */
} DAW_SMF;

/* `byte_len` bytes as a MIDI file into out (freed with daw_smf_free, also on
 * failure); 0 with the reason in err (not one, out of memory) */
int daw_smf_parse(const uint8_t *bytes, size_t byte_len, DAW_SMF *out,
                  char *err, size_t errlen);
int daw_smf_read(const char *path, DAW_SMF *out, char *err, size_t errlen);
void daw_smf_free(DAW_SMF *smf);
/* whether path is named as one: .mid, .midi, .smf, .kar */
int daw_smf_is(const char *path);

/* --- smf_build.c: the file as a project ---------------------------------
 * The tempo map (its tempos exact: frames a tick = rate * us / 10^6 /
 * DAW_PPQN; meters; SMPTE's 120 BPM), markers, and a MIDI track with the
 * built-in Synth for each of the file's tracks that play something --
 * format 0's split by channel; format 1's and 2's each one, its channels
 * merged (said) -- named by the track's name, else its instrument's, else
 * "Track N" ("Channel N"). Each has one clip, from 0 to the bar after its
 * last event: its notes (an off ending the earliest on of its pitch and
 * channel; the sustain pedal held into them, as recording does; one left
 * on ended at its track's end), its controllers as held lanes (CCs but
 * the pedal, bend, channel pressure, programs) and its SysEx. Poly
 * pressure isn't taken (said). MPE (m7 e5b): a file with a configuration
 * message (RPN 6 on channel 1 or 16) read as that zone -- its note
 * channels' bend (over an RPN 0's range there, else 48), pressure (poly
 * too) and CC 74 the curves of the notes sounding on them, from the
 * channel's values at each on; the configuration no lane; format 0's zone
 * one track ("MPE"). Warnings a line each into warn, if given. */
DAW_PROJECT *daw_smf_project(const DAW_SMF *smf, uint32_t rate, char *err,
                             size_t errlen, char *warn, size_t warnlen);
DAW_PROJECT *daw_smf_import(const char *path, uint32_t rate, char *err,
                            size_t errlen, char *warn, size_t warnlen);

/* --- smf_write.c: a project's MIDI as a file (m6b) -----------------------
 * Format 1 at DAW_PPQN ticks a quarter note: a conductor track (the
 * tempo map -- a ramp's steps each a tempo --, meters, markers) and a
 * track for each MIDI track with something in the range, named as it is:
 * its clips' notes (an off before an on at one tick, controllers before
 * both), their controller lanes as the score plays them (a value at each
 * point and on its grid where a segment moves; the value at the range's
 * or clip's start), their SysEx, and its automation where a learned CC
 * drives the parameter (that CC, on the learned channel, over the learn's
 * range). On the track's channel: its first MIDI Out's or External
 * Instrument's, else its MIDI input's when it has one, else 1. Muted
 * clips are left out, the tracks' mute and solo not looked at, MIDI
 * effects not applied; a note is written when it starts in the range,
 * ended at its clip's end, the range's and the song's. A track whose notes
 * have curves is MPE's lower zone instead (m7 e5b): its configuration (15
 * note channels, bend 48) at the start, its controllers on channel 1,
 * each note on a channel of 2-16 of its own (the one free longest, else
 * the one ending first) with its curves as that channel's bend, pressure
 * and CC 74, the values it starts with between the offs and the ons at its
 * tick. What's left out (and the MPE tracks) is said a line each in warn,
 * if given. */
typedef struct {
  int64_t from, to;     /* the song's ticks; to <= from: [0, its length) */
  const DAW_CLIP *clip; /* this clip alone (from its start to its end, on
                         * its track's channel): no markers, no automation */
} DAW_SMF_OUT;

/* the file's bytes (malloc'd) in *out, *count; 0 with the reason in err (out
 * of memory, nothing to write) */
int daw_smf_write(const DAW_PROJECT *project, const DAW_SMF_OUT *smf_out,
                  uint8_t **out, size_t *count, char *err, size_t errlen,
                  char *warn, size_t warnlen);
/* the same written whole to path (path.tmp renamed over it) */
int daw_smf_export(const DAW_PROJECT *project, const DAW_SMF_OUT *smf_out,
                   const char *path, char *err, size_t errlen, char *warn,
                   size_t warnlen);

#endif
