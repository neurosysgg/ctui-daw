#include "shifter.h"

#include "synth/osc.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LIST DAW_SCALE_LIST
#define TOGGLE DAW_SCALE_TOGGLE

static const char *const GROUPS[] = {"Shift"};
static const char *const MODES[] = {"shift", "ring"};

static const DAW_PARAM_INFO INFO[SH_PARAMS] = {
    {1, "mode", "", 0, 1, 0, LIST, MODES, A, 0, NULL},
    {2, "shift", "Hz", -DAW_SHIFTER_MAX_HZ, DAW_SHIFTER_MAX_HZ, 0, LIN, NULL, A,
     0, NULL},
    {3, "wide", "", 0, 1, 0, TOGGLE, NULL, A, 0, NULL},
    {4, "dry/wet", "%", 0, 100, 100, LIN, NULL, A, 0, "mix"},
};

/* Niemitalo's coefficients, squared: each section y = a^2 (x + y[-2]) -
 * x[-2]; the first chain's output a frame late (then the second leads it
 * by 90 degrees) */
static const float CHAIN[2][4] = {
    {0.6923878f * 0.6923878f, 0.9360654322959f * 0.9360654322959f,
     0.9882295226860f * 0.9882295226860f, 0.9987488452737f * 0.9987488452737f},
    {0.4021921162426f * 0.4021921162426f, 0.8561710882420f * 0.8561710882420f,
     0.9722909545651f * 0.9722909545651f, 0.9952884791278f * 0.9952884791278f}};

#define SH_RUN 32

typedef struct {
  float x1, x2, y1, y2;
} SECTION;

typedef struct {
  uint32_t rate;
  int live, ring, wide;
  uint32_t phase; /* the oscillator, a turn in 2^32 */
  int32_t inc;    /* its pace, either way */
  UDSP_SMOOTH mix;
  SECTION s[2][2][4]; /* [side][chain][section] */
  float late[2];      /* the first chain's last output, a side */
} SH;

static size_t sh_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(SH);
}

static void sh_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  SH *h = st;
  h->rate = s->rate;
  udsp_smooth_init(&h->mix, 1.0f, daw_fx_smooth_frames(s->rate));
}

static void sh_set(void *st, uint32_t i, float x) {
  SH *h = st;
  switch (i) {
  case SH_MODE:
    h->ring = x >= 0.5f;
    break;
  case SH_SHIFT: {
    const uint32_t m = udsp_osc_inc_hz(x < 0 ? -x : x, h->rate);
    h->inc = x < 0 ? -(int32_t)m : (int32_t)m;
    break;
  }
  case SH_WIDE:
    h->wide = x >= 0.5f;
    break;
  default:
    daw_fx_glide(&h->mix, x * 0.01f, h->live);
    break;
  }
}

static float chain(SECTION *c, const float *a, float x) {
  for (int k = 0; k < 4; k++) {
    SECTION *s = &c[k];
    const float y = a[k] * (x + s->y2) - s->x2;
    s->x2 = s->x1;
    s->x1 = x;
    s->y2 = s->y1;
    s->y1 = y;
    x = y;
  }
  return x;
}

static void sh_render(void *st, float *io, uint32_t frames) {
  SH *h = st;
  while (frames) {
    const uint32_t n = frames < SH_RUN ? frames : SH_RUN;
    /* zeroed: the sines read all of a run, cppcheck can't see n's bound */
    float c[SH_RUN] = {0}, s[SH_RUN] = {0}, mix[SH_RUN];
    for (uint32_t i = 0; i < n; i++) {
      const uint32_t p = h->phase + (uint32_t)((int32_t)i * h->inc);
      s[i] = (float)p * (1.0f / 4294967296.0f);
      c[i] = s[i] + 0.25f;
      c[i] -= (float)(int)c[i];
    }
    h->phase += (uint32_t)((int32_t)n * h->inc);
    udsp_osc_sines(s, s, n);
    udsp_osc_sines(c, c, n);
    udsp_smooth_render(&h->mix, mix, n);
    for (uint32_t i = 0; i < n; i++) {
      for (int ch = 0; ch < 2; ch++) {
        const float x = io[2 * i + ch];
        const float re = h->late[ch];
        h->late[ch] = chain(h->s[ch][0], CHAIN[0], x);
        const float im = chain(h->s[ch][1], CHAIN[1], x);
        /* the second chain leads: re cos + im sin moves up; the right
         * side the other way, wide (its sine's sign turned) */
        const float sn = h->wide && ch ? -s[i] : s[i];
        const float y = h->ring ? re * c[i] : re * c[i] + im * sn;
        io[2 * i + ch] = x * (1.0f - mix[i]) + y * mix[i];
      }
    }
    io += 2 * n;
    frames -= n;
  }
}

static const DAW_SPLIT SPLIT = {sh_set, NULL, sh_render};

static void sh_process(void *st, const DAW_PROCESS *p) {
  ((SH *)st)->live = 1;
  daw_process_split(st, p, &SPLIT);
}

const DAW_DEVICE_TYPE daw_shifter_type = {
    .id = "daw.shifter",
    .name = "Shifter",
    .role = DAW_ROLE_EFFECT,
    .n_params = SH_PARAMS,
    .params = INFO,
    .size = sh_size,
    .init = sh_init,
    .set_param = sh_set,
    .process = sh_process,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
};
