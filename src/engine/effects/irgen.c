#include "irgen.h"

#include <stdlib.h>
#include <string.h>

#include "fx/disperse.h"
#include "fx/eq.h"
#include "fx/xover.h"
#include "synth/pitch.h"

#define N(a) (sizeof(a) / sizeof((a)[0]))

typedef enum { SPACE, PLATE, SPRING, CAB, GATED } KIND;

typedef struct {
  DAW_IRGEN_INFO info;
  KIND kind;
  /* the tail: its mid band's T60 (s), the low and high bands' as
   * multiples of it; where it starts to build (ms) and how long it takes */
  float t60, lo, hi, build_ms;
  /* early reflections: the first's time (ms), the time they spread over,
   * how many, evenly (a flutter) or not */
  float pre_ms, er_ms;
  int er, even;
  /* the band it's kept to */
  float hp, lp;
  /* a cabinet's two bells (Hz, dB) */
  float b1, g1, b2, g2;
  uint32_t seed;
} RECIPE;

#define TAIL(t60, lo, hi, build) t60, lo, hi, build
#define ER(pre, ms, n, even) pre, ms, n, even
#define CABS(b1, g1, b2, g2) b1, g1, b2, g2

static const RECIPE RECIPES[] = {
    {{"Rooms/Small Room", 2, 0.6f},
     SPACE,
     TAIL(0.35f, 1.1f, 0.55f, 8),
     ER(1, 18, 10, 0),
     80,
     12000,
     CABS(0, 0, 0, 0),
     11},
    {{"Rooms/Medium Room", 2, 1.1f},
     SPACE,
     TAIL(0.7f, 1.15f, 0.6f, 15),
     ER(3, 30, 14, 0),
     60,
     11000,
     CABS(0, 0, 0, 0),
     12},
    {{"Rooms/Wood Room", 2, 0.9f},
     SPACE,
     TAIL(0.55f, 1.3f, 0.4f, 10),
     ER(2, 24, 12, 0),
     90,
     7000,
     CABS(0, 0, 0, 0),
     13},
    {{"Rooms/Drum Booth", 2, 0.35f},
     SPACE,
     TAIL(0.18f, 1.0f, 0.5f, 3),
     ER(0.5f, 8, 6, 0),
     100,
     10000,
     CABS(0, 0, 0, 0),
     14},
    {{"Halls/Medium Hall", 2, 2.8f},
     SPACE,
     TAIL(1.8f, 1.25f, 0.55f, 40),
     ER(12, 45, 18, 0),
     40,
     11000,
     CABS(0, 0, 0, 0),
     21},
    {{"Halls/Large Hall", 2, 4.5f},
     SPACE,
     TAIL(3.0f, 1.3f, 0.5f, 60),
     ER(20, 60, 22, 0),
     30,
     10000,
     CABS(0, 0, 0, 0),
     22},
    {{"Halls/Large Hall TS", 4, 4.5f},
     SPACE,
     TAIL(3.0f, 1.3f, 0.5f, 60),
     ER(20, 60, 22, 0),
     30,
     10000,
     CABS(0, 0, 0, 0),
     22},
    {{"Halls/Cathedral", 2, 8.0f},
     SPACE,
     TAIL(6.0f, 1.4f, 0.45f, 90),
     ER(35, 90, 24, 0),
     30,
     8000,
     CABS(0, 0, 0, 0),
     23},
    {{"Plates/Bright Plate", 2, 3.0f},
     PLATE,
     TAIL(2.2f, 0.7f, 0.9f, 2),
     ER(0, 0, 0, 0),
     120,
     14000,
     CABS(0, 0, 0, 0),
     31},
    {{"Plates/Dark Plate", 2, 2.4f},
     PLATE,
     TAIL(1.6f, 0.8f, 0.5f, 2),
     ER(0, 0, 0, 0),
     150,
     6000,
     CABS(0, 0, 0, 0),
     32},
    {{"Springs/Twin Spring", 2, 3.0f},
     SPRING,
     TAIL(2.0f, 1.0f, 0.6f, 5),
     ER(0, 0, 0, 0),
     180,
     4500,
     CABS(0, 0, 0, 0),
     41},
    {{"Cabs/1x12 Open", 1, 0.1f},
     CAB,
     TAIL(0, 0, 0, 0),
     ER(0, 0, 0, 0),
     75,
     5500,
     CABS(110, 4, 2500, 5),
     51},
    {{"Cabs/2x12 Bright", 1, 0.1f},
     CAB,
     TAIL(0, 0, 0, 0),
     ER(0, 0, 0, 0),
     90,
     7000,
     CABS(140, 2, 3200, 7),
     52},
    {{"Cabs/4x12 Closed", 1, 0.1f},
     CAB,
     TAIL(0, 0, 0, 0),
     ER(0, 0, 0, 0),
     65,
     4800,
     CABS(100, 6, 2000, 4),
     53},
    {{"Cabs/Bass 1x15", 1, 0.1f},
     CAB,
     TAIL(0, 0, 0, 0),
     ER(0, 0, 0, 0),
     40,
     3000,
     CABS(80, 5, 800, -3),
     54},
    {{"FX/Gated", 2, 0.3f},
     GATED,
     TAIL(3.0f, 1.0f, 1.0f, 5),
     ER(0, 0, 0, 0),
     200,
     9000,
     CABS(0, 0, 0, 0),
     61},
    {{"FX/Flutter Tunnel", 2, 2.5f},
     SPACE,
     TAIL(1.6f, 1.2f, 0.4f, 120),
     ER(5, 400, 40, 1),
     120,
     8000,
     CABS(0, 0, 0, 0),
     62},
};

size_t daw_irgen_count(void) { return N(RECIPES); }

const DAW_IRGEN_INFO *daw_irgen_at(size_t i) {
  return i < N(RECIPES) ? &RECIPES[i].info : NULL;
}

/* xorshift32: -1 .. 1 */
static float rnd(uint32_t *state) {
  *state ^= *state << 13;
  *state ^= *state >> 17;
  *state ^= *state << 5;

  return (float)(int32_t)*state * (1.0f / 2147483648.0f);
}

/* 10^(-3 t / t60): 60 dB down after t60 */
static float down60(double t, double t60) {
  return (float)udsp_exp2(-9.965784284662087 * t / t60);
}

static void band(float *x, uint32_t count, UDSP_EQ_SHAPE shape, float hz,
                 float q, float db, uint32_t rate) {
  UDSP_EQ_BAND eq_band;
  udsp_eq_reset(&eq_band);
  udsp_eq_set(&eq_band, shape, hz, q, db, rate);
  udsp_eq_stereo(&eq_band, x, count);
}

/* noise decaying per band (split at 250 Hz and 3.5 kHz) into x (stereo,
 * added), building up from start over build_ms */
static void tail(const RECIPE *recipe, float *x, uint32_t count, uint32_t rate,
                 double start, float level, uint32_t seed) {
  float *noise = malloc(sizeof(float) * 2 * count * 4);
  if (!noise) {
    return;
  }

  float *bands[3] = {noise + 2 * (size_t)count, noise + 4 * (size_t)count,
                     noise + 6 * (size_t)count};
  for (uint32_t i = 0; i < 2 * count; i++) {
    noise[i] = rnd(&seed);
  }

  UDSP_XOVER xover;
  udsp_xover_reset(&xover);
  udsp_xover_set(&xover, 3, (const float[]){250.0f, 3500.0f}, rate);
  udsp_xover_split(&xover, noise, bands, count);
  const float mult[3] = {recipe->lo, 1.0f, recipe->hi};
  const double build = recipe->build_ms * 0.001 * rate;

  for (uint32_t i = 0; i < count; i++) {
    const double t = (double)i - start;
    if (t < 0.0) {
      continue;
    }

    double u = build > 0.0 && t < build ? t / build : 1.0;
    const float rise = (float)(u * u * (3.0 - 2.0 * u)) * level;

    for (int band = 0; band < 3; band++) {
      const float gain = down60(t / rate, recipe->t60 * mult[band]) * rise;
      x[2 * i] += bands[band][2 * i] * gain;
      x[2 * i + 1] += bands[band][2 * i + 1] * gain;
    }
  }

  free(noise);
}

/* the early reflections: taps spread after pre_ms, quieter as they go,
 * each panned */
static void early(const RECIPE *recipe, float *x, uint32_t count, uint32_t rate,
                  uint32_t seed) {
  for (int k = 0; k < recipe->er; k++) {
    const float u = recipe->even
                        ? (float)k / (float)recipe->er
                        : ((float)k + 0.5f + 0.45f * rnd(&seed)) / recipe->er;
    const uint32_t at =
        (uint32_t)((recipe->pre_ms + recipe->er_ms * u) * 0.001f * (float)rate);
    const float amp = (recipe->even ? 0.7f * down60(u, 1.0) : 0.9f) *
                      (1.0f - 0.6f * (float)k / (float)recipe->er) *
                      (rnd(&seed) < 0.0f ? -1.0f : 1.0f);
    const float pan = recipe->even ? 0.0f : rnd(&seed);

    if (at < count) {
      x[2 * at] += amp * (0.5f + 0.5f * pan);
      x[2 * at + 1] += amp * (0.5f - 0.5f * pan);
    }
  }
}

/* an echo train, 33 / 37 ms apart, through 96 allpasses: a spring's
 * chirps, a little noise under them */
static void spring(const RECIPE *recipe, float *x, uint32_t count,
                   uint32_t rate, uint32_t seed) {
  const float gap[2] = {0.033f, 0.037f};
  for (int c = 0; c < 2; c++) {
    /* the sign turns each bounce */
    float gain = 1.0f;
    for (double t = 0.0; gain > 1e-3f || gain < -1e-3f;
         t += gap[c], gain *= -0.72f) {
      uint32_t at = (uint32_t)(t * rate);
      if (at < count) {
        x[2 * at + c] += gain;
      }
    }
  }

  UDSP_DISPERSE *disperse = malloc(sizeof(*disperse));
  if (disperse) {
    udsp_disperse_reset(disperse);
    udsp_disperse_set(disperse, 96.0f, 2200.0f, 1.2f, 1.5f, rate);
    udsp_disperse_stereo(disperse, x, count);
    udsp_disperse_stereo(disperse, x, count); /* twice: the chirps longer */
    free(disperse);
  }

  tail(recipe, x, count, rate, 0.0, 0.05f, seed);
}

static void render_pair(const RECIPE *recipe, float *x, uint32_t count,
                        uint32_t rate, uint32_t seed) {
  switch (recipe->kind) {
  case SPACE:
    early(recipe, x, count, rate, seed * 7u + 1u);
    tail(recipe, x, count, rate,
         (recipe->pre_ms + 0.4f * recipe->er_ms) * 0.001 * rate, 0.35f, seed);
    break;
  case PLATE:
    tail(recipe, x, count, rate, 0.0, 0.5f, seed);
    break;
  case SPRING:
    spring(recipe, x, count, rate, seed);
    break;
  case CAB:
    x[0] = x[1] = 1.0f;
    band(x, count, UDSP_EQ_BELL, recipe->b1, 1.2f, recipe->g1, rate);
    band(x, count, UDSP_EQ_BELL, recipe->b2, 1.0f, recipe->g2, rate);
    band(x, count, UDSP_EQ_BELL, 500.0f, 1.4f, -3.0f, rate);
    break;
  case GATED: {
    tail(recipe, x, count, rate, 0.0, 0.5f, seed);
    const uint32_t hold = (uint32_t)(0.25f * rate);
    const uint32_t fall = rate / 50;

    for (uint32_t i = hold; i < count; i++) {
      const float gain =
          i < hold + fall ? down60((double)(i - hold) / fall, 1.0) : 0.0f;
      x[2 * i] *= gain;
      x[2 * i + 1] *= gain;
    }

    break;
  }
  }

  /* noise is white, a room's air isn't: a tilt down past 1.5 kHz (a
   * bright plate's less, a dark one's more) */
  const float tilt = recipe->kind == SPACE ? -9.0f
                     : recipe->kind == PLATE
                         ? (recipe->hi > 0.8f ? -4.0f : -10.0f)
                     : recipe->kind == GATED ? -6.0f
                                             : 0.0f;
  if (tilt != 0.0f) {
    band(x, count, UDSP_EQ_HIGH_SHELF, 1500.0f, 0.71f, tilt, rate);
  }

  if (recipe->kind == SPACE) {
    /* and its warmth */
    band(x, count, UDSP_EQ_LOW_SHELF, 200.0f, 0.71f, 3.0f, rate);
  }

  band(x, count, UDSP_EQ_LOW_CUT_12, recipe->hp, 0.71f, 0.0f, rate);
  band(x, count,
       recipe->kind == CAB || recipe->kind == SPRING ? UDSP_EQ_HIGH_CUT_48
                                                     : UDSP_EQ_HIGH_CUT_12,
       recipe->lp, 0.71f, 0.0f, rate);
}

float *daw_irgen_render(size_t i, uint32_t rate, uint32_t *frames) {
  if (i >= N(RECIPES)) {
    return NULL;
  }

  const RECIPE *recipe = &RECIPES[i];
  const uint32_t count = (uint32_t)(recipe->info.seconds * (float)rate);
  const uint32_t ch = recipe->info.channels;
  float *pair = calloc(2 * (size_t)count, sizeof(float));
  float *out = calloc((size_t)count * ch, sizeof(float));

  if (!pair || !out) {
    free(pair);
    free(out);
    return NULL;
  }

  /* a stereo pair, or true stereo's two (left in: LL LR, right in: RL
   * RR -- the second pair's reflections mirrored by another seed) */
  for (uint32_t p = 0; p < (ch == 4 ? 2u : 1u); p++) {
    memset(pair, 0, 2 * (size_t)count * sizeof(float));
    render_pair(recipe, pair, count, rate,
                recipe->seed * 2654435761u + p * 97u + 1u);

    for (uint32_t frame = 0; frame < count; frame++) {
      if (ch == 1) {
        out[frame] = pair[2 * frame];
      }

      else {
        out[(size_t)frame * ch + 2 * p] = pair[2 * frame];
        out[(size_t)frame * ch + 2 * p + 1] = pair[2 * frame + 1];
      }
    }
  }

  free(pair);
  /* the last tenth faded out (no step where it's cut), peak at -1 dBFS */
  const uint32_t fade = count / 10;
  float peak = 0.0f;

  for (uint32_t frame = 0; frame < count; frame++) {
    const float gain = frame + fade >= count
                           ? (float)(count - frame) / (float)(fade ? fade : 1)
                           : 1.0f;
    for (uint32_t c = 0; c < ch; c++) {
      float *values = &out[(size_t)frame * ch + c];
      *values *= gain;
      peak = *values > peak ? *values : -*values > peak ? -*values : peak;
    }
  }

  const float scale = peak > 0.0f ? 0.891251f / peak : 1.0f;
  for (size_t k = 0; k < (size_t)count * ch; k++) {
    out[k] *= scale;
  }

  *frames = count;
  return out;
}
