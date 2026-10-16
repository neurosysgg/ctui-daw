#ifndef DAW_PW_MIDI_H
#define DAW_PW_MIDI_H

#include <pipewire/pipewire.h>

#include "engine/midi.h"

/* MIDI in for the PipeWire driver (pw.c's): a pw_filter with one MIDI
 * input port, and the links into it. WirePlumber links no filter (pw.c
 * says why), so this one links itself, JACK-style, from the registry:
 * every MIDI output port of a Midi/Bridge node or a physical one (the
 * ALSA sequencer's clients: a USB keyboard; Bluetooth MIDI), not Midi
 * Through (whatever is sent to it comes back out), as they appear; a
 * link goes with its source. Its process runs on PipeWire's data thread
 * and decodes what came (MIDI 1.0 bytes or UMP, engine/midi.h) into a
 * ring the stream's cycle takes from. */

typedef struct PW_MIDI PW_MIDI;

/* on core, the thread loop locked; NULL if the filter can't be made */
PW_MIDI *daw_pw_midi_new(struct pw_core *core, const char *name);
/* the thread loop locked */
void daw_pw_midi_free(PW_MIDI *m);

/* the data thread's: the events since the last take, at most max */
uint32_t daw_pw_midi_take(PW_MIDI *m, DAW_MIDI_EVENT *out, uint32_t max);

/* the keyboards linked (not Bluetooth's own endpoint), ", "-joined;
 * the thread loop locked */
void daw_pw_midi_names(PW_MIDI *m, char *buf, size_t len);

#endif
