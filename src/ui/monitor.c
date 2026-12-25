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

DAW_MON_COLORS daw_mon_colors = {
    .bg = {0x0c, 0x0e, 0x12},
    .grid = {0x2a, 0x30, 0x3a},
    .text = {0xd8, 0xdc, 0xe4},
    .accent = {0x30, 0x90, 0xe0},
    .warm = {0xf0, 0xb0, 0x30},
    .hot = {0xf0, 0x48, 0x38},
};

DAW_MON_VIEW *daw_mon_view_new(const DAW_DEVICE_TYPE *type) {
  DAW_MON_VIEW *view = daw_os_aligned_alloc(64, sizeof *view);
  if (!view) {
    return NULL;
  }

  memset(view, 0, sizeof *view);
  view->type = type;

  for (int b = 0; b < DAW_MON_BANDS; b++) {
    view->level[b] = view->peak[b] = -200.0f;
  }

  view->heard.root = view->heard.chord_root = view->heard.key_root = -1;
  view->loud.momentary = view->loud.shortterm = view->loud.integrated =
      -INFINITY;
  view->loud.true_peak = view->loud.max_momentary = view->loud.max_short =
      -INFINITY;

  for (int i = 0; i < DAW_MON_HISTORY; i++) {
    view->hist_m[i] = view->hist_s[i] = -INFINITY;
  }

  return view;
}

void daw_mon_view_free(DAW_MON_VIEW *view) { daw_os_aligned_free(view); }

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

const float *daw_mon_view_bands(const DAW_MON_VIEW *view) {
  return view->level;
}

void daw_mon_view_heard(const DAW_MON_VIEW *view, DAW_MON_HEARD *out) {
  *out = view->heard;
}

void daw_mon_view_stereo(const DAW_MON_VIEW *view, DAW_MON_STEREO *out) {
  *out = view->stereo;
}

/* --- shared -------------------------------------------------------------- */

/* frames of x's end into mono, as channel says */
static void pick_channel(DAW_MON_VIEW *view, int channel, uint32_t frames) {
  const float *x = view->x + 2 * (MON_FRAMES - frames);
  for (uint32_t i = 0; i < frames; i++) {
    const float l = x[2 * i];
    const float r = x[2 * i + 1];

    view->mono[i] = channel == MON_L      ? l
                    : channel == MON_R    ? r
                    : channel == MON_SIDE ? 0.5f * (l - r)
                                          : 0.5f * (l + r);
  }
}

/* mono's count * 4 frames at a quarter of the rate, through two boxes of 4 (a
 * triangle): nulls where it folds down from, flat well under TIER_HZ */
static void decimate(DAW_MON_VIEW *view, int count) {
  static const float TRI[7] = {1 / 16.0f, 2 / 16.0f, 3 / 16.0f, 4 / 16.0f,
                               3 / 16.0f, 2 / 16.0f, 1 / 16.0f};
  for (int j = 0; j < count; j++) {
    float y = 0.0f;
    for (int k = 0; k < 7; k++) {
      const int i = j * 4 + k - 3;
      y +=
          TRI[k] * view->mono[i < 0 ? 0 : (i >= 4 * count ? 4 * count - 1 : i)];
    }

    view->low[j] = y;
  }
}

static void plans(DAW_MON_VIEW *view, int count, uint32_t rate) {
  if (view->plan_n != count || view->rate != rate) {
    udsp_spectrum_plan(&view->high, count, (int)rate, 16);
    udsp_spectrum_plan(&view->under, count, (int)rate / 4, 16);
    view->plan_n = count;
    view->rate = rate;
  }
}

/* --- the spectrum -------------------------------------------------------- */

/* the power over lo..hi Hz of a spectrum of bins bin Hz wide: the largest
 * bin in it, between two bins when it's narrower than one */
static float band_power(const float *params, double bin, double lo, double hi) {
  const double k0 = lo / bin;
  const double k1 = hi / bin;
  int a = (int)k0;
  const int b = (int)k1;

  if (a == b) {
    const double t = 0.5 * (k0 + k1) - a;
    return (float)(params[a] * (1.0 - t) + params[a + 1] * t);
  }

  float top = 0.0f;
  for (a++; a <= b; a++) {
    top = params[a] > top ? params[a] : top;
  }

  return top;
}

static void update_spectrum(DAW_MON_VIEW *view, const float *params,
                            uint32_t rate, double dt) {
  static const int SIZES[3] = {2048, 4096, 8192};
  if (params[SP_FREEZE] > 0.5f) {
    return;
  }

  const int size = (int)params[SP_SIZE];
  const int count = SIZES[size < 0 ? 0 : (size > 2 ? 2 : size)];

  plans(view, count, rate);
  pick_channel(view, (int)params[SP_CHANNEL], (uint32_t)(4 * count));
  decimate(view, count);
  udsp_spectrum_power(&view->high, view->mono + 3 * count, view->high_power);
  udsp_spectrum_power(&view->under, view->low, view->low_power);
  const double nyquist = rate / 2.0;
  const double step = pow(1000.0, 0.5 / DAW_MON_BANDS);
  const float tilt = params[SP_TILT];
  const float floor_db = params[SP_FLOOR];

  for (int band = 0; band < DAW_MON_BANDS; band++) {
    const double hz = daw_mon_band_hz(band);
    float db = -200.0f;

    if (hz * step < nyquist) {
      const int low = hz < TIER_HZ;
      const double bin = (double)(low ? rate / 4 : rate) / count;
      const float power = band_power(low ? view->low_power : view->high_power,
                                     bin, hz / step, hz * step);

      db = 10.0f * log10f(power + 1e-14f) + HANN_DB +
           tilt * (float)log2(hz / 1000.0);
    }

    view->target[band] = db;
    const float t = (db - floor_db) / -floor_db;

    view->fall[view->line][band] =
        (unsigned char)(t <= 0.0f ? 0 : (t >= 1.0f ? 255 : (int)(t * 255.0f)));
  }

  view->line = (view->line + 1) % DAW_MON_LINES;
  udsp_ballistics(view->level, view->target, DAW_MON_BANDS, (float)dt, 0.0f,
                  params[SP_RELEASE] / 1000.0f);
  udsp_peak_hold(view->peak, view->age, view->level, DAW_MON_BANDS, (float)dt,
                 1.0f, 20.0f);
}

/* --- notes --------------------------------------------------------------- */

static void update_notes(DAW_MON_VIEW *view, const float *params, uint32_t rate,
                         double dt) {
  const float floor_p = powf(10.0f, (params[NT_FLOOR] - HANN_DB) / 10.0f);
  plans(view, MON_N, rate);
  pick_channel(view, (int)params[NT_CHANNEL], MON_FRAMES);
  decimate(view, MON_N);
  udsp_spectrum_power(&view->under, view->low, view->low_power);
  udsp_spectrum_power(&view->high, view->mono + 3 * MON_N, view->high_power);
  UDSP_PEAK peaks[64];
  size_t len = udsp_chroma_peaks(view->low_power, MON_N, (int)rate / 4, 25.0f,
                                 (float)TIER_HZ, floor_p, peaks, 48);
  len += udsp_chroma_peaks(view->high_power, MON_N, (int)rate, (float)TIER_HZ,
                           4000.0f, floor_p, peaks + len, 64 - len);
  float now[12] = {0};
  float mid[12] = {0};

  udsp_chroma_fold(peaks, len, now);
  for (size_t i = 0; i < len; i++) {
    if (peaks[i].hz >= CHORD_HZ_LO && peaks[i].hz <= CHORD_HZ_HI) {
      udsp_chroma_fold(&peaks[i], 1, mid);
    }
  }

  const float a = (float)(1.0 - exp(-dt / 0.25));
  const float b = (float)(1.0 - exp(-dt / params[NT_KEY_TIME]));

  for (int i = 0; i < 12; i++) {
    view->chroma[i] += a * (now[i] - view->chroma[i]);
    view->memory[i] += b * (now[i] - view->memory[i]);
    /* (compressed: a bass's overtones aren't the chord) */
    view->harmony[i] += a * (sqrtf(mid[i]) - view->harmony[i]);
  }

  DAW_MON_HEARD *h = &view->heard;
  const float root = udsp_chroma_root(peaks, len);

  h->root = len ? udsp_chroma_note(root, NULL) : -1;
  h->chord_root = -1;

  if (len &&
      udsp_chroma_chord(view->harmony, &h->chord_root, &h->chord) < 0.6f) {
    h->chord_root = -1;
  }

  h->key_score = udsp_chroma_key(view->memory, &h->key_root, &h->key_minor);
  h->key_root = h->key_score > 0.0f ? h->key_root : -1;
  /* the strongest, by rising pitch (`peaks` already is) */
  h->n_notes = 0;
  float weakest = 0.0f;

  for (int k = 0; k < DAW_MON_NOTES && (size_t)k < len; k++) {
    float best = -1.0f;
    int at = -1;

    for (size_t i = 0; i < len; i++) {
      const int taken = weakest > 0.0f && peaks[i].power >= weakest;
      if (!taken && peaks[i].power > best) {
        best = peaks[i].power;
        at = (int)i;
      }
    }

    if (at < 0) {
      break;
    }

    weakest = best;
    const int note = udsp_chroma_note(peaks[at].hz, NULL);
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
      udsp_chroma_note(peaks[at].hz, &h->cents[j]);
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

static void update_scope(DAW_MON_VIEW *view, const float *params,
                         uint32_t rate) {
  if (params[SC_FREEZE] > 0.5f) {
    return;
  }

  uint32_t frames = (uint32_t)(params[SC_TIME] * 0.001f * (float)rate);
  frames = frames < 8 ? 8 : (frames > MON_FRAMES ? MON_FRAMES : frames);

  if ((int)params[SC_MODE] == SC_LOCKED) {
    enum { N = 8192 };
    pick_channel(view, MON_LR, N);
    float trace[UDSP_SCOPE_POINTS];

    udsp_scope_extract(view->mono, N, trace);
    for (int i = 0; i < MON_POINTS; i++) {
      view->trace[0][i] = view->trace[1][i] = stretched(trace, i);
    }
  }

  else {
    const float *x = view->x + 2 * (MON_FRAMES - frames);
    const int mix = (int)params[SC_CHANNEL] == SC_MIX;

    for (int i = 0; i < MON_POINTS; i++) {
      const uint32_t frame =
          (uint32_t)((uint64_t)i * (frames - 1) / (MON_POINTS - 1));
      const float l = x[2 * frame];
      const float r = x[2 * frame + 1];

      view->trace[0][i] = mix ? 0.5f * (l + r) : l;
      view->trace[1][i] = mix ? 0.5f * (l + r) : r;
    }
  }

  const float *tail = view->x + 2 * (MON_FRAMES - frames);
  view->scope_peak =
      udsp_analyze_dbfs(udsp_analyze_peak(tail, 2 * (size_t)frames));
  view->scope_rms =
      udsp_analyze_dbfs(udsp_analyze_rms(tail, 2 * (size_t)frames));
}

/* --- the vectorscope ------------------------------------------------------ */

static void update_stereo(DAW_MON_VIEW *view, const float *params,
                          uint32_t count, double dt) {
  count = count > MON_FRAMES ? MON_FRAMES : count;
  const float keep = (float)exp(-dt / (params[VS_DECAY] / 1000.0));

  for (size_t i = 0; i < MON_PHOSPHOR * MON_PHOSPHOR; i++) {
    view->phosphor[i] *= keep;
  }

  const float zoom = powf(10.0f, params[VS_ZOOM] / 20.0f);
  const float *x = view->x + 2 * (MON_FRAMES - count);
  double ll = 0.0;
  double right = 0.0;
  double lr = 0.0;
  float peak = 0.0f;
  const float hit = count ? 40.0f / (float)count : 0.0f;

  for (uint32_t i = 0; i < count; i++) {
    const float l = x[2 * i];
    const float r = x[2 * i + 1];

    ll += (double)l * l;
    right += (double)r * r;
    lr += (double)l * r;
    peak = fabsf(l) > peak ? fabsf(l) : peak;
    peak = fabsf(r) > peak ? fabsf(r) : peak;
    /* mid up, side across: a mono signal is the vertical */
    const float sx = (r - l) * 0.7071f * zoom;
    const float sy = (l + r) * 0.7071f * zoom;
    const int px = (int)((sx * 0.5f + 0.5f) * (MON_PHOSPHOR - 1) + 0.5f);
    const int py = (int)((0.5f - sy * 0.5f) * (MON_PHOSPHOR - 1) + 0.5f);

    if (px >= 0 && px < MON_PHOSPHOR && py >= 0 && py < MON_PHOSPHOR) {
      float *cell = &view->phosphor[py * MON_PHOSPHOR + px];
      *cell = *cell + hit > 1.0f ? 1.0f : *cell + hit;
    }
  }

  DAW_MON_STEREO *mon_stereo = &view->stereo;
  const double norm = sqrt(ll * right);
  const float corr = norm > 1e-12 ? (float)(lr / norm) : 0.0f;
  const float mm = (float)(ll + right + 2.0 * lr);
  const float ss = (float)(ll + right - 2.0 * lr);
  const float width = mm > 1e-12f ? sqrtf(ss / mm) : 0.0f;
  const float bal =
      ll > 1e-12 && right > 1e-12 ? 10.0f * (float)log10(right / ll) : 0.0f;
  const float a = count ? (float)(1.0 - exp(-dt / 0.15)) : 1.0f;

  mon_stereo->correlation += a * (corr - mon_stereo->correlation);
  mon_stereo->width += a * (width - mon_stereo->width);
  mon_stereo->balance += a * (bal - mon_stereo->balance);
  mon_stereo->peak = udsp_analyze_dbfs(peak);
}

/* --- the meter ------------------------------------------------------------ */

static void update_loudness(DAW_MON_VIEW *view, const void *state, double dt) {
  if (state) {
    daw_mon_loudness_read(state, &view->loud);
  }

  view->hist_due += dt;
  while (view->hist_due >= 0.1) {
    view->hist_due -= 0.1;
    view->hist_m[view->hist_at] = view->loud.momentary;
    view->hist_s[view->hist_at] = view->loud.shortterm;
    view->hist_at = (view->hist_at + 1) % DAW_MON_HISTORY;
  }
}

void daw_mon_view_update(DAW_MON_VIEW *view, const void *state,
                         const float *params, uint32_t rate, double dt) {
  const DAW_MON_RING *ring = daw_mon_ring(view->type, state);
  view->live = state != NULL;

  if (view->type == &daw_mon_loudness_type) {
    update_loudness(view, state, dt);
    return;
  }

  uint32_t fresh = 0;
  if (ring) {
    const uint64_t w = daw_mon_ring_read(ring, view->x, MON_FRAMES);
    const uint64_t since = w > view->written ? w - view->written : 0;

    fresh = since > MON_FRAMES ? MON_FRAMES : (uint32_t)since;
    view->written = w;
  }

  else {
    memset(view->x, 0, sizeof view->x);
    view->written = 0;
  }

  rate = rate ? rate : 48000;
  if (view->type == &daw_mon_spectrum_type) {
    update_spectrum(view, params, rate, dt);
  }

  else if (view->type == &daw_mon_notes_type) {
    update_notes(view, params, rate, dt);
  }

  else if (view->type == &daw_mon_scope_type) {
    update_scope(view, params, rate);
  }

  else if (view->type == &daw_mon_stereo_type) {
    update_stereo(view, params, fresh, dt);
  }
}

void daw_mon_view_feed(DAW_MON_VIEW *view, const float *x, uint32_t frames,
                       uint32_t rate, double dt) {
  float params[SP_PARAMS];
  for (uint32_t i = 0; i < SP_PARAMS; i++) {
    params[i] = daw_mon_spectrum_type.params[i].def;
  }

  params[SP_SIZE] = 0; /* (its shortest: 4 x 2048 frames, the tap's) */
  params[SP_FREEZE] = 0;
  frames = frames > DAW_MON_TAP_FRAMES ? DAW_MON_TAP_FRAMES : frames;
  memset(view->x, 0, sizeof view->x);

  if (x) {
    memcpy(view->x + 2 * (MON_FRAMES - frames), x, 2 * frames * sizeof *x);
  }

  view->live = x != NULL;
  update_spectrum(view, params, rate ? rate : 48000, dt);
}

/* --- the lines ------------------------------------------------------------ */

DAW_MON_TEXT daw_mon_text(const DAW_DEVICE_TYPE *type) {
  if (type == &daw_mon_loudness_type) {
    return (DAW_MON_TEXT){0, 0, 18};
  }

  if (type == &daw_mon_stereo_type) {
    return (DAW_MON_TEXT){0, 0, 13};
  }

  if (type == &daw_mon_notes_type) {
    return (DAW_MON_TEXT){2, 0, 0};
  }

  if (type == &daw_mon_scope_type) {
    return (DAW_MON_TEXT){1, 0, 0};
  }

  return (DAW_MON_TEXT){0, 1, 0};
}

static void num(char *out, size_t cap, float value) {
  if (isinf(value) || isnan(value)) {
    snprintf(out, cap, "  --.-");
  }

  else {
    snprintf(out, cap, "%6.1f", (double)value);
  }
}

static void loud_line(const DAW_MON_VIEW *view, const float *params, int i,
                      char *out, size_t cap) {
  const DAW_MON_LOUDNESS *mon_loudness = &view->loud;
  char name[16];

  switch (i) {
  case 0:
    num(name, sizeof name, mon_loudness->momentary);
    snprintf(out, cap, "M  %s LUFS", name);
    break;
  case 1:
    num(name, sizeof name, mon_loudness->shortterm);
    snprintf(out, cap, "S  %s", name);
    break;
  case 2:
    num(name, sizeof name, mon_loudness->integrated);
    snprintf(out, cap, "I  %s", name);
    break;
  case 3:
    num(name, sizeof name, mon_loudness->range);
    snprintf(out, cap, "LRA%s LU", name);
    break;
  case 4:
    num(name, sizeof name, mon_loudness->true_peak);
    snprintf(out, cap, "TP %s dBTP", name);
    break;
  case 5:
    num(name, sizeof name, mon_loudness->integrated - params[LM_TARGET]);
    snprintf(out, cap, "to target%s", name);
    break;
  case 6:
    num(name, sizeof name, mon_loudness->max_momentary);
    snprintf(out, cap, "max M %s", name);
    break;
  case 7:
    num(name, sizeof name, mon_loudness->max_short);
    snprintf(out, cap, "max S %s", name);
    break;
  default:
    break;
  }
}

static void notes_line(const DAW_MON_VIEW *view, int i, char *out, size_t cap) {
  const DAW_MON_HEARD *h = &view->heard;
  if (i == 0) {
    char root[8] = "--";
    char chord[24] = "--";
    char key[32] = "--";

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

static void stereo_line(const DAW_MON_VIEW *view, int i, char *out,
                        size_t cap) {
  const DAW_MON_STEREO *mon_stereo = &view->stereo;
  switch (i) {
  case 0:
    snprintf(out, cap, "corr %+.2f", (double)mon_stereo->correlation);
    break;
  case 1:
    snprintf(out, cap, "width %3.0f %%", (double)(100.0f * mon_stereo->width));
    break;
  case 2:
    snprintf(out, cap, "bal %+5.1f dB", (double)mon_stereo->balance);
    break;
  case 3:
    snprintf(out, cap, "peak %5.1f", (double)mon_stereo->peak);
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
  char text[8];

  if (params[SP_KEYS] > 0.5f) {
    for (int count = 12; count <= 120; count += 12) {
      const int x = hz_x(daw_mon_note_hz(count), cells);
      daw_mon_note_name(count, text, sizeof text);

      if (x >= 0 && x + (int)strlen(text) <= (int)have) {
        memcpy(out + x, text, strlen(text));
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

void daw_mon_view_line(const DAW_MON_VIEW *view, const float *params, int i,
                       int cells, char *out, size_t cap) {
  out[0] = '\0';
  if (view->type == &daw_mon_loudness_type) {
    loud_line(view, params, i, out, cap);
  }

  else if (view->type == &daw_mon_notes_type) {
    notes_line(view, i, out, cap);
  }

  else if (view->type == &daw_mon_stereo_type) {
    stereo_line(view, i, out, cap);
  }

  else if (view->type == &daw_mon_scope_type) {
    if (i == 0) {
      snprintf(out, cap, "peak %.1f dB   RMS %.1f dB", (double)view->scope_peak,
               (double)view->scope_rms);
    }
  }

  else if (i == 0) {
    ruler(params, cells, out, cap);
  }
}
