#define _GNU_SOURCE

#include "daw_test.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "io/driver.h"
#include "rt_guard.h"

/* The drivers: the null one always; the PipeWire one against a PipeWire
 * of the test's own (tools/pw-private.sh sets DAW_TEST_PIPEWIRE; `make
 * test-pw`) -- never the desktop's. */

typedef struct {
  atomic_int cycles;
  atomic_int frames;
  float phase;
} SINK;

/* a quiet sine, so the cycle has something to carry */
static void on_cycle(void *user, float *out, uint32_t frames,
                     const DAW_DRIVER_CYCLE *c) {
  (void)c;
  SINK *s = user;
  daw_rt_guarded = 1;
  for (uint32_t i = 0; i < frames; i++) {
    out[2 * i] = out[2 * i + 1] = 0.01f * (s->phase - 0.5f);
    s->phase = s->phase + 0.01f >= 1.0f ? 0.0f : s->phase + 0.01f;
  }
  daw_rt_guarded = 0;
  atomic_fetch_add(&s->cycles, 1);
  atomic_fetch_add(&s->frames, (int)frames);
}

static void sleep_ms(int ms) {
  struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
  nanosleep(&ts, NULL);
}

/* waits up to 3 s for the driver's cycles to run at quantum q */
static int wait_quantum(DAW_DRIVER *d, uint32_t q, DAW_DRIVER_INFO *info) {
  for (int i = 0; i < 150; i++) {
    sleep_ms(20);
    daw_driver_info(d, info);
    if (info->quantum == q && info->cycles > 2) {
      return 1;
    }
  }
  return 0;
}

static void test_null(void) {
  SINK s = {0};
  char err[128];
  DAW_DRIVER_CONFIG cfg = {"ctui-daw-test", 48000, 64, on_cycle, &s};
  DAW_DRIVER *d = daw_driver_open("null", &cfg, err, sizeof(err));
  DAW_DRIVER_INFO info;
  DAW_TEST_ASSERT(d && wait_quantum(d, 1024, &info),
                  "null: idle, it runs at the desktop's 1024");
  daw_driver_active(d, 1);
  DAW_TEST_ASSERT(wait_quantum(d, 64, &info), "null: active, at the 64 asked");
  daw_driver_close(d);
  int n = atomic_load(&s.cycles);
  sleep_ms(30);
  DAW_TEST_ASSERT(n > 0 && atomic_load(&s.cycles) == n,
                  "no cycle after it closed");
  DAW_TEST_ASSERT(!daw_driver_open("jack", &cfg, err, sizeof(err)) &&
                      strstr(err, "no driver"),
                  "an unknown driver: %s", err);
}

static void test_no_pipewire(void) {
  char *was =
      getenv("PIPEWIRE_REMOTE") ? strdup(getenv("PIPEWIRE_REMOTE")) : NULL;
  setenv("PIPEWIRE_REMOTE", "daw-test-nobody-here", 1);
  SINK s = {0};
  char err[128] = "";
  DAW_DRIVER_CONFIG cfg = {"ctui-daw-test", 48000, 256, on_cycle, &s};
  DAW_DRIVER *d = daw_driver_open("pipewire", &cfg, err, sizeof(err));
  DAW_TEST_ASSERT(!d && strstr(err, "PipeWire"),
                  "no PipeWire there: it says so (%s)", err);
  daw_driver_close(d);
  if (was) {
    setenv("PIPEWIRE_REMOTE", was, 1);
    free(was);
  } else {
    unsetenv("PIPEWIRE_REMOTE");
  }
}

static void test_pipewire(void) {
  if (!getenv("DAW_TEST_PIPEWIRE")) {
    printf("  (PipeWire: skipped -- `make test-pw` runs it on a PipeWire of "
           "its own)\n");
    return;
  }
  SINK s = {0};
  char err[128];
  DAW_DRIVER_CONFIG cfg = {"ctui-daw-test", 48000, 256, on_cycle, &s};
  int before = atomic_load(&daw_rt_violations);
  DAW_DRIVER *d = daw_driver_open("pipewire", &cfg, err, sizeof(err));
  DAW_TEST_ASSERT(d != NULL, "the stream opens (%s)", d ? "" : err);
  if (!d) {
    return;
  }
  DAW_DRIVER_INFO info;
  DAW_TEST_ASSERT(wait_quantum(d, 1024, &info) && info.rate == 48000,
                  "linked to the sink, idle: cycles at 1024, 48 kHz "
                  "(quantum %u)",
                  info.quantum);
  daw_driver_active(d, 1);
  DAW_TEST_ASSERT(wait_quantum(d, 256, &info),
                  "active: the graph runs at the 256 asked (%u)", info.quantum);
  daw_driver_active(d, 0);
  DAW_TEST_ASSERT(wait_quantum(d, 1024, &info),
                  "idle again: the 1024 given back (%u)", info.quantum);
  daw_driver_close(d);
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "nothing allocated or locked in our cycle");
}

int main(void) {
  test_null();
  test_no_pipewire();
  test_pipewire();
  return daw_test_summary();
}
