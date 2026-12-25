/* iZotope's Ozone 11 made ours (notes/vst-replace.md "Ozone
 * 11"; decided: a rack of our devices): a rack whose chain holds
 * its modules in its chain's order -- the Equalizer and the Post
 * Equalizer as EQ Eights (a mid / side rack around a pair of them when
 * the module works in mid / side: its bands the mid's, its "Aux:" ones
 * the side's), the Dynamics our daw.mbdynamics and the Vintage
 * Compressor our daw.vintagecomp (mid / side racks the same way; their
 * laws measured: the devices' headers), the Maximizer our daw.maximizer
 * (a model fitted to its IRC IV), the others kept a
 * placeholder each (an "izotope" plugin, its module's JSON as its state
 * file; passing audio), reported.
 *
 * Its EQ, measured through the plugin (minimum phase, uncramped: c-µdsp's
 * matched shapes): shape 0 a bell at its Q; 2 RBJ's analog high shelf,
 * its whole twice the knob (the corner's gain), its Q' a law of Q and
 * the gain (Q'^2 = a(g) + b(g) Q, Q from 0.2); 1 the low shelf, taken as
 * its mirror; 12 a first-order high shelf, its whole the knob, centred
 * c(g) times its frequency; 6 / 5 Butterworth cuts, their order by Q
 * (1, 2, 4 or 8); 11 at the corpus' one setting a gentle low shelf (an
 * approximation). The others
 * (resonant and brickwall cuts, 9-10 and 13-15's shelves and bell) left
 * out, reported. */

#include "flp_internal.h"

#include "engine/device.h"
#include "engine/effects/eq8.h"
#include "engine/effects/maximizer.h"
#include "engine/effects/mbdynamics.h"
#include "engine/effects/vintagecomp.h"
#include "fx/eq.h"
#include "json/json.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N(a) (sizeof(a) / sizeof *(a))

/* shape 2's Q' law by gain (dB, its magnitude): Q'^2 = a + b Q */
static const double SHELF_Q[][3] = {
    {0.00, 0.04242, 0.03813},  {0.25, 0.04242, 0.03813},
    {0.50, 0.04236, 0.03811},  {1.00, 0.04213, 0.03804},
    {2.00, 0.04122, 0.03772},  {3.00, 0.03979, 0.03721},
    {4.00, 0.03790, 0.03649},  {6.00, 0.03318, 0.03450},
    {9.00, 0.02529, 0.03041},  {12.00, 0.01816, 0.02555},
    {15.00, 0.01261, 0.02062},
};

/* shape 12's centre over its frequency by gain (dB, its magnitude) */
static const double SHELF6_C[][2] = {
    {0.0, 0.8466}, {0.5, 0.8466},  {1.0, 0.8544},  {2.0, 0.8844},
    {3.0, 0.9314}, {4.0, 0.9923},  {5.0, 1.0643},  {6.0, 1.1455},
    {8.0, 1.3305}, {10.0, 1.5421}, {12.0, 1.7790}, {15.0, 2.1846},
};

/* column col of a table's rows (`gain` first, ascending) at `gain`, by a line
 * */
static double lerp(const double *table, size_t rows, size_t width, size_t col,
                   double gain) {
  for (size_t i = 1; i < rows; i++) {
    const double *a = table + (i - 1) * width;
    const double *band = table + i * width;

    if (gain <= band[0] || i == rows - 1) {
      const double x = (gain - a[0]) / (band[0] - a[0]);
      return a[col] + (x < 0 ? 0 : x > 1 ? 1 : x) * (band[col] - a[col]);
    }
  }

  return table[col];
}

/* the element chain's names from its base64 "Extra Bytes": a byte, then
 * each name's length (u32), the name, a byte */
static int b64(int letter) {
  return letter >= 'A' && letter <= 'Z'   ? letter - 'A'
         : letter >= 'a' && letter <= 'z' ? letter - 'a' + 26
         : letter >= '0' && letter <= '9' ? letter - '0' + 52
         : letter == '+'                  ? 62
         : letter == '/'                  ? 63
                                          : -1;
}

static size_t unbase64(const char *text, unsigned char *out, size_t cap) {
  size_t count = 0;
  unsigned value = 0;
  int bits = 0;

  for (; *text && *text != '='; text++) {
    const int d = b64((unsigned char)*text);
    if (d < 0) {
      continue;
    }

    value = (value << 6) | (unsigned)d;
    bits += 6;

    if (bits >= 8 && count < cap) {
      bits -= 8;
      out[count++] = (unsigned char)(value >> bits);
    }
  }

  return count;
}

#define MODULES 16
#define NAME_MAX_ 48

static int chain_of(const CTUI_JSON *element, char names[MODULES][NAME_MAX_]) {
  const CTUI_JSON *value = daw_flp_iz_value(
      daw_flp_iz_value(element, "ElementChain"), "Extra Bytes");
  const char *text = ctui_json_str(value, "");
  unsigned char bytes[2048];
  const size_t total = unbase64(text, bytes, sizeof bytes);
  int count = 0;

  for (size_t at = 1; at + 4 <= total && count < MODULES;) {
    const uint32_t len = (uint32_t)bytes[at] | (uint32_t)bytes[at + 1] << 8 |
                         (uint32_t)bytes[at + 2] << 16 |
                         (uint32_t)bytes[at + 3] << 24;
    at += 4;

    if (len >= NAME_MAX_ || len > total - at) {
      break;
    }

    memcpy(names[count], bytes + at, len);
    names[count++][len] = 0;
    at += len + 1;
  }

  return count;
}

/* a module's member (pre "" the mid's or the module's, "Aux: " the
 * side's) */
static const CTUI_JSON *member(const CTUI_JSON *module, const char *pre,
                               const char *key) {
  char k[96];
  snprintf(k, sizeof k, "%s%s", pre, key);
  return daw_flp_iz_value(module, k);
}

static double num(const CTUI_JSON *module, const char *pre, const char *key,
                  double fallback) {
  return ctui_json_num(member(module, pre, key), fallback);
}

/* EQ Eight's `band` set: on, a c-µdsp shape, Hz, dB, Q (our ranges) */
static void band(DAW_DEVICE *eq, int band, int on, int shape, double hz,
                 double db, double q) {
  char key[32];
  snprintf(key, sizeof key, "band%d on", band + 1);
  daw_device_set(eq, key, (float)on);
  snprintf(key, sizeof key, "band%d shape", band + 1);
  daw_device_set(eq, key, (float)shape);
  snprintf(key, sizeof key, "band%d freq", band + 1);
  daw_device_set(eq, key, (float)hz);
  snprintf(key, sizeof key, "band%d gain", band + 1);
  daw_device_set(eq, key, (float)db);
  snprintf(key, sizeof key, "band%d q", band + 1);
  daw_device_set(eq, key, (float)q);
}

/* a cut's order by its Q (shapes 5 and 6: Butterworth, -3 dB at its
 * frequency; measured): 1, 2, 4 or 8 */
static int cut_order(double q) {
  return q < 1.0425 ? 1 : q < 3.575 ? 2 : q < 8.625 ? 4 : 8;
}

/* an Ozone EQ's eight bands (pre the side's or the mid's) onto eq; the
 * bands left out counted in *off, approximations in *approx, gains held
 * at our range in *held. A cut of the fourth order takes a band left
 * free for its second section. */
static void eq_bands(DAW_DEVICE *eq, const CTUI_JSON *module, const char *pre,
                     int *off, int *approx, int *held) {
  int used[EQ8_BANDS] = {0};
  int second[EQ8_BANDS];
  int n_second = 0;
  double second_hz[EQ8_BANDS];

  for (int b = 0; b < EQ8_BANDS; b++) {
    char key[40];
    snprintf(key, sizeof key, "Band %d Enable", b + 1);
    const int on = ctui_json_bool(member(module, pre, key), 0);
    snprintf(key, sizeof key, "Band %d Shape", b + 1);
    const int shape = ctui_json_int(member(module, pre, key), 0);
    snprintf(key, sizeof key, "Band %d Frequency", b + 1);
    const double hz = num(module, pre, key, 1000);
    snprintf(key, sizeof key, "Band %d Gain", b + 1);
    const double value = num(module, pre, key, 0);
    snprintf(key, sizeof key, "Band %d Q", b + 1);
    const double q = num(module, pre, key, 0.707);

    band(eq, b, 0, UDSP_EQ_BELL_MATCHED, hz, 0, 0.71);
    if (!on) {
      continue;
    }

    double our_db = value;
    double our_q = q;
    double our_hz = hz;
    int ours;
    const double m = fmin(fabs(value), 15.0);

    switch (shape) {
    case 0:
      ours = UDSP_EQ_BELL_MATCHED;
      break;
    case 1:
    case 2: {
      ours =
          shape == 2 ? UDSP_EQ_HIGH_SHELF_MATCHED : UDSP_EQ_LOW_SHELF_MATCHED;
      const double a = lerp(SHELF_Q[0], N(SHELF_Q), 3, 1, m);
      const double s = lerp(SHELF_Q[0], N(SHELF_Q), 3, 2, m);

      our_q = sqrt(a + s * fmax(q, 0.2));
      our_db = 2 * (value < 0 ? -m : m);
      *approx += shape == 1; /* the low shelf: the high one's laws */
      break;
    }

    case 5:
    case 6: {
      const int high = shape == 6;
      const int order = cut_order(q);

      our_db = 0;
      our_q = 0.7071;

      if (order == 1) {
        ours = high ? UDSP_EQ_LOW_CUT_6 : UDSP_EQ_HIGH_CUT_6;
      }

      else if (order == 8) {
        ours = high ? UDSP_EQ_LOW_CUT_48 : UDSP_EQ_HIGH_CUT_48;
      }

      else {
        ours = high ? UDSP_EQ_LOW_CUT_12 : UDSP_EQ_HIGH_CUT_12;
        if (order == 4) {
          /* two sections of the fourth-order Butterworth */
          our_q = 0.5412;
          second[n_second] = ours;
          second_hz[n_second++] = hz;
        }
      }

      break;
    }

    case 12:
      ours = UDSP_EQ_HIGH_SHELF_6;
      our_hz = hz * lerp(SHELF6_C[0], N(SHELF6_C), 2, 1, m);
      our_db = value < 0 ? -m : m;
      break;
    case 11:
      /* measured at the corpus' one setting (106.6 Hz, -3.68 dB, Q 12) */
      ours = UDSP_EQ_LOW_SHELF_MATCHED;
      our_hz = hz * 0.1426;
      our_db = value * 0.8514;
      our_q = 0.5563;
      (*approx)++;
      break;
    default:
      (*off)++;
      continue;
    }

    *held += fabs(our_db) > 18;
    used[b] = 1;
    band(eq, b, 1, ours, our_hz, fmin(fmax(our_db, -18), 18),
         fmin(fmax(our_q, 0.1), 18));
  }

  for (int k = 0, b = 0; k < n_second; k++) {
    while (b < EQ8_BANDS && used[b]) {
      b++;
    }

    if (b == EQ8_BANDS) {
      (*approx)++; /* no band free: the cut at 12 dB an octave */
      continue;
    }

    used[b] = 1;
    band(eq, b, 1, second[k], second_hz[k], 0, 1.3066);
  }
}

/* an Ozone EQ module as an EQ Eight (or a mid / side pair); 0 failed */
static int eq_module(DAW_CHAIN *chain, const CTUI_JSON *module,
                     const char *name, int *off, int *approx, int *held) {
  const int ms =
      ctui_json_int(daw_flp_iz_value(module, "Processing Mode"), 0) == 1;
  const double scale =
      ctui_json_num(daw_flp_iz_value(module, "Gain Scaling Amount"), 100);
  DAW_CHAIN *chains[2] = {chain, NULL};

  if (ms) {
    DAW_DEVICE *rack = daw_chain_add(chain, DAW_EFFECT_RACK);
    if (!rack) {
      return 0;
    }

    rack->split = DAW_RACK_MID_SIDE;
    char n[64];

    snprintf(n, sizeof n, "%.47s Mid", name);
    chains[0] = daw_rack_add_chain(rack, n);
    snprintf(n, sizeof n, "%.47s Side", name);
    chains[1] = chains[0] ? daw_rack_add_chain(rack, n) : NULL;

    if (!chains[1]) {
      return 0;
    }
  }

  for (int k = 0; k < (ms ? 2 : 1); k++) {
    DAW_DEVICE *eq = daw_chain_add(chains[k], "daw.eq8");
    if (!eq) {
      return 0;
    }

    daw_device_set(eq, "scale", (float)scale);
    eq_bands(eq, module, k ? "Aux: " : "", off, approx, held);
  }

  return 1;
}

/* the Dynamics' knobs, the main's or "Aux: "'s */
static double dyn_num(const CTUI_JSON *module, const char *pre, const char *key,
                      double dflt) {
  char k[64];
  snprintf(k, sizeof k, "%s%s", pre, key);
  return ctui_json_num(daw_flp_iz_value(module, k), dflt);
}

static double clampd(double x, double lo, double hi) {
  return x < lo ? lo : x > hi ? hi : x;
}

/* one channel's Dynamics as a daw.mbdynamics: its active bands in order
 * (as its Imager's), each band's compressor and "Lim" stage (the knee
 * 1.48 x the knob, 20 as 10; the stage's ratio at most 30); a bypassed
 * band passes as it is. Its mode 0, a sidechain filter and the auto gain
 * approximated (not ours: the corpus has none). 0 failed */
static int dyn_channel(DAW_CHAIN *chain, const CTUI_JSON *module,
                       const char *pre, int *approx) {
  DAW_DEVICE *mbdynamics = daw_chain_add(chain, "daw.mbdynamics");
  if (!mbdynamics) {
    return 0;
  }

  int band[MB_LP_BANDS];
  int count = 0;

  for (int k = 0; k < MB_LP_BANDS; k++) {
    char key[40];
    snprintf(key, sizeof key, "Band %d Active", k);

    if (ctui_json_bool(daw_flp_iz_value(module, key), 1)) {
      band[count++] = k;
    }
  }

  if (count == 0) {
    band[count++] = 0;
  }

  *approx += count != (int)dyn_num(module, "", "Num Bands", 4) ||
             (int)dyn_num(module, pre, "Mode", 2) == 0 ||
             (int)dyn_num(module, pre, "Sidechain Filter Mode", 0) != 0 ||
             ctui_json_bool(daw_flp_iz_value(module, "Auto Gain Enable"), 0);
  daw_device_set(mbdynamics, "bands", (float)count);
  double lo = 20;

  for (int k = 0; k < count - 1; k++) {
    char key[40];
    char ours[40];

    snprintf(key, sizeof key, "Crossover Cutoff %d", k + 1);
    lo = clampd(dyn_num(module, "", key, lo), lo, 20000);
    snprintf(ours, sizeof ours, "split %d", k + 1);
    daw_device_set(mbdynamics, ours, (float)lo);
  }

  for (int j = 0; j < count; j++) {
    const int idx = band[j];
    char key[64];
    char ours[48];
    snprintf(key, sizeof key, "Band %d Bypass", idx);
    const int bypass = ctui_json_bool(daw_flp_iz_value(module, key), 0);
#define SET(our, val)                                                          \
  (snprintf(ours, sizeof ours, "band%d " our, j + 1),                          \
   daw_device_set(mbdynamics, ours, (float)(val)))
#define KNOB(name, dflt)                                                       \
  (snprintf(key, sizeof key, "Band %d " name, idx + 1),                        \
   dyn_num(module, pre, key, dflt))
    SET("threshold", clampd(KNOB("Comp Threshold", 0), -60, 0));
    SET("ratio", clampd(KNOB("Comp Ratio", 1), 1, 100));
    SET("knee", 1.48 * clampd(KNOB("Comp Soft Knee", 0), 0, 10));
    SET("attack", clampd(KNOB("Comp Attack", 20), 0.1, 1000));
    SET("release", clampd(KNOB("Comp Release", 100), 1, 5000));
    SET("lim on", 1);
    SET("lim threshold", clampd(KNOB("Lim Threshold", 0), -60, 0));
    SET("lim ratio", clampd(KNOB("Lim Ratio", 1), 1, 30));
    SET("lim knee", 1.48 * clampd(KNOB("Lim Soft Knee", 0), 0, 10));
    SET("lim attack", clampd(KNOB("Lim Attack", 20), 0.1, 1000));
    SET("lim release", clampd(KNOB("Lim Release", 100), 1, 5000));
    SET("gain", bypass ? 0 : clampd(KNOB("Gain", 0), -24, 24));
    SET("mix", bypass ? 0 : clampd(KNOB("Mix", 100), 0, 100));
#undef SET
#undef KNOB
  }

  daw_device_set(mbdynamics, "detector",
                 (int)dyn_num(module, pre, "Detection Method", 0) != 0);
  daw_device_set(
      mbdynamics, "mix",
      (float)clampd(dyn_num(module, pre, "Global Mix", 100), 0, 100));
  daw_device_set(
      mbdynamics, "output",
      (float)clampd(dyn_num(module, pre, "Global Gain", 0), -24, 24));

  return 1;
}

/* the Dynamics (a mid / side rack around a pair when the module works in
 * mid / side; a bypassed side left empty, passing); 0 failed */
static int dyn_module(DAW_CHAIN *chain, const CTUI_JSON *module, int *approx) {
  if (ctui_json_int(daw_flp_iz_value(module, "Processing Mode"), 0) != 1) {
    return dyn_channel(chain, module, "", approx);
  }

  DAW_DEVICE *rack = daw_chain_add(chain, DAW_EFFECT_RACK);
  if (!rack) {
    return 0;
  }

  rack->split = DAW_RACK_MID_SIDE;
  DAW_CHAIN *chains[2];

  chains[0] = daw_rack_add_chain(rack, "Dynamics Mid");
  chains[1] = chains[0] ? daw_rack_add_chain(rack, "Dynamics Side") : NULL;

  if (!chains[1]) {
    return 0;
  }

  static const char *const BYPASS[] = {"Bypass Main", "Bypass Aux"};
  for (int k = 0; k < 2; k++) {
    if (!ctui_json_bool(daw_flp_iz_value(module, BYPASS[k]), 0) &&
        !dyn_channel(chains[k], module, k ? "Aux: " : "", approx)) {
      return 0;
    }
  }

  return 1;
}

/* one channel's Vintage Compressor as a daw.vintagecomp (its knobs'
 * ranges Ozone's; "Makeup Gain" the output). Smooth (fitted on one
 * setting), its sidechain soloed and its stereo mode (the channels'
 * link not measured) approximated. 0 failed */
static int vc_channel(DAW_CHAIN *chain, const CTUI_JSON *module,
                      const char *pre, int *approx) {
  DAW_DEVICE *vintagecomp = daw_chain_add(chain, "daw.vintagecomp");
  if (!vintagecomp) {
    return 0;
  }

  const int mode = (int)clampd(dyn_num(module, pre, "Knee Mode", 1), 0, 2);
  *approx += mode == VC_SMOOTH ||
             ctui_json_bool(daw_flp_iz_value(module, "Solo Sidechain"), 0) ||
             (int)dyn_num(module, "", "Processing Mode", 0) != 1;
#define SET(our, key, dflt, lo, hi)                                            \
  daw_device_set(vintagecomp, our,                                             \
                 (float)clampd(dyn_num(module, pre, key, dflt), lo, hi))
  SET("threshold", "Threshold", -12, -60, 0);
  SET("ratio", "Ratio", 2, 1, 20);
  SET("attack", "Attack", 20, 0.1, 100);
  SET("release", "Master Release", 80, 30, 150);
  daw_device_set(vintagecomp, "mode", (float)mode);
  SET("sc high pass", "Sidechain Highpass Frequency", 20, 20, 400);
  SET("sc bell freq", "Sidechain Bell Frequency", 2000, 800, 9000);
  SET("sc bell gain", "Sidechain Bell Gain", 0, -8, 8);
  SET("sc bell q", "Sidechain Bell Q", 0.3, 0.1, 4);
  SET("sc shelf freq", "Sidechain High Shelf Frequency", 6000, 4000, 12000);
  SET("sc shelf gain", "Sidechain High Shelf Gain", 0, -8, 8);
  SET("output", "Makeup Gain", 0, -24, 24);
#undef SET
  char key[64];

  snprintf(key, sizeof key, "%sAuto Gain Compensation", pre);
  daw_device_set(vintagecomp, "auto gain",
                 ctui_json_bool(daw_flp_iz_value(module, key), 1) ? 1.0f
                                                                  : 0.0f);
  return 1;
}

/* the Vintage Compressor, as the Dynamics: a mid / side rack around a
 * pair when it works in mid / side; 0 failed */
static int vc_module(DAW_CHAIN *chain, const CTUI_JSON *module, int *approx) {
  *approx += ctui_json_bool(daw_flp_iz_value(module, "Auto Gain Enable"), 0);
  if (ctui_json_int(daw_flp_iz_value(module, "Processing Mode"), 0) != 1) {
    return vc_channel(chain, module, "", approx);
  }

  DAW_DEVICE *rack = daw_chain_add(chain, DAW_EFFECT_RACK);
  if (!rack) {
    return 0;
  }

  rack->split = DAW_RACK_MID_SIDE;
  DAW_CHAIN *chains[2];

  chains[0] = daw_rack_add_chain(rack, "Feedback Compressor Mid");
  chains[1] =
      chains[0] ? daw_rack_add_chain(rack, "Feedback Compressor Side") : NULL;

  if (!chains[1]) {
    return 0;
  }

  static const char *const BYPASS[] = {"Bypass Main", "Bypass Aux"};
  for (int k = 0; k < 2; k++) {
    if (!ctui_json_bool(daw_flp_iz_value(module, BYPASS[k]), 0) &&
        !vc_channel(chains[k], module, k ? "Aux: " : "", approx)) {
      return 0;
    }
  }

  return 1;
}

/* the Maximizer as a daw.maximizer ("Gain" its gain, "Margin" its
 * ceiling): a model fitted at the corpus' one setup -- IRC IV ("Mode" 3)
 * in the "Transient" style, Character 1.85, Transient Shaping 83 %, the
 * stereo link 43 %, its soft clip, low-level boost, intersample
 * prevention and auto gain off --, approximated (counted) away from it;
 * 0 failed */
static int mx_module(DAW_CHAIN *chain, const CTUI_JSON *module, int *approx) {
  DAW_DEVICE *maximizer = daw_chain_add(chain, "daw.maximizer");
  if (!maximizer) {
    return 0;
  }
#define V(key, dflt) ctui_json_num(daw_flp_iz_value(module, key), dflt)
#define ON(key) ctui_json_bool(daw_flp_iz_value(module, key), 0)
  *approx =
      (int)V("Mode", 3) != 3 || (int)V("Spectral Shaping Style", 2) != 2 ||
      fabs(V("Character", 1.85) - 1.85) > 0.05 ||
      fabs(V("Transient Shaping", 83.2) - 83.2) > 1.0 ||
      fabs(V("Stereo Link", 43.1) - 43.1) > 1.0 ||
      fabs(V("Stereo Transient Link Amount", 43.1) - 43.1) > 1.0 ||
      !ctui_json_bool(daw_flp_iz_value(module, "Enable Transient Shaping"),
                      1) ||
      !ctui_json_bool(daw_flp_iz_value(module, "Enable Stereo Link"), 1) ||
      ON("EnableSoftClipping") || ON("EnableLowLevelBoost") ||
      ON("Prevent Intersample Clipping") || ON("Auto Gain Enable");
  daw_device_set(maximizer, "gain", (float)clampd(V("Gain", 0), 0, 20));
  daw_device_set(maximizer, "ceiling",
                 (float)clampd(V("Margin", -0.1), -20, 0));
#undef V
#undef ON
  return 1;
}

/* a module that changes nothing where it is: Clarity, Master Rebalance
 * and Stabilizer at amount 0, the Stereo Imager flat */
static int neutral(const CTUI_JSON *module, const char *name) {
  if (!strcmp(name, "Clarity") || !strcmp(name, "Stabilizer")) {
    return ctui_json_num(daw_flp_iz_value(module, "Amount"), 1) == 0;
  }

  if (!strcmp(name, "Master Rebalance")) {
    return ctui_json_num(daw_flp_iz_value(module, "SourceGain"), 1) == 0;
  }

  if (!strcmp(name, "Stereo Imager")) {
    for (int k = 1; k <= 4; k++) {
      char key[40];
      snprintf(key, sizeof key, "Band %d Width Percent", k);

      if (ctui_json_num(daw_flp_iz_value(module, key), 1) != 0) {
        return 0;
      }
    }

    return !ctui_json_bool(daw_flp_iz_value(module, "Enable Stereoizer"), 1) &&
           !ctui_json_bool(daw_flp_iz_value(module, "Recover Sides Enabled"),
                           1);
  }

  return 0;
}

/* a module kept a placeholder (passing audio): an "izotope" plugin, its
 * module's JSON its state file; 0 failed */
static int placeholder(FLP_BUILD *build, DAW_CHAIN *chain,
                       const CTUI_JSON *module, const char *name) {
  char full[80];
  snprintf(full, sizeof full, "Ozone 11 %.47s", name);
  DAW_PLUGIN *plugin =
      daw_plugin_add(build->p, "izotope", full, "iZotope", "ZOAZ");
  DAW_DEVICE *missing = plugin ? daw_chain_add(chain, "daw.missing") : NULL;

  if (!missing) {
    return 0;
  }

  missing->data = plugin;
  if (build->files && build->files->state) {
    CTUI_BUF buf = {0};
    ctui_json_write(&buf, module);
    char file[96];

    snprintf(file, sizeof file, "%s.json", full);
    plugin->state =
        buf.s ? build->files->state(build->files->user, file, buf.s, buf.len)
              : NULL;
    free(buf.s);
  }

  return 1;
}

DAW_DEVICE *daw_flp_ozone(FLP_BUILD *build, DAW_CHAIN *chain,
                          const uint8_t *bytes, size_t len) {
  CTUI_JSON *value = daw_flp_iz_state(bytes, len, DAW_FLP_IZ_MAGIC);
  const CTUI_JSON *element =
      daw_flp_iz_value(daw_flp_iz_value(value, "DSP State"), "DSP Elements");
  char names[MODULES][NAME_MAX_];
  const int count = element ? chain_of(element, names) : 0;
  const CTUI_JSON *global = daw_flp_iz_value(element, "Global");

  if (!count || ctui_json_bool(daw_flp_iz_value(global, "Global Bypass"), 0)) {
    daw_flp_report(build->doc, "Ozone 11: %s: a placeholder",
                   !element ? "a state not read"
                   : !count ? "no modules in its chain"
                            : "bypassed whole");
    ctui_json_free(value);
    return NULL;
  }

  DAW_DEVICE *rack = daw_chain_add(chain, DAW_EFFECT_RACK);
  DAW_CHAIN *ozone_11_chain =
      rack ? daw_rack_add_chain(rack, "Ozone 11") : NULL;
  int ok = ozone_11_chain != NULL;
  int off = 0;
  int approx = 0;
  int held = 0;
  int dyn_approx = 0;
  int vc_approx = 0;
  int mx_approx = 0;
  char ours[160] = "";
  char kept[160] = "";
  char left[160] = "";

  for (int k = 0; ok && k < count; k++) {
    const CTUI_JSON *module = daw_flp_iz_value(element, names[k]);
    char *list = NULL;

    if (!module || ctui_json_bool(daw_flp_iz_value(module, "Bypass"), 0) ||
        neutral(module, names[k])) {
      list = left;
    }

    else if (!strcmp(names[k], "Equalizer") ||
             !strcmp(names[k], "Post Equalizer")) {
      ok = eq_module(ozone_11_chain, module, names[k], &off, &approx, &held);
      list = ours;
    }

    else if (!strcmp(names[k], "Dynamics")) {
      ok = dyn_module(ozone_11_chain, module, &dyn_approx);
      list = ours;
    }

    else if (!strcmp(names[k], "Vintage Compressor")) {
      ok = vc_module(ozone_11_chain, module, &vc_approx);
      list = ours;
    }

    else if (!strcmp(names[k], "Maximizer")) {
      ok = mx_module(ozone_11_chain, module, &mx_approx);
      list = ours;
    }

    else {
      ok = placeholder(build, ozone_11_chain, module, names[k]);
      list = kept;
    }

    snprintf(list + strlen(list), 160 - strlen(list), "%s%.47s",
             list[0] ? ", " : "", names[k]);
  }

  ctui_json_free(value);
  if (!ok) {
    daw_flp_failed(build);
    return NULL;
  }

  daw_flp_report(build->doc, "Ozone 11: our rack (ours: %s%s%s%s%s)",
                 ours[0] ? ours : "none",
                 kept[0] ? "; kept placeholders: " : "", kept,
                 left[0] ? "; left out (off or neutral): " : "", left);
  if (dyn_approx) {
    daw_flp_report(build->doc,
                   "Ozone 11: its Dynamics approximated (%d of its channels: "
                   "bands, mode 0, a sidechain filter or the auto gain)",
                   dyn_approx);
  }

  if (vc_approx) {
    daw_flp_report(build->doc,
                   "Ozone 11: its Vintage Compressor approximated (%d of its "
                   "channels: smooth, a soloed sidechain, stereo mode or the "
                   "module's auto gain)",
                   vc_approx);
  }

  if (mx_approx) {
    daw_flp_report(build->doc, "Ozone 11: its Maximizer approximated (a mode, "
                               "style or setting away from the one measured)");
  }

  if (off || approx || held) {
    daw_flp_report(build->doc,
                   "Ozone 11: its EQ bands -- %d of a shape not ours left out, "
                   "%d approximated, %d held at +-18 dB",
                   off, approx, held);
  }

  return rack;
}
