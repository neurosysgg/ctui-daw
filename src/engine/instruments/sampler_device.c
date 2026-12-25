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

static float val(const SAMPLER *sampler, uint32_t i) {
  return smoothed(i) ? sampler->sm[i].value : sampler->p[i];
}

static float db_gain(float db) {
  return (float)udsp_exp2(db * (3.321928094887362 / 20.0));
}

/* a draw in [0, 1): xorshift32, seeded alike in every instance */
static float draw(SAMPLER *sampler) {
  uint32_t x = sampler->rng;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  sampler->rng = x;

  return (float)(x >> 8) * (1.0f / 16777216.0f);
}

/* the volume knob's gain: mostly what it was the period before */
static float volume_gain(SAMPLER *sampler) {
  const float db = val(sampler, SMP_VOLUME);
  if (!daw_memo_hit(&sampler->volume_db, db)) {
    sampler->volume_db.y = db_gain(db);
  }

  return sampler->p[SMP_INVERT] >= 0.5f ? -(float)sampler->volume_db.y
                                        : (float)sampler->volume_db.y;
}

static size_t sampler_size(const DAW_SETUP *setup) {
  (void)setup;
  return sizeof(SAMPLER);
}

static void voice_envelope(const SAMPLER *sampler, SVOICE *voice) {
  udsp_adsr_set(&voice->amp, sampler->p[SMP_ATTACK], sampler->p[SMP_DECAY],
                val(sampler, SMP_SUSTAIN),
                voice->choked ? CHOKE_MS : sampler->p[SMP_RELEASE],
                sampler->rate);
}

static void sampler_init(void *state, const DAW_SETUP *setup,
                         const void *data) {
  SAMPLER *sampler = state;
  sampler->rate = setup->rate;
  sampler->map = data;
  sampler->streams = setup->host ? setup->host->streams : NULL;

  for (int i = 0; i < SAMPLER_VOICES; i++) {
    sampler->v[i].slot = -1;
  }

  sampler->rng = 0x2545f491u;
  daw_memo_clear(&sampler->volume_db);
  const uint32_t frames = sampler->rate * SMOOTH_MS / 1000;

  for (uint32_t i = 0; i < SMP_PARAMS; i++) {
    sampler->p[i] = PARAMS[i].def;
    udsp_smooth_init(&sampler->sm[i], PARAMS[i].def, frames);
  }

  sampler->pos = SAMPLER_CR;
}

/* --- control: every SAMPLER_CR frames ---------------------------------- */

static void voice_control(SAMPLER *sampler, SVOICE *voice) {
  const DAW_SAMPLE *sample = voice->r->sample;
  const double semis =
      voice->semis + sampler->p[SMP_TRANSPOSE] +
      val(sampler, SMP_FINE) / 100.0 +
      (double)val(sampler, SMP_BEND) * sampler->p[SMP_BEND_RANGE] +
      daw_vex(&voice->ex, DAW_EXPR_PITCH);

  if (semis != voice->step_of) {
    voice->step = udsp_sampler_step_q32(semis, sample->rate, sampler->rate);
    voice->step_of = semis;
  }

  const int mode = (int)sampler->p[SMP_FILTER_MODE];
  if (mode != SMP_FILTER_OFF) {
    float cut = val(sampler, SMP_CUTOFF);
    const float up = daw_vex_cutoff(&voice->ex); /* the note's timbre */

    if (up != 0.0f) {
      cut = (float)(cut * udsp_exp2(up / 12.0));
      cut = cut < 20000.0f ? cut : 20000.0f;
    }

    for (int c = 0; c < 2; c++) {
      udsp_zdf_set(&voice->filter[c], cut, val(sampler, SMP_RES),
                   (UDSP_ZDF_MODE)(mode - SMP_FILTER_LOW), sampler->rate);
    }
  }
}

static void control(SAMPLER *sampler) {
  if (sampler->started) {
    for (uint32_t p = 0; p < SMP_PARAMS; p++) {
      if (udsp_smooth_settled(&sampler->sm[p])) {
        continue;
      }

      udsp_smooth_skip(&sampler->sm[p], SAMPLER_CR);
      if (p == SMP_SUSTAIN) {
        /* a voice started later takes it from voice_envelope() */
        for (uint64_t playing = sampler->playing; playing;
             playing &= playing - 1) {
          sampler->v[__builtin_ctzll(playing)].amp.sustain =
              sampler->sm[p].value;
        }
      }
    }

    daw_cr_next(&sampler->volume, SAMPLER_CR);
  }

  else {
    daw_cr_set(&sampler->volume, volume_gain(sampler), 0);
    sampler->started = 1;
  }

  sampler->pos = 0;
  daw_cr_to(&sampler->volume, volume_gain(sampler), 0, SAMPLER_CR);

  for (uint64_t playing = sampler->playing; playing; playing &= playing - 1) {
    SVOICE *voice = &sampler->v[__builtin_ctzll(playing)];
    daw_vex_step(&voice->ex);
    voice_control(sampler, voice);
  }
}

/* --- voices ------------------------------------------------------------ */

/* the frames in memory a reversed voice mirrors: to its region's end */
static uint64_t mirror_of(const DAW_REGION *region) {
  const uint64_t frame_count = region->sample->frame_count;
  return region->end && region->end < frame_count ? region->end : frame_count;
}

/* where a voice's sample ends: its region's end, the head's when it
 * isn't streamed (or got no slot), else the file's once the reader found
 * it; reversed, at the region's offset */
static uint64_t voice_end(const SAMPLER *sampler, const SVOICE *voice) {
  const DAW_REGION *region = voice->r;
  if (voice->reversed) {
    return mirror_of(region) - region->offset;
  }

  uint64_t frame_count = region->sample->frame_count;
  if (region->sample->streamed && voice->slot >= 0) {
    frame_count = daw_stream_length(sampler->streams, voice->slot);
  }

  return region->end && region->end < frame_count ? region->end : frame_count;
}

/* the loop goes round now: always, or while the key is down -- inside
 * what's in memory (a streamed sample's loop past its head plays on) */
static int looping(const SVOICE *voice) {
  const DAW_REGION *region = voice->r;
  const uint64_t frame_count = region->sample->frame_count;
  return region->loop_end > region->loop_start &&
         region->loop_end <= frame_count &&
         (!region->end || region->loop_end <= region->end) &&
         (region->loop_mode == DAW_LOOP_CONTINUOUS ||
          (region->loop_mode == DAW_LOOP_SUSTAIN && voice->held));
}

/* the loop, in the frames the voice counts */
static uint64_t loop_from(const SVOICE *voice) {
  return voice->reversed ? mirror_of(voice->r) - voice->r->loop_end
                         : voice->r->loop_start;
}

static uint64_t loop_to(const SVOICE *voice) {
  return voice->reversed ? mirror_of(voice->r) - voice->r->loop_start
                         : voice->r->loop_end;
}

static void voice_free(SAMPLER *sampler, SVOICE *voice) {
  if (voice->slot >= 0) {
    daw_stream_release(sampler->streams, voice->slot);
    voice->slot = -1;
  }

  voice->r = NULL;
  sampler->playing &= ~(1ull << (voice - sampler->v));
}

/* a voice for a new note: a free one, the quietest released one, else
 * the oldest; within the voices knob (those past it finish) */
static SVOICE *voice_for(SAMPLER *sampler) {
  const int count = (int)sampler->p[SMP_VOICES];
  SVOICE *released = NULL;
  SVOICE *oldest = NULL;

  for (int i = 0; i < count; i++) {
    SVOICE *voice = &sampler->v[i];
    if (!voice->r) {
      return voice;
    }

    if (!voice->held || voice->choked) {
      released = !released || voice->amp.value < released->amp.value ? voice
                                                                     : released;
    }

    else if (!oldest || voice->age < oldest->age) {
      oldest = voice;
    }
  }

  return released ? released : oldest;
}

/* voices off by group stopped fast (every voice for group 0 with all) */
static void choke(SAMPLER *sampler, uint32_t group, int all) {
  for (int i = 0; (group || all) && i < SAMPLER_VOICES; i++) {
    SVOICE *voice = &sampler->v[i];
    if (voice->r && (all || voice->r->off_by == group) && !voice->choked) {
      voice->choked = 1;
      voice->held = 0;
      voice_envelope(sampler, voice);
      udsp_adsr_gate(&voice->amp, 0);
    }
  }
}

static void voice_start(SAMPLER *sampler, const DAW_REGION *region, int note,
                        int velocity) {
  const int reversed = sampler->p[SMP_REVERSE] >= 0.5f;
  if (!region->sample || !region->sample->frames ||
      (region->end && region->offset >= region->end) ||
      ((!region->sample->streamed || reversed) &&
       region->offset >= region->sample->frame_count)) {
    return;
  }

  if (sampler->pos == SAMPLER_CR) {
    control(sampler);
  }

  choke(sampler, region->group, 0);
  SVOICE *voice = voice_for(sampler);

  if (!voice) {
    return;
  }

  /* a stolen voice starts afresh: a steal is a click either way, and
   * this one is short (its attack from where the new envelope is) */
  voice_free(sampler, voice);
  memset(voice, 0, sizeof(*voice));
  voice->slot = -1;

  /* past its head from the first note on: the head buys the reader the
   * time it takes */
  if (region->sample->streamed && sampler->streams && !reversed) {
    voice->slot = daw_stream_claim(sampler->streams, region->sample,
                                   region->sample->frame_count);
  }

  voice->r = region;
  daw_vex_start(&voice->ex,
                region->trigger == DAW_TRIGGER_ATTACK ? sampler->on_id : 0,
                daw_vex_steps(sampler->rate, SAMPLER_CR));
  sampler->playing |= 1ull << (voice - sampler->v);
  voice->step_of = NAN;
  voice->note = note;
  voice->held = region->trigger == DAW_TRIGGER_ATTACK;
  voice->age = ++sampler->clock;
  voice->reversed = reversed;
  voice->first = reversed ? 0 : region->offset;
  voice->pos = voice->first << 32;
  voice->semis = (double)(note - region->root) * region->keytrack / 100.0 +
                 region->transpose + region->tune / 100.0;
  /* velocity: its square (a level that feels even), scaled by how much
   * the region and the knob let it */
  const float x = (float)velocity / 127.0f;
  const float track = region->amp_veltrack * sampler->p[SMP_VELOCITY];
  float gain = (1.0f - track + track * x * x) * db_gain(region->volume);

  if (sampler->p[SMP_NORMALIZE] >= 0.5f && region->sample->peak > 1e-5f) {
    gain /= region->sample->peak;
  }

  udsp_pan_gains(region->pan, UDSP_PAN_BALANCE, &voice->gl, &voice->gr);
  voice->gl *= gain;
  voice->gr *= gain;
  udsp_zdf_reset(&voice->filter[0]);
  udsp_zdf_reset(&voice->filter[1]);
  voice_envelope(sampler, voice);
  udsp_adsr_gate(&voice->amp, 1);
  voice_control(sampler, voice);
}

static int answers(const DAW_REGION *region, int note, int velocity,
                   DAW_TRIGGER trigger) {
  return region->trigger == trigger && note >= region->lokey &&
         note <= region->hikey && velocity >= region->lovel &&
         velocity <= region->hivel;
}

/* a note's expression (m7) to the voices playing it */
static void sampler_ctl(void *state, const DAW_CTL_EVENT *event) {
  SAMPLER *sampler = state;
  for (uint64_t playing = sampler->playing; playing; playing &= playing - 1) {
    SVOICE *voice = &sampler->v[__builtin_ctzll(playing)];
    if (daw_vex_take(&voice->ex, event) == 2) {
      voice_control(sampler, voice); /* there from now */
    }
  }
}

static void sampler_note(void *state, const DAW_NOTE_EVENT *event) {
  SAMPLER *sampler = state;
  if (!sampler->map) {
    return;
  }

  const int note = event->pitch & 127;
  if (event->on == DAW_NOTE_CHOKE) {
    choke(sampler, 0, 1);
    return;
  }

  if (event->on) {
    int velocity = (int)(event->velocity * 127.0f + 0.5f);
    velocity = velocity < 1 ? 1 : (velocity > 127 ? 127 : velocity);
    sampler->velocity[note] = (uint8_t)velocity;
    sampler->on_id = event->id;
    const float random = draw(sampler);

    for (size_t i = 0; i < sampler->map->n_regions; i++) {
      const DAW_REGION *region = &sampler->map->regions[i];
      if (!answers(region, note, velocity, DAW_TRIGGER_ATTACK)) {
        continue;
      }

      /* sfizz's round robin: a count per region of the notes it took */
      const uint32_t len =
          region->seq_length < 1
              ? 1
              : (region->seq_length > 255 ? 255 : region->seq_length);
      const uint32_t turn = sampler->turn[i] % len;

      sampler->turn[i] = (uint8_t)((turn + 1) % len);
      if (turn + 1 == region->seq_position && random >= region->lorand &&
          random < region->hirand) {
        voice_start(sampler, region, note, velocity);
      }
    }

    return;
  }

  for (int i = 0; i < SAMPLER_VOICES; i++) {
    SVOICE *voice = &sampler->v[i];
    if (voice->r && voice->held && voice->note == note) {
      voice->held = 0;
      if (voice->r->loop_mode != DAW_LOOP_ONE_SHOT) {
        udsp_adsr_gate(&voice->amp, 0);
      }
    }
  }

  const int velocity = sampler->velocity[note] ? sampler->velocity[note] : 64;
  for (size_t i = 0; i < sampler->map->n_regions; i++) {
    const DAW_REGION *region = &sampler->map->regions[i];
    if (answers(region, note, velocity, DAW_TRIGGER_RELEASE)) {
      voice_start(sampler, region, note, velocity);
    }
  }
}

/* --- parameters -------------------------------------------------------- */

static void sampler_set(void *state, uint32_t i, float x) {
  SAMPLER *sampler = state;
  sampler->p[i] = x;

  if (smoothed(i)) {
    if (sampler->live) {
      udsp_smooth_to(&sampler->sm[i], x);
    }

    else {
      udsp_smooth_init(&sampler->sm[i], x, sampler->sm[i].frames);
    }
  }

  switch (i) {
  case SMP_ATTACK:
  case SMP_DECAY:
  case SMP_RELEASE:
    for (int k = 0; k < SAMPLER_VOICES; k++) {
      voice_envelope(sampler, &sampler->v[k]);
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
static void fill(SAMPLER *sampler, const SVOICE *voice, int64_t first,
                 uint64_t count, float *w) {
  const DAW_REGION *region = voice->r;
  const DAW_SAMPLE *sample = region->sample;
  const uint32_t ch = sample->channels;
  const uint64_t end = voice_end(sampler, voice);
  const uint64_t head = sample->frame_count;
  const int loop = looping(voice);
  const uint64_t len = region->loop_end - region->loop_start;
  const int64_t have = (int64_t)(end < head ? end : head);
  uint64_t idx = 0;

  /* a run at a time: frames before the start, in memory, past the end
   * (or the head), each up to where the next kind begins */
  while (idx < count) {
    int64_t i = first + (int64_t)idx;
    if (loop && i >= (int64_t)region->loop_end) {
      i = (int64_t)(region->loop_start +
                    ((uint64_t)i - region->loop_start) % len);
    }

    if (i >= (int64_t)head && voice->slot >= 0 && !loop) {
      break; /* the rest from the ring */
    }

    int64_t stop = i < 0 ? 0 : (i < have ? have : INT64_MAX);
    if (loop && i < (int64_t)region->loop_end &&
        (int64_t)region->loop_end < stop) {
      stop = (int64_t)region->loop_end;
    }

    if (i >= have && voice->slot >= 0 && !loop && i < (int64_t)head) {
      stop = (int64_t)head;
    }

    const uint64_t part =
        (uint64_t)(stop - i) < count - idx ? (uint64_t)(stop - i) : count - idx;
    float *dst = w + idx * ch;

    if (i < 0 || i >= have) {
      memset(dst, 0, part * ch * sizeof(float));
    }

    else {
      memcpy(dst, sample->frames + (uint64_t)i * ch, part * ch * sizeof(float));
    }

    idx += part;
  }

  if (idx < count) {
    const uint64_t from = (uint64_t)(first + (int64_t)idx);
    daw_stream_fetch(sampler->streams, voice->slot, from,
                     (uint32_t)(count - idx), w + idx * ch);

    for (uint64_t j = idx; j < count; j++) {
      if ((uint64_t)(first + (int64_t)j) >= end) {
        memset(w + j * ch, 0, ch * sizeof(float));
      }
    }
  }
}

/* the same, reversed: only what's in memory, frames from its end */
static void fill_reversed(const SVOICE *voice, int64_t first, uint64_t count,
                          float *w) {
  const DAW_REGION *region = voice->r;
  const uint32_t ch = region->sample->channels;
  const int64_t last = (int64_t)mirror_of(region) - 1;
  const int64_t stop = (int64_t)(mirror_of(region) - region->offset);
  const int loop = looping(voice);
  const int64_t from = loop ? (int64_t)loop_from(voice) : 0;
  const int64_t to = loop ? (int64_t)loop_to(voice) : 0;

  for (uint64_t k = 0; k < count; k++) {
    int64_t i = first + (int64_t)k;
    if (loop && i >= to) {
      i = from + (i - from) % (to - from);
    }

    float *dst = w + k * ch;
    if (i < 0 || i >= stop) {
      memset(dst, 0, ch * sizeof(float));
    }

    else {
      memcpy(dst, region->sample->frames + (uint64_t)(last - i) * ch,
             ch * sizeof(float));
    }
  }
}

/* the sample's sides and fades on sampler->out, `count` frames from Q32
 * position pos: the fades in the sample's own frames, so they pitch with it
 * */
static void sample_fx(SAMPLER *sampler, const SVOICE *voice, uint64_t pos,
                      uint32_t count) {
  const DAW_SAMPLE *sample = voice->r->sample;
  if (sampler->p[SMP_SWAP] >= 0.5f) {
    for (uint32_t i = 0; i < count; i++) {
      const float l = sampler->out[2 * i];
      sampler->out[2 * i] = sampler->out[2 * i + 1];
      sampler->out[2 * i + 1] = l;
    }
  }

  if (sampler->p[SMP_MONO] >= 0.5f) {
    for (uint32_t i = 0; i < count; i++) {
      sampler->out[2 * i] = sampler->out[2 * i + 1] =
          0.5f * (sampler->out[2 * i] + sampler->out[2 * i + 1]);
    }
  }

  const double in = sampler->p[SMP_FADE_IN] * 0.001 * sample->rate;
  const double out = sampler->p[SMP_FADE_OUT] * 0.001 * sample->rate;
  const uint64_t end = voice_end(sampler, voice);

  if (in <= 0.0 && (out <= 0.0 || end == UINT64_MAX)) {
    return;
  }

  const double one = 1.0 / 4294967296.0;
  for (uint32_t i = 0; i < count; i++) {
    const double phase = (double)(pos + i * voice->step) * one;
    double gain = 1.0;

    if (in > 0.0 && phase - (double)voice->first < in) {
      gain = (phase - (double)voice->first) / in;
    }

    if (out > 0.0 && end != UINT64_MAX && (double)end - phase < out) {
      const double e = ((double)end - phase) / out;
      gain *= e > 0.0 ? e : 0.0;
    }

    sampler->out[2 * i] *= (float)gain;
    sampler->out[2 * i + 1] *= (float)gain;
  }
}

/* k frames of `voice` into sampler->out (stereo) and added to mix */
static void voice_render(SAMPLER *sampler, SVOICE *voice, float *mix,
                         uint32_t k) {
  const DAW_REGION *region = voice->r;
  const uint32_t ch = region->sample->channels;
  const uint64_t idx = voice->pos >> 32;
  const uint64_t wpos = (1ull << 32) | (voice->pos & 0xffffffffull);
  const uint64_t count = udsp_resample_window(wpos, voice->step, k);

  if (voice->reversed) {
    fill_reversed(voice, (int64_t)idx - 1, count, sampler->window);
  }

  else {
    fill(sampler, voice, (int64_t)idx - 1, count, sampler->window);
  }

  const uint64_t before = voice->pos;
  const uint64_t after = udsp_resample_cubic(sampler->window, ch, wpos,
                                             voice->step, sampler->out, k);

  voice->pos += after - wpos;
  if (looping(voice)) {
    /* round again, keeping the frame before the position inside the
     * loop (the cubic reads one back) */
    const uint64_t len = region->loop_end - region->loop_start;
    while ((voice->pos >> 32) >= loop_to(voice) + 1) {
      voice->pos -= len << 32;
    }
  }

  sample_fx(sampler, voice, before, k);

  if ((int)sampler->p[SMP_FILTER_MODE] != SMP_FILTER_OFF) {
    for (uint32_t i = 0; i < k; i++) {
      sampler->ch[0][i] = sampler->out[2 * i];
      sampler->ch[1][i] = sampler->out[2 * i + 1];
    }

    udsp_zdf_mono(&voice->filter[0], sampler->ch[0], k);
    udsp_zdf_mono(&voice->filter[1], sampler->ch[1], k);

    for (uint32_t i = 0; i < k; i++) {
      sampler->out[2 * i] = sampler->ch[0][i];
      sampler->out[2 * i + 1] = sampler->ch[1][i];
    }
  }

  udsp_adsr_render(&voice->amp, sampler->env, k);
  const float pg = daw_vex_gain(&voice->ex); /* the note's pressure */
  const float gain_l = voice->gl * pg;
  const float gain_r = voice->gr * pg;

  for (uint32_t i = 0; i < k; i++) {
    mix[2 * i] += sampler->out[2 * i] * sampler->env[i] * gain_l;
    mix[2 * i + 1] += sampler->out[2 * i + 1] * sampler->env[i] * gain_r;
  }

  if (udsp_adsr_idle(&voice->amp) ||
      (!looping(voice) && (voice->pos >> 32) >= voice_end(sampler, voice))) {
    voice_free(sampler, voice);
  }
}

static void sampler_render(void *state, float *io, uint32_t frames) {
  SAMPLER *sampler = state;
  for (uint32_t at = 0; at < frames;) {
    if (sampler->pos == SAMPLER_CR) {
      control(sampler);
    }

    const uint32_t left = SAMPLER_CR - sampler->pos;
    const uint32_t part = frames - at < left ? frames - at : left;

    if (!sampler->playing) {
      /* what the mix times the volume would be: +0 */
      memset(io + 2 * at, 0, 2 * part * sizeof(float));
      sampler->pos += part;
      at += part;
      continue;
    }

    float *mix = sampler->mix + 2 * at;
    memset(mix, 0, 2 * part * sizeof(float));

    /* lowest first, the order the mix adds them in */
    for (uint64_t playing = sampler->playing; playing; playing &= playing - 1) {
      voice_render(sampler, &sampler->v[__builtin_ctzll(playing)], mix, part);
    }

    for (uint32_t i = 0; i < part; i++) {
      const float gain = daw_cr_at(&sampler->volume, sampler->pos + i);
      io[2 * (at + i)] = mix[2 * i] * gain;
      io[2 * (at + i) + 1] = mix[2 * i + 1] * gain;
    }

    sampler->pos += part;
    at += part;
  }
}

static const DAW_SPLIT SPLIT = {sampler_set, sampler_note, sampler_render,
                                sampler_ctl};

static void sampler_process(void *state, const DAW_PROCESS *proc) {
  SAMPLER *sampler = state;
  sampler->live = 1;
  daw_process_split(state, proc, &SPLIT);
}

static uint32_t sampler_tail(const void *state) {
  const SAMPLER *sampler = state;
  return (uint32_t)(sampler->p[SMP_RELEASE] * (float)sampler->rate / 1000.0f) +
         1;
}

static void sampler_fini(void *state) {
  SAMPLER *sampler = state;
  for (int i = 0; i < SAMPLER_VOICES; i++) {
    voice_free(sampler, &sampler->v[i]);
  }
}

static int sampler_midi_param(const DAW_DEVICE_TYPE *type,
                              uint32_t controller) {
  (void)type;
  return controller == DAW_CTL_BEND ? SMP_BEND : -1;
}

uint32_t daw_sampler_voices(const void *state, int *notes) {
  const SAMPLER *sampler = state;
  uint32_t count = 0;

  for (int i = 0; i < SAMPLER_VOICES; i++) {
    if (sampler->v[i].r) {
      if (notes) {
        notes[count] = sampler->v[i].note;
      }

      count++;
    }
  }

  return count;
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
