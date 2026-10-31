#include "khs_internal.h"

#include "engine/control.h"
#include "engine/device.h"
#include "engine/effects/effects.h"
#include "engine/effects/eq3.h"
#include "engine/effects/eq8.h"
#include "engine/effects/graphiceq.h"
#include "engine/effects/phaser.h"
#include "engine/effects/pitchshift.h"
#include "engine/effects/reverser.h"
#include "engine/effects/shifter.h"
#include "engine/effects/transient.h"
#include "engine/effects/updown.h"
#include "engine/effects/utility.h"
#include "fx/shape.h"
#include "khs.h"
#include "json/buf.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265358979323846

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
      report(b, "a gain of %.1f dB: held to the Gain Tool's -70 .. +35",
             gain_db);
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
  set(l, "lookahead", 3);
  set(l, "release law", 1);
  if (several && fabs(after) > UNITY_DB && !utility(b, c, after)) {
    return NULL;
  }
  b->made = !several                   ? "our limiter"
            : fabs(before) <= UNITY_DB ? "our limiter, a Gain Tool after it"
            : fabs(after) <= UNITY_DB  ? "our limiter, a Gain Tool before it"
                                       : "our limiter between two Utilities";
  return several ? rack : l;
}

/* Kilohearts' distortion types as our curves, measured through the
 * plugin (ctui-wm's notes/vst-replace.md): Overdrive tanh, Saturate the
 * quintic, Hard Clip clipped, Sine sin(pi / 2 u) -- our fold, a sine, its
 * drive and bias times pi / 2; Foldback 2 u / (1 + u^2) and Quantize
 * (steps of drive / 8) ours nearest: the fold, the hard curve. scale: what
 * the drive and bias take; -1 none of them */
static int curve_of(const char *type, double *scale, int *near) {
  static const struct {
    const char *type;
    int curve, near;
    double scale;
  } CURVES[] = {
      {"overdrive", UDSP_SHAPE_TANH, 0, 1},
      {"saturate", UDSP_SHAPE_QUINTIC, 0, 1},
      {"hardclip", UDSP_SHAPE_HARD, 0, 1},
      {"sine", UDSP_SHAPE_FOLD, 0, 1.5707963267948966},
      {"foldback", UDSP_SHAPE_FOLD, 1, 1.5707963267948966},
      {"quantize", UDSP_SHAPE_HARD, 1, 1},
  };
  for (size_t i = 0; i < sizeof CURVES / sizeof *CURVES; i++) {
    if (!strcmp(type, CURVES[i].type)) {
      *scale = CURVES[i].scale;
      *near = CURVES[i].near;
      return CURVES[i].curve;
    }
  }
  return -1;
}

/* Kilohearts' defaults where a state leaves a knob out (its own fresh
 * instance: Overdrive, drive 2, dynamics 50 %, the DC filter on) */
static DAW_DEVICE *distortion(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                              const CTUI_JSON *m) {
  const char *type = daw_khs_str(m, "type", "overdrive");
  double scale = 1;
  int near = 0;
  int curve = curve_of(type, &scale, &near);
  if (curve < 0) {
    report(b, "a Distortion's %s: the tanh curve", type);
    curve = UDSP_SHAPE_TANH;
  } else if (near) {
    report(b, "a Distortion's %s: our %s curve, the nearest", type,
           curve == UDSP_SHAPE_FOLD ? "fold" : "hard");
  }
  const double drive = db(daw_khs_num(m, "drive", 2) * scale);
  DAW_DEVICE *s = add(b, ch, "daw.saturator");
  if (!s) {
    return NULL;
  }
  if (drive > 36 || drive < -12) {
    report(b, "a Distortion's drive of %.1f dB: held to our %s", drive,
           drive > 36 ? "36" : "-12");
  }
  set(s, "drive", clamp(drive, -12, 36));
  set(s, "curve", curve);
  set(s, "output", 0);
  set(s, "dry/wet", clamp(daw_khs_num(m, "mix", 1), 0, 1) * 100);
  set(s, "bias", clamp(daw_khs_num(m, "bias", 0) * scale, -1, 1));
  set(s, "spread", clamp(daw_khs_num(m, "spread", 0) * scale, 0, 1));
  set(s, "dynamics", clamp(daw_khs_num(m, "dynamics", 0.5), 0, 1) * 100);
  set(s, "dc filter", daw_khs_bool(m, "dc_filter", 1) ? 1 : 2);
  set(s, "oversampling", 2); /* the plugin's 4x and its filters */
  b->made = "our saturator";
  return s;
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
  /* its loudness: ours as loud as it came, the plugin's 3.5 dB under
   * that and quieter as it's stretched, its amplitude as size^-0.32, the
   * same under 60 % (measured through the plugin, 25 .. 300 %: ctui-wm's
   * notes/render-tests.md) */
  set(d, "gain", clamp(-3.5 - 6.4 * log10(clamp(size, 0.6, 4)), -36, 12));
  b->made = "our convolver";
  return d;
}

static DAW_DEVICE *gain(DAW_KHS_BUILD *b, DAW_CHAIN *ch, const CTUI_JSON *m) {
  DAW_DEVICE *u = utility(b, ch, db(daw_khs_num(m, "gain", 1)));
  b->made = "our Gain Tool";
  return u;
}

/* Bitcrush (ctui-wm's notes/render-tests.md "Kilohearts' Bitcrush"):
 * ours, its knobs in its units; the ADC and DAC qualities ours as on or
 * off (from 50 %), one in between reported */
static DAW_DEVICE *bitcrush(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                            const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.bitcrush");
  if (!d) {
    return NULL;
  }
  const double adc = daw_khs_num(m, "adc_quality", 1),
               dac = daw_khs_num(m, "dac_quality", 0);
  set(d, "rate", clamp(daw_khs_num(m, "sample_rate", 6000), 172.265625, 44100));
  set(d, "bits", clamp(daw_khs_num(m, "bit_depth", 16), 1, 16));
  set(d, "adc quality", clamp(adc, 0, 1) * 100);
  set(d, "dac quality", clamp(dac, 0, 1) * 100);
  set(d, "dither", clamp(daw_khs_num(m, "dither_amount", 0), 0, 1) * 100);
  set(d, "quantize", clamp(daw_khs_num(m, "quantize", 1), 0, 1) * 100);
  set(d, "dry/wet", clamp(daw_khs_num(m, "mix2", 1), 0, 1) * 100);
  if ((adc > 0.01 && adc < 0.99) || (dac > 0.01 && dac < 0.99)) {
    report(b, "a Bitcrush's ADC / DAC quality between off and full: ours "
              "on from 50 %%");
  }
  b->made = "our Bitcrush";
  return d;
}

/* Dynamics' ratios are stored as slopes beyond each threshold (dB out a
 * dB in): ours as ratios -- above 1 / s, below 1 / s too (under 1: an
 * expansion) --, a slope of about 0 our knob's top, infinity */
double daw_khs_high_ratio(double s) {
  return s <= 1.0 / DAW_UPDOWN_RATIO_MAX
             ? DAW_UPDOWN_RATIO_MAX
             : clamp(1 / s, 0.5, DAW_UPDOWN_RATIO_MAX);
}

double daw_khs_low_ratio(double s) {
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

/* Kilohearts' Dynamics, measured through tools/winhost (ctui-wm's
 * notes/vst-replace.md "Kilohearts' Dynamics, measured"): its attack and
 * release are multipliers (0.2 .. 5, 1 its default: 20 .. 500 %) of its
 * own times -- fitted on our power detector (the channels' mean square
 * over 3.5 ms, the level smoothed in dB) and a 2.9 ms lookahead (its 139
 * frames at 48 kHz): the attack m - 0.3 ms; the release through fitted
 * points, log-log between them (ours curves where its level falls in a
 * line, so no one power): 6.8, 31.6, 100 ms at 1, 2.24, 5 from level
 * steps, 2 ms at 0.2 from drums through the corpus' setups (which sit
 * there; a step can't tell its fast end behind the lookahead) */
#define KHS_LOOKAHEAD_MS 2.8958
double daw_khs_att_ms(double m) { return clamp(m - 0.3, 0.1, 1000); }
double daw_khs_rel_ms(double m) {
  static const double M[] = {0.2, 1, 2.236068, 5};
  static const double MS[] = {2, 6.81, 31.62, 100};
  int i = 0;
  while (i < 2 && m > M[i + 1]) {
    i++;
  }
  const double f = log(clamp(m, 0.2, 5) / M[i]) / log(M[i + 1] / M[i]);
  return clamp(MS[i] * pow(MS[i + 1] / MS[i], f), 0.1, 3000);
}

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
  set(d, "low ratio", daw_khs_low_ratio(daw_khs_num(m, "low_ratio", 1)));
  set(d, "high ratio", daw_khs_high_ratio(daw_khs_num(m, "high_ratio", 1)));
  held(b, d, "knee", daw_khs_num(m, "knee", 0), 0, 25, " dB");
  set(d, "attack", daw_khs_att_ms(daw_khs_num(m, "attack", 1)));
  set(d, "release", daw_khs_rel_ms(daw_khs_num(m, "release", 1)));
  set(d, "detector", UD_POWER);
  set(d, "lookahead", KHS_LOOKAHEAD_MS);
  set(d, "mix", clamp(daw_khs_num(m, "mix", 1), 0, 1) * 100);
  b->made = "our Dynamics";
  return d;
}

/* --- v4d: onto what exists ------------------------------------------------
 */

/* EQ Eight's shapes (c-µdsp's UDSP_EQ_SHAPE order) */
enum { CUT12 = 1, LOW_SHELF, BELL, NOTCH, HIGH_SHELF, HCUT12, BAND_PASS = 8 };

static void band(DAW_DEVICE *d, int k, int on, int shape, double hz,
                 double gain, double q) {
  char name[32];
  snprintf(name, sizeof name, "band%d on", k + 1);
  set(d, name, on);
  if (!on) {
    return;
  }
  snprintf(name, sizeof name, "band%d shape", k + 1);
  set(d, name, shape);
  snprintf(name, sizeof name, "band%d freq", k + 1);
  set(d, name, clamp(hz, 10, 22000));
  snprintf(name, sizeof name, "band%d gain", k + 1);
  set(d, name, clamp(gain, -18, 18));
  snprintf(name, sizeof name, "band%d q", k + 1);
  set(d, name, clamp(q, 0.1, 18));
}

/* Kilohearts' Filter as EQ Eight: a cut's slope n as n of our 12 dB
 * bands at the frequency -- the Butterworth's stages for 2n poles, the
 * most resonant one at q's share over 0.707 (n 1: q itself; slope as 12
 * dB a step is a guess) --, a peak, notch, band pass (its peak q: the
 * output) or shelf one band */
static DAW_DEVICE *filter(DAW_KHS_BUILD *b, DAW_CHAIN *ch, const CTUI_JSON *m) {
  static const struct {
    const char *type;
    int shape, cut;
  } TYPES[] = {{"low_pass", HCUT12, 1},
               {"high_pass", CUT12, 1},
               {"peak", BELL, 0},
               {"notch", NOTCH, 0},
               {"band_pass", BAND_PASS, 0},
               {"low_shelf", LOW_SHELF, 0},
               {"high_shelf", HIGH_SHELF, 0}};
  const char *type = daw_khs_str(m, "type", "low_pass");
  size_t t = 0;
  while (t < sizeof TYPES / sizeof *TYPES && strcmp(type, TYPES[t].type)) {
    t++;
  }
  if (t == sizeof TYPES / sizeof *TYPES) {
    report(b, "a Filter's %s: none of Parametric EQ's shapes", type);
    return NULL;
  }
  DAW_DEVICE *d = add(b, ch, "daw.eq8");
  if (!d) {
    return NULL;
  }
  const double hz = daw_khs_num(m, "cutoff", 1000),
               q = daw_khs_num(m, "q", 0.707), gain = daw_khs_num(m, "gain", 0);
  int n = (int)clamp(daw_khs_num(m, "slope", 1), 1, 8);
  if (!TYPES[t].cut && n > 1) {
    report(b, "a Filter's slope of %d on a %s: one band", n, type);
    n = 1;
  }
  if (gain < -18 || gain > 18) {
    report(b, "a Filter's gain of %.1f dB: held to Parametric EQ's 18", gain);
  }
  for (int k = 0; k < EQ8_BANDS; k++) {
    double qk = q;
    if (k < n && n > 1) {
      /* stage k + 1 of 2n poles; the last the most resonant */
      qk = 1 / (2 * cos((2 * k + 1) * PI / (4 * n)));
      if (k == n - 1) {
        qk *= q * 1.4142135623730951;
      }
    }
    band(d, k, k < n, TYPES[t].shape, hz, gain, qk);
  }
  if (TYPES[t].shape == BAND_PASS) {
    /* its band pass peaks at q (RBJ's constant skirt: the skirts the same
     * at every q, measured -- 0.01 dB), ours at 0 dB; its gain unheard */
    set(d, "output", clamp(db(clamp(q, 0.1, 18)), -24, 24));
  }
  b->made = n > 1 ? "our Parametric EQ, a band a stage" : "our Parametric EQ";
  return d;
}

/* Kilohearts' Formant Filter as EQ Eight, exactly (measured under wine,
 * ctui-wm's notes/vst-replace.md "The Formant Filter"): two stages in
 * series at its two frequencies, each at its Q -- Lows on a bell at the
 * first of Q's gain (20 log10 Q dB: RBJ's, c-µdsp's bell), off a 12 dB
 * low cut resonating at Q; Highs the same at the second with a 12 dB high
 * cut. No mix (none in its model) */
static DAW_DEVICE *formant(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                           const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.eq8");
  if (!d) {
    return NULL;
  }
  const double q = clamp(daw_khs_num(m, "q", 4), 0.1, 18);
  const double db = 20 * log10(q);
  if (db > 18) {
    report(b,
           "a Formant Filter's Q of %.1f: its peaks held to Parametric EQ's "
           "18 dB",
           q);
  }
  const int lows = daw_khs_bool(m, "lows", 1),
            highs = daw_khs_bool(m, "highs", 1);
  for (int k = 0; k < EQ8_BANDS; k++) {
    const int on = k < 2;
    const int bell = k ? highs : lows;
    band(d, k, on,
         bell ? BELL
         : k  ? HCUT12
              : CUT12,
         daw_khs_num(m, k ? "cutoff_2" : "cutoff_1", k ? 1500 : 550), db, q);
  }
  b->made = "our Parametric EQ";
  return d;
}

/* a Kilohearts time's division: numerator over denominator_N (a 't' a
 * triplet's, a 'd' a dotted one's), in beats; 0 unreadable */
static double beats_of(const CTUI_JSON *m) {
  const char *den = daw_khs_str(m, "delay_denominator", "denominator_16");
  char *end;
  const double n = daw_khs_num(m, "delay_numerator", 1);
  if (strncmp(den, "denominator_", 12)) {
    return 0;
  }
  const double d = strtod(den + 12, &end);
  if (d <= 0) {
    return 0;
  }
  const double f = *end == 't' ? 2.0 / 3 : *end == 'd' ? 1.5 : 1;
  return n * 4 / d * f;
}

/* a synced time of beats none of our divisions hold: ms at the song's
 * starting tempo (the state's ms is whatever the knob last said: FL's
 * tempo moves don't reach it), the state's ms where the tempo's unknown */
static double unsynced_ms(DAW_KHS_BUILD *b, const char *what, double beats,
                          double ms) {
  if (beats > 0 && b->bpm > 0) {
    ms = beats * 60000 / b->bpm;
    report(b,
           "a %s's division (%g beats): none of ours, as %.1f ms at the "
           "song's starting tempo",
           what, beats, ms);
  } else {
    report(b, "a %s's division (%g beats): none of ours, its ms time", what,
           beats);
  }
  return ms;
}

/* Kilohearts' Delay: synced its division, else its time; its ping pong
 * our crossed one, its tone ours, its duck our crossfade (all measured:
 * Kilohearts' own) */
static DAW_DEVICE *delay(DAW_KHS_BUILD *b, DAW_CHAIN *ch, const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.delay");
  if (!d) {
    return NULL;
  }
  double ms = daw_khs_num(m, "delay_time", 0.25) * 1000;
  int sync = !strcmp(daw_khs_str(m, "sync_mode", "sync"), "sync");
  if (sync) {
    const double beats = beats_of(m);
    const int div = daw_delay_division(beats);
    if (div < 0) {
      sync = 0;
      ms = unsynced_ms(b, "Delay", beats, ms);
    } else {
      set(d, "div left", div);
      set(d, "div right", div);
    }
  }
  if (!sync && (ms < 1 || ms > 2000)) {
    report(b, "a Delay's time of %.0f ms: held to our 1 .. 2000", ms);
  }
  set(d, "sync", sync);
  set(d, "time left", clamp(ms, 1, 2000));
  set(d, "time right", clamp(ms, 1, 2000));
  set(d, "link", 1);
  set(d, "ping pong", daw_khs_bool(m, "ping_pong", 0) ? 2 : 0);
  const double fb = daw_khs_num(m, "feedback", 0) * 100;
  if (fb > 95) {
    report(b, "a Delay's feedback of %.0f %%: held to our 95", fb);
  }
  set(d, "feedback", clamp(fb, 0, 95));
  set(d, "filter", 0);
  set(d, "dry/wet", clamp(daw_khs_num(m, "mix", 1), 0, 1) * 100);
  set(d, "duck", clamp(daw_khs_num(m, "duck", 0), 0, 1) * 100);
  set(d, "duck mode", 1);
  set(d, "pan", clamp(daw_khs_num(m, "pan", 0), -1, 1));
  set(d, "pan law", 1);
  set(d, "tone", clamp(daw_khs_num(m, "tone", 0), -1, 1) * 100);
  b->made = "our delay";
  return d;
}

/* a time in seconds as our chorus' ms, what's past lo..hi reported */
static double chorus_ms(DAW_KHS_BUILD *b, const char *what, double s, double lo,
                        double hi) {
  const double ms = s * 1000;
  if (ms < lo - 1e-9 || ms > hi + 1e-9) {
    report(b, "a Chorus' %s of %.2f ms: held to our %g .. %g", what, ms, lo,
           hi);
  }
  return clamp(ms, lo, hi);
}

/* Kilohearts' Chorus: one voice a side, or its multi-tap as our ensemble */
static DAW_DEVICE *chorus(DAW_KHS_BUILD *b, DAW_CHAIN *ch, const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.chorus");
  if (!d) {
    return NULL;
  }
  set(d, "mode", daw_khs_bool(m, "multiTap", 0) ? 1 : 0);
  set(d, "rate", clamp(daw_khs_num(m, "rate", 0.8), 0.05, 10));
  set(d, "depth", chorus_ms(b, "depth", daw_khs_num(m, "depth", 0.002), 0, 10));
  set(d, "delay", chorus_ms(b, "delay", daw_khs_num(m, "delay", 0.007), 1, 30));
  set(d, "feedback", 0);
  set(d, "width", clamp(daw_khs_num(m, "spread", 1), 0, 1) * 100);
  set(d, "dry/wet", clamp(daw_khs_num(m, "mix", 1), 0, 1) * 100);
  b->made = "our chorus";
  return d;
}

/* Kilohearts' Ensemble: ours is it, measured (engine/effects/ensemble.h) */
static DAW_DEVICE *ensemble(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                            const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.ensemble");
  if (!d) {
    return NULL;
  }
  set(d, "voices", clamp(daw_khs_num(m, "voices", 6), 1, 16));
  set(d, "detune", clamp(daw_khs_num(m, "detune", 0.25), 0, 1) * 100);
  set(d, "spread", clamp(daw_khs_num(m, "spread", 0.5), 0, 1) * 100);
  set(d, "motion", !strcmp(daw_khs_str(m, "motion", "symmetric"), "random"));
  set(d, "dry/wet", clamp(daw_khs_num(m, "mix", 1), 0, 1) * 100);
  b->made = "our ensemble";
  return d;
}

/* Kilohearts' Reverb, measured (ctui-wm's notes/vst-replace.md "The
 * Reverb, measured"): its decay a T60 a little longer than it says (more
 * in a big room), from 0.5 s; its size the onset and the tail's density
 * (ours 1.561 times it, from 0.5); its damping 0.8955 dB a second per %
 * over our two shelves round 983 Hz; the tail's level a fit over decay,
 * size and damping; the early reflections ours (Kilohearts' taps); the
 * mix at equal power */
static const double REV_LEVEL[8] = {-4.429, 5.873,  0.485, -0.772,
                                    1.612,  -5.698, 2.828, -1.53};

static double rev_t60(double d, double s) {
  d = fmax(d, 0.5);
  return 1.1015 * d + 0.0343 * s + 0.0176 * s / d - 0.0098;
}

/* the tail's level, dB (fitted over 0.5 .. 4 s, sizes 0.5 .. 1.5) */
static double rev_level(double d, double s, double damp) {
  const double ld = log10(clamp(d, 0.5, 4)), ls = log10(clamp(s, 0.5, 1.5)),
               k = damp / 100;
  const double *c = REV_LEVEL;
  return c[0] + c[1] * ld + c[2] * ls + c[3] * ld * ls + c[4] * ls * ls +
         c[5] * ld * ld + c[6] * k + c[7] * k * k;
}

static DAW_DEVICE *reverb(DAW_KHS_BUILD *b, DAW_CHAIN *ch, const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.reverb");
  if (!d) {
    return NULL;
  }
  const double decay = daw_khs_num(m, "decay", 2),
               size = fmax(daw_khs_num(m, "size", 1), 0.5),
               damp = clamp(daw_khs_num(m, "damping", 0), 0, 100),
               width = daw_khs_num(m, "width", 1);
  if (size * 156.1 > 200 || decay > 60 || width > 1.5) {
    report(b, "a Reverb's size %.2f, decay %.2f s, width %.2f: held to ours",
           size, decay, width);
  }
  set(d, "predelay", 1.199 * size);
  set(d, "size", fmin(size * 156.1, 200));
  set(d, "decay", clamp(rev_t60(decay, size), 0.2, 60));
  set(d, "damping", 983);
  set(d, "damp mode", 1);
  set(d, "shelf", 0.8955 * damp);
  set(d, "diffusion", 74.94);
  set(d, "modulation", 0);
  set(d, "width", clamp(width, 0, 1.5) * 100);
  set(d, "low cut", 20);
  set(d, "high cut", 20000);
  set(d, "mix law", 1);
  set(d, "diffuse", clamp(rev_level(decay, size, damp), -24, 24));
  set(d, "early", clamp(daw_khs_num(m, "early", 0.25), 0, 1) * 100);
  set(d, "dry/wet", clamp(daw_khs_num(m, "mix", 1), 0, 1) * 100);
  b->made = "our reverb";
  return d;
}

/* Kilohearts' Stereo: the mid's and the side's gains and a pan -- the
 * Utility's width the side over the mid at the mid's gain; no mid, the
 * side alone at its own */
static DAW_DEVICE *stereo(DAW_KHS_BUILD *b, DAW_CHAIN *ch, const CTUI_JSON *m) {
  const double mid = fmax(daw_khs_num(m, "mid", 1), 0),
               side = fmax(daw_khs_num(m, "width", 1), 0);
  DAW_DEVICE *u = add(b, ch, "daw.utility");
  if (!u) {
    return NULL;
  }
  if (mid > 1e-6) {
    const double w = side / mid * 100;
    if (w > 400) {
      report(b, "a Stereo's width of %.0f %%: held to the Gain Tool's 400", w);
    }
    set(u, "width mode", 0);
    set(u, "width", clamp(w, 0, 400));
    set(u, "gain", clamp(db(mid), DAW_UTILITY_FLOOR_DB, 35));
  } else if (side > 1e-6) {
    set(u, "width mode", 1);
    set(u, "mid/side", 100);
    set(u, "gain", clamp(db(side), DAW_UTILITY_FLOOR_DB, 35));
  } else {
    set(u, "mute", 1);
  }
  set(u, "balance", clamp(daw_khs_num(m, "pan", 0), -1, 1));
  b->made = "our Gain Tool";
  return u;
}

/* --- v4d2: the 3-Band EQ -------------------------------------------------
 */

/* Kilohearts' 3-Band EQ as daw.eq3 shaped as its shelves (measured: not
 * Ableton's crossover): its splits and gains (dB) */
static DAW_DEVICE *three_band(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                              const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.eq3");
  if (!d) {
    return NULL;
  }
  set(d, "shape", DAW_EQ3_SHELVES);
  static const char *const GAINS[][2] = {
      {"low_gain", "low"}, {"mid_gain", "mid"}, {"high_gain", "high"}};
  for (size_t i = 0; i < 3; i++) {
    const double g = daw_khs_num(m, GAINS[i][0], 0);
    if (g > DAW_EQ3_TOP_DB) {
      report(b, "a 3-Band EQ's %s gain of %.1f dB: held to our %.0f",
             GAINS[i][1], g, DAW_EQ3_TOP_DB);
    }
    set(d, GAINS[i][1], clamp(g, DAW_EQ3_FLOOR_DB, DAW_EQ3_TOP_DB));
  }
  const double lo = daw_khs_num(m, "low_split", 250),
               hi = daw_khs_num(m, "high_split", 2500);
  if (lo < 20 || lo > 5000 || hi < 200 || hi > 18000) {
    report(b, "a 3-Band EQ's splits %.0f / %.0f Hz: held to ours", lo, hi);
  }
  set(d, "freq low", clamp(lo, 20, 5000));
  set(d, "freq high", clamp(hi, 200, 18000));
  b->made = "our 3-Band EQ";
  return d;
}

/* --- Carve EQ ------------------------------------------------------------
 */

/* Kilohearts' Carve EQ as daw.graphiceq, the same thing (ctui-wm's
 * notes/vst-replace.md "Carve EQ, measured"): its current state's two
 * curves (31 gains in dB each), its mode, mix (an amount on the curves)
 * and gain (dB); its other state (A / B) left out */
static DAW_DEVICE *carve(DAW_KHS_BUILD *b, DAW_CHAIN *ch, const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.graphiceq");
  if (!d) {
    return NULL;
  }
  const CTUI_JSON *s = ctui_json_get(m, "current_state");
  static const char *const CURVES[2] = {"band_a", "band_b"};
  int held = 0;
  for (int c = 0; c < 2; c++) {
    const CTUI_JSON *a = ctui_json_get(s, CURVES[c]);
    for (int i = 0; i < GEQ_BANDS; i++) {
      const CTUI_JSON *band =
          a && a->type == CTUI_JSON_ARRAY && i < a->count ? &a->items[i] : NULL;
      const double g = daw_khs_num(band, "gain", 0);
      held |= g < -GEQ_RANGE || g > GEQ_RANGE;
      const uint32_t k = (uint32_t)(GEQ_A0 + c * GEQ_BANDS + i);
      d->params[k] = daw_param_clamp(&d->type->params[k], (float)g);
    }
  }
  if (held) {
    report(b, "a Carve EQ's curve past +-%.0f dB: held there", GEQ_RANGE);
  }
  d->params[GEQ_MODE] =
      strcmp(daw_khs_str(s, "eq_mode", "mid_side"), "left_right") ? 1.0f : 0.0f;
  set(d, "amount", 100 * clamp(daw_khs_num(s, "mix", 1), 0, 1));
  set(d, "output", clamp(daw_khs_num(s, "gain", 0), -30, 30));
  b->made = "our Graphic EQ";
  return d;
}

/* --- v4d3: the Phaser and the Flanger -------------------------------------
 */

/* Kilohearts' Phaser, measured (ctui-wm's notes/vst-replace.md "The
 * Phaser, measured"): its order second-order allpasses at Q 1 / sqrt 2
 * on the cutoff (40 Hz .. 10 kHz; a notch each, 7 at most, 8 the
 * same), swept by a
 * triangle in octaves from its bottom, depth 4 octaves either way at
 * 1; spread the right side's lead, half a turn at 1 */
#define KHS_PHASER_OCTAVES 4.0

static DAW_DEVICE *phaser(DAW_KHS_BUILD *b, DAW_CHAIN *ch, const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.phaser");
  if (!d) {
    return NULL;
  }
  const double order = clamp(daw_khs_num(m, "order", 4), 1, 7);
  set(d, "mode", 0);
  set(d, "stages", 1);
  set(d, "shape", 1);
  set(d, "notches", order);
  set(d, "freq", clamp(daw_khs_num(m, "cutoff", 800), 40, 10000));
  set(d, "amount",
      clamp(daw_khs_num(m, "depth", 0.5), 0, 1) * KHS_PHASER_OCTAVES /
          DAW_PHASER_OCTAVES * 100);
  set(d, "rate", clamp(daw_khs_num(m, "rate", 0.5), 0.01, 20));
  set(d, "phase", clamp(daw_khs_num(m, "spread", 0), 0, 1) * 180);
  set(d, "feedback", 0);
  set(d, "dry/wet", clamp(daw_khs_num(m, "mix", 1), 0, 1) * 100);
  b->made = "our Phaser-Flanger";
  return d;
}

/* Kilohearts' Flanger on it: its delay our time, its depth and rate the
 * LFO's, spread the right side's lead; barberpole measured (ctui-wm's
 * notes/vst-replace.md "The Flanger, measured"): the shift mode, its
 * scroll in Hz */
static DAW_DEVICE *flanger(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                           const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.phaser");
  if (!d) {
    return NULL;
  }
  const double ms = daw_khs_num(m, "delay", 0.002) * 1000,
               depth = daw_khs_num(m, "mod_depth", 0.002) * 1000;
  if (ms < 0.1 || ms > 20 || depth > 10) {
    report(b, "a Flanger's delay %.2f ms, depth %.2f ms: held to ours", ms,
           depth);
  }
  set(d, "mode", 1);
  set(d, "time", clamp(ms, 0.1, 20));
  set(d, "depth", clamp(depth, 0, 10));
  set(d, "rate", clamp(daw_khs_num(m, "mod_rate", 0.5), 0.01, 20));
  set(d, "phase", clamp(daw_khs_num(m, "spread", 0), 0, 1) * 180);
  set(d, "feedback", clamp(daw_khs_num(m, "feedback", 0), -0.95, 0.95) * 100);
  set(d, "barberpole", daw_khs_bool(m, "barberpole", 0));
  set(d, "scroll mode", 1);
  set(d, "scroll", clamp(daw_khs_num(m, "scroll", 0.5), -2, 2));
  set(d, "dry/wet", clamp(daw_khs_num(m, "mix", 1), 0, 1) * 100);
  if (daw_khs_num(m, "phase", 0) != 0) {
    report(b, "a Flanger's phase: left out");
  }
  b->made = "our Phaser-Flanger";
  return d;
}

/* --- v4d4: the Reverser ---------------------------------------------------
 */

/* Kilohearts' Reverser as ours: synced its division (none of ours: its
 * ms), its crossfade the share of the slice faded, its mix */
static DAW_DEVICE *reverser(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                            const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.reverser");
  if (!d) {
    return NULL;
  }
  double ms = daw_khs_num(m, "delay_time", 0.25) * 1000;
  int sync = !strcmp(daw_khs_str(m, "sync_mode", "sync"), "sync");
  if (sync) {
    const double beats = beats_of(m);
    const int div = daw_delay_division(beats);
    if (div < 0) {
      sync = 0;
      ms = unsynced_ms(b, "Reverser", beats, ms);
    } else {
      set(d, "division", div);
    }
  }
  if (!sync && (ms < 10 || ms > 1000 * DAW_REVERSER_MAX_S)) {
    report(b, "a Reverser's time of %.0f ms: held to our 10 .. %d", ms,
           1000 * DAW_REVERSER_MAX_S);
  }
  set(d, "sync", sync);
  set(d, "time", clamp(ms, 10, 1000 * DAW_REVERSER_MAX_S));
  set(d, "crossfade", clamp(daw_khs_num(m, "crossfade", 0.3), 0, 1) * 100);
  set(d, "dry/wet", clamp(daw_khs_num(m, "mix", 1), 0, 1) * 100);
  b->made = "our Reverser";
  return d;
}

/* --- v4d5: the Frequency Shifter ------------------------------------------
 */

static DAW_DEVICE *freq_shifter(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                                const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.shifter");
  if (!d) {
    return NULL;
  }
  const double hz = daw_khs_num(m, "shift", 0);
  if (fabs(hz) > DAW_SHIFTER_MAX_HZ) {
    report(b, "a Frequency Shifter's %.0f Hz: held to our %.0f", hz,
           DAW_SHIFTER_MAX_HZ);
  }
  set(d, "mode", 0);
  set(d, "shift", clamp(hz, -DAW_SHIFTER_MAX_HZ, DAW_SHIFTER_MAX_HZ));
  set(d, "wide", 0);
  set(d, "dry/wet", 100);
  b->made = "our Shifter";
  return d;
}

/* --- v4d6: the Transient Shaper -------------------------------------------
 */

/* Kilohearts' Transient Shaper as ours (daw.transient is its measured
 * model): attack and sustain -1..1 our +-100 %, speed our speed, pump 0..1
 * our 0..100 %, clip its clip; its sidechain reported (ours hears its own
 * input) */
static DAW_DEVICE *transient(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                             const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.transient");
  if (!d) {
    return NULL;
  }
  const double speed = daw_khs_num(m, "speed", 1);
  if (speed < 0.2 || speed > 5) {
    report(b, "a Transient Shaper's speed of %g: held to its 0.2 .. 5", speed);
  }
  set(d, "attack", clamp(daw_khs_num(m, "attack", 0), -1, 1) * 100);
  set(d, "sustain", clamp(daw_khs_num(m, "sustain", 0), -1, 1) * 100);
  set(d, "speed", clamp(speed, 0.2, 5));
  set(d, "pump", clamp(daw_khs_num(m, "pump", 0), 0, 1) * 100);
  set(d, "clip", daw_khs_bool(m, "clip", 0));
  set(d, "output", 0);
  set(d, "dry/wet", 100);
  const char *sc = daw_khs_str(ctui_json_get(m, "sidechain"), "id", "none");
  if (strcmp(sc, "none")) {
    report(b, "a Transient Shaper's sidechain (%s): its own input heard", sc);
  }
  b->made = "our Transient Shaper";
  return d;
}

/* --- v4d7: the Pitch Shifter ----------------------------------------------
 */

/* Kilohearts' Pitch Shifter as ours: its pitch, grain size, jitter, mix;
 * its correlated grains as plain ones (reported), its latency mode ours */
static DAW_DEVICE *pitch_shifter(DAW_KHS_BUILD *b, DAW_CHAIN *ch,
                                 const CTUI_JSON *m) {
  DAW_DEVICE *d = add(b, ch, "daw.pitchshift");
  if (!d) {
    return NULL;
  }
  const double st = daw_khs_num(m, "pitch", 0),
               ms = daw_khs_num(m, "grain_size", 0.05) * 1000;
  if (st < -24 || st > 24 || ms < 5 || ms > DAW_PITCHSHIFT_MAX_MS) {
    report(b, "a Pitch Shifter's %g st, a %.0f ms grain: held to ours", st, ms);
  }
  set(d, "pitch", clamp(st, -24, 24));
  set(d, "grain", clamp(ms, 5, DAW_PITCHSHIFT_MAX_MS));
  set(d, "jitter", clamp(daw_khs_num(m, "jitter", 0), 0, 1) * 100);
  set(d, "dry/wet", clamp(daw_khs_num(m, "mix", 1), 0, 1) * 100);
  if (!strcmp(daw_khs_str(m, "algorithm", ""), "correlated")) {
    report(b, "a Pitch Shifter's correlated grains: plain ones");
  }
  b->made = "our Pitch Shifter";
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
    {"bitcrush", bitcrush},
    {"convolver", convolver},
    {"gain", gain},
    {"dynamics", dynamics},
    {"filter", filter},
    {"vocal_filter", formant},
    {"delay", delay},
    {"chorus", chorus},
    {"unison", ensemble},
    {"reverb", reverb},
    {"stereo", stereo},
    {"quick_eq", three_band},
    {"graphic_eq", carve},
    {"phaser", phaser},
    {"flanger", flanger},
    {"reverser", reverser},
    {"frequency_shifter", freq_shifter},
    {"transient_shaper", transient},
    {"pitch_shift", pitch_shifter},
    {"multipass", daw_khs_multipass},
    {"micropass", daw_khs_snap_heap},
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
