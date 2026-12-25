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

static void set(DAW_DEVICE *device, const char *name, double value) {
  daw_device_set(device, name, (float)value);
}

/* the chain a module of several devices goes into: a rack's one chain
 * at unity, *rack the rack (the device the caller gets) */
static DAW_CHAIN *rack_chain(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                             DAW_DEVICE **rack) {
  *rack = add(build, chain, DAW_EFFECT_RACK);
  DAW_CHAIN *other_chain =
      *rack ? daw_rack_add_chain(*rack, build->name) : NULL;

  if (*rack && !other_chain) {
    build->failed = 1;
  }

  return other_chain;
}

/* a Utility at gain dB (our range; what's past it reported) */
static DAW_DEVICE *utility(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                           double gain_db) {
  DAW_DEVICE *utility = add(build, chain, "daw.utility");
  if (utility) {
    if (gain_db < -70 || gain_db > 35) {
      report(build, "a gain of %.1f dB: held to the Gain Tool's -70 .. +35",
             gain_db);
    }

    set(utility, "gain", clamp(gain_db, -70, 35));
  }

  return utility;
}

/* --- the modules ----------------------------------------------------------
 */

static DAW_DEVICE *disperser(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                             const CTUI_JSON *module) {
  DAW_DEVICE *disperser = add(build, chain, "daw.disperser");
  if (disperser) {
    set(disperser, "amount", clamp(daw_khs_num(module, "order", 0), 0, 128));
    set(disperser, "frequency",
        clamp(daw_khs_num(module, "cutoff", 1000), 20, 20000));
    set(disperser, "pinch", clamp(daw_khs_num(module, "q", 1), 0.25, 20));
    set(disperser, "spread", 0);
    set(disperser, "dry/wet", 100);
  }

  build->made = "our disperser";
  return disperser;
}

/* within this of 0 dB a gain stage is left out */
#define UNITY_DB 1e-4

static DAW_DEVICE *limiter(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                           const CTUI_JSON *module) {
  const double pre = daw_khs_num(module, "pre_gain", 1);
  const double threshold = daw_khs_num(module, "threshold", 1);
  const double post = daw_khs_num(module, "post_gain", 1);
  const double rel = daw_khs_num(module, "release", 0.01);

  if (threshold <= 0 || pre <= 0 || post < 0) {
    report(build, "a Limiter's gains out of range: left as they were");
    return NULL;
  }

  const double in_db = db(pre / threshold);
  const double gain = clamp(in_db, 0, 24);
  const double before = in_db - gain;
  const double after = db(threshold * post);
  DAW_DEVICE *rack = NULL;
  const int several = fabs(before) > UNITY_DB || fabs(after) > UNITY_DB;
  DAW_CHAIN *other_chain = several ? rack_chain(build, chain, &rack) : chain;

  if (several && fabs(before) > UNITY_DB &&
      !utility(build, other_chain, before)) {
    return NULL;
  }

  DAW_DEVICE *limiter = add(build, other_chain, "daw.limiter");
  if (!limiter) {
    return NULL;
  }

  set(limiter, "gain", gain);
  set(limiter, "ceiling", 0);
  set(limiter, "release", clamp(rel * 1000, 1, 1000));
  set(limiter, "lookahead", 3);
  set(limiter, "release law", 1);

  if (several && fabs(after) > UNITY_DB &&
      !utility(build, other_chain, after)) {
    return NULL;
  }

  build->made = !several                   ? "our limiter"
                : fabs(before) <= UNITY_DB ? "our limiter, a Gain Tool after it"
                : fabs(after) <= UNITY_DB ? "our limiter, a Gain Tool before it"
                                          : "our limiter between two Utilities";
  return several ? rack : limiter;
}

/* Kilohearts' distortion types as our curves, measured through the
 * plugin (notes/vst-replace.md): Overdrive tanh, Saturate the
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
static DAW_DEVICE *distortion(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                              const CTUI_JSON *module) {
  const char *type = daw_khs_str(module, "type", "overdrive");
  double scale = 1;
  int near = 0;
  int curve = curve_of(type, &scale, &near);

  if (curve < 0) {
    report(build, "a Distortion's %s: the tanh curve", type);
    curve = UDSP_SHAPE_TANH;
  }

  else if (near) {
    report(build, "a Distortion's %s: our %s curve, the nearest", type,
           curve == UDSP_SHAPE_FOLD ? "fold" : "hard");
  }

  const double drive = db(daw_khs_num(module, "drive", 2) * scale);
  DAW_DEVICE *saturator = add(build, chain, "daw.saturator");

  if (!saturator) {
    return NULL;
  }

  if (drive > 36 || drive < -12) {
    report(build, "a Distortion's drive of %.1f dB: held to our %s", drive,
           drive > 36 ? "36" : "-12");
  }

  set(saturator, "drive", clamp(drive, -12, 36));
  set(saturator, "curve", curve);
  set(saturator, "output", 0);
  set(saturator, "dry/wet", clamp(daw_khs_num(module, "mix", 1), 0, 1) * 100);
  set(saturator, "bias", clamp(daw_khs_num(module, "bias", 0) * scale, -1, 1));
  set(saturator, "spread",
      clamp(daw_khs_num(module, "spread", 0) * scale, 0, 1));
  set(saturator, "dynamics",
      clamp(daw_khs_num(module, "dynamics", 0.5), 0, 1) * 100);
  set(saturator, "dc filter", daw_khs_bool(module, "dc_filter", 1) ? 1 : 2);
  set(saturator, "oversampling", 2); /* the plugin's 4x and its filters */
  build->made = "our saturator";

  return saturator;
}

/* a Convolver's impulse: the factory's by its path (["factory", ...]),
 * or the member its zip carries (resource.path), kept beside; NULL
 * reported */
static DAW_SAMPLE *impulse(DAW_KHS_BUILD *build, const CTUI_JSON *module) {
  const CTUI_JSON *data =
      ctui_json_get(ctui_json_get(module, "sample"), "data");
  const CTUI_JSON *path = ctui_json_get(data, "path");
  const char *member =
      daw_khs_str(ctui_json_get(data, "resource"), "path", NULL);
  char rel[1024] = "";
  char err[300] = "";

  if (path && path->type == CTUI_JSON_ARRAY && path->count > 1 &&
      !strcmp(ctui_json_str(&path->items[0], ""), "factory")) {
    size_t at = 0;
    for (int i = 1; i < path->count && at < sizeof rel; i++) {
      const char *part = ctui_json_str(&path->items[i], "");
      if (!part[0] || strchr(part, '/') || !strcmp(part, "..")) {
        report(build,
               "a Convolver's impulse path unreadable: left a placeholder");
        return NULL;
      }

      at += (size_t)snprintf(rel + at, sizeof rel - at, "%s%s",
                             i > 1 ? "/" : "", part);
    }

    if (at >= sizeof rel) {
      report(build, "a Convolver's impulse path too long: left a placeholder");
      return NULL;
    }

    DAW_SAMPLE *sample =
        build->impulse(build->files, build->p, rel, 1, err, sizeof err);
    if (!sample) {
      report(build,
             "a Convolver's impulse not found (factory/%s): left a "
             "placeholder",
             rel);
    }

    return sample;
  }

  if (member && member[0]) {
    size_t len = 0;
    char *bytes = build->state
                      ? daw_khs_member(build->state, member, 256u << 20, &len,
                                       err, sizeof err)
                      : NULL;
    char name[600];

    snprintf(name, sizeof name, "%s %s", build->name, member);
    for (char *c = name; *c; c++) {
      *c = *c == '/' || (unsigned char)*c < 0x20 ? '_' : *c;
    }

    char *file = bytes ? build->keep(build->files, name, bytes, len) : NULL;
    free(bytes);
    DAW_SAMPLE *sample =
        file ? build->impulse(build->files, build->p, file, 0, err, sizeof err)
             : NULL;

    free(file);
    if (!sample) {
      report(build, "a Convolver's own impulse (%s): %s: left a placeholder",
             member, err[0] ? err : "not kept");
    }

    return sample;
  }

  report(build, "a Convolver without an impulse: left a placeholder");
  return NULL;
}

static DAW_DEVICE *convolver(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                             const CTUI_JSON *module) {
  if (!build->impulse || !build->keep || !build->p) {
    return NULL;
  }

  DAW_SAMPLE *sample = impulse(build, module);
  if (!sample) {
    return NULL;
  }

  DAW_DEVICE *convolver = add(build, chain, "daw.convolver");
  if (!convolver) {
    return NULL;
  }

  convolver->data = sample;
  const double a = clamp(daw_khs_num(module, "trim_start", 0), 0, 1);
  const double e = clamp(daw_khs_num(module, "trim_end", 1), 0, 1);
  const double size = daw_khs_num(module, "size", 1);

  set(convolver, "start", a * 100);
  set(convolver, "end", e * 100);

  if (size * 100 < 25 || size * 100 > 400) {
    report(build, "a Convolver's size of %.0f %%: held to our 25 .. 400 %%",
           size * 100);
  }

  set(convolver, "stretch", clamp(size * 100, 25, 400));
  /* the fades: shares of the trimmed impulse as it's heard */
  const double span_ms =
      sample->rate ? (e > a ? e - a : 0) * (double)sample->frame_count /
                         sample->rate * clamp(size, 0.25, 4) * 1000
                   : 0;
  const double fade_in =
      clamp(daw_khs_num(module, "fade_in", 0), 0, 1) * span_ms;

  if (fade_in > 1000) {
    report(build, "a Convolver's fade in of %.0f ms: held to our 1000",
           fade_in);
  }

  set(convolver, "attack", clamp(fade_in, 0, 1000));
  set(convolver, "fade out",
      clamp(daw_khs_num(module, "fade_out", 0), 0, 1) * 100);
  set(convolver, "reverse", daw_khs_bool(module, "reverse", 0));
  set(convolver, "feedback",
      clamp(daw_khs_num(module, "feedback", 0), -1, 1) * 100);
  const CTUI_JSON *pre_delay = ctui_json_get(module, "pre_delay");

  if (strcmp(daw_khs_str(pre_delay, "sync_mode", "time"), "time") != 0) {
    report(build, "a Convolver's pre-delay synced: its time taken");
  }

  const double pre_ms = daw_khs_num(pre_delay, "time", 0) * 1000;
  if (pre_ms > 250) {
    report(build, "a Convolver's pre-delay of %.0f ms: held to our 250",
           pre_ms);
  }

  set(convolver, "predelay", clamp(pre_ms, 0, 250));
  set(convolver, "dry/wet", clamp(daw_khs_num(module, "mix", 1), 0, 1) * 100);
  set(convolver, "tone", clamp(daw_khs_num(module, "tone", 0), -1, 1) * 100);
  /* its loudness: ours as loud as it came, the plugin's 3.5 dB under
   * that and quieter as it's stretched, its amplitude as size^-0.32, the
   * same under 60 % (measured through the plugin, 25 .. 300 %:
   * notes/render-tests.md) */
  set(convolver, "gain",
      clamp(-3.5 - 6.4 * log10(clamp(size, 0.6, 4)), -36, 12));
  build->made = "our convolver";

  return convolver;
}

static DAW_DEVICE *gain(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                        const CTUI_JSON *module) {
  DAW_DEVICE *gain = utility(build, chain, db(daw_khs_num(module, "gain", 1)));
  build->made = "our Gain Tool";
  return gain;
}

/* Bitcrush (notes/render-tests.md "Kilohearts' Bitcrush"):
 * ours, its knobs in its units; the ADC and DAC qualities ours as on or
 * off (from 50 %), one in between reported */
static DAW_DEVICE *bitcrush(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                            const CTUI_JSON *module) {
  DAW_DEVICE *bitcrush = add(build, chain, "daw.bitcrush");
  if (!bitcrush) {
    return NULL;
  }

  const double adc_quality = daw_khs_num(module, "adc_quality", 1);
  const double dac_quality = daw_khs_num(module, "dac_quality", 0);

  set(bitcrush, "rate",
      clamp(daw_khs_num(module, "sample_rate", 6000), 172.265625, 44100));
  set(bitcrush, "bits", clamp(daw_khs_num(module, "bit_depth", 16), 1, 16));
  set(bitcrush, "adc quality", clamp(adc_quality, 0, 1) * 100);
  set(bitcrush, "dac quality", clamp(dac_quality, 0, 1) * 100);
  set(bitcrush, "dither",
      clamp(daw_khs_num(module, "dither_amount", 0), 0, 1) * 100);
  set(bitcrush, "quantize",
      clamp(daw_khs_num(module, "quantize", 1), 0, 1) * 100);
  set(bitcrush, "dry/wet", clamp(daw_khs_num(module, "mix2", 1), 0, 1) * 100);

  if ((adc_quality > 0.01 && adc_quality < 0.99) ||
      (dac_quality > 0.01 && dac_quality < 0.99)) {
    report(build, "a Bitcrush's ADC / DAC quality between off and full: ours "
                  "on from 50 %%");
  }

  build->made = "our Bitcrush";
  return bitcrush;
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
static void held(DAW_KHS_BUILD *build, DAW_DEVICE *device, const char *name,
                 double value, double lo, double hi, const char *unit) {
  if (value < lo || value > hi) {
    report(build, "a Dynamics' %s of %g%s: held to our %g .. %g", name, value,
           unit, lo, hi);
  }

  set(device, name, clamp(value, lo, hi));
}

/* Kilohearts' Dynamics, measured through tools/winhost (notes/vst-replace.md
 * "Kilohearts' Dynamics, measured"): its attack and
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

static DAW_DEVICE *dynamics(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                            const CTUI_JSON *module) {
  DAW_DEVICE *dynamics = add(build, chain, "daw.dynamics");
  if (!dynamics) {
    return NULL;
  }

  held(build, dynamics, "in gain", daw_khs_num(module, "in_gain", 0), -24, 24,
       " dB");
  held(build, dynamics, "out gain", daw_khs_num(module, "out_gain", 0), -24, 24,
       " dB");
  held(build, dynamics, "low threshold",
       daw_khs_num(module, "low_threshold", -40), -80, 0, " dB");
  held(build, dynamics, "high threshold",
       daw_khs_num(module, "high_threshold", -20), -80, 0, " dB");
  set(dynamics, "low ratio",
      daw_khs_low_ratio(daw_khs_num(module, "low_ratio", 1)));
  set(dynamics, "high ratio",
      daw_khs_high_ratio(daw_khs_num(module, "high_ratio", 1)));
  held(build, dynamics, "knee", daw_khs_num(module, "knee", 0), 0, 25, " dB");
  set(dynamics, "attack", daw_khs_att_ms(daw_khs_num(module, "attack", 1)));
  set(dynamics, "release", daw_khs_rel_ms(daw_khs_num(module, "release", 1)));
  set(dynamics, "detector", UD_POWER);
  set(dynamics, "lookahead", KHS_LOOKAHEAD_MS);
  set(dynamics, "mix", clamp(daw_khs_num(module, "mix", 1), 0, 1) * 100);
  build->made = "our Dynamics";

  return dynamics;
}

/* --- v4d: onto what exists ------------------------------------------------
 */

/* EQ Eight's shapes (c-µdsp's UDSP_EQ_SHAPE order) */
enum { CUT12 = 1, LOW_SHELF, BELL, NOTCH, HIGH_SHELF, HCUT12, BAND_PASS = 8 };

static void band(DAW_DEVICE *device, int idx, int on, int shape, double hz,
                 double gain, double q) {
  char name[32];
  snprintf(name, sizeof name, "band%d on", idx + 1);
  set(device, name, on);

  if (!on) {
    return;
  }

  snprintf(name, sizeof name, "band%d shape", idx + 1);
  set(device, name, shape);
  snprintf(name, sizeof name, "band%d freq", idx + 1);
  set(device, name, clamp(hz, 10, 22000));
  snprintf(name, sizeof name, "band%d gain", idx + 1);
  set(device, name, clamp(gain, -18, 18));
  snprintf(name, sizeof name, "band%d q", idx + 1);
  set(device, name, clamp(q, 0.1, 18));
}

/* Kilohearts' Filter as EQ Eight: a cut's slope n as n of our 12 dB
 * bands at the frequency -- the Butterworth's stages for 2n poles, the
 * most resonant one at q's share over 0.707 (n 1: q itself; slope as 12
 * dB a step is a guess) --, a peak, notch, band pass (its peak q: the
 * output) or shelf one band */
static DAW_DEVICE *filter(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                          const CTUI_JSON *module) {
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
  const char *type = daw_khs_str(module, "type", "low_pass");
  size_t kind = 0;

  while (kind < sizeof TYPES / sizeof *TYPES &&
         strcmp(type, TYPES[kind].type)) {
    kind++;
  }

  if (kind == sizeof TYPES / sizeof *TYPES) {
    report(build, "a Filter's %s: none of Parametric EQ's shapes", type);
    return NULL;
  }

  DAW_DEVICE *eq8 = add(build, chain, "daw.eq8");
  if (!eq8) {
    return NULL;
  }

  const double hz = daw_khs_num(module, "cutoff", 1000);
  const double q = daw_khs_num(module, "q", 0.707);
  const double gain = daw_khs_num(module, "gain", 0);
  int count = (int)clamp(daw_khs_num(module, "slope", 1), 1, 8);

  if (!TYPES[kind].cut && count > 1) {
    report(build, "a Filter's slope of %d on a %s: one band", count, type);
    count = 1;
  }

  if (gain < -18 || gain > 18) {
    report(build, "a Filter's gain of %.1f dB: held to Parametric EQ's 18",
           gain);
  }

  for (int k = 0; k < EQ8_BANDS; k++) {
    double qk = q;
    if (k < count && count > 1) {
      /* stage k + 1 of 2n poles; the last the most resonant */
      qk = 1 / (2 * cos((2 * k + 1) * PI / (4 * count)));
      if (k == count - 1) {
        qk *= q * 1.4142135623730951;
      }
    }

    band(eq8, k, k < count, TYPES[kind].shape, hz, gain, qk);
  }

  if (TYPES[kind].shape == BAND_PASS) {
    /* its band pass peaks at q (RBJ's constant skirt: the skirts the same
     * at every q, measured -- 0.01 dB), ours at 0 dB; its gain unheard */
    set(eq8, "output", clamp(db(clamp(q, 0.1, 18)), -24, 24));
  }

  build->made =
      count > 1 ? "our Parametric EQ, a band a stage" : "our Parametric EQ";
  return eq8;
}

/* Kilohearts' Formant Filter as EQ Eight, exactly (measured under wine,
 * notes/vst-replace.md "The Formant Filter"): two stages in
 * series at its two frequencies, each at its Q -- Lows on a bell at the
 * first of Q's gain (20 log10 Q dB: RBJ's, c-µdsp's bell), off a 12 dB
 * low cut resonating at Q; Highs the same at the second with a 12 dB high
 * cut. No mix (none in its model) */
static DAW_DEVICE *formant(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                           const CTUI_JSON *module) {
  DAW_DEVICE *eq8 = add(build, chain, "daw.eq8");
  if (!eq8) {
    return NULL;
  }

  const double q = clamp(daw_khs_num(module, "q", 4), 0.1, 18);
  const double db = 20 * log10(q);

  if (db > 18) {
    report(build,
           "a Formant Filter's Q of %.1f: its peaks held to Parametric EQ's "
           "18 dB",
           q);
  }

  const int lows = daw_khs_bool(module, "lows", 1);
  const int highs = daw_khs_bool(module, "highs", 1);

  for (int k = 0; k < EQ8_BANDS; k++) {
    const int on = k < 2;
    const int bell = k ? highs : lows;

    band(eq8, k, on,
         bell ? BELL
         : k  ? HCUT12
              : CUT12,
         daw_khs_num(module, k ? "cutoff_2" : "cutoff_1", k ? 1500 : 550), db,
         q);
  }

  build->made = "our Parametric EQ";
  return eq8;
}

/* a Kilohearts time's division: numerator over denominator_N (a 't' a
 * triplet's, a 'd' a dotted one's), in beats; 0 unreadable */
static double beats_of(const CTUI_JSON *module) {
  const char *den = daw_khs_str(module, "delay_denominator", "denominator_16");
  char *end;
  const double n = daw_khs_num(module, "delay_numerator", 1);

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
static double unsynced_ms(DAW_KHS_BUILD *build, const char *what, double beats,
                          double ms) {
  if (beats > 0 && build->bpm > 0) {
    ms = beats * 60000 / build->bpm;
    report(build,
           "a %s's division (%g beats): none of ours, as %.1f ms at the "
           "song's starting tempo",
           what, beats, ms);
  }

  else {
    report(build, "a %s's division (%g beats): none of ours, its ms time", what,
           beats);
  }

  return ms;
}

/* Kilohearts' Delay: synced its division, else its time; its ping pong
 * our crossed one, its tone ours, its duck our crossfade (all measured:
 * Kilohearts' own) */
static DAW_DEVICE *delay(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                         const CTUI_JSON *module) {
  DAW_DEVICE *delay = add(build, chain, "daw.delay");
  if (!delay) {
    return NULL;
  }

  double ms = daw_khs_num(module, "delay_time", 0.25) * 1000;
  int sync = !strcmp(daw_khs_str(module, "sync_mode", "sync"), "sync");

  if (sync) {
    const double beats = beats_of(module);
    const int division = daw_delay_division(beats);

    if (division < 0) {
      sync = 0;
      ms = unsynced_ms(build, "Delay", beats, ms);
    }

    else {
      set(delay, "div left", division);
      set(delay, "div right", division);
    }
  }

  if (!sync && (ms < 1 || ms > 2000)) {
    report(build, "a Delay's time of %.0f ms: held to our 1 .. 2000", ms);
  }

  set(delay, "sync", sync);
  set(delay, "time left", clamp(ms, 1, 2000));
  set(delay, "time right", clamp(ms, 1, 2000));
  set(delay, "link", 1);
  set(delay, "ping pong", daw_khs_bool(module, "ping_pong", 0) ? 2 : 0);
  const double feedback = daw_khs_num(module, "feedback", 0) * 100;

  if (feedback > 95) {
    report(build, "a Delay's feedback of %.0f %%: held to our 95", feedback);
  }

  set(delay, "feedback", clamp(feedback, 0, 95));
  set(delay, "filter", 0);
  set(delay, "dry/wet", clamp(daw_khs_num(module, "mix", 1), 0, 1) * 100);
  set(delay, "duck", clamp(daw_khs_num(module, "duck", 0), 0, 1) * 100);
  set(delay, "duck mode", 1);
  set(delay, "pan", clamp(daw_khs_num(module, "pan", 0), -1, 1));
  set(delay, "pan law", 1);
  set(delay, "tone", clamp(daw_khs_num(module, "tone", 0), -1, 1) * 100);
  build->made = "our delay";

  return delay;
}

/* a time in seconds as our chorus' ms, what's past lo..hi reported */
static double chorus_ms(DAW_KHS_BUILD *build, const char *what, double s,
                        double lo, double hi) {
  const double ms = s * 1000;
  if (ms < lo - 1e-9 || ms > hi + 1e-9) {
    report(build, "a Chorus' %s of %.2f ms: held to our %g .. %g", what, ms, lo,
           hi);
  }

  return clamp(ms, lo, hi);
}

/* Kilohearts' Chorus: one voice a side, or its multi-tap as our ensemble */
static DAW_DEVICE *chorus(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                          const CTUI_JSON *module) {
  DAW_DEVICE *chorus = add(build, chain, "daw.chorus");
  if (!chorus) {
    return NULL;
  }

  set(chorus, "mode", daw_khs_bool(module, "multiTap", 0) ? 1 : 0);
  set(chorus, "rate", clamp(daw_khs_num(module, "rate", 0.8), 0.05, 10));
  set(chorus, "depth",
      chorus_ms(build, "depth", daw_khs_num(module, "depth", 0.002), 0, 10));
  set(chorus, "delay",
      chorus_ms(build, "delay", daw_khs_num(module, "delay", 0.007), 1, 30));
  set(chorus, "feedback", 0);
  set(chorus, "width", clamp(daw_khs_num(module, "spread", 1), 0, 1) * 100);
  set(chorus, "dry/wet", clamp(daw_khs_num(module, "mix", 1), 0, 1) * 100);
  build->made = "our chorus";

  return chorus;
}

/* Kilohearts' Ensemble: ours is it, measured (engine/effects/ensemble.h) */
static DAW_DEVICE *ensemble(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                            const CTUI_JSON *module) {
  DAW_DEVICE *ensemble = add(build, chain, "daw.ensemble");
  if (!ensemble) {
    return NULL;
  }

  set(ensemble, "voices", clamp(daw_khs_num(module, "voices", 6), 1, 16));
  set(ensemble, "detune",
      clamp(daw_khs_num(module, "detune", 0.25), 0, 1) * 100);
  set(ensemble, "spread",
      clamp(daw_khs_num(module, "spread", 0.5), 0, 1) * 100);
  set(ensemble, "motion",
      !strcmp(daw_khs_str(module, "motion", "symmetric"), "random"));
  set(ensemble, "dry/wet", clamp(daw_khs_num(module, "mix", 1), 0, 1) * 100);
  build->made = "our ensemble";

  return ensemble;
}

/* Kilohearts' Reverb, measured (notes/vst-replace.md "The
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
  const double ld = log10(clamp(d, 0.5, 4));
  const double ls = log10(clamp(s, 0.5, 1.5));
  const double damp_share = damp / 100;
  const double *coefs = REV_LEVEL;

  return coefs[0] + coefs[1] * ld + coefs[2] * ls + coefs[3] * ld * ls +
         coefs[4] * ls * ls + coefs[5] * ld * ld + coefs[6] * damp_share +
         coefs[7] * damp_share * damp_share;
}

static DAW_DEVICE *reverb(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                          const CTUI_JSON *module) {
  DAW_DEVICE *reverb = add(build, chain, "daw.reverb");
  if (!reverb) {
    return NULL;
  }

  const double decay = daw_khs_num(module, "decay", 2);
  const double size = fmax(daw_khs_num(module, "size", 1), 0.5);
  const double damp = clamp(daw_khs_num(module, "damping", 0), 0, 100);
  const double width = daw_khs_num(module, "width", 1);

  if (size * 156.1 > 200 || decay > 60 || width > 1.5) {
    report(build,
           "a Reverb's size %.2f, decay %.2f s, width %.2f: held to ours", size,
           decay, width);
  }

  set(reverb, "predelay", 1.199 * size);
  set(reverb, "size", fmin(size * 156.1, 200));
  set(reverb, "decay", clamp(rev_t60(decay, size), 0.2, 60));
  set(reverb, "damping", 983);
  set(reverb, "damp mode", 1);
  set(reverb, "shelf", 0.8955 * damp);
  set(reverb, "diffusion", 74.94);
  set(reverb, "modulation", 0);
  set(reverb, "width", clamp(width, 0, 1.5) * 100);
  set(reverb, "low cut", 20);
  set(reverb, "high cut", 20000);
  set(reverb, "mix law", 1);
  set(reverb, "diffuse", clamp(rev_level(decay, size, damp), -24, 24));
  set(reverb, "early", clamp(daw_khs_num(module, "early", 0.25), 0, 1) * 100);
  set(reverb, "dry/wet", clamp(daw_khs_num(module, "mix", 1), 0, 1) * 100);
  build->made = "our reverb";

  return reverb;
}

/* Kilohearts' Stereo: the mid's and the side's gains and a pan -- the
 * Utility's width the side over the mid at the mid's gain; no mid, the
 * side alone at its own */
static DAW_DEVICE *stereo(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                          const CTUI_JSON *module) {
  const double mid = fmax(daw_khs_num(module, "mid", 1), 0);
  const double side = fmax(daw_khs_num(module, "width", 1), 0);
  DAW_DEVICE *utility = add(build, chain, "daw.utility");

  if (!utility) {
    return NULL;
  }

  if (mid > 1e-6) {
    const double w = side / mid * 100;
    if (w > 400) {
      report(build, "a Stereo's width of %.0f %%: held to the Gain Tool's 400",
             w);
    }

    set(utility, "width mode", 0);
    set(utility, "width", clamp(w, 0, 400));
    set(utility, "gain", clamp(db(mid), DAW_UTILITY_FLOOR_DB, 35));
  }

  else if (side > 1e-6) {
    set(utility, "width mode", 1);
    set(utility, "mid/side", 100);
    set(utility, "gain", clamp(db(side), DAW_UTILITY_FLOOR_DB, 35));
  }

  else {
    set(utility, "mute", 1);
  }

  set(utility, "balance", clamp(daw_khs_num(module, "pan", 0), -1, 1));
  build->made = "our Gain Tool";
  return utility;
}

/* --- v4d2: the 3-Band EQ -------------------------------------------------
 */

/* Kilohearts' 3-Band EQ as daw.eq3 shaped as its shelves (measured: not
 * Ableton's crossover): its splits and gains (dB) */
static DAW_DEVICE *three_band(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                              const CTUI_JSON *module) {
  DAW_DEVICE *eq3 = add(build, chain, "daw.eq3");
  if (!eq3) {
    return NULL;
  }

  set(eq3, "shape", DAW_EQ3_SHELVES);
  static const char *const GAINS[][2] = {
      {"low_gain", "low"}, {"mid_gain", "mid"}, {"high_gain", "high"}};

  for (size_t i = 0; i < 3; i++) {
    const double value = daw_khs_num(module, GAINS[i][0], 0);
    if (value > DAW_EQ3_TOP_DB) {
      report(build, "a 3-Band EQ's %s gain of %.1f dB: held to our %.0f",
             GAINS[i][1], value, DAW_EQ3_TOP_DB);
    }

    set(eq3, GAINS[i][1], clamp(value, DAW_EQ3_FLOOR_DB, DAW_EQ3_TOP_DB));
  }

  const double lo = daw_khs_num(module, "low_split", 250);
  const double hi = daw_khs_num(module, "high_split", 2500);

  if (lo < 20 || lo > 5000 || hi < 200 || hi > 18000) {
    report(build, "a 3-Band EQ's splits %.0f / %.0f Hz: held to ours", lo, hi);
  }

  set(eq3, "freq low", clamp(lo, 20, 5000));
  set(eq3, "freq high", clamp(hi, 200, 18000));
  build->made = "our 3-Band EQ";

  return eq3;
}

/* --- Carve EQ ------------------------------------------------------------
 */

/* Kilohearts' Carve EQ as daw.graphiceq, the same thing (notes/vst-replace.md
 * "Carve EQ, measured"): its current state's two
 * curves (31 gains in dB each), its mode, mix (an amount on the curves)
 * and gain (dB); its other state (A / B) left out */
static DAW_DEVICE *carve(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                         const CTUI_JSON *module) {
  DAW_DEVICE *graphiceq = add(build, chain, "daw.graphiceq");
  if (!graphiceq) {
    return NULL;
  }

  const CTUI_JSON *current_state = ctui_json_get(module, "current_state");
  static const char *const CURVES[2] = {"band_a", "band_b"};
  int held = 0;

  for (int c = 0; c < 2; c++) {
    const CTUI_JSON *array = ctui_json_get(current_state, CURVES[c]);
    for (int i = 0; i < GEQ_BANDS; i++) {
      const CTUI_JSON *band =
          array && array->type == CTUI_JSON_ARRAY && i < array->count
              ? &array->items[i]
              : NULL;
      const double gain = daw_khs_num(band, "gain", 0);
      held |= gain < -GEQ_RANGE || gain > GEQ_RANGE;
      const uint32_t idx = (uint32_t)(GEQ_A0 + c * GEQ_BANDS + i);

      graphiceq->params[idx] =
          daw_param_clamp(&graphiceq->type->params[idx], (float)gain);
    }
  }

  if (held) {
    report(build, "a Carve EQ's curve past +-%.0f dB: held there", GEQ_RANGE);
  }

  graphiceq->params[GEQ_MODE] =
      strcmp(daw_khs_str(current_state, "eq_mode", "mid_side"), "left_right")
          ? 1.0f
          : 0.0f;
  set(graphiceq, "amount",
      100 * clamp(daw_khs_num(current_state, "mix", 1), 0, 1));
  set(graphiceq, "output",
      clamp(daw_khs_num(current_state, "gain", 0), -30, 30));
  build->made = "our Graphic EQ";

  return graphiceq;
}

/* --- v4d3: the Phaser and the Flanger -------------------------------------
 */

/* Kilohearts' Phaser, measured (notes/vst-replace.md "The
 * Phaser and the Flanger, measured"): its order second-order allpasses at Q 1 /
 * sqrt 2 on the cutoff (40 Hz .. 10 kHz; a notch each, 7 at most, 8 the same),
 * swept by a triangle in octaves from its bottom, depth 4 octaves either way at
 * 1; spread the right side's lead, half a turn at 1 */
#define KHS_PHASER_OCTAVES 4.0

static DAW_DEVICE *phaser(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                          const CTUI_JSON *module) {
  DAW_DEVICE *phaser = add(build, chain, "daw.phaser");
  if (!phaser) {
    return NULL;
  }

  const double order = clamp(daw_khs_num(module, "order", 4), 1, 7);
  set(phaser, "mode", 0);
  set(phaser, "stages", 1);
  set(phaser, "shape", 1);
  set(phaser, "notches", order);
  set(phaser, "freq", clamp(daw_khs_num(module, "cutoff", 800), 40, 10000));
  set(phaser, "amount",
      clamp(daw_khs_num(module, "depth", 0.5), 0, 1) * KHS_PHASER_OCTAVES /
          DAW_PHASER_OCTAVES * 100);
  set(phaser, "rate", clamp(daw_khs_num(module, "rate", 0.5), 0.01, 20));
  set(phaser, "phase", clamp(daw_khs_num(module, "spread", 0), 0, 1) * 180);
  set(phaser, "feedback", 0);
  set(phaser, "dry/wet", clamp(daw_khs_num(module, "mix", 1), 0, 1) * 100);
  build->made = "our Phaser-Flanger";

  return phaser;
}

/* Kilohearts' Flanger on it: its delay our time, its depth and rate the
 * LFO's, spread the right side's lead; barberpole measured
 * (notes/vst-replace.md "The Phaser and the Flanger, measured"): the
 * shift mode, its scroll in Hz */
static DAW_DEVICE *flanger(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                           const CTUI_JSON *module) {
  DAW_DEVICE *phaser = add(build, chain, "daw.phaser");
  if (!phaser) {
    return NULL;
  }

  const double ms = daw_khs_num(module, "delay", 0.002) * 1000;
  const double depth = daw_khs_num(module, "mod_depth", 0.002) * 1000;

  if (ms < 0.1 || ms > 20 || depth > 10) {
    report(build, "a Flanger's delay %.2f ms, depth %.2f ms: held to ours", ms,
           depth);
  }

  set(phaser, "mode", 1);
  set(phaser, "time", clamp(ms, 0.1, 20));
  set(phaser, "depth", clamp(depth, 0, 10));
  set(phaser, "rate", clamp(daw_khs_num(module, "mod_rate", 0.5), 0.01, 20));
  set(phaser, "phase", clamp(daw_khs_num(module, "spread", 0), 0, 1) * 180);
  set(phaser, "feedback",
      clamp(daw_khs_num(module, "feedback", 0), -0.95, 0.95) * 100);
  set(phaser, "barberpole", daw_khs_bool(module, "barberpole", 0));
  set(phaser, "scroll mode", 1);
  set(phaser, "scroll", clamp(daw_khs_num(module, "scroll", 0.5), -2, 2));
  set(phaser, "dry/wet", clamp(daw_khs_num(module, "mix", 1), 0, 1) * 100);

  if (daw_khs_num(module, "phase", 0) != 0) {
    report(build, "a Flanger's phase: left out");
  }

  build->made = "our Phaser-Flanger";
  return phaser;
}

/* --- v4d4: the Reverser ---------------------------------------------------
 */

/* Kilohearts' Reverser as ours: synced its division (none of ours: its
 * ms), its crossfade the share of the slice faded, its mix */
static DAW_DEVICE *reverser(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                            const CTUI_JSON *module) {
  DAW_DEVICE *reverser = add(build, chain, "daw.reverser");
  if (!reverser) {
    return NULL;
  }

  double ms = daw_khs_num(module, "delay_time", 0.25) * 1000;
  int sync = !strcmp(daw_khs_str(module, "sync_mode", "sync"), "sync");

  if (sync) {
    const double beats = beats_of(module);
    const int division = daw_delay_division(beats);

    if (division < 0) {
      sync = 0;
      ms = unsynced_ms(build, "Reverser", beats, ms);
    }

    else {
      set(reverser, "division", division);
    }
  }

  if (!sync && (ms < 10 || ms > 1000 * DAW_REVERSER_MAX_S)) {
    report(build, "a Reverser's time of %.0f ms: held to our 10 .. %d", ms,
           1000 * DAW_REVERSER_MAX_S);
  }

  set(reverser, "sync", sync);
  set(reverser, "time", clamp(ms, 10, 1000 * DAW_REVERSER_MAX_S));
  set(reverser, "crossfade",
      clamp(daw_khs_num(module, "crossfade", 0.3), 0, 1) * 100);
  set(reverser, "dry/wet", clamp(daw_khs_num(module, "mix", 1), 0, 1) * 100);
  build->made = "our Reverser";

  return reverser;
}

/* --- v4d5: the Frequency Shifter ------------------------------------------
 */

static DAW_DEVICE *freq_shifter(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                                const CTUI_JSON *module) {
  DAW_DEVICE *shifter = add(build, chain, "daw.shifter");
  if (!shifter) {
    return NULL;
  }

  const double hz = daw_khs_num(module, "shift", 0);
  if (fabs(hz) > DAW_SHIFTER_MAX_HZ) {
    report(build, "a Frequency Shifter's %.0f Hz: held to our %.0f", hz,
           DAW_SHIFTER_MAX_HZ);
  }

  set(shifter, "mode", 0);
  set(shifter, "shift", clamp(hz, -DAW_SHIFTER_MAX_HZ, DAW_SHIFTER_MAX_HZ));
  set(shifter, "wide", 0);
  set(shifter, "dry/wet", 100);
  build->made = "our Shifter";

  return shifter;
}

/* --- v4d6: the Transient Shaper -------------------------------------------
 */

/* Kilohearts' Transient Shaper as ours (daw.transient is its measured
 * model): attack and sustain -1..1 our +-100 %, speed our speed, pump 0..1
 * our 0..100 %, clip its clip; its sidechain reported (ours hears its own
 * input) */
static DAW_DEVICE *transient(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                             const CTUI_JSON *module) {
  DAW_DEVICE *transient = add(build, chain, "daw.transient");
  if (!transient) {
    return NULL;
  }

  const double speed = daw_khs_num(module, "speed", 1);
  if (speed < 0.2 || speed > 5) {
    report(build, "a Transient Shaper's speed of %g: held to its 0.2 .. 5",
           speed);
  }

  set(transient, "attack",
      clamp(daw_khs_num(module, "attack", 0), -1, 1) * 100);
  set(transient, "sustain",
      clamp(daw_khs_num(module, "sustain", 0), -1, 1) * 100);
  set(transient, "speed", clamp(speed, 0.2, 5));
  set(transient, "pump", clamp(daw_khs_num(module, "pump", 0), 0, 1) * 100);
  set(transient, "clip", daw_khs_bool(module, "clip", 0));
  set(transient, "output", 0);
  set(transient, "dry/wet", 100);
  const char *sidechain =
      daw_khs_str(ctui_json_get(module, "sidechain"), "id", "none");

  if (strcmp(sidechain, "none")) {
    report(build, "a Transient Shaper's sidechain (%s): its own input heard",
           sidechain);
  }

  build->made = "our Transient Shaper";
  return transient;
}

/* --- v4d7: the Pitch Shifter ----------------------------------------------
 */

/* Kilohearts' Pitch Shifter as ours: its pitch, grain size, jitter, mix;
 * its correlated grains as plain ones (reported), its latency mode ours */
static DAW_DEVICE *pitch_shifter(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                                 const CTUI_JSON *module) {
  DAW_DEVICE *pitchshift = add(build, chain, "daw.pitchshift");
  if (!pitchshift) {
    return NULL;
  }

  const double pitch = daw_khs_num(module, "pitch", 0);
  const double ms = daw_khs_num(module, "grain_size", 0.05) * 1000;

  if (pitch < -24 || pitch > 24 || ms < 5 || ms > DAW_PITCHSHIFT_MAX_MS) {
    report(build, "a Pitch Shifter's %g st, a %.0f ms grain: held to ours",
           pitch, ms);
  }

  set(pitchshift, "pitch", clamp(pitch, -24, 24));
  set(pitchshift, "grain", clamp(ms, 5, DAW_PITCHSHIFT_MAX_MS));
  set(pitchshift, "jitter",
      clamp(daw_khs_num(module, "jitter", 0), 0, 1) * 100);
  set(pitchshift, "dry/wet", clamp(daw_khs_num(module, "mix", 1), 0, 1) * 100);

  if (!strcmp(daw_khs_str(module, "algorithm", ""), "correlated")) {
    report(build, "a Pitch Shifter's correlated grains: plain ones");
  }

  build->made = "our Pitch Shifter";
  return pitchshift;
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

DAW_DEVICE *daw_khs_build(DAW_KHS_BUILD *build, DAW_CHAIN *chain,
                          const CTUI_JSON *model) {
  const MAKER *the_maker = maker(daw_khs_str(model, "$type", ""));
  DAW_DEVICE *device = the_maker ? the_maker->make(build, chain, model) : NULL;

  if (device && !daw_khs_enabled(model)) {
    device->bypass = 1;
  }

  return device;
}
