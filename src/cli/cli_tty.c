#define _GNU_SOURCE

#include "cli_tty.h"

#include <poll.h>
#include <sys/resource.h>
#include <termios.h>
#include <unistd.h>

static struct termios saved;
static int raw;

int daw_cli_tty_raw(void) {
  struct termios term;
  if (!isatty(0) || tcgetattr(0, &saved) != 0) {
    return 0;
  }

  term = saved;
  term.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
  term.c_cc[VMIN] = 0;
  term.c_cc[VTIME] = 0;
  raw = tcsetattr(0, TCSANOW, &term) == 0;

  return raw;
}

void daw_cli_tty_restore(void) {
  if (raw) {
    tcsetattr(0, TCSANOW, &saved);
    raw = 0;
  }
}

char daw_cli_tty_key(int ms) {
  struct pollfd poll_fd = {0, POLLIN, 0};
  char key = 0;

  if (!raw) {
    poll(NULL, 0, ms);
  }

  else if (poll(&poll_fd, 1, ms) > 0 && read(0, &key, 1) != 1) {
    key = 0;
  }

  return key;
}

int daw_cli_tty_err(void) { return isatty(2); }

double daw_cli_cpu_s(void) {
  struct rusage ru;
  getrusage(RUSAGE_SELF, &ru);
  return (double)ru.ru_utime.tv_sec + (double)ru.ru_stime.tv_sec +
         (double)(ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) / 1e6;
}
