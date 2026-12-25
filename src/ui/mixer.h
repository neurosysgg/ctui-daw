#ifndef DAW_UI_MIXER_H
#define DAW_UI_MIXER_H

#include "engine/model.h"

/* The Mixer view (d5a, Ableton's): a strip per track, left to right in
 * the Arrangement's order (a folded group's tracks left out), scrolled
 * to keep the selected one in view; the return tracks' (d5b) and the
 * master's at the right edge, apart. A strip, top to bottom: the name,
 * the pan knob and its value, a send a row (A, B, ...), M S ● (a
 * return's Pre / Post in the arm's place), the latency while there's any
 * (d9c: what its fader's input is late by), the fader beside the meters
 * (left, right), the held peak, the volume. No drawing: the screen draws it,
 * the suites check it. Coordinates are cells of the view, from its top left. */

#define DAW_MIX_STRIP_W 9 /* a strip's cells, its separator the last */
#define DAW_MIX_STRIPS 257
/* the least rows a strip takes (the fader 3 tall); without the pan's
 * three, fewer */
#define DAW_MIX_MIN_H 11

typedef struct {
  int track; /* the project's index, -1 the master */
  int col;
  int depth; /* groups it's inside */
} DAW_MIX_STRIP;

typedef struct {
  int w, h;
  int first; /* the first track strip shown: the scroll (kept by layout) */
  DAW_MIX_STRIP strip[DAW_MIX_STRIPS];
  int n;     /* shown, the master's the last */
  int n_all; /* the tracks' strips in all, shown or not */
  /* a strip's parts by row (-1: no room for it); the fader's height;
   * the sends (d5b): a row each from send_row, as many as fit */
  int name_row, pan_row, pan_text_row, button_row, fader_row, fader_h, peak_row,
      vol_row;
  int send_row, n_sends;
  /* the latency's row under the buttons (d9c; -1 none): wanted by the
   * caller while the plan has any, taken from a fader of more than three */
  int lat_wanted, lat_row;
} DAW_MIX_VIEW;

/* the strips for w x h cells, the selected track (its index) in view */
void daw_mix_layout(DAW_MIX_VIEW *view, const DAW_PROJECT *project, int w,
                    int h, int selected);

/* the tracks shown as strips (folded groups' children out), in order:
 * their indices into out, how many; of the first cap tracks */
int daw_mix_tracks(const DAW_PROJECT *project, int *out, int cap);

/* the strip of track (-1 the master), -1 not shown */
int daw_mix_strip_of(const DAW_MIX_VIEW *view, int track);

/* columns inside a strip */
#define DAW_MIX_KNOB_COL 2  /* the pan knob, 4 wide */
#define DAW_MIX_FADER_COL 1 /* 2 wide */
#define DAW_MIX_METER_COL 4 /* left, then right */
#define DAW_MIX_MUTE_COL 1
#define DAW_MIX_SOLO_COL 3
#define DAW_MIX_ARM_COL 5

typedef enum {
  DAW_MIX_HIT_NONE,
  DAW_MIX_HIT_NAME, /* a group's: its fold at the name's start */
  DAW_MIX_HIT_FOLD,
  DAW_MIX_HIT_PAN,
  DAW_MIX_HIT_MUTE,
  DAW_MIX_HIT_SOLO,
  DAW_MIX_HIT_ARM,
  DAW_MIX_HIT_SEND, /* send: which */
  DAW_MIX_HIT_PRE,  /* a return's Pre / Post */
  DAW_MIX_HIT_FADER,
  DAW_MIX_HIT_METER,
  DAW_MIX_HIT_PEAK, /* the held peak's number: a click resets it */
  DAW_MIX_HIT_VOLUME,
  DAW_MIX_HIT_STRIP, /* anywhere else on it */
} DAW_MIX_HIT_KIND;

typedef struct {
  DAW_MIX_HIT_KIND kind;
  int strip, track; /* track: -1 the master */
  int send;
} DAW_MIX_HIT;

DAW_MIX_HIT daw_mix_hit(const DAW_MIX_VIEW *view, const DAW_PROJECT *project,
                        int row, int col);

/* A strip's held peak: the meter's highest LED stays HOLD_MS, then
 * falls to what plays; the number is the loudest since it was reset
 * (Ableton's), clipped once it reached 1 (0 dBFS). */
#define DAW_MIX_HOLD_MS 1500
typedef struct {
  uint32_t id; /* the track's (0 the master), so a strip keeps its own */
  float held;  /* linear */
  long long held_ms;
  float top; /* since the reset */
} DAW_MIX_HOLD;

/* peak now (linear) at now_ms: held updated */
void daw_mix_hold(DAW_MIX_HOLD *hold, float peak, long long now_ms);
static inline int daw_mix_clipped(const DAW_MIX_HOLD *hold) {
  return hold->top >= 1.0f;
}

/* track i's name as a strip shows it: a return's after its letter ("A
 * Reverb"), -1 "Master" */
void daw_mix_label(const DAW_PROJECT *project, int i, char *buf, size_t cap);
/* where return i goes ("→ Master", "→ Bus": the group its output is
 * summed into); 0 (buf empty) when i isn't a return */
int daw_mix_out_label(const DAW_PROJECT *project, int i, char *buf, size_t cap);

/* a pan's text: "C", "37L", "100R" */
void daw_mix_pan_text(float pan, char *buf, size_t cap);
/* a level in dB as a strip shows it ("-6.0", "-inf", "+1.2") */
void daw_mix_db_text(float db, char *buf, size_t cap);

#endif
