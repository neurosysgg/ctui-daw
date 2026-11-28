#ifndef DAW_EXTERNAL_H
#define DAW_EXTERNAL_H

#include "engine/device.h"

/* daw.external (m4c): the External Instrument, Ableton's -- a hardware
 * synth played as an instrument. Its notes and controllers go out to its
 * port on its channel as a MIDI Out's do (midisend.h), at once; the
 * synth's audio comes back from its device's audio source (an input,
 * device.h's takes_audio), always heard, through a gain. Its latency is
 * the round trip: the input's (the plan adds it) and its own knob's --
 * the synth's and the MIDI's way there -- so the rest of the song is
 * delayed to meet it. An offline render hears nothing from it. */
extern const DAW_DEVICE_TYPE daw_external_type;

#endif
