#ifndef DAW_KHS_INTERNAL_H
#define DAW_KHS_INTERNAL_H

/* what khs_build.c (the modules, the maker table) and khs_racks.c (the
 * containers and their modulations) share */

#include "khs_build.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>

__attribute__((format(printf, 2, 3))) static inline void
report(DAW_KHS_BUILD *build, const char *fmt, ...) {
  if (!build->report) {
    return;
  }

  char line[512];
  char what[400];
  va_list args;

  va_start(args, fmt);
  vsnprintf(what, sizeof what, fmt, args);
  va_end(args);
  snprintf(line, sizeof line, "%s (Kilohearts): %s", build->name, what);
  build->report(build->user, line);
}

static inline double clamp(double x, double lo, double hi) {
  return x < lo ? lo : x > hi ? hi : x;
}

static inline double db(double gain) {
  return gain > 0 ? 20 * log10(gain) : -120;
}

static inline DAW_DEVICE *add(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                              const char *id) {
  DAW_DEVICE *device = chain ? daw_chain_add(chain, id) : NULL;
  if (!device) {
    build->failed = 1;
  }

  return device;
}

/* khs_build.c: a Dynamics' slopes as our ratios, its attack and release
 * multipliers as our ms (the containers' knobs too) */
double daw_khs_high_ratio(double s);
double daw_khs_low_ratio(double s);
double daw_khs_att_ms(double m);
double daw_khs_rel_ms(double m);

/* khs_racks.c: the containers (v4a) as racks, their modulations (v4b) */
DAW_DEVICE *daw_khs_multipass(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                              const CTUI_JSON *module);
DAW_DEVICE *daw_khs_snap_heap(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                              const CTUI_JSON *module);

#endif
