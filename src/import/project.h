#ifndef DAW_PROJECT_FILE_H
#define DAW_PROJECT_FILE_H

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

/* The project file (d3a; the user's call: a JSON folder, Ableton's
 * "collect"): NAME/project.json, and NAME/samples/ holding a copy of
 * each single audio file the project plays (a tracker voice's sample, a
 * sampler's one file or drum pad, an audio clip's -- at the project's
 * rate already: audio_clip.h). Instruments made of many files -- an
 * SFZ, a folder, a kit's pad -- stay where they are and are named by
 * path (relative when they're inside the folder). Moved as one folder,
 * a project keeps working.
 *
 *   {"ctui-daw": "project", "version": 1, "rate": 48000,
 *    "length": 7680,                                       ticks
 *    "tempo": [{"tick": 0, "num": "2880000000",           exact, as text
 *               "den": "115200000", "beats": 4}],
 *    "tracks": [{"id": 1, "name": "Bass",
 *                "kind": "midi" | "group" | "audio",
 *                "parent": -1,                             a group's index
 *                "chain": {...},                          a preset's chain
 *                "clips": [{"start": 0, "length": 3840,
 *                           "notes": [[0, 240, 60, 0.8], ...]},
 *                          {"start": 0, "length": 3840,     an audio clip's
 *                           "sample": "samples/take.wav", "offset": 0,
 *                           "gain": -3.5, "fade_in": 192,  dB, frames
 *                           "fade_out": 192, "warp": true,  warped (d7):
 *                           "bpm_milli": 98000,            its audio's tempo
 *                           "markers": [[0, 0], ...]}]}],  [tick, frame]
 *    "master": {...},
 *    "learn": [{"kind": "cc" | "cc14" | "note", "channel": 0,
 *               "number": 74, "device": 12, "param": 9,
 *               "min": 200, "max": 2000}]}
 *
 * Its devices are preset.h's, each with an "id" (the file's own: what
 * learned controllers name), its sidechains' sources ("inputs": [{"bus":
 * 1, "track": 3, "tap": "post-fx" | "post-mixer"}], a track's id) and a
 * tracker voice's "sample". */

/* p as a project's text (malloc'd), or NULL with the reason in err. With
 * dir, the single files are copied into dir/samples/ (the folder made)
 * and named relative to it; without, every path is written as it is. */
char *daw_project_text(const DAW_PROJECT *p, const char *dir, char *err,
                       size_t errlen);

/* the project in text, its relative paths from dir (NULL: as they are),
 * samples' heads of head frames; NULL with the reason in err. What
 * couldn't load (a missing sample) is a line in warn, the project built
 * without it. */
DAW_PROJECT *daw_project_parse(const char *text, const char *dir, uint64_t head,
                               char *err, size_t errlen, char *warn,
                               size_t warnlen);

/* p saved into the folder dir (made): dir/project.json and its samples;
 * 0 with the reason in err */
int daw_project_save(const DAW_PROJECT *p, const char *dir, char *err,
                     size_t errlen);

/* the project in path: a folder holding project.json, or the file */
DAW_PROJECT *daw_project_load(const char *path, uint64_t head, char *err,
                              size_t errlen, char *warn, size_t warnlen);

/* what a project's list shows of one without loading it (the Projects
 * view, session 90): its project.json read, nothing else */
typedef struct {
  uint32_t rate;
  int64_t length;     /* ticks */
  double seconds;     /* the length played (the tempo's ramps aside) */
  uint32_t bpm_milli; /* the first tempo's */
  uint32_t beats;     /* a bar's, the first meter's */
  size_t tracks, clips;
} DAW_PROJECT_INFO;

/* dir's project.json into out; 0 with the reason in err */
int daw_project_peek(const char *dir, DAW_PROJECT_INFO *out, char *err,
                     size_t errlen);

/* whether path is a project (the folder or its project.json); the
 * folder into dir */
int daw_project_is(const char *path, char *dir, size_t cap);

#endif
