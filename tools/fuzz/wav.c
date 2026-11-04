#define _DEFAULT_SOURCE

/* libFuzzer on the audio files a project names (src/io/audio.c over
 * src/io/decode/): a RIFF WAVE -- its "smpl" chunk, Ogg Vorbis inside it
 * (FL Studio's packs) -- or, starting "FORM", an AIFF. The decoders open
 * paths, so each input is written to a file in /dev/shm first. `tools/fuzz.py
 * wav` builds and runs it (seeds in tools/fuzz/seeds/wav/). */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "io/audio.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  static char path[64];
  const int aiff = size >= 4 && !memcmp(data, "FORM", 4);
  snprintf(path, sizeof path, "/dev/shm/ctui-daw-fuzz-%d.%s", (int)getpid(),
           aiff ? "aiff" : "wav");
  FILE *f = fopen(path, "wb");
  if (!f) {
    return 0;
  }
  fwrite(data, 1, size, f);
  fclose(f);
  float *fr;
  uint64_t n;
  int complete;
  DAW_AUDIO_INFO in;
  char err[256];
  if (daw_audio_load(path, 1 << 20, &fr, &n, &complete, &in, err, sizeof err)) {
    if (in.channels == 0 || (in.has_loop && in.loop_end < in.loop_start)) {
      abort();
    }
    free(fr);
  }
  unlink(path);
  return 0;
}
