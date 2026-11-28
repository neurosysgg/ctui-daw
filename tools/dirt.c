/* dirt: where the dirt of a heavy dynamics chain comes from -- the study
 * of notes/dirt.md, measured. Chains of the engine's own devices, driven
 * directly (as tests/fx_test.c does: no project, no plan), each stage one
 * of
 *
 *   o  daw.multiband at its 3-Band Squash preset (the upward / downward
 *      squash of presets/daw.multiband/), its time knob at --time
 *   s  daw.saturator: +18 dB into the hard curve, its own oversampling off
 *
 * run three ways: base (all at the rate), nl (each s alone at 4x through
 * c-µdsp's os.h, the o's at the rate: oversampling only the nonlinear
 * nodes) and island (the whole chain once at 4x: one up, the stages, one
 * down -- what a global high-rate render is, short of the hosted plugins).
 * Measured in doubles over 65536 frames (a 7-term Blackman-Harris window:
 * a pure sine's measures -160 dB) after 1.5 s of warm-up:
 *
 *   alias  a sine of 2345.6 Hz in: the energy off its harmonics (+-14
 *          bins) against the whole -- aliases, and noise; and where it is,
 *          by the squash's bands (under 88 Hz, to 2.5 kHz, above)
 *   sb     110.3 + 1712.9 Hz in (both in the middle band): the energy at
 *          1712.9 +- k 110.3 (k 1..8) against 1712.9's -- the low tone's
 *          ripple on the band's gain (gain modulation; a saturator's IM too)
 *   inh    a saw in: the energy off its harmonics against the whole
 *
 * The experiments (`dirt [e1|e2|e3|e4|e5]...`, all by default):
 *
 *   e1  precision: each stage's output perturbed by (1 + eps u), u uniform
 *       in [-1, 1] (a rounding of eps at every sample, every stage: eps
 *       2^-20 is 16 of float's 2^-24), the residual against the clean run
 *       at three levels -- and at 2 eps, which must be 6 dB more (linear)
 *   e2  oversampling: alias and sb, base vs nl vs island, and the cost
 *   e3  the squash's time knob swept: sb and alias, base vs island
 *   e4  oscillators (naive, c-µdsp's PolyBLEP, additive) at C6 and C7
 *       through 0-8 squashes, then a saturator: inh (and at 4x)
 *   e5  the squash's floor (no lift for a band under it): e1's residual,
 *       e2's alias and e4's inh through 8 squashes, by the floor
 *
 * --csv FILE writes every number as exp,chain,mode,signal,metric,value. */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__SSE__)
#include <xmmintrin.h>
#endif

#include "engine/device.h"
#include "engine/effects/multiband.h"
#include "fx/os.h"
#include "synth/osc.h"

#define RATE 48000u
#define BLOCK 256u
#define OS 4u
#define WARM 72000u
#define NFFT 65536u
#define FRAMES (WARM + NFFT)
#define MAXN 16
#define W 14 /* bins either side of a line: the window's main lobe and more */

static const double PI = 3.14159265358979323846;
static FILE *g_csv;
static float g_floor = -80.0f; /* the squash's floor (e5 moves it) */

static void csv(const char *exp, const char *chain, const char *mode,
                const char *sig, const char *metric, double v) {
  if (g_csv) {
    fprintf(g_csv, "%s,%s,%s,%s,%s,%.3f\n", exp, chain, mode, sig, metric, v);
  }
}

/* --- the chain ------------------------------------------------------------ */

typedef struct {
  const DAW_DEVICE_TYPE *t;
  void *st;
  DAW_TRANSPORT tr;
} NODE;

typedef struct {
  uint32_t factor, n;
  NODE node[MAXN];
  UDSP_OS os;
  float hi[2 * BLOCK * OS];
} SEG;

typedef struct {
  uint32_t n;
  SEG *seg[MAXN];
  double eps;
  uint32_t rng;
} CHAIN;

typedef enum { M_BASE, M_NL, M_ISLAND } MODE;
static const char *const MODES[] = {"base", "nl", "island"};

/* the 3-Band Squash preset, by the parameters' ids */
static const float SQUASH[][2] = {
    {1, 100},      {2, 100},      {3, 88},       {4, 2500},     {5, 1},
    {6, 0},        {101, -33.8f}, {102, 66.7f},  {103, -40.8f}, {104, 4.17f},
    {105, 47.8f},  {106, 282},    {107, 10.3f},  {121, -30.2f}, {122, 66.7f},
    {123, -41.8f}, {124, 4.17f},  {125, 22.4f},  {126, 282},    {127, 5.7f},
    {141, -35.5f}, {142, 66.7f},  {143, -40.8f}, {144, 4.17f},  {145, 13.5f},
    {146, 132},    {147, 10.3f}};
static const float SAT[][2] = {{1, 18}, {2, 1}, {9, 0}};

static void set_id(const DAW_DEVICE_TYPE *t, void *st, uint32_t id, float v) {
  for (uint32_t i = 0; i < t->n_params; i++) {
    if (t->params[i].id == id) {
      t->set_param(st, i, v);
      return;
    }
  }
  fprintf(stderr, "dirt: %s has no parameter %u\n", t->id, id);
  exit(1);
}

static void node_make(NODE *nd, char kind, uint32_t rate, float time_pct) {
  const char *id = kind == 'o' ? "daw.multiband" : "daw.saturator";
  nd->t = daw_device_type(id);
  if (!nd->t) {
    fprintf(stderr, "dirt: no %s\n", id);
    exit(1);
  }
  DAW_SETUP su = {rate, BLOCK * OS, NULL, nd->t, NULL, NULL};
  nd->st = calloc(1, nd->t->size(&su));
  nd->t->init(nd->st, &su, NULL);
  for (uint32_t i = 0; i < nd->t->n_params; i++) {
    nd->t->set_param(nd->st, i, nd->t->params[i].def);
  }
  if (kind == 'o') {
    for (size_t i = 0; i < sizeof SQUASH / sizeof *SQUASH; i++) {
      set_id(nd->t, nd->st, (uint32_t)SQUASH[i][0], SQUASH[i][1]);
    }
    set_id(nd->t, nd->st, 2, time_pct);
    set_id(nd->t, nd->st, 8, g_floor);
  } else {
    for (size_t i = 0; i < sizeof SAT / sizeof *SAT; i++) {
      set_id(nd->t, nd->st, (uint32_t)SAT[i][0], SAT[i][1]);
    }
  }
  if (nd->t->prepare) {
    nd->t->prepare(nd->st);
  }
  nd->tr = (DAW_TRANSPORT){.rate = rate,
                           .playing = 1,
                           .bpm = 120.0,
                           .beats_per_bar = 4,
                           .beat_unit = 4};
}

static SEG *seg_new(uint32_t factor) {
  SEG *s = calloc(1, sizeof *s);
  s->factor = factor;
  udsp_os_reset(&s->os);
  return s;
}

static void chain_make(CHAIN *c, const char *spec, MODE mode, float time_pct,
                       double eps) {
  memset(c, 0, sizeof *c);
  c->eps = eps;
  c->rng = 0x9e3779b9u;
  SEG *cur = NULL;
  for (const char *p = spec; *p; p++) {
    if (*p != 'o' && *p != 's') {
      fprintf(stderr, "dirt: a chain is o's and s's: %s\n", spec);
      exit(1);
    }
    uint32_t f = mode == M_ISLAND || (mode == M_NL && *p == 's') ? OS : 1;
    /* nl: each s a segment of its own, the o's between them one */
    if (!cur || cur->factor != f || (mode == M_NL && *p == 's')) {
      cur = c->seg[c->n++] = seg_new(f);
    }
    node_make(&cur->node[cur->n++], *p, RATE * f, time_pct);
  }
}

static void chain_free(CHAIN *c) {
  for (uint32_t i = 0; i < c->n; i++) {
    for (uint32_t j = 0; j < c->seg[i]->n; j++) {
      NODE *nd = &c->seg[i]->node[j];
      if (nd->t->fini) {
        nd->t->fini(nd->st);
      }
      free(nd->st);
    }
    free(c->seg[i]);
  }
}

static void node_run(NODE *nd, float *x, uint32_t frames) {
  DAW_BUS in[DAW_MAX_BUSES] = {{x, 2, 1, 0}};
  DAW_BUS out[DAW_MAX_BUSES] = {{x, 2, 1, 0}};
  uint32_t ni = nd->t->n_inputs ? nd->t->n_inputs : 1;
  uint32_t no = nd->t->n_outputs ? nd->t->n_outputs : 1;
  for (uint32_t i = 1; i < DAW_MAX_BUSES; i++) {
    in[i] = (DAW_BUS){NULL, 2, 0, 0};
    out[i] = (DAW_BUS){NULL, 2, 0, 0};
  }
  DAW_PROCESS p = {x,  frames, NULL, 0,    NULL, 0, &nd->tr, in,
                   ni, out,    no,   NULL, NULL, 0, NULL};
  nd->t->process(nd->st, &p);
  nd->tr.frame += frames;
}

/* every sample times 1 + eps u */
static void perturb(CHAIN *c, float *x, uint32_t n) {
  for (uint32_t i = 0; i < n; i++) {
    c->rng ^= c->rng << 13;
    c->rng ^= c->rng >> 17;
    c->rng ^= c->rng << 5;
    double u = (double)(int32_t)c->rng / 2147483648.0;
    x[i] = (float)((double)x[i] * (1.0 + c->eps * u));
  }
}

static double now(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec + 1e-9 * (double)ts.tv_nsec;
}

/* io (stereo, FRAMES) in place; the seconds it took */
static double chain_run(CHAIN *c, float *io) {
  double t0 = now();
  for (uint32_t at = 0; at < FRAMES; at += BLOCK) {
    uint32_t k = FRAMES - at < BLOCK ? FRAMES - at : BLOCK;
    float *x = io + 2 * (size_t)at;
    for (uint32_t i = 0; i < c->n; i++) {
      SEG *s = c->seg[i];
      float *y = x;
      uint32_t m = k;
      if (s->factor > 1) {
        udsp_os_up(&s->os, x, s->hi, k, s->factor);
        y = s->hi;
        m = k * s->factor;
      }
      for (uint32_t j = 0; j < s->n; j++) {
        node_run(&s->node[j], y, m);
        if (c->eps > 0.0) {
          perturb(c, y, 2 * m);
        }
      }
      if (s->factor > 1) {
        udsp_os_down(&s->os, s->hi, x, k, s->factor);
      }
    }
  }
  return now() - t0;
}

/* --- signals ---------------------------------------------------------------
 */

static float *signal_new(void) {
  return calloc(2 * (size_t)FRAMES, sizeof(float));
}

static void put(float *x, uint32_t i, double v) {
  x[2 * i] = x[2 * i + 1] = (float)v;
}

static void tones(float *x, double f1, double a1, double f2, double a2) {
  for (uint32_t i = 0; i < FRAMES; i++) {
    double t = (double)i / RATE;
    put(x, i, a1 * sin(2 * PI * f1 * t) + a2 * sin(2 * PI * f2 * t));
  }
}

typedef enum { OSC_NAIVE, OSC_BLEP, OSC_ADDITIVE } OSC_KIND;
static const char *const OSCS[] = {"naive", "polyblep", "additive"};

/* a saw at amp; *f0 the frequency it is exactly (the phase's increment) */
static void saw(float *x, double hz, double amp, OSC_KIND kind, double *f0) {
  UDSP_OSC o;
  udsp_osc_init(&o, UDSP_OSC_SAW, 1);
  o.inc = udsp_osc_inc_hz(hz, RATE);
  *f0 = (double)o.inc * RATE / 4294967296.0;
  if (kind == OSC_BLEP) {
    float *m = malloc(FRAMES * sizeof(float));
    udsp_osc_render(&o, m, FRAMES);
    for (uint32_t i = 0; i < FRAMES; i++) {
      put(x, i, amp * m[i]);
    }
    free(m);
    return;
  }
  for (uint32_t i = 0; i < FRAMES; i++) {
    double v = 0.0;
    if (kind == OSC_NAIVE) {
      v = (double)o.phase / 2147483648.0 - 1.0;
      o.phase += o.inc;
    } else {
      double t = (double)i / RATE;
      for (int h = 1; h * *f0 < RATE / 2.0; h++) {
        v -= (2.0 / PI) * sin(2 * PI * h * *f0 * t) / h;
      }
    }
    put(x, i, amp * v);
  }
}

/* --- measuring -------------------------------------------------------------
 */

static void fft(double *re, double *im, uint32_t n) {
  for (uint32_t i = 1, j = 0; i < n; i++) {
    uint32_t b = n >> 1;
    for (; j & b; b >>= 1) {
      j ^= b;
    }
    j ^= b;
    if (i < j) {
      double t = re[i];
      re[i] = re[j];
      re[j] = t;
      t = im[i];
      im[i] = im[j];
      im[j] = t;
    }
  }
  for (uint32_t len = 2; len <= n; len <<= 1) {
    for (uint32_t k = 0; k < len / 2; k++) {
      double a = -2 * PI * k / len;
      double wr = cos(a), wi = sin(a);
      for (uint32_t i = 0; i < n; i += len) {
        uint32_t u = i + k, v = i + k + len / 2;
        double xr = re[v] * wr - im[v] * wi;
        double xi = re[v] * wi + im[v] * wr;
        re[v] = re[u] - xr;
        im[v] = im[u] - xi;
        re[u] += xr;
        im[u] += xi;
      }
    }
  }
}

/* the left channel's power spectrum over the measured frames, bins 0..N/2 */
static double *spectrum(const float *x) {
  double *re = calloc(NFFT, sizeof(double));
  double *im = calloc(NFFT, sizeof(double));
  for (uint32_t i = 0; i < NFFT; i++) {
    static const double BH7[] = {
        0.27105140069342, 0.43329793923448, 0.21812299954311, 0.06592544638803,
        0.01081174209837, 0.00077658482522, 0.00001388721735};
    double t = 2 * PI * i / NFFT, w = 0.0;
    for (int j = 0; j < 7; j++) {
      w += (j % 2 ? -1.0 : 1.0) * BH7[j] * cos(j * t);
    }
    re[i] = w * x[2 * ((size_t)WARM + i)];
  }
  fft(re, im, NFFT);
  for (uint32_t k = 0; k <= NFFT / 2; k++) {
    re[k] = re[k] * re[k] + im[k] * im[k];
  }
  free(im);
  return re;
}

static double db(double p) { return p > 1e-300 ? 10.0 * log10(p) : -3000.0; }

static int64_t bin_of(double hz) {
  return (int64_t)floor(hz * NFFT / RATE + 0.5);
}

#define SPLIT_LOW 88.0
#define SPLIT_HIGH 2500.0

static int band_of(uint32_t k) {
  double hz = (double)k * RATE / NFFT;
  return hz < SPLIT_LOW ? 0 : hz < SPLIT_HIGH ? 1 : 2;
}

static double line(const double *p, double hz) {
  double e = 0.0;
  int64_t c = bin_of(hz);
  for (int64_t k = c - W; k <= c + W; k++) {
    if (k >= 1 && k <= NFFT / 2) {
      e += p[k];
    }
  }
  return e;
}

/* the energy off f0's harmonics against the whole (dB); band (NULL: not
 * wanted) the same by the squash's bands */
static double off_bands(const double *p, double f0, double band[3]) {
  static unsigned char mask[NFFT / 2 + 1];
  memset(mask, 0, sizeof mask);
  for (int k = 0; k <= W; k++) {
    mask[k] = 1; /* DC */
  }
  for (int h = 1; h * f0 < RATE / 2.0; h++) {
    int64_t c = bin_of(h * f0);
    for (int64_t k = c - W; k <= c + W; k++) {
      if (k >= 0 && k <= NFFT / 2) {
        mask[k] = 1;
      }
    }
  }
  double all = 0.0, off = 0.0, b[3] = {0};
  for (uint32_t k = 1; k <= NFFT / 2; k++) {
    all += p[k];
    if (!mask[k]) {
      off += p[k];
      b[band_of(k)] += p[k];
    }
  }
  for (int i = 0; band && i < 3; i++) {
    band[i] = db(b[i]) - db(all);
  }
  return db(off) - db(all);
}

static double off_harmonics(const double *p, double f0) {
  return off_bands(p, f0, NULL);
}

#define F_ALIAS 2345.6
#define F_LOW 110.3
#define F_HIGH 1712.9

static double sidebands(const double *p) {
  double e = 0.0;
  for (int k = 1; k <= 8; k++) {
    e += line(p, F_HIGH + k * F_LOW) + line(p, F_HIGH - k * F_LOW);
  }
  return db(e) - db(line(p, F_HIGH));
}

static double rms_db(const float *x) {
  double e = 0.0;
  for (uint32_t i = 0; i < NFFT; i++) {
    double v = x[2 * ((size_t)WARM + i)];
    e += v * v;
  }
  return db(e / NFFT);
}

static double residual_db(const float *a, const float *b) {
  double e = 0.0;
  for (uint32_t i = 0; i < NFFT; i++) {
    double v = (double)a[2 * ((size_t)WARM + i)] - b[2 * ((size_t)WARM + i)];
    e += v * v;
  }
  return db(e / NFFT);
}

/* the energy in the squash's bands against the whole (dB) */
static void bands(const double *p, double band[3]) {
  double all = 0.0, b[3] = {0};
  for (uint32_t k = 1; k <= NFFT / 2; k++) {
    all += p[k];
    b[band_of(k)] += p[k];
  }
  for (int i = 0; i < 3; i++) {
    band[i] = db(b[i]) - db(all);
  }
}

/* a - b into d, then the residual's level (dBFS rms) in the bands */
static void residual_bands(const float *a, const float *b, float *d, double res,
                           double band[3]) {
  for (size_t i = 0; i < 2 * (size_t)FRAMES; i++) {
    d[i] = a[i] - b[i];
  }
  double *p = spectrum(d);
  bands(p, band);
  free(p);
  for (int i = 0; i < 3; i++) {
    band[i] += res;
  }
}

/* a chain over a signal: out (FRAMES stereo, the caller's), the seconds */
static double render(const char *spec, MODE mode, float time_pct, double eps,
                     const float *in, float *out) {
  CHAIN c;
  chain_make(&c, spec, mode, time_pct, eps);
  memcpy(out, in, 2 * (size_t)FRAMES * sizeof(float));
  double s = chain_run(&c, out);
  chain_free(&c);
  return s;
}

static void spec_name(char *buf, size_t n, const char *spec) {
  snprintf(buf, n, "%s", *spec ? spec : "-");
}

/* --- the experiments --------------------------------------------------------
 */

static void e1(void) {
  static const char *const CHAINS[] = {"o", "oooo", "oooooooo", "sosososo"};
  static const double LEVELS[] = {-18, -50, -70};
  const double eps = ldexp(1.0, -20);
  printf("\ne1  precision: every stage's output x (1 + eps u), eps 2^-20 "
         "(16 ULP)\n");
  printf("    two tones %.1f + %.1f Hz, each at the level; out: the clean "
         "run's rms;\n"
         "    res: the perturbed run's residual against it; gain: res - out "
         "- the eps's own\n"
         "    -125.2 dB rms (what one stage's perturbation is); 2eps: the "
         "residual at 2 eps less\n"
         "    the residual at eps (6.0: linear)\n\n",
         F_LOW, F_HIGH);
  printf("    %-10s %6s %9s %9s %8s %6s %8s %8s %8s\n", "chain", "level",
         "out dB", "res dB", "gain dB", "2eps", "res <88", "res mid",
         "res >2k5");
  const double eps_db = 20.0 * log10(eps / sqrt(3.0));
  float *in = signal_new(), *a = signal_new(), *b = signal_new(),
        *d = signal_new();
  for (size_t ci = 0; ci < sizeof CHAINS / sizeof *CHAINS; ci++) {
    for (size_t li = 0; li < sizeof LEVELS / sizeof *LEVELS; li++) {
      double amp = pow(10.0, LEVELS[li] / 20.0);
      tones(in, F_LOW, amp, F_HIGH, amp);
      render(CHAINS[ci], M_BASE, 100, 0.0, in, a);
      render(CHAINS[ci], M_BASE, 100, eps, in, b);
      render(CHAINS[ci], M_BASE, 100, 2 * eps, in, d);
      double out = rms_db(a), res = residual_db(a, b);
      double res2 = residual_db(a, d);
      double gain = res - out - eps_db, rb[3];
      float *r = signal_new();
      residual_bands(a, b, r, res, rb);
      free(r);
      printf("    %-10s %6.0f %9.1f %9.1f %8.1f %6.1f %8.1f %8.1f %8.1f\n",
             CHAINS[ci], LEVELS[li], out, res, gain, res2 - res, rb[0], rb[1],
             rb[2]);
      char sig[32];
      snprintf(sig, sizeof sig, "tones%.0f", LEVELS[li]);
      csv("e1", CHAINS[ci], "base", sig, "out_db", out);
      csv("e1", CHAINS[ci], "base", sig, "res_db", res);
      csv("e1", CHAINS[ci], "base", sig, "gain_db", gain);
      csv("e1", CHAINS[ci], "base", sig, "lin_db", res2 - res);
    }
  }
  free(in);
  free(a);
  free(b);
  free(d);
}

static void e2(void) {
  static const char *const CHAINS[] = {"",         "s",        "o",
                                       "oooooooo", "sosososo", "ssss"};
  printf("\ne2  oversampling (4x): alias (a %.1f Hz sine at -12 dBFS), sb "
         "(%.1f + %.1f Hz,\n"
         "    each -18 dBFS), dB; cost: the chain's time against the audio's "
         "(%% of a core)\n\n",
         F_ALIAS, F_LOW, F_HIGH);
  printf("    %-10s %-7s %9s %8s %8s %8s %9s %8s\n", "chain", "mode", "alias",
         "<88", "mid", ">2k5", "sb", "cost %");
  float *sine = signal_new(), *two = signal_new(), *out = signal_new();
  tones(sine, F_ALIAS, pow(10.0, -12 / 20.0), 0.0, 0.0);
  tones(two, F_LOW, pow(10.0, -18 / 20.0), F_HIGH, pow(10.0, -18 / 20.0));
  for (size_t ci = 0; ci < sizeof CHAINS / sizeof *CHAINS; ci++) {
    for (int m = M_BASE; m <= M_ISLAND; m++) {
      if (!*CHAINS[ci] && m != M_BASE) {
        continue;
      }
      double s = render(CHAINS[ci], (MODE)m, 100, 0.0, sine, out);
      double *p = spectrum(out);
      double ab[3];
      double alias = off_bands(p, F_ALIAS, ab);
      free(p);
      s += render(CHAINS[ci], (MODE)m, 100, 0.0, two, out);
      p = spectrum(out);
      double sb = sidebands(p);
      free(p);
      double cost = 100.0 * s / (2.0 * FRAMES / RATE);
      char name[32];
      spec_name(name, sizeof name, CHAINS[ci]);
      printf("    %-10s %-7s %9.1f %8.1f %8.1f %8.1f %9.1f %8.2f\n", name,
             MODES[m], alias, ab[0], ab[1], ab[2], sb, cost);
      csv("e2", name, MODES[m], "sine", "alias_db", alias);
      csv("e2", name, MODES[m], "tones", "sb_db", sb);
      csv("e2", name, MODES[m], "both", "cost_pct", cost);
    }
  }
  free(sine);
  free(two);
  free(out);
}

static void e3(void) {
  static const float TIMES[] = {10, 25, 50, 100, 200, 400, 1000};
  printf("\ne3  the squash's time knob (%% of its attacks and releases), "
         "one o:\n"
         "    sb and alias, dB, at the rate and at 4x\n\n");
  printf("    %6s %10s %10s %10s %10s\n", "time %", "sb base", "sb 4x",
         "alias base", "alias 4x");
  float *sine = signal_new(), *two = signal_new(), *out = signal_new();
  tones(sine, F_ALIAS, pow(10.0, -12 / 20.0), 0.0, 0.0);
  tones(two, F_LOW, pow(10.0, -18 / 20.0), F_HIGH, pow(10.0, -18 / 20.0));
  for (size_t ti = 0; ti < sizeof TIMES / sizeof *TIMES; ti++) {
    double v[4];
    for (int m = 0; m < 2; m++) {
      MODE mode = m ? M_ISLAND : M_BASE;
      render("o", mode, TIMES[ti], 0.0, two, out);
      double *p = spectrum(out);
      v[m] = sidebands(p);
      free(p);
      render("o", mode, TIMES[ti], 0.0, sine, out);
      p = spectrum(out);
      v[2 + m] = off_harmonics(p, F_ALIAS);
      free(p);
    }
    printf("    %6.0f %10.1f %10.1f %10.1f %10.1f\n", TIMES[ti], v[0], v[1],
           v[2], v[3]);
    char sig[32];
    snprintf(sig, sizeof sig, "time%.0f", TIMES[ti]);
    csv("e3", "o", "base", sig, "sb_db", v[0]);
    csv("e3", "o", "island", sig, "sb_db", v[1]);
    csv("e3", "o", "base", sig, "alias_db", v[2]);
    csv("e3", "o", "island", sig, "alias_db", v[3]);
  }
  free(sine);
  free(two);
  free(out);
}

typedef struct {
  int depth;
  MODE mode;
} DEPTH;

static void e4(void) {
  static const double NOTES[] = {1046.502, 2093.005};
  static const char *const NOTE_NAMES[] = {"C6", "C7"};
  static const DEPTH DEPTHS[] = {{0, M_BASE}, {1, M_BASE}, {2, M_BASE},
                                 {4, M_BASE}, {8, M_BASE}, {8, M_ISLAND}};
  const size_t nd = sizeof DEPTHS / sizeof *DEPTHS;
  printf("\ne4  a saw (-6 dBFS) through 0-8 squashes (8i: at 4x), then (+s) "
         "a saturator\n    too: inh, dB\n\n");
  printf("    %-4s %-9s", "note", "osc");
  for (int sat = 0; sat < 2; sat++) {
    for (size_t di = 0; di < nd; di++) {
      char h[16];
      snprintf(h, sizeof h, "%d%s%s", DEPTHS[di].depth,
               DEPTHS[di].mode == M_ISLAND ? "i" : "", sat ? "+s" : "");
      printf(" %6s", h);
    }
  }
  printf("\n");
  float *in = signal_new(), *out = signal_new();
  for (size_t ni = 0; ni < 2; ni++) {
    for (int k = OSC_NAIVE; k <= OSC_ADDITIVE; k++) {
      double f0;
      saw(in, NOTES[ni], 0.5, (OSC_KIND)k, &f0);
      printf("    %-4s %-9s", NOTE_NAMES[ni], OSCS[k]);
      for (int sat = 0; sat < 2; sat++) {
        for (size_t di = 0; di < nd; di++) {
          char spec[MAXN + 1] = "";
          int d = DEPTHS[di].depth;
          memset(spec, 'o', (size_t)d);
          if (sat) {
            spec[d] = 's';
          }
          render(spec, DEPTHS[di].mode, 100, 0.0, in, out);
          double *p = spectrum(out);
          double inh = off_harmonics(p, f0);
          free(p);
          printf(" %6.1f", inh);
          char sig[32], name[32];
          snprintf(sig, sizeof sig, "%s-%s", NOTE_NAMES[ni], OSCS[k]);
          spec_name(name, sizeof name, spec);
          csv("e4", name, MODES[DEPTHS[di].mode], sig, "inh_db", inh);
        }
      }
      printf("\n");
    }
  }
  free(in);
  free(out);
}

static void e5(void) {
  static const float FLOORS[] = {MB_FLOOR_NONE, -80, -70, -60, -50, -40};
  printf("\ne5  the squash's floor (dB; -150: none), through 8 of them: e1's "
         "gain (-18 dBFS\n"
         "    tones), e2's alias of sosososo (base, 4x island), e4's inh "
         "(C6, PolyBLEP; additive)\n\n");
  printf("    %6s %8s %10s %10s %10s %10s\n", "floor", "gain dB", "alias base",
         "alias 4x", "inh blep", "inh add");
  const double eps = ldexp(1.0, -20);
  const double eps_db = 20.0 * log10(eps / sqrt(3.0));
  const double amp = pow(10.0, -18 / 20.0);
  float *two = signal_new(), *sine = signal_new(), *blep = signal_new(),
        *add = signal_new(), *a = signal_new(), *b = signal_new();
  tones(two, F_LOW, amp, F_HIGH, amp);
  tones(sine, F_ALIAS, pow(10.0, -12 / 20.0), 0.0, 0.0);
  double f0;
  saw(blep, 1046.502, 0.5, OSC_BLEP, &f0);
  saw(add, 1046.502, 0.5, OSC_ADDITIVE, &f0);
  for (size_t fi = 0; fi < sizeof FLOORS / sizeof *FLOORS; fi++) {
    g_floor = FLOORS[fi];
    double v[5];
    render("oooooooo", M_BASE, 100, 0.0, two, a);
    render("oooooooo", M_BASE, 100, eps, two, b);
    v[0] = residual_db(a, b) - rms_db(a) - eps_db;
    for (int m = 0; m < 2; m++) {
      render("sosososo", m ? M_ISLAND : M_BASE, 100, 0.0, sine, a);
      double *p = spectrum(a);
      v[1 + m] = off_harmonics(p, F_ALIAS);
      free(p);
    }
    const float *saws[] = {blep, add};
    for (int k = 0; k < 2; k++) {
      render("oooooooo", M_BASE, 100, 0.0, saws[k], a);
      double *p = spectrum(a);
      v[3 + k] = off_harmonics(p, f0);
      free(p);
    }
    printf("    %6.0f %8.1f %10.1f %10.1f %10.1f %10.1f\n", FLOORS[fi], v[0],
           v[1], v[2], v[3], v[4]);
    char sig[32];
    snprintf(sig, sizeof sig, "floor%.0f", FLOORS[fi]);
    csv("e5", "oooooooo", "base", sig, "gain_db", v[0]);
    csv("e5", "sosososo", "base", sig, "alias_db", v[1]);
    csv("e5", "sosososo", "island", sig, "alias_db", v[2]);
    csv("e5", "oooooooo", "base", sig, "inh_blep_db", v[3]);
    csv("e5", "oooooooo", "base", sig, "inh_add_db", v[4]);
  }
  g_floor = -80.0f;
  free(two);
  free(sine);
  free(blep);
  free(add);
  free(a);
  free(b);
}

int main(int argc, char **argv) {
#if defined(__SSE__)
  _mm_setcsr(_mm_getcsr() | 0x8040); /* FTZ, DAZ: as the engine's threads */
#endif
  int want[5] = {0}, any = 0;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--csv") && i + 1 < argc) {
      g_csv = fopen(argv[++i], "w");
      if (!g_csv) {
        perror(argv[i]);
        return 1;
      }
      fprintf(g_csv, "exp,chain,mode,signal,metric,value\n");
    } else if (argv[i][0] == 'e' && argv[i][1] >= '1' && argv[i][1] <= '5' &&
               !argv[i][2]) {
      want[argv[i][1] - '1'] = any = 1;
    } else {
      fprintf(stderr, "usage: dirt [e1|e2|e3|e4|e5]... [--csv FILE]\n");
      return 2;
    }
  }
  void (*const RUN[5])(void) = {e1, e2, e3, e4, e5};
  for (int i = 0; i < 5; i++) {
    if (!any || want[i]) {
      RUN[i]();
      fflush(stdout);
    }
  }
  if (g_csv) {
    fclose(g_csv);
  }
  return 0;
}
