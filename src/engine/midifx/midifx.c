#include "midifx.h"

#include <math.h>
#include <string.h>

#include "engine/scale.h"
#include "engine/tempo.h"

#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG
#define INT DAW_SCALE_INT
#define TOG DAW_SCALE_TOGGLE
#define LIST DAW_SCALE_LIST
#define A DAW_PARAM_AUTOMATE

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

/* --- shared ------------------------------------------------------------- */

const char *const daw_mfx_rate_labels[DAW_MFX_RATES] = {
    "1/1",  "1/2",  "1/2T",  "1/4",  "1/4T",  "1/8",
    "1/8T", "1/16", "1/16T", "1/32", "1/32T", "1/64"};
const int64_t daw_mfx_rate_ticks[DAW_MFX_RATES] = {
    4 * DAW_PPQN,     2 * DAW_PPQN, 4 * DAW_PPQN / 3, DAW_PPQN,
    2 * DAW_PPQN / 3, DAW_PPQN / 2, DAW_PPQN / 3,     DAW_PPQN / 4,
    DAW_PPQN / 6,     DAW_PPQN / 8, DAW_PPQN / 12,    DAW_PPQN / 16};

double daw_mfx_tick_frames(const DAW_TRANSPORT *transport, uint32_t rate) {
  const double bpm = transport && transport->bpm > 0.0 ? transport->bpm : 120.0;
  return (double)rate * 60.0 / (bpm * DAW_PPQN);
}

uint32_t daw_mfx_rand(uint64_t *state) {
  uint64_t x = *state ? *state : 0x9e3779b97f4a7c15ull;
  x ^= x << 13;
  x ^= x >> 7;
  x ^= x << 17;
  *state = x;

  return (uint32_t)(x >> 32);
}

float daw_mfx_unit(uint64_t *state) {
  return (float)(daw_mfx_rand(state) >> 8) * (1.0f / 16777216.0f);
}

int daw_mfx_step(const DAW_TRANSPORT *transport, int p, int steps,
                 int in_scale) {
  if (in_scale && transport && transport->key_scale > 0) {
    return daw_scale_step(transport->key_root, transport->key_scale, p, steps);
  }

  const int q = p + steps;
  return q < 0 || q > 127 ? -1 : q;
}

void daw_mfx_on(DAW_MFX_SOUNDING *mfx_sounding, DAW_NOTES *out, uint32_t at,
                uint8_t pitch, float velocity, uint32_t id) {
  if (mfx_sounding->n[pitch] < UINT8_MAX) {
    mfx_sounding->n[pitch]++;
  }

  mfx_sounding->id[pitch] = id;
  daw_notes_put(out, at, (DAW_NOTE_EVENT){1, pitch, velocity, id});
}

void daw_mfx_off(DAW_MFX_SOUNDING *mfx_sounding, DAW_NOTES *out, uint32_t at,
                 uint8_t pitch, float velocity) {
  if (mfx_sounding->n[pitch] && --mfx_sounding->n[pitch] == 0) {
    daw_notes_put(
        out, at, (DAW_NOTE_EVENT){0, pitch, velocity, mfx_sounding->id[pitch]});
  }
}

int daw_mfx_later(DAW_MFX_LATER_Q *queue, int64_t at, DAW_NOTE_EVENT event,
                  uint8_t src) {
  if (queue->n == DAW_MFX_LATER) {
    return 0;
  }

  queue->ev[queue->n++] = (DAW_MFX_EVENT){at, event, src};
  return 1;
}

static void later_drop(DAW_MFX_LATER_Q *queue, uint32_t i) {
  memmove(&queue->ev[i], &queue->ev[i + 1],
          (queue->n - i - 1) * sizeof(queue->ev[0]));
  queue->n--;
}

int daw_mfx_cancel(DAW_MFX_LATER_Q *queue, uint8_t src, uint8_t pitch) {
  for (uint32_t i = 0; i < queue->n; i++) {
    if (queue->ev[i].ev.on && queue->ev[i].src == src &&
        queue->ev[i].ev.pitch == pitch) {
      later_drop(queue, i);
      return 1;
    }
  }

  return 0;
}

int daw_mfx_next(DAW_MFX_LATER_Q *queue, int64_t to, DAW_MFX_EVENT *event) {
  uint32_t best = queue->n;
  for (uint32_t i = 0; i < queue->n; i++) {
    if (queue->ev[i].at <= to &&
        (best == queue->n || queue->ev[i].at < queue->ev[best].at)) {
      best = i;
    }
  }

  if (best == queue->n) {
    return 0;
  }

  *event = queue->ev[best];
  later_drop(queue, best);
  return 1;
}

void daw_mfx_walk(void *state, const DAW_PROCESS *proc,
                  const DAW_MFX_SPLIT *mfx_split) {
  uint32_t param_count = 0;
  for (uint32_t number = 0; number <= proc->n_notes; number++) {
    const int last = number == proc->n_notes;
    const uint32_t at = last ? proc->frames : proc->notes[number].offset;

    while (param_count < proc->n_params &&
           proc->params[param_count].offset <= at) {
      mfx_split->param(state, proc->params[param_count].index,
                       proc->params[param_count].value);
      param_count++;
    }

    if (mfx_split->due) {
      mfx_split->due(state, last ? (proc->frames ? proc->frames - 1 : 0) : at,
                     proc->notes_out);
    }

    if (!last) {
      mfx_split->note(state, at, &proc->notes[number].ev, proc->notes_out);
    }
  }
}

/* a velocity kept a note on's: never 0 (that's an off to some) */
static float vel_clamp(float value) {
  return value < 1.0f / 127.0f ? 1.0f / 127.0f : value > 1.0f ? 1.0f : value;
}

/* --- daw.chord ------------------------------------------------------------ */

enum {
  CH_SHIFT = 0, /* six */
  CH_VEL = 6,   /* six */
  CH_STRUM = 12,
  CH_TENSION,
  CH_CRESCENDO,
  CH_PARAMS
};

#define CH_NOTES 7 /* the note and its six shifts */

#define SHIFT(number, def)                                                     \
  {(number), "shift " #number, "st", -36, 36, def, INT, NULL, A,               \
   0,        "Shift " #number}
#define CVEL(number)                                                           \
  {6 + (number),  "velocity " #number, "%", 1, 200, 100, LIN, NULL, A, 1,      \
   "Vel " #number}

static const DAW_PARAM_INFO CH_INFO[CH_PARAMS] = {
    SHIFT(1, 7),
    SHIFT(2, 0),
    SHIFT(3, 0),
    SHIFT(4, 0),
    SHIFT(5, 0),
    SHIFT(6, 0),
    CVEL(1),
    CVEL(2),
    CVEL(3),
    CVEL(4),
    CVEL(5),
    CVEL(6),
    {13, "strum", "ms", 0, 400, 0, LIN, NULL, A, 2, NULL},
    {14, "tension", "%", -100, 100, 0, LIN, NULL, A, 2, NULL},
    {15, "crescendo", "%", -100, 100, 0, LIN, NULL, A, 2, "cresc"},
};

static const char *const CH_GROUPS[] = {"Shift", "Velocity", "Strum"};

typedef struct {
  uint32_t rate;
  int64_t now;
  float v[CH_PARAMS];
  /* what each input pitch started (sounding or still to strum) */
  uint8_t out[128][CH_NOTES];
  uint8_t n_out[128];
  DAW_MFX_SOUNDING snd;
  DAW_MFX_LATER_Q later;
} CHORD;

static size_t chord_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(CHORD);
}

static void chord_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  ((CHORD *)state)->rate = setup->rate;
}

static void chord_set(void *state, uint32_t i, float x) {
  if (i < CH_PARAMS) {
    ((CHORD *)state)->v[i] = x;
  }
}

static void chord_release(CHORD *chord, uint32_t at, uint8_t p, float velocity,
                          DAW_NOTES *out) {
  if (!chord->n_out[p] && velocity >= 0.0f) {
    /* held from before it came in */
    daw_notes_put(out, at, (DAW_NOTE_EVENT){0, p, velocity, 0});
    return;
  }

  for (uint32_t j = 0; j < chord->n_out[p]; j++) {
    const uint8_t q = chord->out[p][j];
    if (!daw_mfx_cancel(&chord->later, p, q)) {
      daw_mfx_off(&chord->snd, out, at, q, velocity < 0.0f ? 0.0f : velocity);
    }
  }

  chord->n_out[p] = 0;
}

static void chord_note(void *state, uint32_t at, const DAW_NOTE_EVENT *event,
                       DAW_NOTES *out) {
  CHORD *chord = state;
  const uint8_t pitch = event->pitch;

  if (event->on != 1) {
    if (event->on == 0) {
      chord_release(chord, at, pitch, event->velocity, out);
    }

    return;
  }

  if (chord->n_out[pitch]) {
    chord_release(chord, at, pitch, -1.0f, out); /* the same key again */
  }

  uint8_t q[CH_NOTES];
  float values[CH_NOTES];
  uint32_t count = 0;

  q[count] = pitch;
  values[count++] = event->velocity;

  for (uint32_t k = 0; k < 6; k++) {
    const int s = (int)chord->v[CH_SHIFT + k];
    const int x = pitch + s;
    int dup = s == 0 || x < 0 || x > 127;

    for (uint32_t j = 0; j < count && !dup; j++) {
      dup = q[j] == x;
    }

    if (!dup) {
      q[count] = (uint8_t)x;
      values[count++] = event->velocity * chord->v[CH_VEL + k] * 0.01f;
    }
  }

  /* strummed upwards: low to high */
  for (uint32_t i = 1; i < count; i++) {
    for (uint32_t j = i; j > 0 && q[j - 1] > q[j]; j--) {
      const uint8_t tq = q[j];
      const float tv = values[j];

      q[j] = q[j - 1];
      values[j] = values[j - 1];
      q[j - 1] = tq;
      values[j - 1] = tv;
    }
  }

  const double strum = chord->v[CH_STRUM] * 0.001 * chord->rate;
  const double bend = exp2(-chord->v[CH_TENSION] / 50.0);
  const float cresc = chord->v[CH_CRESCENDO] * 0.01f;

  for (uint32_t j = 0; j < count; j++) {
    const double x = count > 1 ? (double)j / (count - 1) : 0.0;
    const int64_t delay = (int64_t)(strum * pow(x, bend));
    const float velocity = vel_clamp(
        values[j] * (count > 1 ? 1.0f + cresc * ((float)x - 0.5f) : 1.0f));

    chord->out[pitch][chord->n_out[pitch]++] = q[j];
    if (delay <= 0) {
      daw_mfx_on(&chord->snd, out, at, q[j], velocity, event->id);
    }

    else {
      daw_mfx_later(&chord->later, chord->now + at + delay,
                    (DAW_NOTE_EVENT){1, q[j], velocity, event->id}, pitch);
    }
  }
}

static void chord_due(void *state, uint32_t to, DAW_NOTES *out) {
  CHORD *chord = state;
  DAW_MFX_EVENT event;

  while (daw_mfx_next(&chord->later, chord->now + to, &event)) {
    daw_mfx_on(&chord->snd, out, (uint32_t)(event.at - chord->now),
               event.ev.pitch, event.ev.velocity, event.ev.id);
  }
}

static const DAW_MFX_SPLIT CHORD_SPLIT = {chord_set, chord_note, chord_due};

static void chord_process(void *state, const DAW_PROCESS *proc) {
  daw_mfx_walk(state, proc, &CHORD_SPLIT);
  ((CHORD *)state)->now += proc->frames;
}

const DAW_DEVICE_TYPE daw_chord_type = {
    .id = "daw.chord",
    .name = "Chord",
    .role = DAW_ROLE_MIDI,
    .n_params = CH_PARAMS,
    .params = CH_INFO,
    .size = chord_size,
    .init = chord_init,
    .set_param = chord_set,
    .process = chord_process,
    .groups = CH_GROUPS,
    .n_groups = N(CH_GROUPS),
};

/* --- daw.note_length ------------------------------------------------------ */

enum { NL_MODE, NL_LENGTH, NL_SYNC, NL_GATE, NL_TRIGGER, NL_DECAY, NL_PARAMS };

static const char *const NL_MODES[] = {"Time", "Sync"};
static const char *const NL_TRIGGERS[] = {"Note On", "Note Off"};

static const DAW_PARAM_INFO NL_INFO[NL_PARAMS] = {
    {1, "mode", "", 0, 1, 0, LIST, NL_MODES, A, 0, NULL},
    {2, "length", "ms", 1, 10000, 250, LOG, NULL, A, 0, NULL},
    {3, "sync", "", 0, DAW_MFX_RATES - 1, 7, LIST, daw_mfx_rate_labels, A, 0,
     NULL},
    {4, "gate", "%", 1, 400, 100, LIN, NULL, A, 0, NULL},
    {5, "trigger", "", 0, 1, 0, LIST, NL_TRIGGERS, A, 1, NULL},
    {6, "decay", "ms", 0, 10000, 0, LIN, NULL, A, 1, NULL},
};

static const char *const NL_GROUPS[] = {"Length", "Trigger"};

typedef struct {
  uint32_t rate;
  int64_t now;
  float v[NL_PARAMS];
  const DAW_TRANSPORT *tr; /* the block's, while it processes */
  int64_t off_at[128];     /* -1: not sounding */
  int64_t held_at[128];    /* Note Off's: when its key went down, -1 up */
  float held_vel[128];
  uint32_t held_id[128], id[128]; /* a key's id down, a sounding one's */
} LEN;

static size_t len_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(LEN);
}

static void len_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)data;
  LEN *note_len = state;

  note_len->rate = setup->rate;
  for (int i = 0; i < 128; i++) {
    note_len->off_at[i] = note_len->held_at[i] = -1;
  }
}

static void len_set(void *state, uint32_t i, float x) {
  if (i < NL_PARAMS) {
    ((LEN *)state)->v[i] = x;
  }
}

static int64_t len_frames(const LEN *note_len) {
  const double base =
      note_len->v[NL_MODE] >= 0.5f
          ? (double)daw_mfx_rate_ticks[(int)note_len->v[NL_SYNC]] *
                daw_mfx_tick_frames(note_len->tr, note_len->rate)
          : note_len->v[NL_LENGTH] * 0.001 * note_len->rate;
  const int64_t count = (int64_t)(base * note_len->v[NL_GATE] * 0.01);
  return count > 0 ? count : 1;
}

static void len_play(LEN *note_len, uint32_t at, uint8_t p, float velocity,
                     uint32_t id, DAW_NOTES *out) {
  if (note_len->off_at[p] >= 0) {
    /* sounding: ended, played again */
    daw_notes_put(out, at, (DAW_NOTE_EVENT){0, p, 0.0f, note_len->id[p]});
  }

  daw_notes_put(out, at, (DAW_NOTE_EVENT){1, p, velocity, id});
  note_len->id[p] = id;
  note_len->off_at[p] = note_len->now + at + len_frames(note_len);
}

static void len_note(void *state, uint32_t at, const DAW_NOTE_EVENT *event,
                     DAW_NOTES *out) {
  LEN *note_len = state;
  const uint8_t pitch = event->pitch;
  const int on_off = note_len->v[NL_TRIGGER] >= 0.5f;

  if (event->on == 1) {
    if (on_off) {
      note_len->held_at[pitch] = note_len->now + at;
      note_len->held_vel[pitch] = event->velocity;
      note_len->held_id[pitch] = event->id;
    }

    else {
      len_play(note_len, at, pitch, event->velocity, event->id, out);
    }
  }

  else if (event->on == 0 && !on_off && note_len->off_at[pitch] < 0) {
    daw_notes_put(out, at, *event); /* held from before it came in */
  }

  else if (event->on == 0 && on_off && note_len->held_at[pitch] >= 0) {
    /* Note Off: played as the key comes up, softer the longer it was
     * held (its decay) */
    const double held = (double)(note_len->now + at - note_len->held_at[pitch]);
    const double decay = note_len->v[NL_DECAY] * 0.001 * note_len->rate;
    const double factor = decay > 0.0 ? 1.0 - held / decay : 1.0;

    note_len->held_at[pitch] = -1;
    if (factor > 0.0) {
      len_play(note_len, at, pitch,
               vel_clamp((float)(note_len->held_vel[pitch] * factor)),
               note_len->held_id[pitch], out);
    }
  }
}

static void len_due(void *state, uint32_t to, DAW_NOTES *out) {
  LEN *note_len = state;
  const int64_t end = note_len->now + to;

  for (int p = 0; p < 128; p++) {
    if (note_len->off_at[p] >= 0 && note_len->off_at[p] <= end) {
      daw_notes_put(out, (uint32_t)(note_len->off_at[p] - note_len->now),
                    (DAW_NOTE_EVENT){0, (uint8_t)p, 0.0f, note_len->id[p]});
      note_len->off_at[p] = -1;
    }
  }
}

static const DAW_MFX_SPLIT LEN_SPLIT = {len_set, len_note, len_due};

static void len_process(void *state, const DAW_PROCESS *proc) {
  LEN *note_len = state;
  note_len->tr = proc->transport;
  daw_mfx_walk(state, proc, &LEN_SPLIT);
  note_len->now += proc->frames;
  note_len->tr = NULL;
}

const DAW_DEVICE_TYPE daw_note_length_type = {
    .id = "daw.note_length",
    .name = "Note Length",
    .role = DAW_ROLE_MIDI,
    .n_params = NL_PARAMS,
    .params = NL_INFO,
    .size = len_size,
    .init = len_init,
    .set_param = len_set,
    .process = len_process,
    .groups = NL_GROUPS,
    .n_groups = N(NL_GROUPS),
};

/* --- what the pitch movers share: Pitch, Random, Scale -------------------
 * a note's on turned into another pitch (or none), its off after it */

/* map's "dropped": its off goes too */
#define MOVED_DROPPED (-2)

typedef struct {
  int16_t map[128]; /* the pitch an input's on became, -1 none */
  DAW_MFX_SOUNDING snd;
} MOVED;

static void moved_init(MOVED *moved) {
  for (int i = 0; i < 128; i++) {
    moved->map[i] = -1;
  }
}

/* an on into q (-1: dropped), an off where its on went */
static void moved_note(MOVED *moved, uint32_t at, const DAW_NOTE_EVENT *event,
                       int q, DAW_NOTES *out) {
  const uint8_t pitch = event->pitch;
  if (event->on > 1) {
    return;
  }

  if (moved->map[pitch] >= 0) {
    /* its last on ends (an off, or the same key) */
    daw_mfx_off(&moved->snd, out, at, (uint8_t)moved->map[pitch],
                event->on ? 0.0f : event->velocity);
  }

  else if (!event->on && moved->map[pitch] == -1) {
    /* held from before it came in */
    daw_notes_put(out, at, *event);
  }

  moved->map[pitch] = -1;
  if (event->on && q >= 0 && q <= 127) {
    moved->map[pitch] = (int16_t)q;
    daw_mfx_on(&moved->snd, out, at, (uint8_t)q, event->velocity, event->id);
  }

  else if (event->on) {
    moved->map[pitch] = MOVED_DROPPED;
  }
}

/* --- daw.pitch ------------------------------------------------------------ */

enum { PI_PITCH, PI_SCALE, PI_LOWEST, PI_RANGE, PI_MODE, PI_PARAMS };

static const char *const PI_MODES[] = {"Block", "Fold", "Limit"};

static const DAW_PARAM_INFO PI_INFO[PI_PARAMS] = {
    {1, "pitch", "st", -48, 48, 0, INT, NULL, A, 0, NULL},
    {2, "use scale", "", 0, 1, 0, TOG, NULL, A, 0, "scale"},
    {3, "lowest", "", 0, 127, 0, INT, NULL, A, 1, NULL},
    {4, "range", "st", 0, 127, 127, INT, NULL, A, 1, NULL},
    {5, "mode", "", 0, 2, 0, LIST, PI_MODES, A, 1, NULL},
};

static const char *const PI_GROUPS[] = {"Pitch", "Range"};

typedef struct {
  float v[PI_PARAMS];
  const DAW_TRANSPORT *tr;
  MOVED m;
} PITCH;

static size_t pitch_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(PITCH);
}

static void pitch_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)setup;
  (void)data;
  moved_init(&((PITCH *)state)->m);
}

static void pitch_set(void *state, uint32_t i, float x) {
  if (i < PI_PARAMS) {
    ((PITCH *)state)->v[i] = x;
  }
}

/* q kept in [lo, hi] as the mode says: dropped (-1), moved by octaves,
 * or held at the edge */
static int pitch_range(int q, int lo, int hi, int mode) {
  if (q >= lo && q <= hi) {
    return q;
  }

  if (mode == 0) {
    return -1;
  }

  if (mode == 1 && hi - lo >= 11) {
    while (q > hi) {
      q -= 12;
    }

    while (q < lo) {
      q += 12;
    }

    return q;
  }

  return q < lo ? lo : hi;
}

static void pitch_note(void *state, uint32_t at, const DAW_NOTE_EVENT *event,
                       DAW_NOTES *out) {
  PITCH *x = state;
  int q = -1;

  if (event->on == 1) {
    const int steps = (int)x->v[PI_PITCH];
    const int scale = x->v[PI_SCALE] >= 0.5f;

    q = daw_mfx_step(x->tr, event->pitch, steps, scale);
    if (q < 0) {
      q = event->pitch + steps; /* past the keys: the range sees it */
    }

    const int lo = (int)x->v[PI_LOWEST];
    const int hi =
        lo + (int)x->v[PI_RANGE] > 127 ? 127 : lo + (int)x->v[PI_RANGE];

    q = pitch_range(q, lo, hi, (int)x->v[PI_MODE]);
  }

  moved_note(&x->m, at, event, q, out);
}

static const DAW_MFX_SPLIT PITCH_SPLIT = {pitch_set, pitch_note, NULL};

static void pitch_process(void *state, const DAW_PROCESS *proc) {
  ((PITCH *)state)->tr = proc->transport;
  daw_mfx_walk(state, proc, &PITCH_SPLIT);
  ((PITCH *)state)->tr = NULL;
}

const DAW_DEVICE_TYPE daw_pitch_type = {
    .id = "daw.pitch",
    .name = "Pitch",
    .role = DAW_ROLE_MIDI,
    .n_params = PI_PARAMS,
    .params = PI_INFO,
    .size = pitch_size,
    .init = pitch_init,
    .set_param = pitch_set,
    .process = pitch_process,
    .groups = PI_GROUPS,
    .n_groups = N(PI_GROUPS),
};

/* --- daw.random ----------------------------------------------------------- */

enum {
  RN_CHANCE,
  RN_CHOICES,
  RN_INTERVAL,
  RN_SIGN,
  RN_MODE,
  RN_SCALE,
  RN_PARAMS
};

static const char *const RN_SIGNS[] = {"Add", "Sub", "Bi"};
static const char *const RN_MODES[] = {"Random", "Alt"};

static const DAW_PARAM_INFO RN_INFO[RN_PARAMS] = {
    {1, "chance", "%", 0, 100, 50, LIN, NULL, A, 0, NULL},
    {2, "choices", "", 1, 24, 1, INT, NULL, A, 0, NULL},
    {3, "interval", "st", 1, 24, 12, INT, NULL, A, 0, NULL},
    {4, "sign", "", 0, 2, 0, LIST, RN_SIGNS, A, 0, NULL},
    {5, "mode", "", 0, 1, 0, LIST, RN_MODES, A, 0, NULL},
    {6, "use scale", "", 0, 1, 0, TOG, NULL, A, 0, "scale"},
};

typedef struct {
  float v[RN_PARAMS];
  const DAW_TRANSPORT *tr;
  uint64_t rng;
  uint32_t alt; /* Alt's next choice */
  MOVED m;
} RANDOM;

static size_t random_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(RANDOM);
}

static void random_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)setup;
  (void)data;
  RANDOM *random = state;

  random->rng = 0x2545f4914f6cdd1dull;
  moved_init(&random->m);
}

static void random_set(void *state, uint32_t i, float x) {
  if (i < RN_PARAMS) {
    ((RANDOM *)state)->v[i] = x;
  }
}

static void random_note(void *state, uint32_t at, const DAW_NOTE_EVENT *event,
                        DAW_NOTES *out) {
  RANDOM *random = state;
  int q = event->pitch;

  if (event->on == 1 &&
      daw_mfx_unit(&random->rng) < random->v[RN_CHANCE] * 0.01f) {
    const uint32_t choices = (uint32_t)random->v[RN_CHOICES];
    const uint32_t c =
        1 + (random->v[RN_MODE] >= 0.5f ? random->alt++ % choices
                                        : daw_mfx_rand(&random->rng) % choices);
    int steps = (int)c * (int)random->v[RN_INTERVAL];
    const int sign = (int)random->v[RN_SIGN];

    if (sign == 1 || (sign == 2 && (daw_mfx_rand(&random->rng) & 1))) {
      steps = -steps;
    }

    q = daw_mfx_step(random->tr, event->pitch, steps,
                     random->v[RN_SCALE] >= 0.5f);
    q = q < 0 ? event->pitch : q; /* past the keys: left alone */
  }

  moved_note(&random->m, at, event, q, out);
}

static const DAW_MFX_SPLIT RANDOM_SPLIT = {random_set, random_note, NULL};

static void random_process(void *state, const DAW_PROCESS *proc) {
  ((RANDOM *)state)->tr = proc->transport;
  daw_mfx_walk(state, proc, &RANDOM_SPLIT);
  ((RANDOM *)state)->tr = NULL;
}

const DAW_DEVICE_TYPE daw_random_type = {
    .id = "daw.random",
    .name = "Random",
    .role = DAW_ROLE_MIDI,
    .n_params = RN_PARAMS,
    .params = RN_INFO,
    .size = random_size,
    .init = random_init,
    .set_param = random_set,
    .process = random_process,
};

/* --- daw.scale ------------------------------------------------------------ */

enum {
  SC_CURRENT,
  SC_BASE,
  SC_SCALE,
  SC_SNAP,
  SC_TRANSPOSE,
  SC_FOLD,
  SC_LOWEST,
  SC_RANGE,
  SC_PARAMS
};

static const char *const SC_KEYS[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                      "F#", "G",  "G#", "A",  "A#", "B"};
/* scale.c's daw_scales, by name (tests/midifx_test.c holds them alike) */
static const char *const SC_SCALES[DAW_SCALES] = {"Chromatic",
                                                  "Major",
                                                  "Minor",
                                                  "Dorian",
                                                  "Mixolydian",
                                                  "Lydian",
                                                  "Phrygian",
                                                  "Locrian",
                                                  "Harmonic Minor",
                                                  "Melodic Minor",
                                                  "Major Pentatonic",
                                                  "Minor Pentatonic",
                                                  "Blues",
                                                  "Whole Tone",
                                                  "Diminished"};
static const char *const SC_SNAPS[] = {"Nearest", "Up", "Down"};

static const DAW_PARAM_INFO SC_INFO[SC_PARAMS] = {
    {1, "use current scale", "", 0, 1, 1, TOG, NULL, A, 0, "current"},
    {2, "base", "", 0, 11, 0, LIST, SC_KEYS, A, 0, NULL},
    {3, "scale", "", 0, DAW_SCALES - 1, 1, LIST, SC_SCALES, A, 0, NULL},
    {4, "snap", "", 0, 2, 0, LIST, SC_SNAPS, A, 0, NULL},
    {5, "transpose", "st", -36, 36, 0, INT, NULL, A, 1, "transp"},
    {6, "fold", "", 0, 1, 0, TOG, NULL, A, 1, NULL},
    {7, "lowest", "", 0, 127, 0, INT, NULL, A, 2, NULL},
    {8, "range", "st", 0, 127, 127, INT, NULL, A, 2, NULL},
};

static const char *const SC_GROUPS[] = {"Scale", "Transpose", "Range"};

typedef struct {
  float v[SC_PARAMS];
  const DAW_TRANSPORT *tr;
  MOVED m;
} SCALE;

static size_t scale_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(SCALE);
}

static void scale_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)setup;
  (void)data;
  moved_init(&((SCALE *)state)->m);
}

static void scale_set(void *state, uint32_t i, float x) {
  if (i < SC_PARAMS) {
    ((SCALE *)state)->v[i] = x;
  }
}

static void scale_note(void *state, uint32_t at, const DAW_NOTE_EVENT *event,
                       DAW_NOTES *out) {
  SCALE *x = state;
  int q = event->pitch;
  const int lo = (int)x->v[SC_LOWEST];
  const int hi = lo + (int)x->v[SC_RANGE];

  if (event->on == 1 && q >= lo && q <= hi) {
    /* past the range: as it is */
    const int cur = x->v[SC_CURRENT] >= 0.5f;
    const int root = cur ? (x->tr ? x->tr->key_root : 0) : (int)x->v[SC_BASE];
    const int scale =
        cur ? (x->tr ? x->tr->key_scale : 0) : (int)x->v[SC_SCALE];
    static const int DIR[] = {0, 1, -1};
    const int s = daw_scale_snap(root, scale, q, DIR[(int)x->v[SC_SNAP] % 3]);

    q = (s < 0 ? q : s) + (int)x->v[SC_TRANSPOSE];
    if (x->v[SC_FOLD] >= 0.5f) {
      /* never more than a tritone away */
      q += q - event->pitch > 6 ? -12 : q - event->pitch < -6 ? 12 : 0;
    }
  }

  moved_note(&x->m, at, event, q, out);
}

static const DAW_MFX_SPLIT SCALE_SPLIT = {scale_set, scale_note, NULL};

static void scale_process(void *state, const DAW_PROCESS *proc) {
  ((SCALE *)state)->tr = proc->transport;
  daw_mfx_walk(state, proc, &SCALE_SPLIT);
  ((SCALE *)state)->tr = NULL;
}

const DAW_DEVICE_TYPE daw_scale_fx_type = {
    .id = "daw.scale",
    .name = "Scale",
    .role = DAW_ROLE_MIDI,
    .n_params = SC_PARAMS,
    .params = SC_INFO,
    .size = scale_size,
    .init = scale_init,
    .set_param = scale_set,
    .process = scale_process,
    .groups = SC_GROUPS,
    .n_groups = N(SC_GROUPS),
};

/* --- daw.velocity --------------------------------------------------------- */

enum {
  VE_DRIVE,
  VE_COMPAND,
  VE_RANDOM,
  VE_OUT_HI,
  VE_OUT_LO,
  VE_LOWEST,
  VE_RANGE,
  VE_MODE,
  VE_OPERATION,
  VE_PARAMS
};

static const char *const VE_MODES[] = {"Clip", "Gate", "Fixed"};
static const char *const VE_OPS[] = {"Velocity", "Rel. Vel.", "Both"};

static const DAW_PARAM_INFO VE_INFO[VE_PARAMS] = {
    {1, "drive", "", -64, 64, 0, INT, NULL, A, 0, NULL},
    {2, "compand", "", -64, 64, 0, INT, NULL, A, 0, "comp"},
    {3, "random", "", 0, 64, 0, INT, NULL, A, 0, NULL},
    {4, "out hi", "", 1, 127, 127, INT, NULL, A, 1, NULL},
    {5, "out low", "", 1, 127, 1, INT, NULL, A, 1, NULL},
    {6, "lowest", "", 1, 127, 1, INT, NULL, A, 2, NULL},
    {7, "range", "", 0, 127, 127, INT, NULL, A, 2, NULL},
    {8, "mode", "", 0, 2, 0, LIST, VE_MODES, A, 2, NULL},
    {9, "operation", "", 0, 2, 0, LIST, VE_OPS, A, 2, "op"},
};

static const char *const VE_GROUPS[] = {"Curve", "Out", "In"};

typedef struct {
  float v[VE_PARAMS];
  uint64_t rng;
  uint8_t gated[128]; /* an on Gate dropped: its off too */
} VELO;

static size_t velo_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(VELO);
}

static void velo_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)setup;
  (void)data;
  ((VELO *)state)->rng = 0x5851f42d4c957f2dull;
}

static void velo_set(void *state, uint32_t i, float x) {
  if (i < VE_PARAMS) {
    ((VELO *)state)->v[i] = x;
  }
}

/* x (1..127) through the curve, -1 gated (gate: whether Gate may drop it) */
static float velo_curve(VELO *velo, float x, int gate) {
  const float *values = velo->v;
  const float lo = values[VE_LOWEST];
  const float hi =
      lo + values[VE_RANGE] > 127.0f ? 127.0f : lo + values[VE_RANGE];
  const int mode = (int)values[VE_MODE];

  if (mode == 2) {
    return values[VE_OUT_HI];
  }

  if (x < lo || x > hi) {
    if (mode == 1 && gate) {
      return -1.0f;
    }

    x = x < lo ? lo : hi;
  }

  double n = hi > lo ? (x - lo) / (hi - lo) : 1.0;
  n = pow(n, exp2(-values[VE_DRIVE] / 32.0)); /* > 0 louder */
  const double compand = values[VE_COMPAND] / 64.0;

  if (compand > 0.0) {
    /* expanded: away from the middle */
    const double s = n < 0.5 ? 2.0 * n * n : 1.0 - 2.0 * (1.0 - n) * (1.0 - n);
    n += compand * (s - n);
  }

  else if (compand < 0.0) {
    /* compressed: towards it */
    const double s = n < 0.5 ? sqrt(n * 0.5) : 1.0 - sqrt((1.0 - n) * 0.5);
    n += -compand * (s - n);
  }

  float y =
      values[VE_OUT_LO] + (float)n * (values[VE_OUT_HI] - values[VE_OUT_LO]);
  if (values[VE_RANDOM] > 0.0f) {
    y += (daw_mfx_unit(&velo->rng) * 2.0f - 1.0f) * values[VE_RANDOM];
  }

  return y < 1.0f ? 1.0f : y > 127.0f ? 127.0f : y;
}

static void velo_note(void *state, uint32_t at, const DAW_NOTE_EVENT *event,
                      DAW_NOTES *out) {
  VELO *velo = state;
  DAW_NOTE_EVENT incoming = *event;
  const int op = (int)velo->v[VE_OPERATION];

  if (event->on == 1) {
    velo->gated[event->pitch] = 0;
    if (op != 1) {
      const float y = velo_curve(velo, event->velocity * 127.0f, 1);
      if (y < 0.0f) {
        velo->gated[event->pitch] = 1;
        return;
      }

      incoming.velocity = y / 127.0f;
    }
  }

  else if (event->on == 0) {
    if (velo->gated[event->pitch]) {
      velo->gated[event->pitch] = 0;
      return;
    }

    if (op != 0 && event->velocity > 0.0f) {
      /* a release velocity it has */
      incoming.velocity =
          velo_curve(velo, event->velocity * 127.0f, 0) / 127.0f;
    }
  }

  daw_notes_put(out, at, incoming);
}

static const DAW_MFX_SPLIT VELO_SPLIT = {velo_set, velo_note, NULL};

static void velo_process(void *state, const DAW_PROCESS *proc) {
  daw_mfx_walk(state, proc, &VELO_SPLIT);
}

const DAW_DEVICE_TYPE daw_velocity_type = {
    .id = "daw.velocity",
    .name = "Velocity",
    .role = DAW_ROLE_MIDI,
    .n_params = VE_PARAMS,
    .params = VE_INFO,
    .size = velo_size,
    .init = velo_init,
    .set_param = velo_set,
    .process = velo_process,
    .groups = VE_GROUPS,
    .n_groups = N(VE_GROUPS),
};

/* --- daw.notes: the plan's merge ------------------------------------------ */

static size_t notes_size(const DAW_SETUP *setup) {
  (void)setup;
  return 1;
}

static void notes_init(void *state, const DAW_SETUP *setup, const void *data) {
  (void)state, (void)setup, (void)data;
}

static void notes_set(void *state, uint32_t i, float x) {
  (void)state, (void)i, (void)x;
}

static void notes_process(void *state, const DAW_PROCESS *proc) {
  (void)state;
  for (uint32_t i = 0; i < proc->n_notes; i++) {
    daw_notes_put(proc->notes_out, proc->notes[i].offset, proc->notes[i].ev);
  }
}

const DAW_DEVICE_TYPE daw_notes_type = {
    .id = "daw.notes",
    .name = "Notes",
    .role = DAW_ROLE_MIDI,
    .size = notes_size,
    .init = notes_init,
    .set_param = notes_set,
    .process = notes_process,
};
