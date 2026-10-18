#define _GNU_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "scan.h"

/* ctui-daw-vst3: the process a VST3 plugin lives in, apart from the DAW
 * (ctui-wm's notes/daw.md "d6+: the calls": a crash or a hang takes this
 * process, never ctui-daw). d6a: `scan`, what a bundle holds. */

static void usage(void) {
  fputs("usage: ctui-daw-vst3 scan BUNDLE  (its classes as JSON)\n", stderr);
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

/* what's in b so far written out, b emptied */
static void flush_out(CTUI_BUF *b, void *ctx) {
  OUT *o = ctx;
  if (b->len &&
      (fwrite(b->s, 1, b->len, o->out) != b->len || fflush(o->out) != 0)) {
    o->failed = 1;
  }
  b->len = 0;
  if (b->s) {
    b->s[0] = 0;
  }
}

int main(int argc, char **argv) {
  if (argc == 3 && strcmp(argv[1], "scan") == 0) {
    FILE *out = own_stdout();
    if (!out) {
      perror("ctui-daw-vst3");
      return 1;
    }
    CTUI_BUF b = {0};
    OUT o = {out, 0};
    int ok = daw_vst3_scan(argv[2], &b, flush_out, &o);
    flush_out(&b, &o);
    free(b.s);
    o.failed |= fclose(out) != 0;
    return o.failed ? 1 : ok ? 0 : 2;
  }
  usage();
  return 1;
}
