#include "khs_build.h"

#include "engine/control.h"
#include "engine/device.h"
#include "engine/updown.h"
#include "khs.h"
#include "json/buf.h"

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
  set(d, "tone", clamp(daw_khs_num(m, "tone", 0), -1, 1) * 100);
  b->made = "our convolver";
  return d;
}

static DAW_DEVICE *gain(DAW_KHS_BUILD *b, DAW_CHAIN *ch, const CTUI_JSON *m) {
  DAW_DEVICE *u = utility(b, ch, db(daw_khs_num(m, "gain", 1)));
  b->made = "our Utility";
  return u;
}

/* Dynamics' ratios are stored as slopes beyond each threshold (dB out a
 * dB in): ours as ratios -- above 1 / s, below 1 / s too (under 1: an
 * expansion) --, a slope of about 0 our knob's top, infinity */
static double high_ratio(double s) {
  return s <= 1.0 / DAW_UPDOWN_RATIO_MAX
             ? DAW_UPDOWN_RATIO_MAX
             : clamp(1 / s, 1, DAW_UPDOWN_RATIO_MAX);
}

static double low_ratio(double s) {
  return s <= 1.0 / DAW_UPDOWN_RATIO_MAX
             ? DAW_UPDOWN_RATIO_MAX
             : clamp(1 / s, 1.0 / DAW_UPDOWN_RATIO_MAX, DAW_UPDOWN_RATIO_MAX);
}

/* a value of a Dynamics' set into our lo..hi, what's past reported */
static void held(DAW_KHS_BUILD *b, DAW_DEVICE *d, const char *name, double v,
                 double lo, double hi, const char *unit) {
  if (v < lo || v > hi) {
    report(b, "a Dynamics' %s of %g%s: held to our %g .. %g", name, v, unit, lo,
           hi);
  }
  set(d, name, clamp(v, lo, hi));
}

/* attack and release taken as ms (a guess: Kilohearts' other times are
 * seconds, but Dynamics' sit at 0.2 .. 3, its defaults 1 -- the FL VM to
 * settle); RMS (Kilohearts has no detector to choose) */
static DAW_DEVICE *dynamics(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                            const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.dynamics");
  if (!d) {
    return NULL;
  }
  held(b, d, "in gain", daw_khs_num(m, "in_gain", 0), -24, 24, " dB");
  held(b, d, "out gain", daw_khs_num(m, "out_gain", 0), -24, 24, " dB");
  held(b, d, "low threshold", daw_khs_num(m, "low_threshold", -40), -80, 0,
       " dB");
  held(b, d, "high threshold", daw_khs_num(m, "high_threshold", -20), -80, 0,
       " dB");
  set(d, "low ratio", low_ratio(daw_khs_num(m, "low_ratio", 1)));
  set(d, "high ratio", high_ratio(daw_khs_num(m, "high_ratio", 1)));
  held(b, d, "knee", daw_khs_num(m, "knee", 0), 0, 24, " dB");
  held(b, d, "attack", daw_khs_num(m, "attack", 1), 0.1, 1000, " ms");
  held(b, d, "release", daw_khs_num(m, "release", 1), 0.1, 3000, " ms");
  set(d, "mix", clamp(daw_khs_num(m, "mix", 1), 0, 1) * 100);
  b->made = "our Dynamics";
  return d;
}

/* --- the containers (v4a) -------------------------------------------------
 */

/* the lanes a container has at most (Kilohearts' 7), a Multipass' bands
 * among them, and how deep containers nest before the rest is left
 * placeholders (the user's projects: 3; ctui's JSON reads about 9) */
#define LANES 7
#define BANDS 5
#define DEPTH 6

/* a gain as the rack's (dB; what's past it reported) */
static double rack_db(DAW_KHS_BUILD *b, double g) {
  const double d = db(g > 0 ? g : 0);
  if (d > 24) {
    report(b, "a gain of %.1f dB: held to the rack's +24", d);
  }
  return clamp(d, -70, 24);
}

/* where devices mixed at mix with what came in, at gain and pan, go: ch
 * itself at unity (unless forced), else a rack's one chain named name
 * (panned pan), the rack's own dry / wet and gain at mix and gain --
 * *wrap the rack; NULL out of memory */
static DAW_CHAIN *mixed(DAW_KHS_BUILD *b, DAW_CHAIN *ch, const char *name,
                        double mix, double g, double pan, int force,
                        DAW_DEVICE **wrap) {
  *wrap = NULL;
  mix = clamp(mix, 0, 1);
  pan = clamp(pan, -1, 1);
  if (!force && mix == 1 && g == 1 && pan == 0) {
    return ch;
  }
  DAW_DEVICE *r = add(b, ch, DAW_EFFECT_RACK);
  DAW_CHAIN *w = r ? daw_rack_add_chain(r, name) : NULL;
  if (!w) {
    b->failed = 1;
    return NULL;
  }
  w->mixer.pan = (float)pan;
  r->params[DAW_RACK_MIX] = (float)(mix * 100);
  r->params[DAW_RACK_GAIN] = (float)rack_db(b, g);
  *wrap = r;
  return w;
}

/* --- the containers' modulations (v4b) ------------------------------------
 */

/* a snap-in made: its instance id, its model, a nested one's proxy, and
 * the device made of it (a container: its outer rack) -- what a
 * container's modulations name */
typedef struct {
  const char *id;
  const CTUI_JSON *model, *proxy;
  DAW_DEVICE *d;
} MADE;

typedef struct {
  MADE *v;
  size_t n, cap;
} MADES;

static void made_add(DAW_KHS_BUILD *b, const char *id, const CTUI_JSON *m,
                     const CTUI_JSON *proxy, DAW_DEVICE *d) {
  MADES *l = b->made_list;
  if (!l || !id) {
    return;
  }
  if (l->n == l->cap) {
    const size_t cap = l->cap ? 2 * l->cap : 16;
    MADE *v = realloc(l->v, cap * sizeof *v);
    if (!v) {
      b->failed = 1;
      return;
    }
    l->v = v;
    l->cap = cap;
  }
  l->v[l->n++] = (MADE){id, m, proxy, d};
}

static const MADE *made_find(const MADES *l, const char *id) {
  for (size_t i = 0; id && i < l->n; i++) {
    if (!strcmp(l->v[i].id, id)) {
      return &l->v[i];
    }
  }
  return NULL;
}

/* d, or the first of id inside its rack (a made module's devices round
 * it: a Utility before a saturator) */
static DAW_DEVICE *device_in(DAW_DEVICE *d, const char *id) {
  if (!d || !strcmp(d->type->id, id)) {
    return d;
  }
  for (size_t k = 0; k < d->n_chains; k++) {
    for (size_t i = 0; i < d->chains[k]->n_devices; i++) {
      DAW_DEVICE *in = device_in(d->chains[k]->devices[i], id);
      if (in) {
        return in;
      }
    }
  }
  return NULL;
}

/* how Kilohearts' knob for a parameter travels (guessed past mix and the
 * macros: the FL VM to settle) and what ours takes of it -- LIN: lo..hi
 * in its unit; DB: a gain, in dB; LOG: lo..hi evenly in octaves; HI_RATIO
 * a slope (1 - n)^2, 1:1 at 0 and infinity at 1 (the corpus' "Comp"
 * macros sweep 1:1 .. 30:1 over 0.81 of it, as this says); LO_RATIO the
 * same either side of the middle: up to infinity over it, an
 * expansion's 1 / (2n)^2 under it */
enum { LIN, DB, LOG, HI_RATIO, LO_RATIO };
typedef struct {
  const char *type, *param; /* Kilohearts' module and parameter */
  const char *dev, *ours;   /* our device and its parameter */
  int scale;
  double lo, hi, times; /* ours = its value * times (DB: in dB) */
} KNOB;

static const KNOB KNOBS[] = {
    {"gain", "gain", "daw.utility", "gain", DB, -36, 36, 1},
    {"distortion", "mix", "daw.saturator", "dry/wet", LIN, 0, 1, 100},
    {"convolver", "mix", "daw.convolver", "dry/wet", LIN, 0, 1, 100},
    {"dynamics", "in_gain", "daw.dynamics", "in gain", LIN, -24, 24, 1},
    {"dynamics", "out_gain", "daw.dynamics", "out gain", LIN, -24, 24, 1},
    {"dynamics", "low_threshold", "daw.dynamics", "low threshold", LIN, -60, 0,
     1},
    {"dynamics", "high_threshold", "daw.dynamics", "high threshold", LIN, -60,
     0, 1},
    {"dynamics", "low_ratio", "daw.dynamics", "low ratio", LO_RATIO, 0, 1, 1},
    {"dynamics", "high_ratio", "daw.dynamics", "high ratio", HI_RATIO, 0, 1, 1},
    {"dynamics", "knee", "daw.dynamics", "knee", LIN, 0, 24, 1},
    {"dynamics", "attack", "daw.dynamics", "attack", LOG, 0.1, 1000, 1},
    {"dynamics", "release", "daw.dynamics", "release", LOG, 0.1, 1000, 1},
    {"dynamics", "mix", "daw.dynamics", "mix", LIN, 0, 1, 100},
};

/* where Kilohearts' knob sits (0..1) at its stored value v */
static double knob_pos(const KNOB *k, double v) {
  switch (k->scale) {
  case DB:
    return (db(v) - k->lo) / (k->hi - k->lo);
  case LOG:
    return log(clamp(v, k->lo, k->hi) / k->lo) / log(k->hi / k->lo);
  case HI_RATIO:
    return 1 - sqrt(clamp(v, 0, 1));
  case LO_RATIO:
    return v <= 1 ? 1 - 0.5 * sqrt(v > 0 ? v : 0) : 0.5 / sqrt(v);
  default:
    return (v - k->lo) / (k->hi - k->lo);
  }
}

/* ours at the knob's n */
static double knob_ours(const KNOB *k, double n) {
  switch (k->scale) {
  case LOG:
    return k->lo * pow(k->hi / k->lo, n) * k->times;
  case HI_RATIO:
    return high_ratio((1 - n) * (1 - n));
  case LO_RATIO:
    return low_ratio(n >= 0.5 ? (2 - 2 * n) * (2 - 2 * n)
                     : n > 0  ? 1 / (4 * n * n)
                              : 1e9);
  default: /* LIN, DB */
    return (k->lo + n * (k->hi - k->lo)) * k->times;
  }
}

/* a modulated knob resolved: our device and parameter, its knob's
 * travel, and where it sits */
typedef struct {
  DAW_DEVICE *d;
  uint32_t param;
  KNOB k;
  double base;
} TARGET;

static int resolve(const MADE *t, const char *path, TARGET *out) {
  const char *type = daw_khs_str(t->model, "$type", "");
  const DAW_KHS_MODULE *mod = daw_khs_module(type);
  if (mod && mod->kind == DAW_KHS_CONTAINER && t->proxy) {
    int k;
    char rest[32];
    if (!strcmp(path, "mix")) {
      *out = (TARGET){t->d,
                      DAW_RACK_MIX,
                      {.scale = LIN, .hi = 1, .times = 100},
                      daw_khs_num(t->proxy, "mix", 1)};
      return 1;
    }
    if (sscanf(path, "macro_modulation_sources/%d/%31s", &k, rest) == 2 &&
        k >= 0 && k < DAW_MACROS && !strcmp(rest, "macro_value")) {
      const CTUI_JSON *src =
          ctui_json_get(t->proxy, "macro_modulation_sources");
      const double v = src && src->type == CTUI_JSON_ARRAY && k < src->count
                           ? daw_khs_num(&src->items[k], "macro_value", 0)
                           : 0;
      *out = (TARGET){
          t->d, DAW_RACK_MACRO(k), {.scale = LIN, .hi = 1, .times = 127}, v};
      return 1;
    }
    return 0;
  }
  for (size_t i = 0; i < sizeof KNOBS / sizeof *KNOBS; i++) {
    const KNOB *k = &KNOBS[i];
    DAW_DEVICE *d = !strcmp(type, k->type) && !strcmp(path, k->param)
                        ? device_in(t->d, k->dev)
                        : NULL;
    const int at = d ? daw_param_index(d->type, k->ours) : -1;
    if (at >= 0) {
      *out = (TARGET){d, (uint32_t)at, *k, daw_khs_num(t->model, path, 0)};
      return 1;
    }
  }
  return 0;
}

/* where the knob is, its travel moved by delta (0..1, clamped), as ours */
static float ours_at(const TARGET *t, double delta) {
  return (float)knob_ours(&t->k, clamp(knob_pos(&t->k, t->base) + delta, 0, 1));
}

/* a macro's source at its 0 and its 1 (Kilohearts' range modes:
 * unipolar 0..1, bipolar -1..1, inverted 1..0) */
static void source_ends(const CTUI_JSON *macro, double *at0, double *at1) {
  const char *mode = daw_khs_str(macro, "range_mode", "unipolar");
  *at0 = !strcmp(mode, "bipolar") ? -1 : !strcmp(mode, "inverted") ? 1 : 0;
  *at1 = !strcmp(mode, "inverted") ? 0 : 1;
}

/* the i-th entry of an item_path's entries, "" none */
static const char *entry(const CTUI_JSON *path, int i) {
  const CTUI_JSON *e = ctui_json_get(path, "entries");
  return e && e->type == CTUI_JSON_ARRAY && i < e->count
             ? ctui_json_str(&e->items[i], "")
             : "";
}

/* an item_path's entries joined by '/' into out */
static void joined(const CTUI_JSON *path, char *out, size_t cap) {
  const CTUI_JSON *e = ctui_json_get(path, "entries");
  size_t at = 0;
  out[0] = '\0';
  for (int i = 0; e && e->type == CTUI_JSON_ARRAY && i < e->count; i++) {
    at += (size_t)snprintf(out + at, at < cap ? cap - at : 0, "%s%s",
                           i ? "/" : "", ctui_json_str(&e->items[i], ""));
  }
}

/* one modulation of the container onto rack (its outer rack) */
static void modulation(DAW_KHS_BUILD *b, DAW_DEVICE *rack, const CTUI_JSON *m,
                       const MADES *made, const CTUI_JSON *md) {
  const CTUI_JSON *tg = ctui_json_get(md, "target");
  const CTUI_JSON *src = ctui_json_get(ctui_json_get(md, "source"), "path");
  const char *from = entry(src, 0);
  if (!strcmp(from, "modulators")) {
    const CTUI_JSON *mods = ctui_json_get(m, "modulators");
    const int k = atoi(entry(src, 1));
    const CTUI_JSON *mod =
        mods && mods->type == CTUI_JSON_ARRAY && k >= 0 && k < mods->count
            ? &mods->items[k]
            : NULL;
    report(b, "a modulator's (%s) route: left out",
           daw_khs_str(mod, "type", "unknown"));
    return;
  }
  const CTUI_JSON *macros = ctui_json_get(m, "macros");
  const int k = atoi(entry(src, 1));
  if (strcmp(from, "macros") || !macros || macros->type != CTUI_JSON_ARRAY ||
      k < 0 || k >= macros->count || k >= DAW_MACROS) {
    report(b, "a modulation from %s: left out", from[0] ? from : "nowhere");
    return;
  }
  if (!ctui_json_get(tg, "path")) {
    report(b, "a macro on another modulation's depth: left out");
    return;
  }
  char path[128];
  joined(ctui_json_get(tg, "path"), path, sizeof path);
  const MADE *t = made_find(made, daw_khs_str(tg, "module", NULL));
  TARGET to;
  if (!t || !resolve(t, path, &to)) {
    const DAW_KHS_MODULE *mod =
        t ? daw_khs_module(daw_khs_str(t->model, "$type", "")) : NULL;
    const char *name = mod ? mod->name : "snap-in";
    const size_t len = strlen(name);
    if (!t) {
      report(b, "a macro on the container's %s: left out",
             path[0] ? path : "?");
    } else {
      report(b, "a macro on a %s%s %s: left out", name,
             len && name[len - 1] == 's' ? "'" : "'s", path);
    }
    return;
  }
  if (!b->p) {
    return;
  }
  DAW_DEVICE *already = NULL;
  if (daw_macro_of(b->p, to.d->id, to.param, &already)) {
    report(b, "a second macro on a %s: the first kept",
           to.d->type->params[to.param].name);
    return;
  }
  double at0, at1;
  source_ends(&macros->items[k], &at0, &at1);
  const double amount = daw_khs_num(md, "amount", 0);
  DAW_MACRO_MAP *mp = daw_macro_map(b->p, rack, (uint32_t)k, to.d, to.param);
  if (!mp) {
    report(b, "a macro on a %s: ours can't be moved so",
           to.d->type->params[to.param].name);
    return;
  }
  mp->min = ours_at(&to, amount * at0);
  mp->max = ours_at(&to, amount * at1);
}

/* the container's (m, built as rack) macros onto ours: its modulations
 * as their mappings, then their values -- a nested one's its proxy's --
 * moving what they map */
static void macros_of(DAW_KHS_BUILD *b, DAW_DEVICE *rack, const CTUI_JSON *m,
                      const CTUI_JSON *proxy, const MADES *made) {
  const CTUI_JSON *g = ctui_json_get(m, "globals");
  const CTUI_JSON *mods = ctui_json_get(g, "modulations");
  if (mods && mods->type == CTUI_JSON_ARRAY) {
    const double n = daw_khs_num(g, "numModulations", mods->count);
    for (int i = 0; i < mods->count && i < n && !b->failed; i++) {
      const CTUI_JSON *md = &mods->items[i];
      if (daw_khs_bool(md, "enabled", 1)) {
        modulation(b, rack, m, made, md);
      }
    }
  }
  const CTUI_JSON *macros = ctui_json_get(m, "macros");
  const CTUI_JSON *src = ctui_json_get(proxy, "macro_modulation_sources");
  for (int k = 0; k < DAW_MACROS; k++) {
    const CTUI_JSON *v =
        src && src->type == CTUI_JSON_ARRAY && k < src->count ? &src->items[k]
        : macros && macros->type == CTUI_JSON_ARRAY && k < macros->count
            ? &macros->items[k]
            : NULL;
    const double x =
        clamp(daw_khs_num(v, src ? "macro_value" : "value", 0), 0, 1) * 127;
    if (b->p) {
      daw_control_move(b->p, rack, DAW_RACK_MACRO(k), (float)x, NULL, NULL);
    } else {
      rack->params[DAW_RACK_MACRO(k)] = (float)x;
    }
  }
}

/* a snap-in we've no device for (or whose couldn't be made): a
 * placeholder, its model kept as a file */
static DAW_DEVICE *placeholder(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                               const CTUI_JSON *m, const char *type_id) {
  const char *type = daw_khs_str(m, "$type", "");
  const DAW_KHS_MODULE *mod = daw_khs_module(type);
  const char *name = mod ? mod->name : type[0] ? type : "an unknown snap-in";
  const char *a = strchr("AEIOU", name[0]) && name[0] ? "an" : "a";
  if (daw_khs_buildable(type)) {
    report(b, "%s %s inside: a placeholder", a, name);
  } else {
    report(b, "%s %s inside: none of our devices for it yet, a placeholder", a,
           name);
  }
  DAW_PLUGIN *pl = b->p ? daw_plugin_add(b->p, "kilohearts", name, "Kilohearts",
                                         type_id ? type_id : type)
                        : NULL;
  DAW_DEVICE *d = pl ? add(b, ch, "daw.missing") : NULL;
  if (!d) {
    b->failed = 1;
    return NULL;
  }
  d->data = pl;
  if (b->keep && m) {
    CTUI_BUF buf = {0};
    ctui_json_write(&buf, m);
    char file[200];
    snprintf(file, sizeof file, "Kilohearts %s.json", name);
    pl->state = buf.s ? b->keep(b->files, file, buf.s, buf.len) : NULL;
    free(buf.s);
  }
  b->placeholders++;
  return d;
}

/* lane's snap-in i at the end of ch -- a container nested at its
 * proxy's mix and gain --, bypassed with bypass, recorded for the
 * container's modulations; NULL none */
static DAW_DEVICE *snapin(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                          const CTUI_JSON *lane, size_t i, int bypass) {
  const CTUI_JSON *proxy, *m = daw_khs_snapin(lane, i, &proxy);
  const CTUI_JSON *e = daw_khs_snapin_entry(lane, i);
  const char *type_id = daw_khs_str(e, "type_id", NULL);
  if (!m) {
    report(b, "a snap-in unreadable: left out");
    return NULL;
  }
  const DAW_KHS_MODULE *mod = daw_khs_module(daw_khs_str(m, "$type", ""));
  const int box = mod && mod->kind == DAW_KHS_CONTAINER;
  DAW_DEVICE *d = NULL;
  if (mod && mod->kind != DAW_KHS_INSTRUMENT && (!box || b->depth < DEPTH)) {
    b->depth++;
    b->proxy = box ? proxy : NULL;
    d = daw_khs_build(b, ch, m);
    b->proxy = NULL;
    b->depth--;
  } else if (box) {
    report(b, "containers nested past %d deep: the rest placeholders", DEPTH);
  }
  if (d) {
    b->ours += !box;
  } else if (!b->failed) {
    d = placeholder(b, ch, m, type_id);
  }
  if (d && bypass) {
    d->bypass = 1;
  }
  if (d) {
    made_add(b, daw_khs_str(e, "instance_id", NULL), m, box ? proxy : NULL, d);
  }
  return d;
}

static void snapins(DAW_KHS_BUILD *b, DAW_CHAIN *ch, const CTUI_JSON *lane,
                    int bypass) {
  for (size_t i = 0; i < daw_khs_snapins(lane) && !b->failed; i++) {
    snapin(b, ch, lane, i, bypass);
  }
}

/* lane into c, a rack's chain: its gain and pan c's, its mix through a
 * Dry / Wet rack in it; off muting c, solo soloing it; muted, its
 * snap-ins bypassed and its mixing too */
static void lane_chain(DAW_KHS_BUILD *b, DAW_CHAIN *c, const CTUI_JSON *lane) {
  const int mute = daw_khs_bool(lane, "mute", 0);
  c->mixer.mute = !daw_khs_bool(lane, "enabled", 1);
  c->mixer.solo = daw_khs_bool(lane, "solo", 0);
  DAW_CHAIN *in = c;
  if (!mute) {
    const double g = daw_khs_num(lane, "gain", 1);
    c->mixer.volume = (float)(g > 0 ? g : 0);
    c->mixer.pan = (float)clamp(daw_khs_num(lane, "pan", 0), -1, 1);
    DAW_DEVICE *wrap;
    in = mixed(b, c, "Wet", daw_khs_num(lane, "mix", 1), 1, 0, 0, &wrap);
  }
  if (in) {
    snapins(b, in, lane, mute);
  }
}

/* lane in series at the end of ch: round a rack where it isn't at unity */
static void lane_serial(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                        const CTUI_JSON *lane) {
  const int off = !daw_khs_bool(lane, "enabled", 1);
  if (off && daw_khs_snapins(lane)) {
    report(b, "a lane off in series: passed through");
  }
  if (daw_khs_bool(lane, "solo", 0)) {
    report(b, "a lane soloed in series: heard as the rest");
  }
  if (off || daw_khs_bool(lane, "mute", 0)) {
    snapins(b, ch, lane, 1);
    return;
  }
  DAW_DEVICE *wrap;
  DAW_CHAIN *in = mixed(b, ch, "Lane", daw_khs_num(lane, "mix", 1),
                        daw_khs_num(lane, "gain", 1),
                        daw_khs_num(lane, "pan", 0), 0, &wrap);
  if (in) {
    snapins(b, in, lane, 0);
  }
}

/* a container's outer rack (*rack) at the end of ch: the chain its lanes
 * go into, at its master's gain and mix -- a nested one's its proxy's
 * (b->proxy, taken: the two are one knob, mirrored); NULL out of memory */
static DAW_CHAIN *outer(DAW_KHS_BUILD *b, DAW_CHAIN *ch, const CTUI_JSON *m,
                        const char *name, DAW_DEVICE **rack,
                        const CTUI_JSON **proxy) {
  *proxy = b->proxy;
  b->proxy = NULL;
  const CTUI_JSON *mix = *proxy ? *proxy : ctui_json_get(m, "master");
  size_t n = daw_khs_lanes(m);
  if (n > LANES) {
    report(b, "%zu lanes: those past %d left out", n, LANES);
  }
  return mixed(b, ch, name, daw_khs_num(mix, "mix", 1),
               daw_khs_num(mix, "gain", 1), 0, 1, rack);
}

/* a container's snap-ins recorded while its lanes are built (*was: the
 * outer one's), then its macros; the list let go */
static void begin(DAW_KHS_BUILD *b, MADES *l, void **was) {
  memset(l, 0, sizeof *l);
  *was = b->made_list;
  b->made_list = l;
}

static void end(DAW_KHS_BUILD *b, MADES *l, void *was, DAW_DEVICE *rack,
                const CTUI_JSON *m, const CTUI_JSON *proxy) {
  b->made_list = was;
  if (rack && !b->failed) {
    macros_of(b, rack, m, proxy, l);
  }
  free(l->v);
}

static void said(DAW_KHS_BUILD *b, const char *what, int ours0, int held0) {
  const int ours = b->ours - ours0, held = b->placeholders - held0;
  snprintf(b->said, sizeof b->said, "our rack, %s: %d snap-in%s ours%s", what,
           ours, ours == 1 ? "" : "s",
           held ? held == 1 ? ", 1 placeholder" : ", placeholders" : "");
  if (held > 1) {
    snprintf(b->said + strlen(b->said), sizeof b->said - strlen(b->said),
             " (%d)", held);
  }
  b->made = b->said;
}

static DAW_DEVICE *multipass(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                             const CTUI_JSON *m) {
  const int ours0 = b->ours, held0 = b->placeholders;
  DAW_DEVICE *rack;
  const CTUI_JSON *proxy;
  DAW_CHAIN *c = outer(b, ch, m, "Multipass", &rack, &proxy);
  const size_t n = daw_khs_lanes(m);
  if (!c) {
    return NULL;
  }
  MADES made;
  void *was;
  begin(b, &made, &was);
  if (n > BANDS) {
    lane_serial(b, c, daw_khs_lane(m, BANDS));
  }
  DAW_DEVICE *bands = add(b, c, DAW_EFFECT_RACK);
  if (!bands) {
    end(b, &made, was, NULL, m, proxy);
    return NULL;
  }
  bands->split = DAW_RACK_BANDS;
  double lo = 20;
  for (int k = 0; k < BANDS - 1; k++) {
    char key[32];
    snprintf(key, sizeof key, "split_%d_frequency", k + 1);
    /* each above the one before: ours split in order */
    lo = clamp(daw_khs_num(m, key, lo), lo, 20000);
    bands->params[DAW_RACK_SPLIT(k)] = (float)lo;
  }
  for (size_t k = 0; k < n && k < BANDS && !b->failed; k++) {
    char name[16];
    snprintf(name, sizeof name, "Band %zu", k + 1);
    DAW_CHAIN *band = daw_rack_add_chain(bands, name);
    if (!band) {
      b->failed = 1;
      break;
    }
    lane_chain(b, band, daw_khs_lane(m, k));
  }
  if (n > BANDS + 1 && !b->failed) {
    lane_serial(b, c, daw_khs_lane(m, BANDS + 1));
  }
  end(b, &made, was, rack, m, proxy);
  said(b, "its bands", ours0, held0);
  return b->failed ? NULL : rack;
}

static DAW_DEVICE *snap_heap(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                             const CTUI_JSON *m) {
  const int ours0 = b->ours, held0 = b->placeholders;
  DAW_DEVICE *rack;
  const CTUI_JSON *proxy;
  DAW_CHAIN *c = outer(b, ch, m, "Snap Heap", &rack, &proxy);
  size_t n = daw_khs_lanes(m);
  MADES made;
  void *was;
  begin(b, &made, &was);
  n = n < LANES ? n : LANES;
  for (size_t l = 0; c && l < n && !b->failed;) {
    /* routing_k links lane k (1-based) with lane k + 1 */
    size_t g = l;
    for (;;) {
      char key[16];
      snprintf(key, sizeof key, "routing_%zu", g + 1);
      if (g + 1 >= n || !daw_khs_bool(m, key, 0)) {
        break;
      }
      g++;
    }
    if (g == l) {
      lane_serial(b, c, daw_khs_lane(m, l));
    } else {
      DAW_DEVICE *par = add(b, c, DAW_EFFECT_RACK);
      for (size_t k = l; par && k <= g && !b->failed; k++) {
        char name[16];
        snprintf(name, sizeof name, "Lane %zu", k + 1);
        DAW_CHAIN *lane = daw_rack_add_chain(par, name);
        if (!lane) {
          b->failed = 1;
          break;
        }
        lane_chain(b, lane, daw_khs_lane(m, k));
      }
    }
    l = g + 1;
  }
  end(b, &made, was, c ? rack : NULL, m, proxy);
  said(b, "its lanes", ours0, held0);
  return c && !b->failed ? rack : NULL;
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
    {"gain", gain},
    {"dynamics", dynamics},
    {"multipass", multipass},
    {"micropass", snap_heap},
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
