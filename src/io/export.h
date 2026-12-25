#ifndef DAW_EXPORT_H
#define DAW_EXPORT_H

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

/* Export (d5d, Ableton's): the song or a range of it rendered offline
 * into a WAV or FLAC file -- 16 or 24 bits (TPDF dither if asked) or 32
 * float, at the project's rate or another (c-µdsp's sinc) -- normalized
 * to a peak or a loudness (EBU R128) if asked; with stems, every track,
 * group and return a file of its own beside it, all from the same start
 * (each as its group or the master gets it, after its fader; a track's
 * sends are its returns'). Normalizing measures first: the song is
 * rendered twice (the same bits both times), each file its own gain.
 *
 * Done in steps (daw_export_step), so a screen can show its progress
 * and stay responsive; the CLI loops. */

typedef enum {
  DAW_EXPORT_WAV,
  DAW_EXPORT_FLAC,
} DAW_EXPORT_FILE;

typedef enum {
  DAW_NORM_OFF,
  DAW_NORM_PEAK, /* the loudest sample at target dBFS */
  DAW_NORM_LUFS, /* integrated loudness at target LUFS, never past 0 dBFS */
} DAW_EXPORT_NORM;

typedef struct {
  int64_t from, to; /* ticks; to <= from: the song, to its end and the tail */
  uint32_t tail_ms; /* the song's only: after its end (a delay's repeats) */
  DAW_EXPORT_FILE file;
  int bits;      /* 16, 24, 32 (float: WAV only) */
  uint32_t rate; /* 0: the project's */
  int dither;    /* TPDF, at 16 and 24 bits */
  DAW_EXPORT_NORM norm;
  float target; /* dBFS, LUFS */
  int stems;
  char path[4096]; /* the master's; the stems' "<it, no extension> <N> <the
                    * track's name>.<ext>" */
} DAW_EXPORT_SET;

/* a song's defaults: the whole of it, 1 s of tail, WAV, 24 bits, its
 * rate, dither on, no normalizing, no stems, path as given */
void daw_export_defaults(DAW_EXPORT_SET *set, const char *path);

typedef struct DAW_EXPORT DAW_EXPORT;

/* the render set up and the files made (none yet for a measuring pass);
 * NULL and the reason in err. host: stream.h's (streamed samples), NULL
 * none. p is read until daw_export_close: not to be changed meanwhile. */
struct DAW_HOST;
/* how many of the files set would write are there already, the first's path
 * in found: a screen asks before replacing them */
int daw_export_taken(const DAW_PROJECT *project, const DAW_EXPORT_SET *set,
                     char *found, size_t cap);
DAW_EXPORT *daw_export_open(const DAW_PROJECT *project,
                            const DAW_EXPORT_SET *set,
                            const struct DAW_HOST *host, char *err,
                            size_t errlen);
/* up to frames more rendered: 1 there's more, 0 done (the files
 * complete), -1 failed (the reason in err) */
int daw_export_step(DAW_EXPORT *export, size_t frames, char *err,
                    size_t errlen);
/* how far along, 0..1 (both passes) */
double daw_export_progress(const DAW_EXPORT *export);
/* the files written: how many, the n-th's path */
size_t daw_export_count(const DAW_EXPORT *export);
const char *daw_export_file(const DAW_EXPORT *export, size_t idx);
/* the gain (dB) normalizing gave file `idx`, and whether it was held back to
 * keep it under 0 dBFS */
float daw_export_gain(const DAW_EXPORT *export, size_t idx, int *capped);
/* the tracks sending to hardware (a MIDI Out with a port: m4a; an
 * External Instrument with a port or an input: m4c), whose
 * hardware an offline render can't play -- how many, their names ", "-
 * joined into buf; what they play rendered silent, the rest of them as
 * ever */
size_t daw_export_hardware(const DAW_PROJECT *project, char *buf, size_t cap);
/* track i does (its own chain, or a track in it when it's a group): what
 * a freeze or a bounce of it can't render */
int daw_export_track_hardware(const DAW_PROJECT *project, size_t i);
/* closed: a finished export's files kept, an unfinished one's removed */
void daw_export_close(DAW_EXPORT *export);

#endif
