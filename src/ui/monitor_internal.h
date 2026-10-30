#ifndef DAW_UI_MONITOR_INTERNAL_H
#define DAW_UI_MONITOR_INTERNAL_H

#include "monitor.h"

#include "analysis/chroma.h"
#include "analysis/spectrum.h"

#define MON_N 8192
#define MON_FRAMES (4 * MON_N)
#define MON_POINTS 1024 /* a scope's trace */
#define MON_PHOSPHOR 256

struct DAW_MON_VIEW {
  const DAW_DEVICE_TYPE *type;
  uint32_t rate;
  int plan_n; /* what the plans are for; 0 none */
  uint64_t written;
  int live; /* it has an instance */

  float x[2 * MON_FRAMES]; /* the ring's newest */
  float mono[MON_FRAMES];  /* its channel */
  float low[MON_N];        /* a quarter of the rate */
  _Alignas(64) float high_power[UDSP_SPECTRUM_SCRATCH];
  _Alignas(64) float low_power[UDSP_SPECTRUM_SCRATCH];
  _Alignas(64) UDSP_SPECTRUM_PLAN high, under;

  /* the spectrum */
  float target[DAW_MON_BANDS], level[DAW_MON_BANDS], peak[DAW_MON_BANDS],
      age[DAW_MON_BANDS];
  unsigned char fall[DAW_MON_LINES][DAW_MON_BANDS];
  int line; /* the newest of fall */

  /* the notes */
  float chroma[12], memory[12], harmony[12];
  DAW_MON_HEARD heard;

  /* the scope */
  float trace[2][MON_POINTS];
  float scope_peak, scope_rms;

  /* the vectorscope */
  float phosphor[MON_PHOSPHOR * MON_PHOSPHOR];
  DAW_MON_STEREO stereo;

  /* the meter */
  DAW_MON_LOUDNESS loud;
  float hist_m[DAW_MON_HISTORY], hist_s[DAW_MON_HISTORY];
  int hist_at;
  double hist_due;
};

/* MIDI note -> Hz, and a note's name ("C3", 60 being C3 as in the roll) */
double daw_mon_note_hz(int note);
void daw_mon_note_name(int note, char *out, size_t cap);

#endif
