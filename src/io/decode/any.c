#include "any.h"

#include <string.h>
#include <strings.h>

/* lifted from ctui-mus (src/player/decoders/any.c): without its CUE
 * sheets and decoder plugins, the Ogg decoder built in */

static int has_ext(const char *path, const char *ext) {
  size_t plen = strlen(path), elen = strlen(ext);
  return plen > elen && strcasecmp(path + plen - elen, ext) == 0;
}

static const MUS_PLUGIN_HOST HOST = {mus_replaygain_tag};

MUS_DECODER mus_decoder_for(const char *path, MUS_ANY_DECODER *st, int tags_only) {
  memset(st, 0, sizeof *st);
  if (has_ext(path, ".flac")) {
    return mus_flac_decoder_make(&st->flac);
  }
  if (has_ext(path, ".mp3")) {
    return tags_only ? mus_mp3_decoder_make_tags_only(&st->mp3)
                     : mus_mp3_decoder_make(&st->mp3);
  }
  if (has_ext(path, ".aif") || has_ext(path, ".aiff") || has_ext(path, ".aifc")) {
    return mus_aiff_decoder_make(&st->pcm);
  }
  if (has_ext(path, ".ogg") || has_ext(path, ".oga") || has_ext(path, ".opus")) {
    return mus_ogg_decoder_make(&st->ogg, &HOST);
  }
  return mus_wav_decoder_make(&st->pcm);
}

int mus_decoder_open(const char *path, MUS_ANY_DECODER *st, MUS_DECODER *dec,
                     MUS_AUDIO_FORMAT *fmt, MUS_TRACK_INFO *info) {
  *dec = mus_decoder_for(path, st, 0);
  int rc = dec->open(dec->state, path, fmt, info);
  if (rc != MUS_WAV_OGG || dec->open == NULL) {
    return rc == 0 ? 0 : -1;
  }
  /* the WAVE's fields, before the Ogg decoder takes the union over */
  MUS_PCM_DECODER wav = st->pcm;
  memset(st, 0, sizeof *st);
  *dec = mus_ogg_decoder_make(&st->ogg, &HOST);
  st->ogg.range_start = wav.ogg_start;
  st->ogg.range_size = wav.ogg_size;
  if (dec->open(dec->state, path, fmt, info) != 0) {
    return -1;
  }
  if (info) {
    info->has_root = wav.has_root;
    info->root_note = wav.root_note;
    info->fine_cents = wav.fine_cents;
    info->has_loop = wav.has_loop;
    info->loop_start = wav.loop_start;
    info->loop_end = wav.loop_end;
  }
  return 0;
}
