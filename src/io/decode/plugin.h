#ifndef MUS_PLAYER_PLUGIN_H
#define MUS_PLAYER_PLUGIN_H

#include "decoder.h"

#include <stddef.h>

/* Decoder plugins: shared objects (plugins/NAME.so, installed in
 * <prefix>/lib/ctui-mus/) for the codecs whose libraries ctui-mus
 * shouldn't link for everyone (Vorbis / Opus first, AAC and APE to come),
 * ctui-wm's plugin.h way. A plugin exports one vtable, `const
 * MUS_DECODER_PLUGIN mus_decoder_plugin`:
 *   - its decoder's state lives in the host's memory (state_size bytes,
 *     zeroed, at most MUS_PLUGIN_STATE_MAX, max_align_t-aligned): the
 *     host owns no plugin allocations, and a state holding pointers to
 *     the plugin's own frees them in close(), or in open() when it fails
 *     (a failed open() gets no close(), as for every decoder);
 *   - it uses nothing of the host's symbols (ctui-mus isn't linked
 *     -rdynamic): what it needs comes in MUS_PLUGIN_HOST;
 *   - slots are only ever appended: `size` is the struct the plugin was
 *     built with, slots past it read as NULL. MUS_PLUGIN_ABI goes up only
 *     when a slot's meaning changes (a plugin of another ABI isn't
 *     loaded), or MUS_DECODER grows (make() returns it by value: 2, its
 *     `follow`; 3, `get_lyrics`).
 * Headless like the rest of player-core: no ctui. src/player/plugins.c
 * finds and loads them. */

#define MUS_PLUGIN_ABI 3
#define MUS_PLUGIN_STATE_MAX 512

/* the host's functions a plugin may call */
typedef struct MUS_PLUGIN_HOST {
  /* format.h's mus_replaygain_tag() */
  int (*replaygain_tag)(MUS_REPLAYGAIN *rg, const char *key, const char *value);
} MUS_PLUGIN_HOST;

typedef struct MUS_DECODER_PLUGIN {
  size_t size; /* sizeof(MUS_DECODER_PLUGIN) as the plugin was built */
  int abi;     /* MUS_PLUGIN_ABI */
  const char *name;
  /* the file extensions it opens, lowercase with the dot (".ogg"),
   * NULL-terminated */
  const char *const *extensions;
  size_t state_size;
  /* a decoder over state (state_size zeroed bytes); host outlives it */
  MUS_DECODER (*make)(void *state, const MUS_PLUGIN_HOST *host);
} MUS_DECODER_PLUGIN;

#endif
