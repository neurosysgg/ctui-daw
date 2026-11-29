#include <stdlib.h>
#include <string.h>

#include "engine/plan/plan.h"
#include "engine/tempo.h"
#include "midifx.h"

/* daw.arpeggiator (d11, Ableton's Arpeggiator): the keys held played one
 * at a time (or together: Chord Trigger) in a style's order, a step each
 * rate. Synced while the song plays, the steps sit on the tempo map's
 * ticks -- the frame a clip's note on the same tick starts on, whatever
 * the blocks, so a render and the engine agree to the bit; stopped, or
 * free, they run on its own clock from the pattern's first. A pattern
 * starts with the first key down (a step at once), Retrigger Note starts
 * it again with every key, Beat on the beats it's set to. Each pass of
 * the pattern is transposed a step further (Steps of Distance:
 * semitones, or degrees of the song's scale) before it starts over, and
 * Repeats ends it after so many passes. */

enum {
  AR_STYLE,
  AR_HOLD,
  AR_OFFSET,
  AR_REPEATS,
  AR_SYNC,
  AR_RATE,
  AR_FREE,
  AR_GATE,
  AR_RETRIG,
  AR_EVERY,
  AR_TMODE,
  AR_DISTANCE,
  AR_STEPS,
  AR_VEL,
  AR_DECAY,
  AR_TARGET,
  AR_VEL_RETRIG,
  AR_PARAMS
};

enum {
  ST_UP,
  ST_DOWN,
  ST_UPDOWN,
  ST_DOWNUP,
  ST_UP_AND_DOWN,
  ST_DOWN_AND_UP,
  ST_CONVERGE,
  ST_DIVERGE,
  ST_CON_DIVERGE,
  ST_PINKY_UP,
  ST_PINKY_UPDOWN,
  ST_THUMB_UP,
  ST_THUMB_UPDOWN,
  ST_PLAY_ORDER,
  ST_CHORD,
  ST_RANDOM,
  ST_RANDOM_OTHER,
  ST_RANDOM_ONCE,
  ST_STYLES
};

static const char *const STYLES[ST_STYLES] = {
    "Up",           "Down",         "UpDown",
    "DownUp",       "Up & Down",    "Down & Up",
    "Converge",     "Diverge",      "Con & Diverge",
    "Pinky Up",     "Pinky UpDown", "Thumb Up",
    "Thumb UpDown", "Play Order",   "Chord Trigger",
    "Random",       "Random Other", "Random Once"};

#define REPEATS_INF 17
static const char *const REPEATS[REPEATS_INF] = {
    "1",  "2",  "3",  "4",  "5",  "6",  "7",  "8",  "9",
    "10", "11", "12", "13", "14", "15", "16", "inf"};

static const char *const RETRIGS[] = {"Off", "Note", "Beat"};
#define EVERY_N 8
static const char *const EVERY[EVERY_N] = {"1/16", "1/8", "1/4", "1/2",
                                           "1/1",  "2/1", "4/1", "8/1"};
static const int64_t EVERY_TICKS[EVERY_N] = {
    DAW_PPQN / 4, DAW_PPQN / 2, DAW_PPQN,      2 * DAW_PPQN,
    4 * DAW_PPQN, 8 * DAW_PPQN, 16 * DAW_PPQN, 32 * DAW_PPQN};
static const char *const TMODES[] = {"Shift", "Scale"};

#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define INT DAW_SCALE_INT
#define TOG DAW_SCALE_TOGGLE
#define LIST DAW_SCALE_LIST
#define A DAW_PARAM_AUTOMATE

static const DAW_PARAM_INFO AR_INFO[AR_PARAMS] = {
    {1, "style", "", 0, ST_STYLES - 1, ST_UP, LIST, STYLES, A, 0, NULL},
    {2, "hold", "", 0, 1, 0, TOG, NULL, A, 0, NULL},
    {3, "offset", "", 0, 16, 0, INT, NULL, A, 0, NULL},
    {4, "repeats", "", 0, REPEATS_INF - 1, REPEATS_INF - 1, LIST, REPEATS, A, 0,
     "repeat"},
    {5, "sync", "", 0, 1, 1, TOG, NULL, A, 1, NULL},
    {6, "rate", "", 0, DAW_MFX_RATES - 1, 7, LIST, daw_mfx_rate_labels, A, 1,
     NULL},
    {7, "free rate", "Hz", 0.1f, 100, 8, LOG, NULL, A, 1, "free"},
    {8, "gate", "%", 1, 200, 50, LIN, NULL, A, 1, NULL},
    {9, "retrigger", "", 0, 2, 0, LIST, RETRIGS, A, 1, "retrig"},
    {10, "retrigger every", "", 0, EVERY_N - 1, 4, LIST, EVERY, A, 1, "every"},
    {11, "transpose mode", "", 0, 1, 0, LIST, TMODES, A, 2, "mode"},
    {12, "distance", "st", -24, 24, 12, INT, NULL, A, 2, "dist"},
    {13, "steps", "", 0, 8, 0, INT, NULL, A, 2, NULL},
    {14, "velocity", "", 0, 1, 0, TOG, NULL, A, 3, "vel"},
    {15, "decay", "ms", 1, 20000, 1000, LOG, NULL, A, 3, NULL},
    {16, "target", "", 0, 127, 0, INT, NULL, A, 3, NULL},
    {17, "velocity retrigger", "", 0, 1, 1, TOG, NULL, A, 3, "v.retr"},
};

static const char *const AR_GROUPS[] = {"Style", "Rate", "Transpose",
                                        "Velocity"};

#define AR_KEYS 32
#define AR_SEQ (4 * AR_KEYS)
#define AR_ON 64

typedef struct {
  uint8_t pitch;
  int64_t off; /* its own clock's frame */
  uint32_t id; /* the key's it plays (m7: its expressions) */
} SOUNDING;

typedef struct {
  uint32_t rate;
  int64_t now; /* frames since it began, at the block's start */
  float v[AR_PARAMS];
  const DAW_TRANSPORT *tr; /* the block's, while it processes */
  /* the pattern's keys, in the order they went down, and which are down
   * (Hold keeps them after) */
  uint8_t key[AR_KEYS];
  float kvel[AR_KEYS];
  uint32_t kid[AR_KEYS]; /* each key's note id */
  uint32_t n_keys;
  uint8_t down[128];
  uint32_t n_down;
  /* the style's order: indices into key[], made again when they change */
  uint8_t seq[AR_SEQ];
  uint32_t n_seq;
  int dirty;
  uint32_t pos, tstep, passes;
  int running;
  int start;         /* a pattern's first step due at the key's frame */
  uint32_t start_at; /* that frame's offset in the block */
  int64_t began;     /* the velocity's decay from (its own clock) */
  int64_t last;      /* the last step's frame (its own clock), -1 none */
  int64_t anchor;    /* the free clock: steps at anchor + k * period */
  uint32_t k;
  double period;
  int on_map; /* the last step was the map's (the free clock goes
               * on from it when the song stops) */
  SOUNDING on[AR_ON];
  uint32_t n_on;
  uint64_t rng;
} ARP;

static size_t arp_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(ARP);
}

static void arp_init(void *st, const DAW_SETUP *s, const void *data) {
  (void)data;
  ARP *a = st;
  a->rate = s->rate;
  a->last = -1;
  a->rng = 0x9e3779b97f4a7c15ull;
}

/* the keys no longer down out of the pattern (Hold let go) */
static void arp_drop_up(ARP *a) {
  uint32_t n = 0;
  for (uint32_t i = 0; i < a->n_keys; i++) {
    if (a->down[a->key[i]]) {
      a->kvel[n] = a->kvel[i];
      a->kid[n] = a->kid[i];
      a->key[n++] = a->key[i];
    }
  }
  a->dirty |= n != a->n_keys;
  a->n_keys = n;
  if (!n) {
    a->running = a->start = 0;
  }
}

static void arp_set(void *st, uint32_t i, float x) {
  ARP *a = st;
  if (i >= AR_PARAMS) {
    return;
  }
  const float was = a->v[i];
  a->v[i] = x;
  if (i == AR_STYLE && was != x) {
    a->dirty = 1;
  } else if (i == AR_HOLD && x < 0.5f) {
    arp_drop_up(a);
  }
}

static void shuffle(ARP *a, uint8_t *s, uint32_t n) {
  for (uint32_t i = n; i > 1; i--) {
    const uint32_t j = daw_mfx_rand(&a->rng) % i;
    const uint8_t t = s[i - 1];
    s[i - 1] = s[j];
    s[j] = t;
  }
}

/* the style's order over the keys (indices into key[]) */
static void arp_build(ARP *a) {
  const uint32_t n = a->n_keys;
  uint8_t s[AR_KEYS], c[AR_KEYS];
  for (uint32_t i = 0; i < n; i++) { /* by pitch, low first */
    uint32_t j = i;
    for (; j > 0 && a->key[s[j - 1]] > a->key[i]; j--) {
      s[j] = s[j - 1];
    }
    s[j] = (uint8_t)i;
  }
  uint32_t m = 0;
  uint8_t *q = a->seq;
#define PUT(x) (q[m++] = (x))
  /* the outside in: low, high, next low, next high ... */
  uint32_t nc = 0;
  for (uint32_t lo = 0, hi = n; lo < hi;) {
    c[nc++] = s[lo++];
    if (lo < hi) {
      c[nc++] = s[--hi];
    }
  }
  const int style = (int)a->v[AR_STYLE];
  switch (n ? style : -1) {
  case ST_DOWN:
    for (uint32_t i = n; i-- > 0;) {
      PUT(s[i]);
    }
    break;
  case ST_UPDOWN: /* the ends once */
    for (uint32_t i = 0; i < n; i++) {
      PUT(s[i]);
    }
    for (uint32_t i = n - 1; i-- > 1;) {
      PUT(s[i]);
    }
    break;
  case ST_UP_AND_DOWN: /* the ends twice */
    for (uint32_t i = 0; i < n; i++) {
      PUT(s[i]);
    }
    for (uint32_t i = n; i-- > 0;) {
      PUT(s[i]);
    }
    break;
  case ST_DOWNUP:
  case ST_DOWN_AND_UP:
    for (uint32_t i = n; i-- > 0;) {
      PUT(s[i]);
    }
    if (style == ST_DOWNUP) {
      for (uint32_t i = 1; i + 1 < n; i++) {
        PUT(s[i]);
      }
    } else {
      for (uint32_t i = 0; i < n; i++) {
        PUT(s[i]);
      }
    }
    break;
  case ST_CONVERGE:
    for (uint32_t i = 0; i < nc; i++) {
      PUT(c[i]);
    }
    break;
  case ST_DIVERGE:
    for (uint32_t i = nc; i-- > 0;) {
      PUT(c[i]);
    }
    break;
  case ST_CON_DIVERGE:
    for (uint32_t i = 0; i < nc; i++) {
      PUT(c[i]);
    }
    for (uint32_t i = nc - 1; i-- > 1;) {
      PUT(c[i]);
    }
    break;
  case ST_PINKY_UP:
  case ST_PINKY_UPDOWN:
    for (uint32_t i = 0; i + 1 < n; i++) {
      PUT(s[i]);
      PUT(s[n - 1]);
    }
    for (uint32_t i = n >= 3 ? n - 2 : 0;
         style == ST_PINKY_UPDOWN && i-- > 1;) {
      PUT(s[i]);
      PUT(s[n - 1]);
    }
    if (n == 1) {
      PUT(s[0]);
    }
    break;
  case ST_THUMB_UP:
  case ST_THUMB_UPDOWN:
    for (uint32_t i = 1; i < n; i++) {
      PUT(s[0]);
      PUT(s[i]);
    }
    for (uint32_t i = n >= 2 ? n - 1 : 0;
         style == ST_THUMB_UPDOWN && i-- > 2;) {
      PUT(s[0]);
      PUT(s[i]);
    }
    if (n == 1) {
      PUT(s[0]);
    }
    break;
  case ST_PLAY_ORDER:
    for (uint32_t i = 0; i < n; i++) {
      PUT((uint8_t)i);
    }
    break;
  case ST_CHORD:
    PUT(0); /* every key at once */
    break;
  case ST_RANDOM_OTHER:
  case ST_RANDOM_ONCE:
    for (uint32_t i = 0; i < n; i++) {
      PUT(s[i]);
    }
    shuffle(a, q, m);
    break;
  case -1:
    break;
  default: /* Up; Random draws its own */
    for (uint32_t i = 0; i < n; i++) {
      PUT(s[i]);
    }
    break;
  }
#undef PUT
  a->n_seq = m;
  a->pos = m ? a->pos % m : 0;
  a->dirty = 0;
}

/* a note out for gate frames: a pitch still sounding ends first */
static void arp_play(ARP *a, uint32_t at, uint8_t p, float vel, int64_t gate,
                     uint32_t id, DAW_NOTES *out) {
  for (uint32_t i = 0; i < a->n_on; i++) {
    if (a->on[i].pitch == p) {
      daw_notes_put(out, at, (DAW_NOTE_EVENT){0, p, 0.0f, a->on[i].id});
      a->on[i] = a->on[--a->n_on];
      break;
    }
  }
  if (a->n_on == AR_ON) { /* the oldest ends: room for this one */
    daw_notes_put(out, at,
                  (DAW_NOTE_EVENT){0, a->on[0].pitch, 0.0f, a->on[0].id});
    a->on[0] = a->on[--a->n_on];
  }
  daw_notes_put(out, at, (DAW_NOTE_EVENT){1, p, vel, id});
  a->on[a->n_on++] = (SOUNDING){p, a->now + at + (gate > 0 ? gate : 1), id};
}

/* the sounding notes due by offset `to` ended */
static void arp_offs(ARP *a, uint32_t to, DAW_NOTES *out) {
  for (uint32_t i = 0; i < a->n_on;) {
    if (a->on[i].off <= a->now + to) {
      daw_notes_put(out, (uint32_t)(a->on[i].off - a->now),
                    (DAW_NOTE_EVENT){0, a->on[i].pitch, 0.0f, a->on[i].id});
      a->on[i] = a->on[--a->n_on];
    } else {
      i++;
    }
  }
}

static uint32_t first_off(const ARP *a) {
  int64_t m = INT64_MAX;
  for (uint32_t i = 0; i < a->n_on; i++) {
    m = a->on[i].off < m ? a->on[i].off : m;
  }
  return m == INT64_MAX || m - a->now > UINT32_MAX ? UINT32_MAX
                                                   : (uint32_t)(m - a->now);
}

static void arp_note(ARP *a, uint32_t at, const DAW_NOTE_EVENT *ev,
                     DAW_NOTES *out) {
  const uint8_t p = ev->pitch;
  const int hold = a->v[AR_HOLD] >= 0.5f;
  if (ev->on == 1) {
    const int replaced = hold && a->n_down == 0 && a->n_keys > 0;
    if (replaced) {
      a->n_keys = 0; /* a new chord in place of the one held */
      a->dirty = 1;
    }
    if (!a->down[p]) {
      a->down[p] = 1;
      a->n_down++;
    }
    uint32_t i = 0;
    for (; i < a->n_keys && a->key[i] != p; i++) {
    }
    if (i == a->n_keys && a->n_keys < AR_KEYS) {
      a->key[a->n_keys++] = p;
      a->dirty = 1;
    }
    if (i < a->n_keys) {
      a->kvel[i] = ev->velocity;
      a->kid[i] = ev->id;
    }
    const int fresh = !a->running || replaced || (int)a->v[AR_RETRIG] == 1;
    if (fresh || a->v[AR_VEL_RETRIG] >= 0.5f) {
      a->began = a->now + at;
    }
    if (fresh) {
      a->running = 1;
      a->start = 1;
      a->start_at = at;
      a->pos = a->tstep = a->passes = 0;
    }
  } else if (ev->on == 0) {
    int known = a->down[p];
    if (known) {
      a->down[p] = 0;
      a->n_down--;
    }
    for (uint32_t i = 0; !known && i < a->n_keys; i++) {
      known = a->key[i] == p;
    }
    if (!known) { /* held from before it came in */
      daw_notes_put(out, at, *ev);
      return;
    }
    if (!hold) {
      arp_drop_up(a);
    }
  }
}

/* the step's length and whether it's synced to the map */
typedef struct {
  uint32_t at;
  int64_t len, tick; /* tick -1: not on the map */
} STEP;

static int grid(const ARP *a) {
  return a->v[AR_SYNC] >= 0.5f && a->tr && a->tr->tempo && a->tr->playing;
}

static int64_t rate_ticks(const ARP *a) {
  return daw_mfx_rate_ticks[(int)a->v[AR_RATE] % DAW_MFX_RATES];
}

/* the next step at or after offset t in a block of `frames` (at UINT32_MAX:
 * none in it) */
static STEP next_step(ARP *a, uint32_t t, uint32_t frames) {
  STEP s = {UINT32_MAX, 0, -1};
  if (!a->running) {
    return s;
  }
  if (grid(a)) {
    a->on_map = 1;
    const struct DAW_TEMPO_MAP *m = a->tr->tempo;
    const int64_t f0 = a->tr->frame, L = rate_ticks(a);
    int64_t k = daw_tempo_map_tick(m, f0 + t) / L;
    int64_t f = daw_tempo_map_frame(m, k * L);
    while (f < f0 + t || a->now + (f - f0) == a->last) {
      f = daw_tempo_map_frame(m, ++k * L);
    }
    if (a->start && a->start_at < f - f0) {
      s.at = a->start_at; /* the pattern's first, at the key */
      s.len = f - f0 - a->start_at;
      return s;
    }
    if (f - f0 < frames) {
      s.at = (uint32_t)(f - f0);
      s.len = daw_tempo_map_frame(m, (k + 1) * L) - f;
      s.tick = k * L;
    }
    return s;
  }
  const double period =
      a->v[AR_SYNC] >= 0.5f
          ? (double)rate_ticks(a) * daw_mfx_tick_frames(a->tr, a->rate)
          : (double)a->rate / a->v[AR_FREE];
  if (a->start) {
    a->anchor = a->now + a->start_at;
    a->k = 0;
    a->period = period;
  } else if (period != a->period || a->on_map) {
    /* a new rate, or the song stopped: on from the last step */
    a->anchor = a->last >= 0 ? a->last : a->now + t;
    a->k = 1;
    a->period = period;
    a->on_map = 0;
  }
  int64_t f = a->anchor + (int64_t)(a->k * a->period);
  while (f < a->now + t) {
    f = a->anchor + (int64_t)(++a->k * a->period);
  }
  if (f - a->now < frames) {
    s.at = (uint32_t)(f - a->now);
    s.len = (int64_t)(a->period);
  }
  return s;
}

static void arp_step(ARP *a, const STEP *s, DAW_NOTES *out) {
  const int was_start = a->start;
  a->start = 0;
  a->last = a->now + s->at;
  if (!grid(a)) {
    a->k++;
  }
  if (!was_start && s->tick >= 0 && (int)a->v[AR_RETRIG] == 2 &&
      s->tick % EVERY_TICKS[(int)a->v[AR_EVERY] % EVERY_N] == 0) {
    a->pos = a->tstep = a->passes = 0; /* Retrigger Beat */
  }
  if (a->dirty) {
    arp_build(a);
  }
  if (!a->n_seq) {
    return;
  }
  const int style = (int)a->v[AR_STYLE];
  const int64_t gate = (int64_t)((double)s->len * a->v[AR_GATE] * 0.01);
  const int shift = (int)a->tstep * (int)a->v[AR_DISTANCE];
  const int in_scale = a->v[AR_TMODE] >= 0.5f;
  /* the velocity: the key's, gliding to the target over the decay */
  float frac = 0.0f;
  if (a->v[AR_VEL] >= 0.5f) {
    const double d = a->v[AR_DECAY] * 0.001 * a->rate;
    const double x = d > 0.0 ? (double)(a->now + s->at - a->began) / d : 1.0;
    frac = x > 1.0 ? 1.0f : (float)x;
  }
  const uint32_t idx = (a->pos + (uint32_t)a->v[AR_OFFSET]) % a->n_seq;
  const uint32_t from = style == ST_CHORD    ? 0
                        : style == ST_RANDOM ? daw_mfx_rand(&a->rng) % a->n_keys
                                             : a->seq[idx];
  const uint32_t to = style == ST_CHORD ? a->n_keys : from + 1;
  for (uint32_t i = from; i < to; i++) {
    const int q = daw_mfx_step(a->tr, a->key[i], shift, in_scale);
    if (q >= 0) {
      const float v =
          a->kvel[i] + (a->v[AR_TARGET] / 127.0f - a->kvel[i]) * frac;
      arp_play(a, s->at, (uint8_t)q,
               v < 1.0f / 127.0f ? 1.0f / 127.0f
               : v > 1.0f        ? 1.0f
                                 : v,
               gate, a->kid[i], out);
    }
  }
  if (++a->pos >= a->n_seq) {
    a->pos = 0;
    if (style == ST_RANDOM_OTHER) {
      shuffle(a, a->seq, a->n_seq);
    }
    if (++a->tstep > (uint32_t)a->v[AR_STEPS]) {
      a->tstep = 0;
      const int rep = (int)a->v[AR_REPEATS] + 1;
      if (rep < REPEATS_INF && ++a->passes >= (uint32_t)rep) {
        a->running = 0; /* until a key starts it again */
      }
    }
  }
}

static void arp_process(void *st, const DAW_PROCESS *p) {
  ARP *a = st;
  a->tr = p->transport;
  uint32_t nn = 0, np = 0, t = 0;
  for (;;) {
    /* at the same frame: offs, changes, keys, then the step */
    const uint32_t x_off = first_off(a);
    const uint32_t x_par = np < p->n_params ? p->params[np].offset : UINT32_MAX;
    const uint32_t x_in = nn < p->n_notes ? p->notes[nn].offset : UINT32_MAX;
    const STEP s = next_step(a, t, p->frames);
    uint32_t x = x_off < x_par ? x_off : x_par;
    x = x_in < x ? x_in : x;
    x = s.at < x ? s.at : x;
    if (x >= p->frames) {
      break;
    }
    if (x_off == x || x_par == x || x_in == x) {
      t = x > t ? x : t; /* a step after it, never before */
    }
    if (x_off == x) {
      arp_offs(a, x, p->notes_out);
    } else if (x_par == x) {
      arp_set(a, p->params[np].index, p->params[np].value);
      np++;
    } else if (x_in == x) {
      arp_note(a, x, &p->notes[nn++].ev, p->notes_out);
    } else {
      arp_step(a, &s, p->notes_out);
      t = x + 1;
    }
  }
  for (; np < p->n_params; np++) {
    arp_set(a, p->params[np].index, p->params[np].value);
  }
  a->now += p->frames;
  a->tr = NULL;
}

size_t daw_arp_pattern(const float *params, uint32_t rate, double beats,
                       DAW_ARP_STEP *out, size_t cap) {
  static const uint8_t CHORD[] = {60, 64, 67, 71};
  ARP *a = calloc(1, sizeof *a);
  DAW_TEMPO_MAP m;
  if (!a || !daw_tempo_map_init(&m, daw_tempo_bpm(120000, rate))) {
    free(a);
    return 0;
  }
  const DAW_SETUP setup = {.rate = rate, .max_block = DAW_MAX_BLOCK};
  arp_init(a, &setup, NULL);
  for (uint32_t i = 0; i < AR_PARAMS; i++) {
    arp_set(a, i, params[i]);
  }
  const double per_beat = 60.0 / 120.0 * rate;
  const int64_t total = (int64_t)(beats * per_beat);
  size_t n = 0;
  for (int64_t f = 0; f < total;) {
    const uint32_t k =
        total - f < DAW_MAX_BLOCK ? (uint32_t)(total - f) : DAW_MAX_BLOCK;
    DAW_NOTE_AT in[4];
    uint32_t nin = 0;
    for (uint32_t j = 0; f == 0 && j < sizeof CHORD; j++) {
      in[nin++] = (DAW_NOTE_AT){0, {1, CHORD[j], 0.8f, 0}};
    }
    DAW_TRANSPORT tr;
    daw_transport_at(&tr, &m, rate, f, 1);
    DAW_NOTE_AT o[256];
    DAW_NOTES notes_out = {o, 0, 256};
    const DAW_PROCESS p = {.frames = k,
                           .notes = in,
                           .n_notes = nin,
                           .transport = &tr,
                           .notes_out = &notes_out};
    arp_process(a, &p);
    for (uint32_t j = 0; j < notes_out.n; j++) {
      const double at = (double)(f + o[j].offset) / per_beat;
      if (o[j].ev.on == 1 && n < cap) {
        out[n++] = (DAW_ARP_STEP){o[j].ev.pitch, o[j].ev.velocity, at, -1.0};
      } else if (o[j].ev.on == 0) {
        /* the latest of this pitch's still on */
        for (size_t q = n; q-- > 0;) {
          if (out[q].pitch == o[j].ev.pitch && out[q].length < 0.0) {
            out[q].length = at - out[q].beat;
            break;
          }
        }
      }
    }
    f += k;
  }
  for (size_t q = 0; q < n; q++) {
    out[q].length = out[q].length < 0.0 ? beats - out[q].beat : out[q].length;
  }
  daw_tempo_map_fini(&m);
  free(a);
  return n;
}

static const DAW_PICTURE AR_PICTURES[] = {
    {0, DAW_PICTURE_STEPS, 0, 2, NULL, 0, 0, 0}};

const DAW_DEVICE_TYPE daw_arp_type = {
    .id = "daw.arpeggiator",
    .name = "Arpeggiator",
    .role = DAW_ROLE_MIDI,
    .n_params = AR_PARAMS,
    .params = AR_INFO,
    .size = arp_size,
    .init = arp_init,
    .set_param = arp_set,
    .process = arp_process,
    .groups = AR_GROUPS,
    .n_groups = sizeof AR_GROUPS / sizeof *AR_GROUPS,
    .pictures = AR_PICTURES,
    .n_pictures = sizeof AR_PICTURES / sizeof *AR_PICTURES,
};
