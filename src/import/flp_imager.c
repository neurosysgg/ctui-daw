/* iZotope's Ozone Imager 2 made ours (ctui-wm's notes/vst-replace.md
 * v6b): a Utility -- its width the band's, its stereoize Ozone's. Ozone
 * Imager 1 too (VST2 "ZOIM"; step 2): the same JSON under another magic,
 * the Stereo Imager's members flat in "ElementChain" ("Stereo ImagerBand 1
 * Width Percent"), one stereoizer -- Imager 2's I to the sample (Ozone 8's
 * Imager, which it came from, measured against it).
 *
 * Measured from the plugin itself (the user's copy under wine): the state,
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
 * automation moves both, as in Ozone. */

#include "flp_internal.h"

#include "core/deflate.h"
#include "engine/device.h"
#include "engine/utility.h"
#include "json/json.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAGIC "\xde\x8a\x68\x00"
#define MAGIC_1 "\x52\xc1\x32\x00" /* Imager 1's */
#define PLAIN_MAX (1u << 20)       /* its JSON (the corpus': 23 kB) */

static uint32_t u32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
         (uint32_t)p[3] << 24;
}

/* the state's JSON (the first copy where FL keeps two) by its magic,
 * NULL none */
static CTUI_JSON *state(const uint8_t *p, size_t n, const char *magic) {
  const uint8_t *m = NULL;
  for (size_t i = 0; !m && i + 16 <= n; i++) {
    m = memcmp(p + i, magic, 4) ? NULL : p + i;
  }
  if (!m) {
    return NULL;
  }
  const uint32_t clen = u32(m + 8), plen = u32(m + 12);
  if (clen > (size_t)(p + n - m) - 16 || plen == 0 || plen > PLAIN_MAX) {
    return NULL;
  }
  char *text = malloc((size_t)plen + 1);
  if (!text) {
    return NULL;
  }
  CTUI_JSON *j = NULL;
  if (ctui_inflate_zlib(m + 16, clen, (unsigned char *)text, plen) == 0 &&
      !memchr(text, 0, plen)) {
    text[plen] = 0;
    char err[128];
    j = ctui_json_parse(text, err, sizeof err);
  }
  free(text);
  return j;
}

/* a member's value ({"Type", "Value"}) */
static const CTUI_JSON *value(const CTUI_JSON *o, const char *key) {
  return ctui_json_get(ctui_json_get(o, key), "Value");
}

/* the Stereo Imager's member key: Imager 2's in its module, Imager 1's
 * flat in the chain, prefixed */
static const CTUI_JSON *imager(const CTUI_JSON *el, int v1, const char *key) {
  if (!v1) {
    return value(value(el, "Stereo Imager"), key);
  }
  char flat[96];
  snprintf(flat, sizeof flat, "Stereo Imager%s", key);
  return value(value(el, "ElementChain"), flat);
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
static int rest(const CTUI_JSON *v) {
  return !v || (ctui_json_bool(v, 0) == 0 && ctui_json_num(v, 0) == 0);
}

/* what in it isn't ours (NULL: all of it is) */
static const char *exotic(const CTUI_JSON *el, int v1, char *buf, size_t cap) {
  if (!imager(el, v1, "Band 1 Width Percent")) {
    return "no Stereo Imager in its state";
  }
  if (ctui_json_num(imager(el, v1, "Num Bands"), 1) != 1) {
    return "more than one band";
  }
  if (ctui_json_num(imager(el, v1, "Module Amount"), 100) != 100) {
    return "its module's amount";
  }
  for (size_t i = 0; i < sizeof REST / sizeof *REST; i++) {
    const CTUI_JSON *v = strcmp(REST[i].module, "Stereo Imager")
                             ? value(value(el, REST[i].module), REST[i].key)
                             : imager(el, v1, REST[i].key);
    if (!rest(v)) {
      snprintf(buf, cap, "its %s's %s", REST[i].module, REST[i].key);
      return buf;
    }
  }
  return NULL;
}

DAW_DEVICE *daw_flp_imager(FLP_BUILD *b, DAW_CHAIN *ch, const uint8_t *p,
                           size_t n, int v1) {
  const char *name = v1 ? "Ozone Imager" : "Ozone Imager 2";
  CTUI_JSON *j = state(p, n, v1 ? MAGIC_1 : MAGIC);
  const CTUI_JSON *el = value(value(j, "DSP State"), "DSP Elements");
  char buf[96];
  const char *why = el ? exotic(el, v1, buf, sizeof buf) : "a state not read";
  if (why) {
    daw_flp_report(b->doc, "%s: %s: a placeholder", name, why);
    ctui_json_free(j);
    return NULL;
  }
  const double w = ctui_json_num(imager(el, v1, "Band 1 Width Percent"), 0);
  const int on = ctui_json_bool(imager(el, v1, "Enable Stereoizer"), 0);
  const int mode = ctui_json_int(imager(el, v1, "Stereoizer Mode"), 0);
  const double ms = ctui_json_num(imager(el, v1, "Stereoizer Delay"), 6);
  ctui_json_free(j);
  DAW_DEVICE *ut = daw_chain_add(ch, "daw.utility");
  if (!ut) {
    daw_flp_failed(b);
    return NULL;
  }
  daw_device_set(ut, "width", (float)(100 + fmin(fmax(w, -100), 100)));
  daw_device_set(ut, "stereoize",
                 !on    ? UT_STZ_OFF
                 : mode ? UT_STZ_DIFFUSE
                        : UT_STZ_DELAY);
  daw_device_set(ut, "stz time", (float)fmin(fmax(ms, 1), 20));
  daw_flp_report(b->doc, "%s: our Utility (its width%s)", name,
                 !on    ? ""
                 : mode ? ", stereoize II our diffuser"
                        : ", stereoize I our delay");
  return ut;
}
