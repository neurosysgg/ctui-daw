#include "monitor_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "analysis/analyze.h"
#include "analysis/ballistics.h"
#include "analysis/scope.h"
#include "engine/scale.h"
#include "os/os.h"
#include "ui/keys.h"

#define TIER_HZ 700.0
/* a Hann window's gain, which c-µdsp's spectrum leaves in: a sine's bin is
 * this far under its level */
#define HANN_DB 6.02f
#define CHORD_HZ_LO 100.0f /* a chord read over the bass, under the air */
#define CHORD_HZ_HI 2000.0f

const DAW_MON_COLORS daw_mon_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x2a, 0x30, 0x3a},
    .text = {0xd8, 0xdc, 0xe4},
    .accent = {0x30, 0x90, 0xe0},
    .warm = {0xf0, 0xb0, 0x30},
    .hot = {0xf0, 0x48, 0x38},
};

DAW_MON_VIEW *daw_mon_view_new(const DAW_DEVICE_TYPE *t) {
  DAW_MON_VIEW *v = daw_os_aligned_alloc(64, sizeof *v);
  if (!v) {
    return NULL;
  }
  memset(v, 0, sizeof *v);
  v->type = t;
  for (int b = 0; b < DAW_MON_BANDS; b++) {
    v->level[b] = v->peak[b] = -200.0f;
  }
  v->heard.root = v->heard.chord_root = v->heard.key_root = -1;
  v->loud.momentary = v->loud.shortterm = v->loud.integrated = -INFINITY;
  v->loud.true_peak = v->loud.max_momentary = v->loud.max_short = -INFINITY;
  for (int i = 0; i < DAW_MON_HISTORY; i++) {
    v->hist_m[i] = v->hist_s[i] = -INFINITY;
  }
  return v;
}

void daw_mon_view_free(DAW_MON_VIEW *v) { daw_os_aligned_free(v); }

double daw_mon_note_hz(int note) {
  return 440.0 * pow(2.0, (note - 69) / 12.0);
}

void daw_mon_note_name(int note, char *out, size_t cap) {
  daw_keys_name(note, out, cap);
}

double daw_mon_band_hz(int b) {
  return 20.0 * pow(1000.0, (b + 0.5) / DAW_MON_BANDS);
}

int daw_mon_band_at(double hz) {
  const int b = (int)(log(hz / 20.0) / log(1000.0) * DAW_MON_BANDS);
  return b < 0 ? 0 : (b >= DAW_MON_BANDS ? DAW_MON_BANDS - 1 : b);
}

const float *daw_mon_view_bands(const DAW_MON_VIEW *v) { return v->level; }

void daw_mon_view_heard(const DAW_MON_VIEW *v, DAW_MON_HEARD *out) {
  *out = v->heard;
}

void daw_mon_view_stereo(const DAW_MON_VIEW *v, DAW_MON_STEREO *out) {
  *out = v->stereo;
}

/* --- shared -------------------------------------------------------------- */

/* frames of x's end into mono, as channel says */
static void pick_channel(DAW_MON_VIEW *v, int channel, uint32_t frames) {
  const float *x = v->x + 2 * (MON_FRAMES - frames);
  for (uint32_t i = 0; i < frames; i++) {
    const float l = x[2 * i], r = x[2 * i + 1];
    v->mono[i] = channel == MON_L      ? l
                 : channel == MON_R    ? r
                 : channel == MON_SIDE ? 0.5f * (l - r)
                                       : 0.5f * (l + r);
  }
}

/* mono's n * 4 frames at a quarter of the rate, through two boxes of 4 (a
 * triangle): nulls where it folds down from, flat well under TIER_HZ */
static void decimate(DAW_MON_VIEW *v, int n) {
  static const float TRI[7] = {1 / 16.0f, 2 / 16.0f, 3 / 16.0f, 4 / 16.0f,
                               3 / 16.0f, 2 / 16.0f, 1 / 16.0f};
  for (int j = 0; j < n; j++) {
    float y = 0.0f;
    for (int k = 0; k < 7; k++) {
      const int i = j * 4 + k - 3;
      y += TRI[k] * v->mono[i < 0 ? 0 : (i >= 4 * n ? 4 * n - 1 : i)];
    }
    v->low[j] = y;
  }
}

static void plans(DAW_MON_VIEW *v, int n, uint32_t rate) {
  if (v->plan_n != n || v->rate != rate) {
    udsp_spectrum_plan(&v->high, n, (int)rate, 16);
    udsp_spectrum_plan(&v->under, n, (int)rate / 4, 16);
    v->plan_n = n;
    v->rate = rate;
  }
}

/* --- the spectrum -------------------------------------------------------- */

/* the power over lo..hi Hz of a spectrum of bins bin Hz wide: the largest
 * bin in it, between two bins when it's narrower than one */
static float band_power(const float *p, double bin, double lo, double hi) {
  const double k0 = lo / bin, k1 = hi / bin;
  int a = (int)k0;
  const int b = (int)k1;
  if (a == b) {
    const double t = 0.5 * (k0 + k1) - a;
    return (float)(p[a] * (1.0 - t) + p[a + 1] * t);
  }
  float m = 0.0f;
  for (a++; a <= b; a++) {
    m = p[a] > m ? p[a] : m;
  }
  return m;
}

static void update_spectrum(DAW_MON_VIEW *v, const float *params, uint32_t rate,
                            double dt) {
  static const int SIZES[3] = {2048, 4096, 8192};
  if (params[SP_FREEZE] > 0.5f) {
    return;
  }
  const int size = (int)params[SP_SIZE];
  const int n = SIZES[size < 0 ? 0 : (size > 2 ? 2 : size)];
  plans(v, n, rate);
  pick_channel(v, (int)params[SP_CHANNEL], (uint32_t)(4 * n));
  decimate(v, n);
  udsp_spectrum_power(&v->high, v->mono + 3 * n, v->high_power);
  udsp_spectrum_power(&v->under, v->low, v->low_power);
  const double nyq = rate / 2.0, step = pow(1000.0, 0.5 / DAW_MON_BANDS);
  const float tilt = params[SP_TILT], floor_db = params[SP_FLOOR];
  for (int b = 0; b < DAW_MON_BANDS; b++) {
    const double hz = daw_mon_band_hz(b);
    float db = -200.0f;
    if (hz * step < nyq) {
      const int low = hz < TIER_HZ;
      const double bin = (double)(low ? rate / 4 : rate) / n;
      const float p = band_power(low ? v->low_power : v->high_power, bin,
                                 hz / step, hz * step);
      db = 10.0f * log10f(p + 1e-14f) + HANN_DB +
           tilt * (float)log2(hz / 1000.0);
    }
    v->target[b] = db;
    const float t = (db - floor_db) / -floor_db;
    v->fall[v->line][b] =
        (unsigned char)(t <= 0.0f ? 0 : (t >= 1.0f ? 255 : (int)(t * 255.0f)));
  }
  v->line = (v->line + 1) % DAW_MON_LINES;
  udsp_ballistics(v->level, v->target, DAW_MON_BANDS, (float)dt, 0.0f,
                  params[SP_RELEASE] / 1000.0f);
  udsp_peak_hold(v->peak, v->age, v->level, DAW_MON_BANDS, (float)dt, 1.0f,
                 20.0f);
}

/* --- notes --------------------------------------------------------------- */

static void update_notes(DAW_MON_VIEW *v, const float *params, uint32_t rate,
                         double dt) {
  const float floor_p = powf(10.0f, (params[NT_FLOOR] - HANN_DB) / 10.0f);
  plans(v, MON_N, rate);
  pick_channel(v, (int)params[NT_CHANNEL], MON_FRAMES);
  decimate(v, MON_N);
  udsp_spectrum_power(&v->under, v->low, v->low_power);
  udsp_spectrum_power(&v->high, v->mono + 3 * MON_N, v->high_power);
  UDSP_PEAK p[64];
  size_t n = udsp_chroma_peaks(v->low_power, MON_N, (int)rate / 4, 25.0f,
                               (float)TIER_HZ, floor_p, p, 48);
  n += udsp_chroma_peaks(v->high_power, MON_N, (int)rate, (float)TIER_HZ,
                         4000.0f, floor_p, p + n, 64 - n);
  float now[12] = {0}, mid[12] = {0};
  udsp_chroma_fold(p, n, now);
  for (size_t i = 0; i < n; i++) {
    if (p[i].hz >= CHORD_HZ_LO && p[i].hz <= CHORD_HZ_HI) {
      udsp_chroma_fold(&p[i], 1, mid);
    }
  }
  const float a = (float)(1.0 - exp(-dt / 0.25)),
              b = (float)(1.0 - exp(-dt / params[NT_KEY_TIME]));
  for (int i = 0; i < 12; i++) {
    v->chroma[i] += a * (now[i] - v->chroma[i]);
    v->memory[i] += b * (now[i] - v->memory[i]);
    /* (compressed: a bass's overtones aren't the chord) */
    v->harmony[i] += a * (sqrtf(mid[i]) - v->harmony[i]);
  }
  DAW_MON_HEARD *h = &v->heard;
  const float root = udsp_chroma_root(p, n);
  h->root = n ? udsp_chroma_note(root, NULL) : -1;
  h->chord_root = -1;
  if (n && udsp_chroma_chord(v->harmony, &h->chord_root, &h->chord) < 0.6f) {
    h->chord_root = -1;
  }
  h->key_score = udsp_chroma_key(v->memory, &h->key_root, &h->key_minor);
  h->key_root = h->key_score > 0.0f ? h->key_root : -1;
  /* the strongest, by rising pitch (p already is) */
  h->n_notes = 0;
  float weakest = 0.0f;
  for (int k = 0; k < DAW_MON_NOTES && (size_t)k < n; k++) {
    float best = -1.0f;
    int at = -1;
    for (size_t i = 0; i < n; i++) {
      const int taken = weakest > 0.0f && p[i].power >= weakest;
      if (!taken && p[i].power > best) {
        best = p[i].power;
        at = (int)i;
      }
    }
    if (at < 0) {
      break;
    }
    weakest = best;
    const int note = udsp_chroma_note(p[at].hz, NULL);
    int dup = 0;
    for (int j = 0; j < h->n_notes; j++) {
      dup |= h->note[j] == note;
    }
    if (!dup) {
      int j = h->n_notes++;
      for (; j > 0 && h->note[j - 1] > note; j--) {
        h->note[j] = h->note[j - 1];
        h->cents[j] = h->cents[j - 1];
      }
      h->note[j] = note;
      udsp_chroma_note(p[at].hz, &h->cents[j]);
    }
  }
}

/* --- the scope ------------------------------------------------------------ */

/* point i of MON_POINTS over a trace of UDSP_SCOPE_POINTS */
static float stretched(const float *trace, int i) {
  const int at = i * (UDSP_SCOPE_POINTS - 1);
  const int a = at / (MON_POINTS - 1);
  const int b = a + 1 < UDSP_SCOPE_POINTS ? a + 1 : a;
  const float t = (float)(at % (MON_POINTS - 1)) / (MON_POINTS - 1);
  return trace[a] + (trace[b] - trace[a]) * t;
}

static void update_scope(DAW_MON_VIEW *v, const float *params, uint32_t rate) {
  if (params[SC_FREEZE] > 0.5f) {
    return;
  }
  uint32_t frames = (uint32_t)(params[SC_TIME] * 0.001f * (float)rate);
  frames = frames < 8 ? 8 : (frames > MON_FRAMES ? MON_FRAMES : frames);
  if ((int)params[SC_MODE] == SC_LOCKED) {
    enum { N = 8192 };
    pick_channel(v, MON_LR, N);
    float trace[UDSP_SCOPE_POINTS];
    udsp_scope_extract(v->mono, N, trace);
    for (int i = 0; i < MON_POINTS; i++) {
      v->trace[0][i] = v->trace[1][i] = stretched(trace, i);
    }
  } else {
    const float *x = v->x + 2 * (MON_FRAMES - frames);
    const int mix = (int)params[SC_CHANNEL] == SC_MIX;
    for (int i = 0; i < MON_POINTS; i++) {
      const uint32_t f =
          (uint32_t)((uint64_t)i * (frames - 1) / (MON_POINTS - 1));
      const float l = x[2 * f], r = x[2 * f + 1];
      v->trace[0][i] = mix ? 0.5f * (l + r) : l;
      v->trace[1][i] = mix ? 0.5f * (l + r) : r;
    }
  }
  const float *tail = v->x + 2 * (MON_FRAMES - frames);
  v->scope_peak =
      udsp_analyze_dbfs(udsp_analyze_peak(tail, 2 * (size_t)frames));
  v->scope_rms = udsp_analyze_dbfs(udsp_analyze_rms(tail, 2 * (size_t)frames));
}

/* --- the vectorscope ------------------------------------------------------ */

static void update_stereo(DAW_MON_VIEW *v, const float *params, uint32_t n,
                          double dt) {
  n = n > MON_FRAMES ? MON_FRAMES : n;
  const float keep = (float)exp(-dt / (params[VS_DECAY] / 1000.0));
  for (size_t i = 0; i < MON_PHOSPHOR * MON_PHOSPHOR; i++) {
    v->phosphor[i] *= keep;
  }
  const float zoom = powf(10.0f, params[VS_ZOOM] / 20.0f);
  const float *x = v->x + 2 * (MON_FRAMES - n);
  double ll = 0.0, rr = 0.0, lr = 0.0;
  float peak = 0.0f;
  const float hit = n ? 40.0f / (float)n : 0.0f;
  for (uint32_t i = 0; i < n; i++) {
    const float l = x[2 * i], r = x[2 * i + 1];
    ll += (double)l * l;
    rr += (double)r * r;
    lr += (double)l * r;
    peak = fabsf(l) > peak ? fabsf(l) : peak;
    peak = fabsf(r) > peak ? fabsf(r) : peak;
    /* mid up, side across: a mono signal is the vertical */
    const float sx = (r - l) * 0.7071f * zoom, sy = (l + r) * 0.7071f * zoom;
    const int px = (int)((sx * 0.5f + 0.5f) * (MON_PHOSPHOR - 1) + 0.5f),
              py = (int)((0.5f - sy * 0.5f) * (MON_PHOSPHOR - 1) + 0.5f);
    if (px >= 0 && px < MON_PHOSPHOR && py >= 0 && py < MON_PHOSPHOR) {
      float *cell = &v->phosphor[py * MON_PHOSPHOR + px];
      *cell = *cell + hit > 1.0f ? 1.0f : *cell + hit;
    }
  }
  DAW_MON_STEREO *s = &v->stereo;
  const double norm = sqrt(ll * rr);
  const float corr = norm > 1e-12 ? (float)(lr / norm) : 0.0f;
  const float mm = (float)(ll + rr + 2.0 * lr),
              ss = (float)(ll + rr - 2.0 * lr);
  const float width = mm > 1e-12f ? sqrtf(ss / mm) : 0.0f;
  const float bal =
      ll > 1e-12 && rr > 1e-12 ? 10.0f * (float)log10(rr / ll) : 0.0f;
  const float a = n ? (float)(1.0 - exp(-dt / 0.15)) : 1.0f;
  s->correlation += a * (corr - s->correlation);
  s->width += a * (width - s->width);
  s->balance += a * (bal - s->balance);
  s->peak = udsp_analyze_dbfs(peak);
}

/* --- the meter ------------------------------------------------------------ */

static void update_loudness(DAW_MON_VIEW *v, const void *state, double dt) {
  if (state) {
    daw_mon_loudness_read(state, &v->loud);
  }
  v->hist_due += dt;
  while (v->hist_due >= 0.1) {
    v->hist_due -= 0.1;
    v->hist_m[v->hist_at] = v->loud.momentary;
    v->hist_s[v->hist_at] = v->loud.shortterm;
    v->hist_at = (v->hist_at + 1) % DAW_MON_HISTORY;
  }
}

void daw_mon_view_update(DAW_MON_VIEW *v, const void *state,
                         const float *params, uint32_t rate, double dt) {
  const DAW_MON_RING *r = daw_mon_ring(v->type, state);
  v->live = state != NULL;
  if (v->type == &daw_mon_loudness_type) {
    update_loudness(v, state, dt);
    return;
  }
  uint32_t fresh = 0;
  if (r) {
    const uint64_t w = daw_mon_ring_read(r, v->x, MON_FRAMES);
    const uint64_t since = w > v->written ? w - v->written : 0;
    fresh = since > MON_FRAMES ? MON_FRAMES : (uint32_t)since;
    v->written = w;
  } else {
    memset(v->x, 0, sizeof v->x);
    v->written = 0;
  }
  rate = rate ? rate : 48000;
  if (v->type == &daw_mon_spectrum_type) {
    update_spectrum(v, params, rate, dt);
  } else if (v->type == &daw_mon_notes_type) {
    update_notes(v, params, rate, dt);
  } else if (v->type == &daw_mon_scope_type) {
    update_scope(v, params, rate);
  } else if (v->type == &daw_mon_stereo_type) {
    update_stereo(v, params, fresh, dt);
  }
}

void daw_mon_view_feed(DAW_MON_VIEW *v, const float *x, uint32_t frames,
                       uint32_t rate, double dt) {
  float params[SP_PARAMS];
  for (uint32_t i = 0; i < SP_PARAMS; i++) {
    params[i] = daw_mon_spectrum_type.params[i].def;
  }
  params[SP_SIZE] = 0; /* (its shortest: 4 x 2048 frames, the tap's) */
  params[SP_FREEZE] = 0;
  frames = frames > DAW_MON_TAP_FRAMES ? DAW_MON_TAP_FRAMES : frames;
  memset(v->x, 0, sizeof v->x);
  if (x) {
    memcpy(v->x + 2 * (MON_FRAMES - frames), x, 2 * frames * sizeof *x);
  }
  v->live = x != NULL;
  update_spectrum(v, params, rate ? rate : 48000, dt);
}

/* --- the lines ------------------------------------------------------------ */

DAW_MON_TEXT daw_mon_text(const DAW_DEVICE_TYPE *t) {
  if (t == &daw_mon_loudness_type) {
    return (DAW_MON_TEXT){0, 0, 18};
  }
  if (t == &daw_mon_stereo_type) {
    return (DAW_MON_TEXT){0, 0, 13};
  }
  if (t == &daw_mon_notes_type) {
    return (DAW_MON_TEXT){2, 0, 0};
  }
  if (t == &daw_mon_scope_type) {
    return (DAW_MON_TEXT){1, 0, 0};
  }
  return (DAW_MON_TEXT){0, 1, 0};
}

static void num(char *out, size_t cap, float v) {
  if (isinf(v) || isnan(v)) {
    snprintf(out, cap, "  --.-");
  } else {
    snprintf(out, cap, "%6.1f", (double)v);
  }
}

static void loud_line(const DAW_MON_VIEW *v, const float *params, int i,
                      char *out, size_t cap) {
  const DAW_MON_LOUDNESS *l = &v->loud;
  char n[16];
  switch (i) {
  case 0:
    num(n, sizeof n, l->momentary);
    snprintf(out, cap, "M  %s LUFS", n);
    break;
  case 1:
    num(n, sizeof n, l->shortterm);
    snprintf(out, cap, "S  %s", n);
    break;
  case 2:
    num(n, sizeof n, l->integrated);
    snprintf(out, cap, "I  %s", n);
    break;
  case 3:
    num(n, sizeof n, l->range);
    snprintf(out, cap, "LRA%s LU", n);
    break;
  case 4:
    num(n, sizeof n, l->true_peak);
    snprintf(out, cap, "TP %s dBTP", n);
    break;
  case 5:
    num(n, sizeof n, l->integrated - params[LM_TARGET]);
    snprintf(out, cap, "to target%s", n);
    break;
  case 6:
    num(n, sizeof n, l->max_momentary);
    snprintf(out, cap, "max M %s", n);
    break;
  case 7:
    num(n, sizeof n, l->max_short);
    snprintf(out, cap, "max S %s", n);
    break;
  default:
    break;
  }
}

static void notes_line(const DAW_MON_VIEW *v, int i, char *out, size_t cap) {
  const DAW_MON_HEARD *h = &v->heard;
  if (i == 0) {
    char root[8] = "--", chord[24] = "--", key[32] = "--";
    if (h->root >= 0) {
      daw_mon_note_name(h->root, root, sizeof root);
    }
    if (h->chord_root >= 0) {
      snprintf(chord, sizeof chord, "%s%s", daw_key_name(h->chord_root),
               udsp_chord_name(h->chord));
    }
    if (h->key_root >= 0) {
      snprintf(key, sizeof key, "%s %s", daw_key_name(h->key_root),
               h->key_minor ? "minor" : "major");
    }
    snprintf(out, cap, "Root %-4s Chord %-8s Key %s", root, chord, key);
    return;
  }
  size_t at = 0;
  for (int k = 0; k < h->n_notes && at + 1 < cap; k++) {
    char name[8];
    daw_mon_note_name(h->note[k], name, sizeof name);
    at += (size_t)snprintf(out + at, cap - at, "%s%+d  ", name,
                           (int)lroundf(h->cents[k]));
  }
}

static void stereo_line(const DAW_MON_VIEW *v, int i, char *out, size_t cap) {
  const DAW_MON_STEREO *s = &v->stereo;
  switch (i) {
  case 0:
    snprintf(out, cap, "corr %+.2f", (double)s->correlation);
    break;
  case 1:
    snprintf(out, cap, "width %3.0f %%", (double)(100.0f * s->width));
    break;
  case 2:
    snprintf(out, cap, "bal %+5.1f dB", (double)s->balance);
    break;
  case 3:
    snprintf(out, cap, "peak %5.1f", (double)s->peak);
    break;
  default:
    break;
  }
}

/* the x of hz, of width */
static int hz_x(double hz, int width) {
  return (int)(log(hz / 20.0) / log(1000.0) * width);
}

static void ruler(const float *params, int cells, char *out, size_t cap) {
  size_t have = (size_t)(cells < (int)cap - 1 ? cells : (int)cap - 1);
  memset(out, ' ', have);
  out[have] = '\0';
  char s[8];
  if (params[SP_KEYS] > 0.5f) {
    for (int n = 12; n <= 120; n += 12) {
      const int x = hz_x(daw_mon_note_hz(n), cells);
      daw_mon_note_name(n, s, sizeof s);
      if (x >= 0 && x + (int)strlen(s) <= (int)have) {
        memcpy(out + x, s, strlen(s));
      }
    }
    return;
  }
  static const struct {
    double hz;
    const char *s;
  } MARKS[] = {{50, "50"},   {100, "100"}, {200, "200"}, {500, "500"},
               {1000, "1k"}, {2000, "2k"}, {5000, "5k"}, {10000, "10k"}};
  for (size_t i = 0; i < sizeof MARKS / sizeof *MARKS; i++) {
    const int x = hz_x(MARKS[i].hz, cells);
    if (x + (int)strlen(MARKS[i].s) <= (int)have) {
      memcpy(out + x, MARKS[i].s, strlen(MARKS[i].s));
    }
  }
}

void daw_mon_view_line(const DAW_MON_VIEW *v, const float *params, int i,
                       int cells, char *out, size_t cap) {
  out[0] = '\0';
  if (v->type == &daw_mon_loudness_type) {
    loud_line(v, params, i, out, cap);
  } else if (v->type == &daw_mon_notes_type) {
    notes_line(v, i, out, cap);
  } else if (v->type == &daw_mon_stereo_type) {
    stereo_line(v, i, out, cap);
  } else if (v->type == &daw_mon_scope_type) {
    if (i == 0) {
      snprintf(out, cap, "peak %.1f dB   RMS %.1f dB", (double)v->scope_peak,
               (double)v->scope_rms);
    }
  } else if (i == 0) {
    ruler(params, cells, out, cap);
  }
}
