#include "khs_build.h"

#include "engine/device.h"
#include "khs.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

__attribute__((format(printf, 2, 3))) static void report(DAW_KHS_BUILD *b,
                                                         const char *fmt, ...) {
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

static double clamp(double x, double lo, double hi) {
  return x < lo ? lo : x > hi ? hi : x;
}

static double db(double g) { return g > 0 ? 20 * log10(g) : -120; }

static DAW_DEVICE *add(DAW_KHS_BUILD *b, DAW_CHAIN *ch, const char *id) {
  DAW_DEVICE *d = ch ? daw_chain_add(ch, id) : NULL;
  if (!d) {
    b->failed = 1;
  }
  return d;
}

static void set(DAW_DEVICE *d, const char *name, double v) {
  daw_device_set(d, name, (float)v);
}

/* the chain a module of several devices goes into: a rack's one chain
 * at unity, *rack the rack (the device the caller gets) */
static DAW_CHAIN *rack_chain(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                             DAW_DEVICE **rack) {
  *rack = add(b, ch, DAW_EFFECT_RACK);
  DAW_CHAIN *c = *rack ? daw_rack_add_chain(*rack, b->name) : NULL;
  if (*rack && !c) {
    b->failed = 1;
  }
  return c;
}

/* a Utility at gain dB (our range; what's past it reported) */
static DAW_DEVICE *utility(DAW_KHS_BUILD *b, DAW_CHAIN *ch, double gain_db) {
  DAW_DEVICE *u = add(b, ch, "daw.utility");
  if (u) {
    if (gain_db < -70 || gain_db > 35) {
      report(b, "a gain of %.1f dB: held to the Utility's -70 .. +35", gain_db);
    }
    set(u, "gain", clamp(gain_db, -70, 35));
  }
  return u;
}

/* --- the modules ----------------------------------------------------------
 */

static DAW_DEVICE *disperser(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                             const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.disperser");
  if (d) {
    set(d, "amount", clamp(daw_khs_num(m, "order", 0), 0, 128));
    set(d, "frequency", clamp(daw_khs_num(m, "cutoff", 1000), 20, 20000));
    set(d, "pinch", clamp(daw_khs_num(m, "q", 1), 0.25, 20));
    set(d, "spread", 0);
    set(d, "dry/wet", 100);
  }
  b->made = "our disperser";
  return d;
}

/* within this of 0 dB a gain stage is left out */
#define UNITY_DB 1e-4

static DAW_DEVICE *limiter(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                           const CTUI_JSON *m) {
  const double pre = daw_khs_num(m, "pre_gain", 1),
               thr = daw_khs_num(m, "threshold", 1),
               post = daw_khs_num(m, "post_gain", 1),
               rel = daw_khs_num(m, "release", 0.01);
  if (thr <= 0 || pre <= 0 || post < 0) {
    report(b, "a Limiter's gains out of range: left as they were");
    return NULL;
  }
  const double in_db = db(pre / thr), gain = clamp(in_db, 0, 24),
               before = in_db - gain, after = db(thr * post);
  DAW_DEVICE *rack = NULL;
  const int several = fabs(before) > UNITY_DB || fabs(after) > UNITY_DB;
  DAW_CHAIN *c = several ? rack_chain(b, ch, &rack) : ch;
  if (several && fabs(before) > UNITY_DB && !utility(b, c, before)) {
    return NULL;
  }
  DAW_DEVICE *l = add(b, c, "daw.limiter");
  if (!l) {
    return NULL;
  }
  set(l, "gain", gain);
  set(l, "ceiling", 0);
  set(l, "release", clamp(rel * 1000, 1, 1000));
  if (several && fabs(after) > UNITY_DB && !utility(b, c, after)) {
    return NULL;
  }
  b->made = !several                   ? "our limiter"
            : fabs(before) <= UNITY_DB ? "our limiter, a Utility after it"
            : fabs(after) <= UNITY_DB  ? "our limiter, a Utility before it"
                                       : "our limiter between two Utilities";
  return several ? rack : l;
}

/* Kilohearts' distortion types as our curves (shape.h's order: soft,
 * hard, fold, tube), -1 none of them */
static int curve_of(const char *type) {
  static const struct {
    const char *type;
    int curve;
  } CURVES[] = {
      {"saturate", 0}, {"hardclip", 1}, {"foldback", 2}, {"overdrive", 3}};
  for (size_t i = 0; i < sizeof CURVES / sizeof *CURVES; i++) {
    if (!strcmp(type, CURVES[i].type)) {
      return CURVES[i].curve;
    }
  }
  return -1;
}

static DAW_DEVICE *distortion(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                              const CTUI_JSON *m) {
  const char *type = daw_khs_str(m, "type", "saturate");
  int curve = curve_of(type);
  if (curve < 0) {
    report(b, "a Distortion's %s: the soft curve", type);
    curve = 0;
  }
  const double drive = db(daw_khs_num(m, "drive", 1));
  static const char *const LEFT[] = {"bias", "spread", "dynamics"};
  for (size_t i = 0; i < sizeof LEFT / sizeof *LEFT; i++) {
    if (daw_khs_num(m, LEFT[i], 0) != 0) {
      report(b, "a Distortion's %s: left out", LEFT[i]);
    }
  }
  if (!daw_khs_bool(m, "dc_filter", 1)) {
    report(b, "a Distortion's DC filter off: ours always filters");
  }
  DAW_DEVICE *rack = NULL;
  const int under = drive < -UNITY_DB;
  DAW_CHAIN *c = under ? rack_chain(b, ch, &rack) : ch;
  if (under && !utility(b, c, drive)) {
    return NULL;
  }
  DAW_DEVICE *s = add(b, c, "daw.saturator");
  if (!s) {
    return NULL;
  }
  if (drive > 36) {
    report(b, "a Distortion's drive of %.1f dB: held to our 36", drive);
  }
  set(s, "drive", clamp(drive, 0, 36));
  set(s, "curve", curve);
  set(s, "output", 0);
  set(s, "dry/wet", clamp(daw_khs_num(m, "mix", 1), 0, 1) * 100);
  b->made = under ? "our saturator, a Utility before it" : "our saturator";
  return under ? rack : s;
}

DAW_DEVICE *daw_khs_build(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                          const CTUI_JSON *model) {
  static const struct {
    const char *type;
    DAW_DEVICE *(*make)(DAW_KHS_BUILD *, DAW_CHAIN *, const CTUI_JSON *);
  } MAKERS[] = {
      {"disperser", disperser},
      {"limiter", limiter},
      {"distortion", distortion},
  };
  const char *type = daw_khs_str(model, "$type", "");
  for (size_t i = 0; i < sizeof MAKERS / sizeof *MAKERS; i++) {
    if (!strcmp(type, MAKERS[i].type)) {
      DAW_DEVICE *d = MAKERS[i].make(b, ch, model);
      if (d && !daw_khs_enabled(model)) {
        d->bypass = 1;
      }
      return d;
    }
  }
  return NULL;
}
