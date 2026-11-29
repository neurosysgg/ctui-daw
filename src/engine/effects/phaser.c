#include "phaser.h"

#include "fx/dyn.h"
#include "fx/hilbert.h"
#include "fx/line.h"
#include "synth/osc.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define LIST DAW_SCALE_LIST
#define TOGGLE DAW_SCALE_TOGGLE

enum { G_MAIN, G_PHASER, G_FLANGER, G_LFO };
static const char *const GROUPS[] = {"Main", "Phaser", "Flanger", "LFO"};
static const char *const MODES[] = {"phaser", "flanger"};
static const char *const STAGE_KINDS[] = {"first order", "second order"};
static const char *const SHAPES[] = {"sine", "triangle"};
static const char *const SCROLL_MODES[] = {"crossfade", "shift"};

static const DAW_PARAM_INFO INFO[PH_PARAMS] = {
    {1, "mode", "", 0, 1, 0, LIST, MODES, A, G_MAIN, NULL},
    {2, "notches", "", 1, DAW_PHASER_NOTCHES, 4, LIN, NULL, A, G_PHASER, NULL},
    {3, "freq", "Hz", 20, 18000, 800, LOG, NULL, A, G_PHASER, NULL},
    {4, "amount", "%", 0, 100, 50, LIN, NULL, A, G_PHASER, NULL},
    {5, "time", "ms", 0.1f, 20, 2, LOG, NULL, A, G_FLANGER, NULL},
    {6, "depth", "ms", 0, 10, 2, LIN, NULL, A, G_FLANGER, NULL},
    {7, "rate", "Hz", 0.01f, 20, 0.5f, LOG, NULL, A, G_LFO, NULL},
    {8, "phase", "deg", 0, 180, 0, LIN, NULL, A, G_LFO, NULL},
    {9, "feedback", "%", -95, 95, 0, LIN, NULL, A, G_MAIN, "fb"},
    {10, "barberpole", "", 0, 1, 0, TOGGLE, NULL, A, G_FLANGER, "barber"},
    {11, "scroll", "Hz", -2, 2, 0.5f, LIN, NULL, A, G_FLANGER, NULL},
    {12, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, G_MAIN, "mix"},
    {13, "stages", "", 0, 1, 0, LIST, STAGE_KINDS, A, G_PHASER, NULL},
    {14, "shape", "", 0, 1, 0, LIST, SHAPES, A, G_LFO, NULL},
    {15, "scroll mode", "", 0, 1, 0, LIST, SCROLL_MODES, A, G_FLANGER, NULL},
};

/* the longest delay the flanger reads: its time's top and its depth's,
 * frames to spare for the interpolation (every read at least 2 frames
 * back: its four points before the push) */
#define PH_MAX_MS 30
#define PH_RUN 32
#define PH_STAGES (2 * DAW_PHASER_NOTCHES)

typedef struct {
  uint32_t rate;
  int live, mode, notches, barber, second, triangle, shift;
  uint32_t phase, inc;                /* the LFO, a turn in 2^32 */
  uint32_t scroll;                    /* the barberpole's, a turn in 2^32 */
  int32_t scroll_inc;                 /* its pace, either way */
  float offset;                       /* the right side's lead, turns */
  UDSP_SMOOTH freq, amount;           /* Hz, octaves either way */
  UDSP_SMOOTH time, depth;            /* frames */
  UDSP_SMOOTH fb, mix;                /* fractions */
  float ap[2][PH_STAGES][2];          /* each stage's last in and out */
  float bq[2][DAW_PHASER_NOTCHES][2]; /* second order: the SVF's two */
  UDSP_HILBERT hb[2][2];              /* the shift's: [side][input, copy] */
  uint32_t rot;                       /* its turn, a turn in 2^32 */
  int32_t rot_inc;                    /* half the scroll's pace */
  float last[2]; /* the swept copy's last frame, fed back */
  UDSP_LINE line[2];
  float mem[]; /* the lines' */
} PH;

static uint32_t ph_line(uint32_t rate) {
  return udsp_line_size(PH_MAX_MS * rate / 1000 + 4);
}

static size_t ph_size(const DAW_SETUP *s) {
  return sizeof(PH) + 2 * (size_t)ph_line(s->rate) * sizeof(float);
}

static void ph_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  PH *p = st;
  const uint32_t n = ph_line(s->rate), f = daw_fx_smooth_frames(s->rate);
  p->rate = s->rate;
  udsp_line_init(&p->line[0], p->mem, n);
  udsp_line_init(&p->line[1], p->mem + n, n);
  udsp_smooth_init(&p->freq, 800.0f, f);
  udsp_smooth_init(&p->amount, 0.5f * DAW_PHASER_OCTAVES, f);
  udsp_smooth_init(&p->time, 2.0f * (float)s->rate / 1000.0f, f);
  udsp_smooth_init(&p->depth, 2.0f * (float)s->rate / 1000.0f, f);
  udsp_smooth_init(&p->fb, 0.0f, f);
  udsp_smooth_init(&p->mix, 1.0f, f);
  p->notches = 4;
  p->inc = udsp_osc_inc_hz(0.5, s->rate);
  p->scroll_inc = (int32_t)udsp_osc_inc_hz(0.5, s->rate);
}

static void ph_set(void *st, uint32_t i, float x) {
  PH *p = st;
  const float ms = (float)p->rate / 1000.0f;
  switch (i) {
  case PH_MODE:
    p->mode = x >= 0.5f;
    break;
  case PH_NOTCHES:
    p->notches = (int)(x + 0.5f);
    p->notches = p->notches < 1                    ? 1
                 : p->notches > DAW_PHASER_NOTCHES ? DAW_PHASER_NOTCHES
                                                   : p->notches;
    break;
  case PH_FREQ:
    daw_fx_glide(&p->freq, x, p->live);
    break;
  case PH_AMOUNT:
    daw_fx_glide(&p->amount, x * 0.01f * DAW_PHASER_OCTAVES, p->live);
    break;
  case PH_TIME:
    daw_fx_glide(&p->time, x * ms, p->live);
    break;
  case PH_DEPTH:
    daw_fx_glide(&p->depth, x * ms, p->live);
    break;
  case PH_RATE:
    p->inc = udsp_osc_inc_hz(x, p->rate);
    break;
  case PH_PHASE:
    p->offset = x / 360.0f;
    break;
  case PH_FEEDBACK:
    daw_fx_glide(&p->fb, x * 0.01f, p->live);
    break;
  case PH_BARBERPOLE:
    p->barber = x >= 0.5f;
    break;
  case PH_STAGE_KIND:
    p->second = x >= 0.5f;
    break;
  case PH_SHAPE:
    p->triangle = x >= 0.5f;
    break;
  case PH_SCROLL_MODE:
    p->shift = x >= 0.5f;
    break;
  case PH_SCROLL: {
    const uint32_t m = udsp_osc_inc_hz(x < 0 ? -x : x, p->rate);
    p->scroll_inc = x < 0 ? -(int32_t)m : (int32_t)m;
    const uint32_t h = udsp_osc_inc_hz(0.5f * (x < 0 ? -x : x), p->rate);
    p->rot_inc = x < 0 ? -(int32_t)h : (int32_t)h;
    break;
  }
  default:
    daw_fx_glide(&p->mix, x * 0.01f, p->live);
    break;
  }
}

/* turns in [0, 1): the fraction */
static float frac(float t) { return t - (float)(int)t; }

/* the LFO's turns for n frames, the right side's offset, into t[2] */
static void lfo(PH *p, float t[2][PH_RUN], uint32_t n) {
  for (uint32_t i = 0; i < n; i++) {
    const float u = (float)(p->phase + i * p->inc) * (1.0f / 4294967296.0f);
    t[0][i] = u;
    t[1][i] = frac(u + p->offset);
  }
  p->phase += n * p->inc;
  if (p->triangle) {
    /* from its bottom at turn 0, its top half a turn on */
    for (int ch = 0; ch < 2; ch++) {
      for (uint32_t i = 0; i < n; i++) {
        const float u = frac(t[ch][i]);
        t[ch][i] = u < 0.5f ? 4.0f * u - 1.0f : 3.0f - 4.0f * u;
      }
    }
    return;
  }
  udsp_osc_sines(t[0], t[0], n);
  udsp_osc_sines(t[1], t[1], n);
}

/* a first-order allpass' coefficient at hz: (tan w - 1) / (tan w + 1), w
 * = pi hz / rate -- tan as a sine over a cosine, both c-µdsp's */
static void coefs(const PH *p, const float *hz, float *a, uint32_t n) {
  /* zeroed: the sines read all of a run, cppcheck can't see n's bound */
  float s[PH_RUN] = {0}, c[PH_RUN] = {0};
  const float nyq = 0.49f * (float)p->rate;
  for (uint32_t i = 0; i < n; i++) {
    const float f = hz[i] < 10.0f ? 10.0f : hz[i] > nyq ? nyq : hz[i];
    s[i] = f / (2.0f * (float)p->rate);
    c[i] = s[i] + 0.25f;
  }
  udsp_osc_sines(s, s, n);
  udsp_osc_sines(c, c, n);
  for (uint32_t i = 0; i < n; i++) {
    a[i] = (s[i] - c[i]) / (s[i] + c[i]);
  }
}

/* second order: Simper's state-variable allpass at Q 1 / sqrt 2 (its
 * states keep their precision at 20 Hz, a direct form's poles don't):
 * g = tan(pi hz / rate), as a sine over a cosine, both c-µdsp's; a1 = 1 /
 * (1 + g (g + k)), k = sqrt 2 */
static void coefs2(const PH *p, const float *hz, float *g, float *a1,
                   uint32_t n) {
  float s[PH_RUN] = {0}, c[PH_RUN] = {0};
  const float nyq = 0.49f * (float)p->rate;
  for (uint32_t i = 0; i < n; i++) {
    /* Kilohearts' sweep stops at 20 Hz */
    const float f = hz[i] < 20.0f ? 20.0f : hz[i] > nyq ? nyq : hz[i];
    s[i] = f / (2.0f * (float)p->rate);
    c[i] = s[i] + 0.25f;
  }
  udsp_osc_sines(s, s, n);
  udsp_osc_sines(c, c, n);
  for (uint32_t i = 0; i < n; i++) {
    g[i] = s[i] / c[i];
    a1[i] = 1.0f / (1.0f + g[i] * (g[i] + 1.41421356f));
  }
}

/* the second-order chain: a notch a stage */
static void phaser2_run(PH *p, float *io, uint32_t n, const float *fb,
                        const float *mix, float hz[2][PH_RUN]) {
  float g[2][PH_RUN], a1[2][PH_RUN];
  coefs2(p, hz[0], g[0], a1[0], n);
  coefs2(p, hz[1], g[1], a1[1], n);
  for (uint32_t i = 0; i < n; i++) {
    for (int ch = 0; ch < 2; ch++) {
      const float x = io[2 * i + ch], gg = g[ch][i], k1 = a1[ch][i];
      const float k2 = gg * k1, k3 = gg * k2;
      float y = x + fb[i] * p->last[ch];
      for (int s = 0; s < p->notches; s++) {
        float *z = p->bq[ch][s];
        const float v3 = y - z[1], v1 = k1 * z[0] + k2 * v3;
        const float v2 = z[1] + k2 * z[0] + k3 * v3;
        z[0] = 2.0f * v1 - z[0];
        z[1] = 2.0f * v2 - z[1];
        y -= 2.82842712f * v1;
      }
      p->last[ch] = y;
      const float e = 0.5f * (x + y);
      io[2 * i + ch] = x * (1.0f - mix[i]) + e * mix[i];
    }
  }
}

static void phaser_run(PH *p, float *io, uint32_t n, const float *fb,
                       const float *mix) {
  float t[2][PH_RUN], f[PH_RUN], amt[PH_RUN], a[2][PH_RUN];
  lfo(p, t, n);
  udsp_smooth_render(&p->freq, f, n);
  udsp_smooth_render(&p->amount, amt, n);
  float hz[2][PH_RUN] = {{0}};
  for (int ch = 0; ch < 2; ch++) {
    for (uint32_t i = 0; i < n; i++) {
      hz[ch][i] = f[i] * udsp_exp2f(amt[i] * t[ch][i]);
    }
  }
  if (p->second) {
    phaser2_run(p, io, n, fb, mix, hz);
    return;
  }
  coefs(p, hz[0], a[0], n);
  coefs(p, hz[1], a[1], n);
  const int stages = 2 * p->notches;
  for (uint32_t i = 0; i < n; i++) {
    for (int ch = 0; ch < 2; ch++) {
      const float x = io[2 * i + ch], k = a[ch][i];
      float y = x + fb[i] * p->last[ch];
      for (int s = 0; s < stages; s++) {
        float *z = p->ap[ch][s];
        const float out = k * (y - z[1]) + z[0];
        z[0] = y;
        z[1] = out;
        y = out;
      }
      p->last[ch] = y;
      const float e = 0.5f * (x + y);
      io[2 * i + ch] = x * (1.0f - mix[i]) + e * mix[i];
    }
  }
}

/* the barberpole as Kilohearts' (PH_SCROLL_MODE shift): the input up,
 * its copy down, from half a turn; each side a quarter of phase (in
 * turns) round the middle */
static void shift_run(PH *p, float *io, uint32_t n, const float *fb,
                      const float *mix, float d[2][PH_RUN]) {
  /* zeroed: the sines read all of a run, cppcheck can't see n's bound */
  float c[2][2][PH_RUN] = {{{0}}}, sn[2][2][PH_RUN] = {{{0}}};
  float gi[PH_RUN] = {0}, gc[PH_RUN] = {0};
  /* offset is phase in turns (Kilohearts' spread / 2): a quarter of it a
   * side */
  const float o = p->offset * 0.25f;
  for (uint32_t i = 0; i < n; i++) {
    const float u = (float)(p->rot + (uint32_t)((int32_t)i * p->rot_inc)) *
                    (1.0f / 4294967296.0f);
    for (int ch = 0; ch < 2; ch++) {
      const float side = ch ? o : -o;
      for (int k = 0; k < 2; k++) {
        const float sg = k ? -1.0f : 1.0f;
        sn[ch][k][i] = frac(sg * (u + 0.5f + side) + 2.0f);
        c[ch][k][i] = frac(sn[ch][k][i] + 0.25f);
      }
    }
    gc[i] = mix[i] * 0.125f;
    gi[i] = gc[i] + 0.25f;
  }
  p->rot += (uint32_t)((int32_t)n * p->rot_inc);
  for (int ch = 0; ch < 2; ch++) {
    for (int k = 0; k < 2; k++) {
      udsp_osc_sines(c[ch][k], c[ch][k], n);
      udsp_osc_sines(sn[ch][k], sn[ch][k], n);
    }
  }
  udsp_osc_sines(gi, gi, n);
  udsp_osc_sines(gc, gc, n);
  for (uint32_t i = 0; i < n; i++) {
    for (int ch = 0; ch < 2; ch++) {
      const float x = io[2 * i + ch];
      const float xd = udsp_line_read(&p->line[ch], d[ch][i]);
      udsp_line_push(&p->line[ch], x + fb[i] * p->last[ch]);
      float re, im, y;
      udsp_hilbert_step(&p->hb[ch][0], x, &re, &im);
      y = gi[i] * (re * c[ch][0][i] + im * sn[ch][0][i]);
      udsp_hilbert_step(&p->hb[ch][1], xd, &re, &im);
      y += gc[i] * (re * c[ch][1][i] + im * sn[ch][1][i]);
      p->last[ch] = y;
      io[2 * i + ch] = y;
    }
  }
}

static void flanger_run(PH *p, float *io, uint32_t n, const float *fb,
                        const float *mix) {
  float t[2][PH_RUN], base[PH_RUN], depth[PH_RUN];
  udsp_smooth_render(&p->time, base, n);
  udsp_smooth_render(&p->depth, depth, n);
  /* the taps' delays and fades, [tap][side] */
  float d[2][2][PH_RUN], w[2][2][PH_RUN];
  if (p->barber && p->shift) {
    /* the time a frame short, swept by the LFO as the flanger is */
    lfo(p, t, n);
    float ds[2][PH_RUN];
    for (int ch = 0; ch < 2; ch++) {
      for (uint32_t i = 0; i < n; i++) {
        const float x = base[i] - 1.0f + depth[i] * 0.5f * (1.0f + t[ch][i]);
        ds[ch][i] = x < 2.0f ? 2.0f : x;
      }
    }
    shift_run(p, io, n, fb, mix, ds);
    return;
  }
  if (p->barber) {
    for (uint32_t i = 0; i < n; i++) {
      const float u =
          (float)(p->scroll + (uint32_t)((int32_t)i * p->scroll_inc)) *
          (1.0f / 4294967296.0f);
      const float top = base[i] + depth[i];
      for (int k = 0; k < 2; k++) {
        for (int ch = 0; ch < 2; ch++) {
          const float ph = frac(u + 0.5f * (float)k + (ch ? p->offset : 0.0f));
          d[k][ch][i] = top * ph < 2.0f ? 2.0f : top * ph;
          /* sin^2 of half a turn over the tap's sweep: 0 where it wraps */
          w[k][ch][i] = 0.5f * ph;
        }
      }
    }
    p->scroll += (uint32_t)((int32_t)n * p->scroll_inc);
    for (int k = 0; k < 2; k++) {
      for (int ch = 0; ch < 2; ch++) {
        udsp_osc_sines(w[k][ch], w[k][ch], n);
        for (uint32_t i = 0; i < n; i++) {
          w[k][ch][i] *= w[k][ch][i];
        }
      }
    }
  } else {
    lfo(p, t, n);
    for (int ch = 0; ch < 2; ch++) {
      for (uint32_t i = 0; i < n; i++) {
        const float x = base[i] + depth[i] * 0.5f * (1.0f + t[ch][i]);
        d[0][ch][i] = x < 2.0f ? 2.0f : x;
      }
    }
  }
  const int taps = p->barber ? 2 : 1;
  for (uint32_t i = 0; i < n; i++) {
    for (int ch = 0; ch < 2; ch++) {
      float y = 0.0f;
      for (int k = 0; k < taps; k++) {
        const float r = udsp_line_read(&p->line[ch], d[k][ch][i]);
        y += p->barber ? w[k][ch][i] * r : r;
      }
      const float x = io[2 * i + ch];
      udsp_line_push(&p->line[ch], x + fb[i] * y);
      const float e = 0.5f * (x + y);
      io[2 * i + ch] = x * (1.0f - mix[i]) + e * mix[i];
    }
  }
}

static void ph_render(void *st, float *io, uint32_t frames) {
  PH *p = st;
  while (frames) {
    const uint32_t n = frames < PH_RUN ? frames : PH_RUN;
    float fb[PH_RUN], mix[PH_RUN];
    udsp_smooth_render(&p->fb, fb, n);
    udsp_smooth_render(&p->mix, mix, n);
    if (p->mode) {
      flanger_run(p, io, n, fb, mix);
    } else {
      phaser_run(p, io, n, fb, mix);
    }
    io += 2 * n;
    frames -= n;
  }
}

static const DAW_SPLIT SPLIT = {ph_set, NULL, ph_render, NULL};

static void ph_process(void *st, const DAW_PROCESS *p) {
  ((PH *)st)->live = 1;
  daw_process_split(st, p, &SPLIT);
}

/* what rings on: the flanger's repeats to -60 dB (its longest delay a
 * repeat), the phaser's feedback through its allpasses a tenth of a
 * second a turn of it */
static uint32_t ph_tail(const void *st) {
  const PH *p = st;
  float fb = p->fb.target < 0 ? -p->fb.target : p->fb.target;
  const float d =
      p->mode ? 2.0f + p->time.target + p->depth.target : 0.1f * (float)p->rate;
  if (fb < 0.001f) {
    return (uint32_t)d;
  }
  fb = fb > 0.95f ? 0.95f : fb;
  /* -60 dB: 3 / -log10(fb) repeats, log10 as log2 over its 3.32 */
  return (uint32_t)((3.0f * 3.321928f / -udsp_log2f(fb) + 1.0f) * d);
}

const DAW_DEVICE_TYPE daw_phaser_type = {
    .id = "daw.phaser",
    .name = "Phaser-Flanger",
    .role = DAW_ROLE_EFFECT,
    .n_params = PH_PARAMS,
    .params = INFO,
    .size = ph_size,
    .init = ph_init,
    .set_param = ph_set,
    .process = ph_process,
    .tail = ph_tail,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
};
