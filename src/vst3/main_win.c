/* ctui-daw-vst3.exe: main.c's helper built for Windows -- beside a
 * Windows ctui-daw, or run under wine by a Linux one (io/plugins/wine.h; BUNDLE
 * a wine path, Z:\..., then): `scan BUNDLE`, what a bundle holds, as the
 * Linux helper's JSON; `host BUNDLE CID FDS`, one instance played through
 * the bridge (hosting_win.c). */

#include <windows.h>

#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hosting_win.h"
#include "scan.h"

static void usage(void) {
  fputs("usage: ctui-daw-vst3.exe scan BUNDLE      (its classes as JSON)\n"
        "       ctui-daw-vst3.exe host BUNDLE CID h:BLOCK,IN,OUT,ASKED,DONE\n"
        "         (one instance: the DAW's handles; PID:... its descriptors,\n"
        "         under wine)\n",
        stderr);
}

typedef struct {
  HANDLE out;
  int failed;
} SCAN_OUT;

/* what's in `buf` so far written out, `buf` emptied */
static void flush_out(CTUI_BUF *buf, void *ctx) {
  SCAN_OUT *scan_out = ctx;
  for (size_t at = 0; at < buf->len;) {
    DWORD count = 0;
    if (!WriteFile(scan_out->out, buf->s + at, (DWORD)(buf->len - at), &count,
                   NULL) ||
        !count) {
      scan_out->failed = 1;
      break;
    }

    at += count;
  }

  buf->len = 0;
  if (buf->s) {
    buf->s[0] = 0;
  }
}

int main(int argc, char **argv) {
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
  if (argc == 3 && strcmp(argv[1], "scan") == 0) {
    /* stdout kept for our own output: what a plugin prints (its CRT's
     * or the process's handle) goes to stderr instead */
    HANDLE self = GetCurrentProcess();
    HANDLE out = NULL;

    if (!DuplicateHandle(self, GetStdHandle(STD_OUTPUT_HANDLE), self, &out, 0,
                         FALSE, DUPLICATE_SAME_ACCESS)) {
      return 1;
    }

    fflush(stdout);
    _dup2(_fileno(stderr), _fileno(stdout));
    SetStdHandle(STD_OUTPUT_HANDLE, GetStdHandle(STD_ERROR_HANDLE));
    CTUI_BUF buf = {0};
    SCAN_OUT scan_out = {out, 0};
    int ok = daw_vst3_scan(argv[2], &buf, flush_out, &scan_out);

    flush_out(&buf, &scan_out);
    free(buf.s);
    CloseHandle(out);

    return scan_out.failed ? 1 : ok ? 0 : 2;
  }

  if (argc == 5 && strcmp(argv[1], "host") == 0) {
    return daw_vst3_host_win(argv[2], argv[3], argv[4]);
  }

  usage();
  return 1;
}
