#ifndef DAW_PROFILE_H
#define DAW_PROFILE_H

#include <stdint.h>

/* The plan's own clock (session 51): built with -DDAW_PROFILE (`make
 * PROFILE=1`, objects in build-prof/), daw_plan_process times every
 * instance's process() and each of its own steps -- the automation, the
 * MIDI effects, the modulators, the faders' glides and each kind of
 * buffer op -- adding the nanoseconds and the calls into the plan, for
 * tools/dawbench.c (and anything else) to read through plan.h's
 * daw_plan_profile*. A plain build compiles none of it in, and those
 * answer 0.
 *
 * Wall time on CLOCK_MONOTONIC: what the realtime thread really spends,
 * caches and all, where callgrind counts instructions. A read costs
 * ~20 ns (the vDSO), a few hundred a block: ~1.5 % of a real project's
 * block. The counters are the realtime thread's, read once it's done (a
 * render closed, a song stopped): no atomics. */

typedef enum {
  DAW_PROF_AUTOMATE, /* the automation lanes */
  DAW_PROF_MIDI,     /* the notes delivered (the MIDI effects: theirs) */
  DAW_PROF_MODULATE, /* the racks' modulators */
  DAW_PROF_GLIDE,    /* the faders' glides */
  DAW_PROF_CLEAR,    /* the buffer ops, by kind (OP_DEVICE's time is its */
  DAW_PROF_COPY,     /* instance's) */
  DAW_PROF_MIX,
  DAW_PROF_SCALE,
  DAW_PROF_METER,
  DAW_PROF_STEM,
  DAW_PROF_DELAY,
  DAW_PROF_AUDIO, /* the audio clips (their resampling, warped) */
  DAW_PROF_SPLIT, /* an effect rack's parts (a band split's instance not) */
  DAW_PROF_PHASES
} DAW_PROF_PHASE;

extern const char *const daw_prof_names[DAW_PROF_PHASES];

typedef struct {
  uint64_t ns;
  uint64_t calls;
} DAW_PROF_COUNT;

#ifdef DAW_PROFILE
/* CLOCK_MONOTONIC in ns (profile.c: POSIX's, its own feature macro) */
uint64_t daw_prof_now(void);
static inline void daw_prof_add(DAW_PROF_COUNT *c, uint64_t from) {
  c->ns += daw_prof_now() - from;
  c->calls++;
}
#endif

#endif
