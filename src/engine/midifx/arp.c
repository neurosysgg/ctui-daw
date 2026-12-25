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

static size_t arp_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(ARP);
}

static void arp_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  ARP *arp = state;

  arp->rate = setup->rate;
  arp->last = -1;
  arp->rng = 0x9e3779b97f4a7c15ull;
}

/* the keys no longer down out of the pattern (Hold let go) */
static void arp_drop_up(ARP *arp) {
  uint32_t count = 0;
  for (uint32_t i = 0; i < arp->n_keys; i++) {
    if (arp->down[arp->key[i]]) {
      arp->kvel[count] = arp->kvel[i];
      arp->kid[count] = arp->kid[i];
      arp->key[count++] = arp->key[i];
    }
  }

  arp->dirty |= count != arp->n_keys;
  arp->n_keys = count;

  if (!count) {
    arp->running = arp->start = 0;
  }
}

static void arp_set(void *state, uint32_t i, float x) {
  ARP *arp = state;
  if (i >= AR_PARAMS) {
    return;
  }

  const float was = arp->v[i];
  arp->v[i] = x;

  if (i == AR_STYLE && was != x) {
    arp->dirty = 1;
  }

  else if (i == AR_HOLD && x < 0.5f) {
    arp_drop_up(arp);
  }
}

static void shuffle(ARP *arp, uint8_t *bytes, uint32_t len) {
  for (uint32_t i = len; i > 1; i--) {
    const uint32_t j = daw_mfx_rand(&arp->rng) % i;
    const uint8_t swapped = bytes[i - 1];

    bytes[i - 1] = bytes[j];
    bytes[j] = swapped;
  }
}

/* the style's order over the keys (indices into key[]) */
static void arp_build(ARP *arp) {
  const uint32_t n_keys = arp->n_keys;
  uint8_t bytes[AR_KEYS];
  uint8_t color[AR_KEYS];

  for (uint32_t i = 0; i < n_keys; i++) {
    /* by pitch, low first */
    uint32_t j = i;
    for (; j > 0 && arp->key[bytes[j - 1]] > arp->key[i]; j--) {
      bytes[j] = bytes[j - 1];
    }

    bytes[j] = (uint8_t)i;
  }

  uint32_t count = 0;
  uint8_t *q = arp->seq;
#define PUT(x) (q[count++] = (x))
  /* the outside in: low, high, next low, next high ... */
  uint32_t nc = 0;

  for (uint32_t lo = 0, hi = n_keys; lo < hi;) {
    color[nc++] = bytes[lo++];
    if (lo < hi) {
      color[nc++] = bytes[--hi];
    }
  }

  const int style = (int)arp->v[AR_STYLE];
  switch (n_keys ? style : -1) {
  case ST_DOWN:
    for (uint32_t i = n_keys; i-- > 0;) {
      PUT(bytes[i]);
    }

    break;
  case ST_UPDOWN: /* the ends once */
    for (uint32_t i = 0; i < n_keys; i++) {
      PUT(bytes[i]);
    }

    for (uint32_t i = n_keys - 1; i-- > 1;) {
      PUT(bytes[i]);
    }

    break;
  case ST_UP_AND_DOWN: /* the ends twice */
    for (uint32_t i = 0; i < n_keys; i++) {
      PUT(bytes[i]);
    }

    for (uint32_t i = n_keys; i-- > 0;) {
      PUT(bytes[i]);
    }

    break;
  case ST_DOWNUP:
  case ST_DOWN_AND_UP:
    for (uint32_t i = n_keys; i-- > 0;) {
      PUT(bytes[i]);
    }

    if (style == ST_DOWNUP) {
      for (uint32_t i = 1; i + 1 < n_keys; i++) {
        PUT(bytes[i]);
      }
    }

    else {
      for (uint32_t i = 0; i < n_keys; i++) {
        PUT(bytes[i]);
      }
    }

    break;
  case ST_CONVERGE:
    for (uint32_t i = 0; i < nc; i++) {
      PUT(color[i]);
    }

    break;
  case ST_DIVERGE:
    for (uint32_t i = nc; i-- > 0;) {
      PUT(color[i]);
    }

    break;
  case ST_CON_DIVERGE:
    for (uint32_t i = 0; i < nc; i++) {
      PUT(color[i]);
    }

    for (uint32_t i = nc - 1; i-- > 1;) {
      PUT(color[i]);
    }

    break;
  case ST_PINKY_UP:
  case ST_PINKY_UPDOWN:
    for (uint32_t i = 0; i + 1 < n_keys; i++) {
      PUT(bytes[i]);
      PUT(bytes[n_keys - 1]);
    }

    for (uint32_t i = n_keys >= 3 ? n_keys - 2 : 0;
         style == ST_PINKY_UPDOWN && i-- > 1;) {
      PUT(bytes[i]);
      PUT(bytes[n_keys - 1]);
    }

    if (n_keys == 1) {
      PUT(bytes[0]);
    }

    break;
  case ST_THUMB_UP:
  case ST_THUMB_UPDOWN:
    for (uint32_t i = 1; i < n_keys; i++) {
      PUT(bytes[0]);
      PUT(bytes[i]);
    }

    for (uint32_t i = n_keys >= 2 ? n_keys - 1 : 0;
         style == ST_THUMB_UPDOWN && i-- > 2;) {
      PUT(bytes[0]);
      PUT(bytes[i]);
    }

    if (n_keys == 1) {
      PUT(bytes[0]);
    }

    break;
  case ST_PLAY_ORDER:
    for (uint32_t i = 0; i < n_keys; i++) {
      PUT((uint8_t)i);
    }

    break;
  case ST_CHORD:
    PUT(0); /* every key at once */
    break;
  case ST_RANDOM_OTHER:
  case ST_RANDOM_ONCE:
    for (uint32_t i = 0; i < n_keys; i++) {
      PUT(bytes[i]);
    }

    shuffle(arp, q, count);
    break;
  case -1:
    break;
  default: /* Up; Random draws its own */
    for (uint32_t i = 0; i < n_keys; i++) {
      PUT(bytes[i]);
    }

    break;
  }
#undef PUT
  arp->n_seq = count;
  arp->pos = count ? arp->pos % count : 0;
  arp->dirty = 0;
}

/* a note out for gate frames: a pitch still sounding ends first */
static void arp_play(ARP *arp, uint32_t at, uint8_t pitch, float velocity,
                     int64_t gate, uint32_t id, DAW_NOTES *out) {
  for (uint32_t i = 0; i < arp->n_on; i++) {
    if (arp->on[i].pitch == pitch) {
      daw_notes_put(out, at, (DAW_NOTE_EVENT){0, pitch, 0.0f, arp->on[i].id});
      arp->on[i] = arp->on[--arp->n_on];
      break;
    }
  }

  if (arp->n_on == AR_ON) {
    /* the oldest ends: room for this one */
    daw_notes_put(out, at,
                  (DAW_NOTE_EVENT){0, arp->on[0].pitch, 0.0f, arp->on[0].id});
    arp->on[0] = arp->on[--arp->n_on];
  }

  daw_notes_put(out, at, (DAW_NOTE_EVENT){1, pitch, velocity, id});
  arp->on[arp->n_on++] =
      (SOUNDING){pitch, arp->now + at + (gate > 0 ? gate : 1), id};
}

/* the sounding notes due by offset `to` ended */
static void arp_offs(ARP *arp, uint32_t to, DAW_NOTES *out) {
  for (uint32_t i = 0; i < arp->n_on;) {
    if (arp->on[i].off <= arp->now + to) {
      daw_notes_put(out, (uint32_t)(arp->on[i].off - arp->now),
                    (DAW_NOTE_EVENT){0, arp->on[i].pitch, 0.0f, arp->on[i].id});
      arp->on[i] = arp->on[--arp->n_on];
    }

    else {
      i++;
    }
  }
}

static uint32_t first_off(const ARP *arp) {
  int64_t count = INT64_MAX;
  for (uint32_t i = 0; i < arp->n_on; i++) {
    count = arp->on[i].off < count ? arp->on[i].off : count;
  }

  return count == INT64_MAX || count - arp->now > UINT32_MAX
             ? UINT32_MAX
             : (uint32_t)(count - arp->now);
}

static void arp_note(ARP *arp, uint32_t at, const DAW_NOTE_EVENT *event,
                     DAW_NOTES *out) {
  const uint8_t pitch = event->pitch;
  const int hold = arp->v[AR_HOLD] >= 0.5f;

  if (event->on == 1) {
    const int replaced = hold && arp->n_down == 0 && arp->n_keys > 0;
    if (replaced) {
      arp->n_keys = 0; /* a new chord in place of the one held */
      arp->dirty = 1;
    }

    if (!arp->down[pitch]) {
      arp->down[pitch] = 1;
      arp->n_down++;
    }

    uint32_t i = 0;
    for (; i < arp->n_keys && arp->key[i] != pitch; i++) {
    }

    if (i == arp->n_keys && arp->n_keys < AR_KEYS) {
      arp->key[arp->n_keys++] = pitch;
      arp->dirty = 1;
    }

    if (i < arp->n_keys) {
      arp->kvel[i] = event->velocity;
      arp->kid[i] = event->id;
    }

    const int fresh = !arp->running || replaced || (int)arp->v[AR_RETRIG] == 1;
    if (fresh || arp->v[AR_VEL_RETRIG] >= 0.5f) {
      arp->began = arp->now + at;
    }

    if (fresh) {
      arp->running = 1;
      arp->start = 1;
      arp->start_at = at;
      arp->pos = arp->tstep = arp->passes = 0;
    }
  }

  else if (event->on == 0) {
    int known = arp->down[pitch];
    if (known) {
      arp->down[pitch] = 0;
      arp->n_down--;
    }

    for (uint32_t i = 0; !known && i < arp->n_keys; i++) {
      known = arp->key[i] == pitch;
    }

    if (!known) {
      /* held from before it came in */
      daw_notes_put(out, at, *event);
      return;
    }

    if (!hold) {
      arp_drop_up(arp);
    }
  }
}

/* the step's length and whether it's synced to the map */
typedef struct {
  uint32_t at;
  int64_t len, tick; /* tick -1: not on the map */
} STEP;

static int grid(const ARP *arp) {
  return arp->v[AR_SYNC] >= 0.5f && arp->tr && arp->tr->tempo &&
         arp->tr->playing;
}

static int64_t rate_ticks(const ARP *arp) {
  return daw_mfx_rate_ticks[(int)arp->v[AR_RATE] % DAW_MFX_RATES];
}

/* the next step at or after `offset` in a block of `frames` (at UINT32_MAX:
 * none in it) */
static STEP next_step(ARP *arp, uint32_t offset, uint32_t frames) {
  STEP step = {UINT32_MAX, 0, -1};
  if (!arp->running) {
    return step;
  }

  if (grid(arp)) {
    arp->on_map = 1;
    const struct DAW_TEMPO_MAP *tempo_map = arp->tr->tempo;
    const int64_t f0 = arp->tr->frame;
    const int64_t ticks = rate_ticks(arp);
    int64_t idx = daw_tempo_map_tick(tempo_map, f0 + offset) / ticks;
    int64_t frame = daw_tempo_map_frame(tempo_map, idx * ticks);

    while (frame < f0 + offset || arp->now + (frame - f0) == arp->last) {
      frame = daw_tempo_map_frame(tempo_map, ++idx * ticks);
    }

    if (arp->start && arp->start_at < frame - f0) {
      step.at = arp->start_at; /* the pattern's first, at the key */
      step.len = frame - f0 - arp->start_at;
      return step;
    }

    if (frame - f0 < frames) {
      step.at = (uint32_t)(frame - f0);
      step.len = daw_tempo_map_frame(tempo_map, (idx + 1) * ticks) - frame;
      step.tick = idx * ticks;
    }

    return step;
  }

  const double period =
      arp->v[AR_SYNC] >= 0.5f
          ? (double)rate_ticks(arp) * daw_mfx_tick_frames(arp->tr, arp->rate)
          : (double)arp->rate / arp->v[AR_FREE];
  if (arp->start) {
    arp->anchor = arp->now + arp->start_at;
    arp->k = 0;
    arp->period = period;
  }

  else if (period != arp->period || arp->on_map) {
    /* a new rate, or the song stopped: on from the last step */
    arp->anchor = arp->last >= 0 ? arp->last : arp->now + offset;
    arp->k = 1;
    arp->period = period;
    arp->on_map = 0;
  }

  int64_t frame = arp->anchor + (int64_t)(arp->k * arp->period);
  while (frame < arp->now + offset) {
    frame = arp->anchor + (int64_t)(++arp->k * arp->period);
  }

  if (frame - arp->now < frames) {
    step.at = (uint32_t)(frame - arp->now);
    step.len = (int64_t)(arp->period);
  }

  return step;
}

static void arp_step(ARP *arp, const STEP *step, DAW_NOTES *out) {
  const int was_start = arp->start;
  arp->start = 0;
  arp->last = arp->now + step->at;

  if (!grid(arp)) {
    arp->k++;
  }

  if (!was_start && step->tick >= 0 && (int)arp->v[AR_RETRIG] == 2 &&
      step->tick % EVERY_TICKS[(int)arp->v[AR_EVERY] % EVERY_N] == 0) {
    arp->pos = arp->tstep = arp->passes = 0; /* Retrigger Beat */
  }

  if (arp->dirty) {
    arp_build(arp);
  }

  if (!arp->n_seq) {
    return;
  }

  const int style = (int)arp->v[AR_STYLE];
  const int64_t gate = (int64_t)((double)step->len * arp->v[AR_GATE] * 0.01);
  const int shift = (int)arp->tstep * (int)arp->v[AR_DISTANCE];
  const int in_scale = arp->v[AR_TMODE] >= 0.5f;
  /* the velocity: the key's, gliding to the target over the decay */
  float frac = 0.0f;

  if (arp->v[AR_VEL] >= 0.5f) {
    const double d = arp->v[AR_DECAY] * 0.001 * arp->rate;
    const double x =
        d > 0.0 ? (double)(arp->now + step->at - arp->began) / d : 1.0;

    frac = x > 1.0 ? 1.0f : (float)x;
  }

  const uint32_t idx = (arp->pos + (uint32_t)arp->v[AR_OFFSET]) % arp->n_seq;
  const uint32_t from = style == ST_CHORD ? 0
                        : style == ST_RANDOM
                            ? daw_mfx_rand(&arp->rng) % arp->n_keys
                            : arp->seq[idx];
  const uint32_t to = style == ST_CHORD ? arp->n_keys : from + 1;

  for (uint32_t i = from; i < to; i++) {
    const int q = daw_mfx_step(arp->tr, arp->key[i], shift, in_scale);
    if (q >= 0) {
      const float value =
          arp->kvel[i] + (arp->v[AR_TARGET] / 127.0f - arp->kvel[i]) * frac;
      arp_play(arp, step->at, (uint8_t)q,
               value < 1.0f / 127.0f ? 1.0f / 127.0f
               : value > 1.0f        ? 1.0f
                                     : value,
               gate, arp->kid[i], out);
    }
  }

  if (++arp->pos >= arp->n_seq) {
    arp->pos = 0;
    if (style == ST_RANDOM_OTHER) {
      shuffle(arp, arp->seq, arp->n_seq);
    }

    if (++arp->tstep > (uint32_t)arp->v[AR_STEPS]) {
      arp->tstep = 0;
      const int repeats = (int)arp->v[AR_REPEATS] + 1;

      if (repeats < REPEATS_INF && ++arp->passes >= (uint32_t)repeats) {
        arp->running = 0; /* until a key starts it again */
      }
    }
  }
}

static void arp_process(void *state, const DAW_PROCESS *proc) {
  ARP *arp = state;
  arp->tr = proc->transport;
  uint32_t number = 0;
  uint32_t param_count = 0;
  uint32_t offset = 0;

  for (;;) {
    /* at the same frame: offs, changes, keys, then the step */
    const uint32_t x_off = first_off(arp);
    const uint32_t x_par = param_count < proc->n_params
                               ? proc->params[param_count].offset
                               : UINT32_MAX;
    const uint32_t x_in =
        number < proc->n_notes ? proc->notes[number].offset : UINT32_MAX;
    const STEP step = next_step(arp, offset, proc->frames);
    uint32_t x = x_off < x_par ? x_off : x_par;

    x = x_in < x ? x_in : x;
    x = step.at < x ? step.at : x;

    if (x >= proc->frames) {
      break;
    }

    if (x_off == x || x_par == x || x_in == x) {
      offset = x > offset ? x : offset; /* a step after it, never before */
    }

    if (x_off == x) {
      arp_offs(arp, x, proc->notes_out);
    }

    else if (x_par == x) {
      arp_set(arp, proc->params[param_count].index,
              proc->params[param_count].value);
      param_count++;
    }

    else if (x_in == x) {
      arp_note(arp, x, &proc->notes[number++].ev, proc->notes_out);
    }

    else {
      arp_step(arp, &step, proc->notes_out);
      offset = x + 1;
    }
  }

  for (; param_count < proc->n_params; param_count++) {
    arp_set(arp, proc->params[param_count].index,
            proc->params[param_count].value);
  }

  arp->now += proc->frames;
  arp->tr = NULL;
}

size_t daw_arp_pattern(const float *params, uint32_t rate, double beats,
                       DAW_ARP_STEP *out, size_t cap) {
  static const uint8_t CHORD[] = {60, 64, 67, 71};
  ARP *arp = calloc(1, sizeof *arp);
  DAW_TEMPO_MAP tempo_map;

  if (!arp || !daw_tempo_map_init(&tempo_map, daw_tempo_bpm(120000, rate))) {
    free(arp);
    return 0;
  }

  const DAW_SETUP setup = {.rate = rate, .max_block = DAW_MAX_BLOCK};
  arp_init(arp, &setup, NULL);

  for (uint32_t i = 0; i < AR_PARAMS; i++) {
    arp_set(arp, i, params[i]);
  }

  const double per_beat = 60.0 / 120.0 * rate;
  const int64_t total = (int64_t)(beats * per_beat);
  size_t count = 0;

  for (int64_t frame = 0; frame < total;) {
    const uint32_t part = total - frame < DAW_MAX_BLOCK
                              ? (uint32_t)(total - frame)
                              : DAW_MAX_BLOCK;
    DAW_NOTE_AT in[4];
    uint32_t nin = 0;

    for (uint32_t j = 0; frame == 0 && j < sizeof CHORD; j++) {
      in[nin++] = (DAW_NOTE_AT){0, {1, CHORD[j], 0.8f, 0}};
    }

    DAW_TRANSPORT transport;
    daw_transport_at(&transport, &tempo_map, rate, frame, 1);

    DAW_NOTE_AT notes[256];
    DAW_NOTES notes_out = {notes, 0, 256};
    const DAW_PROCESS proc = {.frames = part,
                              .notes = in,
                              .n_notes = nin,
                              .transport = &transport,
                              .notes_out = &notes_out};

    arp_process(arp, &proc);
    for (uint32_t j = 0; j < notes_out.n; j++) {
      const double at = (double)(frame + notes[j].offset) / per_beat;
      if (notes[j].ev.on == 1 && count < cap) {
        out[count++] =
            (DAW_ARP_STEP){notes[j].ev.pitch, notes[j].ev.velocity, at, -1.0};
      }

      else if (notes[j].ev.on == 0) {
        /* the latest of this pitch's still on */
        for (size_t q = count; q-- > 0;) {
          if (out[q].pitch == notes[j].ev.pitch && out[q].length < 0.0) {
            out[q].length = at - out[q].beat;
            break;
          }
        }
      }
    }

    frame += part;
  }

  for (size_t q = 0; q < count; q++) {
    out[q].length = out[q].length < 0.0 ? beats - out[q].beat : out[q].length;
  }

  daw_tempo_map_fini(&tempo_map);
  free(arp);
  return count;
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
