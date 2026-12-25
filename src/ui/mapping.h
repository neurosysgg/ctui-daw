#ifndef DAW_UI_MAPPING_H
#define DAW_UI_MAPPING_H

#include <stddef.h>
#include <stdint.h>

#include "engine/control.h"
#include "engine/midi.h"
#include "engine/model.h"
#include "ui/layout.h"

/* The screen's side of macros and MIDI learn (d2g; engine/control.h has
 * the model's): which rack a knob's macro keys map it into, its mapping
 * shown and its range typed, a knob turned through the mappings. No
 * drawing: screen.c draws, the suites check this. */

/* the rack the macro keys (1-8) map a knob into: a rack's selector its
 * own rack (a macro on the chains), anything else the innermost rack
 * holding its device -- a rack's macro the rack around that one; NULL
 * if there's none */
DAW_DEVICE *daw_ui_map_rack(DAW_PROJECT *project, DAW_DEVICE *device,
                            uint32_t param);

/* the knob (d's param) onto that rack's macro (0..7), or off it when
 * it's that macro's already: 1 mapped, 2 unmapped, 0 refused (why in
 * msg: no rack around it, can't be automated). A macro's first mapping
 * turns the macro to where the knob is (Ableton's way: nothing jumps). */
int daw_ui_macro_key(DAW_PROJECT *project, DAW_DEVICE *device, uint32_t param,
                     uint32_t macro, char *msg, size_t len);

typedef enum {
  DAW_UI_MAP_NONE,
  DAW_UI_MAP_MACRO,   /* a macro moves it: its number, 1-8 */
  DAW_UI_MAP_LEARNED, /* a MIDI controller does */
} DAW_UI_MAP_KIND;

/* what moves d's param, for its tag: a macro's number in *count, a learned
 * controller's name ("CC 74") in buf */
DAW_UI_MAP_KIND daw_ui_mapping(DAW_PROJECT *project, const DAW_DEVICE *device,
                               uint32_t param, int *count, char *buf,
                               size_t len);

/* the knob's mapping's range as "200 Hz .. 2.00 kHz" (the parameter's
 * own text), and set back from such a text (either side may be left
 * out: "..5k"); 0 when it has none / the text isn't one */
int daw_ui_range_text(DAW_PROJECT *project, const DAW_DEVICE *device,
                      uint32_t param, char *buf, size_t len);
int daw_ui_range_set(DAW_PROJECT *project, const DAW_DEVICE *device,
                     uint32_t param, const char *text);

/* slot i turned to `value` through the mappings (control.h's daw_control_move:
 * a rack's macro moves what it's mapped to): 0 unchanged, 1 a device's
 * parameter (daw_engine_param takes it live -- a macro fanning out
 * there, a selector too: d9a), 2 a mixer's (layout.h's daw_ui_slot_set),
 * -1 refused: a macro moves this knob */
int daw_ui_slot_move(DAW_PROJECT *project, const DAW_UI_LAYOUT *layout, int i,
                     float value);
/* the same for parameter param of `device`, wherever it's shown (a
 * plugin's list) */
int daw_ui_param_move(DAW_PROJECT *project, DAW_DEVICE *device, uint32_t param,
                      float value);

/* a seen MIDI event through the learned controllers into the model, as
 * the realtime side played it. moved (NULL none) is told the
 * controller's own target, once (d5c3: recorded, or its lane
 * overridden). */
void daw_ui_learned(DAW_PROJECT *project, const DAW_MIDI_EVENT *event,
                    DAW_MOVED moved, void *user);

/* a macro that sets notes (DAW_DEVICE.macro_notes): `value` on a semitone;
 * `value` itself of any other parameter */
float daw_ui_macro_snap(DAW_PROJECT *project, const DAW_DEVICE *device,
                        uint32_t i, float value);
/* its value as the note it sets into buf; 0 if it isn't such a macro */
int daw_ui_macro_note(DAW_PROJECT *project, const DAW_DEVICE *device,
                      uint32_t i, float value, char *buf, size_t cap);
/* a typed note ("D#", "d#6") as its value; 0 none */
int daw_ui_macro_note_parse(DAW_PROJECT *project, const DAW_DEVICE *device,
                            uint32_t i, const char *text, float *values);

/* a parameter's label: a macro's name when it has one */
const char *daw_ui_param_label(const DAW_DEVICE *device, uint32_t i);

#endif
