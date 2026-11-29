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

static size_t geq_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(GEQ);
}

static void geq_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  GEQ *e = st;
  e->rate = s->rate;
  e->p[GEQ_MODE] = 1.0f;
  e->p[GEQ_AMOUNT] = 100.0f;
  e->twin = 1;
  e->dirty = 1;
  udsp_geq_init(&e->q, s->rate);
  for (int c = 0; c < 2; c++) {
    for (int i = 0; i < GEQ_BANDS; i++) {
      udsp_eq_reset(&e->band[c][i]);
      udsp_geq_band(&e->q, i, 0.0f, &e->band[c][i]);
    }
  }
  udsp_smooth_init(&e->out, 1.0f, daw_fx_smooth_frames(s->rate));
}

static void geq_set(void *st, uint32_t i, float x) {
  GEQ *e = st;
  e->p[i] = x;
  if (i == GEQ_OUTPUT) {
    daw_fx_glide(&e->out, daw_fx_db(x), e->solved);
  } else if (i != GEQ_MODE) {
    e->dirty = 1;
  }
}

static int ramping(const UDSP_EQ_BAND *b) {
  for (int i = 0; i < GEQ_BANDS; i++) {
    if (b[i].ramp) {
      return 1;
    }
  }
  return 0;
}

/* chain c's states from left / right to mid / side (h 0.5) or back (1):
 * the bells are linear, so a state is the channels' states mixed alike */
static void convert(GEQ *e, int c, float h) {
  for (int i = 0; i < GEQ_BANDS; i++) {
    UDSP_EQ_BAND *b = &e->band[c][i];
    for (int s = 0; s < UDSP_EQ_STAGES; s++) {
      float *v[2] = {b->ic1[s], b->ic2[s]};
      for (int k = 0; k < 2; k++) {
        const float x = v[k][0], y = v[k][1];
        v[k][0] = (x + y) * h;
        v[k][1] = (x - y) * h;
      }
    }
  }
}

/* back to one chain: chain 1's second channel into chain 0's, both
 * channels left and right again */
static void join(GEQ *e) {
  for (int i = 0; i < GEQ_BANDS; i++) {
    for (int s = 0; s < UDSP_EQ_STAGES; s++) {
      e->band[0][i].ic1[s][1] = e->band[1][i].ic1[s][1];
      e->band[0][i].ic2[s][1] = e->band[1][i].ic2[s][1];
    }
  }
  if (e->domain) {
    convert(e, 0, 1.0f);
  }
  e->joining = 0;
  e->twin = 1;
}

/* the curves solved into the bells: at once the first time, else
 * ramping over the glide */
static void solve(GEQ *e) {
  const float k = e->p[GEQ_AMOUNT] * 0.01f;
  float t[2][GEQ_BANDS];
  for (int i = 0; i < GEQ_BANDS; i++) {
    t[0][i] = e->p[GEQ_A0 + i] * k;
    t[1][i] = e->p[GEQ_B0 + i] * k;
  }
  const int alike = !memcmp(t[0], t[1], sizeof t[0]);
  udsp_geq_solve(&e->q, t[0], e->gain[0]);
  if (alike) {
    memcpy(e->gain[1], e->gain[0], sizeof e->gain[0]);
  } else {
    udsp_geq_solve(&e->q, t[1], e->gain[1]);
  }
  /* parting: chain 1 takes up from chain 0, where both channels ran */
  if (e->twin && !alike) {
    e->domain = e->p[GEQ_MODE] >= 0.5f;
    if (e->domain) {
      convert(e, 0, 0.5f);
    }
    memcpy(e->band[1], e->band[0], sizeof e->band[0]);
    e->twin = 0;
  }
  const uint32_t glide = e->solved ? daw_fx_smooth_frames(e->rate) : 0;
  for (int c = 0; c < (e->twin ? 1 : 2); c++) {
    for (int i = 0; i < GEQ_BANDS; i++) {
      UDSP_EQ_BAND to;
      udsp_geq_band(&e->q, i, e->gain[c][i], &to);
      udsp_eq_ramp(&e->band[c][i], &to, glide);
    }
  }
  e->joining = !e->twin && alike;
  e->solved = 1;
  e->dirty = 0;
}

/* chain c's bells in series over io, the flat ones (0 dB, settled) left
 * out */
static void run(GEQ *e, int c, float *io, uint32_t frames) {
  UDSP_EQ_BAND *on[GEQ_BANDS];
  int n = 0;
  for (int i = 0; i < GEQ_BANDS; i++) {
    UDSP_EQ_BAND *b = &e->band[c][i];
    if (e->gain[c][i] != 0.0f || b->ramp) {
      on[n++] = b;
    }
  }
  udsp_eq_chain(on, n, io, frames);
}

static void ms(float *io, uint32_t frames, float h) {
  for (uint32_t i = 0; i < frames; i++) {
    const float l = io[2 * i], r = io[2 * i + 1];
    io[2 * i] = (l + r) * h;
    io[2 * i + 1] = (l - r) * h;
  }
}

static void geq_render(void *st, float *io, uint32_t frames) {
  GEQ *e = st;
  while (frames) {
    if (e->dirty && (!e->solved || e->pos == 0)) {
      solve(e);
    }
    if (e->joining && !ramping(e->band[0]) && !ramping(e->band[1])) {
      join(e);
    }
    uint32_t k = GEQ_WINDOW - e->pos;
    k = frames < k ? frames : k;
    if (e->twin) {
      run(e, 0, io, k);
    } else {
      const int mid_side = e->p[GEQ_MODE] >= 0.5f;
      if (mid_side != e->domain) {
        convert(e, 0, mid_side ? 0.5f : 1.0f);
        convert(e, 1, mid_side ? 0.5f : 1.0f);
        e->domain = mid_side;
      }
      if (mid_side) {
        ms(io, k, 0.5f);
      }
      memcpy(e->other, io, sizeof(float) * 2 * k);
      run(e, 0, io, k);
      run(e, 1, e->other, k);
      for (uint32_t i = 0; i < k; i++) {
        io[2 * i + 1] = e->other[2 * i + 1];
      }
      if (mid_side) {
        ms(io, k, 1.0f);
      }
    }
    uint32_t i = 0;
    for (; i < k && !udsp_smooth_settled(&e->out); i++) {
      const float g = udsp_smooth_next(&e->out);
      io[2 * i] *= g;
      io[2 * i + 1] *= g;
    }
    if (e->out.value != 1.0f) {
      udsp_gain_stereo(io + 2 * i, k - i, e->out.value, e->out.value);
    }
    io += 2 * k;
    frames -= k;
    e->pos = (e->pos + k) % GEQ_WINDOW;
  }
}

static const DAW_SPLIT SPLIT = {geq_set, NULL, geq_render, NULL};

static void geq_process(void *st, const DAW_PROCESS *p) {
  daw_process_split(st, p, &SPLIT);
  daw_mon_tap_write(&((GEQ *)st)->tap, p->io, p->frames);
}

DAW_MON_TAP *daw_graphiceq_tap(const void *state) {
  return &((GEQ *)(uintptr_t)state)->tap;
}

static void geq_idle(void *st, uint32_t frames) {
  GEQ *e = st;
  e->pos = (uint32_t)((e->pos + frames) % GEQ_WINDOW);
}

/* the lowest bell (20 Hz, Q 2.1) rings for Q / (pi f) ~ 34 ms an e: a
 * generous bound */
static uint32_t geq_tail(const void *st) {
  const GEQ *e = st;
  return e->rate / 2;
}

/* both curves' bands, A's first; the selected curve's on the picture */
#define BANDS(c)                                                               \
  c + 0, c + 1, c + 2, c + 3, c + 4, c + 5, c + 6, c + 7, c + 8, c + 9,        \
      c + 10, c + 11, c + 12, c + 13, c + 14, c + 15, c + 16, c + 17, c + 18,  \
      c + 19, c + 20, c + 21, c + 22, c + 23, c + 24, c + 25, c + 26, c + 27,  \
      c + 28, c + 29, c + 30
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
