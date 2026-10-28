/* Xfer's LFOTool made ours (ctui-wm's notes/vst-replace.md v6): the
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
 * Hz for -- keeps the placeholder, reported (the user's call: those are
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

static double f64(const uint8_t *p) {
  double v;
  memcpy(&v, p, sizeof v);
  return isfinite(v) ? v : 0;
}

static float f32(const uint8_t *p) {
  float v;
  memcpy(&v, p, sizeof v);
  return isfinite(v) ? v : 0;
}

static int32_t i32(const uint8_t *p) {
  return (int32_t)((uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
                   (uint32_t)p[3] << 24);
}

/* the volume and the pan moved (their amounts off the centre) */
#define VOL_ON(t) (fabsf((t)->vol - 0.5f) > 1e-3f)
#define PAN_ON(t) (fabsf((t)->pan - 0.5f) > 1e-3f)

/* graph g's points into t (c: the chunk) */
static void graph(const uint8_t *c, int g, LT *t) {
  g = g >= 0 && g < GRAPHS ? g : 0;
  /* the graph ends at its first point at x = 1 (the plugin plays the
   * segment arriving there and holds it; more points at 1 after it, and
   * its count byte -- one short in some states, stale in others -- don't
   * matter, measured against its renders) */
  t->n = GRAPH_POINTS;
  for (int i = 1; i < GRAPH_POINTS; i++) {
    if (f64(c + OFF_X + 8 * (size_t)(GRAPH_POINTS * g + i)) >=
        65536 * (1 - 1e-5)) {
      t->n = i + 1;
      break;
    }
  }
  for (int i = 0; i < t->n; i++) {
    const size_t at = 8 * (size_t)(GRAPH_POINTS * g + i);
    t->pt[i] = (PT){fmin(fmax(f64(c + OFF_X + at) / 65536.0, 0), 1),
                    fmin(fmax(f64(c + OFF_Y + at), 0), 1),
                    fmin(fmax(f64(c + OFF_C + at), 0), 1)};
  }
  t->warp = f32(c + OFF_WARP + 4 * (size_t)g);
}

/* the knobs and the graph that moves something (the volume's, else the
 * pan's); 0 not LFOTool's chunk */
static int decode(const uint8_t *p, size_t n, LT *t) {
  if (n < CHUNK_AT + CHUNK_MIN || i32(p) != -9) {
    return 0;
  }
  const int32_t len = i32(p + 9);
  if (len < CHUNK_MIN || (size_t)len > n - CHUNK_AT) {
    return 0;
  }
  const uint8_t *c = p + CHUNK_AT;
  t->rate = f32(c + OFF_RATE);
  t->smooth = f32(c + OFF_SMOOTH);
  t->vol = f32(c + OFF_VOL);
  t->pan = f32(c + OFF_PAN);
  t->depth = f32(c + OFF_DEPTH);
  t->phase = f32(c + OFF_PHASE);
  t->swing = f32(c + OFF_SWING);
  t->pwm = f32(c + OFF_PWM);
  t->filter = f32(c + OFF_FILTER);
  t->xfreq = f32(c + OFF_XFREQ);
  t->xinv = c[OFF_XINV] != 0;
  t->free = c[OFF_FREE] != 0;
  t->dotted = c[OFF_DOTTED] != 0;
  t->triplet = c[OFF_TRIPLET] != 0;
  t->retrig = c[OFF_RETRIG] != 0;
  t->env = c[OFF_ENV] != 0;
  t->gate = c[OFF_GATE] != 0;
  t->vel_pwm = c[OFF_VEL_PWM] != 0;
  t->note_rate = c[OFF_NOTE_RATE] != 0;
  t->xover = c[OFF_XOVER] != 0;
  graph(c, PAN_ON(t) && !VOL_ON(t) ? c[OFF_PAN_GRAPH] : c[OFF_VOL_GRAPH], t);
  return 1;
}

/* a synced rate's beats; 0 none ("fast") */
static double slot_beats(float v, int dotted, int triplet) {
  int s = (int)(fminf(fmaxf(v, 0), 1) * SLOTS + 1e-4f);
  s = s >= SLOTS ? SLOTS - 1 : s;
  if (s >= SLOT_FAST) {
    return 0;
  }
  if (s % 3 == 1 && !dotted) {
    s -= 1;
  } else if (s % 3 == 2 && !triplet) {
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

/* the graph's value (1 the top) at t */
static double graph_at(const LT *t, double x) {
  if (t->n <= 0) {
    return 0.5;
  }
  int i = 0;
  while (i + 1 < t->n && t->pt[i + 1].x <= x) {
    i++;
  }
  const PT *a = &t->pt[i];
  if (i + 1 >= t->n || x < a->x) {
    return 1 - a->y;
  }
  const PT *b = &t->pt[i + 1];
  const double u = b->x > a->x ? (x - a->x) / (b->x - a->x) : 1;
  const double k = a->c <= 0   ? 120
                   : a->c >= 1 ? -120
                               : 5 * log((1 - a->c) / a->c);
  const double w = fabs(k) < 1e-9 ? u : (1 - exp(-k * u)) / (1 - exp(-k));
  return 1 - (a->y + (b->y - a->y) * w);
}

/* our curve (synth.c's bend): u^k over 0, its mirror under; k 1 + 3|c| */
static double bend(double u, double c) {
  const double k = 1 + 3 * fabs(c);
  return c >= 0 ? pow(u, k) : 1 - pow(1 - u, k);
}

/* segment a..b of g fitted: its best curve, the largest miss and where */
static double seg_fit(const double *g, int a, int b, double *curve, int *at) {
  double best = INFINITY;
  for (int s = -20; s <= 20; s++) {
    const double c = s / 20.0;
    double worst = 0;
    int w = (a + b) / 2;
    for (int i = a + 1; i < b; i++) {
      const double v =
          g[a] + (g[b] - g[a]) * bend((double)(i - a) / (b - a), c);
      if (fabs(v - g[i]) > worst) {
        worst = fabs(v - g[i]);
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

/* g (TABLE + 1 samples over a cycle) as at most DAW_MOD_MAX_POINTS
 * points: the worst segment split where it misses most until all are
 * within FIT_TOL; the count (the last point at x = 1) */
static int fit(const double *g, int *idx, double *curve) {
  int n = 2;
  idx[0] = 0;
  idx[1] = TABLE;
  double err[DAW_MOD_MAX_POINTS];
  int at[DAW_MOD_MAX_POINTS];
  err[0] = seg_fit(g, 0, TABLE, &curve[0], &at[0]);
  curve[1] = 0;
  while (n < DAW_MOD_MAX_POINTS) {
    int w = 0;
    for (int s = 1; s < n - 1; s++) {
      if (err[s] > err[w]) {
        w = s;
      }
    }
    if (err[w] <= FIT_TOL) {
      break;
    }
    const int split = at[w];
    memmove(idx + w + 2, idx + w + 1, (size_t)(n - w - 1) * sizeof *idx);
    memmove(err + w + 2, err + w + 1, (size_t)(n - w - 2) * sizeof *err);
    memmove(at + w + 2, at + w + 1, (size_t)(n - w - 2) * sizeof *at);
    memmove(curve + w + 2, curve + w + 1, (size_t)(n - w - 1) * sizeof *curve);
    idx[w + 1] = split;
    n++;
    err[w] = seg_fit(g, idx[w], idx[w + 1], &curve[w], &at[w]);
    err[w + 1] = seg_fit(g, idx[w + 1], idx[w + 2], &curve[w + 1], &at[w + 1]);
  }
  return n;
}

/* the gain over span cycles of secs (the graph's past its first: held
 * at its end), through the volume's amount a (1: the graph itself),
 * smoothed -- from the held end (once) or its steady state; how far the
 * smoothing is from that end where it stops */
static double gain_table(const LT *t, double a, double secs, double span,
                         int once, double *g) {
  for (int i = 0; i <= TABLE; i++) {
    const double v = graph_at(t, fmin(span * i / TABLE, 1));
    g[i] = a >= 0 ? 1 - a * (1 - v) : 1 + a * v;
  }
  const double tau = tau_ms(t->smooth) / 1000.0;
  const double k = exp(-span * secs / TABLE / tau);
  const double end = g[TABLE];
  double s = end, prev = INFINITY;
  double raw[TABLE + 1];
  memcpy(raw, g, sizeof raw);
  for (int pass = 0; pass < (once ? 1 : 64) && fabs(s - prev) > 1e-7; pass++) {
    prev = s;
    for (int i = 0; i <= TABLE; i++) {
      s = k * s + (1 - k) * raw[i];
      g[i] = s;
    }
  }
  const double gap = fabs(g[TABLE] - end);
  if (once) {
    g[TABLE] = end; /* held: where the smoothing settles */
  }
  return gap;
}

/* once, the smoothing still this far from the held end where the cycle
 * stops: the cycle lengthened to take in its settling (to GAP_LEFT) */
#define GAP_MAX 0.02
#define GAP_LEFT 0.005

/* what keeps the placeholder: a line saying why, NULL none */
static const char *exotic(const LT *t, double beats, double hz) {
  if (t->filter >= 0.5f) {
    return "its filter";
  }
  if (PAN_ON(t) && (VOL_ON(t) || t->xover)) {
    return "its pan with its volume or its split";
  }
  if (t->gate || t->vel_pwm || t->note_rate) {
    return "a MIDI gate, velocity to PWM or note to rate";
  }
  if (fabsf(t->pwm - 0.5f) > 1e-3f ||
      (!t->free && fabsf(t->swing - 0.5f) > 1e-3f)) {
    return "its swing or PWM";
  }
  if (fabsf(t->warp - WARP_1X) > 1e-3f) {
    return "its graph's warp";
  }
  if (t->free ? hz < 0.01 || hz > 40 : division(beats) < 0) {
    return "a rate we have no division or Hz for";
  }
  return NULL;
}

/* our Duck from the fitted curve: synced to the division, else the
 * cycle in ms; keyed later (flp_mixer.c's duck_keys) */
static DAW_DEVICE *duck_of(FLP_BUILD *b, DAW_CHAIN *ch, const LT *t,
                           const double *g, const int *idx, const double *curve,
                           int np, double beats, double secs) {
  DAW_DEVICE *d = daw_chain_add(ch, "daw.duck");
  if (!d ||
      !daw_flp_grow(&b->ducks, &b->cap_ducks, b->n_ducks, sizeof *b->ducks)) {
    daw_flp_failed(b);
    return d;
  }
  b->ducks[b->n_ducks++] = d;
  const int div = t->free ? -1 : division(beats);
  const int synced =
      div >= 0 && fabs(secs - beats * 60.0 / daw_flp_start_bpm(b)) < 1e-9;
  d->params[DUCK_SYNC] = synced ? 1.0f : 0.0f;
  if (synced) {
    d->params[DUCK_DIV] = (float)div;
  } else {
    d->params[DUCK_LENGTH] = (float)fmin(fmax(secs * 1000.0, 10.0), 4000.0);
  }
  d->params[DUCK_DEPTH] = 100.0f; /* the amount's in the curve */
  d->params[DUCK_SHAPE] = DUCK_SHAPE_DRAWN;
  d->params[DUCK_POINTS] = (float)np;
  for (int i = 0; i < np; i++) {
    float *q = d->params + DUCK_POINTS + 1 + 3 * i;
    q[0] = (float)idx[i] / TABLE;
    q[1] = (float)(2 * g[idx[i]] - 1);
    q[2] = (float)curve[i];
  }
  daw_flp_report(b->doc,
                 "LFOTool (VST2): a duck: our Duck, its curve a "
                 "cycle from each kick%s",
                 t->xover ? ", in a 12 dB split's band" : "");
  return d;
}

DAW_DEVICE *daw_flp_lfotool(FLP_BUILD *b, DAW_CHAIN *ch, const uint8_t *p,
                            size_t n, int port) {
  LT t;
  if (!decode(p, n, &t)) {
    daw_flp_report(b->doc, "LFOTool: a state not read: a placeholder");
    return NULL;
  }
  const double beats = t.free ? 0 : slot_beats(t.rate, t.dotted, t.triplet);
  const double hz = t.free ? 440.0 * pow(t.rate, 4) : 0;
  const char *why = exotic(&t, beats, hz);
  if (why) {
    daw_flp_report(b->doc, "LFOTool: %s: a placeholder", why);
    return NULL;
  }
  /* a duck (the volume alone, from its start; split or not) with a kick
   * to key from, outside the kick's own path: our Duck (session 91), a
   * cycle from each kick -- in a split's band as a Utility would be */
  const int duck = !PAN_ON(&t) && fabsf(t.phase) < 1e-3f &&
                   (b->kick_ins > 0 || b->kick_ch >= 0) && b->cur_ins >= 0 &&
                   b->in_kick && !b->in_kick[b->cur_ins];
  const int once = (t.retrig && t.env) || duck;
  const double secs = t.free ? 1.0 / hz : beats * 60.0 / daw_flp_start_bpm(b);
  const double depth = fmin(fmax(t.depth, 0), 1);
  /* the pan's: the graph itself, its amount the route's */
  const int pan = PAN_ON(&t);
  const double a = pan ? 1 : (2.0 * t.vol - 1.0) * depth;
  double g[TABLE + 1], curve[DAW_MOD_MAX_POINTS];
  int idx[DAW_MOD_MAX_POINTS];
  double span = 1;
  const double gap = gain_table(&t, a, secs, span, once, g);
  if (once && gap > GAP_MAX) {
    span += tau_ms(t.smooth) / 1000.0 * log(gap / GAP_LEFT) / secs;
    if (1 / (span * secs) >= 0.01) {
      gain_table(&t, a, secs, span, once, g);
      if (!t.free) {
        daw_flp_report(b->doc,
                       "LFOTool: its smoothing settling past its cycle: our "
                       "cycle the longer, in Hz at the song's starting "
                       "tempo");
      }
    } else {
      span = 1;
      gain_table(&t, a, secs, span, once, g);
    }
  }
  const int np = fit(g, idx, curve);
  if (duck && !t.xover) {
    return duck_of(b, ch, &t, g, idx, curve, np, beats, span * secs);
  }

  /* split: the band the volume moves (the low, the high inverted) its
   * Utility's chain, the other passing */
  DAW_DEVICE *rack = daw_chain_add(ch, DAW_EFFECT_RACK);
  DAW_CHAIN *c = NULL;
  if (rack && t.xover) {
    rack->split = DAW_RACK_BANDS_12;
    rack->params[DAW_RACK_SPLIT(0)] =
        (float)(20.0 * pow(1000.0, fmin(fmax(t.xfreq, 0), 1)));
    DAW_CHAIN *lo = daw_rack_add_chain(rack, "LFOTool Low");
    DAW_CHAIN *hi = lo ? daw_rack_add_chain(rack, "LFOTool High") : NULL;
    c = t.xinv ? hi : lo;
  } else if (rack) {
    c = daw_rack_add_chain(rack, "LFOTool");
  }
  if (duck) { /* split: the band's Duck */
    if (!c) {
      daw_flp_failed(b);
      return rack;
    }
    duck_of(b, c, &t, g, idx, curve, np, beats, span * secs);
    return rack;
  }
  DAW_DEVICE *ut = c ? daw_chain_add(c, "daw.utility") : NULL;
  if (!ut) {
    daw_flp_failed(b);
    return rack;
  }
  float *f = rack->params + DAW_RACK_MOD(0, 0);
  f[DAW_MOD_KIND] = DAW_MOD_LFO;
  f[DAW_MOD_SHAPE] = DAW_MOD_DRAWN;
  f[DAW_MOD_SYNC] = t.free || span > 1 ? 0.0f : 1.0f;
  if (t.free || span > 1) {
    f[DAW_MOD_RATE] = (float)(1 / (span * secs));
  } else {
    f[DAW_MOD_DIV] = (float)division(beats);
  }
  f[DAW_MOD_PHASE] = 360.0f * fminf(fmaxf(t.phase, 0), 1);
  f[DAW_MOD_UNIPOLAR] = 1.0f;
  f[DAW_MOD_RETRIG] = (float)(once       ? DAW_RETRIG_ONCE
                              : t.retrig ? DAW_RETRIG_ON
                                         : DAW_RETRIG_OFF);
  f[DAW_MOD_POINTS] = (float)np;
  for (int i = 0; i < np; i++) {
    float *q = f + DAW_MOD_POINTS + 1 + 3 * i;
    q[0] = (float)idx[i] / TABLE;
    q[1] = (float)(2 * g[idx[i]] - 1);
    q[2] = (float)curve[i];
  }
  const double amt = (2.0 * t.pan - 1.0) * depth;
  if (pan) {
    daw_device_set(ut, "pan", (float)(-100 * amt));
  } else {
    daw_device_set(ut, "level", 0.0f);
  }
  if (!daw_mod_route(rack, 0, ut, pan ? UT_PAN : UT_LEVEL,
                     pan ? (float)amt : 1.0f)) {
    daw_flp_failed(b);
    return rack;
  }
  if (pan) {
    daw_flp_report(b->doc,
                   "LFOTool (VST2): our Utility's pan by a rack's drawn LFO");
  } else if (t.xover) {
    daw_flp_report(b->doc,
                   "LFOTool (VST2): our Utility's level by a rack's drawn "
                   "LFO, in the %s band of a 12 dB split",
                   t.xinv ? "high" : "low");
  } else {
    daw_flp_report(b->doc,
                   "LFOTool (VST2): our Utility's level by a rack's drawn LFO");
  }
  if (port >= 0 && t.retrig) {
    if (!daw_flp_grow(&b->ears, &b->cap_ears, b->n_ears, sizeof *b->ears)) {
      daw_flp_failed(b);
      return rack;
    }
    b->ears[b->n_ears++] = (FLP_EAR){rack, port};
  }
  return rack;
}

/* a MIDI Out channel's port (its state's seventh int); -1 none */
static int midi_out_port(const FLP_CHANNEL *c) {
  if (c->type != FLP_PLUGIN || !c->plugin ||
      strcasecmp(c->plugin, "MIDI Out") != 0 || c->state_len < 28) {
    return -1;
  }
  return i32(c->state + 24);
}

void daw_flp_ears(FLP_BUILD *b) {
  for (size_t e = 0; e < b->n_ears; e++) {
    const FLP_EAR *r = &b->ears[e];
    size_t found = 0;
    for (size_t i = 0; i < b->doc->n_ch; i++) {
      if (b->track[i] && midi_out_port(&b->doc->ch[i]) == r->port) {
        if (!found++) {
          r->rack->notes_from = b->track[i]->id;
        }
      }
    }
    if (!found) {
      daw_flp_report(b->doc,
                     "LFOTool: no MIDI Out channel on its port %d: "
                     "running free",
                     r->port);
    } else if (found > 1) {
      daw_flp_report(b->doc,
                     "LFOTool: %zu MIDI Out channels on its port %d: the "
                     "first's notes",
                     found, r->port);
    }
  }
}
