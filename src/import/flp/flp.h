#ifndef DAW_FLP_H
#define DAW_FLP_H

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

/* FL Studio's project (.flp), or FL's zipped package of one with its
 * samples, imported into a project once (fl1-fl4; the calls made,
 * notes/flp.md): no export, the native format stays
 * project.json.
 *
 * What comes across: the tempo and time signature (and the playlist's
 * signature changes), its markers, a track per channel of the channel
 * rack -- the patterns placed on the first arrangement's playlist split
 * into a MIDI clip per channel on its track, a layer's notes on each of
 * its channels --, an audio clip channel's clips (offset, fades, gain;
 * their audio converted to the project's rate) on an audio track, and
 * the instruments: a sampler channel's sample on our sampler (to its end
 * whatever the note's length, as FL plays it, unless it loops or its
 * volume envelope is on), a VST3 as a placeholder holding its state as
 * a .vstpreset -- played if it's installed here (daw_plugins_resolve) --,
 * every other plugin (a VST2, FL's own) a placeholder keeping its state.
 * The mixer (fl2, flp_mixer.c): inserts as group tracks, one fed by a
 * single channel flattened onto it, send buses as returns; the slots,
 * faders, pans, sends and sidechains. Automation (fl3, flp_auto.c): the
 * automation clips placed on the playlist and the patterns' recorded
 * values onto the tracks' lanes -- a channel's volume and pan, a
 * fader, a send, a plugin's parameter (a placeholder's by FL's index) --
 * and the tempo onto the tempo map. FL's own effects (fl4, flp_fx.c):
 * Parametric EQ 2, Limiter, Reeverb 2, Delay 2, Compressor, Soft
 * Clipper, Balance, Stereo Enhancer made ours, their automation by FL's
 * index onto ours; the rest of FL's own placeholders. Kilohearts'
 * Disperser, Limiter, Distortion and Convolver as ours (khs_build.c).
 *
 * Muted playlist items come across as muted clips. What doesn't -- the
 * master's automation, the mixer's EQ, the other arrangements, slides and
 * per-note pan / fine pitch / mod X and Y, reversed audio clips, the channels'
 * envelopes -- is counted in the report, a line each, so nothing goes quietly.
 */

/* the files the project names: FL's paths (Windows ones) for them */
typedef struct {
  /* an audio clip's sample in `project` (at its rate); NULL with the reason in
   * err */
  DAW_SAMPLE *(*clip)(void *user, DAW_PROJECT *project, const char *path,
                      char *err, size_t errlen);
  /* a sampler channel's sample as a keymap of one region in `project`, played
   * one shot or not; NULL with the reason in err */
  DAW_KEYMAP *(*keymap)(void *user, DAW_PROJECT *project, const char *path,
                        int one_shot, char *err, size_t errlen);
  /* a plugin's state (len bytes) kept as a file called name: its path
   * (malloc'd), NULL if it couldn't be */
  char *(*state)(void *user, const char *name, const void *data, size_t len);
  void *user;
  /* an impulse response read whole into `project` (a Kilohearts Convolver's): a
   * path in Kilohearts' factory content ("Impulse Responses/...", factory
   * 1: a copy under the Impulses folder's User/Kilohearts) or a
   * file's (0: one state() kept); NULL with the reason in err */
  DAW_SAMPLE *(*impulse)(void *user, DAW_PROJECT *project, const char *path,
                         int factory, char *err, size_t errlen);
  /* the VST3s ours stand in for (Kilohearts', iZotope's) kept as
   * themselves: placeholders, played where they're installed (a Windows
   * one under wine: io/plugins/wine.h) -- ours measured against them, in place
   */
  int keep_plugins;
  /* set: what came of FL's mixer and channels, as JSON (malloc'd) for a
   * check against FL's own (tools/flp_verify.py) -- each insert's track
   * (an index into p->tracks, -1 the master) and each slot's device as
   * its path there (chain indexes down through racks), each channel's
   * track */
  char **map;
  /* the consolidated parts played from their MIDI, their renders muted
   * (flp_live.c) */
  int live;
} DAW_FLP_FILES;

/* an .flp's bytes (`len` of them) as a new project at rate; what didn't come
 * across in *report (malloc'd lines, "" for nothing). NULL with the
 * reason in err: not an FL project, out of memory. files NULL: no audio,
 * samples nor states (the fuzzer's). */
DAW_PROJECT *daw_flp_parse(const void *data, size_t len, uint32_t rate,
                           const DAW_FLP_FILES *files, char **report, char *err,
                           size_t errlen);

/* the .flp, or the zip holding one, at path as a new project at rate:
 * its samples and states written under work (made; the same file's
 * again reuses them), the audio clips' converted into cache
 * (audio_clip.h), samples' heads of head frames; flags DAW_FLP_KEEP_*.
 * NULL with the reason in err. */
DAW_PROJECT *daw_flp_import(const char *path, uint32_t rate, const char *work,
                            const char *cache, uint64_t head, unsigned flags,
                            char **report, char *err, size_t errlen);

#define DAW_FLP_KEEP_PLUGINS 1u /* DAW_FLP_FILES's keep_plugins */
#define DAW_FLP_LIVE 2u         /* DAW_FLP_FILES's live */

/* daw_flp_import, with the map (DAW_FLP_FILES's) into *map (NULL: not
 * asked) */
DAW_PROJECT *daw_flp_import_map(const char *path, uint32_t rate,
                                const char *work, const char *cache,
                                uint64_t head, unsigned flags, char **report,
                                char **map, char *err, size_t errlen);

/* whether path names an FL project: an .flp, or a .zip with one in it */
int daw_flp_is(const char *path);

/* where daw_flp_import writes path's files (files.h's
 * daw_file_work_dir); 0 when it doesn't fit or path can't be stat'ed */
int daw_flp_work_dir(const char *path, char *buf, size_t cap);

#endif
