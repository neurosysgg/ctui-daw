#ifndef DAW_ENSEMBLE_H
#define DAW_ENSEMBLE_H

#include "engine/device.h"

/* daw.ensemble: Kilohearts' Ensemble, measured through the plugin
 * (ctui-wm's notes/vst-replace.md "The Ensemble, measured").
 *
 * The voices are copies of the input, each on a delay of its own that
 * wanders within 12 ms either side of a centre 16.33 ms back -- the
 * device's latency, the dry delayed by it too, so the voices come early
 * and late around it. Each wanders on c-µdsp's smooth random LFO (a new
 * place every 6.5 s at detune 0, smoothstepped there); detune hurries
 * them, 1 + 20 d^2 times (21 at 100 %: pitches bending a semitone
 * either way). Symmetric motion pairs them, the second of a pair the
 * first's mirror round the centre; random lets each go its own way.
 *
 * Voice v of a pair v / 2: the pairs' polarities alternate (+ - + ...),
 * an even voice leans right and an odd one left by spread through an
 * equal-power law, at sqrt(2 / voices) -- an odd count's voice 0 in the
 * middle at sqrt(1 / voices) a side. Each side delays its own channel:
 * nothing of the left reaches the right. One voice is two. Dry / wet
 * blends the delayed input with them. The motion stops while the device
 * sleeps (the plugin's stops on silence). */

enum { ENS_VOICES, ENS_DETUNE, ENS_SPREAD, ENS_MOTION, ENS_MIX, ENS_PARAMS };

#define DAW_ENSEMBLE_VOICES 16
#define DAW_ENSEMBLE_CENTRE_MS (49.0f / 3.0f) /* the latency: 784 at 48k */
#define DAW_ENSEMBLE_SPAN_MS 12.0f
#define DAW_ENSEMBLE_TURN_S 6.5f /* the motion's step at detune 0 */

extern const DAW_DEVICE_TYPE daw_ensemble_type;

#endif
