#ifndef MUS_PLAYER_DECODERS_WAV_H
#define MUS_PLAYER_DECODERS_WAV_H

#include "pcm.h"

/* RIFF WAVE: integer PCM (format tag 1, 8-32 bit; 8-bit unsigned), IEEE
 * float (tag 3, 32/64 bit), and WAVE_FORMAT_EXTENSIBLE (0xFFFE) whose
 * subformat is either; anything else (ADPCM, mu-law, ...) is refused by
 * open() returning -1, not fatal. Tags: an "id3 " / "ID3 " chunk (an
 * ID3v2 tag, its picture the cover), else LIST/INFO's INAM, IART, IPRD,
 * IGNR, ICRD, ITRK -- found before or after the data. Decoding is
 * pcm.c's. */
MUS_DECODER mus_wav_decoder_make(MUS_PCM_DECODER *state);

/* ctui-daw: what open() returns for Ogg Vorbis in a RIFF WAVE (format
 * tags 0x674f-0x6771, the ACM codec's modes: FL Studio's packs), the
 * file closed and state->ogg_start / ogg_size where the Ogg stream is;
 * any.c's mus_decoder_open() opens it with the Ogg decoder. The "smpl"
 * chunk (root, fine tune, the first loop) is read into info either way
 * (state->has_root, ...). */
#define MUS_WAV_OGG (-2)

#endif
