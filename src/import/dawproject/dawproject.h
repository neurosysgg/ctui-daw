#ifndef DAW_DAWPROJECT_H
#define DAW_DAWPROJECT_H

#include <stddef.h>
#include <stdint.h>

#include "engine/model.h"

/* .dawproject import (d3e; the calls made, notes/daw.md
 * "d3e"): Bitwig's open interchange format -- a zip holding
 * project.xml (Project.xsd), metadata.xml, the audio and the plugins'
 * states -- into a project, once (no export: the native format stays
 * project.json).
 *
 * What comes across: the tracks (groups from nested tracks, the master),
 * their volume, pan, mute and solo, the tempo and time signature and
 * their changes (stepped), markers, MIDI clips with their notes (nested
 * clips flattened into the outer one's window, loops unrolled), audio
 * clips (gain, fades; the audio converted to the project's rate), and
 * the devices: the spec's Equalizer, Compressor, NoiseGate and Limiter
 * as daw.eq8 / compressor / gate / limiter, every plugin (VST3, CLAP,
 * VST2, AU, another DAW's built-in) as a placeholder (missing.h) keeping
 * its name, id and state file for d6.
 *
 * What doesn't -- automation, sends, per-note expressions, a stretch
 * that isn't 1:1 (a warped clip plays at its own speed from its start:
 * no warping yet), a looped audio clip's repeats, the session view's
 * clips, video -- is counted in the report, a line each, so nothing
 * goes quietly. Known faults of DawVert's output (flp2bitwig's route
 * from FL Studio) are taken as they come: a time signature over 0, an
 * audio clip millions of beats long (cut at its file's end). */

/* the files a project.xml names. path is as written: inside the zip, or
 * on disk when external (relative to the .dawproject's folder). */
typedef struct {
  /* an audio file as a clip's sample in `project` (at its rate); NULL with the
   * reason in err */
  DAW_SAMPLE *(*sample)(void *user, DAW_PROJECT *project, const char *path,
                        int external, char *err, size_t errlen);
  /* a plugin's state as a file to keep (a malloc'd path), NULL none */
  char *(*state)(void *user, const char *path, int external);
  void *user;
} DAW_DP_FILES;

/* project.xml's text (`len` bytes) as a new project at rate; what didn't
 * come across in *report_out (malloc'd lines, "" for nothing). NULL with
 * the reason in err: not a project, out of memory. files NULL: no audio
 * and no states (the fuzzer's). */
DAW_PROJECT *daw_dawproject_parse(const char *xml, size_t len, uint32_t rate,
                                  const DAW_DP_FILES *files, char **report_out,
                                  char *err, size_t errlen);

/* the .dawproject at path as a new project at rate: its audio and
 * states extracted under work (made; the same file's again reuses
 * them), the audio converted into cache (audio_clip.h), samples' heads
 * of head frames. NULL with the reason in err. */
DAW_PROJECT *daw_dawproject_import(const char *path, uint32_t rate,
                                   const char *work, const char *cache,
                                   uint64_t head, char **report, char *err,
                                   size_t errlen);

/* whether path names a .dawproject (by its extension) */
int daw_dawproject_is(const char *path);

/* $XDG_CACHE_HOME/ctui-daw/dawproject/NAME-HASH (else ~/.cache/...):
 * where daw_dawproject_import extracts path's files; 0 when it doesn't
 * fit or path can't be stat'ed */
int daw_dawproject_work_dir(const char *path, char *buf, size_t cap);

/* metadata.xml (MetaData.xsd: Title, Artist, Album, Genre, Year, Comment,
 * Copyright, Website; the rest left) as p's info, over what it had; a
 * document that isn't one changes nothing. 0 out of memory. */
int daw_dawproject_metadata(DAW_PROJECT *project, const char *xml, size_t len);

#endif
