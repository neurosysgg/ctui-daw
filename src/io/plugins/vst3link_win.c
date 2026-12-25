/* vst3link.h on Windows: the block a file mapping, the wakes two events,
 * the control channel a pipe each way (one both ways would have the
 * helper's blocked read hold up its writes), the helper a process handle
 * in a job that ends it with the DAW. The helper gets its ends inherited,
 * those alone, their numbers on its command line (vst3/hosting_win.h:
 * "h:BLOCK,IN,OUT,ASKED,DONE"). Our ends of the pipes are overlapped: a
 * read can be waited for a while and left pending. */

#include "vst3link.h"

#include <windows.h>

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vst3proto_kinds.h"

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x2
#endif

#define PIPE_BYTES 65536

/* a pipe's end of ours, and the one operation on it at a time */
typedef struct {
  HANDLE pipe;
  OVERLAPPED o; /* its event ours */
  int pending;
} END;

struct DAW_VST3_LINK {
  DAW_BRIDGE_SHM *shm;
  HANDLE map, asked, done; /* inheritable: the helper's too */
  HANDLE timer;            /* a nap's: finer than a wait's own timeout */
  HANDLE process;          /* NULL: none started, or it was let go */
  DWORD pid;
  END in, out; /* in: read from the helper; out: written to it */
  int open;
  uint32_t head[2]; /* a message's, read as far as got (in.o its rest) */
  uint32_t got;
};

/* --- the pipes ------------------------------------------------------------ */

static void close_handle(HANDLE *h) {
  if (*h && *h != INVALID_HANDLE_VALUE) {
    CloseHandle(*h);
  }

  *h = NULL;
}

/* a pipe of ours: our end into `pipe_end` (read or written), the other's
 * inheritable into theirs; 0 none */
static int make_pipe(END *pipe_end, HANDLE *theirs, int read) {
  static _Atomic unsigned count;
  wchar_t name[80];
  _snwprintf(name, 80, L"\\\\.\\pipe\\ctui-daw-%lu-%u-%llx",
             GetCurrentProcessId(), atomic_fetch_add(&count, 1),
             (unsigned long long)GetTickCount64());
  SECURITY_ATTRIBUTES security = {sizeof security, NULL, TRUE};

  memset(pipe_end, 0, sizeof *pipe_end);
  pipe_end->pipe =
      CreateNamedPipeW(name,
                       (read ? PIPE_ACCESS_INBOUND : PIPE_ACCESS_OUTBOUND) |
                           FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                       PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                       1, PIPE_BYTES, PIPE_BYTES, 0, NULL);

  if (pipe_end->pipe == INVALID_HANDLE_VALUE) {
    pipe_end->pipe = NULL;
    return 0;
  }

  pipe_end->o.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
  *theirs = CreateFileW(name, read ? GENERIC_WRITE : GENERIC_READ, 0, &security,
                        OPEN_EXISTING, 0, NULL);

  if (*theirs == INVALID_HANDLE_VALUE) {
    *theirs = NULL;
  }

  return pipe_end->o.hEvent && *theirs;
}

/* what's pending on `pipe_end` given up on, its memory ours again */
static void cancel(END *pipe_end) {
  if (pipe_end->pending) {
    DWORD count;
    CancelIoEx(pipe_end->pipe, &pipe_end->o);
    GetOverlappedResult(pipe_end->pipe, &pipe_end->o, &count, TRUE);
    pipe_end->pending = 0;
  }
}

static void close_end(END *pipe_end) {
  cancel(pipe_end);
  close_handle(&pipe_end->pipe);
  close_handle(&pipe_end->o.hEvent);
}

/* an operation on `count` bytes at `ptr` begun: 0 the pipe's end */
static int begin(END *pipe_end, void *ptr, DWORD count, int read) {
  ResetEvent(pipe_end->o.hEvent);
  const BOOL ok =
      read ? ReadFile(pipe_end->pipe, ptr, count, NULL, &pipe_end->o)
           : WriteFile(pipe_end->pipe, ptr, count, NULL, &pipe_end->o);

  pipe_end->pending = ok || GetLastError() == ERROR_IO_PENDING;
  return pipe_end->pending;
}

/* the pending operation waited for ms at most: its bytes, 0 the end or an
 * error, -1 not yet (still pending). process gone (NULL: none to ask)
 * and nothing come is the end too: whatever else may hold the pipe */
static long finish(END *pipe_end, HANDLE process, DWORD ms) {
  const HANDLE h[2] = {pipe_end->o.hEvent, process};
  const DWORD w = WaitForMultipleObjects(process ? 2 : 1, h, FALSE, ms);

  if (w == WAIT_TIMEOUT) {
    return -1;
  }

  if (w != WAIT_OBJECT_0) {
    cancel(pipe_end);
    return 0;
  }

  DWORD count = 0;
  const BOOL ok =
      GetOverlappedResult(pipe_end->pipe, &pipe_end->o, &count, FALSE);

  pipe_end->pending = 0;
  return ok ? (long)count : 0;
}

/* `len` bytes read or written whole, however long the helper takes */
static int io(DAW_VST3_LINK *conn, END *pipe_end, void *buf, size_t len,
              int read) {
  char *cur = buf;
  while (len) {
    const DWORD ask = len > (1u << 20) ? (1u << 20) : (DWORD)len;
    const long got = begin(pipe_end, cur, ask, read)
                         ? finish(pipe_end, conn->process, INFINITE)
                         : 0;

    if (got <= 0) {
      return 0;
    }

    cur += got;
    len -= (size_t)got;
  }

  return 1;
}

/* --- the helper's process ------------------------------------------------- */

/* UTF-8 to UTF-16, malloc'd; NULL when it isn't */
static wchar_t *wide(const char *text) {
  const int count =
      MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
  wchar_t *w = count > 0 ? malloc((size_t)count * sizeof *w) : NULL;

  if (w) {
    MultiByteToWideChar(CP_UTF8, 0, text, -1, w, count);
  }

  return w;
}

/* `text` added to a command line as one argument, quoted as the C runtime
 * unquotes it: backslashes doubled before a quote. w has room (2 * length
 * + 4 more) */
static void add_arg(wchar_t *w, const wchar_t *text) {
  w += wcslen(w);
  *w++ = L'"';

  for (;; text++) {
    size_t slashes = 0;
    while (*text == L'\\') {
      slashes++;
      text++;
    }

    if (!*text || *text == L'"') {
      slashes = slashes * 2 + (*text == L'"');
    }

    while (slashes--) {
      *w++ = L'\\';
    }

    if (!*text) {
      break;
    }

    *w++ = *text;
  }

  *w++ = L'"';
  *w++ = L' ';
  *w = 0;
}

/* the job our helpers are in: it ends with us, however we end, and they
 * with it. NULL when there's none to have (they see the pipes close) */
static HANDLE job(void) {
  static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
  static HANDLE j;
  BOOL first;

  if (InitOnceBeginInitialize(&once, 0, &first, NULL) && first) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION x;
    memset(&x, 0, sizeof x);
    x.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    j = CreateJobObjectW(NULL, NULL);

    if (j && !SetInformationJobObject(j, JobObjectExtendedLimitInformation, &x,
                                      sizeof x)) {
      CloseHandle(j);
      j = NULL;
    }

    InitOnceComplete(&once, 0, NULL);
  }

  return j;
}

/* helper run with args (NULL past the last), its output out and err (NULL:
 * dropped), inheriting those and the `count` handles of give, no others: its
 * process and pid, 0 and Windows' error */
static int run(const char *helper, const char *const *args, HANDLE out,
               HANDLE err, const HANDLE *give, int count, HANDLE *process,
               DWORD *pid, DWORD *why) {
  SECURITY_ATTRIBUTES security = {sizeof security, NULL, TRUE};
  HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, &security,
                           OPEN_EXISTING, 0, NULL);
  nul = nul == INVALID_HANDLE_VALUE ? NULL : nul;
  STARTUPINFOEXW startup;
  memset(&startup, 0, sizeof startup);
  startup.StartupInfo.cb = sizeof startup;
  startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup.StartupInfo.hStdInput = nul;
  startup.StartupInfo.hStdOutput = out ? out : nul;
  startup.StartupInfo.hStdError = err ? err : nul;
  /* the list: each once (a handle twice in it is refused) */
  HANDLE list[8];
  int total = 0;
  const HANDLE std[3] = {nul, out, err != out ? err : NULL};

  for (int i = 0; i < 3 + count; i++) {
    const HANDLE h = i < 3 ? std[i] : give[i - 3];
    if (h && total < 8) {
      list[total++] = h;
    }
  }

  wchar_t *exe = wide(helper);
  wchar_t *cmd = NULL;
  int ok = exe != NULL;
  size_t len = exe ? wcslen(exe) * 2 + 8 : 0;

  for (int i = 0; args[i]; i++) {
    len += strlen(args[i]) * 2 + 8;
  }

  cmd = ok ? calloc(len, sizeof *cmd) : NULL;
  ok = cmd != NULL;

  if (ok) {
    add_arg(cmd, exe);
  }

  for (int i = 0; ok && args[i]; i++) {
    wchar_t *arg = wide(args[i]);
    ok = arg != NULL;

    if (arg) {
      add_arg(cmd, arg);
    }

    free(arg);
  }

  *why = ok ? ERROR_SUCCESS : ERROR_INVALID_PARAMETER;
  SIZE_T size = 0;

  InitializeProcThreadAttributeList(NULL, 1, 0, &size);
  startup.lpAttributeList = ok ? malloc(size) : NULL;
  int attrs = 0;

  if (startup.lpAttributeList) {
    attrs =
        InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size);
    ok = attrs &&
         UpdateProcThreadAttribute(startup.lpAttributeList, 0,
                                   PROC_THREAD_ATTRIBUTE_HANDLE_LIST, list,
                                   (SIZE_T)total * sizeof *list, NULL, NULL);
  }

  else {
    ok = 0;
  }

  PROCESS_INFORMATION other_process;
  /* held until it's in the job; no console of its own */
  ok = ok && CreateProcessW(exe, cmd, NULL, NULL, TRUE,
                            EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED |
                                CREATE_NO_WINDOW,
                            NULL, NULL, &startup.StartupInfo, &other_process);

  if (ok) {
    if (job()) {
      AssignProcessToJobObject(job(), other_process.hProcess);
    }

    ResumeThread(other_process.hThread);
    CloseHandle(other_process.hThread);
    *process = other_process.hProcess;
    *pid = other_process.dwProcessId;
  }

  else if (!*why) {
    *why = GetLastError();
  }

  if (attrs) {
    DeleteProcThreadAttributeList(startup.lpAttributeList);
  }

  free(startup.lpAttributeList);
  free(cmd);
  free(exe);
  close_handle(&nul);

  return ok;
}

/* why a helper couldn't be run, Windows' words for e */
static void cant_run(const char *helper, DWORD e, char *err, size_t cap) {
  wchar_t w[160] = L"";
  char text[320] = "";

  FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                 NULL, e, 0, w, 160, NULL);
  WideCharToMultiByte(CP_UTF8, 0, w, -1, text, sizeof text - 1, NULL, NULL);
  text[strcspn(text, "\r\n")] = 0;
  snprintf(err, cap, "couldn't run %.120s: %.100s (%lu)", helper, text, e);
}

/* --- vst3link.h ----------------------------------------------------------- */

DAW_VST3_LINK *daw_vst3_link_new(const DAW_BRIDGE_PLUGIN *plugin, size_t size,
                                 char *err, size_t cap) {
  (void)plugin;
  DAW_VST3_LINK *conn = calloc(1, sizeof *conn);

  if (!conn) {
    snprintf(err, cap, "out of memory");
    return NULL;
  }

  SECURITY_ATTRIBUTES security = {sizeof security, NULL, TRUE};
  conn->map =
      CreateFileMappingW(INVALID_HANDLE_VALUE, &security, PAGE_READWRITE,
                         (DWORD)((uint64_t)size >> 32), (DWORD)size, NULL);
  conn->shm =
      conn->map ? MapViewOfFile(conn->map, FILE_MAP_ALL_ACCESS, 0, 0, 0) : NULL;
  conn->asked = CreateEventW(&security, FALSE, FALSE, NULL);
  conn->done = CreateEventW(&security, FALSE, FALSE, NULL);
  conn->timer = CreateWaitableTimerExW(
      NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);

  if (!conn->timer) {
    conn->timer = CreateWaitableTimerExW(NULL, NULL, 0, TIMER_ALL_ACCESS);
  }

  if (!conn->shm || !conn->asked || !conn->done || !conn->timer) {
    snprintf(err, cap, "no shared block: error %lu", GetLastError());
    daw_vst3_link_free(conn);
    return NULL;
  }

  return conn;
}

DAW_BRIDGE_SHM *daw_vst3_link_shm(const DAW_VST3_LINK *conn) {
  return conn->shm;
}

int daw_vst3_link_start(DAW_VST3_LINK *conn, const char *helper,
                        const DAW_BRIDGE_PLUGIN *plugin, char *err,
                        size_t cap) {
  /* the helper's in, its out */
  HANDLE in = NULL;
  HANDLE out = NULL;
  HANDLE log = NULL;
  DWORD why = 0;
  int ok = make_pipe(&conn->out, &in, 0) && make_pipe(&conn->in, &out, 1);

  if (!ok) {
    why = GetLastError();
  }

  const char *file = getenv("CTUI_DAW_VST3_LOG");
  wchar_t *w = file && *file ? wide(file) : NULL;

  if (w) {
    SECURITY_ATTRIBUTES security = {sizeof security, NULL, TRUE};
    log = CreateFileW(w, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      &security, OPEN_ALWAYS, 0, NULL);
    log = log == INVALID_HANDLE_VALUE ? NULL : log;
    free(w);
  }

  if (ok) {
    const HANDLE give[5] = {conn->map, in, out, conn->asked, conn->done};
    char ends[128];
    snprintf(ends, sizeof ends, "h:%llu,%llu,%llu,%llu,%llu",
             (unsigned long long)(uintptr_t)give[0],
             (unsigned long long)(uintptr_t)give[1],
             (unsigned long long)(uintptr_t)give[2],
             (unsigned long long)(uintptr_t)give[3],
             (unsigned long long)(uintptr_t)give[4]);
    const char *args[] = {"host", plugin->bundle, plugin->cid, ends, NULL};

    ok = run(helper, args, log, log, give, 5, &conn->process, &conn->pid, &why);
  }

  /* the helper's ends its own: a pipe is at its end once it's gone */
  close_handle(&in);
  close_handle(&out);
  close_handle(&log);

  if (!ok) {
    cant_run(helper, why, err, cap);
    return 0;
  }

  conn->open = 1;
  return 1;
}

void daw_vst3_link_up(DAW_VST3_LINK *conn) { (void)conn; }

void daw_vst3_link_quit(DAW_VST3_LINK *conn, unsigned ms) {
  daw_vst3_link_hang_up(conn);
  if (conn->process) {
    if (WaitForSingleObject(conn->process, ms) != WAIT_OBJECT_0) {
      TerminateProcess(conn->process, 1);
      WaitForSingleObject(conn->process, 2000);
    }

    close_handle(&conn->process);
    conn->pid = 0;
  }
}

void daw_vst3_link_free(DAW_VST3_LINK *conn) {
  daw_vst3_link_hang_up(conn);
  if (conn->shm) {
    UnmapViewOfFile(conn->shm);
  }

  close_handle(&conn->map);
  close_handle(&conn->asked);
  close_handle(&conn->done);
  close_handle(&conn->timer);
  close_handle(&conn->process);
  free(conn);
}

int daw_vst3_link_pid(const DAW_VST3_LINK *conn) {
  return conn->process ? (int)conn->pid : -1;
}

int daw_vst3_link_gone(const DAW_VST3_LINK *conn) {
  return WaitForSingleObject(conn->process, 0) == WAIT_OBJECT_0;
}

void daw_vst3_link_kill(DAW_VST3_LINK *conn) {
  TerminateProcess(conn->process, 1);
}

const char *daw_vst3_link_hint(const DAW_BRIDGE_PLUGIN *plugin) {
  (void)plugin;
  return "";
}

void daw_vst3_link_wake(DAW_VST3_LINK *conn) { SetEvent(conn->asked); }

/* the event, the helper's end or the time: a wait's own timeout goes by
 * the system's tick (up to 15.6 ms), past a block's deadline */
static void nap(DAW_VST3_LINK *conn, int64_t ns) {
  const HANDLE h[3] = {conn->done, conn->process, conn->timer};
  const LARGE_INTEGER in = {.QuadPart =
                                -(ns + 99) / 100}; /* 100 ns, from now */
  const BOOL timed = SetWaitableTimer(conn->timer, &in, 0, NULL, NULL, FALSE);

  WaitForMultipleObjects(timed ? 3 : 2, h, FALSE,
                         timed ? INFINITE : (DWORD)((ns + 999999) / 1000000));
}

void daw_vst3_link_nap(DAW_VST3_LINK *conn, uint32_t d, int64_t ns) {
  (void)d; /* an answer since d was read has set the event */
  nap(conn, ns);
}

/* the helper sets done's event once it's up */
void daw_vst3_link_nap_starting(DAW_VST3_LINK *conn, int64_t ns) {
  nap(conn, ns);
}

int daw_vst3_link_send(DAW_VST3_LINK *conn, uint32_t kind, const void *ctx,
                       uint32_t len) {
  uint32_t head[2] = {kind, len};
  return conn->open && io(conn, &conn->out, head, sizeof head, 0) &&
         (!len || io(conn, &conn->out, (void *)ctx, len, 0));
}

int daw_vst3_link_recv(DAW_VST3_LINK *conn, uint32_t *kind, void **data,
                       uint32_t *len, int ms) {
  *data = NULL;
  if (!conn->open) {
    return 0;
  }

  /* the head: a read of it not come by then stays pending, the next
   * call's */
  while (conn->got < sizeof conn->head) {
    if (!conn->in.pending &&
        !begin(&conn->in, (char *)conn->head + conn->got,
               (DWORD)(sizeof conn->head - conn->got), 1)) {
      return 0;
    }

    const long count =
        finish(&conn->in, conn->process, ms < 0 ? INFINITE : (DWORD)ms);
    if (count <= 0) {
      return 0;
    }

    conn->got += (uint32_t)count;
  }

  conn->got = 0;
  if (conn->head[1] > DAW_VST3_MSG_MAX) {
    return -1;
  }

  char *buf = malloc((size_t)conn->head[1] + 1);
  if (!buf || (conn->head[1] && !io(conn, &conn->in, buf, conn->head[1], 1))) {
    free(buf);
    return 0;
  }

  buf[conn->head[1]] = 0;
  *kind = conn->head[0];
  *data = buf;
  *len = conn->head[1];

  return 1;
}

int daw_vst3_link_open(const DAW_VST3_LINK *conn) { return conn->open; }

void daw_vst3_link_hang_up(DAW_VST3_LINK *conn) {
  conn->open = 0;
  close_end(&conn->in);
  close_end(&conn->out);
}

void daw_vst3_link_front(const DAW_VST3_LINK *conn) {
  AllowSetForegroundWindow(conn->pid);
}

/* --- a scan --------------------------------------------------------------- */

char *daw_vst3_link_scan(const char *helper, const char *bundle,
                         unsigned timeout_ms, int *timed, char *why,
                         size_t cap) {
  END in;
  HANDLE theirs = NULL;
  HANDLE process = NULL;
  DWORD pid;
  DWORD err = 0;
  *timed = 0;
  const char *args[] = {"scan", bundle, NULL};
  int ok = make_pipe(&in, &theirs, 1);

  if (!ok) {
    err = GetLastError();
  }

  /* what plugins print is theirs: not ours to show */
  ok = ok && run(helper, args, theirs, NULL, NULL, 0, &process, &pid, &err);
  close_handle(&theirs);

  if (!ok) {
    close_end(&in);
    cant_run(helper, err, why, cap);
    return NULL;
  }

  char *out = NULL;
  size_t len = 0;
  size_t room = 0;

  for (;;) {
    if (room - len < 65537) {
      room = room ? room * 2 : 1 << 17;
      char *buf = realloc(out, room);

      if (!buf) {
        break;
      }

      out = buf;
    }

    const long count =
        begin(&in, out + len, 65536, 1) ? finish(&in, NULL, timeout_ms) : 0;
    if (count <= 0) {
      *timed = count < 0;
      break;
    }

    len += (size_t)count;
  }

  close_end(&in);
  if (*timed) {
    TerminateProcess(process, 1);
  }

  DWORD code = 1;
  WaitForSingleObject(process, *timed ? 2000 : timeout_ms);
  GetExitCodeProcess(process, &code);

  if (code == STILL_ACTIVE) {
    /* its output closed, itself hung */
    *timed = 1;
    TerminateProcess(process, 1);
  }

  CloseHandle(process);
  if (*timed) {
    snprintf(why, cap, "timed out (%u ms without a word)", timeout_ms);
  }

  else if (code >= 0xC0000000u || code == 3) {
    /* 3: the C runtime's abort */
    snprintf(why, cap, "crashed (0x%lx)", code);
  }

  else if (!len) {
    snprintf(why, cap, "exited %lu without a scan", code);
  }

  else {
    out[len] = 0;
    return out; /* a scan, or the helper's error scan (exit 2) */
  }

  free(out);
  return NULL;
}
