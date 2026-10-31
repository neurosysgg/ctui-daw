/* FL's own effects as ours (fl4; the user's calls, ctui-wm's
 * notes/flp.md "fl4"): a mixer slot's Fruity plugin read from its state
 * (213) and built from our devices, its automation by FL's index onto
 * their parameters --
 *
 * - Parametric EQ 2 -> EQ Eight (its seven bands, its level; a band pass
 *   c-µdsp's shape);
 * - Limiter -> our limiter, or in its compressor mode our compressor;
 * - Reeverb 2 -> our reverb, Delay 2 -> our delay, each in a rack: the
 *   effect wholly wet in one chain at FL's wet level, an empty one at its
 *   dry (FL's levels are apart, our mix is one knob);
 * - Compressor -> our compressor; Soft Clipper -> our saturator;
 *   Balance and Stereo Enhancer -> a Utility (its gain, balance);
 * - Vocodex -> our vocoder (flp_vocodex.c).
 *
 * The layouts are DawVert's (read as documentation); the scales its
 * where it has them, else read off the defaults the user's projects
 * hold most (1000 a linear 1.0 in the limiter, 128 one in the levels,
 * 192 a beat in the delay's time) -- guesses until FL itself pins them,
 * reported. FL's automation value is taken as 0..1 of a parameter's raw
 * range (DawVert's dataset's minimum and maximum).
 *
 * VST2s made ours the same way (ctui-wm's notes/vst-replace.md): mda
 * Overdrive -> our saturator on c-µdsp's root curve; Xfer's OTT -> our
 * Multiband Dynamics, its curves measured; Xfer's LFOTool -> a rack's
 * drawn LFO on a Utility's level (flp_lfotool.c); iZotope's Ozone Imager
 * 2 -> a Utility's width and stereoize (flp_imager.c). */

#include "flp_internal.h"

#include "engine/automation.h"
#include "engine/device.h"
#include "engine/effects/multiband.h"
#include "engine/effects/utility.h"
#include "fx/eq.h"
#include "fx/shape.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* what a slot's plugin became */
enum {
  FX_EQ2 = 1,
  FX_LIMITER,
  FX_COMP_MODE, /* the limiter in its compressor mode */
  FX_REEVERB2,
  FX_DELAY2,
  FX_COMPRESSOR,
  FX_SOFT_CLIPPER,
  FX_LEVEL, /* Balance, Stereo Enhancer: a Utility */
  FX_MDA_OVERDRIVE,
  FX_OTT,
  FX_OTT_BAKED, /* its depth in the ratios: no lane follows it */
  FX_LFOTOOL,
  FX_IMAGER,
  FX_IMAGER_1,
  FX_IMAGER_11,
  FX_OZONE,
  FX_SERUMFX,
};

static int32_t s32(const uint8_t *p, size_t n, size_t k) {
  const size_t at = k * 4;
  if (at + 4 > n) {
    return 0;
  }
  return (int32_t)((uint32_t)p[at] | (uint32_t)p[at + 1] << 8 |
                   (uint32_t)p[at + 2] << 16 | (uint32_t)p[at + 3] << 24);
}

static double gain_db(double g) { return g > 0 ? 20 * log10(g) : -120; }

static void set(DAW_DEVICE *d, const char *name, double v) {
  daw_device_set(d, name, (float)v);
}

static DAW_DEVICE *add(FLP_BUILD *b, DAW_CHAIN *ch, const char *id) {
  DAW_DEVICE *d = daw_chain_add(ch, id);
  if (!d) {
    daw_flp_failed(b);
  }
  return d;
}

/* a rack in ch: a "Dry" chain at dry (empty), a "Wet" one at wet panned
 * pan holding what's added to *wet_out; the rack, NULL out of memory */
static DAW_DEVICE *dry_wet(FLP_BUILD *b, DAW_CHAIN *ch, double dry, double wet,
                           double pan, DAW_CHAIN **wet_out) {
  DAW_DEVICE *rack = add(b, ch, DAW_EFFECT_RACK);
  DAW_CHAIN *w = rack ? daw_rack_add_chain(rack, "Wet") : NULL;
  DAW_CHAIN *d = w ? daw_rack_add_chain(rack, "Dry") : NULL;
  if (!d) {
    daw_flp_failed(b);
    return NULL;
  }
  w->mixer.volume = (float)fmax(wet, 0);
  w->mixer.pan = (float)fmin(fmax(pan, -1), 1);
  d->mixer.volume = (float)fmax(dry, 0);
  *wet_out = w;
  return rack;
}

/* --- Parametric EQ 2 ------------------------------------------------------ */

/* FL's band types: 0 off, 1 low pass, 2 band pass, 3 high pass, 4 notch,
 * 5 low shelf, 6 peak, 7 high shelf */
static int eq_shape(int type, int order) {
  const int steep = order >= 2 || order <= -2; /* FL's slopes: a guess */
  switch (type) {
  case 1:
    return steep ? UDSP_EQ_HIGH_CUT_48 : UDSP_EQ_HIGH_CUT_12;
  case 2:
    return UDSP_EQ_BAND_PASS;
  case 3:
    return steep ? UDSP_EQ_LOW_CUT_48 : UDSP_EQ_LOW_CUT_12;
  case 4:
    return UDSP_EQ_NOTCH;
  case 5:
    return UDSP_EQ_LOW_SHELF;
  case 7:
    return UDSP_EQ_HIGH_SHELF;
  default:
    return UDSP_EQ_BELL;
  }
}

/* a band's width (0..1 of 65536) as our Q, by its type (DawVert's) */
static double eq_q(int type, double w) {
  if (type == 5 || type == 7) {
    return fmax((1 - w) * 1.2, 0.1);
  }
  if (type == 1 || type == 3) {
    return pow(2, (1 - 2 * w) * 5);
  }
  return 1 / ((w + 0.01) * 3);
}

static double eq_freq(double v) { return 20 * pow(1000, v); }

static DAW_DEVICE *eq2(FLP_BUILD *b, DAW_CHAIN *ch, const uint8_t *p,
                       size_t n) {
  DAW_DEVICE *d = add(b, ch, "daw.eq8");
  if (!d) {
    return NULL;
  }
  for (int k = 0; k < 8; k++) {
    char name[32];
    const int type = k < 7 ? s32(p, n, 22 + (size_t)k) : 0;
    snprintf(name, sizeof name, "band%d on", k + 1);
    set(d, name, type != 0);
    if (!type) {
      continue;
    }
    const double gain = s32(p, n, 1 + (size_t)k) / 100.0,
                 freq = eq_freq(s32(p, n, 8 + (size_t)k) / 65536.0),
                 w = s32(p, n, 15 + (size_t)k) / 65536.0;
    snprintf(name, sizeof name, "band%d shape", k + 1);
    set(d, name, eq_shape(type, s32(p, n, 29 + (size_t)k)));
    snprintf(name, sizeof name, "band%d freq", k + 1);
    set(d, name, freq);
    snprintf(name, sizeof name, "band%d gain", k + 1);
    set(d, name, gain);
    snprintf(name, sizeof name, "band%d q", k + 1);
    set(d, name, eq_q(type, w));
  }
  set(d, "output", s32(p, n, 36) / 100.0);
  daw_flp_report(b->doc,
                 "Parametric EQ 2: Parametric EQ (its widths and slopes "
                 "guessed)");
  return d;
}

/* --- Limiter -------------------------------------------------------------- */

/* the limiter's levels: 1000 a linear 1.0 (0 dB) */
static double lim_db(int32_t v) { return gain_db(v / 1000.0); }

static DAW_DEVICE *limiter(FLP_BUILD *b, DAW_CHAIN *ch, const uint8_t *p,
                           size_t n, int *kind) {
  /* 37 ints (the main section's 19, the sidechain's 18), then bytes: the
   * mode the fifth */
  const int comp = n > 152 && p[152] == 1;
  const double gain = lim_db(s32(p, n, 1));
  DAW_DEVICE *d = add(b, ch, comp ? "daw.compressor" : "daw.limiter");
  if (!d) {
    return NULL;
  }
  *kind = comp ? FX_COMP_MODE : FX_LIMITER;
  if (comp) {
    set(d, "threshold", lim_db(s32(p, n, 9)));
    set(d, "attack", s32(p, n, 12) / 100.0);
    set(d, "release", s32(p, n, 13) / 100.0);
    set(d, "makeup", gain);
    daw_flp_report(b->doc, "Limiter in its compressor mode: our compressor "
                           "(its ratio and knee not decoded, its times "
                           "guessed)");
  } else {
    const double ceil = lim_db(s32(p, n, 3));
    set(d, "gain", gain);
    set(d, "ceiling", ceil);
    set(d, "release", s32(p, n, 6) / 100.0);
    if (gain < 0 || ceil > 0) {
      daw_flp_report(b->doc, "Limiter: a gain below 0 dB or a ceiling above "
                             "it: clamped to ours");
    }
    daw_flp_report(b->doc, "Limiter: our limiter (its release guessed)");
  }
  if (s32(p, n, 2) != 1000) {
    daw_flp_report(b->doc, "Limiter: its saturation: left out");
  }
  return d;
}

/* --- Reeverb 2, Delay 2 ------------------------------------------------- */

static DAW_DEVICE *reeverb2(FLP_BUILD *b, DAW_CHAIN *ch, const uint8_t *p,
                            size_t n) {
  if (n < 14 * 4) {
    return NULL;
  }
  DAW_CHAIN *wet;
  DAW_DEVICE *rack =
      dry_wet(b, ch, s32(p, n, 11) / 128.0, s32(p, n, 13) / 128.0, 0, &wet);
  DAW_DEVICE *d = rack ? add(b, wet, "daw.reverb") : NULL;
  if (!d) {
    return NULL;
  }
  set(d, "dry/wet", 100);
  set(d, "low cut", s32(p, n, 1));
  set(d, "high cut", s32(p, n, 2) * 100.0);
  set(d, "predelay", s32(p, n, 3));
  set(d, "size", s32(p, n, 4) * 2.0);
  set(d, "diffusion", s32(p, n, 5));
  set(d, "decay", s32(p, n, 6) / 10.0);
  set(d, "damping", s32(p, n, 7) * 100.0);
  set(d, "width", fmin(fmax(100 + s32(p, n, 10), 0), 100));
  set(d, "modulation", n >= 16 * 4 ? s32(p, n, 15) / 2048.0 * 100 : 0);
  if (s32(p, n, 8) != 100 || s32(p, n, 12) != 64) {
    daw_flp_report(b->doc, "Reeverb 2: its bass multiplier or early "
                           "reflections: left out");
  }
  daw_flp_report(b->doc, "Reeverb 2: our reverb in a dry / wet rack (its "
                         "size and predelay guessed)");
  return rack;
}

/* the delay's time: 192 a beat (a guess: the projects' 192 and 144, a
 * quarter and a dotted eighth); a division of ours (effects.c's DIVS)
 * when it is one */
static void delay_time(DAW_DEVICE *d, int32_t raw, double bpm) {
  static const double DIV_BEATS[] = {0.125, 1.0 / 6, 0.25, 0.375, 1.0 / 3, 0.5,
                                     0.75,  2.0 / 3, 1.0,  1.5,   2.0,     4.0};
  const double beats = raw / 192.0;
  for (int k = 0; k < 12; k++) {
    if (fabs(beats - DIV_BEATS[k]) < 1e-6) {
      set(d, "sync", 1);
      set(d, "link", 1);
      set(d, "div left", k);
      set(d, "div right", k);
      return;
    }
  }
  set(d, "sync", 0);
  set(d, "link", 1);
  set(d, "time left", beats * 60000 / bpm);
  set(d, "time right", beats * 60000 / bpm);
}

static DAW_DEVICE *delay2(FLP_BUILD *b, DAW_CHAIN *ch, const uint8_t *p,
                          size_t n, double bpm) {
  if (n < 32) {
    return NULL;
  }
  DAW_CHAIN *wet;
  DAW_DEVICE *rack = dry_wet(b, ch, s32(p, n, 2) / 128.0, s32(p, n, 1) / 128.0,
                             s32(p, n, 0) / 128.0, &wet);
  DAW_DEVICE *d = rack ? add(b, wet, "daw.delay") : NULL;
  if (!d) {
    return NULL;
  }
  set(d, "dry/wet", 100);
  delay_time(d, s32(p, n, 4), bpm);
  set(d, "feedback", s32(p, n, 3) / 128.0 * 100);
  set(d, "ping pong", s32(p, n, 6) == 2);
  const int32_t cut = s32(p, n, 7);
  set(d, "filter", cut < 128);
  if (cut < 128) {
    set(d, "filter freq", 20 * pow(1000, cut / 128.0));
  }
  if (s32(p, n, 5) || s32(p, n, 6) == 1) {
    daw_flp_report(b->doc, "Delay 2: its stereo offset or inverted feedback: "
                           "left out");
  }
  daw_flp_report(b->doc, "Delay 2: our delay in a dry / wet rack (its time "
                         "and feedback cut guessed)");
  return rack;
}

/* --- the small ones ------------------------------------------------------- */

static DAW_DEVICE *compressor(FLP_BUILD *b, DAW_CHAIN *ch, const uint8_t *p,
                              size_t n) {
  static const float KNEES[] = {0, 6, 7, 15};
  DAW_DEVICE *d = n >= 28 ? add(b, ch, "daw.compressor") : NULL;
  if (!d) {
    return NULL;
  }
  set(d, "threshold", s32(p, n, 1) / 10.0);
  set(d, "ratio", s32(p, n, 2) / 10.0);
  set(d, "makeup", s32(p, n, 3) / 10.0);
  set(d, "attack", s32(p, n, 4) / 10.0);
  set(d, "release", s32(p, n, 5));
  set(d, "knee", KNEES[(uint32_t)s32(p, n, 6) % 4]);
  return d;
}

static DAW_DEVICE *soft_clipper(FLP_BUILD *b, DAW_CHAIN *ch, const uint8_t *p,
                                size_t n) {
  DAW_DEVICE *d = n >= 8 ? add(b, ch, "daw.saturator") : NULL;
  if (!d) {
    return NULL;
  }
  /* its threshold (127 0 dB) as drive into the soft curve, its post gain
   * (128 one) after: a guess */
  const double drive = -gain_db(fmax(s32(p, n, 0), 1) / 127.0);
  set(d, "curve", 0);
  set(d, "drive", drive);
  set(d, "output", gain_db(s32(p, n, 1) / 128.0) - drive);
  daw_flp_report(b->doc, "Soft Clipper: our saturator (guessed)");
  return d;
}

/* a linear gain as a Utility's (its floor silence, +35 its top) */
static double utility_db(double g) {
  return fmin(fmax(gain_db(g), DAW_UTILITY_FLOOR_DB), 35);
}

/* Balance (pan, volume /256) and Stereo Enhancer (pan, volume /256,
 * separation...): a Utility */
static DAW_DEVICE *level_pan(FLP_BUILD *b, DAW_CHAIN *ch, double vol,
                             double pan) {
  DAW_DEVICE *d = add(b, ch, "daw.utility");
  if (!d) {
    return NULL;
  }
  set(d, "gain", utility_db(vol));
  set(d, "balance", fmin(fmax(pan, -1), 1));
  return d;
}

/* --- VST2s ---------------------------------------------------------------- */

/* a VST2's n parameters as FL's wrapper keeps them (record 53): -9, a
 * byte (4 or 5), -2, 12 zeros, their count, the floats (each held to
 * 0..1), then the programs -- FL 12 to 26 alike, a VST3 wrapping the
 * VST2 too; 0 another layout */
static int vst2_params(const uint8_t *p, size_t n, float *v, int count) {
  if (n < 25 + 4 * (size_t)count || s32(p, n, 0) != -9 ||
      s32(p + 5, n - 5, 0) != -2 || s32(p + 21, n - 21, 0) != count) {
    return 0;
  }
  memcpy(v, p + 25, (size_t)count * sizeof *v);
  for (int i = 0; i < count; i++) {
    v[i] = isfinite(v[i]) ? fminf(fmaxf(v[i], 0), 1) : 0;
  }
  return 1;
}

/* past this an mda Overdrive's output goes into a Utility (the
 * saturator's own output's top) */
#define SAT_OUT_TOP 12.0

static double mda_drive(double v) { return 100 * v; }
static double mda_out_db(double v) { return 40 * v - 20; }

/* mda Overdrive (Paul Kellett's; the code in drobilla's mda.lv2): y =
 * lowpass(x + drive (sign(x) sqrt|x| - x)) 10^(2 output - 1) -- our
 * saturator on the root curve at a drive of 0 dB, mda's drive its
 * dry/wet, the output 40 output - 20 dB its own; past its +12 the whole
 * of it in a Utility after (a rack round the two, the slot's one
 * device). Muffle, a one-pole low pass (10^(-1.6 muffle) its
 * coefficient), has no counterpart: reported. FL's wrapper keeps the
 * parameters (record 53) as -9, a byte (4 or 5), -2, 12 zeros, their
 * count, the floats, then the programs -- FL 12 to 25 alike. */
static DAW_DEVICE *mda_overdrive(FLP_BUILD *b, DAW_CHAIN *ch, const uint8_t *p,
                                 size_t n) {
  float v[3];
  if (!vst2_params(p, n, v, 3)) {
    daw_flp_report(b->doc, "mda Overdrive: its parameters unreadable (an "
                           "unknown layout): a placeholder");
    return NULL;
  }
  const double out = mda_out_db(v[2]);
  const int several = out > SAT_OUT_TOP;
  DAW_DEVICE *rack = NULL;
  DAW_CHAIN *c = ch;
  if (several) {
    rack = add(b, ch, DAW_EFFECT_RACK);
    c = rack ? daw_rack_add_chain(rack, "mda Overdrive") : NULL;
    if (rack && !c) {
      daw_flp_failed(b);
    }
  }
  DAW_DEVICE *d = c ? add(b, c, "daw.saturator") : NULL;
  DAW_DEVICE *u = d && several ? add(b, c, "daw.utility") : NULL;
  if (!d || (several && !u)) {
    return NULL;
  }
  set(d, "curve", UDSP_SHAPE_ROOT);
  set(d, "drive", 0);
  set(d, "dry/wet", mda_drive(v[0]));
  set(d, "output", several ? 0 : out);
  if (u) {
    set(u, "gain", out);
  }
  daw_flp_report(b->doc, "mda Overdrive (VST2): our saturator%s",
                 several ? ", its output in a Gain Tool after it" : "");
  if (v[1] > 0) {
    daw_flp_report(b->doc, "mda Overdrive: its muffle (a low pass): left out");
  }
  return several ? rack : d;
}

/* Xfer's OTT, measured (ctui-wm's notes/vst-replace.md v5: the plugin
 * under wine, its curves fitted with ours): three bands split at 88 Hz
 * and 2.5 kHz, each pulled up below one threshold and down above
 * another, a makeup gain, a boost of at most 35 dB and no floor. Its 19
 * parameters (0..1, displays from the plugin): depth, time, in gain, out
 * gain, Clean XOV, the bands' thresholds (low, mid, high), their gains,
 * the upward stages' bypasses, the downward's, the upward strength and
 * the downward. */
enum {
  OTT_DEPTH,
  OTT_TIME,
  OTT_IN,
  OTT_OUT,
  OTT_CLEAN,
  OTT_THRESH,           /* + the band */
  OTT_GAIN = 8,         /* + the band */
  OTT_BYPASS_UP = 11,   /* + the band */
  OTT_BYPASS_DOWN = 14, /* + the band */
  OTT_UP = 17,
  OTT_DOWN,
  OTT_PARAMS,
};

/* each band at OTT's defaults (every knob at its middle, depth 100 %) as
 * ours: thresholds and ratios (100 our infinity), the makeup, the release
 * at time 100 % (ms) -- fitted to its static curves within ~1 dB, its
 * gain's recovery after a level's step within ~1 dB */
static const struct {
  double below, below_ratio, above, above_ratio, out, release;
} OTT_BAND[3] = {
    {-49.46, 4.20, -42.48, 24.53, 15.42, 84},
    {-48.71, 3.56, -38.70, 100, 10.76, 72},
    {-48.18, 3.85, -43.43, 90.18, 14.90, 18},
};
static const char *const OTT_BANDS[3] = {"low", "mid", "high"};

/* its in / out gain knob: 2 v linear under the middle, 1 + 16 (v - 1/2)
 * over it (-48 .. +19.1 dB) */
static double ott_gain_db(double v) {
  return gain_db(v < 0.5 ? 2 * v : 1 + 16 * (v - 0.5));
}

/* its time (0 .. 100 % under the middle, .. 1000 % at the top) as a
 * factor of the releases: (2 v)^2 under, OTT's own % to the 1.6 over --
 * the releases' fit at 50, 550 and 1000 %; its attacks don't move */
static double ott_time(double v) {
  return v <= 0.5 ? 4 * v * v : pow(1 + 18 * (v - 0.5), 1.6);
}

static double ott_amount(double v) { return 100 * v; }
static double ott_out_db(double v) {
  return fmin(fmax(ott_gain_db(v), -24), 24);
}

/* a slope's change (0..1, 1 - 1 / ratio) as our ratio (100: infinity) */
static double ott_ratio(double s) { return s >= 0.99 ? 100 : 1 / (1 - s); }

static DAW_DEVICE *ott(FLP_BUILD *b, DAW_CHAIN *ch, const uint8_t *p, size_t n,
                       int *kind) {
  float v[OTT_PARAMS];
  if (!vst2_params(p, n, v, OTT_PARAMS)) {
    daw_flp_report(b->doc, "OTT: its parameters unreadable (an unknown "
                           "layout): a placeholder");
    return NULL;
  }
  DAW_DEVICE *d = add(b, ch, "daw.multiband");
  if (!d) {
    return NULL;
  }
  const double depth = v[OTT_DEPTH];
  /* the strengths scale the slopes: upward 2 u of its own (past its
   * infinity at u ~ 0.7: OTT's output then rises as the input falls),
   * downward up to its own at 100 % and no further */
  double up[3], down[3];
  int baked = 0;
  for (int k = 0; k < 3; k++) {
    up[k] = v[OTT_BYPASS_UP + k] > 0
                ? 0
                : (1 - 1 / OTT_BAND[k].below_ratio) * 2 * v[OTT_UP];
    down[k] = v[OTT_BYPASS_DOWN + k] > 0
                  ? 0
                  : (OTT_BAND[k].above_ratio >= 100
                         ? 1
                         : 1 - 1 / OTT_BAND[k].above_ratio) *
                        fmin(2 * v[OTT_DOWN], 1);
    baked |= up[k] >= 0.99;
  }
  /* the depth scales every slope as our amount does -- unless an upward
   * one is past what a ratio holds: then the depth goes into the ratios
   * (our amount 100 %) */
  set(d, "amount", baked ? 100 : ott_amount(depth));
  set(d, "time", 100);
  set(d, "low split", 88);
  set(d, "high split", 2500);
  set(d, "detector", 1);
  set(d, "up max", 35);
  set(d, "floor", MB_FLOOR_NONE);
  const double in = ott_gain_db(v[OTT_IN]), out = ott_gain_db(v[OTT_OUT]);
  set(d, "output", out);
  int past = 0, clipped = fabs(in) > 24 || fabs(out) > 24;
  for (int k = 0; k < 3; k++) {
    char name[32];
    const char *band = OTT_BANDS[k];
    /* a threshold knob moves both: +-24 dB at its ends */
    const double shift = 48 * (v[OTT_THRESH + k] - 0.5);
    const double u = baked ? fmin(up[k] * depth, 1) : up[k];
    const double w = baked ? down[k] * depth : down[k];
    past |= baked && up[k] * depth > 1;
    const double makeup =
        OTT_BAND[k].out * log2(1 + depth) + gain_db(2 * v[OTT_GAIN + k]);
    clipped |= fabs(makeup) > 24 || OTT_BAND[k].above + shift < -60;
    snprintf(name, sizeof name, "in %s", band);
    set(d, name, in);
    snprintf(name, sizeof name, "below %s", band);
    set(d, name, OTT_BAND[k].below + shift);
    snprintf(name, sizeof name, "below ratio %s", band);
    set(d, name, ott_ratio(u));
    snprintf(name, sizeof name, "above %s", band);
    set(d, name, OTT_BAND[k].above + shift);
    snprintf(name, sizeof name, "above ratio %s", band);
    set(d, name, ott_ratio(w));
    snprintf(name, sizeof name, "attack %s", band);
    set(d, name, 1);
    snprintf(name, sizeof name, "release %s", band);
    set(d, name, OTT_BAND[k].release * ott_time(v[OTT_TIME]));
    snprintf(name, sizeof name, "out %s", band);
    set(d, name, makeup);
  }
  *kind = baked ? FX_OTT_BAKED : FX_OTT;
  daw_flp_report(b->doc, "OTT (VST2): our Multiband Compressor");
  if (baked) {
    daw_flp_report(b->doc, "OTT: its upward strength past our infinite "
                           "ratio: its depth in the ratios (its automation "
                           "not followed)");
  }
  if (past) {
    daw_flp_report(b->doc, "OTT: an upward slope past infinity: held at it");
  }
  if (clipped) {
    daw_flp_report(b->doc, "OTT: a gain or threshold past our range: held "
                           "at it");
  }
  if (v[OTT_CLEAN] > 0) {
    daw_flp_report(b->doc, "OTT: its Clean XOV: left out");
  }
  return d;
}

int daw_flp_vst2(FLP_BUILD *b, DAW_CHAIN *ch, const char *id, const uint8_t *p,
                 size_t n, int port) {
  DAW_DEVICE *top = NULL;
  int kind = FX_MDA_OVERDRIVE;
  if (!p) {
    p = (const uint8_t *)"";
    n = 0;
  }
  if (!strcmp(id, "Oadm")) {
    top = mda_overdrive(b, ch, p, n);
  } else if (!strcmp(id, "TTfX")) {
    top = ott(b, ch, p, n, &kind);
  } else if (!strcmp(id, "OffX")) {
    top = daw_flp_lfotool(b, ch, p, n, port);
    kind = FX_LFOTOOL;
  } else if (!strcmp(id, "2IOZ")) {
    top = daw_flp_imager(b, ch, p, n, FLP_IMAGER_2);
    kind = FX_IMAGER;
  } else if (!strcmp(id, "MIOZ")) { /* Imager 1: its parameters unknown */
    top = daw_flp_imager(b, ch, p, n, FLP_IMAGER_1);
    kind = FX_IMAGER_1;
  } else if (!strcmp(id, "ZIAZ")) { /* Ozone 11 Imager: the same */
    top = daw_flp_imager(b, ch, p, n, FLP_IMAGER_11);
    kind = FX_IMAGER_11;
  } else if (!strcmp(id, "YsfX")) { /* Xfer's SerumFX */
    top = daw_flp_serumfx(b, ch, p, n);
    kind = FX_SERUMFX;
  } else if (!strcmp(id, "ZOAZ") || !strcmp(id, "UZAZ")) {
    /* Ozone 11, its Equalizer alone (its state the same: one module) */
    top = daw_flp_ozone(b, ch, p, n);
    kind = FX_OZONE;
  }
  if (top) {
    daw_flp_native(b, top, kind);
  }
  return top != NULL;
}

/* --- the whole ------------------------------------------------------------ */

void daw_flp_native(FLP_BUILD *b, DAW_DEVICE *top, int kind) {
  if (!daw_flp_grow(&b->natives, &b->cap_natives, b->n_natives,
                    sizeof *b->natives)) {
    daw_flp_failed(b);
    return;
  }
  b->natives[b->n_natives++] = (FLP_NATIVE){top, kind};
}

double daw_flp_start_bpm(const FLP_BUILD *b) {
  const FLP_DOC *d = b->doc;
  return d->tempo > 0          ? d->tempo
         : d->tempo_coarse > 0 ? d->tempo_coarse + d->tempo_fine / 1000.0
                               : 140;
}

int daw_flp_fx(FLP_BUILD *b, DAW_CHAIN *ch, const char *name, const uint8_t *p,
               size_t n) {
  if (!p) {
    p = (const uint8_t *)"";
    n = 0;
  }
  DAW_DEVICE *top = NULL;
  int kind = 0;
  if (!strcasecmp(name, "Fruity Parametric EQ 2") && n >= 37 * 4) {
    top = eq2(b, ch, p, n);
    kind = FX_EQ2;
  } else if (!strcasecmp(name, "Fruity Limiter") && n >= 37 * 4) {
    top = limiter(b, ch, p, n, &kind);
  } else if (!strcasecmp(name, "Fruity Reeverb 2")) {
    top = reeverb2(b, ch, p, n);
    kind = FX_REEVERB2;
  } else if (!strcasecmp(name, "Fruity Delay 2")) {
    top = delay2(b, ch, p, n, daw_flp_start_bpm(b));
    kind = FX_DELAY2;
  } else if (!strcasecmp(name, "Fruity Compressor")) {
    top = compressor(b, ch, p, n);
    kind = FX_COMPRESSOR;
  } else if (!strcasecmp(name, "Fruity Soft Clipper")) {
    top = soft_clipper(b, ch, p, n);
    kind = FX_SOFT_CLIPPER;
  } else if (!strcasecmp(name, "Vocodex")) {
    top = daw_flp_vocodex(b, ch, p, n);
  } else if (!strcasecmp(name, "Fruity Balance") && n >= 8) {
    top = level_pan(b, ch, s32(p, n, 1) / 256.0, s32(p, n, 0) / 128.0);
    kind = FX_LEVEL;
  } else if (!strcasecmp(name, "Fruity Stereo Enhancer") && n >= 8) {
    top = level_pan(b, ch, s32(p, n, 1) / 256.0, s32(p, n, 0) / 128.0);
    kind = FX_LEVEL;
    if (s32(p, n, 2)) {
      daw_flp_report(b->doc, "Stereo Enhancer: its separation: left out");
    }
  }
  if (top && kind) {
    daw_flp_native(b, top, kind);
  }
  return top != NULL;
}

/* --- their automation ------------------------------------------------------
 */

static int param_index(const DAW_DEVICE *d, const char *name) {
  for (uint32_t i = 0; i < d->type->n_params; i++) {
    if (!strcmp(d->type->params[i].name, name)) {
      return (int)i;
    }
  }
  return -1;
}

/* FL's 0..1 as each parameter's value (its raw range, then its scale) */
static double eq_gain_plain(double v) { return (-1800 + 3600 * v) / 100; }
static double rv_low_cut(double v) { return 3000 * v; }
static double rv_high_cut(double v) { return 221 * v * 100; }
static double rv_predelay(double v) { return 384 * v; }
static double rv_size(double v) { return 200 * v; }
static double rv_percent(double v) { return 100 * v; }
static double rv_decay(double v) { return 20 * v; }
static double rv_damping(double v) { return 221 * v * 100; }
static double dl_feedback(double v) { return 127 * v / 128 * 100; }
static double cp_threshold(double v) { return (-600 + 600 * v) / 10; }
static double cp_ratio(double v) { return 30 * v; }
static double cp_makeup(double v) { return 30 * v; }
static double cp_attack(double v) { return 400 * v; }
static double cp_release(double v) { return 4000 * v; }
static double lv_gain(double v) { return utility_db(320 * v / 256); }
static double lv_pan(double v) { return 2 * v - 1; }
static double im_width(double v) { return 200 * v; }
static double im_stz_time(double v) { return 1 + 19 * v; }

/* the top device's inner effect (a dry / wet rack's wet chain's) */
static DAW_DEVICE *inner(DAW_DEVICE *top) {
  if (daw_rack_inner_n(top)) {
    DAW_CHAIN *w = daw_rack_inner(top, 0);
    return w && w->n_devices ? w->devices[0] : NULL;
  }
  return top;
}

int daw_flp_native_kind(const FLP_BUILD *b, const DAW_DEVICE *top) {
  for (size_t i = 0; i < b->n_natives; i++) {
    if (b->natives[i].top == top) {
      return b->natives[i].kind;
    }
  }
  return 0;
}

int daw_flp_fx_param(const FLP_BUILD *b, DAW_DEVICE *top, uint32_t index,
                     FLP_FXPARAM *out) {
  const int kind = daw_flp_native_kind(b, top);
  if (!kind) {
    return -1;
  }
  if (kind == FLP_NATIVE_KHS) {
    return 0; /* Kilohearts' VST3 parameters' order isn't known */
  }
  DAW_DEVICE *d = inner(top);
  const char *name = NULL;
  char band[32];
  double (*plain)(double) = NULL;
  switch (kind) {
  case FX_EQ2: /* 0-6 the bands' gains, 7-13 their frequencies */
    if (index < 14) {
      snprintf(band, sizeof band, "band%u %s", index % 7 + 1,
               index < 7 ? "gain" : "freq");
      name = band;
      plain = index < 7 ? eq_gain_plain : eq_freq;
    }
    break;
  case FX_REEVERB2: {
    static const char *const NAMES[] = {"low cut", "high cut",  "predelay",
                                        "size",    "diffusion", "decay",
                                        "damping"};
    static double (*const PLAIN[])(double) = {
        rv_low_cut, rv_high_cut, rv_predelay, rv_size,
        rv_percent, rv_decay,    rv_damping};
    if (index < 7) {
      name = NAMES[index];
      plain = PLAIN[index];
    }
    break;
  }
  case FX_DELAY2:
    if (index == 3) {
      name = "feedback";
      plain = dl_feedback;
    }
    break;
  case FX_LEVEL: /* 0 its pan, 1 its level */
    if (index < 2) {
      name = index ? "gain" : "balance";
      plain = index ? lv_gain : lv_pan;
    }
    break;
  case FX_MDA_OVERDRIVE: /* 0 drive, 1 muffle (not ours), 2 output */
    if (index == 0) {
      name = "dry/wet";
      plain = mda_drive;
    } else if (index == 2) {
      /* the Utility's gain past the saturator's top, else its output */
      DAW_CHAIN *c = top != d ? daw_rack_inner(top, 0) : NULL;
      d = c && c->n_devices > 1 ? c->devices[1] : d;
      name = d && !strcmp(d->type->id, "daw.saturator") ? "output" : "gain";
      plain = mda_out_db;
    }
    break;
  case FX_OTT: /* its depth our amount, its out gain our output */
  case FX_OTT_BAKED:
    if (index == OTT_DEPTH && kind == FX_OTT) {
      name = "amount";
      plain = ott_amount;
    } else if (index == OTT_OUT) {
      name = "output";
      plain = ott_out_db;
    }
    break;
  case FX_IMAGER: /* 2 stereoize's time, 3 the width (-100..100 %) */
    if (index == 2) {
      name = "stz time";
      plain = im_stz_time;
    } else if (index == 3) {
      name = "width";
      plain = im_width;
    }
    break;
  case FX_COMPRESSOR: {
    static const char *const NAMES[] = {"threshold", "ratio", "makeup",
                                        "attack", "release"};
    static double (*const PLAIN[])(double) = {cp_threshold, cp_ratio, cp_makeup,
                                              cp_attack, cp_release};
    if (index < 5) {
      name = NAMES[index];
      plain = PLAIN[index];
    }
    break;
  }
  default:
    break;
  }
  const int k = d && name ? param_index(d, name) : -1;
  if (k < 0) {
    return 0;
  }
  *out = (FLP_FXPARAM){d, (uint32_t)k, plain};
  return 1;
}
