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
int daw_vst3_events_init(DAW_VST3_EVENTS *e, int32_t cap);
void daw_vst3_events_free(DAW_VST3_EVENTS *e);
int daw_vst3_changes_init(DAW_VST3_CHANGES *c, int32_t queues, int32_t points);
void daw_vst3_changes_free(DAW_VST3_CHANGES *c);
void daw_vst3_changes_clear(DAW_VST3_CHANGES *c);

/* the block's notes as VST3's note events (pitch, velocity, channel 0,
 * no note id); changes into their queues, in order */
void daw_vst3_events_from(DAW_VST3_EVENTS *e, const DAW_BRIDGE_SHM *s);
void daw_vst3_changes_from(DAW_VST3_CHANGES *c, const DAW_BRIDGE_SHM *s);

#endif
