#include "sampler_device.h"

#include <string.h>

#include "fx/gain.h"
#include "fx/zdf.h"
#include "synth/adsr.h"
#include "synth/pitch.h"
#include "synth/sampler.h"
#include "synth/smooth.h"

#include "cr.h"
#include "engine/model.h"
#include "engine/stream.h"
#include "voice_expr.h"

#define N(a) (uint32_t)(sizeof(a) / sizeof((a)[0]))

/* --- the parameters ---------------------------------------------------- */

enum { G_PITCH, G_AMP, G_FILTER, G_VOICE, G_SAMPLE };

static const char *const GROUPS[] = {"Pitch", "Amp", "Filter", "Voice",
                                     "Sample"};
static const char *const FILTERS[] = {"off", "low", "band", "high"};

#define A DAW_PARAM_AUTOMATE
#define LIN DAW_SCALE_LINEAR
#define LOG DAW_SCALE_LOG

/* the ids are what projects store: never renumbered */
static const DAW_PARAM_INFO PARAMS[SMP_PARAMS] = {
    {1, "transpose", "st", -48, 48, 0, DAW_SCALE_INT, NULL, A, G_PITCH,
     "transp"},
    {2, "fine", "ct", -100, 100, 0, LIN, NULL, A, G_PITCH, NULL},
    {3, "bend range", "st", 0, 24, 2, DAW_SCALE_INT, NULL, A, G_PITCH, "bend"},
    {4, "attack", "ms", 0.5f, 10000, 0.5f, LOG, NULL, A, G_AMP, NULL},
    {5, "decay", "ms", 1, 30000, 1000, LOG, NULL, A, G_AMP, NULL},
    {6, "sustain", "", 0, 1, 1, LIN, NULL, A, G_AMP, NULL},
    {7, "release", "ms", 1, 10000, 60, LOG, NULL, A, G_AMP, NULL},
    {8, "velocity", "", 0, 1, 1, LIN, NULL, A, G_AMP, "vel"},
    {9, "volume", "dB", -48, 12, 0, LIN, NULL, A, G_AMP, NULL},
    {10, "filter mode", "", 0, 3, 0, DAW_SCALE_LIST, FILTERS, A, G_FILTER,
     "mode"},
    {11, "cutoff", "Hz", 20, 20000, 20000, LOG, NULL, A, G_FILTER, NULL},
    {12, "res", "", 0, 1, 0.1f, LIN, NULL, A, G_FILTER, NULL},
    {13, "voices", "", 1, SAMPLER_VOICES, 32, DAW_SCALE_INT, NULL, A, G_VOICE,
     NULL},
    {14, "pitch bend", "", -1, 1, 0, LIN, NULL, A | DAW_PARAM_HIDDEN, G_PITCH,
     NULL},
    {15, "reverse", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_SAMPLE, NULL},
    {16, "invert", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_SAMPLE, NULL},
    {17, "swap sides", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_SAMPLE,
     "swap"},
    {18, "mono", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_SAMPLE, NULL},
    {19, "normalize", "", 0, 1, 0, DAW_SCALE_TOGGLE, NULL, A, G_SAMPLE, "norm"},
    {20, "fade in", "ms", 0, 2000, 0, LIN, NULL, A, G_SAMPLE, NULL},
    {21, "fade out", "ms", 0, 2000, 0, LIN, NULL, A, G_SAMPLE, NULL},
};

static int smoothed(uint32_t i) {
  return i == SMP_FINE || i == SMP_VOLUME || i == SMP_CUTOFF || i == SMP_RES ||
         i == SMP_BEND || i == SMP_SUSTAIN;
}

/* --- the state --------------------------------------------------------- */

#define SMOOTH_MS 20
#define CHOKE_MS 5.0f /* a choked voice's release */
/* the window's frames: a period at the largest step, the cubic's three */
#define WINDOW (SAMPLER_CR * 64 + 4)

typedef struct {
  const DAW_REGION *r; /* NULL: free */
  int note;
  int held;       /* its key down: a sustain loop goes round */
  int choked;     /* releasing fast */
  uint32_t age;   /* when it started: older ones are stolen first */
  uint64_t pos;   /* Q32, in the sample's frames (reversed: from its end) */
  int reversed;   /* taken at its start */
  uint64_t first; /* the frame it started on: a fade in counts from it */
  double semis;   /* from its root: key tracking, transpose, tune */
  uint64_t step;
  double step_of; /* the semitones step is of (NaN: none yet) */
  int slot;       /* its streaming slot past the head, -1 none */
  float gl, gr;   /* volume, pan, velocity */
  UDSP_ADSR amp;
  UDSP_ZDF filter[2];
  DAW_VOICE_EXPR ex; /* its note's expressions (m7) */
} SVOICE;

typedef struct {
  uint32_t rate;
  int live;
  const DAW_KEYMAP *map;
  DAW_STREAMS *streams; /* the host's, NULL: streamed samples' heads only */
  float p[SMP_PARAMS];
  UDSP_SMOOTH sm[SMP_PARAMS];
  SVOICE v[SAMPLER_VOICES];
  uint64_t playing; /* bit i: v[i] has a region */
  uint32_t clock;
  uint32_t rng;
  uint8_t velocity[128];        /* each key's last note on: release triggers */
  uint8_t turn[DAW_KEYMAP_MAX]; /* round robin: notes each region answered */
  uint32_t pos;                 /* into the control period */
  uint32_t on_id;               /* the note on starting voices: its id */
  int started;
  DAW_CR_RAMP volume;
  DAW_MEMO volume_db;
  float mix[DAW_MAX_BLOCK * 2];
  float window[WINDOW * 2];
  float out[SAMPLER_CR * 2], ch[2][SAMPLER_CR], env[SAMPLER_CR];
} SAMPLER;

static float val(const SAMPLER *s, uint32_t i) {
  return smoothed(i) ? s->sm[i].value : s->p[i];
}

static float db_gain(float db) {
  return (float)udsp_exp2(db * (3.321928094887362 / 20.0));
}

/* a draw in [0, 1): xorshift32, seeded alike in every instance */
static float draw(SAMPLER *s) {
  uint32_t x = s->rng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  s->rng = x;
  return (float)(x >> 8) * (1.0f / 16777216.0f);
}

/* the volume knob's gain: mostly what it was the period before */
static float volume_gain(SAMPLER *s) {
  const float db = val(s, SMP_VOLUME);
  if (!daw_memo_hit(&s->volume_db, db)) {
    s->volume_db.y = db_gain(db);
  }
  return s->p[SMP_INVERT] >= 0.5f ? -(float)s->volume_db.y
                                  : (float)s->volume_db.y;
}

static size_t sampler_size(const DAW_SETUP *s) {
  (void)s;
  return sizeof(SAMPLER);
}

static void voice_envelope(const SAMPLER *s, SVOICE *v) {
  udsp_adsr_set(&v->amp, s->p[SMP_ATTACK], s->p[SMP_DECAY], val(s, SMP_SUSTAIN),
                v->choked ? CHOKE_MS : s->p[SMP_RELEASE], s->rate);
}

static void sampler_init(void *st, const DAW_SETUP *setup, const void *data) {
  SAMPLER *s = st;
  s->rate = setup->rate;
  s->map = data;
  s->streams = setup->host ? setup->host->streams : NULL;
  for (int i = 0; i < SAMPLER_VOICES; i++) {
    s->v[i].slot = -1;
  }
  s->rng = 0x2545f491u;
  daw_memo_clear(&s->volume_db);
  const uint32_t frames = s->rate * SMOOTH_MS / 1000;
  for (uint32_t i = 0; i < SMP_PARAMS; i++) {
    s->p[i] = PARAMS[i].def;
    udsp_smooth_init(&s->sm[i], PARAMS[i].def, frames);
  }
  s->pos = SAMPLER_CR;
}

/* --- control: every SAMPLER_CR frames ---------------------------------- */

static void voice_control(SAMPLER *s, SVOICE *v) {
  const DAW_SAMPLE *smp = v->r->sample;
  const double semis = v->semis + s->p[SMP_TRANSPOSE] +
                       val(s, SMP_FINE) / 100.0 +
                       (double)val(s, SMP_BEND) * s->p[SMP_BEND_RANGE] +
                       daw_vex(&v->ex, DAW_EXPR_PITCH);
  if (semis != v->step_of) {
    v->step = udsp_sampler_step_q32(semis, smp->rate, s->rate);
    v->step_of = semis;
  }
  const int mode = (int)s->p[SMP_FILTER_MODE];
  if (mode != SMP_FILTER_OFF) {
    float cut = val(s, SMP_CUTOFF);
    const float up = daw_vex_cutoff(&v->ex); /* the note's timbre */
    if (up != 0.0f) {
      cut = (float)(cut * udsp_exp2(up / 12.0));
      cut = cut < 20000.0f ? cut : 20000.0f;
    }
    for (int c = 0; c < 2; c++) {
      udsp_zdf_set(&v->filter[c], cut, val(s, SMP_RES),
                   (UDSP_ZDF_MODE)(mode - SMP_FILTER_LOW), s->rate);
    }
  }
}

static void control(SAMPLER *s) {
  if (s->started) {
    for (uint32_t p = 0; p < SMP_PARAMS; p++) {
      if (udsp_smooth_settled(&s->sm[p])) {
        continue;
      }
      udsp_smooth_skip(&s->sm[p], SAMPLER_CR);
      if (p == SMP_SUSTAIN) {
        /* a voice started later takes it from voice_envelope() */
        for (uint64_t m = s->playing; m; m &= m - 1) {
          s->v[__builtin_ctzll(m)].amp.sustain = s->sm[p].value;
        }
      }
    }
    daw_cr_next(&s->volume, SAMPLER_CR);
  } else {
    daw_cr_set(&s->volume, volume_gain(s), 0);
    s->started = 1;
  }
  s->pos = 0;
  daw_cr_to(&s->volume, volume_gain(s), 0, SAMPLER_CR);
  for (uint64_t m = s->playing; m; m &= m - 1) {
    SVOICE *v = &s->v[__builtin_ctzll(m)];
    daw_vex_step(&v->ex);
    voice_control(s, v);
  }
}

/* --- voices ------------------------------------------------------------ */

/* the frames in memory a reversed voice mirrors: to its region's end */
static uint64_t mirror_of(const DAW_REGION *r) {
  const uint64_t n = r->sample->frame_count;
  return r->end && r->end < n ? r->end : n;
}

/* where a voice's sample ends: its region's end, the head's when it
 * isn't streamed (or got no slot), else the file's once the reader found
 * it; reversed, at the region's offset */
static uint64_t voice_end(const SAMPLER *s, const SVOICE *v) {
  const DAW_REGION *r = v->r;
  if (v->reversed) {
    return mirror_of(r) - r->offset;
  }
  uint64_t n = r->sample->frame_count;
  if (r->sample->streamed && v->slot >= 0) {
    n = daw_stream_length(s->streams, v->slot);
  }
  return r->end && r->end < n ? r->end : n;
}

/* the loop goes round now: always, or while the key is down -- inside
 * what's in memory (a streamed sample's loop past its head plays on) */
static int looping(const SVOICE *v) {
  const DAW_REGION *r = v->r;
  const uint64_t n = r->sample->frame_count;
  return r->loop_end > r->loop_start && r->loop_end <= n &&
         (!r->end || r->loop_end <= r->end) &&
         (r->loop_mode == DAW_LOOP_CONTINUOUS ||
          (r->loop_mode == DAW_LOOP_SUSTAIN && v->held));
}

/* the loop, in the frames the voice counts */
static uint64_t loop_from(const SVOICE *v) {
  return v->reversed ? mirror_of(v->r) - v->r->loop_end : v->r->loop_start;
}

static uint64_t loop_to(const SVOICE *v) {
  return v->reversed ? mirror_of(v->r) - v->r->loop_start : v->r->loop_end;
}

static void voice_free(SAMPLER *s, SVOICE *v) {
  if (v->slot >= 0) {
    daw_stream_release(s->streams, v->slot);
    v->slot = -1;
  }
  v->r = NULL;
  s->playing &= ~(1ull << (v - s->v));
}

/* a voice for a new note: a free one, the quietest released one, else
 * the oldest; within the voices knob (those past it finish) */
static SVOICE *voice_for(SAMPLER *s) {
  const int n = (int)s->p[SMP_VOICES];
  SVOICE *released = NULL, *oldest = NULL;
  for (int i = 0; i < n; i++) {
    SVOICE *v = &s->v[i];
    if (!v->r) {
      return v;
    }
    if (!v->held || v->choked) {
      released = !released || v->amp.value < released->amp.value ? v : released;
    } else if (!oldest || v->age < oldest->age) {
      oldest = v;
    }
  }
  return released ? released : oldest;
}

/* voices off by group stopped fast (every voice for group 0 with all) */
static void choke(SAMPLER *s, uint32_t group, int all) {
  for (int i = 0; (group || all) && i < SAMPLER_VOICES; i++) {
    SVOICE *v = &s->v[i];
    if (v->r && (all || v->r->off_by == group) && !v->choked) {
      v->choked = 1;
      v->held = 0;
      voice_envelope(s, v);
      udsp_adsr_gate(&v->amp, 0);
    }
  }
}

static void voice_start(SAMPLER *s, const DAW_REGION *r, int note, int vel) {
  const int reversed = s->p[SMP_REVERSE] >= 0.5f;
  if (!r->sample || !r->sample->frames || (r->end && r->offset >= r->end) ||
      ((!r->sample->streamed || reversed) &&
       r->offset >= r->sample->frame_count)) {
    return;
  }
  if (s->pos == SAMPLER_CR) {
    control(s);
  }
  choke(s, r->group, 0);
  SVOICE *v = voice_for(s);
  if (!v) {
    return;
  }
  /* a stolen voice starts afresh: a steal is a click either way, and
   * this one is short (its attack from where the new envelope is) */
  voice_free(s, v);
  memset(v, 0, sizeof(*v));
  v->slot = -1;
  /* past its head from the first note on: the head buys the reader the
   * time it takes */
  if (r->sample->streamed && s->streams && !reversed) {
    v->slot = daw_stream_claim(s->streams, r->sample, r->sample->frame_count);
  }
  v->r = r;
  daw_vex_start(&v->ex, r->trigger == DAW_TRIGGER_ATTACK ? s->on_id : 0,
                daw_vex_steps(s->rate, SAMPLER_CR));
  s->playing |= 1ull << (v - s->v);
  v->step_of = NAN;
  v->note = note;
  v->held = r->trigger == DAW_TRIGGER_ATTACK;
  v->age = ++s->clock;
  v->reversed = reversed;
  v->first = reversed ? 0 : r->offset;
  v->pos = v->first << 32;
  v->semis = (double)(note - r->root) * r->keytrack / 100.0 + r->transpose +
             r->tune / 100.0;
  /* velocity: its square (a level that feels even), scaled by how much
   * the region and the knob let it */
  const float x = (float)vel / 127.0f;
  const float track = r->amp_veltrack * s->p[SMP_VELOCITY];
  float g = (1.0f - track + track * x * x) * db_gain(r->volume);
  if (s->p[SMP_NORMALIZE] >= 0.5f && r->sample->peak > 1e-5f) {
    g /= r->sample->peak;
  }
  udsp_pan_gains(r->pan, UDSP_PAN_BALANCE, &v->gl, &v->gr);
  v->gl *= g;
  v->gr *= g;
  udsp_zdf_reset(&v->filter[0]);
  udsp_zdf_reset(&v->filter[1]);
  voice_envelope(s, v);
  udsp_adsr_gate(&v->amp, 1);
  voice_control(s, v);
}

static int answers(const DAW_REGION *r, int note, int vel, DAW_TRIGGER t) {
  return r->trigger == t && note >= r->lokey && note <= r->hikey &&
         vel >= r->lovel && vel <= r->hivel;
}

/* a note's expression (m7) to the voices playing it */
static void sampler_ctl(void *st, const DAW_CTL_EVENT *ev) {
  SAMPLER *s = st;
  for (uint64_t m = s->playing; m; m &= m - 1) {
    SVOICE *v = &s->v[__builtin_ctzll(m)];
    if (daw_vex_take(&v->ex, ev) == 2) {
      voice_control(s, v); /* there from now */
    }
  }
}

static void sampler_note(void *st, const DAW_NOTE_EVENT *ev) {
  SAMPLER *s = st;
  if (!s->map) {
    return;
  }
  const int note = ev->pitch & 127;
  if (ev->on == DAW_NOTE_CHOKE) {
    choke(s, 0, 1);
    return;
  }
  if (ev->on) {
    int vel = (int)(ev->velocity * 127.0f + 0.5f);
    vel = vel < 1 ? 1 : (vel > 127 ? 127 : vel);
    s->velocity[note] = (uint8_t)vel;
    s->on_id = ev->id;
    const float rnd = draw(s);
    for (size_t i = 0; i < s->map->n_regions; i++) {
      const DAW_REGION *r = &s->map->regions[i];
      if (!answers(r, note, vel, DAW_TRIGGER_ATTACK)) {
        continue;
      }
      /* sfizz's round robin: a count per region of the notes it took */
      const uint32_t len =
          r->seq_length < 1 ? 1 : (r->seq_length > 255 ? 255 : r->seq_length);
      const uint32_t turn = s->turn[i] % len;
      s->turn[i] = (uint8_t)((turn + 1) % len);
      if (turn + 1 == r->seq_position && rnd >= r->lorand && rnd < r->hirand) {
        voice_start(s, r, note, vel);
      }
    }
    return;
  }
  for (int i = 0; i < SAMPLER_VOICES; i++) {
    SVOICE *v = &s->v[i];
    if (v->r && v->held && v->note == note) {
      v->held = 0;
      if (v->r->loop_mode != DAW_LOOP_ONE_SHOT) {
        udsp_adsr_gate(&v->amp, 0);
      }
    }
  }
  const int vel = s->velocity[note] ? s->velocity[note] : 64;
  for (size_t i = 0; i < s->map->n_regions; i++) {
    const DAW_REGION *r = &s->map->regions[i];
    if (answers(r, note, vel, DAW_TRIGGER_RELEASE)) {
      voice_start(s, r, note, vel);
    }
  }
}

/* --- parameters -------------------------------------------------------- */

static void sampler_set(void *st, uint32_t i, float x) {
  SAMPLER *s = st;
  s->p[i] = x;
  if (smoothed(i)) {
    if (s->live) {
      udsp_smooth_to(&s->sm[i], x);
    } else {
      udsp_smooth_init(&s->sm[i], x, s->sm[i].frames);
    }
  }
  switch (i) {
  case SMP_ATTACK:
  case SMP_DECAY:
  case SMP_RELEASE:
    for (int k = 0; k < SAMPLER_VOICES; k++) {
      voice_envelope(s, &s->v[k]);
    }
    break;
  default:
    break;
  }
}

/* --- rendering --------------------------------------------------------- */

/* the window: count frames from first (one before the voice's position)
 * at ch channels, a loop unrolled, nothing past the end or before the
 * start; a streamed sample's frames past its head from its slot */
static void fill(SAMPLER *s, const SVOICE *v, int64_t first, uint64_t count,
                 float *w) {
  const DAW_REGION *r = v->r;
  const DAW_SAMPLE *smp = r->sample;
  const uint32_t ch = smp->channels;
  const uint64_t end = voice_end(s, v), head = smp->frame_count;
  const int loop = looping(v);
  const uint64_t len = r->loop_end - r->loop_start;
  const int64_t have = (int64_t)(end < head ? end : head);
  uint64_t k = 0;
  /* a run at a time: frames before the start, in memory, past the end
   * (or the head), each up to where the next kind begins */
  while (k < count) {
    int64_t i = first + (int64_t)k;
    if (loop && i >= (int64_t)r->loop_end) {
      i = (int64_t)(r->loop_start + ((uint64_t)i - r->loop_start) % len);
    }
    if (i >= (int64_t)head && v->slot >= 0 && !loop) {
      break; /* the rest from the ring */
    }
    int64_t stop = i < 0 ? 0 : (i < have ? have : INT64_MAX);
    if (loop && i < (int64_t)r->loop_end && (int64_t)r->loop_end < stop) {
      stop = (int64_t)r->loop_end;
    }
    if (i >= have && v->slot >= 0 && !loop && i < (int64_t)head) {
      stop = (int64_t)head;
    }
    const uint64_t n =
        (uint64_t)(stop - i) < count - k ? (uint64_t)(stop - i) : count - k;
    float *dst = w + k * ch;
    if (i < 0 || i >= have) {
      memset(dst, 0, n * ch * sizeof(float));
    } else {
      memcpy(dst, smp->frames + (uint64_t)i * ch, n * ch * sizeof(float));
    }
    k += n;
  }
  if (k < count) {
    const uint64_t from = (uint64_t)(first + (int64_t)k);
    daw_stream_fetch(s->streams, v->slot, from, (uint32_t)(count - k),
                     w + k * ch);
    for (uint64_t j = k; j < count; j++) {
      if ((uint64_t)(first + (int64_t)j) >= end) {
        memset(w + j * ch, 0, ch * sizeof(float));
      }
    }
  }
}

/* the same, reversed: only what's in memory, frames from its end */
static void fill_reversed(const SVOICE *v, int64_t first, uint64_t count,
                          float *w) {
  const DAW_REGION *r = v->r;
  const uint32_t ch = r->sample->channels;
  const int64_t last = (int64_t)mirror_of(r) - 1;
  const int64_t stop = (int64_t)(mirror_of(r) - r->offset);
  const int loop = looping(v);
  const int64_t from = loop ? (int64_t)loop_from(v) : 0;
  const int64_t to = loop ? (int64_t)loop_to(v) : 0;
  for (uint64_t k = 0; k < count; k++) {
    int64_t i = first + (int64_t)k;
    if (loop && i >= to) {
      i = from + (i - from) % (to - from);
    }
    float *dst = w + k * ch;
    if (i < 0 || i >= stop) {
      memset(dst, 0, ch * sizeof(float));
    } else {
      memcpy(dst, r->sample->frames + (uint64_t)(last - i) * ch,
             ch * sizeof(float));
    }
  }
}

/* the sample's sides and fades on s->out, k frames from Q32 position
 * pos: the fades in the sample's own frames, so they pitch with it */
static void sample_fx(SAMPLER *s, const SVOICE *v, uint64_t pos, uint32_t k) {
  const DAW_SAMPLE *smp = v->r->sample;
  if (s->p[SMP_SWAP] >= 0.5f) {
    for (uint32_t i = 0; i < k; i++) {
      const float l = s->out[2 * i];
      s->out[2 * i] = s->out[2 * i + 1];
      s->out[2 * i + 1] = l;
    }
  }
  if (s->p[SMP_MONO] >= 0.5f) {
    for (uint32_t i = 0; i < k; i++) {
      s->out[2 * i] = s->out[2 * i + 1] =
          0.5f * (s->out[2 * i] + s->out[2 * i + 1]);
    }
  }
  const double in = s->p[SMP_FADE_IN] * 0.001 * smp->rate;
  const double out = s->p[SMP_FADE_OUT] * 0.001 * smp->rate;
  const uint64_t end = voice_end(s, v);
  if (in <= 0.0 && (out <= 0.0 || end == UINT64_MAX)) {
    return;
  }
  const double one = 1.0 / 4294967296.0;
  for (uint32_t i = 0; i < k; i++) {
    const double p = (double)(pos + i * v->step) * one;
    double g = 1.0;
    if (in > 0.0 && p - (double)v->first < in) {
      g = (p - (double)v->first) / in;
    }
    if (out > 0.0 && end != UINT64_MAX && (double)end - p < out) {
      const double e = ((double)end - p) / out;
      g *= e > 0.0 ? e : 0.0;
    }
    s->out[2 * i] *= (float)g;
    s->out[2 * i + 1] *= (float)g;
  }
}

/* k frames of voice v into s->out (stereo) and added to mix */
static void voice_render(SAMPLER *s, SVOICE *v, float *mix, uint32_t k) {
  const DAW_REGION *r = v->r;
  const uint32_t ch = r->sample->channels;
  const uint64_t idx = v->pos >> 32;
  const uint64_t wpos = (1ull << 32) | (v->pos & 0xffffffffull);
  const uint64_t count = udsp_resample_window(wpos, v->step, k);
  if (v->reversed) {
    fill_reversed(v, (int64_t)idx - 1, count, s->window);
  } else {
    fill(s, v, (int64_t)idx - 1, count, s->window);
  }
  const uint64_t before = v->pos;
  const uint64_t after =
      udsp_resample_cubic(s->window, ch, wpos, v->step, s->out, k);
  v->pos += after - wpos;
  if (looping(v)) {
    /* round again, keeping the frame before the position inside the
     * loop (the cubic reads one back) */
    const uint64_t len = r->loop_end - r->loop_start;
    while ((v->pos >> 32) >= loop_to(v) + 1) {
      v->pos -= len << 32;
    }
  }
  sample_fx(s, v, before, k);

  if ((int)s->p[SMP_FILTER_MODE] != SMP_FILTER_OFF) {
    for (uint32_t i = 0; i < k; i++) {
      s->ch[0][i] = s->out[2 * i];
      s->ch[1][i] = s->out[2 * i + 1];
    }
    udsp_zdf_mono(&v->filter[0], s->ch[0], k);
    udsp_zdf_mono(&v->filter[1], s->ch[1], k);
    for (uint32_t i = 0; i < k; i++) {
      s->out[2 * i] = s->ch[0][i];
      s->out[2 * i + 1] = s->ch[1][i];
    }
  }

  udsp_adsr_render(&v->amp, s->env, k);
  const float pg = daw_vex_gain(&v->ex); /* the note's pressure */
  const float gl = v->gl * pg, gr = v->gr * pg;
  for (uint32_t i = 0; i < k; i++) {
    mix[2 * i] += s->out[2 * i] * s->env[i] * gl;
    mix[2 * i + 1] += s->out[2 * i + 1] * s->env[i] * gr;
  }
  if (udsp_adsr_idle(&v->amp) ||
      (!looping(v) && (v->pos >> 32) >= voice_end(s, v))) {
    voice_free(s, v);
  }
}

static void sampler_render(void *st, float *io, uint32_t frames) {
  SAMPLER *s = st;
  for (uint32_t at = 0; at < frames;) {
    if (s->pos == SAMPLER_CR) {
      control(s);
    }
    const uint32_t left = SAMPLER_CR - s->pos;
    const uint32_t k = frames - at < left ? frames - at : left;
    if (!s->playing) {
      /* what the mix times the volume would be: +0 */
      memset(io + 2 * at, 0, 2 * k * sizeof(float));
      s->pos += k;
      at += k;
      continue;
    }
    float *mix = s->mix + 2 * at;
    memset(mix, 0, 2 * k * sizeof(float));
    /* lowest first, the order the mix adds them in */
    for (uint64_t m = s->playing; m; m &= m - 1) {
      voice_render(s, &s->v[__builtin_ctzll(m)], mix, k);
    }
    for (uint32_t i = 0; i < k; i++) {
      const float g = daw_cr_at(&s->volume, s->pos + i);
      io[2 * (at + i)] = mix[2 * i] * g;
      io[2 * (at + i) + 1] = mix[2 * i + 1] * g;
    }
    s->pos += k;
    at += k;
  }
}

static const DAW_SPLIT SPLIT = {sampler_set, sampler_note, sampler_render,
                                sampler_ctl};

static void sampler_process(void *st, const DAW_PROCESS *p) {
  SAMPLER *s = st;
  s->live = 1;
  daw_process_split(st, p, &SPLIT);
}

static uint32_t sampler_tail(const void *st) {
  const SAMPLER *s = st;
  return (uint32_t)(s->p[SMP_RELEASE] * (float)s->rate / 1000.0f) + 1;
}

static void sampler_fini(void *st) {
  SAMPLER *s = st;
  for (int i = 0; i < SAMPLER_VOICES; i++) {
    voice_free(s, &s->v[i]);
  }
}

static int sampler_midi_param(const DAW_DEVICE_TYPE *t, uint32_t controller) {
  (void)t;
  return controller == DAW_CTL_BEND ? SMP_BEND : -1;
}

uint32_t daw_sampler_voices(const void *st, int *notes) {
  const SAMPLER *s = st;
  uint32_t n = 0;
  for (int i = 0; i < SAMPLER_VOICES; i++) {
    if (s->v[i].r) {
      if (notes) {
        notes[n] = s->v[i].note;
      }
      n++;
    }
  }
  return n;
}

const DAW_DEVICE_TYPE daw_sampler_type = {
    .id = "daw.sampler",
    .name = "Sampler",
    .role = DAW_ROLE_INSTRUMENT,
    .n_params = SMP_PARAMS,
    .params = PARAMS,
    .size = sampler_size,
    .init = sampler_init,
    .set_param = sampler_set,
    .process = sampler_process,
    .tail = sampler_tail,
    .groups = GROUPS,
    .n_groups = N(GROUPS),
    .midi_param = sampler_midi_param,
    .fini = sampler_fini,
};
