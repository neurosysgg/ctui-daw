#ifndef DAW_KHS_BUILD_H
#define DAW_KHS_BUILD_H

/* Kilohearts' modules made ours (ctui-wm's notes/vst-replace.md v3): a
 * module's model (khs.h) as one of our devices, its values in its units
 * -- whoever read the state (an FL project's VST3, later a .dawproject's).
 *
 * - Disperser -> daw.disperser (d10b is Kilohearts' own): order the
 *   stages, cutoff the frequency, q the pinch;
 * - Limiter -> daw.limiter at a 0 dB ceiling: Kilohearts' limits x * pre
 *   at its threshold then adds post, ours limits x * gain at the
 *   ceiling, so ours takes pre / threshold and a Utility after it
 *   threshold * post (one before it what's under our 0 dB of gain);
 * - Distortion -> daw.saturator: saturate the soft curve, overdrive the
 *   tube's, hard clip the hard, foldback the fold; its drive in dB (what's
 *   under our 0 dB through a Utility before), its mix. Its bias, spread
 *   and dynamics, and its DC filter off, are reported.
 *
 * A module off (its defaults' enabled) is made bypassed. */

#include "engine/model.h"
#include "json/json.h"

typedef struct {
  const char *name; /* the plugin's, heading its report lines */
  /* a line for the report: what didn't come across exactly */
  void (*report)(void *user, const char *line);
  void *user;
  int failed;       /* out of memory */
  const char *made; /* what the last build made, said ("our limiter, a
                       Utility after it") */
} DAW_KHS_BUILD;

/* model as ours at the end of ch: the one device added (a rack holding
 * them when it takes several), NULL when none -- a module we've no
 * device for (nothing added, nothing reported), or out of memory
 * (b->failed) */
DAW_DEVICE *daw_khs_build(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                          const CTUI_JSON *model);

#endif
