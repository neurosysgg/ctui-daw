/* The platform layer on Windows: os.h and thread.h. Its own calls go
 * through UTF-16 (the W functions), so they don't lean on the manifest's
 * code page; what comes back is UTF-8 with '/'. */
#include "os.h"
#include "thread.h"

#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* open() and fopen() give bytes as they are unless asked for text: the C
 * runtime's default turns every LF written into CR LF. Before main (mingw's
 * binmode.o, meant for this, is empty for the UCRT) */
__attribute__((constructor)) static void files_binary(void) {
  _set_fmode(_O_BINARY);
}

/* the longest path CreateDirectory takes as it is (MAX_PATH less an 8.3
 * name) */
#define SHORT_PATH 248

/* UTF-8 to UTF-16, malloc'd; NULL (errno) when it isn't UTF-8. A longer
 * path than SHORT_PATH from a drive's root ("C:/...", or "/..." on the
 * current one) is made whole and gets \\?\ before it: Windows lifts
 * MAX_PATH without that only where a registry switch is on (and \\?\
 * takes no '/', "." or "..", hence whole) */
static wchar_t *wide(const char *s) {
  const int n =
      MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
  wchar_t *w = n > 0 ? malloc((size_t)n * sizeof *w) : NULL;
  if (!w || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n)) {
    free(w);
    errno = n > 0 ? ENOMEM : EINVAL;
    return NULL;
  }
  const int unc =
      (s[0] == '/' || s[0] == '\\') && (s[1] == '/' || s[1] == '\\');
  if (n <= SHORT_PATH || unc || !daw_os_is_absolute(s)) {
    return w; /* \\?\ already, \\host\share: left as they are */
  }
  const DWORD full = GetFullPathNameW(w, 0, NULL, NULL);
  wchar_t *l = full ? malloc((full + 4) * sizeof *l) : NULL;
  if (!l || !GetFullPathNameW(w, full, l + 4, NULL)) {
    free(l);
    return w;
  }
  memcpy(l, L"\\\\?\\", 4 * sizeof *l);
  free(w);
  return l;
}

/* UTF-16 to UTF-8 into out, '\' as '/': 1, else 0 (too long) */
static int narrow(const wchar_t *w, char *out, size_t cap) {
  const int n = WideCharToMultiByte(
      CP_UTF8, 0, w, -1, out, cap > INT_MAX ? INT_MAX : (int)cap, NULL, NULL);
  if (n <= 0) {
    return 0;
  }
  for (char *c = out; *c; c++) {
    if (*c == '\\') {
      *c = '/';
    }
  }
  return 1;
}

static void set_errno(DWORD e) {
  switch (e) {
  case ERROR_FILE_NOT_FOUND:
  case ERROR_PATH_NOT_FOUND:
  case ERROR_INVALID_DRIVE:
    errno = ENOENT;
    break;
  case ERROR_ACCESS_DENIED:
  case ERROR_SHARING_VIOLATION:
    errno = EACCES;
    break;
  case ERROR_ALREADY_EXISTS:
  case ERROR_FILE_EXISTS:
    errno = EEXIST;
    break;
  case ERROR_DIR_NOT_EMPTY:
    errno = ENOTEMPTY;
    break;
  case ERROR_NOT_SAME_DEVICE:
    errno = EXDEV;
    break;
  default:
    errno = EIO;
  }
}

int daw_os_mkdir(const char *path, unsigned mode) {
  (void)mode;
  wchar_t *w = wide(path);
  if (!w) {
    return -1;
  }
  const BOOL ok = CreateDirectoryW(w, NULL);
  if (!ok) {
    set_errno(GetLastError());
  }
  free(w);
  return ok ? 0 : -1;
}

int daw_os_lstat(const char *path, struct stat *st) { return stat(path, st); }

int daw_os_is_link(const struct stat *st) {
  (void)st;
  return 0;
}

int daw_os_mtime(const char *path, struct timespec *out) {
  wchar_t *w = wide(path);
  WIN32_FILE_ATTRIBUTE_DATA a;
  const BOOL ok = w && GetFileAttributesExW(w, GetFileExInfoStandard, &a);
  if (w && !ok) {
    set_errno(GetLastError());
  }
  free(w);
  if (!ok) {
    return -1;
  }
  /* 100 ns since 1601 to the Unix epoch's seconds and nanoseconds */
  const int64_t t =
      (int64_t)(((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32) |
                a.ftLastWriteTime.dwLowDateTime) -
      116444736000000000LL;
  out->tv_sec = (time_t)(t / 10000000);
  out->tv_nsec = (long)(t % 10000000) * 100;
  return 0;
}

/* path's volume and file index: 1, else 0 */
static int file_id(const char *path, BY_HANDLE_FILE_INFORMATION *info) {
  wchar_t *w = wide(path);
  if (!w) {
    return 0;
  }
  /* FILE_FLAG_BACKUP_SEMANTICS: a folder opens too */
  const HANDLE h =
      CreateFileW(w, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                  NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
  free(w);
  if (h == INVALID_HANDLE_VALUE) {
    return 0;
  }
  const BOOL ok = GetFileInformationByHandle(h, info);
  CloseHandle(h);
  return ok != 0;
}

int daw_os_same_file(const char *a, const char *b) {
  BY_HANDLE_FILE_INFORMATION ia, ib;
  return file_id(a, &ia) && file_id(b, &ib) &&
         ia.dwVolumeSerialNumber == ib.dwVolumeSerialNumber &&
         ia.nFileIndexHigh == ib.nFileIndexHigh &&
         ia.nFileIndexLow == ib.nFileIndexLow;
}

int daw_os_set_mtime(const char *path, int64_t sec) {
  wchar_t *w = wide(path);
  if (!w) {
    return -1;
  }
  /* the attributes' right alone: _wutime64 asks to write the file, which a
   * program or a DLL that's running refuses */
  const HANDLE h =
      CreateFileW(w, FILE_WRITE_ATTRIBUTES,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                  OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
  free(w);
  const uint64_t n = (uint64_t)sec * 10000000 + 116444736000000000ULL;
  const FILETIME t = {(DWORD)n, (DWORD)(n >> 32)};
  const BOOL ok = h != INVALID_HANDLE_VALUE && SetFileTime(h, NULL, &t, &t);
  if (!ok) {
    set_errno(GetLastError());
  }
  if (h != INVALID_HANDLE_VALUE) {
    CloseHandle(h);
  }
  return ok ? 0 : -1;
}

int daw_os_fsync(int fd) { return _commit(fd); }

int daw_os_fsync_path(const char *path) {
  wchar_t *w = wide(path);
  if (!w) {
    return -1;
  }
  const HANDLE h = CreateFileW(w, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
  free(w);
  const BOOL ok = h != INVALID_HANDLE_VALUE && FlushFileBuffers(h);
  if (!ok) {
    set_errno(GetLastError());
  }
  if (h != INVALID_HANDLE_VALUE) {
    CloseHandle(h);
  }
  return ok ? 0 : -1;
}

void daw_os_sync_dir(const char *dir) { (void)dir; }

int daw_os_rename(const char *from, const char *to) {
  wchar_t *f = wide(from), *t = f ? wide(to) : NULL;
  BOOL ok = f && t && MoveFileExW(f, t, MOVEFILE_REPLACE_EXISTING);
  if (f && t && !ok) {
    set_errno(GetLastError());
  }
  free(f);
  free(t);
  return ok ? 0 : -1;
}

long daw_os_pread(int fd, void *buf, size_t n, int64_t at) {
  const HANDLE h = (HANDLE)_get_osfhandle(fd);
  if (h == INVALID_HANDLE_VALUE) {
    errno = EBADF;
    return -1;
  }
  OVERLAPPED o = {.Offset = (DWORD)at, .OffsetHigh = (DWORD)(at >> 32)};
  DWORD got = 0;
  if (!ReadFile(h, buf, n > 0x7fffffff ? 0x7fffffff : (DWORD)n, &got, &o)) {
    const DWORD e = GetLastError();
    if (e == ERROR_HANDLE_EOF) {
      return 0;
    }
    set_errno(e);
    return -1;
  }
  return (long)got;
}

struct DAW_OS_DIR {
  HANDLE find;
  int first;  /* the entry FindFirstFile gave, not yet read */
  int failed; /* no entry at all (an empty folder has "." and "..") */
  WIN32_FIND_DATAW data;
  DAW_OS_DIRENT entry;
};

DAW_OS_DIR *daw_os_opendir(const char *path) {
  const size_t len = strlen(path);
  char *pattern = malloc(len + 3);
  if (!pattern) {
    errno = ENOMEM;
    return NULL;
  }
  snprintf(pattern, len + 3, "%s%s*", path,
           len && (path[len - 1] == '/' || path[len - 1] == '\\') ? "" : "/");
  wchar_t *w = wide(pattern);
  free(pattern);
  DAW_OS_DIR *d = w ? calloc(1, sizeof *d) : NULL;
  if (!d) {
    free(w);
    errno = errno ? errno : ENOMEM;
    return NULL;
  }
  d->find = FindFirstFileExW(w, FindExInfoBasic, &d->data,
                             FindExSearchNameMatch, NULL, 0);
  free(w);
  if (d->find == INVALID_HANDLE_VALUE) {
    const DWORD e = GetLastError();
    if (e != ERROR_FILE_NOT_FOUND) { /* not found: an empty root */
      set_errno(e == ERROR_DIRECTORY ? ERROR_PATH_NOT_FOUND : e);
      free(d);
      return NULL;
    }
    d->failed = 1;
  }
  d->first = 1;
  return d;
}

const DAW_OS_DIRENT *daw_os_readdir(DAW_OS_DIR *d) {
  if (d->failed) {
    return NULL;
  }
  if (!d->first && !FindNextFileW(d->find, &d->data)) {
    return NULL;
  }
  d->first = 0;
  if (!narrow(d->data.cFileName, d->entry.d_name, sizeof d->entry.d_name)) {
    d->entry.d_name[0] = '\0';
  }
  return &d->entry;
}

void daw_os_closedir(DAW_OS_DIR *d) {
  if (d) {
    if (d->find != INVALID_HANDLE_VALUE && !d->failed) {
      FindClose(d->find);
    }
    free(d);
  }
}

char *daw_os_realpath(const char *path) {
  wchar_t *w = wide(path);
  if (!w) {
    return NULL;
  }
  const DWORD n = GetFullPathNameW(w, 0, NULL, NULL);
  wchar_t *full = n ? malloc(n * sizeof *full) : NULL;
  char *out = NULL;
  if (full && GetFullPathNameW(w, n, full, NULL)) {
    if (GetFileAttributesW(full) == INVALID_FILE_ATTRIBUTES) {
      set_errno(GetLastError());
    } else {
      const size_t cap = (size_t)n * 3 + 1;
      out = malloc(cap);
      if (out && !narrow(full, out, cap)) {
        free(out);
        out = NULL;
        errno = ENAMETOOLONG;
      }
    }
  } else if (!full) {
    errno = n ? ENOMEM : ENOENT;
  }
  free(full);
  free(w);
  return out;
}

int daw_os_is_absolute(const char *path) {
  const char c = path[0];
  if (c == '/' || c == '\\') {
    return 1;
  }
  return ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) && path[1] == ':' &&
         (path[2] == '/' || path[2] == '\\');
}

int daw_os_exe_path(char *out, size_t cap) {
  wchar_t w[32768];
  const DWORD n = GetModuleFileNameW(NULL, w, sizeof w / sizeof *w);
  return n > 0 && n < sizeof w / sizeof *w && narrow(w, out, cap);
}

/* an environment variable, UTF-8 with '/': 1, else 0 (unset, empty) */
static int env(const wchar_t *name, char *out, size_t cap) {
  const wchar_t *v = _wgetenv(name);
  return v && *v && narrow(v, out, cap);
}

int daw_os_folder(DAW_OS_FOLDER which, char *out, size_t cap) {
  static const wchar_t *const var[] = {L"XDG_CONFIG_HOME", L"XDG_DATA_HOME",
                                       L"XDG_CACHE_HOME", L"XDG_STATE_HOME"};
  /* an XDG variable still wins when it's set (the suites set them) */
  if (env(var[which], out, cap) && daw_os_is_absolute(out)) {
    return 1;
  }
  return env(which == DAW_OS_CONFIG || which == DAW_OS_DATA ? L"APPDATA"
                                                            : L"LOCALAPPDATA",
             out, cap);
}

const char *daw_os_home(void) {
  static char home[4096];
  return env(L"HOME", home, sizeof home) ||
                 env(L"USERPROFILE", home, sizeof home)
             ? home
             : NULL;
}

struct DAW_OS_WAKE {
  HANDLE ev; /* manual reset: set until drained */
};

DAW_OS_WAKE *daw_os_wake_new(void) {
  DAW_OS_WAKE *w = malloc(sizeof *w);
  if (w && !(w->ev = CreateEventW(NULL, TRUE, FALSE, NULL))) {
    free(w);
    return NULL;
  }
  return w;
}

void daw_os_wake_free(DAW_OS_WAKE *w) {
  if (w) {
    CloseHandle(w->ev);
    free(w);
  }
}

void daw_os_wake_signal(DAW_OS_WAKE *w) { SetEvent(w->ev); }

void daw_os_wake_drain(DAW_OS_WAKE *w) { ResetEvent(w->ev); }

int daw_os_wake_wait(DAW_OS_WAKE *w, int ms) {
  return WaitForSingleObject(w->ev, ms < 0 ? INFINITE : (DWORD)ms) ==
         WAIT_OBJECT_0;
}

intptr_t daw_os_wake_waitable(const DAW_OS_WAKE *w) { return (intptr_t)w->ev; }

int daw_os_has_library(const char *name) {
  wchar_t *w = wide(name);
  const HMODULE m = w ? LoadLibraryW(w) : NULL;
  free(w);
  return m != NULL;
}

void *daw_os_aligned_alloc(size_t align, size_t size) {
  return _aligned_malloc(size ? size : 1, align);
}

void daw_os_aligned_free(void *p) { _aligned_free(p); }

unsigned daw_os_cores(void) {
  DWORD len = 0;
  GetLogicalProcessorInformationEx(RelationProcessorCore, NULL, &len);
  char *buf = len ? malloc(len) : NULL;
  unsigned cores = 0;
  if (buf &&
      GetLogicalProcessorInformationEx(
          RelationProcessorCore,
          (SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *)(void *)buf, &len)) {
    for (DWORD at = 0; at < len;) {
      const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *e =
          (const void *)(buf + at);
      cores += e->Relationship == RelationProcessorCore;
      at += e->Size ? e->Size : len;
    }
  }
  free(buf);
  return cores ? cores : daw_os_cpus();
}

unsigned daw_os_cpus(void) {
  const DWORD n = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
  return n ? (unsigned)n : 1;
}

void daw_os_futex_wait(_Atomic uint32_t *w, uint32_t old) {
  WaitOnAddress((volatile void *)w, &old, sizeof old, INFINITE);
}

void daw_os_futex_wake_all(_Atomic uint32_t *w) { WakeByAddressAll((void *)w); }

int daw_os_tid(void) { return (int)GetCurrentThreadId(); }

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x2
#endif

void daw_os_sleep_until(int64_t due) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  const int64_t left = due - ((int64_t)t.tv_sec * 1000000000 + t.tv_nsec);
  if (left <= 0) {
    return;
  }
  /* a high-resolution timer (Windows 10 1803 on), else the default one */
  HANDLE timer = CreateWaitableTimerExW(
      NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  if (!timer) {
    timer = CreateWaitableTimerExW(NULL, NULL, 0, TIMER_ALL_ACCESS);
  }
  LARGE_INTEGER in = {.QuadPart = -(left + 99) / 100}; /* relative, 100 ns */
  if (timer && SetWaitableTimer(timer, &in, 0, NULL, NULL, FALSE)) {
    WaitForSingleObject(timer, INFINITE);
  } else {
    Sleep((DWORD)((left + 999999) / 1000000));
  }
  if (timer) {
    CloseHandle(timer);
  }
}

int daw_os_thread_realtime(int tid) {
  const HANDLE h =
      OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)tid);
  if (!h) {
    return 0;
  }
  const int p = GetThreadPriority(h);
  CloseHandle(h);
  return p != THREAD_PRIORITY_ERROR_RETURN &&
         p >= THREAD_PRIORITY_TIME_CRITICAL;
}
