#include "khs_build.h"

#include "engine/device.h"
#include "khs.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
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

/* a Convolver's impulse: the factory's by its path (["factory", ...]),
 * or the member its zip carries (resource.path), kept beside; NULL
 * reported */
static DAW_SAMPLE *impulse(DAW_KHS_BUILD *b, const CTUI_JSON *m) {
  const CTUI_JSON *data = ctui_json_get(ctui_json_get(m, "sample"), "data");
  const CTUI_JSON *path = ctui_json_get(data, "path");
  const char *member =
      daw_khs_str(ctui_json_get(data, "resource"), "path", NULL);
  char rel[1024] = "", err[300] = "";
  if (path && path->type == CTUI_JSON_ARRAY && path->count > 1 &&
      !strcmp(ctui_json_str(&path->items[0], ""), "factory")) {
    size_t at = 0;
    for (int i = 1; i < path->count && at < sizeof rel; i++) {
      const char *part = ctui_json_str(&path->items[i], "");
      if (!part[0] || strchr(part, '/') || !strcmp(part, "..")) {
        report(b, "a Convolver's impulse path unreadable: left a placeholder");
        return NULL;
      }
      at += (size_t)snprintf(rel + at, sizeof rel - at, "%s%s",
                             i > 1 ? "/" : "", part);
    }
    if (at >= sizeof rel) {
      report(b, "a Convolver's impulse path too long: left a placeholder");
      return NULL;
    }
    DAW_SAMPLE *s = b->impulse(b->files, b->p, rel, 1, err, sizeof err);
    if (!s) {
      report(b,
             "a Convolver's impulse not found (factory/%s): left a "
             "placeholder",
             rel);
    }
    return s;
  }
  if (member && member[0]) {
    size_t n = 0;
    char *bytes = b->state ? daw_khs_member(b->state, member, 256u << 20, &n,
                                            err, sizeof err)
                           : NULL;
    char name[600];
    snprintf(name, sizeof name, "%s %s", b->name, member);
    for (char *c = name; *c; c++) {
      *c = *c == '/' || (unsigned char)*c < 0x20 ? '_' : *c;
    }
    char *file = bytes ? b->keep(b->files, name, bytes, n) : NULL;
    free(bytes);
    DAW_SAMPLE *s =
        file ? b->impulse(b->files, b->p, file, 0, err, sizeof err) : NULL;
    free(file);
    if (!s) {
      report(b, "a Convolver's own impulse (%s): %s: left a placeholder",
             member, err[0] ? err : "not kept");
    }
    return s;
  }
  report(b, "a Convolver without an impulse: left a placeholder");
  return NULL;
}

static DAW_DEVICE *convolver(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                             const CTUI_JSON *m) {
  if (!b->impulse || !b->keep || !b->p) {
    return NULL;
  }
  DAW_SAMPLE *s = impulse(b, m);
  if (!s) {
    return NULL;
  }
  DAW_DEVICE *d = add(b, ch, "daw.convolver");
  if (!d) {
    return NULL;
  }
  d->data = s;
  const double a = clamp(daw_khs_num(m, "trim_start", 0), 0, 1),
               e = clamp(daw_khs_num(m, "trim_end", 1), 0, 1),
               size = daw_khs_num(m, "size", 1);
  set(d, "start", a * 100);
  set(d, "end", e * 100);
  if (size * 100 < 25 || size * 100 > 400) {
    report(b, "a Convolver's size of %.0f %%: held to our 25 .. 400 %%",
           size * 100);
  }
  set(d, "stretch", clamp(size * 100, 25, 400));
  /* the fades: shares of the trimmed impulse as it's heard */
  const double span_ms = s->rate
                             ? (e > a ? e - a : 0) * (double)s->frame_count /
                                   s->rate * clamp(size, 0.25, 4) * 1000
                             : 0;
  const double fade_in = clamp(daw_khs_num(m, "fade_in", 0), 0, 1) * span_ms;
  if (fade_in > 1000) {
    report(b, "a Convolver's fade in of %.0f ms: held to our 1000", fade_in);
  }
  set(d, "attack", clamp(fade_in, 0, 1000));
  set(d, "fade out", clamp(daw_khs_num(m, "fade_out", 0), 0, 1) * 100);
  set(d, "reverse", daw_khs_bool(m, "reverse", 0));
  set(d, "feedback", clamp(daw_khs_num(m, "feedback", 0), -1, 1) * 100);
  const CTUI_JSON *pre = ctui_json_get(m, "pre_delay");
  if (strcmp(daw_khs_str(pre, "sync_mode", "time"), "time") != 0) {
    report(b, "a Convolver's pre-delay synced: its time taken");
  }
  const double pre_ms = daw_khs_num(pre, "time", 0) * 1000;
  if (pre_ms > 250) {
    report(b, "a Convolver's pre-delay of %.0f ms: held to our 250", pre_ms);
  }
  set(d, "predelay", clamp(pre_ms, 0, 250));
  set(d, "dry/wet", clamp(daw_khs_num(m, "mix", 1), 0, 1) * 100);
  if (daw_khs_num(m, "tone", 0) != 0) {
    report(b, "a Convolver's tone: left out");
  }
  b->made = "our convolver";
  return d;
}

typedef struct {
  const char *type;
  DAW_DEVICE *(*make)(DAW_KHS_BUILD *, DAW_CHAIN *, const CTUI_JSON *);
} MAKER;

static const MAKER MAKERS[] = {
    {"disperser", disperser},
    {"limiter", limiter},
    {"distortion", distortion},
    {"convolver", convolver},
};

static const MAKER *maker(const char *type) {
  for (size_t i = 0; type && i < sizeof MAKERS / sizeof *MAKERS; i++) {
    if (!strcmp(type, MAKERS[i].type)) {
      return &MAKERS[i];
    }
  }
  return NULL;
}

int daw_khs_buildable(const char *type) { return maker(type) != NULL; }

DAW_DEVICE *daw_khs_build(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                          const CTUI_JSON *model) {
  const MAKER *mk = maker(daw_khs_str(model, "$type", ""));
  DAW_DEVICE *d = mk ? mk->make(b, ch, model) : NULL;
  if (d && !daw_khs_enabled(model)) {
    d->bypass = 1;
  }
  return d;
}
