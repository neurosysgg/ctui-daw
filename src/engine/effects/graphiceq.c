#include "graphiceq.h"

#include <string.h>

#include "fx/gain.h"
#include "fx/geq.h"

#include "fx.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

_Static_assert(GEQ_BANDS == UDSP_GEQ_BANDS, "c-udsp's bands, one a knob");
_Static_assert(GEQ_RANGE == UDSP_GEQ_RANGE, "c-udsp's range, the knobs'");

/* a re-solve at most this often while the curve moves (~92 us each) */
#define GEQ_WINDOW (8 * DAW_FX_STEP)

enum { G_A, G_B, G_OUT };
static const char *const GROUPS[] = {"A", "B", "Out"};
static const char *const MODES[] = {"L / R", "M / S"};

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR

/* the bands by their nominal centres; ids 1..31 curve A's, 32..62 B's */
#define BAND(id, curve, hz, group)                                             \
  {id, curve " " hz, "dB", -GEQ_RANGE, GEQ_RANGE, 0, LIN, NULL, A, group, hz}
#define CURVE(base, curve, group)                                              \
  BAND(base + 0, curve, "20", group), BAND(base + 1, curve, "25", group),      \
      BAND(base + 2, curve, "31.5", group),                                    \
      BAND(base + 3, curve, "40", group), BAND(base + 4, curve, "50", group),  \
      BAND(base + 5, curve, "63", group), BAND(base + 6, curve, "80", group),  \
      BAND(base + 7, curve, "100", group),                                     \
      BAND(base + 8, curve, "125", group),                                     \
      BAND(base + 9, curve, "160", group),                                     \
      BAND(base + 10, curve, "200", group),                                    \
      BAND(base + 11, curve, "250", group),                                    \
      BAND(base + 12, curve, "315", group),                                    \
      BAND(base + 13, curve, "400", group),                                    \
      BAND(base + 14, curve, "500", group),                                    \
      BAND(base + 15, curve, "630", group),                                    \
      BAND(base + 16, curve, "800", group),                                    \
      BAND(base + 17, curve, "1k", group),                                     \
      BAND(base + 18, curve, "1.25k", group),                                  \
      BAND(base + 19, curve, "1.6k", group),                                   \
      BAND(base + 20, curve, "2k", group),                                     \
      BAND(base + 21, curve, "2.5k", group),                                   \
      BAND(base + 22, curve, "3.15k", group),                                  \
      BAND(base + 23, curve, "4k", group),                                     \
      BAND(base + 24, curve, "5k", group),                                     \
      BAND(base + 25, curve, "6.3k", group),                                   \
      BAND(base + 26, curve, "8k", group),                                     \
      BAND(base + 27, curve, "10k", group),                                    \
      BAND(base + 28, curve, "12.5k", group),                                  \
      BAND(base + 29, curve, "16k", group),                                    \
      BAND(base + 30, curve, "20k", group)

static const DAW_PARAM_INFO INFO[GEQ_PARAMS] = {
    CURVE(1, "a", G_A),
    CURVE(32, "b", G_B),
    {63, "mode", "", 0, 1, 1, DAW_SCALE_LIST, MODES, A, G_OUT, NULL},
    {64, "amount", "%", 0, 100, 100, LIN, NULL, A, G_OUT, NULL},
    {65, "output", "dB", -30, 30, 0, LIN, NULL, A, G_OUT, NULL},
};

typedef struct {
  uint32_t rate;
  uint32_t pos; /* the window's frame, from the instance's start */
  int solved;   /* the bells set once (before that: at once, no ramp) */
  int dirty;    /* the curve changed since the last solve */
  int twin;     /* the curves alike: chain 0 runs both channels */
  int joining;  /* alike again, ramping there: twin once settled */
  int domain;   /* split: what the chains' channels hold (1: mid, side) */
  float p[GEQ_PARAMS];
  float gain[2][GEQ_BANDS]; /* the bells' gains, solved */
  UDSP_GEQ q;
  UDSP_EQ_BAND band[2][GEQ_BANDS];
  UDSP_SMOOTH out;
  float other[2 * DAW_MAX_BLOCK]; /* chain 1's copy, split */
  DAW_MON_TAP tap;                /* what it puts out, for its spectrum */
} GEQ;

static size_t geq_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(GEQ);
}

static void geq_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  GEQ *geq = state;

  geq->rate = setup->rate;
  geq->p[GEQ_MODE] = 1.0f;
  geq->p[GEQ_AMOUNT] = 100.0f;
  geq->twin = 1;
  geq->dirty = 1;
  udsp_geq_init(&geq->q, setup->rate);

  for (int c = 0; c < 2; c++) {
    for (int i = 0; i < GEQ_BANDS; i++) {
      udsp_eq_reset(&geq->band[c][i]);
      udsp_geq_band(&geq->q, i, 0.0f, &geq->band[c][i]);
    }
  }

  udsp_smooth_init(&geq->out, 1.0f, daw_fx_smooth_frames(setup->rate));
}

static void geq_set(void *state, uint32_t i, float x) {
  GEQ *geq = state;
  geq->p[i] = x;

  if (i == GEQ_OUTPUT) {
    daw_fx_glide(&geq->out, daw_fx_db(x), geq->solved);
  }

  else if (i != GEQ_MODE) {
    geq->dirty = 1;
  }
}

static int ramping(const UDSP_EQ_BAND *eq_band) {
  for (int i = 0; i < GEQ_BANDS; i++) {
    if (eq_band[i].ramp) {
      return 1;
    }
  }

  return 0;
}

/* chain c's states from left / right to mid / side (h 0.5) or back (1):
 * the bells are linear, so a state is the channels' states mixed alike */
static void convert(GEQ *geq, int c, float h) {
  for (int i = 0; i < GEQ_BANDS; i++) {
    UDSP_EQ_BAND *eq_band = &geq->band[c][i];
    for (int s = 0; s < UDSP_EQ_STAGES; s++) {
      float *values[2] = {eq_band->ic1[s], eq_band->ic2[s]};
      for (int k = 0; k < 2; k++) {
        const float x = values[k][0];
        const float y = values[k][1];

        values[k][0] = (x + y) * h;
        values[k][1] = (x - y) * h;
      }
    }
  }
}

/* back to one chain: chain 1's second channel into chain 0's, both
 * channels left and right again */
static void join(GEQ *geq) {
  for (int i = 0; i < GEQ_BANDS; i++) {
    for (int s = 0; s < UDSP_EQ_STAGES; s++) {
      geq->band[0][i].ic1[s][1] = geq->band[1][i].ic1[s][1];
      geq->band[0][i].ic2[s][1] = geq->band[1][i].ic2[s][1];
    }
  }

  if (geq->domain) {
    convert(geq, 0, 1.0f);
  }

  geq->joining = 0;
  geq->twin = 1;
}

/* the curves solved into the bells: at once the first time, else
 * ramping over the glide */
static void solve(GEQ *geq) {
  const float factor = geq->p[GEQ_AMOUNT] * 0.01f;
  float t[2][GEQ_BANDS];

  for (int i = 0; i < GEQ_BANDS; i++) {
    t[0][i] = geq->p[GEQ_A0 + i] * factor;
    t[1][i] = geq->p[GEQ_B0 + i] * factor;
  }

  const int alike = !memcmp(t[0], t[1], sizeof t[0]);
  udsp_geq_solve(&geq->q, t[0], geq->gain[0]);

  if (alike) {
    memcpy(geq->gain[1], geq->gain[0], sizeof geq->gain[0]);
  }

  else {
    udsp_geq_solve(&geq->q, t[1], geq->gain[1]);
  }

  /* parting: chain 1 takes up from chain 0, where both channels ran */
  if (geq->twin && !alike) {
    geq->domain = geq->p[GEQ_MODE] >= 0.5f;
    if (geq->domain) {
      convert(geq, 0, 0.5f);
    }

    memcpy(geq->band[1], geq->band[0], sizeof geq->band[0]);
    geq->twin = 0;
  }

  const uint32_t glide = geq->solved ? daw_fx_smooth_frames(geq->rate) : 0;
  for (int c = 0; c < (geq->twin ? 1 : 2); c++) {
    for (int i = 0; i < GEQ_BANDS; i++) {
      UDSP_EQ_BAND to;
      udsp_geq_band(&geq->q, i, geq->gain[c][i], &to);
      udsp_eq_ramp(&geq->band[c][i], &to, glide);
    }
  }

  geq->joining = !geq->twin && alike;
  geq->solved = 1;
  geq->dirty = 0;
}

/* chain c's bells in series over io, the flat ones (0 dB, settled) left
 * out */
static void run(GEQ *geq, int c, float *io, uint32_t frames) {
  UDSP_EQ_BAND *on[GEQ_BANDS];
  int count = 0;

  for (int i = 0; i < GEQ_BANDS; i++) {
    UDSP_EQ_BAND *eq_band = &geq->band[c][i];
    if (geq->gain[c][i] != 0.0f || eq_band->ramp) {
      on[count++] = eq_band;
    }
  }

  udsp_eq_chain(on, count, io, frames);
}

static void ms(float *io, uint32_t frames, float h) {
  for (uint32_t i = 0; i < frames; i++) {
    const float l = io[2 * i];
    const float r = io[2 * i + 1];

    io[2 * i] = (l + r) * h;
    io[2 * i + 1] = (l - r) * h;
  }
}

static void geq_render(void *state, float *io, uint32_t frames) {
  GEQ *geq = state;
  while (frames) {
    if (geq->dirty && (!geq->solved || geq->pos == 0)) {
      solve(geq);
    }

    if (geq->joining && !ramping(geq->band[0]) && !ramping(geq->band[1])) {
      join(geq);
    }

    uint32_t part = GEQ_WINDOW - geq->pos;
    part = frames < part ? frames : part;

    if (geq->twin) {
      run(geq, 0, io, part);
    }

    else {
      const int mid_side = geq->p[GEQ_MODE] >= 0.5f;
      if (mid_side != geq->domain) {
        convert(geq, 0, mid_side ? 0.5f : 1.0f);
        convert(geq, 1, mid_side ? 0.5f : 1.0f);
        geq->domain = mid_side;
      }

      if (mid_side) {
        ms(io, part, 0.5f);
      }

      memcpy(geq->other, io, sizeof(float) * 2 * part);
      run(geq, 0, io, part);
      run(geq, 1, geq->other, part);

      for (uint32_t i = 0; i < part; i++) {
        io[2 * i + 1] = geq->other[2 * i + 1];
      }

      if (mid_side) {
        ms(io, part, 1.0f);
      }
    }

    uint32_t i = 0;
    for (; i < part && !udsp_smooth_settled(&geq->out); i++) {
      const float gain = udsp_smooth_next(&geq->out);
      io[2 * i] *= gain;
      io[2 * i + 1] *= gain;
    }

    if (geq->out.value != 1.0f) {
      udsp_gain_stereo(io + 2 * i, part - i, geq->out.value, geq->out.value);
    }

    io += 2 * part;
    frames -= part;
    geq->pos = (geq->pos + part) % GEQ_WINDOW;
  }
}

static const DAW_SPLIT SPLIT = {geq_set, NULL, geq_render, NULL};

static void geq_process(void *state, const DAW_PROCESS *proc) {
  daw_process_split(state, proc, &SPLIT);
  daw_mon_tap_write(&((GEQ *)state)->tap, proc->io, proc->frames);
}

DAW_MON_TAP *daw_graphiceq_tap(const void *state) {
  return &((GEQ *)(uintptr_t)state)->tap;
}

static void geq_idle(void *state, uint32_t frames) {
  GEQ *geq = state;
  geq->pos = (uint32_t)((geq->pos + frames) % GEQ_WINDOW);
}

/* the lowest bell (20 Hz, Q 2.1) rings for Q / (pi f) ~ 34 ms an e: a
 * generous bound */
static uint32_t geq_tail(const void *state) {
  const GEQ *geq = state;
  return geq->rate / 2;
}

/* both curves' bands, A's first; the selected curve's on the picture */
#define BANDS(first)                                                           \
  first + 0, first + 1, first + 2, first + 3, first + 4, first + 5, first + 6, \
      first + 7, first + 8, first + 9, first + 10, first + 11, first + 12,     \
      first + 13, first + 14, first + 15, first + 16, first + 17, first + 18,  \
      first + 19, first + 20, first + 21, first + 22, first + 23, first + 24,  \
      first + 25, first + 26, first + 27, first + 28, first + 29, first + 30
static const uint32_t HANDLES[] = {BANDS(GEQ_A0), BANDS(GEQ_B0)};
static const DAW_PICTURE PICTURES[] = {
    {G_OUT, DAW_PICTURE_BARS, 0, 3, HANDLES, N(HANDLES), G_A, 2}};

const DAW_DEVICE_TYPE daw_graphiceq_type = {
    .id = "daw.graphiceq",
    .name = "Graphic EQ",
    .role = DAW_ROLE_EFFECT,
    .n_params = GEQ_PARAMS,
    .params = INFO,
    .size = geq_size,
    .init = geq_init,
    .set_param = geq_set,
    .process = geq_process,
    .tail = geq_tail,
    .idle = geq_idle,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .pictures = PICTURES,
    .n_pictures = N(PICTURES),
};
