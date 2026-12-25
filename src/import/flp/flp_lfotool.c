/* Xfer's LFOTool made ours (notes/vst-replace.md v6): the
 * user's setup -- a volume duck, its drawn graph retriggered by an FL MIDI
 * Out channel's notes on the wrapper's MIDI port -- as an effect rack
 * holding a Utility whose level a drawn, unipolar LFO moves: retriggered
 * once (LFOTool's Env: a cycle, then held at its end), on (Trig) or
 * running free; synced to its division or at its Hz.
 *
 * Measured from the plugin itself (its parameters' displays and its gain
 * rendered under wine): the chunk, FL's record 53 past 21 bytes (-9, an
 * int, a byte, the chunk's length, 8 bytes), holds each of 12 graphs' 64
 * curves, x (in 1/65536) and y (0 the top) as doubles, three arrays of
 * 768, a graph ending at its first point at x = 1; the knobs as floats
 * and bytes after them (the offsets below).
 * Its value is 1 - y; the volume's gain at amount a (-1..1, times the
 * depth knob) 1 - a (1 - v), a negative one 1 + a v. A segment from y0
 * to y1 runs (1 - e^-ku) / (1 - e^-k) of the way, k = 5 ln((1 - c) / c)
 * (0.5 a line); past the last point the graph holds it. Smooth is a
 * one-pole low pass on the gain, its time constant measured per knob
 * value (TAU_MS). The rate free: 440 v^4 Hz; synced: v's slot of 42, in
 * threes from 16 bars down -- a straight one, then a dotted (1.5 times
 * the next straight), then a triplet (2/3 of its group's straight: its
 * "1/8 t" is our 1/4T) --, a kind switched off falling to its straight.
 *
 * The drawn shape is that gain over a cycle, smoothing baked in (from
 * the held end for Env; its steady state running), fitted with our
 * curves into DAW_MOD_MAX_POINTS points -- an Env one's cycle lengthened
 * where its smoothing is still settling at the end (in Hz, then).
 *
 * Step 2 (measured the same way): the crossover split is a Linkwitz-Riley
 * of the second order (12 dB an octave, the high side inverted) at 20 *
 * 1000^v Hz, the volume moving the band under it (over it inverted) --
 * our rack split into bands at 12 dB, the Utility in that band's chain.
 * The pan alone (no volume on it) is the position amount * depth * (2 v -
 * 1) at our Utility's pan law (LFOTool's: unity at the centre, +3 dB the
 * side panned to) -- the drawn shape v itself, the Utility's pan from -A
 * at depth A. Anything else LFOTool does -- its filter (all but a few in
 * disabled slots), pan with the volume or a split, gate / velocity /
 * note-to-rate, swing, PWM, a graph's warp, a rate we have no division or
 * Hz for -- keeps the placeholder, reported (decided: those are
 * rare). */

#include "flp_internal.h"

#include "engine/effects/duck.h"

#include "engine/control.h"
#include "engine/device.h"
#include "engine/effects/utility.h"
#include "engine/modulator.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define CHUNK_AT 21
#define GRAPHS 12
#define GRAPH_POINTS 64
#define OFF_C 0
#define OFF_X (8 * GRAPHS * GRAPH_POINTS)
#define OFF_Y (2 * OFF_X)
#define OFF_GATE_F 18432
#define OFF_WARP 18484 /* a float a graph */
#define OFF_RATE 18536
#define OFF_PWM 18540
#define OFF_SWING 18544
#define OFF_PAN 18548
#define OFF_VOL 18556
#define OFF_DEPTH 18572
#define OFF_PHASE 18588
#define OFF_TRIPLET 18592 /* bytes */
#define OFF_DOTTED 18593
#define OFF_FREE 18600
#define OFF_XFREQ 18748
#define OFF_FILTER 18760 /* a float */
#define OFF_SMOOTH 18764
#define OFF_VOL_GRAPH 18800
#define OFF_PAN_GRAPH 18801
#define OFF_XOVER 18803
#define OFF_XINV 18804
#define OFF_RETRIG 18809
#define OFF_GATE 18810
#define OFF_VEL_PWM 18811
#define OFF_NOTE_RATE 18812
#define OFF_ENV 18815
#define CHUNK_MIN 18816

#define WARP_1X 0.4667f /* 7 / 15: the warp list's 1x */
#define SLOTS 42
#define SLOT_FAST 39 /* "fast" and up: no beat */
#define TABLE 1024
#define FIT_TOL 0.002

/* Smooth's time constant (ms) every 0.05 of the knob, measured */
static const double TAU_MS[] = {0.02, 0.40, 0.48,  0.56,  0.69,  0.81,
                                1.02, 1.27, 1.60,  2.08,  2.77,  3.81,
                                5.42, 8.10, 12.85, 22.21, 43.15, 88.35};
#define TAU_N (sizeof TAU_MS / sizeof *TAU_MS)

typedef struct {
  double x, y, c;
} PT;

typedef struct {
  PT pt[GRAPH_POINTS];
  int n;
  float rate, smooth, vol, pan, depth, phase, swing, pwm, warp, filter;
  float xfreq;
  int free, dotted, triplet, retrig, env, gate, vel_pwm, note_rate, xover;
  int xinv;
} LT;

static double f64(const uint8_t *bytes) {
  double value;
  memcpy(&value, bytes, sizeof value);
  return isfinite(value) ? value : 0;
}

static float f32(const uint8_t *bytes) {
  float value;
  memcpy(&value, bytes, sizeof value);
  return isfinite(value) ? value : 0;
}

static int32_t i32(const uint8_t *bytes) {
  return (int32_t)((uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
                   (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24);
}

/* the volume and the pan moved (their amounts off the centre) */
#define VOL_ON(target) (fabsf((target)->vol - 0.5f) > 1e-3f)
#define PAN_ON(target) (fabsf((target)->pan - 0.5f) > 1e-3f)

/* graph g's points into `lfotool` (`color`: the chunk) */
static void graph(const uint8_t *color, int g, LT *lfotool) {
  g = g >= 0 && g < GRAPHS ? g : 0;
  /* the graph ends at its first point at x = 1 (the plugin plays the
   * segment arriving there and holds it; more points at 1 after it, and
   * its count byte -- one short in some states, stale in others -- don't
   * matter, measured against its renders) */
  lfotool->n = GRAPH_POINTS;

  for (int i = 1; i < GRAPH_POINTS; i++) {
    if (f64(color + OFF_X + 8 * (size_t)(GRAPH_POINTS * g + i)) >=
        65536 * (1 - 1e-5)) {
      lfotool->n = i + 1;
      break;
    }
  }

  for (int i = 0; i < lfotool->n; i++) {
    const size_t at = 8 * (size_t)(GRAPH_POINTS * g + i);
    lfotool->pt[i] = (PT){fmin(fmax(f64(color + OFF_X + at) / 65536.0, 0), 1),
                          fmin(fmax(f64(color + OFF_Y + at), 0), 1),
                          fmin(fmax(f64(color + OFF_C + at), 0), 1)};
  }

  lfotool->warp = f32(color + OFF_WARP + 4 * (size_t)g);
}

/* the knobs and the graph that moves something (the volume's, else the
 * pan's); 0 not LFOTool's chunk */
static int decode(const uint8_t *bytes, size_t byte_len, LT *lfotool) {
  if (byte_len < CHUNK_AT + CHUNK_MIN || i32(bytes) != -9) {
    return 0;
  }

  const int32_t len = i32(bytes + 9);
  if (len < CHUNK_MIN || (size_t)len > byte_len - CHUNK_AT) {
    return 0;
  }

  const uint8_t *color = bytes + CHUNK_AT;
  lfotool->rate = f32(color + OFF_RATE);
  lfotool->smooth = f32(color + OFF_SMOOTH);
  lfotool->vol = f32(color + OFF_VOL);
  lfotool->pan = f32(color + OFF_PAN);
  lfotool->depth = f32(color + OFF_DEPTH);
  lfotool->phase = f32(color + OFF_PHASE);
  lfotool->swing = f32(color + OFF_SWING);
  lfotool->pwm = f32(color + OFF_PWM);
  lfotool->filter = f32(color + OFF_FILTER);
  lfotool->xfreq = f32(color + OFF_XFREQ);
  lfotool->xinv = color[OFF_XINV] != 0;
  lfotool->free = color[OFF_FREE] != 0;
  lfotool->dotted = color[OFF_DOTTED] != 0;
  lfotool->triplet = color[OFF_TRIPLET] != 0;
  lfotool->retrig = color[OFF_RETRIG] != 0;
  lfotool->env = color[OFF_ENV] != 0;
  lfotool->gate = color[OFF_GATE] != 0;
  lfotool->vel_pwm = color[OFF_VEL_PWM] != 0;
  lfotool->note_rate = color[OFF_NOTE_RATE] != 0;
  lfotool->xover = color[OFF_XOVER] != 0;
  graph(color,
        PAN_ON(lfotool) && !VOL_ON(lfotool) ? color[OFF_PAN_GRAPH]
                                            : color[OFF_VOL_GRAPH],
        lfotool);

  return 1;
}

/* a synced rate's beats; 0 none ("fast") */
static double slot_beats(float value, int dotted, int triplet) {
  int s = (int)(fminf(fmaxf(value, 0), 1) * SLOTS + 1e-4f);
  s = s >= SLOTS ? SLOTS - 1 : s;

  if (s >= SLOT_FAST) {
    return 0;
  }

  if (s % 3 == 1 && !dotted) {
    s -= 1;
  }

  else if (s % 3 == 2 && !triplet) {
    s -= 2;
  }

  const int group = s / 3; /* its three's: 16 bars (64 beats) halved each */
  const double straight = 64.0 / (double)(1 << group);
  return s % 3 == 0   ? straight
         : s % 3 == 1 ? 1.5 * straight / 2 /* the next straight's */
                      : 2.0 / 3.0 * straight;
}

/* our division of beats; -1 none */
static int division(double beats) {
  static const double DIV[DAW_MOD_DIVS_N] = {
      8, 4, 2, 1, 0.5, 0.25, 0.125, 2.0 / 3, 1.0 / 3, 1.0 / 6, 1.5, 0.75};
  for (int k = 0; k < DAW_MOD_DIVS_N; k++) {
    if (fabs(DIV[k] - beats) < 1e-9) {
      return k;
    }
  }

  return -1;
}

static double tau_ms(double s) {
  const double at = fmin(fmax(s, 0), 1) / 0.05;
  size_t i = (size_t)at;
  i = i >= TAU_N - 1 ? TAU_N - 2 : i;
  const double f = fmin(at - (double)i, 1);

  return exp(log(TAU_MS[i]) * (1 - f) + log(TAU_MS[i + 1]) * f);
}

/* the graph's value (1 the top) at `lfotool` */
static double graph_at(const LT *lfotool, double x) {
  if (lfotool->n <= 0) {
    return 0.5;
  }

  int i = 0;
  while (i + 1 < lfotool->n && lfotool->pt[i + 1].x <= x) {
    i++;
  }

  const PT *a = &lfotool->pt[i];
  if (i + 1 >= lfotool->n || x < a->x) {
    return 1 - a->y;
  }

  const PT *b = &lfotool->pt[i + 1];
  const double u = b->x > a->x ? (x - a->x) / (b->x - a->x) : 1;
  const double slope = a->c <= 0   ? 120
                       : a->c >= 1 ? -120
                                   : 5 * log((1 - a->c) / a->c);
  const double w =
      fabs(slope) < 1e-9 ? u : (1 - exp(-slope * u)) / (1 - exp(-slope));

  return 1 - (a->y + (b->y - a->y) * w);
}

/* our curve (synth.c's bend): u^`factor` over 0, its mirror under; `factor` 1
 * + 3|c| */
static double bend(double u, double c) {
  const double factor = 1 + 3 * fabs(c);
  return c >= 0 ? pow(u, factor) : 1 - pow(1 - u, factor);
}

/* segment a..b of `gains` fitted: its best curve, the largest miss and where */
static double seg_fit(const double *gains, int a, int b, double *curve,
                      int *at) {
  double best = INFINITY;
  for (int s = -20; s <= 20; s++) {
    const double c = s / 20.0;
    double worst = 0;
    int w = (a + b) / 2;

    for (int i = a + 1; i < b; i++) {
      const double value =
          gains[a] + (gains[b] - gains[a]) * bend((double)(i - a) / (b - a), c);
      if (fabs(value - gains[i]) > worst) {
        worst = fabs(value - gains[i]);
        w = i;
      }
    }

    if (worst < best) {
      best = worst;
      *curve = c;
      *at = w;
    }
  }

  return b - a < 2 ? 0 : best;
}

/* `gains` (TABLE + 1 samples over a cycle) as at most DAW_MOD_MAX_POINTS
 * points: the worst segment split where it misses most until all are
 * within FIT_TOL; the count (the last point at x = 1) */
static int fit(const double *gains, int *idx, double *curve) {
  int count = 2;
  idx[0] = 0;
  idx[1] = TABLE;
  double err[DAW_MOD_MAX_POINTS];
  int at[DAW_MOD_MAX_POINTS];

  err[0] = seg_fit(gains, 0, TABLE, &curve[0], &at[0]);
  curve[1] = 0;

  while (count < DAW_MOD_MAX_POINTS) {
    int w = 0;
    for (int s = 1; s < count - 1; s++) {
      if (err[s] > err[w]) {
        w = s;
      }
    }

    if (err[w] <= FIT_TOL) {
      break;
    }

    const int split = at[w];
    memmove(idx + w + 2, idx + w + 1, (size_t)(count - w - 1) * sizeof *idx);
    memmove(err + w + 2, err + w + 1, (size_t)(count - w - 2) * sizeof *err);
    memmove(at + w + 2, at + w + 1, (size_t)(count - w - 2) * sizeof *at);
    memmove(curve + w + 2, curve + w + 1,
            (size_t)(count - w - 1) * sizeof *curve);
    idx[w + 1] = split;
    count++;
    err[w] = seg_fit(gains, idx[w], idx[w + 1], &curve[w], &at[w]);
    err[w + 1] =
        seg_fit(gains, idx[w + 1], idx[w + 2], &curve[w + 1], &at[w + 1]);
  }

  return count;
}

/* the gain over span cycles of secs (the graph's past its first: held
 * at its end), through the volume's amount a (1: the graph itself),
 * smoothed -- from the held end (once) or its steady state; how far the
 * smoothing is from that end where it stops */
static double gain_table(const LT *lfotool, double amount, double secs,
                         double span, int once, double *gains) {
  for (int i = 0; i <= TABLE; i++) {
    const double value = graph_at(lfotool, fmin(span * i / TABLE, 1));
    gains[i] = amount >= 0 ? 1 - amount * (1 - value) : 1 + amount * value;
  }

  const double tau = tau_ms(lfotool->smooth) / 1000.0;
  const double factor = exp(-span * secs / TABLE / tau);
  const double end = gains[TABLE];
  double s = end;
  double prev = INFINITY;
  double raw[TABLE + 1];

  memcpy(raw, gains, sizeof raw);
  for (int pass = 0; pass < (once ? 1 : 64) && fabs(s - prev) > 1e-7; pass++) {
    prev = s;
    for (int i = 0; i <= TABLE; i++) {
      s = factor * s + (1 - factor) * raw[i];
      gains[i] = s;
    }
  }

  const double gap = fabs(gains[TABLE] - end);
  if (once) {
    gains[TABLE] = end; /* held: where the smoothing settles */
  }

  return gap;
}

/* once, the smoothing still this far from the held end where the cycle
 * stops: the cycle lengthened to take in its settling (to GAP_LEFT) */
#define GAP_MAX 0.02
#define GAP_LEFT 0.005

/* what keeps the placeholder: a line saying why, NULL none */
static const char *exotic(const LT *lfotool, double beats, double hz) {
  if (lfotool->filter >= 0.5f) {
    return "its filter";
  }

  if (PAN_ON(lfotool) && (VOL_ON(lfotool) || lfotool->xover)) {
    return "its pan with its volume or its split";
  }

  if (lfotool->gate || lfotool->vel_pwm || lfotool->note_rate) {
    return "a MIDI gate, velocity to PWM or note to rate";
  }

  if (fabsf(lfotool->pwm - 0.5f) > 1e-3f ||
      (!lfotool->free && fabsf(lfotool->swing - 0.5f) > 1e-3f)) {
    return "its swing or PWM";
  }

  if (fabsf(lfotool->warp - WARP_1X) > 1e-3f) {
    return "its graph's warp";
  }

  if (lfotool->free ? hz < 0.01 || hz > 40 : division(beats) < 0) {
    return "a rate we have no division or Hz for";
  }

  return NULL;
}

/* our Duck from the fitted curve: synced to the division, else the
 * cycle in ms; keyed later (flp_mixer.c's duck_keys) */
static DAW_DEVICE *duck_of(FLP_BUILD *build, DAW_CHAIN *chain,
                           const LT *lfotool, const double *gains,
                           const int *idx, const double *curve, int param_count,
                           double beats, double secs) {
  DAW_DEVICE *duck = daw_chain_add(chain, "daw.duck");
  if (!duck || !daw_flp_grow(&build->ducks, &build->cap_ducks, build->n_ducks,
                             sizeof *build->ducks)) {
    daw_flp_failed(build);
    return duck;
  }

  build->ducks[build->n_ducks++] = duck;
  const int div = lfotool->free ? -1 : division(beats);
  const int synced =
      div >= 0 && fabs(secs - beats * 60.0 / daw_flp_start_bpm(build)) < 1e-9;

  duck->params[DUCK_SYNC] = synced ? 1.0f : 0.0f;
  if (synced) {
    duck->params[DUCK_DIV] = (float)div;
  }

  else {
    duck->params[DUCK_LENGTH] = (float)fmin(fmax(secs * 1000.0, 10.0), 4000.0);
  }

  duck->params[DUCK_DEPTH] = 100.0f; /* the amount's in the curve */
  duck->params[DUCK_SHAPE] = DUCK_SHAPE_DRAWN;
  duck->params[DUCK_POINTS] = (float)param_count;

  for (int i = 0; i < param_count; i++) {
    float *q = duck->params + DUCK_POINTS + 1 + 3 * i;
    q[0] = (float)idx[i] / TABLE;
    q[1] = (float)(2 * gains[idx[i]] - 1);
    q[2] = (float)curve[i];
  }

  daw_flp_report(build->doc,
                 "LFOTool (VST2): a duck: our Duck, its curve a "
                 "cycle from each kick%s",
                 lfotool->xover ? ", in a 12 dB split's band" : "");
  return duck;
}

DAW_DEVICE *daw_flp_lfotool(FLP_BUILD *build, DAW_CHAIN *chain,
                            const uint8_t *bytes, size_t len, int port) {
  LT lfotool;
  if (!decode(bytes, len, &lfotool)) {
    daw_flp_report(build->doc, "LFOTool: a state not read: a placeholder");
    return NULL;
  }

  const double beats =
      lfotool.free ? 0
                   : slot_beats(lfotool.rate, lfotool.dotted, lfotool.triplet);
  const double hz = lfotool.free ? 440.0 * pow(lfotool.rate, 4) : 0;
  const char *why = exotic(&lfotool, beats, hz);

  if (why) {
    daw_flp_report(build->doc, "LFOTool: %s: a placeholder", why);
    return NULL;
  }

  /* a duck (the volume alone, from its start; split or not) with a kick
   * to key from, outside the kick's own path: our Duck (session 91), a
   * cycle from each kick -- in a split's band as a Utility would be */
  const int duck = !PAN_ON(&lfotool) && fabsf(lfotool.phase) < 1e-3f &&
                   (build->kick_ins > 0 || build->kick_ch >= 0) &&
                   build->cur_ins >= 0 && build->in_kick &&
                   !build->in_kick[build->cur_ins];
  const int once = (lfotool.retrig && lfotool.env) || duck;
  const double secs =
      lfotool.free ? 1.0 / hz : beats * 60.0 / daw_flp_start_bpm(build);
  const double depth = fmin(fmax(lfotool.depth, 0), 1);
  /* the pan's: the graph itself, its amount the route's */
  const int pan = PAN_ON(&lfotool);
  const double a = pan ? 1 : (2.0 * lfotool.vol - 1.0) * depth;
  double gains[TABLE + 1];
  double curve[DAW_MOD_MAX_POINTS];
  int idx[DAW_MOD_MAX_POINTS];
  double span = 1;
  const double gap = gain_table(&lfotool, a, secs, span, once, gains);

  if (once && gap > GAP_MAX) {
    span += tau_ms(lfotool.smooth) / 1000.0 * log(gap / GAP_LEFT) / secs;
    if (1 / (span * secs) >= 0.01) {
      gain_table(&lfotool, a, secs, span, once, gains);
      if (!lfotool.free) {
        daw_flp_report(build->doc,
                       "LFOTool: its smoothing settling past its cycle: our "
                       "cycle the longer, in Hz at the song's starting "
                       "tempo");
      }
    }

    else {
      span = 1;
      gain_table(&lfotool, a, secs, span, once, gains);
    }
  }

  const int param_count = fit(gains, idx, curve);
  if (duck && !lfotool.xover) {
    return duck_of(build, chain, &lfotool, gains, idx, curve, param_count,
                   beats, span * secs);
  }

  /* split: the band the volume moves (the low, the high inverted) its
   * Utility's chain, the other passing */
  DAW_DEVICE *rack = daw_chain_add(chain, DAW_EFFECT_RACK);
  DAW_CHAIN *other_chain = NULL;

  if (rack && lfotool.xover) {
    rack->split = DAW_RACK_BANDS_12;
    rack->params[DAW_RACK_SPLIT(0)] =
        (float)(20.0 * pow(1000.0, fmin(fmax(lfotool.xfreq, 0), 1)));
    DAW_CHAIN *lfotool_low_chain = daw_rack_add_chain(rack, "LFOTool Low");
    DAW_CHAIN *lfotool_high_chain =
        lfotool_low_chain ? daw_rack_add_chain(rack, "LFOTool High") : NULL;

    other_chain = lfotool.xinv ? lfotool_high_chain : lfotool_low_chain;
  }

  else if (rack) {
    other_chain = daw_rack_add_chain(rack, "LFOTool");
  }

  if (duck) {
    /* split: the band's Duck */
    if (!other_chain) {
      daw_flp_failed(build);
      return rack;
    }

    duck_of(build, other_chain, &lfotool, gains, idx, curve, param_count, beats,
            span * secs);
    return rack;
  }

  DAW_DEVICE *utility =
      other_chain ? daw_chain_add(other_chain, "daw.utility") : NULL;
  if (!utility) {
    daw_flp_failed(build);
    return rack;
  }

  float *frame = rack->params + DAW_RACK_MOD(0, 0);
  frame[DAW_MOD_KIND] = DAW_MOD_LFO;
  frame[DAW_MOD_SHAPE] = DAW_MOD_DRAWN;
  frame[DAW_MOD_SYNC] = lfotool.free || span > 1 ? 0.0f : 1.0f;

  if (lfotool.free || span > 1) {
    frame[DAW_MOD_RATE] = (float)(1 / (span * secs));
  }

  else {
    frame[DAW_MOD_DIV] = (float)division(beats);
  }

  frame[DAW_MOD_PHASE] = 360.0f * fminf(fmaxf(lfotool.phase, 0), 1);
  frame[DAW_MOD_UNIPOLAR] = 1.0f;
  frame[DAW_MOD_RETRIG] = (float)(once             ? DAW_RETRIG_ONCE
                                  : lfotool.retrig ? DAW_RETRIG_ON
                                                   : DAW_RETRIG_OFF);
  frame[DAW_MOD_POINTS] = (float)param_count;

  for (int i = 0; i < param_count; i++) {
    float *q = frame + DAW_MOD_POINTS + 1 + 3 * i;
    q[0] = (float)idx[i] / TABLE;
    q[1] = (float)(2 * gains[idx[i]] - 1);
    q[2] = (float)curve[i];
  }

  const double amount = (2.0 * lfotool.pan - 1.0) * depth;
  if (pan) {
    daw_device_set(utility, "pan", (float)(-100 * amount));
  }

  else {
    daw_device_set(utility, "level", 0.0f);
  }

  if (!daw_mod_route(rack, 0, utility, pan ? UT_PAN : UT_LEVEL,
                     pan ? (float)amount : 1.0f)) {
    daw_flp_failed(build);
    return rack;
  }

  if (pan) {
    daw_flp_report(build->doc,
                   "LFOTool (VST2): our Gain Tool's pan by a rack's drawn LFO");
  }

  else if (lfotool.xover) {
    daw_flp_report(build->doc,
                   "LFOTool (VST2): our Gain Tool's level by a rack's drawn "
                   "LFO, in the %s band of a 12 dB split",
                   lfotool.xinv ? "high" : "low");
  }

  else {
    daw_flp_report(
        build->doc,
        "LFOTool (VST2): our Gain Tool's level by a rack's drawn LFO");
  }

  if (port >= 0 && lfotool.retrig) {
    if (!daw_flp_grow(&build->ears, &build->cap_ears, build->n_ears,
                      sizeof *build->ears)) {
      daw_flp_failed(build);
      return rack;
    }

    build->ears[build->n_ears++] = (FLP_EAR){rack, port};
  }

  return rack;
}

/* a MIDI Out channel's port (its state's seventh int); -1 none */
static int midi_out_port(const FLP_CHANNEL *channel) {
  if (channel->type != FLP_PLUGIN || !channel->plugin ||
      strcasecmp(channel->plugin, "MIDI Out") != 0 || channel->state_len < 28) {
    return -1;
  }

  return i32(channel->state + 24);
}

void daw_flp_ears(FLP_BUILD *build) {
  for (size_t ear = 0; ear < build->n_ears; ear++) {
    const FLP_EAR *other_ear = &build->ears[ear];
    size_t found = 0;

    for (size_t i = 0; i < build->doc->n_ch; i++) {
      if (build->track[i] &&
          midi_out_port(&build->doc->ch[i]) == other_ear->port) {
        if (!found++) {
          other_ear->rack->notes_from = build->track[i]->id;
        }
      }
    }

    if (!found) {
      daw_flp_report(build->doc,
                     "LFOTool: no MIDI Out channel on its port %d: "
                     "running free",
                     other_ear->port);
    }

    else if (found > 1) {
      daw_flp_report(build->doc,
                     "LFOTool: %zu MIDI Out channels on its port %d: the "
                     "first's notes",
                     found, other_ear->port);
    }
  }
}
