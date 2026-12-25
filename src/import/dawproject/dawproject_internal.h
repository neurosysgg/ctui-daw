#ifndef DAW_DAWPROJECT_INTERNAL_H
#define DAW_DAWPROJECT_INTERNAL_H

/* What the .dawproject import's files share (dawproject.c: the document,
 * time, the tempo and markers, the whole; dawproject_tracks.c: devices
 * and tracks; dawproject_clips.c: clips). Only they include it. */

#include "dawproject.h"

#include "engine/automation.h"
#include "engine/clips.h"
#include "json/buf.h"
#include "json/xml.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* a document past these is refused: a big project (71 tracks, 15000
 * notes) is ~100000 elements */
#define MAX_NODES (4u << 20)
#define MAX_DEPTH 256
/* clips nested in clips: deeper is dropped (and reported) */
#define MAX_CLIP_DEPTH 16
/* a looped MIDI clip's repeats, at most (a beat's loop over 1000 bars),
 * and the shortest loop taken as one (a 1/64 note) */
#define MAX_REPEATS 4096
/* every looped clip's repeats in the whole import, at most: loops nested
 * in looped clips multiply (a big project's loops are a few thousand) */
#define MAX_PASSES (1L << 18)
#define MIN_LOOP_TICKS (DAW_PPQN / 16)
/* times past this many ticks either way are clamped (~1e9 beats) */
#define TICK_LIMIT ((int64_t)1 << 40)
/* a stretch further from 1:1 than this is reported */
#define WARP_TOLERANCE 0.005

typedef struct {
  const char *name, *attrs;
  size_t name_len, attrs_len;
  int child, next, last; /* -1 none */
} NODE;

typedef struct {
  NODE *n;
  size_t len, cap;
} TREE;

typedef struct {
  char *text;
  unsigned n;
} REPORT_LINE;

/* a track (or its channel) by its XML id: by pointer, a track made
 * later moving the returns along (d5b); NULL the master */
typedef struct {
  char *xml_id;
  const DAW_TRACK *track;
} TRACK_ID;

/* a parameter automation may name (d5c4): a track's mixer's volume, pan
 * or a send's level (DAW_MIXER_*), by its XML id, in its unit */
typedef struct {
  char *xml_id;
  DAW_TRACK *t;
  uint32_t param;
  char unit[16];
} PARAM_ID;

/* a track whose channel's sends are read once every track is there */
typedef struct {
  DAW_TRACK *t;
  int channel;
} SENDER;

typedef struct {
  TREE t;
  DAW_PROJECT *p;
  const DAW_DP_FILES *files;
  REPORT_LINE *lines;
  size_t n_lines, cap_lines;
  TRACK_ID *ids;
  size_t n_ids, cap_ids;
  SENDER *senders;
  size_t n_senders, cap_senders;
  int ret_type[DAW_SENDS]; /* a return's sends so far: 0 none, 1 post, 2 pre */
  PARAM_ID *params;
  size_t n_params, cap_params;
  int64_t end; /* the last clip's end, ticks */
  long passes; /* looped clips' repeats so far (MAX_PASSES) */
  int failed;  /* out of memory */
} CTX;

#define FOR_CHILDREN(c, parent, i)                                             \
  for (int i = (c)->t.n[(parent)].child; i >= 0; i = (c)->t.n[i].next)

/* where a timeline's content time 0 is: a tick for beats, a frame for
 * seconds */
typedef struct {
  int seconds;
  int64_t tick, frame;
} MAP;

/* dawproject.c: the document's tree, the report, time, the tempo and markers */
int daw_dp_is(const NODE *node, const char *name);
const char *daw_dp_attr_raw(const NODE *node, const char *key, size_t *len);
int daw_dp_attr_str(const NODE *node, const char *key, char *out, size_t cap);
int daw_dp_attr_is(const NODE *node, const char *key, const char *want);
double daw_dp_attr_num(const NODE *node, const char *key, double def);
int daw_dp_attr_bool(const NODE *node, const char *key, int def);
int daw_dp_grow(void *arr, size_t *cap, size_t count, size_t elem);
__attribute__((format(printf, 2, 3))) void daw_dp_report(CTX *ctx,
                                                         const char *fmt, ...);
const NODE *daw_dp_node(const CTX *ctx, int i);
int daw_dp_child(const CTX *ctx, int parent, const char *name);
int64_t daw_dp_clamp_tick(double t);
int64_t daw_dp_secs(const CTX *ctx, double t);
int64_t daw_dp_frame_of(const CTX *ctx, int64_t tick);
int64_t daw_dp_tick_of(const CTX *ctx, int64_t frame);
int64_t daw_dp_at(const CTX *ctx, MAP map, double t);
MAP daw_dp_map_at(const CTX *ctx, int seconds, int64_t tick, double t0);
int daw_dp_unit(const NODE *node, const char *key, int inherit);
MAP daw_dp_map_unit(const CTX *ctx, const NODE *node, MAP parent);
int64_t daw_dp_span_frames(const CTX *ctx, int seconds, int64_t tick, double d);
void daw_dp_markers(CTX *ctx, int list, MAP parent);

/* dawproject_tracks.c: devices and tracks */
int daw_dp_track_by_id(const CTX *ctx, const char *id);
void daw_dp_sends(CTX *ctx);
void daw_dp_track(CTX *ctx, int tr, int parent, int *master_seen);

/* dawproject_clips.c: clips */
int daw_dp_clip_cmp(const void *a, const void *b);
void daw_dp_lanes(CTX *ctx, int ln, DAW_TRACK *track, MAP map);

#endif
