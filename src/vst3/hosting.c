#define _GNU_SOURCE

#include "hosting.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#if defined(__SSE__)
#include <xmmintrin.h>
#endif

#include "editor.h"
#include "hostcore.h"
#include "io/futex.h"
#include "io/plugins/vst3proto.h"
#include "module.h"
#include "runloop.h"

#define EDIT_TICK_MS 30 /* the controller told what changed, an editor open */

typedef struct {
  DAW_VST3_HOSTED core; /* first */
  int fd;               /* the control socket */
  DAW_VST3_EDITOR *editor;
} HOST;

/* the controller's edits wake the main loop through a pipe */
static int edit_wake[2] = {-1, -1};

static void wake_edits(void) {
  if (edit_wake[1] >= 0) {
    ssize_t sent = write(edit_wake[1], "", 1); /* full: already woken */
    (void)sent;
  }
}

static void flush(HOST *h) {
  char buf[256];
  while (read(edit_wake[0], buf, sizeof buf) > 0) {
  }

  daw_vst3_core_flush(&h->core);
}

static int send_fd(void *ctx, uint32_t kind, const void *a, uint32_t alen,
                   const void *b, uint32_t blen) {
  return daw_vst3_send(((HOST *)ctx)->fd, kind, a, alen, b, blen);
}

static void fail(HOST *h, const char *why) {
  daw_vst3_core_fail(&h->core, why);
  daw_futex_wake(&h->core.shm->state);
}

static void *process_thread(void *arg) {
  HOST *h = arg;
  DAW_BRIDGE_SHM *shm = h->core.shm;
#if defined(__SSE__)
  _mm_setcsr(_mm_getcsr() | 0x8040); /* FTZ, DAZ: as the engine's thread */
#endif
  struct sched_param sp = {.sched_priority = 70};
  pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp); /* or not */
  uint32_t seen = atomic_load_explicit(&shm->done, memory_order_relaxed);

  for (;;) {
    uint32_t row = atomic_load_explicit(&shm->request, memory_order_acquire);
    if (atomic_load_explicit(&shm->state, memory_order_acquire) ==
        DAW_BRIDGE_QUIT) {
      break;
    }

    if (row == seen) {
      daw_futex_wait(&shm->request, seen, NULL);
      continue;
    }

    pthread_mutex_lock(&h->core.proc); /* a restart's: the block late */
    daw_vst3_core_process(&h->core);
    pthread_mutex_unlock(&h->core.proc);
    daw_vst3_core_settled(&h->core);
    seen = row;
    atomic_store_explicit(&shm->done, row, memory_order_release);
    daw_futex_wake(&shm->done);
  }

  return NULL;
}

/* the run loop served for ms: the timers and fds that come due */
static void idle(DAW_VST3_HOSTED *core, int ms) {
  (void)core;
  struct timespec t0;
  struct timespec now;

  clock_gettime(CLOCK_MONOTONIC, &t0);
  for (;;) {
    clock_gettime(CLOCK_MONOTONIC, &now);
    const int left = ms - (int)((now.tv_sec - t0.tv_sec) * 1000 +
                                (now.tv_nsec - t0.tv_nsec) / 1000000);

    if (left <= 0) {
      return;
    }

    struct pollfd poll_fds[64];
    int timeout = left;
    const int count = daw_vst3_loop_poll(poll_fds, 64, &timeout);

    if (poll(poll_fds, (nfds_t)count, timeout) < 0 && errno != EINTR) {
      return;
    }

    daw_vst3_loop_dispatch(poll_fds, count);
  }
}

/* --- the control channel ------------------------------------------------- */

/* the editor shown (u32 1, the title) or closed (u32 0) */
static void editor(DAW_VST3_HOSTED *core, const uint8_t *data, uint32_t len) {
  HOST *h = (HOST *)core;
  uint32_t open = 0;
  char err[256] = "";

  if (len >= 4) {
    memcpy(&open, data, 4);
  }

  if (open && !h->editor) {
    daw_vst3_core_sync(core); /* it opens on the values the DAW set */
    h->editor = daw_vst3_editor_open(
        core->in.ctl, len > 4 ? (const char *)data + 4 : "ctui-daw", err,
        sizeof err);
  }

  else if (open) {
    daw_vst3_editor_raise(h->editor); /* the DAW lost track of it */
  }

  else if (h->editor) {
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

  daw_vst3_send(h->fd, DAW_VST3_REPLY, r, sizeof r, err, (uint32_t)strlen(err));
}

/* the main loop: the DAW's requests, the plugin's fds and timers (its
 * run loop's, an editor open or not), with an editor open its window and
 * the controller kept up every tick -- until QUIT or the socket closes */
static void serve(HOST *h) {
  struct pollfd poll_fds[3 + 64];
  while (atomic_load_explicit(&h->core.shm->state, memory_order_acquire) !=
         DAW_BRIDGE_QUIT) {
    int count = 2;
    int timeout = -1;

    poll_fds[0] = (struct pollfd){h->fd, POLLIN, 0};
    poll_fds[1] = (struct pollfd){edit_wake[0], POLLIN, 0};

    if (h->editor) {
      timeout = EDIT_TICK_MS;
      poll_fds[count++] =
          (struct pollfd){daw_vst3_editor_fd(h->editor), POLLIN, 0};
    }

    const int loop = count;
    count += daw_vst3_loop_poll(
        poll_fds + count, (int)(sizeof poll_fds / sizeof poll_fds[0]) - count,
        &timeout);

    if (poll(poll_fds, (nfds_t)count, timeout) < 0 && errno != EINTR) {
      break;
    }

    flush(h);
    if (h->editor) {
      daw_vst3_core_sync(&h->core);
      if (!daw_vst3_editor_dispatch(h->editor)) {
        daw_vst3_editor_close(h->editor);
        h->editor = NULL;
        daw_vst3_send(h->fd, DAW_VST3_EV_CLOSED, NULL, 0, NULL, 0);
      }
    }

    daw_vst3_loop_dispatch(poll_fds + loop, count - loop);
    flush(h); /* what its timers and fds reported */

    if (poll_fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
      uint32_t kind;
      uint32_t len;
      void *data;

      if (daw_vst3_recv(h->fd, &kind, &data, &len, -1) <= 0) {
        break;
      }

      daw_vst3_core_request(&h->core, kind, data, len);
      free(data);
    }
  }

  daw_vst3_editor_close(h->editor);
  h->editor = NULL;
}

int daw_vst3_host_main(const char *bundle, const char *cid, int shm_fd,
                       int ctl_fd) {
  /* the DAW gone, this goes too; a plugin crashing ends it at once, no
   * core dumped (the DAW tells a crash from a hang by the process gone). 1,
   * not 0: a piped core_pattern (systemd-coredump) ignores 0 and holds the
   * dying process while it collects; 1 is what makes the kernel leave it */
  prctl(PR_SET_PDEATHSIG, SIGKILL); /* per parent thread: bridge_open's must
                                     * outlive this (main, the loader) */
  struct rlimit core = {1, 1};

  setrlimit(RLIMIT_CORE, &core);
  signal(SIGPIPE, SIG_IGN);
  struct stat file_info;

  if (fstat(shm_fd, &file_info) != 0 ||
      (size_t)file_info.st_size < sizeof(DAW_BRIDGE_SHM)) {
    return 1;
  }

  HOST h;
  memset(&h, 0, sizeof h);
  h.fd = ctl_fd;
  h.core.send = send_fd;
  h.core.send_ctx = &h;
  h.core.editor = editor;
  h.core.idle = idle;
  /* the process thread (SCHED_FIFO) waits on it behind the main one */
  pthread_mutexattr_t ma;
  pthread_mutexattr_init(&ma);
  pthread_mutexattr_setprotocol(&ma, PTHREAD_PRIO_INHERIT);
  pthread_mutex_init(&h.core.proc, &ma);
  pthread_mutexattr_destroy(&ma);
  h.core.shm = mmap(NULL, (size_t)file_info.st_size, PROT_READ | PROT_WRITE,
                    MAP_SHARED, shm_fd, 0);

  if (h.core.shm == MAP_FAILED) {
    return 1;
  }

  if (h.core.shm->magic != DAW_BRIDGE_MAGIC ||
      h.core.shm->version != DAW_BRIDGE_VERSION || !h.core.shm->max_block ||
      h.core.shm->max_block > 65536 ||
      daw_bridge_shm_size(h.core.shm->max_block) > (size_t)file_info.st_size) {
    return 1;
  }

  char err[256];
  DAW_VST3_MODULE module;
  Steinberg_TUID id;

  if (!daw_vst3_tuid_parse(cid, id)) {
    fail(&h, "not a class id");
    return 1;
  }

  if (!daw_vst3_module_open(&module, bundle, err, sizeof err)) {
    fail(&h, err);
    return 1;
  }

  if (!daw_vst3_instance_open(&h.core.in, module.factory, id,
                              daw_vst3_core_handler(wake_edits), err,
                              sizeof err)) {
    fail(&h, err);
    daw_vst3_module_close(&module);
    return 1;
  }

  pthread_t thread;
  if (pipe2(edit_wake, O_CLOEXEC | O_NONBLOCK) != 0) {
    snprintf(err, sizeof err, "no pipe");
  }

  if (edit_wake[0] < 0 || !daw_vst3_core_start(&h.core, err, sizeof err) ||
      pthread_create(&thread, NULL, process_thread, &h) != 0) {
    fail(&h, err);
    daw_vst3_instance_close(&h.core.in);
    daw_vst3_module_close(&module);

    return 1;
  }

  atomic_store_explicit(&h.core.shm->state, DAW_BRIDGE_READY,
                        memory_order_release);
  daw_futex_wake(&h.core.shm->state);
  serve(&h);
  /* the socket closed or QUIT: the thread let go, the plugin shut down */
  atomic_store_explicit(&h.core.shm->state, DAW_BRIDGE_QUIT,
                        memory_order_release);
  atomic_fetch_add_explicit(&h.core.shm->request, 1, memory_order_release);
  daw_futex_wake(&h.core.shm->request);
  pthread_join(thread, NULL);
  daw_vst3_core_stop(&h.core);
  daw_vst3_module_close(&module);

  return 0;
}
