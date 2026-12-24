/* The platform layer on POSIX (Linux): os.h and thread.h. */
#define _GNU_SOURCE /* gettid's syscall, realpath, utimensat, pread */
#include "os.h"
#include "thread.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/futex.h>
#include <poll.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/syscall.h>
#include <unistd.h>

int daw_os_mkdir(const char *path, unsigned mode) {
  return mkdir(path, (mode_t)mode);
}

int daw_os_lstat(const char *path, struct stat *st) { return lstat(path, st); }

int daw_os_is_link(const struct stat *st) { return S_ISLNK(st->st_mode); }

int daw_os_mtime(const char *path, struct timespec *out) {
  struct stat st;
  if (stat(path, &st) != 0) {
    return -1;
  }
  *out = st.st_mtim;
  return 0;
}

int daw_os_same_file(const char *a, const char *b) {
  struct stat sa, sb;
  return !stat(a, &sa) && !stat(b, &sb) && sa.st_dev == sb.st_dev &&
         sa.st_ino == sb.st_ino;
}

int daw_os_set_mtime(const char *path, int64_t sec) {
  const struct timespec ts[2] = {{(time_t)sec, 0}, {(time_t)sec, 0}};
  return utimensat(AT_FDCWD, path, ts, 0);
}

int daw_os_fsync(int fd) { return fsync(fd); }

int daw_os_fsync_path(const char *path) {
  const int fd = open(path, O_RDONLY | O_CLOEXEC);
  const int ok = fd >= 0 && !fsync(fd);
  const int e = errno;
  if (fd >= 0) {
    close(fd);
  }
  errno = e;
  return ok ? 0 : -1;
}

void daw_os_sync_dir(const char *dir) {
  const int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd >= 0) {
    fsync(fd);
    close(fd);
  }
}

int daw_os_rename(const char *from, const char *to) { return rename(from, to); }

long daw_os_pread(int fd, void *buf, size_t n, int64_t at) {
  return (long)pread(fd, buf, n, (off_t)at);
}

DAW_OS_DIR *daw_os_opendir(const char *path) {
  return (DAW_OS_DIR *)opendir(path);
}

const DAW_OS_DIRENT *daw_os_readdir(DAW_OS_DIR *d) { return readdir((DIR *)d); }

void daw_os_closedir(DAW_OS_DIR *d) { closedir((DIR *)d); }

char *daw_os_realpath(const char *path) { return realpath(path, NULL); }

int daw_os_is_absolute(const char *path) { return path[0] == '/'; }

int daw_os_exe_path(char *out, size_t cap) {
  if (cap < 2) {
    return 0;
  }
  const ssize_t n = readlink("/proc/self/exe", out, cap - 1);
  if (n <= 0 || (size_t)n >= cap - 1) {
    return 0;
  }
  out[n] = '\0';
  return 1;
}

int daw_os_folder(DAW_OS_FOLDER which, char *out, size_t cap) {
  static const char *const var[] = {"XDG_CONFIG_HOME", "XDG_DATA_HOME",
                                    "XDG_CACHE_HOME", "XDG_STATE_HOME"};
  static const char *const under[] = {".config", ".local/share", ".cache",
                                      ".local/state"};
  /* the XDG spec's: a relative value is ignored */
  const char *x = getenv(var[which]);
  int n;
  if (x && x[0] == '/') {
    n = snprintf(out, cap, "%s", x);
  } else {
    const char *home = daw_os_home();
    if (!home) {
      return 0;
    }
    n = snprintf(out, cap, "%s/%s", home, under[which]);
  }
  return n > 0 && (size_t)n < cap;
}

const char *daw_os_home(void) {
  const char *home = getenv("HOME");
  return home && *home ? home : NULL;
}

struct DAW_OS_WAKE {
  int fd;
};

DAW_OS_WAKE *daw_os_wake_new(void) {
  DAW_OS_WAKE *w = malloc(sizeof *w);
  if (w && (w->fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) < 0) {
    free(w);
    return NULL;
  }
  return w;
}

void daw_os_wake_free(DAW_OS_WAKE *w) {
  if (w) {
    close(w->fd);
    free(w);
  }
}

void daw_os_wake_signal(DAW_OS_WAKE *w) {
  const uint64_t one = 1;
  (void)!write(w->fd, &one, sizeof one);
}

void daw_os_wake_drain(DAW_OS_WAKE *w) {
  uint64_t n;
  (void)!read(w->fd, &n, sizeof n);
}

int daw_os_wake_wait(DAW_OS_WAKE *w, int ms) {
  struct pollfd p = {w->fd, POLLIN, 0};
  return poll(&p, 1, ms) == 1;
}

intptr_t daw_os_wake_waitable(const DAW_OS_WAKE *w) { return w->fd; }

int daw_os_has_library(const char *name) {
  (void)name;
  return 1;
}

void *daw_os_aligned_alloc(size_t align, size_t size) {
  return aligned_alloc(align, (size + align - 1) & ~(align - 1));
}

void daw_os_aligned_free(void *p) { free(p); }

/* cpu i's core's first sibling (thread_siblings_list: "0,8", "0-1"),
 * -1 when it can't be read (offline, no sysfs) */
static long first_sibling(long i) {
  char path[96];
  snprintf(path, sizeof path,
           "/sys/devices/system/cpu/cpu%ld/topology/thread_siblings_list", i);
  FILE *f = fopen(path, "r");
  if (!f) {
    return -1;
  }
  long first = -1;
  if (fscanf(f, "%ld", &first) != 1) {
    first = -1;
  }
  fclose(f);
  return first;
}

unsigned daw_os_cores(void) {
  const long conf = sysconf(_SC_NPROCESSORS_CONF);
  unsigned cores = 0;
  for (long i = 0; i < conf; i++) {
    cores += first_sibling(i) == i;
  }
  return cores ? cores : daw_os_cpus();
}

unsigned daw_os_cpus(void) {
  const long online = sysconf(_SC_NPROCESSORS_ONLN);
  return online > 0 ? (unsigned)online : 1;
}

void daw_os_futex_wait(_Atomic uint32_t *w, uint32_t old) {
  syscall(SYS_futex, (uint32_t *)w, FUTEX_WAIT_PRIVATE, old, NULL, NULL, 0);
}

void daw_os_futex_wake_all(_Atomic uint32_t *w) {
  syscall(SYS_futex, (uint32_t *)w, FUTEX_WAKE_PRIVATE, INT_MAX, NULL, NULL, 0);
}

int daw_os_tid(void) { return (int)syscall(SYS_gettid); }

void daw_os_sleep_until(int64_t due) {
  const struct timespec ts = {(time_t)(due / 1000000000),
                              (long)(due % 1000000000)};
  while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {
  }
}

int daw_os_thread_realtime(int tid) {
  /* the system call: musl's sched_getscheduler is a stub */
  const long policy = syscall(SYS_sched_getscheduler, tid);
  return policy >= 0 && ((policy & ~SCHED_RESET_ON_FORK) == SCHED_FIFO ||
                         (policy & ~SCHED_RESET_ON_FORK) == SCHED_RR);
}
