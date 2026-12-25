#ifndef DAW_DYNAMICS_H
#define DAW_DYNAMICS_H

#include "engine/device.h"

/* The dynamics (d2f), Ableton's three over c-µdsp's dyn.c:
 *
 * - daw.compressor: threshold, ratio, knee, attack, release, peak or
 *   RMS; makeup and a dry / wet mix; lookahead (0, 1 or 10 ms: latency).
 * - daw.gate: threshold, return (hysteresis), attack, hold, release, a
 *   floor; lookahead the same.
 * - daw.limiter: an input gain into a brickwall at a ceiling, its
 *   lookahead (1.5, 3 or 6 ms) the latency, a release.
 *
 * The compressor and the gate have a sidechain: an aux input (device.h's
 * buses) that, routed, is the key instead of the input -- through a
 * filter of its own (high or low pass) and a gain, and heard instead of
 * the output with `listen` on. Makeup, mix and the limiter's gain glide;
 * the rest takes effect as it moves (the detector's own attack and
 * release smooth it). */

/* the compressor's parameters, by index */
enum {
  COMP_THRESHOLD,
  COMP_RATIO,
  COMP_ATTACK,
  COMP_RELEASE,
  COMP_KNEE,
  COMP_DETECTOR,
  COMP_MAKEUP,
  COMP_MIX,
  COMP_LOOKAHEAD,
  COMP_SC_FILTER,
  COMP_SC_FREQ,
  COMP_SC_GAIN,
  COMP_SC_LISTEN,
  COMP_PARAMS
};

enum {
  GATE_THRESHOLD,
  GATE_RETURN,
  GATE_ATTACK,
  GATE_HOLD,
  GATE_RELEASE,
  GATE_FLOOR,
  GATE_LOOKAHEAD,
  GATE_SC_FILTER,
  GATE_SC_FREQ,
  GATE_SC_GAIN,
  GATE_SC_LISTEN,
  GATE_PARAMS
};

enum { LIM_GAIN, LIM_CEILING, LIM_RELEASE, LIM_LOOKAHEAD, LIM_LAW, LIM_PARAMS };

/* the input bus a sidechain comes in on (bus 0 is the main) */
#define DAW_SIDECHAIN_BUS 1

extern const DAW_DEVICE_TYPE daw_compressor_type;
extern const DAW_DEVICE_TYPE daw_gate_type;
extern const DAW_DEVICE_TYPE daw_limiter_type;

/* the gain reduction an instance applied last (dB, <= 0): a meter's,
 * read by the UI side while it plays (a float: a torn read is a stale
 * one) */
float daw_dynamics_reduction(const DAW_DEVICE_TYPE *type, const void *state);

/* The dynamics family's meters and curves, the panel's transfer curve
 * (ui/transfer.h): these three, daw.vintagecomp, daw.dynamics and
 * daw.maximizer. */

/* `type` is one of them */
int daw_dynamics_has(const DAW_DEVICE_TYPE *type);

/* what an instance published last (fx.h's DAW_FX_METER), from any thread:
 * the peak its detector heard over its last block (linear; the key, a
 * sidechain's when routed, for the compressor and the gate -- the input
 * before any gain of its own for the rest), the gain it put on at that
 * block's end (linear: under 1 a reduction, over 1 a lift; makeup and
 * output gains not in it), and how many blocks it's published (still: it
 * slept, or isn't played); 0 when t isn't one */
typedef struct {
  float level, gain;
  uint32_t blocks;
} DAW_DYN_READING;
int daw_dynamics_read(const DAW_DEVICE_TYPE *type, const void *state,
                      DAW_DYN_READING *out);

/* the static curve from t's parameters: the level out (dB) for a steady
 * level in (dB) -- its gains, makeup and mix in it (the feedback
 * compressor's auto gain not: the curve its transients see) */
float daw_dynamics_curve(const DAW_DEVICE_TYPE *type, const float *params,
                         float in_db);

#endif
