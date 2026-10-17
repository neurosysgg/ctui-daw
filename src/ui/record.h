#ifndef DAW_UI_RECORD_H
#define DAW_UI_RECORD_H

#include <stddef.h>
#include <stdint.h>

#include "engine/capture.h"
#include "engine/edit.h"
#include "engine/model.h"

/* Recording on the screen (d4b): a take's capture made from the armed
 * tracks, its files named, and the finished take put on the timeline --
 * the screen's logic, no ctui and no driver (the suites test it
 * headless). The screen hands the latencies in (io/driver.h's
 * DAW_DRIVER_INFO) and the recorder the files (io/recorder.h). */

/* a capture with a lane for each armed audio track with an input patched
 * (its slots, mono or stereo as its input; its latency latency[] by
 * its first slot -- out + in + the manual offset: the input slots are
 * as many as the lanes) and tail frames after the stop; *armed how many there
 * were (past DAW_CAPTURE_LANES: those first). NULL when there's none, or out of
 * memory. */
DAW_CAPTURE *daw_ui_capture(const DAW_PROJECT *p,
                            const int64_t latency[DAW_CAPTURE_LANES],
                            uint32_t tail, uint32_t *armed);

/* a take's file for track `name` in dir: "dir/NAME N.wav", N the first
 * from 1 that isn't there ('/' in the name as '-'); 0 if it doesn't
 * fit */
int daw_ui_take_path(const char *dir, const char *name, char *buf, size_t cap);

/* a finished take's segments (capture.h's, a lane's) as clips of sample
 * s on t, a later one replacing an earlier where they overlap; with
 * punch (ticks [a, b), NULL: none) only what falls inside it; span (NULL
 * or not) widened to the ticks they cover. Inside a command. How many
 * clips, -1 out of memory. */
int daw_ui_take_place(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                      const DAW_SAMPLE *s, const DAW_CAPTURE_SEGMENT *seg,
                      size_t n, const int64_t *punch, int64_t span[2]);

#endif
