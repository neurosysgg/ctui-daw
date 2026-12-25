#ifndef DAW_UI_MONITOR_H
#define DAW_UI_MONITOR_H

#include <stddef.h>
#include <stdint.h>

#include "engine/device.h"
#include "engine/monitors/monitor.h"

/* What a monitor (engine/monitors/) shows, the UI side's: its analysis of
 * the ring or the readings each frame it's on screen, and the picture and
 * lines made of them. No drawing here: rgba goes out as a picture or as
 * half blocks (src/ui/screen/monitor_view.c), the suites check the numbers.
 *
 * Nothing here is on the realtime path; an FFT costs a frame's tick. Low
 * notes need a long window and transients a short one, so the spectrum
 * runs two: the input at its rate and at a quarter of it, the second
 * taking over under TIER_HZ. A semitone at 40 Hz is then 2.4 Hz across
 * bins of 2.9 at the default size. */

#define DAW_MON_BANDS 512    /* 20 Hz .. 20 kHz, by log frequency */
#define DAW_MON_LINES 256    /* a waterfall's history */
#define DAW_MON_NOTES 8      /* the strongest named */
#define DAW_MON_HISTORY 1200 /* Loudness: a reading every 100 ms */

typedef struct DAW_MON_VIEW DAW_MON_VIEW;

/* what the pictures are painted in */
typedef struct {
  unsigned char bg[3], grid[3], text[3], accent[3], warm[3], hot[3];
} DAW_MON_COLORS;

/* the fixed ones (no look) */
/* the palette's (palette.c: made again when it changes) */
extern DAW_MON_COLORS daw_mon_colors;

/* NULL out of memory */
DAW_MON_VIEW *daw_mon_view_new(const DAW_DEVICE_TYPE *type);
void daw_mon_view_free(DAW_MON_VIEW *view);

/* dt seconds on: state is the instance's (daw_plan_state; NULL not playing:
 * what's shown falls away), params the device's */
void daw_mon_view_update(DAW_MON_VIEW *view, const void *state,
                         const float *params, uint32_t rate, double dt);

/* a spectrum view (daw_mon_view_new(&daw_mon_spectrum_type)) dt seconds
 * on, of frames (interleaved, <= DAW_MON_TAP_FRAMES; the newest last;
 * NULL: silence) at the Spectrum's defaults -- a device's own tap's (an
 * EQ's, behind its curve) */
void daw_mon_view_feed(DAW_MON_VIEW *view, const float *x, uint32_t frames,
                       uint32_t rate, double dt);

/* the w x h picture (every pixel written, opaque): key_root and key_scale
 * the song's (scale.h), the keys' overlay marks what's in key */
void daw_mon_view_paint(const DAW_MON_VIEW *view, const float *params,
                        int key_root, int key_scale,
                        const DAW_MON_COLORS *colors, unsigned char *rgba,
                        int w, int h);

/* where a picture of cols x rows cells leaves its text: top rows across
 * it, bottom rows, or left columns down it */
typedef struct {
  int top, bottom, left;
} DAW_MON_TEXT;
DAW_MON_TEXT daw_mon_text(const DAW_DEVICE_TYPE *type);

/* line i of that text (out, in cap, ""  past the last); in cells wide (a
 * ruler's made to fit) */
void daw_mon_view_line(const DAW_MON_VIEW *view, const float *params, int i,
                       int cells, char *out, size_t cap);

/* rgba as a PNG, nothing compressed (monpng.c): at path, written beside it
 * and renamed in so a reader never sees half of it; 0 done */
int daw_mon_png_write(const char *path, const unsigned char *rgba, int w,
                      int h);

/* --- for the suites ------------------------------------------------------ */

/* the bytes a w x h PNG takes, and it into out: its length */
size_t daw_mon_png_size(int w, int h);
size_t daw_mon_png(const unsigned char *rgba, int w, int h, unsigned char *out);
uint32_t daw_mon_crc32(uint32_t crc, const void *data, size_t len);

/* band b's centre in Hz, and the band over hz */
double daw_mon_band_hz(int b);
int daw_mon_band_at(double hz);
/* the spectrum's band levels (dB, tilted; DAW_MON_BANDS of them) */
const float *daw_mon_view_bands(const DAW_MON_VIEW *view);

typedef struct {
  int root;       /* MIDI note, -1 none */
  int chord_root; /* a pitch class, -1 none */
  int chord;      /* UDSP_CHORD */
  int key_root;   /* a pitch class, -1 none */
  int key_minor;
  float key_score;
  int n_notes;
  int note[DAW_MON_NOTES]; /* the strongest, by rising pitch */
  float cents[DAW_MON_NOTES];
} DAW_MON_HEARD;
void daw_mon_view_heard(const DAW_MON_VIEW *view, DAW_MON_HEARD *out);

typedef struct {
  float correlation; /* -1..1 */
  float width;       /* side over mid, 0..1+ */
  float balance;     /* dB, > 0 to the right */
  float peak;        /* dBFS */
} DAW_MON_STEREO;
void daw_mon_view_stereo(const DAW_MON_VIEW *view, DAW_MON_STEREO *out);

#endif
