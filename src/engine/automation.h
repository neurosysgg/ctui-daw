#ifndef DAW_AUTOMATION_H
#define DAW_AUTOMATION_H

#include <stddef.h>
#include <stdint.h>

#include "model.h"

/* Automation (d5c, Ableton's envelopes): a track's lanes, each moving
 * one parameter along the timeline -- a device's on the track (by its
 * id and the parameter's index) or the track's own mixer's (volume, pan,
 * a send). A lane is breakpoints, each a value along the parameter's
 * travel (0..1: daw_param_to_norm's, so a cutoff's lane bends as its
 * knob turns) and the curve of the segment after it. Before the first
 * point the lane holds the first's value, after the last the last's.
 *
 * A lane on a placeholder (missing.h; an import's: fl3) holds the
 * parameter's index in the plugin's list: inert -- no info for it -- and
 * saved by that index until the plugin loads (daw_plugins_resolve moves
 * it onto the plugin).
 *
 * A hand move of an automated parameter turns its lane off (Ableton's
 * override) until it's put back on; an empty lane moves nothing. Lanes
 * aren't made or dropped as undo steps (a lane is the view's until it
 * has points); their points are (daw_edit_touch_array). */

/* the mixer's parameters as a lane's target and a knob's: volume in dB
 * (-60 silent) .. +6, pan -1..1, a send in dB (-60 off) .. 0 */
enum { DAW_MIXER_VOLUME, DAW_MIXER_PAN, DAW_MIXER_SEND };
extern const DAW_PARAM_INFO daw_mixer_params[3];
/* param's info: DAW_MIXER_SEND + k all the send's */
const DAW_PARAM_INFO *daw_mixer_param(uint32_t param);
/* dB <-> a linear gain, -60 and below silence */
float daw_mixer_db_gain(float db);
float daw_mixer_gain_db(float gain);

typedef enum {
  DAW_AUTO_DEVICE, /* device, param: a device's on the track */
  DAW_AUTO_MIXER,  /* param: DAW_MIXER_* of the track's own mixer */
} DAW_AUTO_KIND;

typedef struct {
  int64_t tick;
  float value; /* 0..1 of the parameter's travel */
  float curve; /* the segment to the next point: -1..1, 0 straight */
} DAW_AUTO_POINT;

struct DAW_ENVELOPE {
  uint8_t kind;  /* DAW_AUTO_KIND */
  uint8_t by_id; /* param is the plugin's own id, not an index: its device a
                  * placeholder read from a file (the plugin not scanned
                  * yet); inert, written back as it came, bound when the
                  * plugin turns up (io/plugins/plugins.c's resolve) */
  uint32_t device;
  uint32_t param;
  DAW_AUTO_POINT *points; /* by tick; one tick has two at most (a jump) */
  size_t n_points, cap_points;
  int off;   /* overridden by a hand move: played as the knob is */
  int shown; /* its lane unfolded under the track (the view's) */
};

/* t's lane for a device's parameter / its mixer's; NULL none */
DAW_ENVELOPE *daw_env_find(const DAW_TRACK *t, DAW_AUTO_KIND kind,
                           uint32_t device, uint32_t param);
/* the same, made (empty) when there's none; NULL out of memory */
DAW_ENVELOPE *daw_env_get(DAW_TRACK *t, DAW_AUTO_KIND kind, uint32_t device,
                          uint32_t param);

/* a segment's shape: how far along (0..1) its value is at t (0..1) of
 * its length, for curve -1..1 (0 straight; > 0 late, < 0 early) */
double daw_env_shape(double t, float curve);
/* the lane's value (0..1) at tick, -1 when it has no points */
double daw_env_at(const DAW_ENVELOPE *e, int64_t tick);
/* the same over points in frames (the plan's), n of them */
double daw_env_at_frames(const int64_t *frame, const float *value,
                         const float *curve, size_t n, int64_t at);

/* a point at tick (value 0..1): after any already at tick; its index,
 * -1 out of memory */
int daw_env_insert(DAW_ENVELOPE *e, int64_t tick, float value);
void daw_env_remove(DAW_ENVELOPE *e, size_t at);
/* the points in [from, to) out */
void daw_env_clear(DAW_ENVELOPE *e, int64_t from, int64_t to);
/* points taken out where the line through their neighbours (straight
 * segments) is within tolerance of their value: how many went */
size_t daw_env_thin(DAW_ENVELOPE *e, float tolerance);
/* the same for the points in [from, to) only (a recorded stretch) */
size_t daw_env_thin_range(DAW_ENVELOPE *e, int64_t from, int64_t to,
                          float tolerance);

/* the parameter a lane moves: its info (NULL: its device gone), its
 * device (NULL for the mixer's) */
const DAW_PARAM_INFO *daw_env_info(const DAW_PROJECT *p, const DAW_TRACK *t,
                                   const DAW_ENVELOPE *e, DAW_DEVICE **dev);

#endif
