/* iZotope's Ozone Imager 2 made ours (notes/vst-replace.md
 * v6b): a Utility -- its width the band's, its stereoize Ozone's. Ozone
 * Imager 1 too (VST2 "ZOIM"; step 2): the same JSON under another magic,
 * the Stereo Imager's members flat in "ElementChain" ("Stereo ImagerBand 1
 * Width Percent"), one stereoizer -- Imager 2's I to the sample (Ozone 8's
 * Imager, which it came from, measured against it).
 *
 * Measured from the plugin itself (a local copy under wine): the state,
 * the VST2's chunk (FL's record 53 past its 21 bytes) or the VST3's --
 * Steinberg's wrapper of the VST2, its component's record --, is
 * iZotope's: "de 8a 68 00", a version, the compressed and the plain
 * length, zlib, then JSON (every value {"Type": ..., "Value": ...}, the
 * modules under "DSP State" / "DSP Elements"). Of it the corpus moves
 * only the Stereo Imager's band 1 width (-100..100 %), its stereoizer's
 * switch, mode (I, II) and delay (1..20 ms); everything else at its
 * default is checked, one off it keeps the placeholder, reported.
 *
 * The width keeps the mid and scales the side by 1 + w / 100: our width
 * 100 + w %, to the bit. Stereoize adds w / 100 (none at w <= 0) of the
 * mid, filtered, to the side: I the mid the delay back -- our Utility's
 * delay, to the bit --; II a velvet-noise decorrelator over the delay
 * (2 + 2 round((ms - 1) / 0.95) taps, four segments at 0.2125, 0.1375,
 * 0.0875 and 0.05) -- our diffuser draws its own taps to the same
 * structure (the energy Ozone's, the places not). The Utility's
 * stereoize follows the width past 100 % in the same way, so the width's
 * automation moves both, as in Ozone.
 *
 * Ozone 11 Imager (a VST3 wrapping VST2 "ZIAZ"; notes/vst-replace.md
 * "Ozone 11 Imager"): the same module in up to four
 * bands -- each band whose "Band k Active" is on (k 0..3, its width "Band
 * k + 1"), in order, split at the first cutoffs ("Num Bands" only the
 * screen's). Its crossover is Linkwitz-Riley's magnitudes at linear phase
 * (384 frames late). Each band the law above, measured to
 * the sample; Recover Sides puts what a band's width takes off its side,
 * turned 90 degrees, into its mid at the gain offset (the plugin then
 * 1225 frames late). It all comes across as our Imager (daw.imager: the
 * same at linear phase, its knobs Ozone's). */

#include "flp_internal.h"

#include "core/deflate.h"
#include "engine/device.h"
#include "engine/effects/utility.h"
#include "json/json.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC DAW_FLP_IZ_MAGIC
#define MAGIC_1 "\x52\xc1\x32\x00" /* Imager 1's */
#define PLAIN_MAX (1u << 20)       /* its JSON (the corpus': 23 kB) */
#define N(a) (sizeof(a) / sizeof *(a))
#define BANDS 4 /* Ozone 11 Imager's */

static uint32_t u32(const uint8_t *bytes) {
  return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
         (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

CTUI_JSON *daw_flp_iz_state(const uint8_t *bytes, size_t len,
                            const char *magic) {
  const uint8_t *mask = NULL;
  for (size_t i = 0; !mask && i + 16 <= len; i++) {
    mask = memcmp(bytes + i, magic, 4) ? NULL : bytes + i;
  }

  if (!mask) {
    return NULL;
  }

  /* Ozone 11's length counts 4 bytes past its stream: zlib ends it, so
   * whatever the record holds of it will do */
  const size_t left = (size_t)(bytes + len - mask) - 16;
  const uint32_t plen = u32(mask + 12);
  const size_t clen = u32(mask + 8) < left ? u32(mask + 8) : left;

  if (plen == 0 || plen > PLAIN_MAX) {
    return NULL;
  }

  char *text = malloc((size_t)plen + 1);
  if (!text) {
    return NULL;
  }

  CTUI_JSON *value = NULL;
  if (ctui_inflate_zlib(mask + 16, clen, (unsigned char *)text, plen) == 0 &&
      !memchr(text, 0, plen)) {
    text[plen] = 0;
    char err[128];

    value = ctui_json_parse(text, err, sizeof err);
  }

  free(text);
  return value;
}

const CTUI_JSON *daw_flp_iz_value(const CTUI_JSON *object, const char *key) {
  return ctui_json_get(ctui_json_get(object, key), "Value");
}

/* the Stereo Imager's member key: Imager 2's in its module, Imager 1's
 * flat in the chain, prefixed */
static const CTUI_JSON *imager(const CTUI_JSON *element, int which,
                               const char *key) {
  if (which != FLP_IMAGER_1) {
    return daw_flp_iz_value(daw_flp_iz_value(element, "Stereo Imager"), key);
  }

  char flat[96];
  snprintf(flat, sizeof flat, "Stereo Imager%s", key);
  return daw_flp_iz_value(daw_flp_iz_value(element, "ElementChain"), flat);
}

/* the settings checked at Ozone's defaults: a module's member, false or 0
 * (missing passes: older states, and either version, lack some) */
typedef struct {
  const char *module, *key;
} AT_REST;

static const AT_REST REST[] = {
    {"Global", "Global Bypass"},
    {"Global", "Global AutoGain Enable"},
    {"Stereo Imager", "Bypass"},
    {"Stereo Imager", "Band 0 Bypass"},
    {"Stereo Imager", "Band 0 Solo"},
    {"Stereo Imager", "Band 1 Band Delay"},
    {"Stereo Imager", "Prevent Antiphase"},
    {"Stereo Imager", "Auto Gain Enable"},
    {"ChannelOps", "Mono"},
    {"ChannelOps", "Invert L"},
    {"ChannelOps", "Invert R"},
    {"ChannelOps", "Switch L/R"},
    {"ChannelOps", "Rotate Phase"},
    {"Gain Input", "Bypass"},
    {"Gain Input", "Auto Gain Enable"},
    {"Gain Input", "Gain Input Left"},
    {"Gain Input", "Gain Input Right"},
    {"Gain Input", "Gain Output Left"},
    {"Gain Input", "Gain Output Right"},
    {"Gain Input", "Gain Output Trim"},
    {"Gain Input", "Gain Input Locked"},
    {"Gain Input", "Gain Input Locked Offset"},
    {"Gain Output", "Bypass"},
    {"Gain Output", "Auto Gain Enable"},
    {"Gain Output", "Gain Input Left"},
    {"Gain Output", "Gain Input Right"},
    {"Gain Output", "Gain Output Left"},
    {"Gain Output", "Gain Output Right"},
    {"Gain Output", "Gain Output Trim"},
    {"Gain Output", "Gain Output Locked"},
    {"Gain Output", "Gain Output Locked Offset"},
    {"Gain Output Trim", "Gain Output Trim"},
};

/* at rest: false, 0, or missing */
static int rest(const CTUI_JSON *value) {
  return !value ||
         (ctui_json_bool(value, 0) == 0 && ctui_json_num(value, 0) == 0);
}

/* Ozone 11 Imager's besides: the other bands', its modes */
static const char *const REST_11[] = {
    "Band 1 Bypass",      "Band 1 Solo",   "Band 2 Bypass",
    "Band 2 Solo",        "Band 3 Bypass", "Band 3 Solo",
    "Processing Mode",    "Solo Main",     "Bypass Main",
    "Solo Recover Sides", "Listen",        "Transient/Sustain Selection",
};

/* what in it isn't ours (NULL: all of it is) */
static const char *exotic(const CTUI_JSON *element, int which, char *buf,
                          size_t cap) {
  if (!imager(element, which, "Band 1 Width Percent")) {
    return "no Stereo Imager in its state";
  }

  if (which != FLP_IMAGER_11 &&
      ctui_json_num(imager(element, which, "Num Bands"), 1) != 1) {
    return "more than one band";
  }

  if (which != FLP_IMAGER_11 &&
      ctui_json_bool(imager(element, which, "Recover Sides Enabled"), 0)) {
    return "its Recover Sides";
  }

  if (ctui_json_num(imager(element, which, "Module Amount"), 100) != 100) {
    return "its module's amount";
  }

  for (size_t i = 0; which == FLP_IMAGER_11 && i < N(REST_11); i++) {
    if (!rest(imager(element, which, REST_11[i]))) {
      snprintf(buf, cap, "its Stereo Imager's %s", REST_11[i]);
      return buf;
    }
  }

  for (size_t i = 0; i < sizeof REST / sizeof *REST; i++) {
    const CTUI_JSON *value =
        strcmp(REST[i].module, "Stereo Imager")
            ? daw_flp_iz_value(daw_flp_iz_value(element, REST[i].module),
                               REST[i].key)
            : imager(element, which, REST[i].key);
    if (!rest(value)) {
      snprintf(buf, cap, "its %s's %s", REST[i].module, REST[i].key);
      return buf;
    }
  }

  return NULL;
}

DAW_DEVICE *daw_flp_imager(FLP_BUILD *build, DAW_CHAIN *chain,
                           const uint8_t *bytes, size_t len, int which) {
  static const char *const NAME[] = {"Ozone Imager 2", "Ozone Imager",
                                     "Ozone 11 Imager"};
  const char *name = NAME[which];
  CTUI_JSON *value =
      daw_flp_iz_state(bytes, len, which == FLP_IMAGER_1 ? MAGIC_1 : MAGIC);
  const CTUI_JSON *element =
      daw_flp_iz_value(daw_flp_iz_value(value, "DSP State"), "DSP Elements");
  char buf[96];
  const char *why =
      element ? exotic(element, which, buf, sizeof buf) : "a state not read";

  if (why) {
    daw_flp_report(build->doc, "%s: %s: a placeholder", name, why);
    ctui_json_free(value);
    return NULL;
  }

  /* the bands in use (Ozone 11 Imager's on, in order; the others' one)
   * and their widths */
  double w[BANDS];
  int count = 0;

  for (int k = 0; k < BANDS && (which == FLP_IMAGER_11 || k == 0); k++) {
    char key[40];
    snprintf(key, sizeof key, "Band %d Active", k);

    if (which != FLP_IMAGER_11 ||
        ctui_json_bool(imager(element, which, key), 1)) {
      snprintf(key, sizeof key, "Band %d Width Percent", k + 1);
      w[count++] =
          fmin(fmax(ctui_json_num(imager(element, which, key), 0), -100), 100);
    }
  }

  if (count == 0) {
    /* none on: the first, as the plugin */
    w[count++] =
        ctui_json_num(imager(element, which, "Band 1 Width Percent"), 0);
  }

  const int on = ctui_json_bool(imager(element, which, "Enable Stereoizer"), 0);
  const int mode = ctui_json_int(imager(element, which, "Stereoizer Mode"), 0);
  const int stereoize = !on ? UT_STZ_OFF : mode ? UT_STZ_DIFFUSE : UT_STZ_DELAY;
  const double ms = fmin(
      fmax(ctui_json_num(imager(element, which, "Stereoizer Delay"), 6), 1),
      20);
  const int rec =
      ctui_json_bool(imager(element, which, "Recover Sides Enabled"), 0);
  const double rec_db = fmin(
      fmax(ctui_json_num(
               imager(element, which, "Recover Sides Gain Offset (dB)"), 0),
           -60),
      12);
  double hz[BANDS - 1];

  for (int k = 0; k < count - 1; k++) {
    char key[40];
    snprintf(key, sizeof key, "Crossover Cutoff %d", k + 1);
    /* each above the one before: ours split in order */
    const double lo = k ? hz[k - 1] : 20;

    hz[k] =
        fmin(fmax(ctui_json_num(imager(element, which, key), lo), lo), 20000);
  }

  ctui_json_free(value);
  const char *stz_said = stereoize == UT_STZ_OFF ? ""
                         : stereoize == UT_STZ_DIFFUSE
                             ? ", stereoize II our diffuser"
                             : ", stereoize I our delay";

  if (which == FLP_IMAGER_11) {
    DAW_DEVICE *imager = daw_chain_add(chain, "daw.imager");
    if (!imager) {
      daw_flp_failed(build);
      return NULL;
    }

    daw_device_set(imager, "bands", (float)count);
    for (int k = 0; k < count; k++) {
      char key[16];
      snprintf(key, sizeof key, "width %d", k + 1);
      daw_device_set(imager, key, (float)w[k]);

      if (k < count - 1) {
        snprintf(key, sizeof key, "split %d", k + 1);
        daw_device_set(imager, key, (float)hz[k]);
      }
    }

    daw_device_set(imager, "stereoize", (float)stereoize);
    daw_device_set(imager, "stz time", (float)ms);
    daw_device_set(imager, "recover", (float)rec);
    daw_device_set(imager, "recover gain", (float)rec_db);
    daw_flp_report(build->doc, "%s: our Stereo Width (%d band%s%s%s)", name,
                   count, count == 1 ? "" : "s", stz_said,
                   rec ? ", recover sides" : "");

    return imager;
  }

  DAW_DEVICE *utility = daw_chain_add(chain, "daw.utility");
  if (!utility) {
    daw_flp_failed(build);
    return NULL;
  }

  daw_device_set(utility, "width", (float)(100 + w[0]));
  daw_device_set(utility, "stereoize", (float)stereoize);
  daw_device_set(utility, "stz time", (float)ms);
  daw_flp_report(build->doc, "%s: our Gain Tool (its width%s)", name, stz_said);

  return utility;
}
