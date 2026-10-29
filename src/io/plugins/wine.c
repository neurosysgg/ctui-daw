#define _GNU_SOURCE

#include "wine.h"

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

int daw_wine_prefix(char *out, size_t cap) {
  const char *p = getenv("CTUI_DAW_WINE");
  if (p) {
    return *p == '/' && snprintf(out, cap, "%s", p) < (int)cap;
  }
  /* unset: ctui-daw's own, when it's there */
  const char *xdg = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
  char dir[4096], c[4200];
  if (xdg && *xdg == '/') {
    snprintf(dir, sizeof dir, "%s/ctui-daw/winhost", xdg);
  } else if (home && *home == '/') {
    snprintf(dir, sizeof dir, "%s/.cache/ctui-daw/winhost", home);
  } else {
    return 0;
  }
  snprintf(c, sizeof c, "%s/drive_c", dir);
  struct stat st;
  return stat(c, &st) == 0 && S_ISDIR(st.st_mode) &&
         snprintf(out, cap, "%s", dir) < (int)cap;
}

/* --- the helpers' X display: an Xvfb of ours ---------------------------- */

static pthread_once_t xvfb_once = PTHREAD_ONCE_INIT;
static pid_t xvfb_pid;
static char xvfb_display[32];

static void xvfb_stop(void) {
  if (xvfb_pid > 0) {
    kill(xvfb_pid, SIGTERM);
    waitpid(xvfb_pid, NULL, 0);
    xvfb_pid = 0;
  }
}

/* an Xvfb started, waited for until it's up (the helpers asking at once
 * all wait: pthread_once); it failing isn't tried again */
static void xvfb_start(void) {
  int fd[2];
  if (pipe2(fd, O_CLOEXEC) != 0) {
    return;
  }
  posix_spawn_file_actions_t fa;
  posix_spawn_file_actions_init(&fa);
  posix_spawn_file_actions_adddup2(&fa, fd[1], 3);
  posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
  char *argv[] = {"Xvfb",    "-displayfd", "3",           "-nolisten", "tcp",
                  "-screen", "0",          "1280x800x24", NULL};
  pid_t pid;
  const int rc = posix_spawnp(&pid, "Xvfb", &fa, NULL, argv, environ);
  posix_spawn_file_actions_destroy(&fa);
  close(fd[1]);
  char num[16] = "";
  ssize_t n = 0;
  if (rc == 0) {
    /* it writes its display's number once it's up (EOF: it died) */
    n = read(fd[0], num, sizeof num - 1);
  }
  close(fd[0]);
  if (rc == 0 && n > 0) {
    num[n] = '\0';
    num[strcspn(num, "\n")] = '\0';
    snprintf(xvfb_display, sizeof xvfb_display, ":%s", num);
    xvfb_pid = pid;
    atexit(xvfb_stop);
  } else if (rc == 0) {
    waitpid(pid, NULL, 0);
  }
}

/* the Xvfb's display (":N") into out; 0 none -- not installed, or it
 * didn't come up */
static int xvfb(char *out, size_t cap) {
  pthread_once(&xvfb_once, xvfb_start);
  return xvfb_pid > 0 && snprintf(out, cap, "%s", xvfb_display) < (int)cap;
}

int daw_wine_display(char *out, size_t cap) {
  const char *d = getenv("CTUI_DAW_WINE_DISPLAY");
  if (d && *d) {
    return snprintf(out, cap, "%s", d) < (int)cap;
  }
  return xvfb(out, cap);
}

int daw_wine_vst3_dir(char *out, size_t cap) {
  char p[4096];
  return daw_wine_prefix(p, sizeof p) &&
         snprintf(out, cap, "%s/drive_c/Program Files/Common Files/VST3", p) <
             (int)cap;
}

static int is_pe(const char *path) {
  FILE *f = fopen(path, "rb");
  char m[2] = {0, 0};
  int ok = f && fread(m, 1, 2, f) == 2 && m[0] == 'M' && m[1] == 'Z';
  if (f) {
    fclose(f);
  }
  return ok;
}

int daw_wine_module(const char *bundle, char *out, size_t cap) {
  char dll[4096];
  struct stat st;
  if (stat(bundle, &st) != 0) {
    return 0;
  }
  if (S_ISDIR(st.st_mode)) {
    size_t n = strlen(bundle);
    while (n > 1 && bundle[n - 1] == '/') {
      n--;
    }
    size_t b = n;
    while (b && bundle[b - 1] != '/') {
      b--;
    }
    if (snprintf(dll, sizeof dll, "%.*s/Contents/x86_64-win/%.*s", (int)n,
                 bundle, (int)(n - b), bundle + b) >= (int)sizeof dll ||
        stat(dll, &st) != 0 || !S_ISREG(st.st_mode)) {
      return 0;
    }
  } else if (snprintf(dll, sizeof dll, "%s", bundle) >= (int)sizeof dll ||
             !is_pe(dll)) {
    return 0;
  }
  return !out || snprintf(out, cap, "%s", dll) < (int)cap;
}

/* $CTUI_DAW_VST3_EXE, else ctui-daw-vst3.exe beside this program */
static int helper(char *out, size_t cap) {
  const char *env = getenv("CTUI_DAW_VST3_EXE");
  if (env && *env) {
    return snprintf(out, cap, "%s", env) < (int)cap && access(out, R_OK) == 0;
  }
  char self[4096];
  ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
  if (n <= 0) {
    return 0;
  }
  self[n] = 0;
  char *slash = strrchr(self, '/');
  if (!slash) {
    return 0;
  }
  *slash = 0;
  return snprintf(out, cap, "%s/ctui-daw-vst3.exe", self) < (int)cap &&
         access(out, R_OK) == 0;
}

/* environ with the prefix's settings over it (malloc'd, its strings
 * environ's or vars'); NULL out of memory */
static char **environment(char vars[4][4200]) {
  size_t n = 0;
  while (environ[n]) {
    n++;
  }
  char **e = malloc((n + 5) * sizeof(*e));
  if (!e) {
    return NULL;
  }
  size_t k = 0;
  static const char *const OURS[] = {
      "WINEPREFIX=", "WINEDLLOVERRIDES=", "WINEDEBUG=", "DISPLAY=",
      "WAYLAND_DISPLAY="};
  for (size_t i = 0; i < n; i++) {
    int skip = 0;
    for (size_t j = 0; j < sizeof OURS / sizeof *OURS; j++) {
      skip |= strncmp(environ[i], OURS[j], strlen(OURS[j])) == 0;
    }
    if (!skip) {
      e[k++] = environ[i];
    }
  }
  char prefix[4096];
  daw_wine_prefix(prefix, sizeof prefix);
  snprintf(vars[0], sizeof vars[0], "WINEPREFIX=%s", prefix);
  /* Mono's and Gecko's installers never asked for */
  snprintf(vars[1], sizeof vars[1], "WINEDLLOVERRIDES=mscoree,mshtml=");
  const char *debug = getenv("WINEDEBUG");
  snprintf(vars[2], sizeof vars[2], "WINEDEBUG=%s", debug ? debug : "-all");
  e[k++] = vars[0];
  e[k++] = vars[1];
  e[k++] = vars[2];
  char display[64];
  if (daw_wine_display(display, sizeof display)) {
    snprintf(vars[3], sizeof vars[3], "DISPLAY=%s", display);
    e[k++] = vars[3];
  }
  e[k] = NULL;
  return e;
}

pid_t daw_wine_spawn(const char *verb, const char *bundle, const char *cid,
                     const char *fds, const posix_spawn_file_actions_t *fa) {
  char exe[4096], prefix[4096], path[4200];
  if (!daw_wine_prefix(prefix, sizeof prefix) || !helper(exe, sizeof exe) ||
      snprintf(path, sizeof path, "Z:%s", bundle) >= (int)sizeof path) {
    return -1;
  }
  char vars[4][4200];
  char **env = environment(vars);
  if (!env) {
    return -1;
  }
  const char *wine = getenv("CTUI_DAW_WINE_BIN");
  wine = wine && *wine ? wine : "wine";
  char *argv[] = {(char *)wine, exe,         (char *)verb, path,
                  (char *)cid,  (char *)fds, NULL};
  pid_t pid;
  int rc = posix_spawnp(&pid, wine, fa, NULL, argv, env);
  free(env);
  return rc == 0 ? pid : -1;
}
