/* genproj: real-sized projects made up for measuring the engine (session
 * 51). A genre's song of ~45 tracks the way one is laid out in FL or
 * Ableton -- groups of drums, basses, synths, effects and vocals, return
 * tracks, sidechained compressors, racks with macros and modulators, a
 * few dozen automation lanes, audio clips (one streamed) -- built through
 * the model and saved as a project folder. It needn't sound good, only
 * cost what a real one does. Everything is drawn from a fixed seed, so a
 * project is the same bytes on every run.
 *
 *   genproj OUTDIR [dubstep|house|dnb ...] [--bars N] [--seed S]
 *           [--humanize TICKS]
 *
 * writes OUTDIR/GENRE/ (project.json, samples/: the one shots, loops and
 * the impulse response it synthesises first). --humanize moves each
 * note's start up to TICKS either way, as a played part has them (drawn
 * apart from the song's own numbers: the same song otherwise). */

#define _DEFAULT_SOURCE /* M_PI */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "engine/automation.h"
#include "engine/control.h"
#include "engine/model.h"
#include "import/folder.h"
#include "import/project.h"
#include "import/sample_load.h"
#include "io/wav.h"

#define RATE 48000
#define BAR (DAW_PPQN * 4)
#define STEP (DAW_PPQN / 4) /* a 16th */

/* --- plumbing ------------------------------------------------------------ */

static uint64_t rng = 1;

static double rnd(void) {
  rng = rng * 6364136223846793005ull + 1442695040888963407ull;
  return (double)(rng >> 11) / 9007199254740992.0;
}

static double rnd_in(double a, double b) { return a + (b - a) * rnd(); }

static int chance(double chance_of) { return rnd() < chance_of; }

static void die(const char *what, const char *why) {
  fprintf(stderr, "genproj: %s: %s\n", what, why);
  exit(1);
}

static void *must(void *ptr, const char *what) {
  if (!ptr) {
    die(what, "failed");
  }

  return ptr;
}

static uint32_t pidx(const DAW_DEVICE *device, const char *name) {
  for (uint32_t i = 0; i < device->type->n_params; i++) {
    if (!strcmp(device->type->params[i].name, name)) {
      return i;
    }
  }

  die(device->type->id, name);
  return 0;
}

static void set(DAW_DEVICE *device, const char *name, float value) {
  device->params[pidx(device, name)] = value;
}

static DAW_DEVICE *add(DAW_CHAIN *chain, const char *id) {
  return must(daw_chain_add(chain, id), id);
}

/* --- the song ------------------------------------------------------------ */

typedef enum { DUBSTEP, HOUSE, DNB } STYLE;

typedef struct {
  const char *name;
  STYLE style;
  uint32_t bpm;
  int bars;
  int root;    /* the key's root, a bass octave (MIDI) */
  int prog[4]; /* the chords' roots, semitones from it, a bar each */
} GENRE;

static const GENRE GENRES[] = {
    {"dubstep", DUBSTEP, 140, 5, 41, {0, 8, 3, 10}},
    {"house", HOUSE, 124, 4, 45, {0, 5, 10, 3}},
    {"dnb", DNB, 174, 6, 40, {0, 8, 5, 7}},
};

static const int MINOR[7] = {0, 2, 3, 5, 7, 8, 10};

typedef struct {
  const GENRE *g;
  DAW_PROJECT *p;
  const char *dir; /* the project's folder */
  char samples[4096];
  int64_t len;     /* ticks */
  DAW_TRACK *kick; /* what the sidechains listen to */
  int envs;        /* automation lanes made */
} GEN;

static int chord_root(const GEN *gen, int bar) {
  return gen->g->root + gen->g->prog[bar % 4];
}

/* a note of the minor scale over the key's root, `deg` degrees up */
static int scale_note(const GEN *gen, int deg, int octave) {
  int o = deg / 7;
  int idx = deg % 7;

  if (idx < 0) {
    idx += 7;
    o--;
  }

  return gen->g->root + 12 * (octave + o) + MINOR[idx];
}

static DAW_CLIP *bar_clip(DAW_TRACK *track, int bar, int bars) {
  return must(daw_clip_add(track, (int64_t)bar * BAR, (int64_t)bars * BAR),
              "clip");
}

static int humanize;      /* --humanize's ticks; 0 on the grid */
static uint64_t hrng = 1; /* its own numbers */

static void note(DAW_CLIP *clip, int64_t at, int64_t len, int pitch,
                 float velocity) {
  if (pitch < 0 || pitch > 127 || at >= clip->length) {
    return;
  }

  if (humanize) {
    hrng = hrng * 6364136223846793005ull + 1442695040888963407ull;
    at += (int64_t)(hrng >> 33) % (2 * humanize + 1) - humanize;
    at = at < 0 ? 0 : at >= clip->length ? clip->length - 1 : at;
  }

  if (at + len > clip->length) {
    len = clip->length - at;
  }

  if (!daw_clip_note(clip, at, len, (uint8_t)pitch, velocity)) {
    die("note", "out of memory");
  }
}

/* --- automation ---------------------------------------------------------- */

static DAW_ENVELOPE *lane(GEN *gen, DAW_TRACK *track, const DAW_DEVICE *device,
                          const char *param) {
  DAW_ENVELOPE *env =
      must(daw_env_get(track, DAW_AUTO_DEVICE, device->id, pidx(device, param)),
           "lane");
  gen->envs++;
  return env;
}

static DAW_ENVELOPE *mixer_lane(GEN *gen, DAW_TRACK *track, uint32_t param) {
  DAW_ENVELOPE *env =
      must(daw_env_get(track, DAW_AUTO_MIXER, 0, param), "lane");
  gen->envs++;
  return env;
}

static void point(DAW_ENVELOPE *env, int64_t tick, float norm) {
  if (daw_env_insert(env, tick, norm < 0 ? 0 : norm > 1 ? 1 : norm) < 0) {
    die("point", "out of memory");
  }
}

/* a ramp from a to b over [from, to) */
static void ramp(DAW_ENVELOPE *env, int64_t from, int64_t to, float a,
                 float b) {
  point(env, from, a);
  point(env, to, b);
}

/* a wobble: a point every `every` ticks between lo and hi, its rate
 * changing bar to bar as a dubstep LFO's does */
static void wobble(GEN *gen, DAW_ENVELOPE *env, float lo, float hi) {
  static const int64_t RATES[] = {STEP * 2, STEP, STEP * 4, STEP * 2,
                                  STEP / 2 * 3};
  for (int bar = 0; bar < gen->g->bars; bar++) {
    const int64_t every = RATES[bar % 5];
    for (int64_t tick = 0; tick < BAR; tick += every) {
      point(env, (int64_t)bar * BAR + tick, (tick / every) % 2 ? lo : hi);
    }
  }
}

/* sixteenth steps of random values: an FL user's drawn automation */
static void drawn(GEN *gen, DAW_ENVELOPE *env, float lo, float hi,
                  int64_t every) {
  for (int64_t tick = 0; tick < gen->len; tick += every) {
    point(env, tick, (float)rnd_in(lo, hi));
  }
}

/* --- samples: one shots and loops, synthesised -------------------------- */

static void wav_out(GEN *gen, const char *name, const float *values,
                    size_t frames, uint32_t channels) {
  char path[4200];
  char err[512];
  snprintf(path, sizeof path, "%s/%s", gen->samples, name);
  DAW_WAV_WRITER *writer = daw_wav_create_channels(
      path, RATE, channels, DAW_WAV_PCM24, err, sizeof err);

  if (!writer || !daw_wav_write(writer, values, frames) ||
      !daw_wav_close(writer)) {
    die(path, writer ? "write failed" : err);
  }
}

static float noise(void) { return (float)(rnd() * 2 - 1); }

typedef enum {
  S_KICK,
  S_SNARE,
  S_CLAP,
  S_HAT,
  S_OPEN_HAT,
  S_RIDE,
  S_CRASH,
  S_TOM,
  S_RIM,
  S_SHAKER,
  S_CONGA,
  S_VOX,
  S_RISER,
  S_DOWN,
  S_IMPACT,
  S_ATMOS,
  S_LOOP,
  S_PHRASE,
  S_IR,
  S_COUNT
} SAMPLE_ID;

static const char *const SAMPLE_FILES[S_COUNT] = {
    "kick.wav",  "snare.wav", "clap.wav",       "hat.wav",    "open_hat.wav",
    "ride.wav",  "crash.wav", "tom.wav",        "rim.wav",    "shaker.wav",
    "conga.wav", "vox.wav",   "riser.wav",      "down.wav",   "impact.wav",
    "atmos.wav", "loop.wav",  "vox_phrase.wav", "hall_ir.wav"};

/* a one shot of `sec` seconds, mono */
static float *mono(double sec, size_t *count) {
  *count = (size_t)(sec * RATE);
  return must(calloc(*count, sizeof(float)), "sample");
}

static float *drum(SAMPLE_ID id, size_t *count) {
  static const double SEC[] = {
      [S_KICK] = 0.5,     [S_SNARE] = 0.35,  [S_CLAP] = 0.4,  [S_HAT] = 0.09,
      [S_OPEN_HAT] = 0.6, [S_RIDE] = 1.6,    [S_CRASH] = 2.5, [S_TOM] = 0.45,
      [S_RIM] = 0.12,     [S_SHAKER] = 0.15, [S_CONGA] = 0.3};
  float *values = mono(SEC[id], count);
  double phase = 0;
  double lp = 0;
  double prev = 0;

  for (size_t i = 0; i < *count; i++) {
    const double t = (double)i / RATE;
    double x = 0;

    switch (id) {
    case S_KICK:
      phase += 2 * M_PI * (48 + 180 * exp(-t * 28)) / RATE;
      x = sin(phase) * exp(-t * 7) + (t < 0.004 ? noise() * 0.4 : 0);
      break;
    case S_SNARE:
      phase += 2 * M_PI * 190 / RATE;
      x = 0.6 * sin(phase) * exp(-t * 25) + 0.7 * noise() * exp(-t * 13);
      break;
    case S_CLAP: {
      const double b = fmod(t, 0.011);
      x = noise() * (t < 0.033 ? exp(-b * 300) : exp(-(t - 0.033) * 14));
      break;
    }

    case S_HAT:
    case S_OPEN_HAT:
    case S_SHAKER: {
      const double r = noise();
      x = (r - prev) * 0.5; /* a first difference: the highs */
      prev = r;
      x *= exp(-t * (id == S_HAT ? 70 : id == S_SHAKER ? 30 : 7));
      break;
    }

    case S_RIDE:
    case S_CRASH: {
      double m = 0;
      for (int k = 1; k <= 6; k++) {
        m += sin(2 * M_PI * t * (310.0 * k * 1.37 + 47 * k * k));
      }

      const double r = noise();
      x = (0.15 * m + (r - prev)) * exp(-t * (id == S_RIDE ? 2.5 : 1.6)) * 0.4;
      prev = r;
      break;
    }

    case S_TOM:
    case S_CONGA:
      phase +=
          2 * M_PI * ((id == S_TOM ? 110 : 260) + 60 * exp(-t * 20)) / RATE;
      x = sin(phase) * exp(-t * (id == S_TOM ? 8 : 14));
      break;
    case S_RIM:
      phase += 2 * M_PI * 820 / RATE;
      x = sin(phase) * exp(-t * 60) + 0.3 * noise() * exp(-t * 90);
      break;
    default:
      break;
    }

    lp += 0.5 * (x - lp);
    values[i] = (float)(0.8 * (id == S_HAT || id == S_OPEN_HAT ? x : lp));
  }

  return values;
}

/* stereo: interleaved, `sec` long */
static float *stereo(double sec, size_t *count) {
  *count = (size_t)(sec * RATE);
  return must(calloc(*count * 2, sizeof(float)), "sample");
}

static void make_samples(GEN *gen) {
  snprintf(gen->samples, sizeof gen->samples, "%s/samples", gen->dir);
  if (mkdir(gen->samples, 0755) && errno != EEXIST) {
    die(gen->samples, strerror(errno));
  }

  size_t count;
  for (int id = S_KICK; id <= S_CONGA; id++) {
    float *values = drum(id, &count);
    wav_out(gen, SAMPLE_FILES[id], values, count, 1);
    free(values);
  }

  /* a sung "ah": a saw at A3 through a resonant band, vibrato */
  float *values = mono(1.2, &count);
  double phase = 0;
  double b0 = 0;
  double b1 = 0;

  for (size_t i = 0; i < count; i++) {
    const double t = (double)i / RATE;
    phase += (220 * (1 + 0.006 * sin(2 * M_PI * 5.5 * t))) / RATE;
    const double saw = 2 * (phase - floor(phase)) - 1;
    /* a two-pole resonator near 800 Hz */
    const double w = 2 * M_PI * 800 / RATE;
    const double r = 0.97;
    const double y = saw + 2 * r * cos(w) * b0 - r * r * b1;

    b1 = b0;
    b0 = y;
    values[i] = (float)(0.04 * y * fmin(1, t * 40) * fmin(1, (1.2 - t) * 10));
  }

  wav_out(gen, SAMPLE_FILES[S_VOX], values, count, 1);
  free(values);
  /* a phrase: the "ah" four times at other pitches, 4 s, stereo */
  values = stereo(4.0, &count);
  phase = 0;

  for (size_t i = 0; i < count; i++) {
    const double t = (double)i / RATE;
    static const double F[] = {220, 261.6, 196, 246.9};
    const int kind = (int)(t / 1.0) & 3;
    const double env =
        fmin(1, fmod(t, 1.0) * 30) * fmin(1, (1 - fmod(t, 1.0)) * 6);
    phase += F[kind] / RATE;
    const double saw = 2 * (phase - floor(phase)) - 1;

    values[2 * i] = (float)(0.3 * saw * env);
    values[2 * i + 1] = (float)(0.28 * saw * env);
  }

  wav_out(gen, SAMPLE_FILES[S_PHRASE], values, count, 2);
  free(values);
  /* noise riser 4 s (a sweeping one-pole), its reverse the downlifter */
  values = stereo(4.0, &count);
  double l = 0;
  double r = 0;

  for (size_t i = 0; i < count; i++) {
    const double t = (double)i / count;
    const double a = 0.002 + 0.5 * t * t;

    l += a * (noise() - l);
    r += a * (noise() - r);
    values[2 * i] = (float)(l * t);
    values[2 * i + 1] = (float)(r * t);
  }

  wav_out(gen, SAMPLE_FILES[S_RISER], values, count, 2);
  for (size_t i = 0; i < count / 2; i++) {
    for (int c = 0; c < 2; c++) {
      float x = values[2 * i + c];
      values[2 * i + c] = values[2 * (count - 1 - i) + c];
      values[2 * (count - 1 - i) + c] = x;
    }
  }

  wav_out(gen, SAMPLE_FILES[S_DOWN], values, count / 4 * 3, 2);
  free(values);
  /* impact: a falling boom and a noise tail, 2 s */
  values = stereo(2.0, &count);
  phase = 0;

  for (size_t i = 0; i < count; i++) {
    const double t = (double)i / RATE;
    phase += 2 * M_PI * (35 + 90 * exp(-t * 6)) / RATE;
    const double x = sin(phase) * exp(-t * 2.2) + 0.2 * noise() * exp(-t * 4);

    values[2 * i] = values[2 * i + 1] = (float)(0.7 * x);
  }

  wav_out(gen, SAMPLE_FILES[S_IMPACT], values, count, 2);
  free(values);
  /* atmos: 20 s of slowly moving filtered noise -- past a sample's head,
   * so it streams */
  values = stereo(20.0, &count);
  l = r = 0;

  for (size_t i = 0; i < count; i++) {
    const double t = (double)i / RATE;
    const double a = 0.01 + 0.008 * sin(t * 0.7);

    l += a * (noise() - l);
    r += a * (noise() - r);
    values[2 * i] = (float)(l * 0.6);
    values[2 * i + 1] = (float)(r * 0.6);
  }

  wav_out(gen, SAMPLE_FILES[S_ATMOS], values, count, 2);
  free(values);

  /* a drum loop, 2 bars at 128 BPM: the one shots mixed into it, warped
   * to the song's tempo */
  {
    const double beat = 60.0 / 128;
    values = stereo(beat * 8, &count);
    size_t key_len;
    size_t sn;
    size_t head_len;
    float *key = drum(S_KICK, &key_len);
    float *sn_ = drum(S_SNARE, &sn);
    float *h = drum(S_HAT, &head_len);

    for (int status = 0; status < 32; status++) {
      const size_t at = (size_t)(status * beat / 4 * RATE);
      const float *src = status % 8 == 0 || status == 10 || status == 26 ? key
                         : status % 8 == 4                               ? sn_
                                                                         : h;
      const size_t len = src == key ? key_len : src == sn_ ? sn : head_len;

      for (size_t i = 0; i < len && at + i < count; i++) {
        values[2 * (at + i)] += src[i] * 0.7f;
        values[2 * (at + i) + 1] += src[i] * 0.7f;
      }
    }

    free(key);
    free(sn_);
    free(h);
    wav_out(gen, SAMPLE_FILES[S_LOOP], values, count, 2);
    free(values);
  }

  /* a hall's response, 2.5 s of decaying noise, stereo */
  values = stereo(2.5, &count);
  l = r = 0;

  for (size_t i = 0; i < count; i++) {
    const double t = (double)i / RATE;
    const double d = exp(-t * 2.6);

    l += 0.4 * (noise() - l);
    r += 0.4 * (noise() - r);
    values[2 * i] = (float)(l * d);
    values[2 * i + 1] = (float)(r * d);
  }

  values[0] = values[1] = 1;
  wav_out(gen, SAMPLE_FILES[S_IR], values, count, 2);
  free(values);
}

static void sample_path(const GEN *gen, SAMPLE_ID id, char *buf, size_t cap) {
  snprintf(buf, cap, "%s/%s", gen->samples, SAMPLE_FILES[id]);
}

static DAW_DEVICE *sampler(GEN *gen, DAW_CHAIN *chain, SAMPLE_ID id,
                           int one_shot) {
  char path[4200];
  char err[512];
  sample_path(gen, id, path, sizeof path);
  DAW_KEYMAP *keymap = daw_folder_single(gen->p, path, DAW_SAMPLE_HEAD,
                                         one_shot, err, sizeof err);

  if (!keymap) {
    die(path, err);
  }

  return must(daw_sampler_add(chain, keymap), "sampler");
}

static const DAW_SAMPLE *audio(GEN *gen, SAMPLE_ID id) {
  char path[4200];
  char err[512];
  sample_path(gen, id, path, sizeof path);
  const DAW_SAMPLE *sample =
      daw_sample_load(gen->p, path, DAW_SAMPLE_HEAD, err, sizeof err);

  if (!sample) {
    die(path, err);
  }

  return sample;
}

/* --- chains: what tracks usually carry ---------------------------------- */

/* EQ Eight as a mix's usual cut: a low cut, a bell or two */
static DAW_DEVICE *eq(DAW_CHAIN *chain, float low_cut) {
  DAW_DEVICE *eq8 = add(chain, "daw.eq8");
  set(eq8, "band1 on", 1);
  set(eq8, "band1 freq", low_cut);
  set(eq8, "band3 gain", (float)rnd_in(-4, 2));
  set(eq8, "band5 gain", (float)rnd_in(-2, 3));
  set(eq8, "band6 freq", (float)rnd_in(3000, 9000));
  set(eq8, "band6 gain", (float)rnd_in(-3, 3));

  return eq8;
}

static DAW_DEVICE *comp(DAW_CHAIN *chain, float threshold, float ratio) {
  DAW_DEVICE *compressor = add(chain, "daw.compressor");
  set(compressor, "threshold", threshold);
  set(compressor, "ratio", ratio);
  set(compressor, "attack", (float)rnd_in(1, 20));
  set(compressor, "release", (float)rnd_in(40, 200));
  set(compressor, "makeup", 2);

  return compressor;
}

/* a compressor keyed by the kick: the pump */
static DAW_DEVICE *sidechain(GEN *gen, DAW_CHAIN *chain) {
  DAW_DEVICE *device = comp(chain, -30, 8);
  set(device, "attack", 0.5f);
  set(device, "release", 120);

  if (gen->kick && !daw_device_route(device, 1, gen->kick, DAW_TAP_POST_FX)) {
    die("sidechain", "no aux input");
  }

  return device;
}

/* OTT: Multiband Dynamics both ways on every band */
static DAW_DEVICE *ott(DAW_CHAIN *chain, float amount) {
  DAW_DEVICE *multiband = add(chain, "daw.multiband");
  set(multiband, "amount", amount);
  static const char *const B[] = {"low", "mid", "high"};
  char name[64];

  for (int k = 0; k < 3; k++) {
    snprintf(name, sizeof name, "above %s", B[k]);
    set(multiband, name, -30);
    snprintf(name, sizeof name, "above ratio %s", B[k]);
    set(multiband, name, 66);
    snprintf(name, sizeof name, "below %s", B[k]);
    set(multiband, name, -40);
    snprintf(name, sizeof name, "below ratio %s", B[k]);
    set(multiband, name, 4);
  }

  set(multiband, "output", 3);
  return multiband;
}

static DAW_DEVICE *sat(DAW_CHAIN *chain, float drive) {
  DAW_DEVICE *saturator = add(chain, "daw.saturator");
  set(saturator, "drive", drive);
  set(saturator, "curve", (float)(int)rnd_in(0, 3.99));

  return saturator;
}

static void sends(DAW_TRACK *track, float a, float b) {
  track->chain.mixer.send[0] = a;
  track->chain.mixer.send[1] = b;
}

static DAW_TRACK *track(GEN *gen, const char *name, DAW_TRACK_KIND kind,
                        DAW_TRACK *group) {
  DAW_TRACK *track =
      must(daw_track_add(gen->p, name, kind,
                         group ? daw_track_index(gen->p, group) : -1),
           name);
  track->chain.mixer.volume = (float)rnd_in(0.45, 0.85);
  track->chain.mixer.pan = (float)rnd_in(-0.2, 0.2);

  return track;
}

/* --- instruments --------------------------------------------------------- */

static DAW_DEVICE *synth_saw(DAW_CHAIN *chain, float cutoff, int voices) {
  DAW_DEVICE *synth = add(chain, "daw.synth");
  set(synth, "osc1 wave", 2);
  set(synth, "osc2 wave", 2);
  set(synth, "osc2 level", 0.7f);
  set(synth, "osc2 fine", (float)rnd_in(8, 20));
  set(synth, "cutoff", cutoff);
  set(synth, "res", 0.25f);
  set(synth, "voices", (float)voices);

  return synth;
}

/* the FM bass: three operators stacked, feedback on the top one, its
 * filter on an LFO */
static DAW_DEVICE *fm_bass(DAW_CHAIN *chain, float feedback) {
  DAW_DEVICE *fm = add(chain, "daw.fm");
  set(fm, "algorithm", 0);
  set(fm, "mode", 1);
  set(fm, "voices", 1);
  set(fm, "glide", 30);
  set(fm, "volume", -6);
  set(fm, "b level", -8);
  set(fm, "b coarse", 2);
  set(fm, "c level", -14);
  set(fm, "c coarse", 3);
  set(fm, "c feedback", feedback);
  set(fm, "d level", -20);
  set(fm, "d coarse", 1);
  set(fm, "d wave", 3);
  set(fm, "filter", 1);
  set(fm, "cutoff", 600);
  set(fm, "res", 0.4f);
  set(fm, "lfo sync", 1);
  set(fm, "lfo div", 4);
  set(fm, "mod1 src", 1);
  set(fm, "mod1 dst", 9);
  set(fm, "mod1 amount", 0.6f);

  return fm;
}

static DAW_DEVICE *fm_keys(DAW_CHAIN *chain, float ratio, float decay) {
  DAW_DEVICE *fm = add(chain, "daw.fm");
  set(fm, "algorithm", 4);
  set(fm, "voices", 8);
  set(fm, "a decay", decay);
  set(fm, "a sustain", 20);
  set(fm, "b level", -12);
  set(fm, "b coarse", ratio);
  set(fm, "b decay", decay / 2);
  set(fm, "b sustain", 0);
  set(fm, "volume", -10);

  return fm;
}

/* --- the tracks ---------------------------------------------------------- */

typedef struct {
  DAW_TRACK *drums, *bass, *synths, *fx, *vox;
} GROUPS;

static DAW_TRACK *drums_track(GEN *gen, DAW_TRACK *grp, const char *name,
                              SAMPLE_ID id, const int *steps, int every_bar,
                              float vel_jitter) {
  DAW_TRACK *the_track = track(gen, name, DAW_TRACK_MIDI, grp);
  sampler(gen, &the_track->chain, id, 1);
  eq(&the_track->chain, id == S_KICK ? 25 : 120);

  if (id == S_SNARE || id == S_CLAP || id == S_KICK) {
    comp(&the_track->chain, -20, 4);
  }

  if (id == S_SNARE || id == S_CLAP) {
    sends(the_track, 0.25f, 0.1f);
  }

  for (int bar = 0; bar < gen->g->bars; bar += every_bar) {
    DAW_CLIP *clip = bar_clip(the_track, bar, every_bar);
    for (int b = 0; b < every_bar; b++) {
      for (const int *st = steps; *st >= 0; st++) {
        const float value = (float)fmin(1, 0.9 - rnd() * vel_jitter);
        note(clip, (int64_t)b * BAR + *st * STEP, STEP, 60, value);
      }
    }
  }

  if (id == S_KICK && !gen->kick) {
    gen->kick = the_track;
  }

  return the_track;
}

static void drums(GEN *gen, GROUPS *groups) {
  DAW_TRACK *group = groups->drums = track(gen, "Drums", DAW_TRACK_GROUP, NULL);
  eq(&group->chain, 20);
  comp(&group->chain, -14, 3);
  sat(&group->chain, 3);
  DAW_DEVICE *glue = add(&group->chain, "daw.limiter");
  set(glue, "gain", 2);

  static const int K_HALF[] = {0, 10, -1};
  static const int K_FOUR[] = {0, 4, 8, 12, -1};
  static const int K_DNB[] = {0, 10, -1};
  static const int SN_HALF[] = {8, -1};
  static const int SN_BACK[] = {4, 12, -1};
  static const int H8[] = {0, 2, 4, 6, 8, 10, 12, 14, -1};
  static const int H16[] = {0, 1,  2,  3,  4,  5,  6,  7, 8,
                            9, 10, 11, 12, 13, 14, 15, -1};
  static const int OFF[] = {2, 6, 10, 14, -1};
  static const int OPEN[] = {6, 14, -1};
  static const int Q[] = {0, 4, 8, 12, -1};
  static const int GHOST[] = {7, 9, 15, -1};
  static const int PERC[] = {3, 7, 11, 13, -1};
  static const int ONE[] = {0, -1};
  const STYLE style = gen->g->style;

  drums_track(gen, group, "Kick", S_KICK,
              style == HOUSE ? K_FOUR
              : style == DNB ? K_DNB
                             : K_HALF,
              1, 0.05f);
  drums_track(gen, group, "Kick Top", S_RIM, style == HOUSE ? K_FOUR : K_HALF,
              1, 0.1f);
  drums_track(gen, group, "Snare", S_SNARE,
              style == DUBSTEP ? SN_HALF : SN_BACK, 1, 0.05f);
  drums_track(gen, group, "Clap", S_CLAP, style == DUBSTEP ? SN_HALF : SN_BACK,
              1, 0.1f);
  drums_track(gen, group, "Ghost Snare", S_SNARE, GHOST, 1, 0.5f);
  DAW_TRACK *hats = drums_track(gen, group, "Hats", S_HAT,
                                style == HOUSE ? OFF : H8, 1, 0.4f);

  drums_track(gen, group, "Hats 16", S_HAT, H16, 2, 0.6f);
  drums_track(gen, group, "Open Hat", S_OPEN_HAT, style == HOUSE ? OFF : OPEN,
              1, 0.2f);
  drums_track(gen, group, "Ride", S_RIDE, Q, 2, 0.3f);
  drums_track(gen, group, "Shaker", S_SHAKER, H16, 1, 0.5f);
  drums_track(gen, group, "Crash", S_CRASH, ONE, 4, 0.0f);
  drums_track(gen, group, "Perc", S_CONGA, PERC, 1, 0.4f);

  /* the hats' velocities randomised by a MIDI effect, as one does */
  must(daw_chain_insert(&hats->chain, 0, "daw.velocity"), "velocity");

  /* a drum rack of percussion: four pads, a reverb inside it */
  DAW_TRACK *perc_kit_track = track(gen, "Perc Kit", DAW_TRACK_MIDI, group);
  DAW_DEVICE *rack = add(&perc_kit_track->chain, DAW_DRUM_RACK);
  DAW_CHAIN *room_chain = must(daw_rack_add_return(rack, "Room"), "return");
  DAW_DEVICE *room = add(room_chain, "daw.reverb");

  set(room, "decay", 0.8f);
  set(room, "dry/wet", 100);
  static const SAMPLE_ID PADS[] = {S_TOM, S_RIM, S_SHAKER, S_CONGA};

  for (int k = 0; k < 4; k++) {
    DAW_CHAIN *pad_chain =
        must(daw_rack_add_pad(rack, SAMPLE_FILES[PADS[k]], (uint8_t)(36 + k)),
             "pad");
    sampler(gen, pad_chain, PADS[k], 1);
    eq(pad_chain, 80);
    pad_chain->mixer.send[0] = 0.3f;
  }

  eq(&perc_kit_track->chain, 60);
  for (int bar = 0; bar < gen->g->bars; bar++) {
    DAW_CLIP *clip = bar_clip(perc_kit_track, bar, 1);
    for (int st16 = 0; st16 < 16; st16++) {
      if (chance(0.35)) {
        /* drawn one at a time: arguments' order is the compiler's (the
         * velocity first, as gcc did, keeps the projects as they were) */
        const float velocity = (float)rnd_in(0.4, 1);
        note(clip, st16 * STEP, STEP, 36 + (int)(rnd() * 4), velocity);
      }
    }
  }

  /* the fill: a snare roll over the last bar, rising, its filter opening */
  perc_kit_track = track(gen, "Snare Roll", DAW_TRACK_MIDI, group);
  DAW_DEVICE *smp = sampler(gen, &perc_kit_track->chain, S_SNARE, 1);
  eq(&perc_kit_track->chain, 200);
  const int last = gen->g->bars - 1;
  DAW_CLIP *clip = bar_clip(perc_kit_track, last, 1);

  for (int k = 0; k < 32; k++) {
    note(clip, k * STEP / 2, STEP / 2, 60, 0.3f + 0.7f * k / 32);
  }

  const int64_t from = (int64_t)last * BAR;
  const int64_t to = from + BAR;

  ramp(lane(gen, perc_kit_track, smp, "cutoff"), from, to, 0.3f, 1.0f);
  ramp(mixer_lane(gen, perc_kit_track, DAW_MIXER_VOLUME), from, to, 0.5f, 0.9f);
  perc_kit_track = track(gen, "Toms", DAW_TRACK_MIDI, group);
  sampler(gen, &perc_kit_track->chain, S_TOM, 1);
  eq(&perc_kit_track->chain, 60);
  clip = bar_clip(perc_kit_track, last, 1);

  for (int k = 12; k < 16; k++) {
    note(clip, k * STEP, STEP, 60 - (k - 12) * 3, 0.9f);
  }

  /* house and drum & bass lean on a loop; dubstep gets one too, quieter */
  perc_kit_track = track(gen, "Top Loop", DAW_TRACK_AUDIO, group);
  eq(&perc_kit_track->chain, 300);
  comp(&perc_kit_track->chain, -18, 3);
  const DAW_SAMPLE *loop = audio(gen, S_LOOP);

  for (int bar = 0; bar + 1 < gen->g->bars; bar += 2) {
    DAW_CLIP *other_clip =
        must(daw_clip_add_audio(perc_kit_track, (int64_t)bar * BAR, 2 * BAR,
                                loop, 0, RATE),
             "audio clip");
    other_clip->warp = 1;
    other_clip->bpm_milli = 128000;
  }

  /* the drums group's low cut before the drop */
  DAW_DEVICE *geq = group->chain.devices[0];
  ramp(lane(gen, group, geq, "band1 freq"), from - BAR, to, 0.0f, 0.45f);
}

static void bass(GEN *gen, GROUPS *groups) {
  DAW_TRACK *bass_track = groups->bass =
      track(gen, "Bass", DAW_TRACK_GROUP, NULL);
  eq(&bass_track->chain, 30);
  /* a multiband rack: lows clean, mids and highs driven */
  DAW_DEVICE *rack = add(&bass_track->chain, DAW_EFFECT_RACK);
  rack->split = DAW_RACK_BANDS;
  DAW_CHAIN *low_chain = must(daw_rack_add_chain(rack, "Low"), "chain");
  DAW_CHAIN *mid_chain = must(daw_rack_add_chain(rack, "Mid"), "chain");
  DAW_CHAIN *high_chain = must(daw_rack_add_chain(rack, "High"), "chain");

  comp(low_chain, -18, 4);
  sat(mid_chain, 8);
  comp(mid_chain, -20, 3);
  sat(high_chain, 12);
  add(high_chain, "daw.chorus");
  DAW_DEVICE *bott = ott(&bass_track->chain, 40);
  sidechain(gen, &bass_track->chain);
  DAW_DEVICE *limiter = add(&bass_track->chain, "daw.limiter");

  set(limiter, "gain", 3);
  wobble(gen, lane(gen, bass_track, bott, "amount"), 0.2f, 0.6f);

  const STYLE style = gen->g->style;
  /* the main bass: FM, OTT, saturation, the wobble drawn on its cutoff */
  DAW_TRACK *organ_bass_track = track(gen,
                                      style == HOUSE ? "Organ Bass"
                                      : style == DNB ? "Neuro"
                                                     : "Wub",
                                      DAW_TRACK_MIDI, bass_track);
  DAW_DEVICE *fm = fm_bass(&organ_bass_track->chain, style == DNB ? 60 : 35);

  ott(&organ_bass_track->chain, 70);
  sat(&organ_bass_track->chain, 10);
  add(&organ_bass_track->chain, "daw.disperser");
  eq(&organ_bass_track->chain, 35);

  if (style == HOUSE) {
    set(fm, "mod1 amount", 0.1f);
    drawn(gen, lane(gen, organ_bass_track, fm, "cutoff"), 0.3f, 0.6f, STEP * 4);
  }

  else {
    wobble(gen, lane(gen, organ_bass_track, fm, "cutoff"), 0.15f, 0.75f);
  }

  lane(gen, organ_bass_track, fm, "c feedback");
  drawn(gen, organ_bass_track->envs[organ_bass_track->n_envs - 1], 0.2f, 0.8f,
        BAR / 2);

  for (int bar = 0; bar < gen->g->bars; bar++) {
    DAW_CLIP *clip = bar_clip(organ_bass_track, bar, 1);
    const int root = chord_root(gen, bar);

    if (style == HOUSE) {
      for (int k = 2; k < 16; k += 4) {
        note(clip, k * STEP, STEP * 2, root, 0.9f);
      }
    }

    else {
      for (int k = 0; k < 16;) {
        const int len = 1 + (int)(rnd() * 4);
        if (chance(0.75)) {
          note(clip, k * STEP, len * STEP, root + (chance(0.3) ? 12 : 0), 0.9f);
        }

        k += len;
      }
    }
  }

  /* the growl: an instrument rack of FM and the synth, an LFO on both
   * cutoffs, two macros */
  organ_bass_track = track(gen, style == HOUSE ? "Stab Bass" : "Growl",
                           DAW_TRACK_MIDI, bass_track);
  DAW_DEVICE *ir = add(&organ_bass_track->chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *fm_chain = must(daw_rack_add_chain(ir, "FM"), "chain");
  DAW_CHAIN *saw_chain = must(daw_rack_add_chain(ir, "Saw"), "chain");
  DAW_DEVICE *fm2 = fm_bass(fm_chain, 70);

  set(fm2, "transpose", 12);
  sat(fm_chain, 14);
  DAW_DEVICE *sy = synth_saw(saw_chain, 900, 2);

  set(sy, "mode", 1);
  add(saw_chain, "daw.chorus");
  ir->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_LFO;
  ir->params[DAW_RACK_MOD(0, DAW_MOD_SYNC)] = 1;
  ir->params[DAW_RACK_MOD(0, DAW_MOD_DIV)] = 5;
  ir->params[DAW_RACK_MOD(1, DAW_MOD_KIND)] = DAW_MOD_RANDOM;
  ir->params[DAW_RACK_MOD(1, DAW_MOD_SYNC)] = 1;
  ir->params[DAW_RACK_MOD(1, DAW_MOD_DIV)] = 6;
  must(daw_mod_route(ir, 0, fm2, pidx(fm2, "cutoff"), 0.5f), "route");
  must(daw_mod_route(ir, 0, sy, pidx(sy, "cutoff"), 0.4f), "route");
  must(daw_mod_route(ir, 1, fm2, pidx(fm2, "b level"), 0.3f), "route");
  must(daw_macro_map(gen->p, ir, 0, sy, pidx(sy, "res")), "macro");
  must(daw_macro_map(gen->p, ir, 1, fm2, pidx(fm2, "c feedback")), "macro");
  ott(&organ_bass_track->chain, 80);
  add(&organ_bass_track->chain, "daw.disperser");
  eq(&organ_bass_track->chain, 40);

  {
    DAW_ENVELOPE *env = must(daw_env_get(organ_bass_track, DAW_AUTO_DEVICE,
                                         ir->id, DAW_RACK_MACRO(0)),
                             "lane");
    gen->envs++;
    drawn(gen, env, 0, 1, STEP * 2);
  }

  for (int bar = 0; bar < gen->g->bars; bar++) {
    DAW_CLIP *clip = bar_clip(organ_bass_track, bar, 1);
    const int root = chord_root(gen, bar) + 12;

    for (int k = bar % 2 ? 0 : 8; k < (bar % 2 ? 8 : 16); k += 2) {
      if (chance(0.7)) {
        note(clip, k * STEP, STEP * 2, root + (chance(0.25) ? 7 : 0), 0.85f);
      }
    }
  }

  /* reese: two detuned saws, wide */
  organ_bass_track = track(gen, "Reese", DAW_TRACK_MIDI, bass_track);
  DAW_DEVICE *re = synth_saw(&organ_bass_track->chain, 700, 2);

  set(re, "mode", 2);
  add(&organ_bass_track->chain, "daw.chorus");
  ott(&organ_bass_track->chain, 50);
  eq(&organ_bass_track->chain, 50);
  sidechain(gen, &organ_bass_track->chain);
  drawn(gen, lane(gen, organ_bass_track, re, "cutoff"), 0.25f, 0.55f, BAR / 4);

  for (int bar = 0; bar < gen->g->bars; bar++) {
    note(bar_clip(organ_bass_track, bar, 1), 0, BAR, chord_root(gen, bar),
         0.8f);
  }

  /* the `synth`: a sine, mono, ducked */
  organ_bass_track = track(gen, "Sub", DAW_TRACK_MIDI, bass_track);
  DAW_DEVICE *synth = add(&organ_bass_track->chain, "daw.synth");

  set(synth, "osc1 wave", 0);
  set(synth, "mode", 1);
  set(synth, "cutoff", 200);
  sat(&organ_bass_track->chain, 2);
  eq(&organ_bass_track->chain, 25);
  sidechain(gen, &organ_bass_track->chain);
  ramp(mixer_lane(gen, organ_bass_track, DAW_MIXER_VOLUME), 0, gen->len, 0.7f,
       0.8f);

  for (int bar = 0; bar < gen->g->bars; bar++) {
    DAW_CLIP *clip = bar_clip(organ_bass_track, bar, 1);
    note(clip, 0, BAR / 2, chord_root(gen, bar) - 12, 0.9f);
    note(clip, BAR / 2 + STEP * 2, BAR / 2 - STEP * 2,
         chord_root(gen, bar) - 12, 0.9f);
  }

  /* yoi: a vowel-ish saw, its filter drawn */
  organ_bass_track =
      track(gen, style == HOUSE ? "Acid" : "Yoi", DAW_TRACK_MIDI, bass_track);
  DAW_DEVICE *yo = synth_saw(&organ_bass_track->chain, 1200, 1);

  set(yo, "filter mode", 1);
  set(yo, "res", 0.7f);
  set(yo, "mode", 2);
  set(yo, "glide", 60);
  ott(&organ_bass_track->chain, 60);
  sat(&organ_bass_track->chain, 6);
  eq(&organ_bass_track->chain, 80);
  drawn(gen, lane(gen, organ_bass_track, yo, "cutoff"), 0.3f, 0.8f, STEP);

  for (int bar = 1; bar < gen->g->bars; bar += 2) {
    DAW_CLIP *clip = bar_clip(organ_bass_track, bar, 1);
    for (int k = 0; k < 16; k += 3) {
      note(clip, k * STEP, STEP * 2, chord_root(gen, bar) + 12 + (k % 2) * 7,
           0.9f);
    }
  }
}

static void chords_into(GEN *gen, DAW_TRACK *track, int octave, int stab,
                        int voicing) {
  for (int bar = 0; bar < gen->g->bars; bar++) {
    DAW_CLIP *clip = bar_clip(track, bar, 1);
    const int root = chord_root(gen, bar) + 12 * octave;
    static const int V[] = {0, 3, 7, 10, 14};

    for (int k = 0; k < voicing; k++) {
      if (stab) {
        static const int AT[] = {0, 3, 6, 10, 12};
        for (int at = 0; at < 5; at++) {
          note(clip, AT[at] * STEP, STEP * 2, root + V[k], 0.8f);
        }
      }

      else {
        note(clip, 0, BAR, root + V[k], 0.7f);
      }
    }
  }
}

static void melody_into(GEN *gen, DAW_TRACK *track, int octave, int every,
                        double density) {
  int deg = 0;
  for (int bar = 0; bar < gen->g->bars; bar++) {
    DAW_CLIP *clip = bar_clip(track, bar, 1);
    for (int k = 0; k < 16; k += every) {
      if (chance(density)) {
        deg += (int)(rnd() * 5) - 2;
        deg = deg < -3 ? -3 : deg > 9 ? 9 : deg;
        note(clip, k * STEP, every * STEP, scale_note(gen, deg, octave), 0.8f);
      }
    }
  }
}

static void synths(GEN *gen, GROUPS *groups) {
  DAW_TRACK *synths_track = groups->synths =
      track(gen, "Synths", DAW_TRACK_GROUP, NULL);
  DAW_DEVICE *geq = eq(&synths_track->chain, 150);

  sidechain(gen, &synths_track->chain);
  comp(&synths_track->chain, -16, 2);
  drawn(gen, lane(gen, synths_track, geq, "band1 freq"), 0.1f, 0.4f, BAR);

  /* the supersaw: a rack of three detuned saws */
  DAW_TRACK *the_track =
      track(gen, "Supersaw Lead", DAW_TRACK_MIDI, synths_track);
  DAW_DEVICE *rack = add(&the_track->chain, DAW_INSTRUMENT_RACK);

  for (int k = 0; k < 3; k++) {
    char name[16];
    snprintf(name, sizeof name, "Saw %d", k + 1);
    DAW_CHAIN *chain = must(daw_rack_add_chain(rack, name), "chain");
    DAW_DEVICE *device = synth_saw(chain, 6000, 8);

    set(device, "osc2 fine", (float)(k * 9 - 9));
    chain->mixer.pan = (float)(k - 1) * 0.6f;
  }

  rack->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_ENV;
  must(daw_mod_route(rack, 0, rack->chains[0]->devices[0],
                     pidx(rack->chains[0]->devices[0], "cutoff"), 0.3f),
       "route");
  add(&the_track->chain, "daw.chorus");
  ott(&the_track->chain, 30);
  eq(&the_track->chain, 200);
  DAW_DEVICE *delay = add(&the_track->chain, "daw.delay");

  set(delay, "dry/wet", 15);
  sends(the_track, 0.3f, 0.2f);
  melody_into(gen, the_track, 2, 2, 0.6);
  drawn(gen, lane(gen, the_track, delay, "dry/wet"), 0.05f, 0.4f, BAR / 2);

  the_track = track(gen, "Supersaw Chords", DAW_TRACK_MIDI, synths_track);
  synth_saw(&the_track->chain, 5000, 12);
  add(&the_track->chain, "daw.chorus");
  eq(&the_track->chain, 250);
  sidechain(gen, &the_track->chain);
  sends(the_track, 0.25f, 0.0f);
  chords_into(gen, the_track, 1, gen->g->style == HOUSE, 4);
  drawn(gen, mixer_lane(gen, the_track, DAW_MIXER_VOLUME), 0.6f, 0.8f,
        STEP * 4);

  the_track = track(gen, "Pad", DAW_TRACK_MIDI, synths_track);
  DAW_DEVICE *pad = synth_saw(&the_track->chain, 1500, 8);

  set(pad, "attack", 800);
  set(pad, "release", 1500);
  add(&the_track->chain, "daw.chorus");
  DAW_DEVICE *reverb = add(&the_track->chain, "daw.reverb");

  set(reverb, "decay", 4);
  eq(&the_track->chain, 200);
  sidechain(gen, &the_track->chain);
  chords_into(gen, the_track, 1, 0, 4);
  ramp(lane(gen, the_track, pad, "cutoff"), 0, gen->len, 0.3f, 0.7f);

  the_track = track(gen, "Pluck", DAW_TRACK_MIDI, synths_track);
  DAW_DEVICE *arpeggiator = add(&the_track->chain, "daw.arpeggiator");
  set(arpeggiator, "rate", 8);
  DAW_DEVICE *pl = synth_saw(&the_track->chain, 2500, 8);

  set(pl, "decay", 180);
  set(pl, "sustain", 0);
  set(pl, "filter env", 0.6f);
  DAW_DEVICE *delay_device = add(&the_track->chain, "daw.delay");

  set(delay_device, "ping pong", 1);
  eq(&the_track->chain, 300);
  sends(the_track, 0.2f, 0.25f);
  chords_into(gen, the_track, 2, 0, 3);
  drawn(gen, lane(gen, the_track, delay_device, "feedback"), 0.2f, 0.6f, BAR);

  the_track = track(gen, "Bell", DAW_TRACK_MIDI, synths_track);
  fm_keys(&the_track->chain, 4, 1200);
  eq(&the_track->chain, 400);
  sends(the_track, 0.4f, 0.2f);
  melody_into(gen, the_track, 3, 4, 0.5);
  drawn(gen, mixer_lane(gen, the_track, DAW_MIXER_SEND + 0), 0.3f, 0.7f, BAR);

  the_track = track(gen, "Stab", DAW_TRACK_MIDI, synths_track);
  DAW_DEVICE *chord = add(&the_track->chain, "daw.chord");
  (void)chord;
  DAW_DEVICE *sb = synth_saw(&the_track->chain, 3000, 8);

  set(sb, "decay", 250);
  set(sb, "sustain", 0.2f);
  DAW_DEVICE *ss = sat(&the_track->chain, 6);

  eq(&the_track->chain, 200);
  sidechain(gen, &the_track->chain);
  sends(the_track, 0.15f, 0.1f);
  melody_into(gen, the_track, 1, 4, 0.5);
  drawn(gen, lane(gen, the_track, ss, "drive"), 0.1f, 0.5f, BAR / 2);

  the_track = track(gen, "Arp", DAW_TRACK_MIDI, synths_track);
  DAW_DEVICE *arp2 = add(&the_track->chain, "daw.arpeggiator");

  set(arp2, "style", 3);
  set(arp2, "rate", 9);
  fm_keys(&the_track->chain, 2, 300);
  add(&the_track->chain, "daw.delay");
  eq(&the_track->chain, 300);
  chords_into(gen, the_track, 2, 0, 3);

  the_track = track(gen, "Counter Lead", DAW_TRACK_MIDI, synths_track);
  DAW_DEVICE *device = synth_saw(&the_track->chain, 4000, 4);

  set(device, "osc1 wave", 1);
  set(device, "lfo1 rate", 5);
  set(device, "mod1 src", 1);
  set(device, "mod1 dst", 0);
  set(device, "mod1 amount", 0.05f);
  add(&the_track->chain, "daw.delay");
  eq(&the_track->chain, 250);
  sends(the_track, 0.2f, 0.3f);
  melody_into(gen, the_track, 2, 4, 0.4);

  the_track = track(gen, gen->g->style == HOUSE ? "Piano" : "Keys",
                    DAW_TRACK_MIDI, synths_track);
  fm_keys(&the_track->chain, 1, 2000);
  comp(&the_track->chain, -20, 3);
  eq(&the_track->chain, 120);
  sends(the_track, 0.2f, 0.0f);
  chords_into(gen, the_track, 2, 1, 4);

  the_track = track(gen, "Strings", DAW_TRACK_MIDI, synths_track);
  DAW_DEVICE *str = synth_saw(&the_track->chain, 2200, 8);

  set(str, "attack", 400);
  set(str, "lfo1 rate", 5.5f);
  set(str, "mod1 src", 1);
  set(str, "mod1 dst", 0);
  set(str, "mod1 amount", 0.02f);
  eq(&the_track->chain, 200);
  sends(the_track, 0.35f, 0.0f);
  chords_into(gen, the_track, 2, 0, 3);
}

static void fx(GEN *gen, GROUPS *groups) {
  DAW_TRACK *fx_track = groups->fx = track(gen, "FX", DAW_TRACK_GROUP, NULL);
  eq(&fx_track->chain, 100);
  comp(&fx_track->chain, -12, 2);
  drawn(gen, mixer_lane(gen, fx_track, DAW_MIXER_VOLUME), 0.6f, 0.8f, BAR);
  const int last = gen->g->bars - 1;

  DAW_TRACK *riser_track = track(gen, "Riser", DAW_TRACK_AUDIO, fx_track);
  DAW_DEVICE *req = eq(&riser_track->chain, 400);

  add(&riser_track->chain, "daw.reverb");
  sends(riser_track, 0.3f, 0.0f);
  must(daw_clip_add_audio(riser_track,
                          (int64_t)(last - 2 > 0 ? last - 2 : 0) * BAR, 2 * BAR,
                          audio(gen, S_RISER), 0, RATE),
       "audio clip");
  ramp(lane(gen, riser_track, req, "band1 freq"), (int64_t)(last - 2) * BAR,
       (int64_t)last * BAR, 0.2f, 0.6f);
  ramp(mixer_lane(gen, riser_track, DAW_MIXER_VOLUME),
       (int64_t)(last - 2) * BAR, (int64_t)last * BAR, 0.4f, 0.85f);

  riser_track = track(gen, "Downlifter", DAW_TRACK_AUDIO, fx_track);
  eq(&riser_track->chain, 200);
  must(daw_clip_add_audio(riser_track, 0, 2 * BAR, audio(gen, S_DOWN), 0, RATE),
       "audio clip");

  riser_track = track(gen, "Impact", DAW_TRACK_AUDIO, fx_track);
  eq(&riser_track->chain, 30);
  DAW_DEVICE *convolver = add(&riser_track->chain, "daw.convolver");
  char path[4200];
  char err[512];

  sample_path(gen, S_IR, path, sizeof path);
  convolver->data =
      must(daw_sample_load_ir(gen->p, path, err, sizeof err), path);
  set(convolver, "dry/wet", 25);
  must(daw_clip_add_audio(riser_track, 0, BAR, audio(gen, S_IMPACT), 0, RATE),
       "audio clip");
  must(daw_clip_add_audio(riser_track, (int64_t)last * BAR, BAR,
                          audio(gen, S_IMPACT), 0, RATE),
       "audio clip");

  riser_track = track(gen, "Atmos", DAW_TRACK_AUDIO, fx_track);
  eq(&riser_track->chain, 150);
  add(&riser_track->chain, "daw.chorus");
  must(daw_clip_add_audio(riser_track, 0, gen->len, audio(gen, S_ATMOS), 0,
                          RATE),
       "audio clip");
  drawn(gen, mixer_lane(gen, riser_track, DAW_MIXER_PAN), 0.3f, 0.7f, BAR / 2);

  riser_track = track(gen, "Noise Sweep", DAW_TRACK_MIDI, fx_track);
  DAW_DEVICE *synth = add(&riser_track->chain, "daw.synth");

  set(synth, "osc1 wave", 4);
  set(synth, "filter mode", 1);
  eq(&riser_track->chain, 300);
  note(bar_clip(riser_track, 0, gen->g->bars), 0, gen->len, 72, 0.6f);
  wobble(gen, lane(gen, riser_track, synth, "cutoff"), 0.3f, 0.9f);
  drawn(gen, mixer_lane(gen, riser_track, DAW_MIXER_VOLUME), 0.3f, 0.6f, BAR);
}

static void vox(GEN *gen, GROUPS *groups) {
  DAW_TRACK *vox_track = groups->vox = track(gen, "Vox", DAW_TRACK_GROUP, NULL);
  eq(&vox_track->chain, 120);
  comp(&vox_track->chain, -18, 3);
  sidechain(gen, &vox_track->chain);

  DAW_TRACK *vocal_chops_track =
      track(gen, "Vocal Chops", DAW_TRACK_MIDI, vox_track);
  sampler(gen, &vocal_chops_track->chain, S_VOX, 0);
  comp(&vocal_chops_track->chain, -22, 4);
  eq(&vocal_chops_track->chain, 200);
  add(&vocal_chops_track->chain, "daw.delay");
  sends(vocal_chops_track, 0.3f, 0.2f);
  melody_into(gen, vocal_chops_track, 2, 2, 0.5);

  vocal_chops_track = track(gen, "Vocal Phrase", DAW_TRACK_AUDIO, vox_track);
  comp(&vocal_chops_track->chain, -20, 4);
  eq(&vocal_chops_track->chain, 150);
  sat(&vocal_chops_track->chain, 2);
  sends(vocal_chops_track, 0.2f, 0.15f);
  const DAW_SAMPLE *ph = audio(gen, S_PHRASE);

  for (int bar = 0; bar + 1 < gen->g->bars; bar += 2) {
    DAW_CLIP *clip =
        must(daw_clip_add_audio(vocal_chops_track, (int64_t)bar * BAR, 2 * BAR,
                                ph, 0, RATE),
             "audio clip");
    clip->warp = 1;
    clip->bpm_milli = 120000;
  }

  vocal_chops_track = track(gen, "Vox Throw", DAW_TRACK_AUDIO, vox_track);
  eq(&vocal_chops_track->chain, 300);
  DAW_DEVICE *delay = add(&vocal_chops_track->chain, "daw.delay");

  set(delay, "feedback", 60);
  add(&vocal_chops_track->chain, "daw.reverb");
  must(daw_clip_add_audio(vocal_chops_track, (int64_t)(gen->g->bars - 2) * BAR,
                          BAR, ph, RATE / 2, RATE),
       "audio clip");
  drawn(gen, mixer_lane(gen, vocal_chops_track, DAW_MIXER_SEND + 1), 0.2f, 0.9f,
        BAR / 2);
  drawn(gen, lane(gen, vocal_chops_track, delay, "dry/wet"), 0.2f, 0.7f,
        BAR / 2);
}

static void returns(GEN *gen) {
  DAW_TRACK *a_reverb_track = track(gen, "A Reverb", DAW_TRACK_RETURN, NULL);
  DAW_DEVICE *reverb = add(&a_reverb_track->chain, "daw.reverb");

  set(reverb, "dry/wet", 100);
  set(reverb, "decay", 3.5f);
  eq(&a_reverb_track->chain, 250);
  ramp(lane(gen, a_reverb_track, reverb, "decay"), 0, gen->len, 0.3f, 0.5f);

  a_reverb_track = track(gen, "B Delay", DAW_TRACK_RETURN, NULL);
  DAW_DEVICE *delay = add(&a_reverb_track->chain, "daw.delay");

  set(delay, "dry/wet", 100);
  set(delay, "ping pong", 1);
  eq(&a_reverb_track->chain, 300);

  a_reverb_track = track(gen, "C Hall", DAW_TRACK_RETURN, NULL);
  DAW_DEVICE *convolver = add(&a_reverb_track->chain, "daw.convolver");
  char path[4200];
  char err[512];

  sample_path(gen, S_IR, path, sizeof path);
  convolver->data =
      must(daw_sample_load_ir(gen->p, path, err, sizeof err), path);
  set(convolver, "dry/wet", 100);
  eq(&a_reverb_track->chain, 200);

  a_reverb_track = track(gen, "D Room", DAW_TRACK_RETURN, NULL);
  DAW_DEVICE *reverb_device = add(&a_reverb_track->chain, "daw.reverb");

  set(reverb_device, "dry/wet", 100);
  set(reverb_device, "decay", 0.7f);
  set(reverb_device, "size", 40);
}

static void master(GEN *gen) {
  DAW_CHAIN *chain = &gen->p->master;
  eq(chain, 20);
  ott(chain, 15);
  comp(chain, -10, 2);
  sat(chain, 1);
  DAW_DEVICE *limiter = add(chain, "daw.limiter");

  set(limiter, "gain", 4);
}

static void build(GEN *gen) {
  DAW_PROJECT *project = gen->p;
  if (!daw_tempo_map_set(&project->tempo, 0,
                         daw_tempo_bpm(gen->g->bpm * 1000, RATE), 4)) {
    die("tempo", "refused");
  }

  project->length = gen->len;
  project->key_root = gen->g->root % 12;
  project->key_scale = 2;
  GROUPS groups = {0};

  drums(gen, &groups);
  bass(gen, &groups);
  synths(gen, &groups);
  fx(gen, &groups);
  vox(gen, &groups);
  returns(gen);
  master(gen);
  /* the sends a return's lane, the reverb sends on the groups */
  groups.synths->chain.mixer.send[2] = 0.15f;
  groups.drums->chain.mixer.send[3] = 0.1f;
}

static void usage(void) {
  fprintf(stderr,
          "usage: genproj OUTDIR [dubstep|house|dnb ...] [--bars N] [--seed S] "
          "[--humanize TICKS]\n");
  exit(2);
}

int main(int argc, char **argv) {
  if (argc < 2) {
    usage();
  }

  const char *out = argv[1];
  const char *pick[8];
  int n_pick = 0;
  int bars = 0;
  uint64_t seed = 1;

  for (int i = 2; i < argc; i++) {
    if (!strcmp(argv[i], "--bars") && i + 1 < argc) {
      bars = atoi(argv[++i]);
    }

    else if (!strcmp(argv[i], "--seed") && i + 1 < argc) {
      seed = strtoull(argv[++i], NULL, 10);
    }

    else if (!strcmp(argv[i], "--humanize") && i + 1 < argc) {
      humanize = atoi(argv[++i]);
      humanize = humanize < 0 ? 0 : humanize;
    }

    else if (argv[i][0] != '-' && n_pick < 8) {
      pick[n_pick++] = argv[i];
    }

    else {
      usage();
    }
  }

  if (mkdir(out, 0755) && errno != EEXIST) {
    die(out, strerror(errno));
  }

  const size_t n_genres = sizeof GENRES / sizeof GENRES[0];
  for (size_t k = 0; k < n_genres; k++) {
    GENRE genre = GENRES[k];
    int wanted = !n_pick;

    for (int i = 0; i < n_pick; i++) {
      wanted |= !strcmp(pick[i], genre.name);
    }

    if (!wanted) {
      continue;
    }

    if (bars > 0) {
      genre.bars = bars;
    }

    rng = seed * 0x9E3779B97F4A7C15ull + k;
    char dir[4096];
    char err[512];

    snprintf(dir, sizeof dir, "%s/%s", out, genre.name);
    if (mkdir(dir, 0755) && errno != EEXIST) {
      die(dir, strerror(errno));
    }

    GEN gen = {.g = &genre, .dir = dir, .len = (int64_t)genre.bars * BAR};
    gen.p = must(daw_project_new(RATE), "project");
    make_samples(&gen);
    build(&gen);

    if (!daw_project_save(gen.p, dir, err, sizeof err)) {
      die(dir, err);
    }

    size_t devices = 0;
    size_t notes = 0;
    size_t clips = 0;

    for (size_t i = 0; i < gen.p->n_tracks; i++) {
      const DAW_TRACK *track = gen.p->tracks[i];
      devices += track->chain.n_devices;
      clips += track->n_clips;

      for (size_t c = 0; c < track->n_clips; c++) {
        notes += track->clips[c]->n_notes;
      }
    }

    printf("%s: %zu tracks, %d lanes, %zu clips, %zu notes, %zu top-level "
           "devices, %u BPM x %d bars\n",
           dir, gen.p->n_tracks, gen.envs, clips, notes, devices, genre.bpm,
           genre.bars);
    daw_project_free(gen.p);
  }

  return 0;
}
