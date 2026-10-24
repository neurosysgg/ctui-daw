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

static int chance(double p) { return rnd() < p; }

static void die(const char *what, const char *why) {
  fprintf(stderr, "genproj: %s: %s\n", what, why);
  exit(1);
}

static void *must(void *p, const char *what) {
  if (!p) {
    die(what, "failed");
  }
  return p;
}

static uint32_t pidx(const DAW_DEVICE *d, const char *name) {
  for (uint32_t i = 0; i < d->type->n_params; i++) {
    if (!strcmp(d->type->params[i].name, name)) {
      return i;
    }
  }
  die(d->type->id, name);
  return 0;
}

static void set(DAW_DEVICE *d, const char *name, float v) {
  d->params[pidx(d, name)] = v;
}

static DAW_DEVICE *add(DAW_CHAIN *c, const char *id) {
  return must(daw_chain_add(c, id), id);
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

static int chord_root(const GEN *s, int bar) {
  return s->g->root + s->g->prog[bar % 4];
}

/* a note of the minor scale over the key's root, `deg` degrees up */
static int scale_note(const GEN *s, int deg, int octave) {
  int o = deg / 7, k = deg % 7;
  if (k < 0) {
    k += 7;
    o--;
  }
  return s->g->root + 12 * (octave + o) + MINOR[k];
}

static DAW_CLIP *bar_clip(DAW_TRACK *t, int bar, int bars) {
  return must(daw_clip_add(t, (int64_t)bar * BAR, (int64_t)bars * BAR), "clip");
}

static int humanize;      /* --humanize's ticks; 0 on the grid */
static uint64_t hrng = 1; /* its own numbers */

static void note(DAW_CLIP *c, int64_t at, int64_t len, int pitch, float vel) {
  if (pitch < 0 || pitch > 127 || at >= c->length) {
    return;
  }
  if (humanize) {
    hrng = hrng * 6364136223846793005ull + 1442695040888963407ull;
    at += (int64_t)(hrng >> 33) % (2 * humanize + 1) - humanize;
    at = at < 0 ? 0 : at >= c->length ? c->length - 1 : at;
  }
  if (at + len > c->length) {
    len = c->length - at;
  }
  if (!daw_clip_note(c, at, len, (uint8_t)pitch, vel)) {
    die("note", "out of memory");
  }
}

/* --- automation ---------------------------------------------------------- */

static DAW_ENVELOPE *lane(GEN *s, DAW_TRACK *t, const DAW_DEVICE *d,
                          const char *param) {
  DAW_ENVELOPE *e =
      must(daw_env_get(t, DAW_AUTO_DEVICE, d->id, pidx(d, param)), "lane");
  s->envs++;
  return e;
}

static DAW_ENVELOPE *mixer_lane(GEN *s, DAW_TRACK *t, uint32_t param) {
  DAW_ENVELOPE *e = must(daw_env_get(t, DAW_AUTO_MIXER, 0, param), "lane");
  s->envs++;
  return e;
}

static void point(DAW_ENVELOPE *e, int64_t tick, float norm) {
  if (daw_env_insert(e, tick, norm < 0 ? 0 : norm > 1 ? 1 : norm) < 0) {
    die("point", "out of memory");
  }
}

/* a ramp from a to b over [from, to) */
static void ramp(DAW_ENVELOPE *e, int64_t from, int64_t to, float a, float b) {
  point(e, from, a);
  point(e, to, b);
}

/* a wobble: a point every `every` ticks between lo and hi, its rate
 * changing bar to bar as a dubstep LFO's does */
static void wobble(GEN *s, DAW_ENVELOPE *e, float lo, float hi) {
  static const int64_t RATES[] = {STEP * 2, STEP, STEP * 4, STEP * 2,
                                  STEP / 2 * 3};
  for (int bar = 0; bar < s->g->bars; bar++) {
    const int64_t every = RATES[bar % 5];
    for (int64_t t = 0; t < BAR; t += every) {
      point(e, (int64_t)bar * BAR + t, (t / every) % 2 ? lo : hi);
    }
  }
}

/* sixteenth steps of random values: an FL user's drawn automation */
static void drawn(GEN *s, DAW_ENVELOPE *e, float lo, float hi, int64_t every) {
  for (int64_t t = 0; t < s->len; t += every) {
    point(e, t, (float)rnd_in(lo, hi));
  }
}

/* --- samples: one shots and loops, synthesised -------------------------- */

static void wav_out(GEN *s, const char *name, const float *v, size_t frames,
                    uint32_t channels) {
  char path[4200], err[512];
  snprintf(path, sizeof path, "%s/%s", s->samples, name);
  DAW_WAV_WRITER *w = daw_wav_create_channels(path, RATE, channels,
                                              DAW_WAV_PCM24, err, sizeof err);
  if (!w || !daw_wav_write(w, v, frames) || !daw_wav_close(w)) {
    die(path, w ? "write failed" : err);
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
static float *mono(double sec, size_t *n) {
  *n = (size_t)(sec * RATE);
  return must(calloc(*n, sizeof(float)), "sample");
}

static float *drum(SAMPLE_ID id, size_t *n) {
  static const double SEC[] = {
      [S_KICK] = 0.5,     [S_SNARE] = 0.35,  [S_CLAP] = 0.4,  [S_HAT] = 0.09,
      [S_OPEN_HAT] = 0.6, [S_RIDE] = 1.6,    [S_CRASH] = 2.5, [S_TOM] = 0.45,
      [S_RIM] = 0.12,     [S_SHAKER] = 0.15, [S_CONGA] = 0.3};
  float *v = mono(SEC[id], n);
  double ph = 0, lp = 0, prev = 0;
  for (size_t i = 0; i < *n; i++) {
    const double t = (double)i / RATE;
    double x = 0;
    switch (id) {
    case S_KICK:
      ph += 2 * M_PI * (48 + 180 * exp(-t * 28)) / RATE;
      x = sin(ph) * exp(-t * 7) + (t < 0.004 ? noise() * 0.4 : 0);
      break;
    case S_SNARE:
      ph += 2 * M_PI * 190 / RATE;
      x = 0.6 * sin(ph) * exp(-t * 25) + 0.7 * noise() * exp(-t * 13);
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
      ph += 2 * M_PI * ((id == S_TOM ? 110 : 260) + 60 * exp(-t * 20)) / RATE;
      x = sin(ph) * exp(-t * (id == S_TOM ? 8 : 14));
      break;
    case S_RIM:
      ph += 2 * M_PI * 820 / RATE;
      x = sin(ph) * exp(-t * 60) + 0.3 * noise() * exp(-t * 90);
      break;
    default:
      break;
    }
    lp += 0.5 * (x - lp);
    v[i] = (float)(0.8 * (id == S_HAT || id == S_OPEN_HAT ? x : lp));
  }
  return v;
}

/* stereo: interleaved, `sec` long */
static float *stereo(double sec, size_t *n) {
  *n = (size_t)(sec * RATE);
  return must(calloc(*n * 2, sizeof(float)), "sample");
}

static void make_samples(GEN *s) {
  snprintf(s->samples, sizeof s->samples, "%s/samples", s->dir);
  if (mkdir(s->samples, 0755) && errno != EEXIST) {
    die(s->samples, strerror(errno));
  }
  size_t n;
  for (int id = S_KICK; id <= S_CONGA; id++) {
    float *v = drum(id, &n);
    wav_out(s, SAMPLE_FILES[id], v, n, 1);
    free(v);
  }
  /* a sung "ah": a saw at A3 through a resonant band, vibrato */
  float *v = mono(1.2, &n);
  double ph = 0, b0 = 0, b1 = 0;
  for (size_t i = 0; i < n; i++) {
    const double t = (double)i / RATE;
    ph += (220 * (1 + 0.006 * sin(2 * M_PI * 5.5 * t))) / RATE;
    const double saw = 2 * (ph - floor(ph)) - 1;
    /* a two-pole resonator near 800 Hz */
    const double w = 2 * M_PI * 800 / RATE, r = 0.97;
    const double y = saw + 2 * r * cos(w) * b0 - r * r * b1;
    b1 = b0;
    b0 = y;
    v[i] = (float)(0.04 * y * fmin(1, t * 40) * fmin(1, (1.2 - t) * 10));
  }
  wav_out(s, SAMPLE_FILES[S_VOX], v, n, 1);
  free(v);
  /* a phrase: the "ah" four times at other pitches, 4 s, stereo */
  v = stereo(4.0, &n);
  ph = 0;
  for (size_t i = 0; i < n; i++) {
    const double t = (double)i / RATE;
    static const double F[] = {220, 261.6, 196, 246.9};
    const int k = (int)(t / 1.0) & 3;
    const double env =
        fmin(1, fmod(t, 1.0) * 30) * fmin(1, (1 - fmod(t, 1.0)) * 6);
    ph += F[k] / RATE;
    const double saw = 2 * (ph - floor(ph)) - 1;
    v[2 * i] = (float)(0.3 * saw * env);
    v[2 * i + 1] = (float)(0.28 * saw * env);
  }
  wav_out(s, SAMPLE_FILES[S_PHRASE], v, n, 2);
  free(v);
  /* noise riser 4 s (a sweeping one-pole), its reverse the downlifter */
  v = stereo(4.0, &n);
  double l = 0, r = 0;
  for (size_t i = 0; i < n; i++) {
    const double t = (double)i / n, a = 0.002 + 0.5 * t * t;
    l += a * (noise() - l);
    r += a * (noise() - r);
    v[2 * i] = (float)(l * t);
    v[2 * i + 1] = (float)(r * t);
  }
  wav_out(s, SAMPLE_FILES[S_RISER], v, n, 2);
  for (size_t i = 0; i < n / 2; i++) {
    for (int c = 0; c < 2; c++) {
      float x = v[2 * i + c];
      v[2 * i + c] = v[2 * (n - 1 - i) + c];
      v[2 * (n - 1 - i) + c] = x;
    }
  }
  wav_out(s, SAMPLE_FILES[S_DOWN], v, n / 4 * 3, 2);
  free(v);
  /* impact: a falling boom and a noise tail, 2 s */
  v = stereo(2.0, &n);
  ph = 0;
  for (size_t i = 0; i < n; i++) {
    const double t = (double)i / RATE;
    ph += 2 * M_PI * (35 + 90 * exp(-t * 6)) / RATE;
    const double x = sin(ph) * exp(-t * 2.2) + 0.2 * noise() * exp(-t * 4);
    v[2 * i] = v[2 * i + 1] = (float)(0.7 * x);
  }
  wav_out(s, SAMPLE_FILES[S_IMPACT], v, n, 2);
  free(v);
  /* atmos: 20 s of slowly moving filtered noise -- past a sample's head,
   * so it streams */
  v = stereo(20.0, &n);
  l = r = 0;
  for (size_t i = 0; i < n; i++) {
    const double t = (double)i / RATE, a = 0.01 + 0.008 * sin(t * 0.7);
    l += a * (noise() - l);
    r += a * (noise() - r);
    v[2 * i] = (float)(l * 0.6);
    v[2 * i + 1] = (float)(r * 0.6);
  }
  wav_out(s, SAMPLE_FILES[S_ATMOS], v, n, 2);
  free(v);
  /* a drum loop, 2 bars at 128 BPM: the one shots mixed into it, warped
   * to the song's tempo */
  {
    const double beat = 60.0 / 128;
    v = stereo(beat * 8, &n);
    size_t kn, sn, hn;
    float *k = drum(S_KICK, &kn), *sn_ = drum(S_SNARE, &sn),
          *h = drum(S_HAT, &hn);
    for (int st = 0; st < 32; st++) {
      const size_t at = (size_t)(st * beat / 4 * RATE);
      const float *src = st % 8 == 0 || st == 10 || st == 26 ? k
                         : st % 8 == 4                       ? sn_
                                                             : h;
      const size_t len = src == k ? kn : src == sn_ ? sn : hn;
      for (size_t i = 0; i < len && at + i < n; i++) {
        v[2 * (at + i)] += src[i] * 0.7f;
        v[2 * (at + i) + 1] += src[i] * 0.7f;
      }
    }
    free(k);
    free(sn_);
    free(h);
    wav_out(s, SAMPLE_FILES[S_LOOP], v, n, 2);
    free(v);
  }
  /* a hall's response, 2.5 s of decaying noise, stereo */
  v = stereo(2.5, &n);
  l = r = 0;
  for (size_t i = 0; i < n; i++) {
    const double t = (double)i / RATE, d = exp(-t * 2.6);
    l += 0.4 * (noise() - l);
    r += 0.4 * (noise() - r);
    v[2 * i] = (float)(l * d);
    v[2 * i + 1] = (float)(r * d);
  }
  v[0] = v[1] = 1;
  wav_out(s, SAMPLE_FILES[S_IR], v, n, 2);
  free(v);
}

static void sample_path(const GEN *s, SAMPLE_ID id, char *buf, size_t cap) {
  snprintf(buf, cap, "%s/%s", s->samples, SAMPLE_FILES[id]);
}

static DAW_DEVICE *sampler(GEN *s, DAW_CHAIN *c, SAMPLE_ID id, int one_shot) {
  char path[4200], err[512];
  sample_path(s, id, path, sizeof path);
  DAW_KEYMAP *k =
      daw_folder_single(s->p, path, DAW_SAMPLE_HEAD, one_shot, err, sizeof err);
  if (!k) {
    die(path, err);
  }
  return must(daw_sampler_add(c, k), "sampler");
}

static const DAW_SAMPLE *audio(GEN *s, SAMPLE_ID id) {
  char path[4200], err[512];
  sample_path(s, id, path, sizeof path);
  const DAW_SAMPLE *smp =
      daw_sample_load(s->p, path, DAW_SAMPLE_HEAD, err, sizeof err);
  if (!smp) {
    die(path, err);
  }
  return smp;
}

/* --- chains: what tracks usually carry ---------------------------------- */

/* EQ Eight as a mix's usual cut: a low cut, a bell or two */
static DAW_DEVICE *eq(DAW_CHAIN *c, float low_cut) {
  DAW_DEVICE *d = add(c, "daw.eq8");
  set(d, "band1 on", 1);
  set(d, "band1 freq", low_cut);
  set(d, "band3 gain", (float)rnd_in(-4, 2));
  set(d, "band5 gain", (float)rnd_in(-2, 3));
  set(d, "band6 freq", (float)rnd_in(3000, 9000));
  set(d, "band6 gain", (float)rnd_in(-3, 3));
  return d;
}

static DAW_DEVICE *comp(DAW_CHAIN *c, float threshold, float ratio) {
  DAW_DEVICE *d = add(c, "daw.compressor");
  set(d, "threshold", threshold);
  set(d, "ratio", ratio);
  set(d, "attack", (float)rnd_in(1, 20));
  set(d, "release", (float)rnd_in(40, 200));
  set(d, "makeup", 2);
  return d;
}

/* a compressor keyed by the kick: the pump */
static DAW_DEVICE *sidechain(GEN *s, DAW_CHAIN *c) {
  DAW_DEVICE *d = comp(c, -30, 8);
  set(d, "attack", 0.5f);
  set(d, "release", 120);
  if (s->kick && !daw_device_route(d, 1, s->kick, DAW_TAP_POST_FX)) {
    die("sidechain", "no aux input");
  }
  return d;
}

/* OTT: Multiband Dynamics both ways on every band */
static DAW_DEVICE *ott(DAW_CHAIN *c, float amount) {
  DAW_DEVICE *d = add(c, "daw.multiband");
  set(d, "amount", amount);
  static const char *const B[] = {"low", "mid", "high"};
  char name[64];
  for (int k = 0; k < 3; k++) {
    snprintf(name, sizeof name, "above %s", B[k]);
    set(d, name, -30);
    snprintf(name, sizeof name, "above ratio %s", B[k]);
    set(d, name, 66);
    snprintf(name, sizeof name, "below %s", B[k]);
    set(d, name, -40);
    snprintf(name, sizeof name, "below ratio %s", B[k]);
    set(d, name, 4);
  }
  set(d, "output", 3);
  return d;
}

static DAW_DEVICE *sat(DAW_CHAIN *c, float drive) {
  DAW_DEVICE *d = add(c, "daw.saturator");
  set(d, "drive", drive);
  set(d, "curve", (float)(int)rnd_in(0, 3.99));
  return d;
}

static void sends(DAW_TRACK *t, float a, float b) {
  t->chain.mixer.send[0] = a;
  t->chain.mixer.send[1] = b;
}

static DAW_TRACK *track(GEN *s, const char *name, DAW_TRACK_KIND kind,
                        DAW_TRACK *group) {
  DAW_TRACK *t = must(daw_track_add(s->p, name, kind,
                                    group ? daw_track_index(s->p, group) : -1),
                      name);
  t->chain.mixer.volume = (float)rnd_in(0.45, 0.85);
  t->chain.mixer.pan = (float)rnd_in(-0.2, 0.2);
  return t;
}

/* --- instruments --------------------------------------------------------- */

static DAW_DEVICE *synth_saw(DAW_CHAIN *c, float cutoff, int voices) {
  DAW_DEVICE *d = add(c, "daw.synth");
  set(d, "osc1 wave", 2);
  set(d, "osc2 wave", 2);
  set(d, "osc2 level", 0.7f);
  set(d, "osc2 fine", (float)rnd_in(8, 20));
  set(d, "cutoff", cutoff);
  set(d, "res", 0.25f);
  set(d, "voices", (float)voices);
  return d;
}

/* the FM bass: three operators stacked, feedback on the top one, its
 * filter on an LFO */
static DAW_DEVICE *fm_bass(DAW_CHAIN *c, float feedback) {
  DAW_DEVICE *d = add(c, "daw.fm");
  set(d, "algorithm", 0);
  set(d, "mode", 1);
  set(d, "voices", 1);
  set(d, "glide", 30);
  set(d, "volume", -6);
  set(d, "b level", -8);
  set(d, "b coarse", 2);
  set(d, "c level", -14);
  set(d, "c coarse", 3);
  set(d, "c feedback", feedback);
  set(d, "d level", -20);
  set(d, "d coarse", 1);
  set(d, "d wave", 3);
  set(d, "filter", 1);
  set(d, "cutoff", 600);
  set(d, "res", 0.4f);
  set(d, "lfo sync", 1);
  set(d, "lfo div", 4);
  set(d, "mod1 src", 1);
  set(d, "mod1 dst", 9);
  set(d, "mod1 amount", 0.6f);
  return d;
}

static DAW_DEVICE *fm_keys(DAW_CHAIN *c, float ratio, float decay) {
  DAW_DEVICE *d = add(c, "daw.fm");
  set(d, "algorithm", 4);
  set(d, "voices", 8);
  set(d, "a decay", decay);
  set(d, "a sustain", 20);
  set(d, "b level", -12);
  set(d, "b coarse", ratio);
  set(d, "b decay", decay / 2);
  set(d, "b sustain", 0);
  set(d, "volume", -10);
  return d;
}

/* --- the tracks ---------------------------------------------------------- */

typedef struct {
  DAW_TRACK *drums, *bass, *synths, *fx, *vox;
} GROUPS;

static DAW_TRACK *drums_track(GEN *s, DAW_TRACK *grp, const char *name,
                              SAMPLE_ID id, const int *steps, int every_bar,
                              float vel_jitter) {
  DAW_TRACK *t = track(s, name, DAW_TRACK_MIDI, grp);
  sampler(s, &t->chain, id, 1);
  eq(&t->chain, id == S_KICK ? 25 : 120);
  if (id == S_SNARE || id == S_CLAP || id == S_KICK) {
    comp(&t->chain, -20, 4);
  }
  if (id == S_SNARE || id == S_CLAP) {
    sends(t, 0.25f, 0.1f);
  }
  for (int bar = 0; bar < s->g->bars; bar += every_bar) {
    DAW_CLIP *c = bar_clip(t, bar, every_bar);
    for (int b = 0; b < every_bar; b++) {
      for (const int *st = steps; *st >= 0; st++) {
        const float v = (float)fmin(1, 0.9 - rnd() * vel_jitter);
        note(c, (int64_t)b * BAR + *st * STEP, STEP, 60, v);
      }
    }
  }
  if (id == S_KICK && !s->kick) {
    s->kick = t;
  }
  return t;
}

static void drums(GEN *s, GROUPS *gr) {
  DAW_TRACK *g = gr->drums = track(s, "Drums", DAW_TRACK_GROUP, NULL);
  eq(&g->chain, 20);
  comp(&g->chain, -14, 3);
  sat(&g->chain, 3);
  DAW_DEVICE *glue = add(&g->chain, "daw.limiter");
  set(glue, "gain", 2);

  static const int K_HALF[] = {0, 10, -1}, K_FOUR[] = {0, 4, 8, 12, -1},
                   K_DNB[] = {0, 10, -1};
  static const int SN_HALF[] = {8, -1}, SN_BACK[] = {4, 12, -1};
  static const int H8[] = {0, 2, 4, 6, 8, 10, 12, 14, -1},
                   H16[] = {0, 1,  2,  3,  4,  5,  6,  7, 8,
                            9, 10, 11, 12, 13, 14, 15, -1},
                   OFF[] = {2, 6, 10, 14, -1}, OPEN[] = {6, 14, -1},
                   Q[] = {0, 4, 8, 12, -1}, GHOST[] = {7, 9, 15, -1},
                   PERC[] = {3, 7, 11, 13, -1}, ONE[] = {0, -1};
  const STYLE st = s->g->style;
  drums_track(s, g, "Kick", S_KICK,
              st == HOUSE ? K_FOUR
              : st == DNB ? K_DNB
                          : K_HALF,
              1, 0.05f);
  drums_track(s, g, "Kick Top", S_RIM, st == HOUSE ? K_FOUR : K_HALF, 1, 0.1f);
  drums_track(s, g, "Snare", S_SNARE, st == DUBSTEP ? SN_HALF : SN_BACK, 1,
              0.05f);
  drums_track(s, g, "Clap", S_CLAP, st == DUBSTEP ? SN_HALF : SN_BACK, 1, 0.1f);
  drums_track(s, g, "Ghost Snare", S_SNARE, GHOST, 1, 0.5f);
  DAW_TRACK *hats =
      drums_track(s, g, "Hats", S_HAT, st == HOUSE ? OFF : H8, 1, 0.4f);
  drums_track(s, g, "Hats 16", S_HAT, H16, 2, 0.6f);
  drums_track(s, g, "Open Hat", S_OPEN_HAT, st == HOUSE ? OFF : OPEN, 1, 0.2f);
  drums_track(s, g, "Ride", S_RIDE, Q, 2, 0.3f);
  drums_track(s, g, "Shaker", S_SHAKER, H16, 1, 0.5f);
  drums_track(s, g, "Crash", S_CRASH, ONE, 4, 0.0f);
  drums_track(s, g, "Perc", S_CONGA, PERC, 1, 0.4f);

  /* the hats' velocities randomised by a MIDI effect, as one does */
  must(daw_chain_insert(&hats->chain, 0, "daw.velocity"), "velocity");

  /* a drum rack of percussion: four pads, a reverb inside it */
  DAW_TRACK *t = track(s, "Perc Kit", DAW_TRACK_MIDI, g);
  DAW_DEVICE *rack = add(&t->chain, DAW_DRUM_RACK);
  DAW_CHAIN *ret = must(daw_rack_add_return(rack, "Room"), "return");
  DAW_DEVICE *room = add(ret, "daw.reverb");
  set(room, "decay", 0.8f);
  set(room, "dry/wet", 100);
  static const SAMPLE_ID PADS[] = {S_TOM, S_RIM, S_SHAKER, S_CONGA};
  for (int k = 0; k < 4; k++) {
    DAW_CHAIN *pad =
        must(daw_rack_add_pad(rack, SAMPLE_FILES[PADS[k]], (uint8_t)(36 + k)),
             "pad");
    sampler(s, pad, PADS[k], 1);
    eq(pad, 80);
    pad->mixer.send[0] = 0.3f;
  }
  eq(&t->chain, 60);
  for (int bar = 0; bar < s->g->bars; bar++) {
    DAW_CLIP *c = bar_clip(t, bar, 1);
    for (int st16 = 0; st16 < 16; st16++) {
      if (chance(0.35)) {
        /* drawn one at a time: arguments' order is the compiler's (the
         * velocity first, as gcc did, keeps the projects as they were) */
        const float vel = (float)rnd_in(0.4, 1);
        note(c, st16 * STEP, STEP, 36 + (int)(rnd() * 4), vel);
      }
    }
  }

  /* the fill: a snare roll over the last bar, rising, its filter opening */
  t = track(s, "Snare Roll", DAW_TRACK_MIDI, g);
  DAW_DEVICE *smp = sampler(s, &t->chain, S_SNARE, 1);
  eq(&t->chain, 200);
  const int last = s->g->bars - 1;
  DAW_CLIP *c = bar_clip(t, last, 1);
  for (int k = 0; k < 32; k++) {
    note(c, k * STEP / 2, STEP / 2, 60, 0.3f + 0.7f * k / 32);
  }
  const int64_t from = (int64_t)last * BAR, to = from + BAR;
  ramp(lane(s, t, smp, "cutoff"), from, to, 0.3f, 1.0f);
  ramp(mixer_lane(s, t, DAW_MIXER_VOLUME), from, to, 0.5f, 0.9f);
  t = track(s, "Toms", DAW_TRACK_MIDI, g);
  sampler(s, &t->chain, S_TOM, 1);
  eq(&t->chain, 60);
  c = bar_clip(t, last, 1);
  for (int k = 12; k < 16; k++) {
    note(c, k * STEP, STEP, 60 - (k - 12) * 3, 0.9f);
  }

  /* house and drum & bass lean on a loop; dubstep gets one too, quieter */
  t = track(s, "Top Loop", DAW_TRACK_AUDIO, g);
  eq(&t->chain, 300);
  comp(&t->chain, -18, 3);
  const DAW_SAMPLE *loop = audio(s, S_LOOP);
  for (int bar = 0; bar + 1 < s->g->bars; bar += 2) {
    DAW_CLIP *a =
        must(daw_clip_add_audio(t, (int64_t)bar * BAR, 2 * BAR, loop, 0, RATE),
             "audio clip");
    a->warp = 1;
    a->bpm_milli = 128000;
  }
  /* the drums group's low cut before the drop */
  DAW_DEVICE *geq = g->chain.devices[0];
  ramp(lane(s, g, geq, "band1 freq"), from - BAR, to, 0.0f, 0.45f);
}

static void bass(GEN *s, GROUPS *gr) {
  DAW_TRACK *g = gr->bass = track(s, "Bass", DAW_TRACK_GROUP, NULL);
  eq(&g->chain, 30);
  /* a multiband rack: lows clean, mids and highs driven */
  DAW_DEVICE *rack = add(&g->chain, DAW_EFFECT_RACK);
  rack->split = DAW_RACK_BANDS;
  DAW_CHAIN *lo = must(daw_rack_add_chain(rack, "Low"), "chain");
  DAW_CHAIN *mid = must(daw_rack_add_chain(rack, "Mid"), "chain");
  DAW_CHAIN *hi = must(daw_rack_add_chain(rack, "High"), "chain");
  comp(lo, -18, 4);
  sat(mid, 8);
  comp(mid, -20, 3);
  sat(hi, 12);
  add(hi, "daw.chorus");
  DAW_DEVICE *bott = ott(&g->chain, 40);
  sidechain(s, &g->chain);
  DAW_DEVICE *lim = add(&g->chain, "daw.limiter");
  set(lim, "gain", 3);
  wobble(s, lane(s, g, bott, "amount"), 0.2f, 0.6f);

  const STYLE st = s->g->style;
  /* the main bass: FM, OTT, saturation, the wobble drawn on its cutoff */
  DAW_TRACK *t = track(s,
                       st == HOUSE ? "Organ Bass"
                       : st == DNB ? "Neuro"
                                   : "Wub",
                       DAW_TRACK_MIDI, g);
  DAW_DEVICE *fm = fm_bass(&t->chain, st == DNB ? 60 : 35);
  ott(&t->chain, 70);
  sat(&t->chain, 10);
  add(&t->chain, "daw.disperser");
  eq(&t->chain, 35);
  if (st == HOUSE) {
    set(fm, "mod1 amount", 0.1f);
    drawn(s, lane(s, t, fm, "cutoff"), 0.3f, 0.6f, STEP * 4);
  } else {
    wobble(s, lane(s, t, fm, "cutoff"), 0.15f, 0.75f);
  }
  lane(s, t, fm, "c feedback");
  drawn(s, t->envs[t->n_envs - 1], 0.2f, 0.8f, BAR / 2);
  for (int bar = 0; bar < s->g->bars; bar++) {
    DAW_CLIP *c = bar_clip(t, bar, 1);
    const int r = chord_root(s, bar);
    if (st == HOUSE) {
      for (int k = 2; k < 16; k += 4) {
        note(c, k * STEP, STEP * 2, r, 0.9f);
      }
    } else {
      for (int k = 0; k < 16;) {
        const int len = 1 + (int)(rnd() * 4);
        if (chance(0.75)) {
          note(c, k * STEP, len * STEP, r + (chance(0.3) ? 12 : 0), 0.9f);
        }
        k += len;
      }
    }
  }

  /* the growl: an instrument rack of FM and the synth, an LFO on both
   * cutoffs, two macros */
  t = track(s, st == HOUSE ? "Stab Bass" : "Growl", DAW_TRACK_MIDI, g);
  DAW_DEVICE *ir = add(&t->chain, DAW_INSTRUMENT_RACK);
  DAW_CHAIN *ca = must(daw_rack_add_chain(ir, "FM"), "chain");
  DAW_CHAIN *cb = must(daw_rack_add_chain(ir, "Saw"), "chain");
  DAW_DEVICE *fm2 = fm_bass(ca, 70);
  set(fm2, "transpose", 12);
  sat(ca, 14);
  DAW_DEVICE *sy = synth_saw(cb, 900, 2);
  set(sy, "mode", 1);
  add(cb, "daw.chorus");
  ir->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_LFO;
  ir->params[DAW_RACK_MOD(0, DAW_MOD_SYNC)] = 1;
  ir->params[DAW_RACK_MOD(0, DAW_MOD_DIV)] = 5;
  ir->params[DAW_RACK_MOD(1, DAW_MOD_KIND)] = DAW_MOD_RANDOM;
  ir->params[DAW_RACK_MOD(1, DAW_MOD_SYNC)] = 1;
  ir->params[DAW_RACK_MOD(1, DAW_MOD_DIV)] = 6;
  must(daw_mod_route(ir, 0, fm2, pidx(fm2, "cutoff"), 0.5f), "route");
  must(daw_mod_route(ir, 0, sy, pidx(sy, "cutoff"), 0.4f), "route");
  must(daw_mod_route(ir, 1, fm2, pidx(fm2, "b level"), 0.3f), "route");
  must(daw_macro_map(s->p, ir, 0, sy, pidx(sy, "res")), "macro");
  must(daw_macro_map(s->p, ir, 1, fm2, pidx(fm2, "c feedback")), "macro");
  ott(&t->chain, 80);
  add(&t->chain, "daw.disperser");
  eq(&t->chain, 40);
  {
    DAW_ENVELOPE *e = must(
        daw_env_get(t, DAW_AUTO_DEVICE, ir->id, DAW_RACK_MACRO(0)), "lane");
    s->envs++;
    drawn(s, e, 0, 1, STEP * 2);
  }
  for (int bar = 0; bar < s->g->bars; bar++) {
    DAW_CLIP *c = bar_clip(t, bar, 1);
    const int r = chord_root(s, bar) + 12;
    for (int k = bar % 2 ? 0 : 8; k < (bar % 2 ? 8 : 16); k += 2) {
      if (chance(0.7)) {
        note(c, k * STEP, STEP * 2, r + (chance(0.25) ? 7 : 0), 0.85f);
      }
    }
  }

  /* reese: two detuned saws, wide */
  t = track(s, "Reese", DAW_TRACK_MIDI, g);
  DAW_DEVICE *re = synth_saw(&t->chain, 700, 2);
  set(re, "mode", 2);
  add(&t->chain, "daw.chorus");
  ott(&t->chain, 50);
  eq(&t->chain, 50);
  sidechain(s, &t->chain);
  drawn(s, lane(s, t, re, "cutoff"), 0.25f, 0.55f, BAR / 4);
  for (int bar = 0; bar < s->g->bars; bar++) {
    note(bar_clip(t, bar, 1), 0, BAR, chord_root(s, bar), 0.8f);
  }

  /* the sub: a sine, mono, ducked */
  t = track(s, "Sub", DAW_TRACK_MIDI, g);
  DAW_DEVICE *sub = add(&t->chain, "daw.synth");
  set(sub, "osc1 wave", 0);
  set(sub, "mode", 1);
  set(sub, "cutoff", 200);
  sat(&t->chain, 2);
  eq(&t->chain, 25);
  sidechain(s, &t->chain);
  ramp(mixer_lane(s, t, DAW_MIXER_VOLUME), 0, s->len, 0.7f, 0.8f);
  for (int bar = 0; bar < s->g->bars; bar++) {
    DAW_CLIP *c = bar_clip(t, bar, 1);
    note(c, 0, BAR / 2, chord_root(s, bar) - 12, 0.9f);
    note(c, BAR / 2 + STEP * 2, BAR / 2 - STEP * 2, chord_root(s, bar) - 12,
         0.9f);
  }

  /* yoi: a vowel-ish saw, its filter drawn */
  t = track(s, st == HOUSE ? "Acid" : "Yoi", DAW_TRACK_MIDI, g);
  DAW_DEVICE *yo = synth_saw(&t->chain, 1200, 1);
  set(yo, "filter mode", 1);
  set(yo, "res", 0.7f);
  set(yo, "mode", 2);
  set(yo, "glide", 60);
  ott(&t->chain, 60);
  sat(&t->chain, 6);
  eq(&t->chain, 80);
  drawn(s, lane(s, t, yo, "cutoff"), 0.3f, 0.8f, STEP);
  for (int bar = 1; bar < s->g->bars; bar += 2) {
    DAW_CLIP *c = bar_clip(t, bar, 1);
    for (int k = 0; k < 16; k += 3) {
      note(c, k * STEP, STEP * 2, chord_root(s, bar) + 12 + (k % 2) * 7, 0.9f);
    }
  }
}

static void chords_into(GEN *s, DAW_TRACK *t, int octave, int stab,
                        int voicing) {
  for (int bar = 0; bar < s->g->bars; bar++) {
    DAW_CLIP *c = bar_clip(t, bar, 1);
    const int r = chord_root(s, bar) + 12 * octave;
    static const int V[] = {0, 3, 7, 10, 14};
    for (int k = 0; k < voicing; k++) {
      if (stab) {
        static const int AT[] = {0, 3, 6, 10, 12};
        for (int a = 0; a < 5; a++) {
          note(c, AT[a] * STEP, STEP * 2, r + V[k], 0.8f);
        }
      } else {
        note(c, 0, BAR, r + V[k], 0.7f);
      }
    }
  }
}

static void melody_into(GEN *s, DAW_TRACK *t, int octave, int every,
                        double density) {
  int deg = 0;
  for (int bar = 0; bar < s->g->bars; bar++) {
    DAW_CLIP *c = bar_clip(t, bar, 1);
    for (int k = 0; k < 16; k += every) {
      if (chance(density)) {
        deg += (int)(rnd() * 5) - 2;
        deg = deg < -3 ? -3 : deg > 9 ? 9 : deg;
        note(c, k * STEP, every * STEP, scale_note(s, deg, octave), 0.8f);
      }
    }
  }
}

static void synths(GEN *s, GROUPS *gr) {
  DAW_TRACK *g = gr->synths = track(s, "Synths", DAW_TRACK_GROUP, NULL);
  DAW_DEVICE *geq = eq(&g->chain, 150);
  sidechain(s, &g->chain);
  comp(&g->chain, -16, 2);
  drawn(s, lane(s, g, geq, "band1 freq"), 0.1f, 0.4f, BAR);

  /* the supersaw: a rack of three detuned saws */
  DAW_TRACK *t = track(s, "Supersaw Lead", DAW_TRACK_MIDI, g);
  DAW_DEVICE *rack = add(&t->chain, DAW_INSTRUMENT_RACK);
  for (int k = 0; k < 3; k++) {
    char name[16];
    snprintf(name, sizeof name, "Saw %d", k + 1);
    DAW_CHAIN *c = must(daw_rack_add_chain(rack, name), "chain");
    DAW_DEVICE *d = synth_saw(c, 6000, 8);
    set(d, "osc2 fine", (float)(k * 9 - 9));
    c->mixer.pan = (float)(k - 1) * 0.6f;
  }
  rack->params[DAW_RACK_MOD(0, DAW_MOD_KIND)] = DAW_MOD_ENV;
  must(daw_mod_route(rack, 0, rack->chains[0]->devices[0],
                     pidx(rack->chains[0]->devices[0], "cutoff"), 0.3f),
       "route");
  add(&t->chain, "daw.chorus");
  ott(&t->chain, 30);
  eq(&t->chain, 200);
  DAW_DEVICE *dly = add(&t->chain, "daw.delay");
  set(dly, "dry/wet", 15);
  sends(t, 0.3f, 0.2f);
  melody_into(s, t, 2, 2, 0.6);
  drawn(s, lane(s, t, dly, "dry/wet"), 0.05f, 0.4f, BAR / 2);

  t = track(s, "Supersaw Chords", DAW_TRACK_MIDI, g);
  synth_saw(&t->chain, 5000, 12);
  add(&t->chain, "daw.chorus");
  eq(&t->chain, 250);
  sidechain(s, &t->chain);
  sends(t, 0.25f, 0.0f);
  chords_into(s, t, 1, s->g->style == HOUSE, 4);
  drawn(s, mixer_lane(s, t, DAW_MIXER_VOLUME), 0.6f, 0.8f, STEP * 4);

  t = track(s, "Pad", DAW_TRACK_MIDI, g);
  DAW_DEVICE *pad = synth_saw(&t->chain, 1500, 8);
  set(pad, "attack", 800);
  set(pad, "release", 1500);
  add(&t->chain, "daw.chorus");
  DAW_DEVICE *pv = add(&t->chain, "daw.reverb");
  set(pv, "decay", 4);
  eq(&t->chain, 200);
  sidechain(s, &t->chain);
  chords_into(s, t, 1, 0, 4);
  ramp(lane(s, t, pad, "cutoff"), 0, s->len, 0.3f, 0.7f);

  t = track(s, "Pluck", DAW_TRACK_MIDI, g);
  DAW_DEVICE *arp = add(&t->chain, "daw.arpeggiator");
  set(arp, "rate", 8);
  DAW_DEVICE *pl = synth_saw(&t->chain, 2500, 8);
  set(pl, "decay", 180);
  set(pl, "sustain", 0);
  set(pl, "filter env", 0.6f);
  DAW_DEVICE *pd = add(&t->chain, "daw.delay");
  set(pd, "ping pong", 1);
  eq(&t->chain, 300);
  sends(t, 0.2f, 0.25f);
  chords_into(s, t, 2, 0, 3);
  drawn(s, lane(s, t, pd, "feedback"), 0.2f, 0.6f, BAR);

  t = track(s, "Bell", DAW_TRACK_MIDI, g);
  fm_keys(&t->chain, 4, 1200);
  eq(&t->chain, 400);
  sends(t, 0.4f, 0.2f);
  melody_into(s, t, 3, 4, 0.5);
  drawn(s, mixer_lane(s, t, DAW_MIXER_SEND + 0), 0.3f, 0.7f, BAR);

  t = track(s, "Stab", DAW_TRACK_MIDI, g);
  DAW_DEVICE *ch = add(&t->chain, "daw.chord");
  (void)ch;
  DAW_DEVICE *sb = synth_saw(&t->chain, 3000, 8);
  set(sb, "decay", 250);
  set(sb, "sustain", 0.2f);
  DAW_DEVICE *ss = sat(&t->chain, 6);
  eq(&t->chain, 200);
  sidechain(s, &t->chain);
  sends(t, 0.15f, 0.1f);
  melody_into(s, t, 1, 4, 0.5);
  drawn(s, lane(s, t, ss, "drive"), 0.1f, 0.5f, BAR / 2);

  t = track(s, "Arp", DAW_TRACK_MIDI, g);
  DAW_DEVICE *arp2 = add(&t->chain, "daw.arpeggiator");
  set(arp2, "style", 3);
  set(arp2, "rate", 9);
  fm_keys(&t->chain, 2, 300);
  add(&t->chain, "daw.delay");
  eq(&t->chain, 300);
  chords_into(s, t, 2, 0, 3);

  t = track(s, "Counter Lead", DAW_TRACK_MIDI, g);
  DAW_DEVICE *cl = synth_saw(&t->chain, 4000, 4);
  set(cl, "osc1 wave", 1);
  set(cl, "lfo1 rate", 5);
  set(cl, "mod1 src", 1);
  set(cl, "mod1 dst", 0);
  set(cl, "mod1 amount", 0.05f);
  add(&t->chain, "daw.delay");
  eq(&t->chain, 250);
  sends(t, 0.2f, 0.3f);
  melody_into(s, t, 2, 4, 0.4);

  t = track(s, s->g->style == HOUSE ? "Piano" : "Keys", DAW_TRACK_MIDI, g);
  fm_keys(&t->chain, 1, 2000);
  comp(&t->chain, -20, 3);
  eq(&t->chain, 120);
  sends(t, 0.2f, 0.0f);
  chords_into(s, t, 2, 1, 4);

  t = track(s, "Strings", DAW_TRACK_MIDI, g);
  DAW_DEVICE *str = synth_saw(&t->chain, 2200, 8);
  set(str, "attack", 400);
  set(str, "lfo1 rate", 5.5f);
  set(str, "mod1 src", 1);
  set(str, "mod1 dst", 0);
  set(str, "mod1 amount", 0.02f);
  eq(&t->chain, 200);
  sends(t, 0.35f, 0.0f);
  chords_into(s, t, 2, 0, 3);
}

static void fx(GEN *s, GROUPS *gr) {
  DAW_TRACK *g = gr->fx = track(s, "FX", DAW_TRACK_GROUP, NULL);
  eq(&g->chain, 100);
  comp(&g->chain, -12, 2);
  drawn(s, mixer_lane(s, g, DAW_MIXER_VOLUME), 0.6f, 0.8f, BAR);
  const int last = s->g->bars - 1;

  DAW_TRACK *t = track(s, "Riser", DAW_TRACK_AUDIO, g);
  DAW_DEVICE *req = eq(&t->chain, 400);
  add(&t->chain, "daw.reverb");
  sends(t, 0.3f, 0.0f);
  must(daw_clip_add_audio(t, (int64_t)(last - 2 > 0 ? last - 2 : 0) * BAR,
                          2 * BAR, audio(s, S_RISER), 0, RATE),
       "audio clip");
  ramp(lane(s, t, req, "band1 freq"), (int64_t)(last - 2) * BAR,
       (int64_t)last * BAR, 0.2f, 0.6f);
  ramp(mixer_lane(s, t, DAW_MIXER_VOLUME), (int64_t)(last - 2) * BAR,
       (int64_t)last * BAR, 0.4f, 0.85f);

  t = track(s, "Downlifter", DAW_TRACK_AUDIO, g);
  eq(&t->chain, 200);
  must(daw_clip_add_audio(t, 0, 2 * BAR, audio(s, S_DOWN), 0, RATE),
       "audio clip");

  t = track(s, "Impact", DAW_TRACK_AUDIO, g);
  eq(&t->chain, 30);
  DAW_DEVICE *cv = add(&t->chain, "daw.convolver");
  char path[4200], err[512];
  sample_path(s, S_IR, path, sizeof path);
  cv->data = must(daw_sample_load_ir(s->p, path, err, sizeof err), path);
  set(cv, "dry/wet", 25);
  must(daw_clip_add_audio(t, 0, BAR, audio(s, S_IMPACT), 0, RATE),
       "audio clip");
  must(daw_clip_add_audio(t, (int64_t)last * BAR, BAR, audio(s, S_IMPACT), 0,
                          RATE),
       "audio clip");

  t = track(s, "Atmos", DAW_TRACK_AUDIO, g);
  eq(&t->chain, 150);
  add(&t->chain, "daw.chorus");
  must(daw_clip_add_audio(t, 0, s->len, audio(s, S_ATMOS), 0, RATE),
       "audio clip");
  drawn(s, mixer_lane(s, t, DAW_MIXER_PAN), 0.3f, 0.7f, BAR / 2);

  t = track(s, "Noise Sweep", DAW_TRACK_MIDI, g);
  DAW_DEVICE *nz = add(&t->chain, "daw.synth");
  set(nz, "osc1 wave", 4);
  set(nz, "filter mode", 1);
  eq(&t->chain, 300);
  note(bar_clip(t, 0, s->g->bars), 0, s->len, 72, 0.6f);
  wobble(s, lane(s, t, nz, "cutoff"), 0.3f, 0.9f);
  drawn(s, mixer_lane(s, t, DAW_MIXER_VOLUME), 0.3f, 0.6f, BAR);
}

static void vox(GEN *s, GROUPS *gr) {
  DAW_TRACK *g = gr->vox = track(s, "Vox", DAW_TRACK_GROUP, NULL);
  eq(&g->chain, 120);
  comp(&g->chain, -18, 3);
  sidechain(s, &g->chain);

  DAW_TRACK *t = track(s, "Vocal Chops", DAW_TRACK_MIDI, g);
  sampler(s, &t->chain, S_VOX, 0);
  comp(&t->chain, -22, 4);
  eq(&t->chain, 200);
  add(&t->chain, "daw.delay");
  sends(t, 0.3f, 0.2f);
  melody_into(s, t, 2, 2, 0.5);

  t = track(s, "Vocal Phrase", DAW_TRACK_AUDIO, g);
  comp(&t->chain, -20, 4);
  eq(&t->chain, 150);
  sat(&t->chain, 2);
  sends(t, 0.2f, 0.15f);
  const DAW_SAMPLE *ph = audio(s, S_PHRASE);
  for (int bar = 0; bar + 1 < s->g->bars; bar += 2) {
    DAW_CLIP *c =
        must(daw_clip_add_audio(t, (int64_t)bar * BAR, 2 * BAR, ph, 0, RATE),
             "audio clip");
    c->warp = 1;
    c->bpm_milli = 120000;
  }

  t = track(s, "Vox Throw", DAW_TRACK_AUDIO, g);
  eq(&t->chain, 300);
  DAW_DEVICE *vd = add(&t->chain, "daw.delay");
  set(vd, "feedback", 60);
  add(&t->chain, "daw.reverb");
  must(daw_clip_add_audio(t, (int64_t)(s->g->bars - 2) * BAR, BAR, ph, RATE / 2,
                          RATE),
       "audio clip");
  drawn(s, mixer_lane(s, t, DAW_MIXER_SEND + 1), 0.2f, 0.9f, BAR / 2);
  drawn(s, lane(s, t, vd, "dry/wet"), 0.2f, 0.7f, BAR / 2);
}

static void returns(GEN *s) {
  DAW_TRACK *t = track(s, "A Reverb", DAW_TRACK_RETURN, NULL);
  DAW_DEVICE *rv = add(&t->chain, "daw.reverb");
  set(rv, "dry/wet", 100);
  set(rv, "decay", 3.5f);
  eq(&t->chain, 250);
  ramp(lane(s, t, rv, "decay"), 0, s->len, 0.3f, 0.5f);

  t = track(s, "B Delay", DAW_TRACK_RETURN, NULL);
  DAW_DEVICE *d = add(&t->chain, "daw.delay");
  set(d, "dry/wet", 100);
  set(d, "ping pong", 1);
  eq(&t->chain, 300);

  t = track(s, "C Hall", DAW_TRACK_RETURN, NULL);
  DAW_DEVICE *cv = add(&t->chain, "daw.convolver");
  char path[4200], err[512];
  sample_path(s, S_IR, path, sizeof path);
  cv->data = must(daw_sample_load_ir(s->p, path, err, sizeof err), path);
  set(cv, "dry/wet", 100);
  eq(&t->chain, 200);

  t = track(s, "D Room", DAW_TRACK_RETURN, NULL);
  DAW_DEVICE *rm = add(&t->chain, "daw.reverb");
  set(rm, "dry/wet", 100);
  set(rm, "decay", 0.7f);
  set(rm, "size", 40);
}

static void master(GEN *s) {
  DAW_CHAIN *m = &s->p->master;
  eq(m, 20);
  ott(m, 15);
  comp(m, -10, 2);
  sat(m, 1);
  DAW_DEVICE *lim = add(m, "daw.limiter");
  set(lim, "gain", 4);
}

static void build(GEN *s) {
  DAW_PROJECT *p = s->p;
  if (!daw_tempo_map_set(&p->tempo, 0, daw_tempo_bpm(s->g->bpm * 1000, RATE),
                         4)) {
    die("tempo", "refused");
  }
  p->length = s->len;
  p->key_root = s->g->root % 12;
  p->key_scale = 2;
  GROUPS gr = {0};
  drums(s, &gr);
  bass(s, &gr);
  synths(s, &gr);
  fx(s, &gr);
  vox(s, &gr);
  returns(s);
  master(s);
  /* the sends a return's lane, the reverb sends on the groups */
  gr.synths->chain.mixer.send[2] = 0.15f;
  gr.drums->chain.mixer.send[3] = 0.1f;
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
  int n_pick = 0, bars = 0;
  uint64_t seed = 1;
  for (int i = 2; i < argc; i++) {
    if (!strcmp(argv[i], "--bars") && i + 1 < argc) {
      bars = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--seed") && i + 1 < argc) {
      seed = strtoull(argv[++i], NULL, 10);
    } else if (!strcmp(argv[i], "--humanize") && i + 1 < argc) {
      humanize = atoi(argv[++i]);
      humanize = humanize < 0 ? 0 : humanize;
    } else if (argv[i][0] != '-' && n_pick < 8) {
      pick[n_pick++] = argv[i];
    } else {
      usage();
    }
  }
  if (mkdir(out, 0755) && errno != EEXIST) {
    die(out, strerror(errno));
  }
  const size_t n_genres = sizeof GENRES / sizeof GENRES[0];
  for (size_t k = 0; k < n_genres; k++) {
    GENRE g = GENRES[k];
    int wanted = !n_pick;
    for (int i = 0; i < n_pick; i++) {
      wanted |= !strcmp(pick[i], g.name);
    }
    if (!wanted) {
      continue;
    }
    if (bars > 0) {
      g.bars = bars;
    }
    rng = seed * 0x9E3779B97F4A7C15ull + k;
    char dir[4096], err[512];
    snprintf(dir, sizeof dir, "%s/%s", out, g.name);
    if (mkdir(dir, 0755) && errno != EEXIST) {
      die(dir, strerror(errno));
    }
    GEN s = {.g = &g, .dir = dir, .len = (int64_t)g.bars * BAR};
    s.p = must(daw_project_new(RATE), "project");
    make_samples(&s);
    build(&s);
    if (!daw_project_save(s.p, dir, err, sizeof err)) {
      die(dir, err);
    }
    size_t devices = 0, notes = 0, clips = 0;
    for (size_t i = 0; i < s.p->n_tracks; i++) {
      const DAW_TRACK *t = s.p->tracks[i];
      devices += t->chain.n_devices;
      clips += t->n_clips;
      for (size_t c = 0; c < t->n_clips; c++) {
        notes += t->clips[c]->n_notes;
      }
    }
    printf("%s: %zu tracks, %d lanes, %zu clips, %zu notes, %zu top-level "
           "devices, %u BPM x %d bars\n",
           dir, s.p->n_tracks, s.envs, clips, notes, devices, g.bpm, g.bars);
    daw_project_free(s.p);
  }
  return 0;
}
