#ifndef MUS_PLUGINS_OGG_H
#define MUS_PLUGINS_OGG_H

#include "plugin.h"

/* Ogg Opus (libopusfile) and Ogg Vorbis (libvorbisfile): the plugin's
 * decoder. Which one a file is comes from its first packet, not its
 * name (.ogg holds either). Float out, both libraries' gapless trimming
 * (Opus's pre-skip, Vorbis's granule positions) and seeking; a chained
 * file plays until a link changes channels or rate. Tags: the Vorbis
 * comments (TITLE, ARTIST, ALBUM, ALBUMARTIST / ALBUM ARTIST, GENRE,
 * DATE / YEAR, TRACKNUMBER, DISCNUMBER, REPLAYGAIN_*; Opus's
 * R128_TRACK_GAIN / R128_ALBUM_GAIN as ReplayGain, +5 dB from -23 to
 * -18 LUFS), the cover from METADATA_BLOCK_PICTURE (the front one
 * preferred). Opus's header gain is applied by libopusfile itself. */

typedef struct MUS_OGG_DECODER {
  struct MUS_OGG *impl; /* malloc'd in open(), freed in close() */
  const MUS_PLUGIN_HOST *host;
  /* ctui-daw: set before open() to read an Ogg stream at [range_start,
   * range_start + range_size) of the file (one inside a RIFF WAVE's data
   * chunk); range_size 0 is the whole file */
  long range_start, range_size;
} MUS_OGG_DECODER;

MUS_DECODER mus_ogg_decoder_make(void *state, const MUS_PLUGIN_HOST *host);

#endif
