#include "cli_tty.h"

#include <stdint.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static int raw;
static DWORD saved_in, saved_err;
static int err_set;

int daw_cli_tty_raw(void) {
  const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
  const HANDLE err = GetStdHandle(STD_ERROR_HANDLE);

  if (GetConsoleMode(err, &saved_err)) {
    err_set = SetConsoleMode(err, saved_err | ENABLE_PROCESSED_OUTPUT |
                                      ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
  }

  /* ctrl+C stays a signal */
  raw = GetConsoleMode(in, &saved_in) &&
        SetConsoleMode(in, (saved_in | ENABLE_PROCESSED_INPUT) &
                               ~(DWORD)(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT));
  return raw;
}

void daw_cli_tty_restore(void) {
  if (raw) {
    SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), saved_in);
    raw = 0;
  }

  if (err_set) {
    SetConsoleMode(GetStdHandle(STD_ERROR_HANDLE), saved_err);
    err_set = 0;
  }
}

/* the console's handle is set by more than keys (the mouse, a key let go,
 * the window's focus): those are read past */
char daw_cli_tty_key(int ms) {
  const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
  if (!raw) {
    Sleep((DWORD)ms);
    return 0;
  }

  if (WaitForSingleObject(in, (DWORD)ms) != WAIT_OBJECT_0) {
    return 0;
  }

  DWORD count = 0;
  INPUT_RECORD input;

  while (GetNumberOfConsoleInputEvents(in, &count) && count &&
         ReadConsoleInputW(in, &input, 1, &count) && count) {
    const KEY_EVENT_RECORD *key_event = &input.Event.KeyEvent;
    if (input.EventType == KEY_EVENT && key_event->bKeyDown &&
        key_event->uChar.UnicodeChar > 0 &&
        key_event->uChar.UnicodeChar < 0x80) {
      return (char)key_event->uChar.UnicodeChar;
    }
  }

  return 0;
}

int daw_cli_tty_err(void) {
  DWORD mode;
  return GetConsoleMode(GetStdHandle(STD_ERROR_HANDLE), &mode) != 0;
}

double daw_cli_cpu_s(void) {
  FILETIME made;
  FILETIME ended;
  FILETIME kernel;
  FILETIME user;

  if (!GetProcessTimes(GetCurrentProcess(), &made, &ended, &kernel, &user)) {
    return 0;
  }

  const uint64_t started =
      ((uint64_t)kernel.dwHighDateTime << 32 | kernel.dwLowDateTime) +
      ((uint64_t)user.dwHighDateTime << 32 | user.dwLowDateTime);
  return (double)started / 1e7;
}
