/* FL's Vocodex made ours (ctui-wm's notes/vst-replace.md "The vocoder"):
 * our vocoder from its state, read off the state, FL's manual, the form
 * resource in its DLL (each knob's hint and range) and its factory
 * presets -- FL's licence check keeps a host of ours from rendering it,
 * so every unit here is a guess, reported.
 *
 * The state: a version; 13 per-band maps (an int 3, flags, a point count,
 * points of {f64 dx, f64 y, f32 tension, u32 type}, 20 bytes more):
 * gain, pan, offset, modulator noise, modulator pass-through, hold /
 * attack / release, the bands' distribution, width, pitch, saturation
 * mix and curve; then 27 ints (below), 21 flag bytes (L-R encoding
 * first), the carrier synth's tone (a length byte, its name) and keys.
 *
 * The sources: MOD 0 its own input, n its n-th sidechain; CAR -1 its
 * synth, 0 its input, n a sidechain. Ours has one sidechain, the
 * modulator either input (its "modulator"): MOD 0 with CAR 0 (the
 * corpus' template: the bus vocoding itself) is the modulator carrying
 * itself, CAR n the external carrier; MOD n the modulator from the
 * sidechain -- CAR 0 the input carrying (external, the inputs swapped),
 * CAR n the same sidechain carrying itself (a sidechain reaches only an
 * insert's first effect, reported). Two sidechains (MOD n, CAR m) or the
 * synth stay a placeholder.
 *
 * The guesses: wet 1000 = 0 dB (our level; mix 100 %, Vocodex has no
 * dry); the pass-through and noise levels 12800 = 0 dB, the modulator's
 * pass-through times its map (0 by default: off); the filters' 0..65536
 * 20 Hz .. 20 kHz on a log scale; hold / attack / release hundredths of a
 * millisecond; band width 349 = our 100 %; the modulator pitch shift's
 * cents our formant; unison order 0..4 = 1..5 voices, its shift 1000 = a
 * semitone, its pan 256 = 100 %; the bands spread 30 Hz .. 21 kHz (the
 * default distribution); L/R channels (a stereo bus vocoding itself
 * keeps its image). The Soundgoodizer (0..1000) is our limiter after it,
 * driven up to 6 dB. Left out, reported: the per-band maps off their
 * defaults, the curves, flatness, the modulator's width multiplier, L-R
 * encoding. */

#include "flp_internal.h"

#include "engine/device.h"
#include "engine/effects/vocoder.h"

#include <math.h>
#include <string.h>

#define MAPS 13
#define MAP_POINTS 4096 /* far past any the presets or the corpus hold */

enum {
  VX_WET,
  VX_SG,
  VX_MOD_LVL,
  VX_MOD_HP,
  VX_CAR_LVL,
  VX_CAR_LP,
  VX_NOISE,
  VX_NOISE_HP,
  VX_HOLD,
  VX_ATT,
  VX_ATT_CURVE,
  VX_REL,
  VX_REL_CURVE,
  VX_FREEZE,
  VX_BW,
  VX_FLAT,
  VX_MOD_BW,
  VX_PITCH,
  VX_USHIFT,
  VX_UPAN,
  VX_I20,
  VX_ORDER,
  VX_UORDER,
  VX_BANDS,
  VX_I24,
  VX_MOD_IN,
  VX_CAR_IN,
  VX_INTS
};

typedef struct {
  int flat;      /* every point at one y */
  double y0, y1; /* the first point's y and the last's */
} MAP;

typedef struct {
  MAP map[MAPS];
  int32_t v[VX_INTS];
  uint8_t lr; /* L-R encoding */
} VX;

static uint32_t u32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
         (uint32_t)p[3] << 24;
}

static double f64(const uint8_t *p) {
  uint64_t u = 0;
  for (int k = 7; k >= 0; k--) {
    u = u << 8 | p[k];
  }
  double d;
  memcpy(&d, &u, sizeof d);
  return d;
}

/* the state read, 0 not one */
static int parse(const uint8_t *p, size_t n, VX *x) {
  size_t at = 4;
  if (n < at) {
    return 0;
  }
  for (int m = 0; m < MAPS; m++) {
    if (n - at < 12) {
      return 0;
    }
    const uint32_t count = u32(p + at + 8);
    at += 12;
    if (count == 0 || count > MAP_POINTS || (n - at) / 24 < count) {
      return 0;
    }
    MAP *mp = &x->map[m];
    mp->flat = 1;
    mp->y0 = f64(p + at + 8);
    for (uint32_t k = 0; k < count; k++, at += 24) {
      mp->y1 = f64(p + at + 8);
      mp->flat &= mp->y1 == mp->y0;
    }
    if (n - at < 20) {
      return 0;
    }
    at += 20;
  }
  if (n - at < 4 * VX_INTS + 21) {
    return 0;
  }
  for (int k = 0; k < VX_INTS; k++) {
    x->v[k] = (int32_t)u32(p + at + 4 * (size_t)k);
  }
  x->lr = p[at + 4 * VX_INTS];
  return 1;
}

/* the maps a default state holds: flat at 0.5 (x1) or 0, the
 * distribution 0.1429 .. 0.9918, the saturation curve 0 .. 1 */
static int map_default(int m, const MAP *mp) {
  switch (m) {
  case 3:
  case 4:
  case 11:
    return mp->flat && mp->y0 == 0;
  case 8:
    return fabs(mp->y0 - 0.1429) < 1e-3 && fabs(mp->y1 - 0.9918) < 1e-3;
  case 12:
    return mp->y0 == 0 && mp->y1 == 1;
  default:
    return mp->flat && mp->y0 == 0.5;
  }
}

static double level_db(double v, double unit) {
  return v > 0 ? 20 * log10(v / unit) : DAW_VOCODER_OFF_DB;
}

/* 0..65536 -> 20 Hz .. 20 kHz */
static double freq(int32_t v) {
  const double t = v < 0 ? 0 : v > 65536 ? 1 : v / 65536.0;
  return 20 * pow(1000, t);
}

static void set(DAW_DEVICE *d, const char *name, double v) {
  daw_device_set(d, name, (float)v);
}

DAW_DEVICE *daw_flp_vocodex(FLP_BUILD *b, DAW_CHAIN *ch, const uint8_t *p,
                            size_t n) {
  VX x;
  memset(&x, 0, sizeof x);
  if (!parse(p, n, &x)) {
    daw_flp_report(b->doc, "Vocodex: a state not read: a placeholder");
    return NULL;
  }
  const int32_t *v = x.v;
  const int side_mod = v[VX_MOD_IN] != 0;
  if (side_mod && v[VX_CAR_IN] > 0 && v[VX_CAR_IN] != v[VX_MOD_IN]) {
    daw_flp_report(b->doc, "Vocodex: its modulator and carrier from two "
                           "sidechains: a placeholder");
    return NULL;
  }
  if (v[VX_CAR_IN] < 0) {
    daw_flp_report(b->doc, "Vocodex: its own synth as the carrier: a "
                           "placeholder");
    return NULL;
  }
  DAW_DEVICE *d = daw_chain_add(ch, "daw.vocoder");
  if (!d) {
    daw_flp_failed(b);
    return NULL;
  }
  if (side_mod) {
    /* the sidechain modulates: the input carrying (external, swapped),
     * or the sidechain itself */
    set(d, "modulator", DAW_VOCODER_FROM_SIDECHAIN);
    set(d, "carrier",
        v[VX_CAR_IN] == 0 ? DAW_VOCODER_EXTERNAL : DAW_VOCODER_MODULATOR);
    daw_flp_report(b->doc, "Vocodex: its modulator from a sidechain (heard "
                           "where it's the insert's first effect)");
  } else if (v[VX_CAR_IN] > 0) {
    set(d, "carrier", DAW_VOCODER_EXTERNAL);
    daw_flp_report(b->doc, "Vocodex: its carrier from a sidechain (heard "
                           "where it's the insert's first effect)");
  } else {
    set(d, "carrier", DAW_VOCODER_MODULATOR);
  }
  set(d, "channels", DAW_VOCODER_LR);
  set(d, "bands", v[VX_BANDS]);
  set(d, "order", v[VX_ORDER]);
  set(d, "low", 30);
  set(d, "high", 18000);
  set(d, "bw", v[VX_BW] / 3.49);
  set(d, "formant", v[VX_PITCH] / 100.0);
  set(d, "hold", v[VX_HOLD] / 100.0);
  set(d, "attack", fmax(v[VX_ATT] / 100.0, 0.1));
  set(d, "release", fmax(v[VX_REL] / 100.0, 1));
  set(d, "freeze", v[VX_FREEZE] != 0);
  set(d, "voices", v[VX_UORDER] + 1);
  set(d, "unison shift", v[VX_USHIFT] / 1000.0);
  set(d, "unison pan", v[VX_UPAN] / 2.56);
  set(d, "level", level_db(v[VX_WET], 1000));
  const MAP *pass = &x.map[4];
  set(d, "mod pass",
      level_db(v[VX_MOD_LVL] *
                   (pass->flat ? pass->y0 : 0.5 * (pass->y0 + pass->y1)),
               12800));
  set(d, "mod high pass", freq(v[VX_MOD_HP]));
  set(d, "car pass", level_db(v[VX_CAR_LVL], 12800));
  set(d, "car low pass", freq(v[VX_CAR_LP]));
  set(d, "noise", level_db(v[VX_NOISE], 12800));
  set(d, "noise high pass", freq(v[VX_NOISE_HP]));
  for (int m = 0; m < MAPS; m++) {
    if (!map_default(m, &x.map[m])) {
      daw_flp_report(b->doc, "Vocodex: its per-band maps off their defaults: "
                             "left out");
      break;
    }
  }
  if (v[VX_ATT_CURVE] || v[VX_REL_CURVE]) {
    daw_flp_report(b->doc, "Vocodex: its envelope curves: left out");
  }
  if (v[VX_FLAT] != 100 || v[VX_MOD_BW] != 2000) {
    daw_flp_report(b->doc, "Vocodex: its flatness and modulator band width: "
                           "left out");
  }
  if (x.lr) {
    daw_flp_report(b->doc, "Vocodex: L-R encoding: left out");
  }
  if (v[VX_SG] > 0) {
    DAW_DEVICE *lim = daw_chain_add(ch, "daw.limiter");
    if (!lim) {
      daw_flp_failed(b);
      return d;
    }
    set(lim, "gain", 6.0 * fmin(v[VX_SG], 1000) / 1000.0);
    daw_flp_report(b->doc, "Vocodex: its Soundgoodizer a limiter");
  }
  return d;
}
