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
  const char *env = getenv("CTUI_DAW_IMPULSES"), *home = daw_os_home();
  int n;
  if (env && daw_os_is_absolute(env)) {
    n = snprintf(out, cap, "%s", env);
  } else if (home && home[0]) {
    n = snprintf(out, cap, "%s/Documents/ctui-daw/Impulses", home);
  } else {
    return 0;
  }
  return n > 0 && (size_t)n < cap;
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
    const DAW_IRGEN_INFO *ir = daw_irgen_at(i);
    snprintf(path, sizeof path, "%s/Factory/%s.flac", dir, ir->name);
    struct stat st;
    if (!stat(path, &st)) {
      continue;
    }
    char *slash = strrchr(path, '/');
    *slash = '\0';
    if (!daw_file_mkdirs(path)) {
      snprintf(err, errlen, "%s: can't make it", path);
      return -1;
    }
    *slash = '/';
    uint32_t n;
    float *x = daw_irgen_render(i, RATE, &n);
    if (!x) {
      snprintf(err, errlen, "out of memory");
      return -1;
    }
    DAW_WAV_WRITER *w = daw_wav_create_file(path, RATE, ir->channels,
                                            DAW_WAV_PCM24, 1, err, errlen);
    int ok = w && daw_wav_write(w, x, n);
    ok = w && daw_wav_close(w) && ok;
    free(x);
    if (!ok) {
      if (w) {
        snprintf(err, errlen, "%s: couldn't write it", path);
        remove(path);
      }
      return -1;
    }
    made++;
  }
  return made;
}
