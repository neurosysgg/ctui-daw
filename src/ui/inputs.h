#ifndef DAW_UI_INPUTS_H
#define DAW_UI_INPUTS_H

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

/* Audio inputs on the screen (d4a): the driver's patch made from the
 * project's audio tracks, an input's label, and the input picker's
 * choices. No ctui and no driver here (the suites test it headless):
 * the screen hands the sources in (io/driver.h's DAW_DRIVER_SOURCE, as
 * DAW_UI_SOURCE) and the patch out. */

/* the input slots there are (io/driver.h's DAW_DRIVER_INPUTS) */
#define DAW_UI_INPUT_SLOTS 16

/* an input slot's channel: a source's channel (0-based) */
typedef struct {
  const char *source; /* the track's input.source: the project's */
  uint32_t channel;
} DAW_UI_PATCH;

/* every audio track's input channels a slot each in track order (one
 * channel two tracks take shares its slot), then the External
 * Instruments' (m4c: device.h's takes_audio, inside racks too), at most
 * max slots; each track's slot[] set to them (-1: no input, a group or
 * MIDI track, or past the slots), each such device's in_slot[] (1 + the
 * slot, 0 none). How many slots are used. */
size_t daw_ui_patch(DAW_PROJECT *p, DAW_UI_PATCH *out, size_t max);

/* MIDI out (m4a): the output slots there are (io/driver.h's
 * DAW_DRIVER_MIDI_OUTS) */
#define DAW_UI_MIDI_SLOTS 8

/* every MIDI Out's port (device.h's sends_midi; inside racks too, the
 * master's) a slot each in track order -- one port two devices name
 * shares its slot --, then the clock's ports no MIDI Out names (m4b), at
 * most max; each device's out_slot set to it (0 none: no port, or past
 * the slots). out[k] the port of slot k (the project's); *clock the
 * slots the clock goes to (bit k slot k). How many slots are used. */
size_t daw_ui_midi_patch(DAW_PROJECT *p, const char **out, size_t max,
                         uint32_t *clock);

/* a MIDI Out's port as its panel shows it: the port's description,
 * "No port", or "(not here)" after it when the port isn't there now */
typedef struct {
  const char *name, *desc;
} DAW_UI_PORT;
void daw_ui_port_label(const DAW_DEVICE *d, const DAW_UI_PORT *ports, size_t n,
                       char *buf, size_t cap);

/* a source as the screen has it from the driver */
typedef struct {
  const char *name; /* what a track's input names */
  const char *desc; /* what the screen shows */
  uint32_t channels;
  int is_default;
} DAW_UI_SOURCE;

/* the input's channels, 1-based: "1", "1/2"; "" with no source */
void daw_ui_input_channels(const DAW_INPUT *in, char *buf, size_t cap);
/* the input as a track shows it: "1/2 USB Interface", "No input"; a
 * source that isn't there now (unplugged): "1/2 (not here)" */
void daw_ui_input_label(const DAW_INPUT *in, const DAW_UI_SOURCE *src, size_t n,
                        char *buf, size_t cap);

/* one line of the input picker: no input (source -1), or a source's
 * channel or stereo pair */
typedef struct {
  int source; /* into the sources; -1 no input */
  uint32_t channel, channels;
  char label[160];
} DAW_UI_INPUT_CHOICE;

/* the picker's lines: "No input" first, then each source's stereo pairs
 * and then its channels one by one (Ableton's order), at most max */
size_t daw_ui_input_choices(const DAW_UI_SOURCE *src, size_t n,
                            DAW_UI_INPUT_CHOICE *out, size_t max);
/* the choice in out[0..n) that is in (by source name); 0 (no input) if
 * none is */
size_t daw_ui_input_find(const DAW_UI_INPUT_CHOICE *c, size_t n,
                         const DAW_UI_SOURCE *src, const DAW_INPUT *in);
/* a new audio track's input: the default source's 1/2 (1 when it's
 * mono), else the first source's; 0 when there's no source */
int daw_ui_input_default(const DAW_UI_SOURCE *src, size_t n,
                         DAW_UI_INPUT_CHOICE *out);

#endif
