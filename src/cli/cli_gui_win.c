/* ctui-daw.exe as a windowed program (the Makefile's GUI link; ctui-daw.com
 * is the same for a console): started from the desktop it has no stderr, so
 * what's said there is kept, and shown in a box when it ends in an error. */
#include "cli_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static wchar_t kept[MAX_PATH + 40]; /* stderr's file, "" none */

/* whether this program was linked as a windowed one */
static int windowed(void) {
  const char *base = (const char *)GetModuleHandleW(NULL);
  const IMAGE_DOS_HEADER *dos = (const void *)base;
  const IMAGE_NT_HEADERS *nt = (const void *)(base + dos->e_lfanew);
  return nt->OptionalHeader.Subsystem == IMAGE_SUBSYSTEM_WINDOWS_GUI;
}

void daw_cli_gui_begin(void) {
  const HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
  if (!windowed() || (err && err != INVALID_HANDLE_VALUE &&
                      GetFileType(err) != FILE_TYPE_UNKNOWN)) {
    return; /* a console's, or someone reads it */
  }
  wchar_t dir[MAX_PATH + 1];
  const DWORD n = GetTempPathW(MAX_PATH + 1, dir);
  if (!n || n > MAX_PATH) {
    return;
  }
  _snwprintf(kept, sizeof kept / sizeof *kept - 1, L"%lsctui-daw-%lu.txt", dir,
             GetCurrentProcessId());
  if (!_wfreopen(kept, L"w", stderr)) {
    kept[0] = 0;
    return;
  }
  setvbuf(stderr, NULL, _IONBF, 0);
}

void daw_cli_gui_end(int status) {
  if (!kept[0]) {
    return;
  }
  fclose(stderr);
  FILE *f = status ? _wfopen(kept, L"rb") : NULL;
  if (f) {
    char s[4096];
    wchar_t w[4096];
    const size_t n = fread(s, 1, sizeof s - 1, f);
    s[n] = 0;
    fclose(f);
    if (n && MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 4096)) {
      MessageBoxW(NULL, w, L"ctui-daw", MB_OK | MB_ICONERROR);
    }
  }
  _wremove(kept);
  kept[0] = 0;
}
