#define _POSIX_C_SOURCE 200809L /* clock_gettime */
#include "profile.h"

#include <time.h>

const char *const daw_prof_names[DAW_PROF_PHASES] = {
    [DAW_PROF_AUTOMATE] = "automation", [DAW_PROF_MIDI] = "midi",
    [DAW_PROF_MODULATE] = "modulators", [DAW_PROF_GLIDE] = "glides",
    [DAW_PROF_CLEAR] = "op clear",      [DAW_PROF_COPY] = "op copy",
    [DAW_PROF_MIX] = "op mix",          [DAW_PROF_SCALE] = "op scale",
    [DAW_PROF_METER] = "op meter",      [DAW_PROF_STEM] = "op stem",
    [DAW_PROF_DELAY] = "op delay",      [DAW_PROF_AUDIO] = "op audio",
    [DAW_PROF_SPLIT] = "op split"};

#ifdef DAW_PROFILE
uint64_t daw_prof_now(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}
#endif
