#define _POSIX_C_SOURCE 200809L
#include "io/kitty.h"

#include <stdio.h>
#include <string.h>

#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

static int hex(char c) {
  return c >= '0' && c <= '9'   ? c - '0'
         : c >= 'a' && c <= 'f' ? c - 'a' + 10
         : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                : -1;
}

int daw_kitty_palette_parse(const char *out, size_t n,
                            uint32_t pal[DAW_KITTY_COLOURS]) {
  uint32_t p[DAW_KITTY_COLOURS];
  size_t at = 0;
  for (int i = 0; i < DAW_KITTY_COLOURS; i++) {
    if (n - at < 8 || out[at] != '#' || out[at + 7] != '\n') {
      return 0;
    }
    uint32_t v = 0;
    for (int k = 1; k <= 6; k++) {
      const int d = hex(out[at + k]);
      if (d < 0) {
        return 0;
      }
      v = v << 4 | (uint32_t)d;
    }
    p[i] = v;
    at += 8;
  }
  if (at != n) {
    return 0;
  }
  memcpy(pal, p, sizeof p);
  return 1;
}

#ifdef _WIN32
int daw_kitty_palette(uint32_t pal[DAW_KITTY_COLOURS], char *why, size_t cap) {
  (void)pal;
  snprintf(why, cap, "no kitty on Windows");
  return 0;
}
#else
extern char **environ;

#define TIMEOUT_MS 5000
#define OUT_CAP 512 /* 18 lines of 8 */

static const char PALETTE_PY[] =
    "from kitty.cli import create_default_opts\n"
    "o = create_default_opts()\n"
    "for n in ['color%d' % i for i in range(16)] + ['foreground', "
    "'background']:\n"
    "    c = getattr(o, n)\n"
    "    print('#%02x%02x%02x' % (c.red, c.green, c.blue))\n";

static long long now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int daw_kitty_palette(uint32_t pal[DAW_KITTY_COLOURS], char *why, size_t cap) {
  int fd[2];
  if (pipe(fd) != 0) {
    snprintf(why, cap, "no pipe: %s", strerror(errno));
    return 0;
  }
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_adddup2(&fa, fd[1], 1);
  posix_spawn_file_actions_addclose(&fa, fd[0]);
  posix_spawn_file_actions_addclose(&fa, fd[1]);
  posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
  char *argv[] = {"kitty", "+runpy", (char *)PALETTE_PY, NULL};
  pid_t pid;
  const int rc = posix_spawnp(&pid, "kitty", &fa, NULL, argv, environ);
  posix_spawn_file_actions_destroy(&fa);
  close(fd[1]);
  if (rc != 0) {
    close(fd[0]);
    snprintf(why, cap, "can't run kitty: %s", strerror(rc));
    return 0;
  }
  char out[OUT_CAP];
  size_t n = 0;
  const long long until = now_ms() + TIMEOUT_MS;
  int done = 0;
  while (!done && n < sizeof out) {
    const long long left = until - now_ms();
    struct pollfd p = {fd[0], POLLIN, 0};
    if (left <= 0 || poll(&p, 1, (int)left) <= 0) {
      break;
    }
    const ssize_t got = read(fd[0], out + n, sizeof out - n);
    if (got > 0) {
      n += (size_t)got;
    } else if (got == 0 || errno != EINTR) {
      done = 1;
    }
  }
  close(fd[0]);
  int status = 0;
  if (!done) {
    kill(pid, SIGKILL);
  }
  while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
  if (!done) {
    snprintf(why, cap, "kitty didn't answer in %d s", TIMEOUT_MS / 1000);
    return 0;
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 ||
      !daw_kitty_palette_parse(out, n, pal)) {
    snprintf(why, cap, "kitty said something else (exit %d)",
             WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    return 0;
  }
  return 1;
}
#endif
