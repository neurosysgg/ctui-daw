#ifndef DAW_FREEZE_H
#define DAW_FREEZE_H

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

/* Freezing a track (d9e, Ableton's), bouncing one or a group (d9f): what
 * its devices give -- before its fader and pan, heard or not (mute,
 * solo), its sends left out -- rendered offline from the song's first
 * frame into a 32-bit float WAV at the project's rate, the whole song
 * with its sidechains and latencies as an export renders it, then its
 * tail: the project's freeze_tail_ms of it,
 * or (0, auto) until it's silent (-100 dBFS for 100 ms) or as long as its
 * devices say they ring on (a group's longest track's on top of its own),
 * whichever's first -- a minute at most. A group's is its tracks summed
 * through their faders and its devices, before its own fader.
 *
 * Done in steps (daw_freeze_step), so a screen can show its progress and
 * stay responsive, and cancel it (closed unfinished: the file removed). */

typedef struct DAW_FREEZE DAW_FREEZE;

/* the most an auto tail renders (ms) */
#define DAW_FREEZE_TAIL_MAX 60000

/* track i of p rendered into the file at path (made); NULL and the
 * reason in err. host: stream.h's (streamed samples, plugins), NULL
 * none. p is read until daw_freeze_close: not to be changed meanwhile. */
struct DAW_HOST;
DAW_FREEZE *daw_freeze_open(const DAW_PROJECT *project, size_t i,
                            const char *path, const struct DAW_HOST *host,
                            char *err, size_t errlen);
/* up to frames more rendered: 1 there's more, 0 done (the file
 * complete), -1 failed (the reason in err) */
int daw_freeze_step(DAW_FREEZE *freeze, size_t frames, char *err,
                    size_t errlen);
/* how far along, 0..1 (an auto tail's end counted as its longest) */
double daw_freeze_progress(const DAW_FREEZE *freeze);
/* the frames the track plays from the file (done: the song's and its
 * tail's), and the tail's of them */
int64_t daw_freeze_frames(const DAW_FREEZE *freeze);
int64_t daw_freeze_tail(const DAW_FREEZE *freeze);
/* closed: a finished freeze's file kept, an unfinished one's removed */
void daw_freeze_close(DAW_FREEZE *freeze);

#endif
