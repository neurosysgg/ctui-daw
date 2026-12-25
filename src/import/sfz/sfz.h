#ifndef DAW_SFZ_H
#define DAW_SFZ_H

#include <stddef.h>

#include "engine/model.h"

/* SFZ (the open plain-text format for multi-sample instruments, sfzformat
 * .com) into a sampler's keymap: our own parser, the subset that maps
 * samples -- headers <control> <global> <master> <group> <region> (each
 * level's opcodes inherited by the ones below it), #define $NAME and
 * #include (8 deep, 256 in all), comments; opcodes
 *
 *   sample  default_path  key lokey hikey pitch_keycenter  lovel hivel
 *   transpose tune pitch_keytrack  volume pan amp_veltrack  offset end
 *   loop_mode (loopmode) loop_start (loopstart) loop_end (loopend)
 *   group off_by (offby)  seq_length seq_position  lorand hirand
 *   trigger  ampeg_attack ampeg_decay ampeg_sustain ampeg_release
 *
 * Note names as SFZ spells them: c4 = 60, c#4 / db4 = 61. The rest of
 * the format (modulation, CC triggers, effects, curves) is skipped and
 * counted. A sample's own loop (WAV's smpl chunk) plays continuously when
 * the file says nothing of loop_mode, as SFZ has it. */

/* a region as parsed: its sample's path (resolved against default_path,
 * backslashes made slashes, not yet against the file's folder) and the
 * region with its sample unset */
typedef struct {
  char *sample;
  DAW_REGION r;
  /* what the file set: the loader fills the rest from the sample */
  int has_loop_mode, has_loop_start, has_loop_end;
} DAW_SFZ_REGION;

typedef struct {
  DAW_SFZ_REGION *regions;
  size_t n_regions, cap_regions;
  /* the first region's ampeg_* (seconds, sustain 0..1); < 0 unset */
  float attack, decay, sustain, release;
  size_t skipped; /* opcodes and headers outside the subset */
} DAW_SFZ;

/* reads an #include's file (path as written, against the including
 * file's folder by the callback); a malloc'd NUL-ended text or NULL */
typedef char *(*DAW_SFZ_INCLUDE)(void *user, const char *path);

/* text (len bytes, NUL not needed) into out (zeroed by the call);
 * include NULL: #include lines are skipped. 0 with the reason in err
 * when there's no region at all, or memory ran out. */
int daw_sfz_parse(DAW_SFZ *out, const char *text, size_t len,
                  DAW_SFZ_INCLUDE include, void *user, char *err,
                  size_t errlen);
void daw_sfz_free(DAW_SFZ *sfz);

/* the note an SFZ value names ("60", "c4", "C#4", "db-1"); -1 if none */
int daw_sfz_note(const char *value);

/* the file into a keymap of p's (named after the file), its samples read
 * whole up to head frames each (0: whole; the rest streamed: e4) and
 * shared by the regions using them. Regions whose sample won't read are
 * left out and counted in *missing (unless NULL). NULL with the reason
 * in err. */
DAW_KEYMAP *daw_sfz_load(DAW_PROJECT *project, const char *path, uint64_t head,
                         size_t *missing, char *err, size_t errlen);

#endif
