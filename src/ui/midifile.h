#ifndef DAW_UI_MIDIFILE_H
#define DAW_UI_MIDIFILE_H

#include "engine/edit.h"
#include "engine/model.h"

/* A MIDI file put into the song (m6: the browser's Enter on a .mid) --
 * the screen's logic, no ctui (the suites test it headless).
 *
 * from is the file as a project (import/smf/smf.h's daw_smf_project): a
 * file of one track goes onto `onto` when it's a MIDI track (a Synth put
 * on it when its chain is empty), else onto a new one; a file of more
 * tracks each onto a new one at the end, its Synth with it. Each clip
 * at tick `at`, replacing what's there, its beats kept: from's tempo map
 * isn't taken. Inside the caller's command. The tracks' clips: how many
 * put, *first the first track given one; -1 out of memory. */
int daw_ui_midi_into(DAW_HISTORY *history, DAW_PROJECT *project,
                     const DAW_PROJECT *from, DAW_TRACK *onto, int64_t at,
                     DAW_TRACK **first);

#endif
