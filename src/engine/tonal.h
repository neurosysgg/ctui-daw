#ifndef DAW_TONAL_H
#define DAW_TONAL_H

#include <stddef.h>
#include <stdint.h>

#include "model.h"

/* A clip's offline render (the sample editor's se3): a Tonal clip
 * (DAW_CLIP.tonal, warped: its pitch kept whatever its speed) and a
 * transposed one (DAW_CLIP.transpose, either mode: its pitch moved, its
 * speed not, its formants kept with DAW_CLIP.formants) play a render of
 * themselves instead of their sample -- the clip as it sounds on the
 * timeline, its frames from its start, before its gain and fades (the
 * region still applies them, and its other effects).
 *
 * The render follows the clip's map (daw_clip_source: its tempo through
 * the song's, its warp markers), sampled every DAW_TONAL_GRID frames:
 * c-µdsp's phase vocoder (offline/pv.h) reads the sample along it, its
 * transients kept, stretched by the transpose's ratio, then read back
 * that much faster (the varispeed sinc). A transposed Re-Pitch clip is
 * first read along its map as the engine would play it, then shifted.
 *
 * What it was made from is its key: the map's points, the sample, the
 * settings -- a clip moved on a steady tempo keeps its render, one
 * whose map changes needs another. The project keeps them (renders);
 * the UI's sync assigns each clip its own (DAW_CLIP.render) before an
 * install and has the missing ones made off its thread (io/loader.h),
 * the clip playing Re-Pitch meanwhile; a render no clip plays is freed
 * once the engine has let go of every song that played it. The render
 * is all in memory (not streamed). No I/O here: the sample's frames come
 * from the caller. */

#define DAW_TONAL_GRID 64 /* frames between the map's points */

typedef struct DAW_TONAL_RENDER {
  /* its frames the clip's from its start; its peaks (the waveform the
   * Arrangement draws) the caller's to give it, freed with it */
  DAW_SAMPLE *sample;
  uint64_t key;
  uint32_t used; /* the last song (generation) that played it */
} DAW_TONAL_RENDER;

/* what a clip's render is made from (daw_tonal_spec) */
typedef struct {
  uint32_t rate, channels;
  int64_t frames; /* the clip's on the timeline, its sample's end cut */
  /* map[i]: the sample's frame (the mirror's when reversed) at frame
   * i DAW_TONAL_GRID of the clip; frames / DAW_TONAL_GRID + 2 of them */
  double *map;
  size_t n_map;
  int repitch; /* read along the map first, then shifted */
  int32_t cents;
  int formants;
  /* the sample's frames (the mirror's) it reads: [first, first + count) */
  int64_t first, count;
} DAW_TONAL_SPEC;

/* whether audio `clip` plays a render (Tonal and warped, or transposed;
 * its sample read and its length known) */
int daw_tonal_needs(const DAW_CLIP *clip);
/* c's spec on map `tempo_map` (its map malloc'd); 0 out of memory or not
 * needed */
int daw_tonal_spec(const DAW_CLIP *clip, const DAW_TEMPO_MAP *tempo_map,
                   DAW_TONAL_SPEC *spec);
void daw_tonal_spec_fini(DAW_TONAL_SPEC *spec);
/* the render's key: c's sample and reversal, the spec */
uint64_t daw_tonal_key(const DAW_CLIP *clip, const DAW_TONAL_SPEC *spec);
/* spec->frames frames of spec->channels (interleaved, malloc'd) from src:
 * the sample's (mirror's) frames [spec->first, spec->first + spec->count),
 * interleaved; NULL out of memory. Slow (seconds a minute of audio):
 * the loader's, the command line's */
float *daw_tonal_render(const DAW_TONAL_SPEC *spec, const float *src);

/* p's render for key, NULL none */
DAW_TONAL_RENDER *daw_tonal_find(DAW_PROJECT *project, uint64_t key);
/* frames (sp's, taken: freed on failure) kept in `project` as key's render; 0
 * out of memory */
DAW_TONAL_RENDER *daw_tonal_keep(DAW_PROJECT *project, uint64_t key,
                                 const DAW_TONAL_SPEC *spec, float *frames);
/* every audio clip's render assigned (c->render; NULL while missing),
 * those assigned marked as played by song gen; each missing one handed
 * to want (its spec's map may be taken: set it NULL), once a key a call;
 * with freeing, the renders no clip plays and no song after retired
 * played freed. How many are missing */
size_t daw_tonal_sync(DAW_PROJECT *project, uint32_t gen, uint32_t retired,
                      int freeing,
                      void (*want)(void *ctx, const DAW_CLIP *clip,
                                   uint64_t key, DAW_TONAL_SPEC *spec),
                      void *ctx);
/* every render freed (the project's free) */
void daw_tonal_clear(DAW_PROJECT *project);

#endif
