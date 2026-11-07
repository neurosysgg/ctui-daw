#ifndef DAW_IMPORT_UTRK_H
#define DAW_IMPORT_UTRK_H

#include <stddef.h>

#include "engine/model.h"

/* utracker's projects (.utrk, its song.c's text format) as a
 * project: a MIDI track per lane with a utrk.voice (its oscillator or
 * its sample, a path relative to the file's folder unless absolute) and
 * the lane's effects as devices, its gain as the track's volume; the
 * order's patterns as one clip per lane; the tempo kept as utracker's
 * own Q16 frames per tick, so every note lands on the frame
 * tracker_core fires it on and a render is the same, to the bit, as
 * `tracker_core SONG --export` (at 48 kHz, which utracker's mixer runs at).
 *
 * Not taken: automation (warned about; d5 brings automation lanes). A
 * lane's sample that doesn't load leaves the lane silent, as in
 * utracker. Warnings go to warn (a line each), if given. */

DAW_PROJECT *daw_utrk_import(const char *path, char *err, size_t errlen,
                             char *warn, size_t warnlen);

/* the same from the file's text; dir is where relative samples are */
DAW_PROJECT *daw_utrk_import_text(const char *text, const char *dir, char *err,
                                  size_t errlen, char *warn, size_t warnlen);

#endif
