/* hosting.h on Windows (ctui-daw-vst3.exe host BUNDLE CID FDS): the
 * plugin's instance played through the bridge as the Linux helper plays
 * one (hostcore.h). FDS says where the DAW is:
 *
 * - "h:BLOCK,IN,OUT,ASKED,DONE", the DAW on Windows too
 *   (io/plugins/vst3link_win.c): handles it had us inherit -- the block a
 *   file mapping, the control channel a pipe each way, the wakes events.
 *   The plugin's editor opens in a window of ours (editor_win.c).
 * - "PID:BLOCK,IN,OUT,ASKED,DONE", under wine, the DAW on Linux
 *   (io/plugins/wine.h): its descriptors, each opened as
 *   Z:\proc\PID\fd\N (wine's server opens a program's files, so not
 *   /proc/self) -- the block a memfd, the wakes a byte on a pipe each way
 *   where Linux has futexes: wine runs no futex of a Windows program's (a
 *   raw futex syscall from one fails with STATUS_INVALID_PARAMETER). No
 *   editor.
 *
 * The controller's edits go out from a thread of their own, woken by each
 * (a request's replies and they under one lock). The main thread is the
 * plugin's UI thread as a Windows DAW's is: a message loop, the requests
 * posted to it by a thread reading the pipe -- what a plugin posts to
 * itself there runs (Kilohearts' load a state's sample from such a
 * message: without it a Convolver had none). They're posted to a window,
 * not the thread: a loop that isn't ours (a plugin's dialog or menu, a
 * window's edge or title dragged) hands a window its messages, and drops
 * a thread's. */

#include <windows.h>

#include <avrt.h>
#include <ole2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__SSE__)
#include <xmmintrin.h>
#endif

#include "editor.h"
#include "hostcore.h"
#include "hosting_win.h"
#include "io/plugins/vst3proto_kinds.h"
#include "module.h"

/* a request read, to the main thread's window: a REQ in lParam (NULL: the
 * channel's end) */
#define WM_REQUEST (WM_APP + 1)
#define EDIT_TICK_MS 30 /* the controller told what changed, an editor open */

typedef struct REQ {
  uint32_t kind, len;
  void *data;
  struct REQ *next;
} REQ;

typedef struct {
  DAW_VST3_HOSTED core;     /* first */
  int native;               /* the DAW's a Windows one: handles, events */
  HWND win;                 /* where the requests go: message-only */
  HANDLE in, out;           /* the control channel */
  HANDLE asked, done;       /* the blocks' wakes */
  CRITICAL_SECTION channel; /* a request answered, edits told: one at once */
  /* requests come, oldest first: one read while another's being answered
   * (a plugin's own message loop inside it) waits its turn, the replies
   * in the order asked */
  REQ *first, **last;
  int answering;
  DAW_VST3_EDITOR *editor;
} HOST;

/* the controller's edits wake their thread (one instance a process) */
static HANDLE edited;

static void wake_edits(void) { SetEvent(edited); }

static DWORD WINAPI edits_thread(void *arg) {
  HOST *h = arg;
  while (WaitForSingleObject(edited, INFINITE) == WAIT_OBJECT_0) {
    EnterCriticalSection(&h->channel);
    daw_vst3_core_flush(&h->core);
    LeaveCriticalSection(&h->channel);
  }

  return 0;
}

/* the messages bar the requests (the one being answered first) */
static void pump(void) {
  MSG msg;
  while (PeekMessageW(&msg, NULL, 0, WM_REQUEST - 1, PM_REMOVE) ||
         PeekMessageW(&msg, NULL, WM_REQUEST + 1, 0xffffffffu, PM_REMOVE)) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }
}

/* the main thread's messages served for about ms */
static void idle(DAW_VST3_HOSTED *core, int ms) {
  (void)core;
  const DWORD first_track = GetTickCount();

  for (;;) {
    pump();
    const DWORD gone = GetTickCount() - first_track;

    if (gone >= (DWORD)ms) {
      return;
    }

    MsgWaitForMultipleObjects(0, NULL, FALSE, (DWORD)ms - gone, QS_ALLINPUT);
  }
}

static HANDLE fd_handle(int pid, int fd, DWORD access) {
  char path[64];
  snprintf(path, sizeof path, "Z:\\proc\\%d\\fd\\%d", pid, fd);
  return CreateFileA(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                     OPEN_EXISTING, 0, NULL);
}

static int io(HANDLE h, void *buf, size_t len, int out) {
  char *cur = buf;
  while (len) {
    DWORD got = 0;
    DWORD ask = len > (1u << 30) ? (1u << 30) : (DWORD)len;

    if (!(out ? WriteFile(h, cur, ask, &got, NULL)
              : ReadFile(h, cur, ask, &got, NULL)) ||
        !got) {
      return 0;
    }

    cur += got;
    len -= got;
  }

  return 1;
}

static int send_pipe(void *ctx, uint32_t kind, const void *a, uint32_t alen,
                     const void *b, uint32_t blen) {
  HOST *h = ctx;
  uint32_t head[2] = {kind, alen + blen};
  return io(h->out, head, sizeof head, 1) &&
         (!alen || io(h->out, (void *)a, alen, 1)) &&
         (!blen || io(h->out, (void *)b, blen, 1));
}

/* the next request, its bytes malloc'd (NUL past len); 0 at the end */
static int recv_pipe(HOST *h, uint32_t *kind, void **data, uint32_t *len) {
  uint32_t head[2];
  *data = NULL;

  if (!io(h->in, head, sizeof head, 0) || head[1] > DAW_VST3_MSG_MAX) {
    return 0;
  }

  char *buf = malloc((size_t)head[1] + 1);
  if (!buf || (head[1] && !io(h->in, buf, head[1], 0))) {
    free(buf);
    return 0;
  }

  buf[head[1]] = 0;
  *kind = head[0];
  *data = buf;
  *len = head[1];

  return 1;
}

/* the pipe read, each request posted to the main thread, then its end */
static DWORD WINAPI reader_thread(void *arg) {
  HOST *h = arg;
  REQ *request;

  do {
    request = malloc(sizeof *request);
    if (request &&
        !recv_pipe(h, &request->kind, &request->data, &request->len)) {
      free(request);
      request = NULL;
    }
  } while (PostMessageW(h->win, WM_REQUEST, 0, (LPARAM)request) && request);

  return 0;
}

/* --- the editor ----------------------------------------------------------- */

/* closed by its user (or its window gone): the DAW's told */
static void editor_closed(HOST *h) {
  daw_vst3_editor_close(h->editor);
  h->editor = NULL;
  KillTimer(h->win, 1);
  EnterCriticalSection(&h->channel);
  send_pipe(h, DAW_VST3_EV_CLOSED, NULL, 0, NULL, 0);
  LeaveCriticalSection(&h->channel);
}

/* the editor shown (u32 1, the title) or closed (u32 0) */
static void editor(DAW_VST3_HOSTED *core, const uint8_t *data, uint32_t len) {
  HOST *h = (HOST *)core;
  uint32_t open = 0;
  char err[256] = "";

  if (len >= 4) {
    memcpy(&open, data, 4);
  }

  if (h->editor && !daw_vst3_editor_dispatch(h->editor)) {
    editor_closed(h); /* closed a moment ago, not seen to yet */
  }

  if (open && !h->editor) {
    daw_vst3_core_sync(core); /* it opens on the values the DAW set */
    h->editor = daw_vst3_editor_open(
        core->in.ctl, len > 4 ? (const char *)data + 4 : "ctui-daw", err,
        sizeof err);

    if (h->editor) {
      SetTimer(h->win, 1, EDIT_TICK_MS, NULL);
    }
  }

  else if (open) {
    daw_vst3_editor_raise(h->editor); /* the DAW lost track of it */
  }

  else if (h->editor) {
    KillTimer(h->win, 1);
    daw_vst3_editor_close(h->editor);
    h->editor = NULL;
  }

  uint32_t r[4] = {open ? h->editor != NULL : 1, 0, 0, 0};
  if (h->editor) {
    int w;
    int ht;
    daw_vst3_editor_size(h->editor, &w, &ht);
    r[1] = (uint32_t)w;
    r[2] = (uint32_t)ht;
    r[3] = daw_vst3_editor_window(h->editor);
  }

  send_pipe(h, DAW_VST3_REPLY, r, sizeof r, err, (uint32_t)strlen(err));
}

/* --- the requests --------------------------------------------------------- */

/* what's come answered, in order; inside an answer already, left to it */
static void answer(HOST *h) {
  if (h->answering) {
    return;
  }

  h->answering = 1;
  for (REQ *r; (r = h->first);) {
    h->first = r->next;
    if (!h->first) {
      h->last = &h->first;
    }

    EnterCriticalSection(&h->channel);
    daw_vst3_core_request(&h->core, r->kind, r->data, r->len);
    LeaveCriticalSection(&h->channel);
    free(r->data);
    free(r);
  }

  h->answering = 0;
}

static LRESULT CALLBACK requests(HWND win, UINT msg, WPARAM wparam, LPARAM lp) {
  HOST *h = (HOST *)GetWindowLongPtrW(win, GWLP_USERDATA);
  if (h && msg == WM_REQUEST) {
    REQ *request = (REQ *)lp;
    if (!request) {
      PostQuitMessage(0);
      return 0;
    }

    request->next = NULL;
    *h->last = request;
    h->last = &request->next;
    answer(h);

    return 0;
  }

  if (h && msg == WM_TIMER) {
    daw_vst3_core_sync(&h->core);
    return 0;
  }

  return DefWindowProcW(win, msg, wparam, lp);
}

/* the requests' window, never shown */
static HWND request_window(HOST *h) {
  WNDCLASSEXW window_class;
  memset(&window_class, 0, sizeof window_class);
  window_class.cbSize = sizeof window_class;
  window_class.lpfnWndProc = requests;
  window_class.hInstance = GetModuleHandleW(NULL);
  window_class.lpszClassName = L"ctui-daw-vst3 requests";
  RegisterClassExW(&window_class);
  HWND window =
      CreateWindowExW(0, window_class.lpszClassName, L"", 0, 0, 0, 0, 0,
                      HWND_MESSAGE, NULL, window_class.hInstance, NULL);

  if (window) {
    SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)h);
  }

  return window;
}

/* --- the blocks ----------------------------------------------------------- */

/* until the DAW asks for a block; 0: it's gone (a Windows DAW's end shows
 * on the channel, which wakes this: the event has no end) */
static int wait_asked(HOST *h) {
  char letter;
  return h->native ? WaitForSingleObject(h->asked, INFINITE) == WAIT_OBJECT_0
                   : io(h->asked, &letter, 1, 0);
}

static void tell_done(HOST *h) {
  if (h->native) {
    SetEvent(h->done);
  }

  else {
    io(h->done, "", 1, 1);
  }
}

static DWORD WINAPI process_thread(void *arg) {
  HOST *h = arg;
  DAW_BRIDGE_SHM *shm = h->core.shm;
#if defined(__SSE__)
  _mm_setcsr(_mm_getcsr() | 0x8040); /* FTZ, DAZ: as the engine's thread */
#endif
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);

  if (h->native) {
    /* as the DAW's own (io/win_internal.h) */
    DWORD task = 0;
    AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
  }

  uint32_t seen = atomic_load_explicit(&shm->done, memory_order_relaxed);
  for (;;) {
    uint32_t row = atomic_load_explicit(&shm->request, memory_order_acquire);
    if (atomic_load_explicit(&shm->state, memory_order_acquire) ==
        DAW_BRIDGE_QUIT) {
      break;
    }

    if (row == seen) {
      if (!wait_asked(h)) {
        break; /* the DAW's gone */
      }

      continue;
    }

    pthread_mutex_lock(&h->core.proc); /* a restart's: the block late */
    daw_vst3_core_process(&h->core);
    pthread_mutex_unlock(&h->core.proc);
    daw_vst3_core_settled(&h->core);
    seen = row;
    atomic_store_explicit(&shm->done, row, memory_order_release);
    tell_done(h);
  }

  return 0;
}

/* the DAW's ends opened from FDS (above) and the block mapped into h; 0,
 * said on stderr */
static int connect_daw(HOST *h, const char *fds) {
  HANDLE map = NULL;
  size_t size = 0;
  unsigned long long n[5];
  int pid;

  h->native = sscanf(fds, "h:%llu,%llu,%llu,%llu,%llu", &n[0], &n[1], &n[2],
                     &n[3], &n[4]) == 5;
  if (h->native) {
    map = (HANDLE)(uintptr_t)n[0];
    h->in = (HANDLE)(uintptr_t)n[1];
    h->out = (HANDLE)(uintptr_t)n[2];
    h->asked = (HANDLE)(uintptr_t)n[3];
    h->done = (HANDLE)(uintptr_t)n[4];

    /* ours alone: no program the plugin starts gets them, or a pipe
     * would outlive us */
    for (int i = 0; i < 5; i++) {
      SetHandleInformation((HANDLE)(uintptr_t)n[i], HANDLE_FLAG_INHERIT, 0);
    }
  }

  else if (sscanf(fds, "%d:%llu,%llu,%llu,%llu,%llu", &pid, &n[0], &n[1], &n[2],
                  &n[3], &n[4]) == 6) {
    HANDLE mem = fd_handle(pid, (int)n[0], GENERIC_READ | GENERIC_WRITE);
    h->in = fd_handle(pid, (int)n[1], GENERIC_READ);
    h->out = fd_handle(pid, (int)n[2], GENERIC_WRITE);
    h->asked = fd_handle(pid, (int)n[3], GENERIC_READ);
    h->done = fd_handle(pid, (int)n[4], GENERIC_WRITE);

    if (mem == INVALID_HANDLE_VALUE || h->in == INVALID_HANDLE_VALUE ||
        h->out == INVALID_HANDLE_VALUE || h->asked == INVALID_HANDLE_VALUE ||
        h->done == INVALID_HANDLE_VALUE) {
      fprintf(stderr, "ctui-daw-vst3.exe: the DAW's %s not there (%lu)\n", fds,
              GetLastError());
      return 0;
    }

    map = CreateFileMappingA(mem, NULL, PAGE_READWRITE, 0, 0, NULL);
    LARGE_INTEGER counter;
    size = GetFileSizeEx(mem, &counter) ? (size_t)counter.QuadPart : 0;
  }

  else {
    fprintf(stderr, "ctui-daw-vst3.exe: not h:N,N,N,N,N or PID:N,N,N,N,N: %s\n",
            fds);
    return 0;
  }

  DAW_BRIDGE_SHM *shm =
      map ? MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0) : NULL;
  MEMORY_BASIC_INFORMATION region;

  if (h->native && shm && VirtualQuery(shm, &region, sizeof region)) {
    size = region.RegionSize; /* a mapping without a file: its view's */
  }

  if (!shm || size < sizeof *shm || shm->magic != DAW_BRIDGE_MAGIC ||
      shm->version != DAW_BRIDGE_VERSION || !shm->max_block ||
      shm->max_block > 65536 || daw_bridge_shm_size(shm->max_block) > size) {
    fprintf(stderr,
            "ctui-daw-vst3.exe: the block not mapped or not ours "
            "(%lu)\n",
            GetLastError());
    return 0;
  }

  h->core.shm = shm;
  return 1;
}

int daw_vst3_host_win(const char *bundle, const char *cid, const char *fds) {
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
  HOST h;
  memset(&h, 0, sizeof h);
  h.last = &h.first;

  if (!connect_daw(&h, fds)) {
    return 1;
  }

  if (h.native) {
    /* what a plugin's editor counts on: OLE on its thread (files dropped,
     * dialogs), its pixels the display's own */
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    OleInitialize(NULL);
    h.core.editor = editor;
  }

  h.core.send = send_pipe;
  h.core.send_ctx = &h;
  h.core.idle = idle;
  pthread_mutex_init(&h.core.proc, NULL);
  InitializeCriticalSection(&h.channel);
  edited = CreateEventA(NULL, FALSE, FALSE, NULL);
  char err[256];
  DAW_VST3_MODULE module;
  Steinberg_TUID id;

  if (!daw_vst3_tuid_parse(cid, id)) {
    daw_vst3_core_fail(&h.core, "not a class id");
    return 1;
  }

  daw_vst3_tuid_com(id); /* the scan's text order into the plugin's */
  if (!daw_vst3_module_open(&module, bundle, err, sizeof err)) {
    daw_vst3_core_fail(&h.core, err);
    return 1;
  }

  if (!daw_vst3_instance_open(&h.core.in, module.factory, id,
                              daw_vst3_core_handler(wake_edits), err,
                              sizeof err)) {
    daw_vst3_core_fail(&h.core, err);
    daw_vst3_module_close(&module);
    return 1;
  }

  HANDLE thread = NULL;
  h.win = request_window(&h);

  if (!h.win) {
    snprintf(err, sizeof err, "no window for its requests");
  }

  if (!h.win || !daw_vst3_core_start(&h.core, err, sizeof err) ||
      !(thread = CreateThread(NULL, 0, process_thread, &h, 0, NULL))) {
    daw_vst3_core_fail(&h.core, err);
    daw_vst3_instance_close(&h.core.in);
    daw_vst3_module_close(&module);

    return 1;
  }

  atomic_store_explicit(&h.core.shm->state, DAW_BRIDGE_READY,
                        memory_order_release);
  if (h.native) {
    SetEvent(h.done); /* the DAW may be waiting for us to be up */
  }

  if (edited) {
    CreateThread(NULL, 0, edits_thread, &h, 0, NULL);
    SetEvent(edited); /* what it reported loading */
  }

  if (!CreateThread(NULL, 0, reader_thread, &h, 0, NULL)) {
    atomic_store_explicit(&h.core.shm->state, DAW_BRIDGE_QUIT,
                          memory_order_release);
  }

  MSG msg;
  while (atomic_load_explicit(&h.core.shm->state, memory_order_acquire) !=
             DAW_BRIDGE_QUIT &&
         GetMessageW(&msg, NULL, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);

    if (h.editor && !daw_vst3_editor_dispatch(h.editor)) {
      editor_closed(&h);
    }
  }

  daw_vst3_editor_close(h.editor);
  h.editor = NULL;
  /* the channel closed or QUIT: the thread let go, the plugin shut down */
  atomic_store_explicit(&h.core.shm->state, DAW_BRIDGE_QUIT,
                        memory_order_release);
  atomic_fetch_add_explicit(&h.core.shm->request, 1, memory_order_release);

  if (h.native) {
    SetEvent(h.asked); /* the DAW gone without a word: ours to wake it */
  }

  WaitForSingleObject(thread, 2000); /* else the DAW's QUIT does */
  EnterCriticalSection(&h.channel);  /* the edits' thread kept out for good */
  daw_vst3_core_stop(&h.core);
  daw_vst3_module_close(&module);

  return 0;
}
