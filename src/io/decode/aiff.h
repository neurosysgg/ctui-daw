#ifndef MUS_PLAYER_DECODERS_AIFF_H
#define MUS_PLAYER_DECODERS_AIFF_H

#include "pcm.h"

/* AIFF and AIFC: big-endian integer PCM (1-32 bit, left-justified in
 * whole bytes), and AIFC's NONE / twos / in24 / in32 (the same), sowt
 * (little-endian), raw (unsigned 8-bit), fl32 / fl64 (IEEE float);
 * anything compressed (ima4, ulaw, alaw, ...) is refused by open()
 * returning -1. Tags: an "ID3 " chunk (an ID3v2 tag, its picture the
 * cover), else NAME and AUTH. Decoding is pcm.c's. */
MUS_DECODER mus_aiff_decoder_make(MUS_PCM_DECODER *state);

#endif
