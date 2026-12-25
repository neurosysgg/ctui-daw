#ifndef DAW_PW_MIDI_H
#define DAW_PW_MIDI_H

#include <pipewire/pipewire.h>

#include "engine/midi.h"
#include "io/driver.h"

/* MIDI in for the PipeWire driver (pw.c's): a pw_filter with a MIDI input
 * port for the ports no slot names and one a slot (m3), and the links
 * into them. WirePlumber links no filter (pw.c
 * says why), so this one links itself, JACK-style, from the registry:
 * every MIDI output port of a Midi/Bridge node or a physical one (the
 * ALSA sequencer's clients: a USB keyboard; Bluetooth MIDI), not Midi
 * Through (whatever is sent to it comes back out), as they appear -- to
 * the port of the slot the patch names it on, else the first; a link
 * goes with its source. Its process runs on PipeWire's data thread
 * and decodes what came (MIDI 1.0 bytes or UMP, engine/midi.h) into a
 * ring the stream's cycle takes from. */

typedef struct PW_MIDI PW_MIDI;

/* on core, the thread loop locked; NULL if the filter can't be made */
PW_MIDI *daw_pw_midi_new(struct pw_core *core, const char *name);
/* the thread loop locked */
void daw_pw_midi_free(PW_MIDI *midi);

/* the data thread's: the events since the last take, at most max -- a
 * SysEx's bytes copied into `sysex` (cap; one past it waits for the next
 * take) */
uint32_t daw_pw_midi_take(PW_MIDI *midi, DAW_MIDI_EVENT *out, uint32_t max,
                          uint8_t *sysex, size_t cap);

/* the hardware's MIDI sources there are now (driver.h's
 * daw_driver_midi_sources), *len of them; the thread loop locked */
void daw_pw_midi_sources(PW_MIDI *midi, DAW_DRIVER_PORT *out, size_t max,
                         size_t *len);
/* the slots' ports by alias (driver.h's daw_driver_midi_in_patch), the
 * links moved to match; the thread loop locked */
void daw_pw_midi_patch(PW_MIDI *midi, const char *const *names, size_t count);

/* the keyboards linked (not Bluetooth's own endpoint), ", "-joined;
 * the thread loop locked */
void daw_pw_midi_names(PW_MIDI *midi, char *buf, size_t len);

#endif
