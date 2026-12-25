#ifndef DAW_ARRANGE_INTERNAL_H
#define DAW_ARRANGE_INTERNAL_H

/* What arrange.c, arrange_audio.c and arrange_tracks.c share (the
 * Arrangement's logic, arrange.h). Only they include it. */

#include "arrange.h"

int daw_arr_copy_markers(DAW_CLIP *to, const DAW_CLIP *from, int64_t shift);
int daw_arr_copy_midi(DAW_CLIP *to, const DAW_CLIP *from, int64_t lo,
                      int64_t hi, int64_t shift);
void daw_arr_touch_clip(DAW_HISTORY *history, DAW_CLIP *clip);
DAW_CLIP *daw_arr_add_clip(DAW_HISTORY *history, DAW_TRACK *track,
                           int64_t start, int64_t length);
int daw_arr_fits(const DAW_TRACK *track, const DAW_CLIP *clip);
void daw_arr_audio_from(const DAW_PROJECT *project, DAW_CLIP *to,
                        const DAW_CLIP *from, int64_t at);
int64_t daw_arr_declick(const DAW_PROJECT *project);

#endif
