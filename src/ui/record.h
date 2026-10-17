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
 * as many as the lanes) and tail frames after the stop, and the notes of
 * MIDI track midi (its id, 0 none: d4c) at midi_latency; *armed how many
 * audio tracks there were (past DAW_CAPTURE_LANES: those first). NULL
 * when there's nothing to record, or out of memory. */
DAW_CAPTURE *daw_ui_capture(const DAW_PROJECT *p,
                            const int64_t latency[DAW_CAPTURE_LANES],
                            uint32_t tail, uint32_t midi, int64_t midi_latency,
                            uint32_t *armed);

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

/* a finished take's notes (capture.h's) on t, a MIDI track -- Ableton's
 * arrangement overdub: a note goes into the clip under its start,
 * merged with what's there (the roll's rule for a pitch: roll.h);
 * where the take played over no clip, one is made across the stretch
 * it played (a loop's passes one clip), if a note falls in it. With
 * punch (ticks [a, b), NULL: none) only the notes starting inside it,
 * ended at its end; a note still open (the list full) ends where the
 * take did. span (NULL or not) widened to the clips made or played
 * into. Inside a command. How many notes, -1 out of memory. */
int daw_ui_take_notes(DAW_HISTORY *h, DAW_PROJECT *p, DAW_TRACK *t,
                      const DAW_CAPTURE *c, const int64_t *punch,
                      int64_t span[2]);

/* step input (d4c; Ableton's, in the piano roll while the clip's track
 * is armed and the transport stopped): every note on goes in at the
 * insert marker, and the marker steps on once the last key of the chord
 * is up. The keys held; daw_ui_step_input says, of a note on or off, whether
 * the marker steps on now. */
typedef struct {
  uint64_t held[2];
  int added; /* a note went in since the marker last moved */
} DAW_UI_STEP;

int daw_ui_step_input(DAW_UI_STEP *st, int on, uint8_t pitch);

#endif
