#ifndef MUS_PLAYER_DECODERS_ANY_H
#define MUS_PLAYER_DECODERS_ANY_H

#include "aiff.h"
#include "flac.h"
#include "mp3.h"
#include "ogg.h"
#include "wav.h"

#include "plugin.h"

#include <stddef.h>

/* every decoder's state, one at a time: what a path is opened with (a
 * plugin's in `plugin`, plugin.h) */
typedef union MUS_ANY_DECODER {
  MUS_PCM_DECODER pcm;
  MUS_FLAC_DECODER flac;
  MUS_MP3_DECODER mp3;
  MUS_OGG_DECODER ogg;
} MUS_ANY_DECODER;

/* the decoder for path, by its extension (the one place that maps them,
 * mus_format_is_recognized()'s list aside): a CUE sheet's track
 * ("x.cue#NN", cue.h), .flac, .mp3, .aif / .aiff / .aifc, then a decoder
 * plugin's (plugins.h: .ogg, ...), anything else
 * WAV. *st zeroed and the decoder's. tags_only:
 * MP3's tags-only decoder (an estimated length, no decoding --
 * mus_mp3_decoder_make_tags_only()), for reading a list's tags. */
MUS_DECODER mus_decoder_for(const char *path, MUS_ANY_DECODER *st, int tags_only);

/* ctui-daw: mus_decoder_for() and its open() in one, Ogg Vorbis in a
 * RIFF WAVE (wav.h's MUS_WAV_OGG) opened with the Ogg decoder over the
 * data chunk, the "smpl" chunk's fields kept in info. 0 with *dec
 * open (close it), -1 */
int mus_decoder_open(const char *path, MUS_ANY_DECODER *st, MUS_DECODER *dec,
                     MUS_AUDIO_FORMAT *fmt, MUS_TRACK_INFO *info);

#endif
