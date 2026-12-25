#define _GNU_SOURCE /* mkdtemp, setenv */

#include "daw_test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "engine/adapt.h"
#include "io/livehint.h"
#include "os/os.h"

/* The live pool's count (notes/daw-threads.md p3): adapt.h's
 * arithmetic -- one thread until a cycle nears the deadline, every
 * thread at once, one tried again after a window it would fit in, the
 * wait doubling while tries fail -- and the hint a project starts from
 * (io/livehint.h), in a cache folder of the test's own. */

#define RATE 48000
#define Q 64 /* frames a cycle */

/* `count` cycles at load, rolling or not; the count after */
static unsigned run(DAW_ADAPT *adapt, unsigned using, unsigned count,
                    double load, int rolling) {
  for (unsigned i = 0; i < count; i++) {
    using = daw_adapt_cycle(adapt, load, Q, rolling, using, 8);
  }

  return using;
}

static void test_adapt(void) {
  DAW_ADAPT adapt;
  daw_adapt_init(&adapt, RATE);

  const unsigned window = 5 * RATE / Q; /* cycles */
  DAW_TEST_ASSERT(run(&adapt, 1, 10000, 0.45, 1) == 1,
                  "one thread while every cycle stays under half its period");
  DAW_TEST_ASSERT(run(&adapt, 1, 1, 0.55, 1) == 8,
                  "one cycle past half: every thread, at once");
  DAW_TEST_ASSERT(run(&adapt, 8, 1, 0.55, 0) == 8, "stopped too");
  DAW_TEST_ASSERT(run(&adapt, 8, 3 * window, 0.3, 0) == 8,
                  "stopped, nothing counts: still eight");
  DAW_TEST_ASSERT(run(&adapt, 8, window - 1, 0.7, 1) == 8,
                  "playing, not a whole window yet: still eight");
  DAW_TEST_ASSERT(run(&adapt, 8, 1, 0.7, 1) == 1,
                  "a window under 0.8 (one would fit): one tried");

  /* a try that fails soon waits twice as long, to 80 s */
  unsigned u = run(&adapt, 1, window / 2, 0.3, 1);
  u = run(&adapt, u, 1, 0.6, 1);
  DAW_TEST_ASSERT(u == 8, "back up 2.5 s into the try");
  DAW_TEST_ASSERT(run(&adapt, 8, 2 * window - 1, 0.3, 1) == 8 &&
                      run(&adapt, 8, 1, 0.3, 1) == 1,
                  "the next try after 10 s");
  u = run(&adapt, 1, 1, 0.6, 1);
  DAW_TEST_ASSERT(u == 8 && run(&adapt, 8, 4 * window - 1, 0.3, 1) == 8 &&
                      run(&adapt, 8, 1, 0.3, 1) == 1,
                  "failing at once: 20 s");
  /* tries failing at once from here: 40 s, then 80 s, 80 s */
  unsigned waited[3];

  for (int k = 0; k < 3; k++) {
    u = run(&adapt, 1, 1, 0.6, 1);
    waited[k] = 0;

    while (u == 8 && waited[k] < 40 * window) {
      u = daw_adapt_cycle(&adapt, 0.3, Q, 1, u, 8);
      waited[k]++;
    }
  }

  DAW_TEST_ASSERT(waited[0] == 8 * window && waited[1] == 16 * window &&
                      waited[2] == 16 * window,
                  "never longer than 80 s (%u, %u, %u windows)",
                  waited[0] / window, waited[1] / window, waited[2] / window);
  DAW_TEST_ASSERT(run(&adapt, 1, 16 * window, 0.3, 1) == 1 &&
                      run(&adapt, 1, 1, 0.6, 1) == 8 &&
                      run(&adapt, 8, window, 0.3, 1) == 1,
                  "a try that held (80 s): 5 s again");

  daw_adapt_init(&adapt, RATE);
  u = 8;

  for (unsigned i = 0; i < 3 * window; i++) {
    u = daw_adapt_cycle(&adapt, i % 1000 == 0 ? 0.85 : 0.2, Q, 1, u, 8);
  }

  DAW_TEST_ASSERT(u == 8, "a cycle past 0.8 in each window: no try");
  DAW_TEST_ASSERT(run(&adapt, 1, 5, 0.9, 1) == 8 &&
                      daw_adapt_cycle(&adapt, 0.9, Q, 1, 1, 1) == 1,
                  "a pool of one: always one");
}

static void write_file(const char *path, const char *text) {
  FILE *file = fopen(path, "w");
  if (file) {
    fputs(text, file);
    fclose(file);
  }
}

static void test_hint(void) {
  char root[] = "/tmp/daw-hint-XXXXXX";
  if (!mkdtemp(root)) {
    DAW_TEST_ASSERT(0, "a scratch folder");
    return;
  }

  char cache[512];
  char song[512];
  char other[512];

  snprintf(cache, sizeof cache, "%s/cache", root);
  snprintf(song, sizeof song, "%s/Song", root);
  snprintf(other, sizeof other, "%s/Other", root);
  daw_os_mkdir(song, 0755);
  daw_os_mkdir(other, 0755);
  const char *was = getenv("XDG_CACHE_HOME");
  char *saved = was ? strdup(was) : NULL;

  setenv("XDG_CACHE_HOME", cache, 1);

  DAW_TEST_ASSERT(daw_live_hint(song, 64, 8) == 0, "none yet: none taken");
  daw_live_hint_save(song, 64, 8);
  DAW_TEST_ASSERT(daw_live_hint(song, 64, 8) == 8, "saved, read back: 8");
  char dotted[600];

  snprintf(dotted, sizeof dotted, "%s/../Song/", song);
  DAW_TEST_ASSERT(daw_live_hint(dotted, 64, 8) == 8,
                  "the same folder by another path: its real one");
  DAW_TEST_ASSERT(daw_live_hint(other, 64, 8) == 0, "another project: none");
  DAW_TEST_ASSERT(daw_live_hint(song, 64, 4) == 0,
                  "more than the pool has now: not taken");
  DAW_TEST_ASSERT(daw_live_hint(song, 256, 8) == 0,
                  "at another quantum: not taken");
  daw_live_hint_save(song, 64, 1);
  DAW_TEST_ASSERT(daw_live_hint(song, 64, 8) == 1, "one: the last saved");

  /* the file found by its name: the only one in live/ */
  char dir[600];
  char path[1200];
  snprintf(dir, sizeof dir, "%s/ctui-daw/live", cache);
  char name[256] = "";
  DAW_OS_DIR *ls = daw_os_opendir(dir);

  for (const DAW_OS_DIRENT *entry; ls && (entry = daw_os_readdir(ls));) {
    if (entry->d_name[0] != '.') {
      snprintf(name, sizeof name, "%s", entry->d_name);
    }
  }

  if (ls) {
    daw_os_closedir(ls);
  }

  snprintf(path, sizeof path, "%s/%s", dir, name);
  write_file(path, "{\"project\": \"/somewhere/else\", \"quantum\": 64, "
                   "\"threads\": 4}");
  DAW_TEST_ASSERT(daw_live_hint(song, 64, 8) == 0,
                  "a file naming another project: not taken");
  write_file(path, "{\"project\": \"");
  DAW_TEST_ASSERT(daw_live_hint(song, 64, 8) == 0, "broken JSON: not taken");
  char text[1024];
  char real[4096];
  char *rest = daw_os_realpath(song);

  snprintf(real, sizeof real, "%s", rest ? rest : "");
  free(rest);
  snprintf(text, sizeof text,
           "{\"project\": \"%.700s\", \"quantum\": 64, \"threads\": 0}", real);
  write_file(path, text);
  DAW_TEST_ASSERT(daw_live_hint(song, 64, 8) == 0, "zero threads: not taken");
  snprintf(text, sizeof text,
           "{\"project\": \"%.700s\", \"quantum\": 64, \"threads\": \"x\"}",
           real);
  write_file(path, text);
  DAW_TEST_ASSERT(daw_live_hint(song, 64, 8) == 0, "not a number: not taken");
  DAW_TEST_ASSERT(daw_live_hint(NULL, 64, 8) == 0 &&
                      daw_live_hint("", 64, 8) == 0 &&
                      daw_live_hint("/no/such/folder", 64, 8) == 0,
                  "no project, or one not there: none");
  daw_live_hint_save("", 64, 4); /* nothing written, nothing broken */

  if (saved) {
    setenv("XDG_CACHE_HOME", saved, 1);
    free(saved);
  }

  else {
    unsetenv("XDG_CACHE_HOME");
  }

  if (daw_test_rm_rf(root) != 0) {
    printf("  (scratch %s left)\n", root);
  }
}

int main(void) {
  test_adapt();
  test_hint();
  return daw_test_summary();
}
