#ifndef DAW_VST3_BUNDLE_H
#define DAW_VST3_BUNDLE_H

/* VST3 bundles on disk, found and looked into -- without loading them
 * (the DAW never does: ctui-daw-vst3 does, src/vst3/). Shared by the two:
 * the DAW lists bundles and keys its scan cache on their modules, the
 * helper opens the same module. */

#include <stddef.h>

/* the shared object a bundle holds for this machine (Contents/<arch>-
 * linux/NAME.so, or the only .so there), or path itself if it's a file;
 * 0 if there's none */
int daw_vst3_bundle_so(const char *path, char *out, size_t cap);

/* where bundles are looked for: $VST3_PATH's folders (colon-separated)
 * if it's set, else ~/.vst3, /usr/lib/vst3, /usr/local/lib/vst3 (the
 * SDK's Linux locations). NULL-terminated; daw_vst3_list_free */
char **daw_vst3_search_paths(void);

/* the bundles (NAME.vst3) under the folders, sorted, a folder that isn't
 * one searched into (a vendor's: /usr/lib/vst3/Vendor/X.vst3);
 * NULL-terminated */
char **daw_vst3_find(const char *const *dirs);

void daw_vst3_list_free(char **list);

#endif
