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
 *   and dynamics, and its DC filter off, are reported;
 * - Convolver -> daw.convolver on its impulse -- Kilohearts' factory
 *   content by its path (the user's copy of it, through the hook), or the
 *   sample its state's zip carries (kept as a file beside the project):
 *   its trims the start and end, size the stretch, the pre-delay, fades
 *   (shares of the trimmed impulse) the attack and the fade out,
 *   reverse, feedback (baked into the response: daw.convolver's), tone
 *   (its tilt, in that loop too; -1..1 as -100..100 %), mix. An impulse
 *   not there: nothing made, the file named in the report (the user's
 *   call: no stand-in impulse);
 * - Gain -> daw.utility at its gain;
 * - Dynamics -> daw.dynamics (v4c, Kilohearts' own): its slopes as our
 *   ratios (1 / s either side; a slope of 0 infinity), its gains,
 *   thresholds, knee, mix; attack and release as ms (a guess) through
 *   an RMS detector.
 *
 * The containers (v4a) as racks, one device each: an outer effect rack
 * whose chain holds the container -- at its master's gain, beside an
 * empty Dry chain while its mix is under 1 --, its snap-ins through the
 * makers above, a container nested made the same way inside its proxy's
 * gain and mix (another rack round it, the same way), a snap-in we've no
 * device for a placeholder (daw.missing: a "kilohearts" plugin by its
 * type id, its model kept as a .json file), the rest real (the user's
 * call):
 *
 * - Multipass: lanes 1-5 its bands -- a rack split into them at its four
 *   split frequencies --, lane 6 before them and lane 7 after (what its
 *   "Input Gain" macros say: up in 6, down in 7);
 * - Snap Heap (micropass): its lanes in series, routing_k linking lane k
 *   with k + 1 into a rack of chains side by side, summed (Kilohearts'
 *   manual).
 *
 * A lane as a rack's chain: its gain and pan the chain's, its mix through
 * a Dry / Wet rack inside, off muting it, solo soloing it, mute
 * bypassing its snap-ins and its mixing (the manual: the audio passes
 * through). A lane in series: the same round it in a rack where it isn't
 * at unity, its devices straight in where it is; off there, reported and
 * passed through (the manual says nothing passes -- a lane left off in
 * series would silence the rest). Their macros and modulators are v4b.
 *
 * A module off (its defaults' enabled) is made bypassed. */

#include "engine/model.h"
#include "khs.h"
#include "json/json.h"

typedef struct {
  const char *name; /* the plugin's, heading its report lines */
  /* a line for the report: what didn't come across exactly */
  void (*report)(void *user, const char *line);
  void *user;
  int failed;       /* out of memory */
  const char *made; /* what the last build made, said ("our limiter, a
                       Utility after it") */
  /* a Convolver's: the project its impulse joins, the state (the
   * sample its zip carries), and the hooks (their user files): the
   * impulse read whole -- a path in Kilohearts' factory content
   * ("Impulse Responses/...", factory 1) or a file's (0) -- NULL with
   * err; a member kept as a file called name: its path (malloc'd), NULL
   * if it couldn't be. Without them no Convolver is made. */
  DAW_PROJECT *p;
  const DAW_KHS *state;
  DAW_SAMPLE *(*impulse)(void *files, DAW_PROJECT *p, const char *path,
                         int factory, char *err, size_t errlen);
  char *(*keep)(void *files, const char *name, const void *data, size_t len);
  void *files;
  /* a container's: its snap-ins made ours and left placeholders (nested
   * ones' counted), how deep it is, and what made says of it; the proxy
   * a nested one is built inside (taken by it), the snap-ins made so far
   * (its modulations' targets: khs_build.c's) */
  int ours, placeholders, depth;
  /* the song's starting tempo, BPM: a synced time none of our divisions
   * hold as ms at it (0: the state's ms time) */
  double bpm;
  char said[128];
  const CTUI_JSON *proxy;
  void *made_list;
} DAW_KHS_BUILD;

/* model as ours at the end of ch: the one device added (a rack holding
 * them when it takes several), NULL when none -- a module we've no
 * device for (nothing added, nothing reported), one whose file isn't
 * there (reported), or out of memory (b->failed) */
DAW_DEVICE *daw_khs_build(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                          const CTUI_JSON *model);
/* whether a module of type has a device of ours (made unless its file
 * isn't there) */
int daw_khs_buildable(const char *type);

#endif
