#ifndef DAW_KHS_INTERNAL_H
#define DAW_KHS_INTERNAL_H

/* what khs_build.c (the modules, the maker table) and khs_racks.c (the
 * containers and their modulations) share */

#include "khs_build.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>

__attribute__((format(printf, 2, 3))) static inline void
report(DAW_KHS_BUILD *b, const char *fmt, ...) {
  if (!b->report) {
    return;
  }
  char line[512], what[400];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(what, sizeof what, fmt, ap);
  va_end(ap);
  snprintf(line, sizeof line, "%s (Kilohearts): %s", b->name, what);
  b->report(b->user, line);
}

static inline double clamp(double x, double lo, double hi) {
  return x < lo ? lo : x > hi ? hi : x;
}

static inline double db(double g) { return g > 0 ? 20 * log10(g) : -120; }

static inline DAW_DEVICE *add(DAW_KHS_BUILD *b, DAW_CHAIN *ch, const char *id) {
  DAW_DEVICE *d = ch ? daw_chain_add(ch, id) : NULL;
  if (!d) {
    b->failed = 1;
  }
  return d;
}

/* khs_build.c: a Dynamics' slopes as our ratios, its attack and release
 * multipliers as our ms (the containers' knobs too) */
double daw_khs_high_ratio(double s);
double daw_khs_low_ratio(double s);
double daw_khs_att_ms(double m);
double daw_khs_rel_ms(double m);

/* khs_racks.c: the containers (v4a) as racks, their modulations (v4b) */
DAW_DEVICE *daw_khs_multipass(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                              const CTUI_JSON *m);
DAW_DEVICE *daw_khs_snap_heap(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                              const CTUI_JSON *m);

#endif
