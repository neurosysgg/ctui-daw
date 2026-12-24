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

DAW_VST3_LINK *daw_vst3_link_new(const DAW_BRIDGE_PLUGIN *pl, size_t size,
                                 char *err, size_t cap) {
  DAW_VST3_LINK *l = calloc(1, sizeof *l);
  if (!l) {
    snprintf(err, cap, "out of memory");
    return NULL;
  }
  l->size = size;
  l->pid = -1;
  l->pidfd = l->sock = l->rd = l->wake_w = l->done_r = -1;
  for (int k = 0; k < 5; k++) {
    l->lent[k] = -1;
  }
  char so[4096];
  l->wine = !daw_vst3_bundle_so(pl->bundle, so, sizeof so) &&
            daw_wine_module(pl->bundle, NULL, 0);
  l->mem = high_fd(memfd_create("ctui-daw-vst3", MFD_CLOEXEC));
  l->shm = l->mem >= 0 && ftruncate(l->mem, (off_t)size) == 0
               ? mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, l->mem, 0)
               : MAP_FAILED;
  if (l->shm == MAP_FAILED) {
    snprintf(err, cap, "no shared block: %s", strerror(errno));
    close_fd(&l->mem);
    free(l);
    return NULL;
  }
  return l;
}

DAW_BRIDGE_SHM *daw_vst3_link_shm(const DAW_VST3_LINK *l) { return l->shm; }

/* the helper's stdin nothing, its output the log's ($CTUI_DAW_VST3_LOG) or
 * dropped */
static void std_files(posix_spawn_file_actions_t *fa) {
  const char *log = getenv("CTUI_DAW_VST3_LOG");
  posix_spawn_file_actions_addopen(fa, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(fa, STDOUT_FILENO,
                                   log && *log ? log : "/dev/null",
                                   O_WRONLY | O_CREAT | O_APPEND, 0644);
  posix_spawn_file_actions_adddup2(fa, STDOUT_FILENO, STDERR_FILENO);
}

/* the helper, on the block (fd 3) and the socket (fd 4) */
static pid_t spawn(DAW_VST3_LINK *l, const char *helper,
                   const DAW_BRIDGE_PLUGIN *pl) {
  int sv[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) != 0) {
    return -1;
  }
  sv[1] = high_fd(sv[1]);
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_adddup2(&fa, l->mem, 3);
  posix_spawn_file_actions_adddup2(&fa, sv[1], 4);
  std_files(&fa);
  char *argv[] = {(char *)helper, "host", (char *)pl->bundle, (char *)pl->cid,
                  NULL};
  pid_t pid;
  int rc = posix_spawn(&pid, helper, &fa, NULL, argv, environ);
  posix_spawn_file_actions_destroy(&fa);
  close_fd(&sv[1]);
  l->sock = sv[0]; /* closed with the link if it didn't start */
  return rc == 0 ? pid : -1;
}

/* the helper under wine (wine.h): the block, the channel's in and out,
 * the wakes' asked and done, its ends lent (kept until it's up) and named
 * to it as our pid and their numbers; our ends into l (sock, rd, wake_w,
 * done_r). -1 if it couldn't start */
static pid_t spawn_wine(DAW_VST3_LINK *l, const DAW_BRIDGE_PLUGIN *pl) {
  /* [0] the channel in, [1] out, [2] asked, [3] done; [k][0] read */
  int p[4][2] = {{-1, -1}, {-1, -1}, {-1, -1}, {-1, -1}};
  int ok = (l->lent[0] = fcntl(l->mem, F_DUPFD_CLOEXEC, 11)) >= 0;
  for (int k = 0; k < 4; k++) {
    ok = ok && pipe2(p[k], O_CLOEXEC) == 0;
  }
  /* the helper's: in's and asked's read ends, out's and done's write */
  for (int k = 0; ok && k < 4; k++) {
    int *end = &p[k][k == 1 || k == 3];
    l->lent[1 + k] = *end;
    *end = -1;
  }
  pid_t pid = -1;
  if (ok) {
    fcntl(p[2][1], F_SETFL, O_NONBLOCK); /* a wake never blocks the block */
    fcntl(p[3][0], F_SETFL, O_NONBLOCK);
    char fds[96];
    snprintf(fds, sizeof fds, "%d:%d,%d,%d,%d,%d", (int)getpid(), l->lent[0],
             l->lent[1], l->lent[2], l->lent[3], l->lent[4]);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    std_files(&fa);
    pid = daw_wine_spawn("host", pl->bundle, pl->cid, fds, &fa);
    posix_spawn_file_actions_destroy(&fa);
  }
  if (pid < 0) {
    for (int k = 0; k < 4; k++) {
      close_fd(&p[k][0]);
      close_fd(&p[k][1]);
    }
    daw_vst3_link_up(l);
    return -1;
  }
  l->sock = p[0][1];
  l->rd = p[1][0];
  l->wake_w = p[2][1];
  l->done_r = p[3][0];
  /* a write to a helper that's gone: EPIPE, not the end of the DAW */
  struct sigaction sa;
  if (sigaction(SIGPIPE, NULL, &sa) == 0 && sa.sa_handler == SIG_DFL) {
    signal(SIGPIPE, SIG_IGN);
  }
  return pid;
}

int daw_vst3_link_start(DAW_VST3_LINK *l, const char *helper,
                        const DAW_BRIDGE_PLUGIN *pl, char *err, size_t cap) {
  l->pid = l->wine ? spawn_wine(l, pl) : spawn(l, helper, pl);
  close_fd(&l->mem);
  if (l->pid < 0) {
    snprintf(err, cap, "couldn't run %.200s",
             l->wine ? "ctui-daw-vst3.exe under wine (no $CTUI_DAW_WINE, no "
                       "helper or no wine)"
                     : helper);
    return 0;
  }
  l->pidfd = (int)syscall(SYS_pidfd_open, l->pid, 0);
  return 1;
}

void daw_vst3_link_up(DAW_VST3_LINK *l) {
  for (int k = 0; k < 5; k++) {
    close_fd(&l->lent[k]);
  }
}

void daw_vst3_link_quit(DAW_VST3_LINK *l, unsigned ms) {
  close_fd(&l->sock);
  close_fd(&l->rd);
  close_fd(&l->wake_w);
  close_fd(&l->done_r);
  daw_vst3_link_up(l);
  if (l->pid > 0) {
    struct pollfd p = {l->pidfd, POLLIN, 0};
    if (l->pidfd < 0 || poll(&p, 1, (int)ms) <= 0) {
      kill(l->pid, SIGKILL);
    }
    while (waitpid(l->pid, NULL, 0) < 0 && errno == EINTR) {
    }
    l->pid = -1;
  }
}

void daw_vst3_link_free(DAW_VST3_LINK *l) {
  close_fd(&l->pidfd);
  close_fd(&l->mem);
  munmap(l->shm, l->size);
  free(l);
}

int daw_vst3_link_pid(const DAW_VST3_LINK *l) { return (int)l->pid; }

int daw_vst3_link_gone(const DAW_VST3_LINK *l) {
  struct pollfd p = {l->pidfd, POLLIN, 0};
  return poll(&p, 1, 0) > 0;
}

void daw_vst3_link_kill(DAW_VST3_LINK *l) { kill(l->pid, SIGKILL); }

const char *daw_vst3_link_hint(const DAW_BRIDGE_PLUGIN *pl) {
  /* NI's plugins die loading without an X display */
  char d[64];
  return daw_wine_module(pl->bundle, NULL, 0) && !daw_wine_display(d, sizeof d)
             ? " (wine had no X display: install Xvfb)"
             : "";
}

void daw_vst3_link_wake(DAW_VST3_LINK *l) {
  if (l->wake_w >= 0) {
    ssize_t r = write(l->wake_w, "", 1); /* full: already woken */
    (void)r;
  } else {
    daw_futex_wake(&l->shm->request);
  }
}

/* done's futex, or under wine its pipe's byte (every one that came read:
 * they're only wakes) */
void daw_vst3_link_nap(DAW_VST3_LINK *l, uint32_t d, int64_t ns) {
  if (l->done_r < 0) {
    const struct timespec ts = {(time_t)(ns / 1000000000),
                                (long)(ns % 1000000000)};
    daw_futex_wait(&l->shm->done, d, &ts);
    return;
  }
  struct pollfd p = {l->done_r, POLLIN, 0};
  if (poll(&p, 1, (int)((ns + 999999) / 1000000)) > 0) {
    char buf[64];
    while (read(l->done_r, buf, sizeof buf) > 0) {
    }
  }
}

void daw_vst3_link_nap_starting(DAW_VST3_LINK *l, int64_t ns) {
  const struct timespec ts = {(time_t)(ns / 1000000000),
                              (long)(ns % 1000000000)};
  daw_futex_wait(&l->shm->state, DAW_BRIDGE_STARTING, &ts);
}

int daw_vst3_link_send(DAW_VST3_LINK *l, uint32_t kind, const void *d,
                       uint32_t len) {
  return daw_vst3_send(l->sock, kind, d, len, NULL, 0);
}

int daw_vst3_link_recv(DAW_VST3_LINK *l, uint32_t *kind, void **data,
                       uint32_t *len, int ms) {
  return daw_vst3_recv(l->rd >= 0 ? l->rd : l->sock, kind, data, len, ms);
}

int daw_vst3_link_open(const DAW_VST3_LINK *l) { return l->sock >= 0; }

void daw_vst3_link_hang_up(DAW_VST3_LINK *l) { close_fd(&l->sock); }

void daw_vst3_link_front(const DAW_VST3_LINK *l) { (void)l; }

/* --- a scan --------------------------------------------------------------- */

static int64_t now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* fd read to its end into *out (malloc'd, a NUL past it; NULL nothing
 * came): 0 when it was silent for timeout_ms */
static int read_all(int fd, unsigned timeout_ms, char **out) {
  size_t len = 0, cap = 0;
  int64_t end = now_ms() + timeout_ms;
  *out = NULL;
  for (;;) {
    const int64_t left = end - now_ms();
    if (left <= 0) {
      return 0;
    }
    struct pollfd p = {fd, POLLIN, 0};
    const int r = poll(&p, 1, (int)left);
    if (r < 0 && errno == EINTR) {
      continue;
    }
    if (r <= 0) {
      return r != 0;
    }
    if (cap - len < 65537) {
      cap = cap ? cap * 2 : 1 << 17;
      char *b = realloc(*out, cap);
      if (!b) {
        return 1;
      }
      *out = b;
      b[len] = 0;
    }
    const ssize_t n = read(fd, *out + len, cap - len - 1);
    if (n < 0 && errno == EINTR) {
      continue;
    }
    if (n <= 0) {
      break;
    }
    len += (size_t)n;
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
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_adddup2(&fa, fd[1], STDOUT_FILENO);
  /* what plugins print is theirs: not ours to show */
  posix_spawn_file_actions_addopen(&fa, STDERR_FILENO, "/dev/null", O_WRONLY,
                                   0);
  char *argv[] = {(char *)helper, "scan", (char *)bundle, NULL};
  char so[4096], prefix[4096];
  pid_t pid;
  int rc;
  if (!daw_vst3_bundle_so(bundle, so, sizeof so) &&
      daw_wine_prefix(prefix, sizeof prefix) &&
      daw_wine_module(bundle, NULL, 0)) {
    pid = daw_wine_spawn("scan", bundle, NULL, NULL, &fa);
    rc = pid < 0 ? ENOENT : 0;
    helper = "wine's ctui-daw-vst3.exe";
  } else {
    rc = posix_spawn(&pid, helper, &fa, NULL, argv, environ);
  }
  posix_spawn_file_actions_destroy(&fa);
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
  } else if (WIFSIGNALED(status)) {
    snprintf(why, cap, "crashed (%s)", strsignal(WTERMSIG(status)));
  } else if (!out) {
    snprintf(why, cap, "exited %d without a scan",
             WIFEXITED(status) ? WEXITSTATUS(status) : -1);
  } else {
    return out; /* a scan, or the helper's error scan (exit 2) */
  }
  free(out);
  return NULL;
}
