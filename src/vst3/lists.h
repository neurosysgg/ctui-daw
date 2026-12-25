#ifndef DAW_VST3_LISTS_H
#define DAW_VST3_LISTS_H

/* What a host hands process() besides the audio: the events in
 * (IEventList) and the parameter changes (IParameterChanges, a queue of
 * points per parameter) -- filled from the bridge's block, every array
 * sized when the instance starts, so a block allocates nothing -- and the
 * same two for what the plugin sends back (kept for d6d, dropped for
 * now past their room). */

#include <stdint.h>

#include "engine/bridge.h"
#include "host.h"

typedef struct {
  struct Steinberg_Vst_IEventListVtbl *lpVtbl;
  struct Steinberg_Vst_Event *ev;
  int32_t n, cap;
} DAW_VST3_EVENTS;

typedef struct DAW_VST3_CHANGES DAW_VST3_CHANGES;

typedef struct {
  struct Steinberg_Vst_IParamValueQueueVtbl *lpVtbl;
  Steinberg_Vst_ParamID id;
  int32_t *offset;
  double *value;
  int32_t n, cap;
} DAW_VST3_QUEUE;

struct DAW_VST3_CHANGES {
  struct Steinberg_Vst_IParameterChangesVtbl *lpVtbl;
  DAW_VST3_QUEUE *q;
  int32_t n, cap; /* queues in use, made */
  int32_t points; /* each queue's room */
  /* a parameter id's queue in this block: open addressing, ids + 1 */
  uint32_t *slot_id;
  int32_t *slot_q;
  uint32_t n_slots;
};

/* 0 out of memory */
int daw_vst3_events_init(DAW_VST3_EVENTS *events, int32_t cap);
void daw_vst3_events_free(DAW_VST3_EVENTS *events);
int daw_vst3_changes_init(DAW_VST3_CHANGES *changes, int32_t queues,
                          int32_t points);
void daw_vst3_changes_free(DAW_VST3_CHANGES *changes);
void daw_vst3_changes_clear(DAW_VST3_CHANGES *changes);

/* m7 e5c: what the plugin takes of a note's expressions -- asked of its
 * controller once it's loaded (daw_vst3_nx_ask) -- and the notes it's
 * been sent with an id. Each dimension (DAW_EXPR_*) goes out as a note
 * expression of a type: pitch as what the plugin's physical mapping gives
 * a finger's X movement, else tuning if it lists it; timbre as its Y
 * movement's, else brightness; pressure as its pressure's, else as poly
 * pressure.
 *
 * A plugin with none whose IMidiMapping gives each of the channels 2-16 a
 * pitch bend parameter of its own (JUCE's) gets MPE's lower zone instead
 * (e5c2): a note with expressions at its on goes on a channel of those of
 * its own (the free one given or freed a note longest ago, else the one
 * with the fewest, given one longest ago), its expressions that channel's
 * bend (over +-48), aftertouch and CC 74 parameters' changes -- the
 * values it starts with at its on, a value the channel has not again;
 * every other note on channel 1, as with a plugin that takes neither:
 * plain notes, no ids. */
#define DAW_VST3_NX_NOTES 128
#define DAW_VST3_NX_NONE UINT32_MAX /* no parameter */

typedef struct {
  int on;          /* it lists note expressions: notes carry ids */
  int64_t type[3]; /* each dimension's type id, -1 none */
  int chans;       /* the MIDI channels' way instead */
  /* each channel's bend, aftertouch and CC 74 parameters
   * (DAW_VST3_NX_NONE none), the values sent there (NaN not yet), its
   * notes and when it was last given or freed one */
  uint32_t param[16][3];
  double sent[16][3];
  uint8_t busy[16];
  uint32_t stamp[16], clock;
  struct {
    uint32_t id; /* the DAW's (DAW_NOTE_EVENT.id) */
    int32_t vst; /* the plugin's noteId (-1: the channels' way) */
    uint8_t pitch, ch;
  } note[DAW_VST3_NX_NOTES];
  uint32_t n;
  int32_t next; /* the next noteId given */
} DAW_VST3_NX;

/* what `controller` (NULL: none) takes, into `next` (its notes none yet) */
void daw_vst3_nx_ask(DAW_VST3_NX *next,
                     struct Steinberg_Vst_IEditController *controller);
/* the note expression event `value` of dimension `dim` is as type `type`:
 * tuning's 0.5 + semitones / 240 (VST3's +-120), another type's pitch 0.5 +
 * value / 96, pressure's and timbre's `value`, clamped */
double daw_vst3_nx_value(int64_t tick, int dim, float value);

/* the block's notes as VST3's note events (pitch, velocity, channel 0),
 * with ids and the expressions after them at their offsets where `next` says
 * the plugin takes them (`next` NULL: none) -- the channels' way, on their
 * channels, the expressions as changes added into `changes` (after
 * daw_vst3_changes_from); changes into their queues, in order */
void daw_vst3_events_from(DAW_VST3_EVENTS *events, const DAW_BRIDGE_SHM *shm,
                          DAW_VST3_NX *next, DAW_VST3_CHANGES *changes);
void daw_vst3_changes_from(DAW_VST3_CHANGES *changes,
                           const DAW_BRIDGE_SHM *shm);

#endif
