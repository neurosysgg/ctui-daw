#ifndef DAW_PLAN_H
#define DAW_PLAN_H

#include <stddef.h>
#include <stdint.h>

#include "device.h"
#include "model.h"

/* A project compiled for rendering: the tree of groups, tracks, chains
 * and racks flattened into a list of buffer operations (clear, copy, a
 * device's process, a mixer's scaled sum) over buffers allocated once,
 * plus each track's note routing -- which instruments a note reaches,
 * through which racks' key and velocity zones.
 *
 * Built on the UI side (it allocates: every device instance, every
 * buffer); rendering it (daw_plan_note, daw_plan_process) allocates
 * nothing, locks nothing, recurses nowhere -- the realtime thread's
 * from d1, when new plans are handed over and instances kept across
 * them. Mute and solo (Ableton's: a soloed track's groups and its own
 * children play; a chain's solo among its rack's chains) and the rack
 * selector are applied when building: what isn't heard isn't in the
 * plan. The plan doesn't keep the project. */

typedef struct DAW_PLAN DAW_PLAN;

/* NULL on failure, with the reason in err */
DAW_PLAN *daw_plan_build(const DAW_PROJECT *p, char *err, size_t errlen);
void daw_plan_free(DAW_PLAN *pl);

/* a note for track (the project's index) */
void daw_plan_note(DAW_PLAN *pl, size_t track, const DAW_NOTE_EVENT *ev);

/* the master's next frames (<= DAW_MAX_BLOCK) into out, interleaved
 * stereo */
void daw_plan_process(DAW_PLAN *pl, float *out, uint32_t frames);

/* for the tests and `ctui-daw plan`: the ops, one per line */
size_t daw_plan_ops(const DAW_PLAN *pl);
size_t daw_plan_buffers(const DAW_PLAN *pl);
size_t daw_plan_instances(const DAW_PLAN *pl);

#endif
