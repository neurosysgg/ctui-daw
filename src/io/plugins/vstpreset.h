#ifndef DAW_VSTPRESET_H
#define DAW_VSTPRESET_H

/* VST3's preset file (.vstpreset; Steinberg's PresetFile): what a
 * .dawproject keeps a VST3 plugin's state in. A header -- "VST3", a
 * version (1), the class id as 32 ASCII hex digits, the chunk list's
 * offset (i64) -- then chunks, and the list: "List", a count (i32),
 * each entry an id ("Comp" the component's state, "Cont" the
 * controller's, "Info" metadata), an offset and a size (i64 each).
 * Little-endian. Read into, and made from, the bridge's state blob
 * (vst3proto.h: the component's and the controller's, each "u32 length,
 * bytes"). */

#include <stddef.h>

/* data (len bytes) as a state blob (malloc'd, its length in *blen) and
 * its class id into cid (33 bytes, NUL-terminated; NULL not asked); 0 if
 * it isn't a preset, or has no component state */
int daw_vstpreset_read(const void *data, size_t len, char *cid, void **blob,
                       size_t *blen);

/* a preset of class cid holding blob (malloc'd, its length in *len);
 * NULL out of memory or if blob isn't a state */
void *daw_vstpreset_make(const char *cid, const void *blob, size_t blen,
                         size_t *len);

#endif
