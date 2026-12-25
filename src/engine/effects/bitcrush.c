#include "bitcrush.h"

#include <math.h>
#include <string.h>

#include "fx/os.h"
#include "synth/pitch.h"
#include "synth/smooth.h"

#include "fx.h"

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG

/* the hold's rate: the plugin's 44.1 kHz / 256 .. 44.1 kHz */
#define BC_RATE_MIN 172.265625f
#define BC_RATE_MAX 44100.0f

static const DAW_PARAM_INFO BC_INFO[BC_PARAMS] = {
    {1, "rate", "Hz", BC_RATE_MIN, BC_RATE_MAX, 6000, LOG, NULL, A, 0, NULL},
    {2, "bits", "", 1, 16, 16, LIN, NULL, A, 0, NULL},
    {3, "adc quality", "%", 0, 100, 100, LIN, NULL, A, 0, "adc"},
    {4, "dac quality", "%", 0, 100, 0, LIN, NULL, A, 0, "dac"},
    {5, "dither", "%", 0, 100, 0, LIN, NULL, A, 0, NULL},
    {6, "quantize", "%", 0, 100, 100, LIN, NULL, A, 0, "quant"},
    {7, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, 0, "mix"},
};

/* The filters: analog prototypes in units of their rate r (s / r), four
 * zero pairs on the axis and four pole pairs, unity at DC. The ADC's (and
 * the DAC's) fitted through the matched sections to the plugin's ADC at
 * r = 6 kHz (its transition within 0.2 dB, its stopband under -44 dB to
 * 3.2 r);
 * the 44.1 kHz one fitted through the matched sections at 4x to the
 * plugin's output filter (within 0.05 dB over 7.8-23.7 kHz). */
#define BC_SECTIONS 4
typedef struct {
  double zero[BC_SECTIONS], pole[BC_SECTIONS][2];
} PROTO;
static const PROTO ADC_PROTO = {
    {3.1702205411, 3.4842581750, 4.3770204753, 9.9941607839},
    {{-1.8599855809, 1.1094313032},
     {-0.8946903446, 2.3410058146},
     {-0.2170760729, 2.6709228962},
     {-0.4376307943, 3.0995860667}}};
static const PROTO OUT_PROTO = {
    {3.1701647769, 3.4881507050, 4.8997630282, 8.7117407656},
    {{-2.2937149080, 0.5069839724},
     {-0.8647043723, 2.3216191325},
     {-0.2061360153, 2.7015860131},
     {-0.5250275931, 3.0027500878}}};

typedef struct {
  double b0, b1, b2, a1, a2;
} BQ;

/* both channels side by side: each lane the arithmetic a channel had on
 * its own (the same bits); aligned as a double, wherever a state lands */
typedef double V2 __attribute__((vector_size(16), aligned(8)));

typedef struct {
  BQ q[BC_SECTIONS];
  V2 s[BC_SECTIONS][2]; /* a section's two states, the channels' lanes */
} FILT;

/* the hold's steps band-limited (a BLEP): a step's residual -- a Blackman
 * windowed sinc's integral (its cutoff BC_BLEP_FC of the 4x rate) less
 * the step itself -- over BC_BLEP samples either side, BC_PHASES a sample
 * apart, read between; the hold's output BC_BLEP samples late so a step
 * reaches back. Its images past the 4x rate (a 16.5 kHz hold's at 181.5
 * kHz) would fold to the audio band. */
#define BC_BLEP 8
#define BC_PHASES 64
#define BC_BLEP_FC 0.3
#define BC_TABLE (2 * BC_BLEP * BC_PHASES + 1)

typedef struct {
  int live;
  double fs;                                /* the oversampled rate */
  double blep[BC_TABLE];                    /* the residual from -BC_BLEP */
  V2 naive[2 * BC_BLEP], corr[2 * BC_BLEP]; /* the hold, late */
  unsigned rpos;
  float p[BC_PARAMS];
  UDSP_SMOOTH mix;
  UDSP_OS ov;
  FILT in44, out44, adc, dac; /* the 44.1 kHz filter before and after */
  double ph;
  V2 held, last;
  uint32_t seed;
  float dry[DAW_BC_DRY][2];
  unsigned dpos;
  float hi[8 * DAW_MAX_BLOCK], wet[2 * DAW_MAX_BLOCK];
} BC;

/* a prototype at rate r, as sections at fs: matched -- every pole and
 * zero at e^(s / fs), none moved in frequency (a bilinear transform's
 * warping put the notch 1 % low), each section unity at DC */
static void design(FILT *filt, const PROTO *proto, double r, double fs) {
  for (int i = 0; i < BC_SECTIONS; i++) {
    const double wz = proto->zero[i] * r / fs;
    const double rp = exp(proto->pole[i][0] * r / fs);
    const double wp = proto->pole[i][1] * r / fs;
    const double b1 = -2 * cos(wz);
    const double a1 = -2 * rp * cos(wp);
    const double a2 = rp * rp;
    const double gain = (1 + a1 + a2) / (2 + b1);

    filt->q[i] = (BQ){gain, gain * b1, gain, a1, a2};
  }
}

static V2 filt(FILT *filt, V2 x) {
  for (int i = 0; i < BC_SECTIONS; i++) {
    const BQ *q = &filt->q[i];
    V2 *v2 = filt->s[i];
    const V2 y = q->b0 * x + v2[0];

    v2[0] = q->b1 * x - q->a1 * y + v2[1];
    v2[1] = q->b2 * x - q->a2 * y;
    x = y;
  }

  return x;
}

static void blep_table(double *table) {
  const double pi = 3.141592653589793;
  const double dt = 1.0 / BC_PHASES;
  double sum = 0;
  double prev = 0;

  table[0] = 0;
  for (int k = 1; k < BC_TABLE; k++) {
    const double a = -BC_BLEP + k * dt;
    const double x = 2 * BC_BLEP_FC * a;
    const double w =
        0.42 + 0.5 * cos(pi * a / BC_BLEP) + 0.08 * cos(2 * pi * a / BC_BLEP);
    const double h =
        2 * BC_BLEP_FC * w * (fabs(x) < 1e-12 ? 1 : sin(pi * x) / (pi * x));

    sum += 0.5 * (h + prev) * dt;
    prev = h;
    table[k] = sum;
  }

  for (int k = 0; k < BC_TABLE; k++) {
    table[k] = table[k] / sum - (k >= BC_BLEP * BC_PHASES);
  }
}

/* the residual at a (-BC_BLEP .. BC_BLEP) */
static double blep(const BC *crusher, double amount) {
  const double pos = (amount + BC_BLEP) * BC_PHASES;
  const int i = (int)pos;
  return i >= BC_TABLE - 1
             ? crusher->blep[BC_TABLE - 1]
             : crusher->blep[i] +
                   (crusher->blep[i + 1] - crusher->blep[i]) * (pos - i);
}

static size_t bc_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(BC);
}

static void bc_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  BC *crusher = state;

  crusher->fs = 4.0 * setup->rate;
  udsp_smooth_init(&crusher->mix, 1.0f, daw_fx_smooth_frames(setup->rate));
  udsp_os_reset(&crusher->ov);
  design(&crusher->in44, &OUT_PROTO, 44100.0, crusher->fs);
  design(&crusher->out44, &OUT_PROTO, 44100.0, crusher->fs);
  crusher->seed = 0x9e3779b9u;
  blep_table(crusher->blep);
}

static void bc_set(void *state, uint32_t i, float x) {
  BC *crusher = state;
  crusher->p[i] = x;

  if (i == BC_RATE) {
    const double r = fmin(fmax(x, BC_RATE_MIN), BC_RATE_MAX);
    design(&crusher->adc, &ADC_PROTO, r, crusher->fs);
    design(&crusher->dac, &ADC_PROTO, r, crusher->fs);
  }

  else if (i == BC_MIX) {
    daw_fx_glide(&crusher->mix, x * 0.01f, crusher->live);
  }
}

/* uniform in [-0.5, 0.5) */
static double noise(BC *crusher) {
  uint32_t seed = crusher->seed;
  seed ^= seed << 13;
  seed ^= seed >> 17;
  seed ^= seed << 5;
  crusher->seed = seed;

  return seed * (1.0 / 4294967296.0) - 0.5;
}

/* a channel's held value at an edge: dithered, rounded to step, q of it */
static double quantize(BC *crusher, double value, double q, double d,
                       double step) {
  const double dn = d > 0 ? noise(crusher) * d * step : 0;
  return value + q * (floor((value + dn) / step + 0.5) * step - value);
}

/* a block's wet at 4x, frames at most DAW_MAX_BLOCK */
static void wet(BC *crusher, const float *in, uint32_t frames) {
  const double r = fmin(fmax(crusher->p[BC_RATE], BC_RATE_MIN), BC_RATE_MAX);
  const double inc = r / crusher->fs;
  const double step = udsp_exp2(-(fmin(fmax(crusher->p[BC_BITS], 1), 16) - 1));
  const double q = crusher->p[BC_QUANTIZE] * 0.01;
  const double d = crusher->p[BC_DITHER] * 0.01;
  const int adc = crusher->p[BC_ADC] >= 50;
  const int dac = crusher->p[BC_DAC] >= 50;

  udsp_os_up(&crusher->ov, in, crusher->hi, frames, 4);
  for (uint32_t i = 0; i < 4 * frames; i++) {
    crusher->ph += inc;
    const int edge = crusher->ph >= 1.0;
    double frac = 0;
    double w[2 * BC_BLEP];

    if (edge) {
      crusher->ph -= 1.0;
      frac = crusher->ph / inc; /* the edge, that much of a sample ago */

      for (int j = 0; j < 2 * BC_BLEP; j++) {
        w[j] = blep(crusher, j - BC_BLEP + frac);
      }
    }

    const unsigned now = crusher->rpos;
    const unsigned out = (now + BC_BLEP) % (2 * BC_BLEP);
    V2 v2 =
        filt(&crusher->in44, (V2){crusher->hi[2 * i], crusher->hi[2 * i + 1]});

    if (adc) {
      v2 = filt(&crusher->adc, v2);
    }

    if (edge) {
      const V2 other_v2 = v2 + (crusher->last - v2) * frac;
      /* the left's noise drawn first, as a channel at a time had it */
      const double h0 = quantize(crusher, other_v2[0], q, d, step);
      const double h1 = quantize(crusher, other_v2[1], q, d, step);
      const V2 held = {h0, h1};
      const V2 jump = held - crusher->held;

      for (int j = 0; j < 2 * BC_BLEP; j++) {
        crusher->corr[(now + 2 * BC_BLEP - BC_BLEP + j) % (2 * BC_BLEP)] +=
            jump * w[j];
      }

      crusher->held = held;
    }

    crusher->naive[now] = crusher->held;
    crusher->last = v2;
    /* the sample BC_BLEP back, its steps complete */
    V2 y = crusher->naive[out] + crusher->corr[out];

    crusher->corr[out] = (V2){0, 0};
    if (dac) {
      y = filt(&crusher->dac, y);
    }

    y = filt(&crusher->out44, y);
    crusher->hi[2 * i] = (float)y[0];
    crusher->hi[2 * i + 1] = (float)y[1];
    crusher->rpos = (now + 1) % (2 * BC_BLEP);
  }

  udsp_os_down(&crusher->ov, crusher->hi, crusher->wet, frames, 4);
}

static void bc_render(void *state, float *io, uint32_t frames) {
  BC *crusher = state;
  for (uint32_t k = 0; k < frames; k += DAW_MAX_BLOCK) {
    const uint32_t part =
        frames - k < DAW_MAX_BLOCK ? frames - k : DAW_MAX_BLOCK;
    float *x = io + 2 * (size_t)k;

    wet(crusher, x, part);
    for (uint32_t i = 0; i < part; i++) {
      const float mix = udsp_smooth_next(&crusher->mix);
      const unsigned n_dry = DAW_BC_DRY - (crusher->p[BC_ADC] < 50);
      const unsigned at = (crusher->dpos + DAW_BC_DRY - n_dry) % DAW_BC_DRY;

      for (int c = 0; c < 2; c++) {
        const float dry = crusher->dry[at][c];
        crusher->dry[crusher->dpos][c] = x[2 * i + c];
        x[2 * i + c] = dry * (1.0f - mix) + crusher->wet[2 * i + c] * mix;
      }

      crusher->dpos = (crusher->dpos + 1) % DAW_BC_DRY;
    }
  }
}

static const DAW_SPLIT BC_SPLIT = {bc_set, NULL, bc_render, NULL};

static void bc_process(void *state, const DAW_PROCESS *proc) {
  ((BC *)state)->live = 1;
  daw_process_split(state, proc, &BC_SPLIT);
}

/* the plugin's 3 and the dry's delay */
static uint32_t bc_latency(const void *state) {
  return 3 + DAW_BC_DRY - (((const BC *)state)->p[BC_ADC] < 50);
}

const DAW_DEVICE_TYPE daw_bitcrush_type = {
    .id = "daw.bitcrush",
    .name = "Bitcrush",
    .role = DAW_ROLE_EFFECT,
    .n_params = BC_PARAMS,
    .params = BC_INFO,
    .size = bc_size,
    .init = bc_init,
    .set_param = bc_set,
    .process = bc_process,
    .latency = bc_latency,
};
