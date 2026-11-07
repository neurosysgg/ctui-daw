/* hosting.h under wine (ctui-daw-vst3.exe host BUNDLE CID FDS): the
 * Windows plugin's instance played through the bridge as the Linux
 * helper plays one (hostcore.h), on what wine can reach of the DAW's
 * (io/plugins/wine.h): the block a memfd, the control channel a pipe each way,
 * a block's wake a byte on a pipe each way (asked, done) where Linux has
 * futexes -- wine runs no futex of a Windows program's (a raw futex
 * syscall from one fails with STATUS_INVALID_PARAMETER). FDS names them
 * as the DAW's ("PID:BLOCK,IN,OUT,ASKED,DONE"), each opened as
 * Z:\proc\PID\fd\N: wine's server opens a program's files, so not
 * /proc/self. No editor; the controller's edits go out from a thread of
 * their own, woken by each (a request's replies and they under one
 * lock). The main thread is the plugin's UI thread as a Windows DAW's
 * is: a message loop, the requests posted to it by a thread reading the
 * pipe -- what a plugin posts to itself there runs (Kilohearts' load a
 * state's sample from such a message: without it a Convolver had none). */

#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__SSE__)
#include <xmmintrin.h>
#endif

#include "hostcore.h"
#include "hosting_win.h"
#include "io/plugins/vst3proto_kinds.h"
#include "module.h"

/* a request read, to the main thread: its kind in wParam, a REQ in
 * lParam (NULL: the channel's end) */
#define WM_REQUEST (WM_APP + 1)

typedef struct {
  uint32_t kind, len;
  void *data;
} REQ;

typedef struct {
  DAW_VST3_HOSTED core;     /* first */
  DWORD main;               /* the thread the requests go to */
  HANDLE in, out;           /* the control channel */
  HANDLE asked, done;       /* the blocks' wakes */
  CRITICAL_SECTION channel; /* a request answered, edits told: one at once */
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
  while (PeekMessageA(&msg, NULL, 0, WM_REQUEST - 1, PM_REMOVE) ||
         PeekMessageA(&msg, NULL, WM_REQUEST + 1, 0xffffffffu, PM_REMOVE)) {
    TranslateMessage(&msg);
    DispatchMessageA(&msg);
  }
}

/* the main thread's messages served for about ms */
static void idle(DAW_VST3_HOSTED *core, int ms) {
  (void)core;
  const DWORD t0 = GetTickCount();
  for (;;) {
    pump();
    const DWORD gone = GetTickCount() - t0;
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

static int io(HANDLE h, void *buf, size_t n, int out) {
  char *p = buf;
  while (n) {
    DWORD got = 0, ask = n > (1u << 30) ? (1u << 30) : (DWORD)n;
    if (!(out ? WriteFile(h, p, ask, &got, NULL)
              : ReadFile(h, p, ask, &got, NULL)) ||
        !got) {
      return 0;
    }
    p += got;
    n -= got;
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
  char *d = malloc((size_t)head[1] + 1);
  if (!d || (head[1] && !io(h->in, d, head[1], 0))) {
    free(d);
    return 0;
  }
  d[head[1]] = 0;
  *kind = head[0];
  *data = d;
  *len = head[1];
  return 1;
}

/* the pipe read, each request posted to the main thread, then its end */
static DWORD WINAPI reader_thread(void *arg) {
  HOST *h = arg;
  REQ *r;
  do {
    r = malloc(sizeof *r);
    if (r && !recv_pipe(h, &r->kind, &r->data, &r->len)) {
      free(r);
      r = NULL;
    }
  } while (PostThreadMessageA(h->main, WM_REQUEST, 0, (LPARAM)r) && r);
  return 0;
}

static DWORD WINAPI process_thread(void *arg) {
  HOST *h = arg;
  DAW_BRIDGE_SHM *s = h->core.shm;
#if defined(__SSE__)
  _mm_setcsr(_mm_getcsr() | 0x8040); /* FTZ, DAZ: as the engine's thread */
#endif
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
  uint32_t seen = atomic_load_explicit(&s->done, memory_order_relaxed);
  for (;;) {
    uint32_t r = atomic_load_explicit(&s->request, memory_order_acquire);
    if (atomic_load_explicit(&s->state, memory_order_acquire) ==
        DAW_BRIDGE_QUIT) {
      break;
    }
    if (r == seen) {
      char c;
      if (!io(h->asked, &c, 1, 0)) {
        break; /* the DAW's gone */
      }
      continue;
    }
    pthread_mutex_lock(&h->core.proc); /* a restart's: the block late */
    daw_vst3_core_process(&h->core);
    pthread_mutex_unlock(&h->core.proc);
    daw_vst3_core_settled(&h->core);
    seen = r;
    atomic_store_explicit(&s->done, r, memory_order_release);
    io(h->done, "", 1, 1);
  }
  return 0;
}

int daw_vst3_host_wine(const char *bundle, const char *cid, const char *fds) {
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
  HOST h;
  memset(&h, 0, sizeof h);
  int pid, n[5];
  if (sscanf(fds, "%d:%d,%d,%d,%d,%d", &pid, &n[0], &n[1], &n[2], &n[3],
             &n[4]) != 6) {
    fprintf(stderr, "ctui-daw-vst3.exe: not PID:N,N,N,N,N: %s\n", fds);
    return 1;
  }
  HANDLE mem = fd_handle(pid, n[0], GENERIC_READ | GENERIC_WRITE);
  h.in = fd_handle(pid, n[1], GENERIC_READ);
  h.out = fd_handle(pid, n[2], GENERIC_WRITE);
  h.asked = fd_handle(pid, n[3], GENERIC_READ);
  h.done = fd_handle(pid, n[4], GENERIC_WRITE);
  if (mem == INVALID_HANDLE_VALUE || h.in == INVALID_HANDLE_VALUE ||
      h.out == INVALID_HANDLE_VALUE || h.asked == INVALID_HANDLE_VALUE ||
      h.done == INVALID_HANDLE_VALUE) {
    fprintf(stderr, "ctui-daw-vst3.exe: the DAW's %s not there (%lu)\n", fds,
            GetLastError());
    return 1;
  }
  HANDLE map = CreateFileMappingA(mem, NULL, PAGE_READWRITE, 0, 0, NULL);
  h.core.shm = map ? MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0) : NULL;
  LARGE_INTEGER size;
  if (!h.core.shm || !GetFileSizeEx(mem, &size) ||
      (size_t)size.QuadPart < sizeof(DAW_BRIDGE_SHM) ||
      h.core.shm->magic != DAW_BRIDGE_MAGIC ||
      h.core.shm->version != DAW_BRIDGE_VERSION || !h.core.shm->max_block ||
      h.core.shm->max_block > 65536 ||
      daw_bridge_shm_size(h.core.shm->max_block) > (size_t)size.QuadPart) {
    fprintf(stderr,
            "ctui-daw-vst3.exe: the block not mapped or not ours "
            "(%lu)\n",
            GetLastError());
    return 1;
  }
  h.core.send = send_pipe;
  h.core.send_ctx = &h;
  h.core.idle = idle;
  pthread_mutex_init(&h.core.proc, NULL);
  InitializeCriticalSection(&h.channel);
  edited = CreateEventA(NULL, FALSE, FALSE, NULL);
  char err[256];
  DAW_VST3_MODULE m;
  Steinberg_TUID id;
  if (!daw_vst3_tuid_parse(cid, id)) {
    daw_vst3_core_fail(&h.core, "not a class id");
    return 1;
  }
  daw_vst3_tuid_com(id); /* the scan's text order into the plugin's */
  if (!daw_vst3_module_open(&m, bundle, err, sizeof err)) {
    daw_vst3_core_fail(&h.core, err);
    return 1;
  }
  if (!daw_vst3_instance_open(&h.core.in, m.factory, id,
                              daw_vst3_core_handler(wake_edits), err,
                              sizeof err)) {
    daw_vst3_core_fail(&h.core, err);
    daw_vst3_module_close(&m);
    return 1;
  }
  HANDLE thread = NULL;
  if (!daw_vst3_core_start(&h.core, err, sizeof err) ||
      !(thread = CreateThread(NULL, 0, process_thread, &h, 0, NULL))) {
    daw_vst3_core_fail(&h.core, err);
    daw_vst3_instance_close(&h.core.in);
    daw_vst3_module_close(&m);
    return 1;
  }
  atomic_store_explicit(&h.core.shm->state, DAW_BRIDGE_READY,
                        memory_order_release);
  if (edited) {
    CreateThread(NULL, 0, edits_thread, &h, 0, NULL);
    SetEvent(edited); /* what it reported loading */
  }
  MSG msg;
  h.main = GetCurrentThreadId();
  PeekMessageA(&msg, NULL, 0, 0, PM_NOREMOVE); /* its queue made */
  if (!CreateThread(NULL, 0, reader_thread, &h, 0, NULL)) {
    atomic_store_explicit(&h.core.shm->state, DAW_BRIDGE_QUIT,
                          memory_order_release);
  }
  while (atomic_load_explicit(&h.core.shm->state, memory_order_acquire) !=
             DAW_BRIDGE_QUIT &&
         GetMessageA(&msg, NULL, 0, 0) > 0) {
    if (msg.message != WM_REQUEST) {
      TranslateMessage(&msg);
      DispatchMessageA(&msg);
      continue;
    }
    REQ *r = (REQ *)msg.lParam;
    if (!r) {
      break;
    }
    EnterCriticalSection(&h.channel);
    daw_vst3_core_request(&h.core, r->kind, r->data, r->len);
    LeaveCriticalSection(&h.channel);
    free(r->data);
    free(r);
  }
  /* the channel closed or QUIT: the thread let go, the plugin shut down */
  atomic_store_explicit(&h.core.shm->state, DAW_BRIDGE_QUIT,
                        memory_order_release);
  atomic_fetch_add_explicit(&h.core.shm->request, 1, memory_order_release);
  WaitForSingleObject(thread, 2000); /* the DAW's QUIT wakes it */
  EnterCriticalSection(&h.channel);  /* the edits' thread kept out for good */
  daw_vst3_core_stop(&h.core);
  daw_vst3_module_close(&m);
  return 0;
}
