#define _GNU_SOURCE

#include "wine.h"
#include "io/installed.h"

#include "os/os.h"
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
  const char *env_value = getenv("CTUI_DAW_WINE");
  if (env_value) {
    return *env_value == '/' && snprintf(out, cap, "%s", env_value) < (int)cap;
  }

  /* unset: ctui-daw's own, when it's there */
  const char *xdg = getenv("XDG_CACHE_HOME");
  const char *home = daw_os_home();
  char dir[4096];
  char path_c[4200];

  if (xdg && *xdg == '/') {
    snprintf(dir, sizeof dir, "%s/ctui-daw/winhost", xdg);
  }

  else if (home && *home == '/') {
    snprintf(dir, sizeof dir, "%s/.cache/ctui-daw/winhost", home);
  }

  else {
    return 0;
  }

  snprintf(path_c, sizeof path_c, "%s/drive_c", dir);
  struct stat file_info;
  return stat(path_c, &file_info) == 0 && S_ISDIR(file_info.st_mode) &&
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

  posix_spawn_file_actions_t file_actions;
  posix_spawn_file_actions_init(&file_actions);
  posix_spawn_file_actions_adddup2(&file_actions, fd[1], 3);
  posix_spawn_file_actions_addopen(&file_actions, 1, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&file_actions, 2, "/dev/null", O_WRONLY, 0);
  char *argv[] = {"Xvfb",    "-displayfd", "3",           "-nolisten", "tcp",
                  "-screen", "0",          "1280x800x24", NULL};
  pid_t pid;
  const int rc = posix_spawnp(&pid, "Xvfb", &file_actions, NULL, argv, environ);

  posix_spawn_file_actions_destroy(&file_actions);
  close(fd[1]);
  char num[16] = "";
  ssize_t count = 0;

  if (rc == 0) {
    /* it writes its display's number once it's up (EOF: it died) */
    count = read(fd[0], num, sizeof num - 1);
  }

  close(fd[0]);
  if (rc == 0 && count > 0) {
    num[count] = '\0';
    num[strcspn(num, "\n")] = '\0';
    snprintf(xvfb_display, sizeof xvfb_display, ":%s", num);
    xvfb_pid = pid;
    atexit(xvfb_stop);
  }

  else if (rc == 0) {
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
  const char *env_value = getenv("CTUI_DAW_WINE_DISPLAY");
  if (env_value && *env_value) {
    return snprintf(out, cap, "%s", env_value) < (int)cap;
  }

  return xvfb(out, cap);
}

int daw_wine_vst3_dir(char *out, size_t cap) {
  char path_buf[4096];
  return daw_wine_prefix(path_buf, sizeof path_buf) &&
         snprintf(out, cap, "%s/drive_c/Program Files/Common Files/VST3",
                  path_buf) < (int)cap;
}

static int is_pe(const char *path) {
  FILE *file = fopen(path, "rb");
  char magic[2] = {0, 0};
  int ok = file && fread(magic, 1, 2, file) == 2 && magic[0] == 'M' &&
           magic[1] == 'Z';

  if (file) {
    fclose(file);
  }

  return ok;
}

int daw_wine_module(const char *bundle, char *out, size_t cap) {
  char dll[4096];
  struct stat file_info;

  if (stat(bundle, &file_info) != 0) {
    return 0;
  }

  if (S_ISDIR(file_info.st_mode)) {
    size_t len = strlen(bundle);
    while (len > 1 && bundle[len - 1] == '/') {
      len--;
    }

    size_t b = len;
    while (b && bundle[b - 1] != '/') {
      b--;
    }

    if (snprintf(dll, sizeof dll, "%.*s/Contents/x86_64-win/%.*s", (int)len,
                 bundle, (int)(len - b), bundle + b) >= (int)sizeof dll ||
        stat(dll, &file_info) != 0 || !S_ISREG(file_info.st_mode)) {
      return 0;
    }
  }

  else if (snprintf(dll, sizeof dll, "%s", bundle) >= (int)sizeof dll ||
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

  return daw_installed("lib", "ctui-daw-vst3.exe", out, cap);
}

/* environ with the prefix's settings over it (malloc'd, its strings
 * environ's or vars'); NULL out of memory */
static char **environment(char vars[4][4200]) {
  size_t count = 0;
  while (environ[count]) {
    count++;
  }

  char **e = malloc((count + 5) * sizeof(*e));
  if (!e) {
    return NULL;
  }

  size_t total = 0;
  static const char *const OURS[] = {
      "WINEPREFIX=", "WINEDLLOVERRIDES=", "WINEDEBUG=", "DISPLAY=",
      "WAYLAND_DISPLAY="};

  for (size_t i = 0; i < count; i++) {
    int skip = 0;
    for (size_t j = 0; j < sizeof OURS / sizeof *OURS; j++) {
      skip |= strncmp(environ[i], OURS[j], strlen(OURS[j])) == 0;
    }

    if (!skip) {
      e[total++] = environ[i];
    }
  }

  char prefix[4096];
  daw_wine_prefix(prefix, sizeof prefix);
  snprintf(vars[0], sizeof vars[0], "WINEPREFIX=%s", prefix);
  /* Mono's and Gecko's installers never asked for */
  snprintf(vars[1], sizeof vars[1], "WINEDLLOVERRIDES=mscoree,mshtml=");
  const char *debug = getenv("WINEDEBUG");

  snprintf(vars[2], sizeof vars[2], "WINEDEBUG=%s", debug ? debug : "-all");
  e[total++] = vars[0];
  e[total++] = vars[1];
  e[total++] = vars[2];
  char display[64];

  if (daw_wine_display(display, sizeof display)) {
    snprintf(vars[3], sizeof vars[3], "DISPLAY=%s", display);
    e[total++] = vars[3];
  }

  e[total] = NULL;
  return e;
}

pid_t daw_wine_spawn(const char *verb, const char *bundle, const char *cid,
                     const char *fds,
                     const posix_spawn_file_actions_t *file_actions) {
  char exe[4096];
  char prefix[4096];
  char path[4200];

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
  int rc = posix_spawnp(&pid, wine, file_actions, NULL, argv, env);

  free(env);
  return rc == 0 ? pid : -1;
}
