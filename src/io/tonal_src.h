#ifndef DAW_TONAL_SRC_H
#define DAW_TONAL_SRC_H

#include <stddef.h>

#include "engine/tonal.h"

/* A clip's render's source and the renders made in place (engine/tonal.h
 * makes them; this reads what they're made from). */

/* `spec`'s span of `sample` ([spec->first, spec->first + spec->count), the
 * mirror's frames when reversed), spec->channels interleaved, malloc'd: from
 * memory when it's all there, else from its file; NULL with the reason in err
 * */
float *daw_tonal_source(const DAW_SAMPLE *sample, int reversed,
                        const DAW_TONAL_SPEC *spec, char *err, size_t errlen);

/* every clip's missing render made now, then each assigned (the command
 * line's render, the suites: no loader) -- slow; 0 with the reason in err
 * when one couldn't be (the others made all the same) */
int daw_tonal_make_all(DAW_PROJECT *project, char *err, size_t errlen);

#endif
