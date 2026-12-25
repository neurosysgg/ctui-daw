#ifndef DAW_UI_INPUTS_H
#define DAW_UI_INPUTS_H

#include <stddef.h>
#include <stdint.h>

#include "engine/engine.h"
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
size_t daw_ui_patch(DAW_PROJECT *project, DAW_UI_PATCH *out, size_t max);

/* MIDI out (m4a): the output slots there are (io/driver.h's
 * DAW_DRIVER_MIDI_OUTS) */
#define DAW_UI_MIDI_SLOTS 8

/* every MIDI Out's port (device.h's sends_midi; inside racks too, the
 * master's) a slot each in track order -- one port two devices name
 * shares its slot --, then the clock's ports no MIDI Out names (m4b), at
 * most max; each device's out_slot set to it (0 none: no port, or past
 * the slots). out[k] the port of slot k (the project's); *clock the
 * slots the clock goes to (bit k slot k). How many slots are used. */
size_t daw_ui_midi_patch(DAW_PROJECT *project, const char **out, size_t max,
                         uint32_t *clock);

/* a MIDI Out's port as its panel shows it: the port's description,
 * "No port", or "(not here)" after it when the port isn't there now */
typedef struct {
  const char *name, *desc;
} DAW_UI_PORT;
void daw_ui_port_label(const DAW_DEVICE *device, const DAW_UI_PORT *ports,
                       size_t count, char *buf, size_t cap);

/* --- MIDI in (m3) ------------------------------------------------------- */

/* the MIDI input slots there are (engine/midi.h's DAW_MIDI_IN_SLOTS) */
#define DAW_UI_MIDI_IN_SLOTS DAW_MIDI_IN_SLOTS

/* every MIDI track's port (DAW_TRACK.midi_in, not the keyboard's or
 * none) a slot each in track order -- one port two tracks name shares
 * its slot --, at most max; each MIDI track's midi_slot set to it (1 +
 * the slot, 0 none: no port named, or past the slots). out[k] the port
 * of slot k (the project's). How many slots are used. */
size_t daw_ui_midi_in_patch(DAW_PROJECT *project, const char **out, size_t max);

/* m7 e5a: MPE's configuration as a controller sends it -- RPN 6 on a
 * zone's master channel (1 the lower's, 16 the upper's), its data entry
 * the zone's note channels (0: the zone off), and RPN 0 on a note channel
 * (the notes' bend range, semitones) -- picked out of the events heard,
 * each port's channels' RPN selected as they come (the null RPN, 127 /
 * 127, at first: DAW_UI_MPE_SEEN zeroed means none selected yet). */
typedef struct {
  uint8_t msb[DAW_MIDI_IN_SLOTS + 1][16], lsb[DAW_MIDI_IN_SLOTS + 1][16];
  uint8_t on[DAW_MIDI_IN_SLOTS + 1][16]; /* one selected */
} DAW_UI_MPE_SEEN;
enum { DAW_UI_MPE_NONE, DAW_UI_MPE_ZONE, DAW_UI_MPE_BEND };
/* what `event` says: DAW_UI_MPE_ZONE (*zone the zone, DAW_MPE_*; *n its note
 * channels, 0 it's off), DAW_UI_MPE_BEND (*n the semitones, *zone none),
 * else DAW_UI_MPE_NONE */
int daw_ui_mpe_seen(DAW_UI_MPE_SEEN *st, const DAW_MIDI_EVENT *event,
                    uint8_t *zone, uint8_t *n);
/* what it does to `track`, which hears it: 1 `track`'s zone or bend range
 * changed (the caller's undo step around it), 0 nothing to do */
int daw_ui_mpe_apply(DAW_TRACK *track, int what, uint8_t zone, uint8_t count);

/* the MIDI tracks hearing the MIDI in (after daw_ui_midi_in_patch), in
 * track order, at most max: every armed one (played unless its monitor
 * is Off), every one on In; with no MIDI track armed, the selected one
 * (selected: its id) as if it were. Each with its port (its slot, every
 * port, or none: the keyboard's alone, a port past the slots) and
 * channel; a frozen track or one with no input hears nothing. How many. */
size_t daw_ui_midi_listen(const DAW_PROJECT *project, uint32_t selected,
                          DAW_ENGINE_LISTENER *out, size_t max);
/* whether a listener's track hears the computer keyboard: every port,
 * or the keyboard alone (its track's midi_in) */
int daw_ui_hears_keys(const DAW_PROJECT *project,
                      const DAW_ENGINE_LISTENER *listener);

/* the MIDI tracks a take records (their ids, at most max): every armed
 * one with an input, or -- no track armed at all -- the selected one,
 * a MIDI track (Ableton's auto-arm). How many. */
size_t daw_ui_midi_rec(const DAW_PROJECT *project, uint32_t selected,
                       uint32_t *out, size_t max);

/* a MIDI track's input as its header shows it: "All ins", "Keyboard",
 * "No input", a port's description ("(not here)" when it isn't there, "(past 8
 * ports: unheard)" when it has no slot: daw_ui_midi_in_patch());
 * a channel after it ("TD-3 MIDI 1 · 2") */
void daw_ui_midi_in_label(const DAW_TRACK *track, const DAW_UI_PORT *ports,
                          size_t count, char *buf, size_t cap);

/* a source as the screen has it from the driver */
typedef struct {
  const char *name; /* what a track's input names */
  const char *desc; /* what the screen shows */
  uint32_t channels;
  int is_default;
} DAW_UI_SOURCE;

/* the input's channels, 1-based: "1", "1/2"; "" with no source */
void daw_ui_input_channels(const DAW_INPUT *input, char *buf, size_t cap);
/* the input as a track shows it: "1/2 USB Interface", "No input"; a
 * source that isn't there now (unplugged): "1/2 (not here)" */
void daw_ui_input_label(const DAW_INPUT *input, const DAW_UI_SOURCE *source,
                        size_t count, char *buf, size_t cap);

/* one line of the input picker: no input (source -1), or a source's
 * channel or stereo pair */
typedef struct {
  int source; /* into the sources; -1 no input */
  uint32_t channel, channels;
  char label[160];
} DAW_UI_INPUT_CHOICE;

/* the picker's lines: "No input" first, then each source's stereo pairs
 * and then its channels one by one (Ableton's order), at most max */
size_t daw_ui_input_choices(const DAW_UI_SOURCE *source, size_t count,
                            DAW_UI_INPUT_CHOICE *out, size_t max);
/* the choice in out[0..count) that is `input` (by source name); 0 (no input) if
 * none is */
size_t daw_ui_input_find(const DAW_UI_INPUT_CHOICE *choice, size_t count,
                         const DAW_UI_SOURCE *source, const DAW_INPUT *input);
/* a new audio track's input: the default source's 1/2 (1 when it's
 * mono), else the first source's; 0 when there's no source */
int daw_ui_input_default(const DAW_UI_SOURCE *source, size_t count,
                         DAW_UI_INPUT_CHOICE *out);

#endif
