#define _GNU_SOURCE

/* vst3link.h on Linux: the block a memfd (the helper's fd 3), the control
 * channel a socket (its fd 4), the wakes futexes in the block, a pidfd
 * telling whether it's gone. A Windows plugin's helper under wine
 * (wine.h): pipes for the channel and the wakes. */

#include "vst3link.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "io/futex.h"
#include "vst3_bundle.h"
#include "vst3proto.h"
#include "wine.h"

extern char **environ;

struct DAW_VST3_LINK {
  DAW_BRIDGE_SHM *shm;
  size_t size;
  int mem;  /* the block's, until the helper's started */
  int wine; /* its helper runs under wine */
  pid_t pid;
  int pidfd;
  int sock; /* the control channel: written, and read unless rd says */
  /* a helper under wine (wine.h): the channel's way back, the blocks'
   * wakes (written, read), -1 else */
  int rd, wake_w, done_r;
  /* the helper's ends, ours too until it's up: wine's server opens them
   * as /proc/OUR PID/fd/N for it (wine.h) */
  int lent[5];
};

/* fds the helper gets placed out of the low numbers it'll have them at,
 * so a dup2 onto 3 or 4 is never a no-op that leaves close-on-exec */
static int high_fd(int fd) {
  if (fd < 0 || fd > 10) {
    return fd;
  }

  int h = fcntl(fd, F_DUPFD_CLOEXEC, 11);
  close(fd);
  return h;
}

static void close_fd(int *fd) {
  if (*fd >= 0) {
    close(*fd);
    *fd = -1;
  }
}

DAW_VST3_LINK *daw_vst3_link_new(const DAW_BRIDGE_PLUGIN *plugin, size_t size,
                                 char *err, size_t cap) {
  DAW_VST3_LINK *conn = calloc(1, sizeof *conn);
  if (!conn) {
    snprintf(err, cap, "out of memory");
    return NULL;
  }

  conn->size = size;
  conn->pid = -1;
  conn->pidfd = conn->sock = conn->rd = conn->wake_w = conn->done_r = -1;

  for (int k = 0; k < 5; k++) {
    conn->lent[k] = -1;
  }

  char so_path[4096];
  conn->wine = !daw_vst3_bundle_so(plugin->bundle, so_path, sizeof so_path) &&
               daw_wine_module(plugin->bundle, NULL, 0);
  conn->mem = high_fd(memfd_create("ctui-daw-vst3", MFD_CLOEXEC));
  conn->shm =
      conn->mem >= 0 && ftruncate(conn->mem, (off_t)size) == 0
          ? mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, conn->mem, 0)
          : MAP_FAILED;

  if (conn->shm == MAP_FAILED) {
    snprintf(err, cap, "no shared block: %s", strerror(errno));
    close_fd(&conn->mem);
    free(conn);

    return NULL;
  }

  return conn;
}

DAW_BRIDGE_SHM *daw_vst3_link_shm(const DAW_VST3_LINK *conn) {
  return conn->shm;
}

/* the helper's stdin nothing, its output the log's ($CTUI_DAW_VST3_LOG) or
 * dropped */
static void std_files(posix_spawn_file_actions_t *file_actions) {
  const char *log = getenv("CTUI_DAW_VST3_LOG");
  posix_spawn_file_actions_addopen(file_actions, STDIN_FILENO, "/dev/null",
                                   O_RDONLY, 0);
  posix_spawn_file_actions_addopen(file_actions, STDOUT_FILENO,
                                   log && *log ? log : "/dev/null",
                                   O_WRONLY | O_CREAT | O_APPEND, 0644);
  posix_spawn_file_actions_adddup2(file_actions, STDOUT_FILENO, STDERR_FILENO);
}

/* the helper, on the block (fd 3) and the socket (fd 4) */
static pid_t spawn(DAW_VST3_LINK *conn, const char *helper,
                   const DAW_BRIDGE_PLUGIN *plugin) {
  int sv[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0) {
    return -1;
  }

  sv[1] = high_fd(sv[1]);
  posix_spawn_file_actions_t file_actions;
  posix_spawn_file_actions_init(&file_actions);
  posix_spawn_file_actions_adddup2(&file_actions, conn->mem, 3);
  posix_spawn_file_actions_adddup2(&file_actions, sv[1], 4);
  std_files(&file_actions);
  char *argv[] = {(char *)helper, "host", (char *)plugin->bundle,
                  (char *)plugin->cid, NULL};
  pid_t pid;
  int rc = posix_spawn(&pid, helper, &file_actions, NULL, argv, environ);

  posix_spawn_file_actions_destroy(&file_actions);
  close_fd(&sv[1]);
  conn->sock = sv[0]; /* closed with the link if it didn't start */

  return rc == 0 ? pid : -1;
}

/* the helper under wine (wine.h): the block, the channel's in and out,
 * the wakes' asked and done, its ends lent (kept until it's up) and named
 * to it as our pid and their numbers; our ends into `conn` (sock, rd, wake_w,
 * done_r). -1 if it couldn't start */
static pid_t spawn_wine(DAW_VST3_LINK *conn, const DAW_BRIDGE_PLUGIN *plugin) {
  /* [0] the channel in, [1] out, [2] asked, [3] done; [k][0] read */
  int pipes[4][2] = {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}};
  int ok = (conn->lent[0] = fcntl(conn->mem, F_DUPFD_CLOEXEC, 11)) >= 0;

  for (int k = 0; k < 4; k++) {
    ok = ok && pipe2(pipes[k], O_CLOEXEC) == 0;
  }

  /* the helper's: in's and asked's read ends, out's and done's write */
  for (int k = 0; ok && k < 4; k++) {
    int *end = &pipes[k][k == 1 || k == 3];
    conn->lent[1 + k] = *end;
    *end = -1;
  }

  pid_t pid = -1;
  if (ok) {
    fcntl(pipes[2][1], F_SETFL, O_NONBLOCK); /* a wake never blocks the block */
    fcntl(pipes[3][0], F_SETFL, O_NONBLOCK);
    char fds[96];
    snprintf(fds, sizeof fds, "%d:%d,%d,%d,%d,%d", (int)getpid(), conn->lent[0],
             conn->lent[1], conn->lent[2], conn->lent[3], conn->lent[4]);
    posix_spawn_file_actions_t file_actions;
    posix_spawn_file_actions_init(&file_actions);
    std_files(&file_actions);
    pid =
        daw_wine_spawn("host", plugin->bundle, plugin->cid, fds, &file_actions);
    posix_spawn_file_actions_destroy(&file_actions);
  }

  if (pid < 0) {
    for (int k = 0; k < 4; k++) {
      close_fd(&pipes[k][0]);
      close_fd(&pipes[k][1]);
    }

    daw_vst3_link_up(conn);
    return -1;
  }

  conn->sock = pipes[0][1];
  conn->rd = pipes[1][0];
  conn->wake_w = pipes[2][1];
  conn->done_r = pipes[3][0];
  /* a write to a helper that's gone: EPIPE, not the end of the DAW */
  struct sigaction action;

  if (sigaction(SIGPIPE, NULL, &action) == 0 && action.sa_handler == SIG_DFL) {
    signal(SIGPIPE, SIG_IGN);
  }

  return pid;
}

int daw_vst3_link_start(DAW_VST3_LINK *conn, const char *helper,
                        const DAW_BRIDGE_PLUGIN *plugin, char *err,
                        size_t cap) {
  conn->pid =
      conn->wine ? spawn_wine(conn, plugin) : spawn(conn, helper, plugin);
  close_fd(&conn->mem);

  if (conn->pid < 0) {
    snprintf(err, cap, "couldn't run %.200s",
             conn->wine ? "ctui-daw-vst3.exe under wine (no $CTUI_DAW_WINE, no "
                          "helper or no wine)"
                        : helper);
    return 0;
  }

  conn->pidfd = (int)syscall(SYS_pidfd_open, conn->pid, 0);
  return 1;
}

void daw_vst3_link_up(DAW_VST3_LINK *conn) {
  for (int k = 0; k < 5; k++) {
    close_fd(&conn->lent[k]);
  }
}

void daw_vst3_link_quit(DAW_VST3_LINK *conn, unsigned ms) {
  close_fd(&conn->sock);
  close_fd(&conn->rd);
  close_fd(&conn->wake_w);
  close_fd(&conn->done_r);
  daw_vst3_link_up(conn);

  if (conn->pid > 0) {
    struct pollfd poll_fd = {conn->pidfd, POLLIN, 0};
    if (conn->pidfd < 0 || poll(&poll_fd, 1, (int)ms) <= 0) {
      kill(conn->pid, SIGKILL);
    }

    while (waitpid(conn->pid, NULL, 0) < 0 && errno == EINTR) {
    }

    conn->pid = -1;
  }
}

void daw_vst3_link_free(DAW_VST3_LINK *conn) {
  close_fd(&conn->pidfd);
  close_fd(&conn->mem);
  munmap(conn->shm, conn->size);
  free(conn);
}

int daw_vst3_link_pid(const DAW_VST3_LINK *conn) { return (int)conn->pid; }

int daw_vst3_link_gone(const DAW_VST3_LINK *conn) {
  struct pollfd poll_fd = {conn->pidfd, POLLIN, 0};
  return poll(&poll_fd, 1, 0) > 0;
}

void daw_vst3_link_kill(DAW_VST3_LINK *conn) { kill(conn->pid, SIGKILL); }

const char *daw_vst3_link_hint(const DAW_BRIDGE_PLUGIN *plugin) {
  /* NI's plugins die loading without an X display */
  char dir[64];
  return daw_wine_module(plugin->bundle, NULL, 0) &&
                 !daw_wine_display(dir, sizeof dir)
             ? " (wine had no X display: install Xvfb)"
             : "";
}

void daw_vst3_link_wake(DAW_VST3_LINK *conn) {
  if (conn->wake_w >= 0) {
    ssize_t sent = write(conn->wake_w, "", 1); /* full: already woken */
    (void)sent;
  }

  else {
    daw_futex_wake(&conn->shm->request);
  }
}

/* done's futex, or under wine its pipe's byte (every one that came read:
 * they're only wakes) */
void daw_vst3_link_nap(DAW_VST3_LINK *conn, uint32_t d, int64_t ns) {
  if (conn->done_r < 0) {
    const struct timespec now = {(time_t)(ns / 1000000000),
                                 (long)(ns % 1000000000)};
    daw_futex_wait(&conn->shm->done, d, &now);
    return;
  }

  struct pollfd poll_fd = {conn->done_r, POLLIN, 0};
  if (poll(&poll_fd, 1, (int)((ns + 999999) / 1000000)) > 0) {
    char buf[64];
    while (read(conn->done_r, buf, sizeof buf) > 0) {
    }
  }
}

void daw_vst3_link_nap_starting(DAW_VST3_LINK *conn, int64_t ns) {
  const struct timespec now = {(time_t)(ns / 1000000000),
                               (long)(ns % 1000000000)};
  daw_futex_wait(&conn->shm->state, DAW_BRIDGE_STARTING, &now);
}

int daw_vst3_link_send(DAW_VST3_LINK *conn, uint32_t kind, const void *ctx,
                       uint32_t len) {
  return daw_vst3_send(conn->sock, kind, ctx, len, NULL, 0);
}

int daw_vst3_link_recv(DAW_VST3_LINK *conn, uint32_t *kind, void **data,
                       uint32_t *len, int ms) {
  return daw_vst3_recv(conn->rd >= 0 ? conn->rd : conn->sock, kind, data, len,
                       ms);
}

int daw_vst3_link_open(const DAW_VST3_LINK *conn) { return conn->sock >= 0; }

void daw_vst3_link_hang_up(DAW_VST3_LINK *conn) { close_fd(&conn->sock); }

void daw_vst3_link_front(const DAW_VST3_LINK *conn) { (void)conn; }

/* --- a scan --------------------------------------------------------------- */

static int64_t now_ms(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* fd read to its end into *out (malloc'd, a NUL past it; NULL nothing
 * came): 0 when it was silent for timeout_ms */
static int read_all(int fd, unsigned timeout_ms, char **out) {
  size_t len = 0;
  size_t cap = 0;
  int64_t end = now_ms() + timeout_ms;

  *out = NULL;
  for (;;) {
    const int64_t left = end - now_ms();
    if (left <= 0) {
      return 0;
    }

    struct pollfd poll_fd = {fd, POLLIN, 0};
    const int ready = poll(&poll_fd, 1, (int)left);

    if (ready < 0 && errno == EINTR) {
      continue;
    }

    if (ready <= 0) {
      return ready != 0;
    }

    if (cap - len < 65537) {
      cap = cap ? cap * 2 : 1 << 17;
      char *buf = realloc(*out, cap);

      if (!buf) {
        return 1;
      }

      *out = buf;
      buf[len] = 0;
    }

    const ssize_t got = read(fd, *out + len, cap - len - 1);
    if (got < 0 && errno == EINTR) {
      continue;
    }

    if (got <= 0) {
      break;
    }

    len += (size_t)got;
    (*out)[len] = 0;
    end = now_ms() + timeout_ms;
  }

  if (!len) {
    free(*out);
    *out = NULL;
  }

  return 1;
}

char *daw_vst3_link_scan(const char *helper, const char *bundle,
                         unsigned timeout_ms, int *timed, char *why,
                         size_t cap) {
  int fd[2];
  *timed = 0;

  if (pipe2(fd, O_CLOEXEC) != 0) {
    snprintf(why, cap, "no pipe");
    return NULL;
  }

  posix_spawn_file_actions_t file_actions;
  posix_spawn_file_actions_init(&file_actions);
  posix_spawn_file_actions_adddup2(&file_actions, fd[1], STDOUT_FILENO);
  /* what plugins print is theirs: not ours to show */
  posix_spawn_file_actions_addopen(&file_actions, STDERR_FILENO, "/dev/null",
                                   O_WRONLY, 0);
  char *argv[] = {(char *)helper, "scan", (char *)bundle, NULL};
  char so_path[4096];
  char prefix[4096];
  pid_t pid;
  int rc;

  if (!daw_vst3_bundle_so(bundle, so_path, sizeof so_path) &&
      daw_wine_prefix(prefix, sizeof prefix) &&
      daw_wine_module(bundle, NULL, 0)) {
    pid = daw_wine_spawn("scan", bundle, NULL, NULL, &file_actions);
    rc = pid < 0 ? ENOENT : 0;
    helper = "wine's ctui-daw-vst3.exe";
  }

  else {
    rc = posix_spawn(&pid, helper, &file_actions, NULL, argv, environ);
  }

  posix_spawn_file_actions_destroy(&file_actions);
  close(fd[1]);

  if (rc != 0) {
    close(fd[0]);
    snprintf(why, cap, "couldn't run %s: %s", helper, strerror(rc));
    return NULL;
  }

  char *out;
  *timed = !read_all(fd[0], timeout_ms, &out);
  close(fd[0]);

  if (*timed) {
    kill(pid, SIGKILL);
  }

  int status = 0;
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }

  if (*timed) {
    snprintf(why, cap, "timed out (%u ms without a word)", timeout_ms);
  }

  else if (WIFSIGNALED(status)) {
    snprintf(why, cap, "crashed (%s)", strsignal(WTERMSIG(status)));
  }

  else if (!out) {
    snprintf(why, cap, "exited %d without a scan",
             WIFEXITED(status) ? WEXITSTATUS(status) : -1);
  }

  else {
    return out; /* a scan, or the helper's error scan (exit 2) */
  }

  free(out);
  return NULL;
}
