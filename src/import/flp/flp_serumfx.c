/* Xfer's SerumFX (Serum 1's effects, a VST2 "YsfX") made ours: daw.serumfx
 * (notes/vst-replace.md "SerumFX made ours"). FL keeps its chunk
 * (record 53 past 21 bytes): zlib of Serum's preset layout, a second zlib
 * stream, the first's compressed length. The layout holds the plugin's
 * parameters as floats 0..1 -- its first 228 at 13408, the rest at 19168
 * --, its rack's order (ten ints at 15324) and, past the parameters, a
 * byte that leaves the compressor off (15050: set in every compressor of
 * the corpus). What's measured comes across: the Distortion's Downsample
 * (hold 1 + 96 drive^2 frames), the EQ's shelves (22 Hz-20 kHz on a log,
 * +-24 dB, Q 0.4 + 1.742 k^3), the filter's Flg + at no resonance or drive
 * (8.18 Hz-13.3 kHz on a log) and its Formant-I at the corpus' one setting
 * (five band-passes, measured), the master volume (60 log10 of its knob,
 * 70 % unity). Anything else on, or the active modules out of Serum's
 * order, keeps the plugin a placeholder, reported. */

#include "flp_internal.h"

#include "core/deflate.h"
#include "engine/device.h"
#include "engine/effects/multifx.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHUNK_AT 21
#define LAYOUT 172736u
#define PARAMS_AT 13408u
#define PARAMS_2_AT 19168u /* parameter 228 on */
#define ORDER_AT 15324u
#define COMP_OFF_AT 15050u

/* Serum's parameters by index */
enum {
  P_MASTER = 0,
  P_EQ_FREQ_L = 88,
  P_EQ_FREQ_H,
  P_EQ_Q_L,
  P_EQ_Q_H,
  P_EQ_VOL_L,
  P_EQ_VOL_H,
  P_EQ_TYPE_L,
  P_EQ_TYPE_H,
  P_DIST_WET,
  P_DIST_DRIVE,
  P_DIST_LBH,
  P_DIST_MODE,
  P_DIST_FREQ,
  P_DIST_BW,
  P_DIST_PREPOST,
  P_FIL_WET = 141,
  P_FIL_TYPE,
  P_FIL_FREQ,
  P_FIL_RESO,
  P_FIL_DRIVE,
  P_FIL_VAR,
  P_ENABLE = 154, /* ten: the modules below, in this order */
  P_FIL_PAN = 268,
  P_LEVEL = 289, /* ten, the same order, DimExp's in the EQ's place */
};
/* the modules by their enable's place */
enum { M_DIST, M_FLG, M_PHS, M_CHO, M_DLY, M_COMP, M_REV, M_EQ, M_FIL, M_HYP };
static const char *const MODULE[] = {
    "Distortion", "Flanger", "Phaser", "Chorus", "Delay",
    "Compressor", "Reverb",  "EQ",     "Filter", "Hyper / Dimension"};
/* their numbers in the rack's order (Serum's default rack: Hyper,
 * Distortion, Flanger, ..., EQ, Filter) */
static const int RACK[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 0};
/* the filter's types (of 96) and the Distortion's modes (of 16) we have */
#define TYPE_FLG_PLUS 47
#define TYPE_FORMANT_I 86
#define MODE_DOWNSAMPLE 8

/* Formant-I at the corpus' one setting: frequency, resonance, drive and
 * variation knobs; its five band-passes (Hz, Q) and their gain, fitted to
 * the plugin's response within 0.03 dB */
static const float FORMANT_AT[4] = {0.587719f, 0.144737f, 0.144737f, 0.289474f};
static const float FORMANT[SFX_FORMANTS][2] = {{328.0f, 5.29f},
                                               {1492.5f, 11.11f},
                                               {2749.4f, 17.62f},
                                               {3114.0f, 16.94f},
                                               {3372.5f, 18.10f}};
#define FORMANT_GAIN 1.8174

static uint32_t u32(const uint8_t *bytes) {
  return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
         (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static float f32(const uint8_t *bytes) {
  const uint32_t value = u32(bytes);
  float f;
  memcpy(&f, &value, sizeof f);

  return isfinite(f) ? f : 0.0f;
}

static int near(float a, float b) { return fabsf(a - b) < 1e-4f; }

/* the layout from FL's record 53 (malloc'd; NULL not SerumFX's chunk) */
static uint8_t *layout(const uint8_t *bytes, size_t byte_len) {
  if (byte_len < CHUNK_AT + 8 || (int32_t)u32(bytes) != -9) {
    return NULL;
  }

  const uint32_t len = u32(bytes + 9);
  if (len < 8 || len > byte_len - CHUNK_AT) {
    return NULL;
  }

  const uint8_t *color = bytes + CHUNK_AT;
  const uint32_t first = u32(color + len - 4);
  uint8_t *out = malloc(LAYOUT);

  if (!out || first > len - 4 ||
      ctui_inflate_zlib(color, first, out, LAYOUT) != 0) {
    free(out);
    return NULL;
  }

  return out;
}

static float param(const uint8_t *data, int i) {
  return f32(data + (i < 228 ? PARAMS_AT + 4u * (uint32_t)i
                             : PARAMS_2_AT + 4u * (uint32_t)(i - 228)));
}

static int index_of(float value, int count) {
  int idx = (int)lroundf(fminf(fmaxf(value, 0.0f), 1.0f) * (float)(count - 1));
  return idx;
}

static float eq_freq(float value) { return 21.576f * expf(6.83312f * value); }
static float eq_q(float factor) {
  return 0.4f + 1.742f * factor * factor * factor;
}

/* what keeps it a placeholder, "" none */
static const char *unsupported(const uint8_t *data, const int *on, char *why,
                               size_t cap) {
  for (int count = 0; count < 10; count++) {
    if (on[count] && count != M_DIST && count != M_EQ && count != M_FIL) {
      snprintf(why, cap, "its %s", MODULE[count]);
      return why;
    }

    const int level = count == M_EQ ? -1 : count; /* the EQ has none */
    if (on[count] && level >= 0 && !near(param(data, P_LEVEL + level), 0.5f)) {
      snprintf(why, cap, "its %s's level", MODULE[count]);
      return why;
    }
  }

  if (on[M_DIST] &&
      (index_of(param(data, P_DIST_MODE), 16) != MODE_DOWNSAMPLE ||
       param(data, P_DIST_PREPOST) >= 0.2f)) {
    return "its Distortion's mode (Downsample alone is ours) or filter";
  }

  if (on[M_EQ] &&
      (param(data, P_EQ_TYPE_L) >= 0.1f || param(data, P_EQ_TYPE_H) >= 0.1f)) {
    return "its EQ's peak or pass bands (shelves alone are ours)";
  }

  if (on[M_FIL]) {
    const int type = index_of(param(data, P_FIL_TYPE), 96);
    const int comb = type == TYPE_FLG_PLUS && param(data, P_FIL_RESO) < 1e-4f &&
                     param(data, P_FIL_DRIVE) < 1e-4f;
    const int formant = type == TYPE_FORMANT_I &&
                        near(param(data, P_FIL_FREQ), FORMANT_AT[0]) &&
                        near(param(data, P_FIL_RESO), FORMANT_AT[1]) &&
                        near(param(data, P_FIL_DRIVE), FORMANT_AT[2]) &&
                        near(param(data, P_FIL_VAR), FORMANT_AT[3]);

    if (!comb && !formant) {
      return "its filter (Flg + at no resonance, Formant-I at the "
             "corpus' setting are ours)";
    }

    if (!near(param(data, P_FIL_PAN), 0.5f)) {
      return "its filter's pan";
    }
  }

  /* the active ones in Serum's order */
  int last = -1;
  for (int k = 0; k < 10; k++) {
    const int number = (int)u32(data + ORDER_AT + 4u * (uint32_t)k);
    for (int count = 0; count < 10; count++) {
      if (on[count] && RACK[count] == number) {
        static const int OURS[] = {[M_DIST] = 0, [M_EQ] = 1, [M_FIL] = 2};
        if (OURS[count] < last) {
          return "its modules' order";
        }

        last = OURS[count];
      }
    }
  }

  return "";
}

DAW_DEVICE *daw_flp_serumfx(FLP_BUILD *build, DAW_CHAIN *chain,
                            const uint8_t *bytes, size_t len) {
  uint8_t *data = layout(bytes, len);
  if (!data) {
    daw_flp_report(build->doc, "SerumFX: its state unreadable: a placeholder");
    return NULL;
  }

  int on[10];
  for (int count = 0; count < 10; count++) {
    on[count] = param(data, P_ENABLE + count) >= 0.5f;
  }

  if (on[M_COMP] && data[COMP_OFF_AT]) {
    on[M_COMP] = 0;
    daw_flp_report(build->doc, "SerumFX: its compressor switched off in its "
                               "state: off here too");
  }

  char why[96];
  const char *no = unsupported(data, on, why, sizeof why);

  if (no[0]) {
    daw_flp_report(build->doc, "SerumFX: %s not ours yet: a placeholder", no);
    free(data);
    return NULL;
  }

  DAW_DEVICE *multifx = daw_chain_add(chain, "daw.multifx");
  if (!multifx) {
    free(data);
    daw_flp_failed(build);
    return NULL;
  }

  float values[SFX_PARAMS];
  for (uint32_t i = 0; i < SFX_PARAMS; i++) {
    values[i] = multifx->type->params[i].def;
  }

  const float drive = param(data, P_DIST_DRIVE);
  values[SFX_DIST_ON] = (float)on[M_DIST];
  values[SFX_HOLD] = floorf(1.0f + 96.0f * drive * drive);
  values[SFX_DIST_MIX] = 100.0f * param(data, P_DIST_WET);
  values[SFX_EQ_ON] = (float)on[M_EQ];
  values[SFX_LO_FREQ] = eq_freq(param(data, P_EQ_FREQ_L));
  values[SFX_LO_GAIN] = (param(data, P_EQ_VOL_L) - 0.5f) * 48.0f;
  values[SFX_LO_Q] = eq_q(param(data, P_EQ_Q_L));
  values[SFX_HI_FREQ] = eq_freq(param(data, P_EQ_FREQ_H));
  values[SFX_HI_GAIN] = (param(data, P_EQ_VOL_H) - 0.5f) * 48.0f;
  values[SFX_HI_Q] = eq_q(param(data, P_EQ_Q_H));
  values[SFX_FIL_ON] = (float)on[M_FIL];
  const int bank = index_of(param(data, P_FIL_TYPE), 96) == TYPE_FORMANT_I;

  values[SFX_FIL_TYPE] = bank ? SFX_BANK : SFX_COMB;
  values[SFX_FIL_MIX] = 100.0f * param(data, P_FIL_WET);
  values[SFX_COMB_FREQ] = 8.183f * expf(7.39171f * param(data, P_FIL_FREQ));

  for (int k = 0; k < SFX_FORMANTS; k++) {
    values[SFX_FORMANT + 2 * k] = FORMANT[k][0];
    values[SFX_FORMANT + 2 * k + 1] = FORMANT[k][1];
  }

  values[SFX_FORMANT_GAIN] = (float)(20.0 * log10(FORMANT_GAIN));
  const float master = param(data, P_MASTER);

  values[SFX_OUTPUT] = master > 0.0f ? 60.0f * log10f(master / 0.7f) : -24.0f;
  for (uint32_t i = 0; i < SFX_PARAMS; i++) {
    const DAW_PARAM_INFO *info = &multifx->type->params[i];
    daw_device_set(multifx, info->name,
                   fminf(fmaxf(values[i], info->min), info->max));
  }

  daw_flp_report(build->doc, "SerumFX (VST2): our Multi FX (%s%s%s)",
                 on[M_DIST] ? "Distortion's Downsample, " : "",
                 on[M_EQ] ? "EQ, " : "",
                 !on[M_FIL] ? "no filter"
                 : bank     ? "Formant-I as five band-passes"
                            : "Flg +");
  free(data);
  return multifx;
}
