#include "impulses.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "engine/effects/irgen.h"
#include "files.h"
#include "io/wav.h"
#include "os/os.h"

#define RATE 48000

int daw_impulses_dir(char *out, size_t cap) {
  const char *env = getenv("CTUI_DAW_IMPULSES");
  const char *home = daw_os_home();
  int count;

  if (env && daw_os_is_absolute(env)) {
    count = snprintf(out, cap, "%s", env);
  }

  else if (home && home[0]) {
    count = snprintf(out, cap, "%s/Documents/ctui-daw/Impulses", home);
  }

  else {
    return 0;
  }

  return count > 0 && (size_t)count < cap;
}

int daw_impulses_make(const char *dir, char *err, size_t errlen) {
  char path[4096];
  snprintf(path, sizeof path, "%s/User", dir);

  if (!daw_file_mkdirs(path)) {
    snprintf(err, errlen, "%s: can't make it", path);
    return -1;
  }

  int made = 0;
  for (size_t i = 0; i < daw_irgen_count(); i++) {
    const DAW_IRGEN_INFO *irgen = daw_irgen_at(i);
    snprintf(path, sizeof path, "%s/Factory/%s.flac", dir, irgen->name);
    struct stat file_info;

    if (!stat(path, &file_info)) {
      continue;
    }

    char *slash = strrchr(path, '/');
    *slash = '\0';

    if (!daw_file_mkdirs(path)) {
      snprintf(err, errlen, "%s: can't make it", path);
      return -1;
    }

    *slash = '/';
    uint32_t count;
    float *x = daw_irgen_render(i, RATE, &count);

    if (!x) {
      snprintf(err, errlen, "out of memory");
      return -1;
    }

    DAW_WAV_WRITER *writer = daw_wav_create_file(path, RATE, irgen->channels,
                                                 DAW_WAV_PCM24, 1, err, errlen);
    int ok = writer && daw_wav_write(writer, x, count);

    ok = writer && daw_wav_close(writer) && ok;
    free(x);

    if (!ok) {
      if (writer) {
        snprintf(err, errlen, "%s: couldn't write it", path);
        remove(path);
      }

      return -1;
    }

    made++;
  }

  return made;
}
