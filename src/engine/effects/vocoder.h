#ifndef DAW_VOCODER_H
#define DAW_VOCODER_H

#include "engine/device.h"

/* daw.vocoder: Ableton's Vocoder, then FL's Vocodex's extras appended
 * (notes/vst-replace.md "The vocoder"). The input is the
 * modulator; its bands' envelopes (c-µdsp's bank and follower) shape
 * the carrier's bands, summed.
 *
 * The carrier: noise (white, each band brought to a sine's level; rate
 * holds each value longer, density leaves values out), external (the
 * sidechain bus; silence while unrouted), the modulator itself (a
 * vocoder resynthesizing its input: the bank analysed once), or pitch
 * tracking (a saw or a pulse on the modulator's pitch, c-µdsp's YIN
 * every 20 ms, kept while no clear pitch shows). Unvoiced adds noise to
 * the carrier while the modulator's highs (over 4 kHz) outweigh sens;
 * enhance divides each carrier band by its own envelope (its spectrum
 * and dynamics flattened).
 *
 * The bands: log-spaced from low to high, each bw of the spacing wide
 * at -3 dB (100 %: neighbours meet there), order stages; retro makes
 * the higher ones narrower and louder. An envelope under gate is
 * silence; depth raises it to a power (0 %: every band open, 200 %:
 * only the peaks). Formant moves the carrier's bands against the
 * modulator's: a band takes the envelope formant below it. Unison
 * voices (Vocodex's) each take the envelopes at a formant of their own,
 * spread shift either way, panned by pan, at 1 / sqrt(voices) each.
 *
 * Channels: mono (both mono), stereo (a mono modulator, a stereo
 * carrier), L/R (both stereo). Mod and car pass the modulator (high
 * passed) and the carrier (low passed) through into the wet; noise is
 * Vocodex's, added to the carrier (high passed). Freeze holds the
 * envelopes where they are.
 *
 * The modulator from the sidechain (VOC_SOURCE): the two inputs swap --
 * the sidechain is the modulator (its pitch the one tracked, its pass the
 * mod pass, the dry), the main input the external carrier. Unrouted, the
 * modulator is silence: so is the output. */

enum {
  VOC_CARRIER,
  VOC_ENHANCE,
  VOC_UNVOICED,
  VOC_SENS,
  VOC_SPEED,
  VOC_RATE,
  VOC_DENSITY,
  VOC_TRACK_LOW,
  VOC_TRACK_HIGH,
  VOC_WAVE,
  VOC_PITCH,
  VOC_BANDS,
  VOC_LOW,
  VOC_HIGH,
  VOC_BW,
  VOC_MODE,
  VOC_GATE,
  VOC_FORMANT,
  VOC_DEPTH,
  VOC_ATTACK,
  VOC_RELEASE,
  VOC_CHANNELS,
  VOC_LEVEL,
  VOC_MIX,
  /* Vocodex's */
  VOC_ORDER,
  VOC_HOLD,
  VOC_FREEZE,
  VOC_VOICES,
  VOC_USHIFT,
  VOC_UPAN,
  VOC_MOD,
  VOC_MOD_HP,
  VOC_CAR,
  VOC_CAR_LP,
  VOC_NOISE,
  VOC_NOISE_HP,
  /* where the modulator comes from (decided in session 95: a vocoder
   * routable either way, Vocodex's sidechained modulator) */
  VOC_SOURCE,
  VOC_PARAMS
};

/* VOC_SOURCE's: the main input the modulator (the sidechain the external
 * carrier), or the sidechain (the main input the external carrier) */
enum { DAW_VOCODER_FROM_INPUT, DAW_VOCODER_FROM_SIDECHAIN };

enum {
  DAW_VOCODER_NOISE,
  DAW_VOCODER_EXTERNAL,
  DAW_VOCODER_MODULATOR,
  DAW_VOCODER_TRACKING,
};

enum { DAW_VOCODER_MONO, DAW_VOCODER_STEREO, DAW_VOCODER_LR };

#define DAW_VOCODER_BANDS 100
#define DAW_VOCODER_VOICES 6
#define DAW_VOCODER_OFF_DB -70.0f /* a level knob's bottom: none */

extern const DAW_DEVICE_TYPE daw_vocoder_type;

/* its bands' centres (Hz, low first) from its parameters, as it tunes
 * them: their count */
int daw_vocoder_band_hz(const float *params, float *hz);

/* what an instance published last, from any thread: each band's
 * modulator envelope at its last block's end (linear, on the gate's
 * scale; the louder side's), its bands then, the blocks published */
typedef struct {
  int n;
  float level[DAW_VOCODER_BANDS];
  uint32_t blocks;
} DAW_VOC_READING;
void daw_vocoder_read(const void *state, DAW_VOC_READING *out);

#endif
