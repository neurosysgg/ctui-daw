#ifndef DAW_PROJECT_FILE_H
#define DAW_PROJECT_FILE_H

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

/* The project file (d3a; decided: a JSON folder, Ableton's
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
 *                           "notes": [[0, 240, 60, 0.8], ...],
 *                           "ctls": [["cc", 74, 0, 0.5], m2's lanes:
 *                                    ["bend", 0, 480, 0.5, 0.3, "hold"],
 *                                    ...]},  kind, number, tick, value
 *                                            0..1, curve, shape
 *                          {"start": 0, "length": 3840,     an audio clip's
 *                           "sample": "samples/take.wav", "offset": 0,
 *                           "gain": -3.5, "fade_in": 192,  dB, frames
 *                           "fade_out": 192, "curve_in": 0.4,
 *                           "curve_out": -0.3,     -1 .. 1, 0 linear
 *                           "warp": true,                  warped (d7):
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

/* `project` as a project's text (malloc'd), or NULL with the reason in err.
 * With dir, the single files are copied into dir/samples/ (the folder made)
 * and named relative to it; without, every path is written as it is. */
char *daw_project_text(const DAW_PROJECT *project, const char *dir, char *err,
                       size_t errlen);

/* the project in text, its relative paths from dir (NULL: as they are),
 * samples' heads of head frames; NULL with the reason in err. What
 * couldn't load (a missing sample) is a line in warn, the project built
 * without it. */
DAW_PROJECT *daw_project_parse(const char *text, const char *dir, uint64_t head,
                               char *err, size_t errlen, char *warn,
                               size_t warnlen);

/* `project` saved into the folder dir (made): dir/project.json and its samples;
 * 0 with the reason in err */
int daw_project_save(const DAW_PROJECT *project, const char *dir, char *err,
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
/* whether path is a folder holding anything (a save into it writes
 * project.json, samples/ and plugins/ beside what's there, and prunes
 * plugins/'s states no project names) */
int daw_folder_used(const char *path);

/* Importing from another project (the library, l1;
 * notes/daw-library.md): its tracks or a device of theirs read into a project by
 * the reader above -- paths from its folder, new ids.
 *
 * The tracks of src (its folder or project.json) by their indexes in
 * its file (which, `count` of them; a group brings its tracks), the whole of
 * each: chain, mixer, clips, automation, takes; frozen only when src
 * plays at `project`'s rate and tempo. Added at the end (returns after the
 * rest), groups kept; sends into `project`'s returns by name (a return brought
 * along takes its own), sidechains whose source came too, learned
 * controllers not. Their number, the tracks into *added (malloc'd, by
 * their order in `project`); -1 with the reason in err and nothing added. What
 * didn't come across is a line each in warn. */
int daw_project_import(DAW_PROJECT *project, const char *src,
                       const size_t *which, size_t count, uint64_t head,
                       DAW_TRACK ***added, char *err, size_t errlen, char *warn,
                       size_t warnlen);

/* the same, only what a track preset keeps of them (no clips, takes,
 * automation or freeze; sends left at none) */
int daw_project_import_sound(DAW_PROJECT *project, const char *src,
                             const size_t *which, size_t count, uint64_t head,
                             DAW_TRACK ***added, char *err, size_t errlen,
                             char *warn, size_t warnlen);

/* the device of src at path from track's chain (-1 the master): device,
 * chain, device, ... (depth odd) built into `chain` at at, its sidechains
 * dropped; NULL with the reason in err */
DAW_DEVICE *daw_project_import_device(DAW_PROJECT *project, const char *src,
                                      int track, const size_t *path,
                                      size_t depth, DAW_CHAIN *chain, size_t at,
                                      uint64_t head, char *err, size_t errlen,
                                      char *warn, size_t warnlen);

/* Track presets (the library, l2): the sound of tracks -- chain, mixer,
 * colour, a group with its tracks; no clips, takes, automation or freeze
 * -- with sends by the returns' names, sidechains between its own tracks:
 *
 *   {"ctui-daw": "track", "version": 1, "tracks": [{... "sends":
 *    {"Reverb": 0.5}}]}
 *
 * p's tracks by index as a preset's text (malloc'd), a group's with it;
 * NULL with the reason in err. Paths are written whole, states inline. */
char *daw_track_preset_text(const DAW_PROJECT *project, const size_t *which,
                            size_t count, char *err, size_t errlen);

/* whether text is a track preset */
int daw_track_preset_is(const char *text);

/* a track preset's tracks added at `project`'s end, as daw_project_import's
 * are; a send to a return `project` hasn't got is a line in warn */
int daw_track_preset_load(DAW_PROJECT *project, const char *text, uint64_t head,
                          DAW_TRACK ***added, char *err, size_t errlen,
                          char *warn, size_t warnlen);

/* a track preset's first track's devices built into `chain` from at, in their
 * order: into a track there already. notes 0 leaves out what plays notes
 * (instruments, MIDI effects, their racks), a line in warn; sidechains
 * dropped. The number built; -1 with the reason in err and nothing
 * added */
int daw_track_preset_chain(DAW_PROJECT *project, const char *text,
                           uint64_t head, DAW_CHAIN *chain, size_t at,
                           int notes, char *err, size_t errlen, char *warn,
                           size_t warnlen);

/* p's tracks saved as dir/tracks/<name>.json (the folders made), its path
 * in path; 0 with the reason in err */
int daw_track_preset_save(const DAW_PROJECT *project, const size_t *which,
                          size_t count, const char *dir, const char *name,
                          char *path, size_t cap, char *err, size_t errlen);

/* what the browser shows inside another project (project_outline.c) */
typedef enum {
  DAW_OUTLINE_TRACK,
  DAW_OUTLINE_GROUP,
  DAW_OUTLINE_RETURN,
  DAW_OUTLINE_MASTER,
  DAW_OUTLINE_DEVICE,
  DAW_OUTLINE_RACK, /* a device with chains */
  DAW_OUTLINE_CHAIN,
} DAW_OUTLINE_KIND;

typedef struct {
  char *name;
  DAW_OUTLINE_KIND kind;
  int depth; /* a track's: its groups above it */
  int index; /* in the file: a track's (-1 the master), a device's in its
                chain, a chain's in its rack */
} DAW_OUTLINE_ITEM;

/* what's at `at` in the project in dir, into *out (`total` of them): "" its
 * tracks in order (the master last); "T" track T's devices ("m" the
 * master's); "T/d" that device's chains (a rack's); "T/d/c" the chain's
 * devices; and so on. 0 with the reason in err. */
int daw_project_outline(const char *dir, const char *at,
                        DAW_OUTLINE_ITEM **item, size_t *total, char *err,
                        size_t errlen);
void daw_project_outline_free(DAW_OUTLINE_ITEM *items, size_t count);

/* such an `at` read: its track (-1 the master), the path after it into
 * path (at most cap); the path's length, -1 when at isn't one */
int daw_project_at(const char *at, int *track, size_t *path, size_t cap);

/* a clip's effects as a project file names them */
typedef struct {
  uint32_t flag;
  const char *key;
} DAW_CLIP_FX_NAME;
#define DAW_CLIP_FX_N 5
extern const DAW_CLIP_FX_NAME DAW_CLIP_FX[DAW_CLIP_FX_N];

#endif
