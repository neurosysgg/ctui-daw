#ifndef DAW_MAXIMIZER_H
#define DAW_MAXIMIZER_H

#include "engine/device.h"
#include "engine/effects/dynamics.h"

/* daw.maximizer: iZotope Ozone 11's Maximizer in IRC IV (notes/vst-replace.md
 * "Ozone 11's Maximizer, measured and built") as a
 * model fitted to it through the plugin, c-µdsp's UDSP_MAXIM: a lookahead
 * limiter a channel each, partly linked, its reduction weighted by band
 * (the lows more than the highs: Ozone's spectral shaping, near enough)
 * and a soft clip at the ceiling. Fitted at the corpus' one setup
 * (Character 1.85, Transient Shaping 83 %, Stereo Link 43 %, the
 * "Transient" style); the knobs are its gain and its ceiling. Its latency
 * a few frames (Ozone's own is its chain's, far longer). */

enum { MX_GAIN, MX_CEILING, MX_PARAMS };

extern const DAW_DEVICE_TYPE daw_maximizer_type;

/* its meter and its static curve (dynamics.h's daw_dynamics_read and
 * daw_dynamics_curve) */
void daw_maximizer_read(const void *state, DAW_DYN_READING *out);
float daw_maximizer_curve(const float *params, float in_db);

#endif
