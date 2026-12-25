#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hosting.h"
#include "scan.h"

/* ctui-daw-vst3: the process a VST3 plugin lives in, apart from the DAW
 * (notes/daw.md "d6+: the calls": a crash or a hang takes this
 * process, never ctui-daw): `scan`, what a bundle holds (d6a); `host`,
 * one instance played through the bridge (d6b; hosting.h). */

static void usage(void) {
  fputs("usage: ctui-daw-vst3 scan BUNDLE      (its classes as JSON)\n"
        "       ctui-daw-vst3 host BUNDLE CID  (one instance: the block on fd\n"
        "                                       3, the control socket on 4)\n",
        stderr);
}

/* stdout kept for our own output: a plugin printing to it (many do)
 * goes to stderr instead, so what we write can't be mixed with it */
static FILE *own_stdout(void) {
  fflush(stdout);
  int fd = dup(STDOUT_FILENO);

  if (fd < 0 || dup2(STDERR_FILENO, STDOUT_FILENO) < 0) {
    return NULL;
  }

  return fdopen(fd, "w");
}

typedef struct {
  FILE *out;
  int failed;
} OUT;

/* what's in `buf` so far written out, `buf` emptied */
static void flush_out(CTUI_BUF *buf, void *ctx) {
  OUT *output = ctx;
  if (buf->len && (fwrite(buf->s, 1, buf->len, output->out) != buf->len ||
                   fflush(output->out) != 0)) {
    output->failed = 1;
  }

  buf->len = 0;
  if (buf->s) {
    buf->s[0] = 0;
  }
}

int main(int argc, char **argv) {
  if (argc == 3 && strcmp(argv[1], "scan") == 0) {
    FILE *out = own_stdout();
    if (!out) {
      perror("ctui-daw-vst3");
      return 1;
    }

    CTUI_BUF buf = {0};
    OUT output = {out, 0};
    int ok = daw_vst3_scan(argv[2], &buf, flush_out, &output);

    flush_out(&buf, &output);
    free(buf.s);
    output.failed |= fclose(out) != 0;

    return output.failed ? 1 : ok ? 0 : 2;
  }

  if (argc == 4 && strcmp(argv[1], "host") == 0) {
    return daw_vst3_host_main(argv[2], argv[3], 3, 4);
  }

  usage();
  return 1;
}
