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

/* n bytes as a MIDI file into out (freed with daw_smf_free, also on
 * failure); 0 with the reason in err (not one, out of memory) */
int daw_smf_parse(const uint8_t *b, size_t n, DAW_SMF *out, char *err,
                  size_t errlen);
int daw_smf_read(const char *path, DAW_SMF *out, char *err, size_t errlen);
void daw_smf_free(DAW_SMF *s);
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
 * pressure isn't taken (said). Warnings a line each into warn, if given. */
DAW_PROJECT *daw_smf_project(const DAW_SMF *s, uint32_t rate, char *err,
                             size_t errlen, char *warn, size_t warnlen);
DAW_PROJECT *daw_smf_import(const char *path, uint32_t rate, char *err,
                            size_t errlen, char *warn, size_t warnlen);

#endif
