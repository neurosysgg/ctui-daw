#ifndef DAW_AUDIO_H
#define DAW_AUDIO_H

#include <stddef.h>
#include <stdint.h>

/* Audio files read through the lifted decoders (src/io/decode/: WAV,
 * AIFF, FLAC, MP3, Ogg Vorbis / Opus, Vorbis inside a WAVE): opened,
 * read from any frame on, as float frames of at most two channels (a
 * file's first two: a sampler plays stereo). What a sampler's
 * streaming reads with (a handle a voice's file stays open in) and what
 * loads a sample's head or the whole of it. Outside the engine. */

typedef struct {
  uint32_t rate;
  uint32_t channels;    /* 1 or 2: what reads give (load_all: every one) */
  uint32_t channels_in; /* the file's */
  /* WAV's "smpl" chunk: the note that plays it unpitched (has_root) and
   * its first loop [loop_start, loop_end) in frames (has_loop) */
  int has_root, root_note, fine_cents;
  int has_loop;
  uint64_t loop_start, loop_end;
  double seconds; /* the decoder's length: exact for PCM, else close */
  char codec[16];
} DAW_AUDIO_INFO;

typedef struct DAW_AUDIO_FILE DAW_AUDIO_FILE;

/* path's name is one the decoders read (.wav .aif .aiff .aifc .flac .mp3
 * .ogg .oga .opus, any case; not macOS's "._" files): what a browser
 * lists and a folder load takes */
int daw_audio_is_audio(const char *path);

/* NULL with the reason in err */
DAW_AUDIO_FILE *daw_audio_open(const char *path, DAW_AUDIO_INFO *info,
                               char *err, size_t errlen);
void daw_audio_close(DAW_AUDIO_FILE *audio);
/* up to frames frames (info.channels floats each) into out; fewer only
 * at the end (or a read error): 0 there */
size_t daw_audio_read(DAW_AUDIO_FILE *audio, float *out, size_t frames);
/* the next read starts at frame; 0 if it couldn't get there */
int daw_audio_seek(DAW_AUDIO_FILE *audio, uint64_t frame);

/* the file's first max frames (0: all of it) into *frames (malloc'd,
 * interleaved, info.channels each), their count in *count; *complete 1 when
 * that's the whole file. 0 with the reason in err on failure. */
int daw_audio_load(const char *path, uint64_t max, float **frames,
                   uint64_t *count, int *complete, DAW_AUDIO_INFO *info,
                   char *err, size_t errlen);
/* the whole file with every channel it has (info.channels the file's):
 * a convolver's response, true stereo's four (d12) */
int daw_audio_load_all(const char *path, float **frames, uint64_t *count,
                       DAW_AUDIO_INFO *info, char *err, size_t errlen);

#endif
