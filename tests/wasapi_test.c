#include "daw_test.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "engine/midi.h"
#include "engine/pool.h"
#include "io/driver.h"
#include "rt_guard.h"

/* Windows' drivers (Windows' build alone has this suite): the null one
 * always; WASAPI and WinMM under wine on a Pulse server of the test's own
 * (tools/pulse-private.sh sets DAW_TEST_WASAPI; `make WIN=1 test-wasapi`)
 * -- never the desktop's. The MIDI goes to the kernel sequencer's "Midi
 * Through" alone, which hands it back. */

static void sleep_ms(int ms) {
  struct timespec now = {ms / 1000, (ms % 1000) * 1000000L};
  nanosleep(&now, NULL);
}

/* a cycle's: 0.25 out on the left, 0.5 on the right, and what came in */
typedef struct {
  atomic_int cycles, frames;
  atomic_int in[2]; /* the slots' last sample, thousandths; -1 silent */
  atomic_int send;  /* 1 a CC and a note, 2 a SysEx, 3 and 4 one in two */
  atomic_int ons, pitch, port, cc, gap; /* gap: frames, CC to note */
  atomic_int sx200, sx401, sysex;
  uint64_t at; /* frames before this cycle */
  uint64_t cc_at;
} RIG;

static void sx_make(uint8_t *bytes, size_t len) {
  bytes[0] = 0xf0;
  for (size_t i = 1; i + 1 < len; i++) {
    bytes[i] = (uint8_t)(i & 0x7f);
  }

  bytes[len - 1] = 0xf7;
}

static int sx_is(const uint8_t *bytes, size_t len, size_t want) {
  static uint8_t x[1024];
  if (len != want || len > sizeof x) {
    return 0;
  }

  sx_make(x, len);
  return memcmp(bytes, x, len) == 0;
}

static void on_cycle(void *user, float *out, uint32_t frames,
                     const DAW_DRIVER_CYCLE *cycle) {
  RIG *rig = user;
  daw_rt_guarded = 1;

  for (uint32_t i = 0; i < frames; i++) {
    out[2 * i] = 0.25f;
    out[2 * i + 1] = 0.5f;
  }

  for (int k = 0; k < 2; k++) {
    atomic_store(&rig->in[k],
                 cycle->in[k] ? (int)(cycle->in[k][frames - 1] * 1000.0f + 0.5f)
                              : -1);
  }

  for (uint32_t i = 0; i < cycle->n_midi; i++) {
    const DAW_MIDI_EVENT *event = &cycle->midi[i];
    if (event->kind == DAW_MIDI_CC && event->data1 == 74) {
      rig->cc_at = rig->at + event->offset;
      atomic_store(&rig->cc, (int)(event->value * 127.0f + 0.5f));
    }

    else if (event->kind == DAW_MIDI_NOTE_ON) {
      atomic_store(&rig->gap, (int)(rig->at + event->offset - rig->cc_at));
      atomic_store(&rig->pitch, event->data1);
      atomic_store(&rig->port, event->port);
      atomic_fetch_add(&rig->ons, 1);
    }

    else if (event->kind == DAW_MIDI_SYSEX) {
      atomic_fetch_add(&rig->sx200, sx_is(event->data, event->len, 200));
      atomic_fetch_add(&rig->sx401, sx_is(event->data, event->len, 401));
      atomic_fetch_add(&rig->sysex, 1);
    }
  }

  static uint8_t bytes[200];
  static uint8_t buf[401];
  const int send = atomic_load(&rig->send);

  if (send && cycle->midi_out) {
    sx_make(bytes, sizeof bytes);
    sx_make(buf, sizeof buf);
    DAW_DRIVER_MIDI_OUT *midi_out = cycle->midi_out;
    uint32_t count = 1;

    if (send == 1) {
      midi_out[0] = (DAW_DRIVER_MIDI_OUT){5, 2, 3, {0xb2, 74, 100}, 0, NULL};
      midi_out[1] = (DAW_DRIVER_MIDI_OUT){245, 2, 3, {0x92, 60, 90}, 0, NULL};
      count = 2;
    }

    else if (send == 2) {
      midi_out[0] = (DAW_DRIVER_MIDI_OUT){3, 2, 0, {0}, 200, bytes};
    }

    else {
      midi_out[0] = send == 3
                        ? (DAW_DRIVER_MIDI_OUT){3, 2, 0, {0}, 253, buf}
                        : (DAW_DRIVER_MIDI_OUT){3, 2, 0, {0}, 148, buf + 253};
    }

    *cycle->n_midi_out = count;
    atomic_store(&rig->send, send == 3 ? 4 : 0);
  }

  rig->at += frames;
  daw_rt_guarded = 0;
  atomic_store(&rig->frames, (int)frames);
  atomic_fetch_add(&rig->cycles, 1);
}

static int wait_for(const atomic_int *atomic_int, int want, int ms) {
  for (int i = 0; i < ms / 10 && atomic_load(atomic_int) != want; i++) {
    sleep_ms(10);
  }

  return atomic_load(atomic_int) == want;
}

static void test_null(void) {
  static RIG rig;
  char err[128];
  DAW_DRIVER_CONFIG config = {"ctui-daw-test", 48000, 64, on_cycle, &rig, 0};
  DAW_DRIVER *driver = daw_driver_open("null", &config, err, sizeof err);

  DAW_TEST_ASSERT(driver && wait_for(&rig.frames, 1024, 3000),
                  "null: idle at 1024");
  daw_driver_active(driver, 1);
  DAW_TEST_ASSERT(wait_for(&rig.frames, 64, 3000), "null: active, at the 64");
  daw_driver_close(driver);
  DAW_TEST_ASSERT(!daw_driver_open("pipewire", &config, err, sizeof err) &&
                      strstr(err, "wasapi"),
                  "no PipeWire here: %s", err);
}

static void test_audio(uint32_t rate, uint32_t quantum) {
  static const RIG NONE;
  static RIG rig;
  rig = NONE;
  char err[128] = "";
  const int before = atomic_load(&daw_rt_violations);
  DAW_DRIVER_CONFIG config = {"ctui-daw-test", rate, quantum,
                              on_cycle,        &rig, 0};
  DAW_DRIVER *driver = daw_driver_open("wasapi", &config, err, sizeof err);

  DAW_TEST_ASSERT(driver != NULL, "%u Hz, %u: it opens %s", rate, quantum, err);
  if (!driver) {
    return;
  }

  sleep_ms(300);
  DAW_DRIVER_INFO a;
  DAW_DRIVER_INFO b;

  daw_driver_info(driver, &a);
  sleep_ms(1000);
  daw_driver_info(driver, &b);
  const double ran = (double)(b.cycles - a.cycles) * b.quantum / rate;

  printf("  %s; quantum %u, latency %u, xruns %u, %.3f s ran in a second\n",
         b.state, b.quantum, b.out_latency, b.xruns, ran);
  DAW_TEST_ASSERT(strstr(b.state, "streaming") && b.rate == rate &&
                      b.quantum >= quantum && ran > 0.8 && ran < 1.2,
                  "it streams at the project's rate, its quantum at least "
                  "the one asked for");

  /* what's played, heard in the sink's monitor */
  DAW_DRIVER_SOURCE sources[DAW_DRIVER_SOURCES];
  const size_t count = daw_driver_sources(driver, sources, DAW_DRIVER_SOURCES);
  const DAW_DRIVER_SOURCE *mon = NULL;
  int defaults = 0;

  for (size_t i = 0; i < count; i++) {
    printf("  source: %s, %u channels%s\n", sources[i].desc,
           sources[i].channels, sources[i].is_default ? ", the default" : "");
    mon = strstr(sources[i].desc, "onitor") ? &sources[i] : mon;
    defaults += sources[i].is_default;
  }

  DAW_TEST_ASSERT(mon && mon->channels == 2 && defaults == 1,
                  "the sources listed, one the default (%zu)", count);
  if (mon) {
    DAW_DRIVER_PATCH patch[2] = {{"", 0}, {"", 1}};
    snprintf(patch[0].name, sizeof patch[0].name, "%s", mon->name);
    snprintf(patch[1].name, sizeof patch[1].name, "%s", mon->name);
    DAW_TEST_ASSERT(atomic_load(&rig.in[0]) == -1, "nothing patched: silent");
    daw_driver_patch(driver, patch, 2);
    DAW_TEST_ASSERT(wait_for(&rig.in[0], 250, 5000) &&
                        wait_for(&rig.in[1], 500, 1000),
                    "patched: the left on slot 0, the right on 1 -- %d %d",
                    atomic_load(&rig.in[0]), atomic_load(&rig.in[1]));
    daw_driver_info(driver, &b);
    DAW_TEST_ASSERT(b.in_latency[0] > 0 && b.in_latency[2] == 0,
                    "the slots' latency said (%u)", b.in_latency[0]);
    patch[0].channel = 1;
    daw_driver_patch(driver, patch, 1);
    DAW_TEST_ASSERT(wait_for(&rig.in[0], 500, 3000) &&
                        wait_for(&rig.in[1], -1, 3000),
                    "repatched: slot 0 the right, slot 1 silent -- %d %d",
                    atomic_load(&rig.in[0]), atomic_load(&rig.in[1]));
    DAW_DRIVER_PATCH gone = {"nothing", 0};

    daw_driver_patch(driver, &gone, 1);
    DAW_TEST_ASSERT(wait_for(&rig.in[0], -1, 3000), "one not there: silent");
  }

  unsigned rt = 9;
  DAW_POOL *pool = daw_driver_pool(driver, 3, &rt);

  DAW_TEST_ASSERT(pool && rt <= 2, "a pool of three (%u realtime)", rt);
  daw_driver_close(driver);
  daw_pool_free(pool);
  const int ran_to = atomic_load(&rig.cycles);

  sleep_ms(50);
  DAW_TEST_ASSERT(atomic_load(&rig.cycles) == ran_to, "no cycle once closed");
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "nothing allocated or locked in our cycle");
}

/* wine takes few exclusive formats: it runs, or says why it can't */
static void test_exclusive(void) {
  static RIG rig;
  char err[128] = "";
  DAW_DRIVER_CONFIG config = {"ctui-daw-test", 48000, 256, on_cycle, &rig, 0};
  DAW_DRIVER *driver =
      daw_driver_open("wasapi-exclusive", &config, err, sizeof err);
  DAW_DRIVER_INFO info = {0};

  if (driver) {
    sleep_ms(500);
    daw_driver_info(driver, &info);
    daw_driver_close(driver);
  }

  printf("  exclusive: %s (%llu cycles of %u)\n", driver ? info.state : err,
         (unsigned long long)info.cycles, info.quantum);
  DAW_TEST_ASSERT(driver ? info.cycles > 10 : strstr(err, "WASAPI: ") != NULL,
                  "exclusive runs, or says why not");
}

/* whether the kernel under wine has a Midi Through (Z: is its root) */
static int kernel_through(void) {
  FILE *file = fopen("Z:/proc/asound/seq/clients", "r");
  char line[256];
  int found = 0;

  while (file && fgets(line, sizeof line, file)) {
    found |= strstr(line, "\"Midi Through\"") != NULL;
  }

  if (file) {
    fclose(file);
  }

  return found;
}

static void test_midi(void) {
  static RIG rig;
  char err[128] = "";
  DAW_DRIVER_CONFIG config = {"ctui-daw-test", 48000, 256, on_cycle, &rig, 1};
  DAW_DRIVER *driver = daw_driver_open("wasapi", &config, err, sizeof err);

  DAW_TEST_ASSERT(driver != NULL, "it opens with MIDI in %s", err);
  if (!driver) {
    return;
  }

  DAW_DRIVER_PORT ports[DAW_DRIVER_PORTS];
  DAW_DRIVER_PORT srcs[DAW_DRIVER_PORTS];
  const size_t point_count =
      daw_driver_midi_ports(driver, ports, DAW_DRIVER_PORTS);
  const size_t ns = daw_driver_midi_sources(driver, srcs, DAW_DRIVER_PORTS);
  const char *to = NULL;
  const char *from = NULL;

  for (size_t i = 0; i < point_count; i++) {
    to = strstr(ports[i].name, "Midi Through") ? ports[i].name : to;
  }

  for (size_t i = 0; i < ns; i++) {
    from = strstr(srcs[i].name, "Midi Through") ? srcs[i].name : from;
  }

  if (!to || !from) {
    DAW_TEST_ASSERT(!kernel_through(), "the kernel's Midi Through listed");
    printf("  (MIDI: skipped -- no Midi Through among %zu outputs, %zu "
           "inputs)\n",
           point_count, ns);
    daw_driver_close(driver);

    return;
  }

  char names[512] = "";
  for (int i = 0; i < 300 && !strstr(names, from); i++) {
    sleep_ms(10);
    daw_driver_midi_inputs(driver, names, sizeof names);
  }

  DAW_TEST_ASSERT(strstr(names, from) != NULL, "the inputs opened");
  const char *patch[3] = {NULL, NULL, to};

  daw_driver_midi_patch(driver, patch, 3);
  sleep_ms(300);
  atomic_store(&rig.send, 1);
  DAW_TEST_ASSERT(
      wait_for(&rig.ons, 1, 3000) && atomic_load(&rig.pitch) == 60 &&
          atomic_load(&rig.cc) == 100 && atomic_load(&rig.port) == 0,
      "slot 2's CC and note come back, on slot 0");
  printf("  240 frames apart sent, %d heard\n", atomic_load(&rig.gap));
  DAW_TEST_ASSERT(atomic_load(&rig.gap) > 120 && atomic_load(&rig.gap) < 480,
                  "as far apart as they were sent, near enough (%d of 240)",
                  atomic_load(&rig.gap));
  const char *in[3] = {"", "", from};

  daw_driver_midi_in_patch(driver, in, 3);
  atomic_store(&rig.send, 1);
  DAW_TEST_ASSERT(wait_for(&rig.ons, 2, 3000) && atomic_load(&rig.port) == 3,
                  "its input named on slot 3: they come in there (%d)",
                  atomic_load(&rig.port));
  atomic_store(&rig.send, 2);
  DAW_TEST_ASSERT(wait_for(&rig.sx200, 1, 3000), "a SysEx whole");
  atomic_store(&rig.send, 3);
  DAW_TEST_ASSERT(wait_for(&rig.sx401, 1, 3000) && atomic_load(&rig.sysex) == 2,
                  "and one in two pieces, as one (%d heard)",
                  atomic_load(&rig.sysex));
  daw_driver_midi_patch(driver, NULL, 0);
  sleep_ms(100);
  atomic_store(&rig.send, 1);
  sleep_ms(300);
  DAW_TEST_ASSERT(atomic_load(&rig.ons) == 2, "unpatched: no more of them");
  daw_driver_close(driver);
}

int main(void) {
  test_null();
  if (!getenv("DAW_TEST_WASAPI")) {
    printf("  (WASAPI: skipped -- `make WIN=1 test-wasapi` runs it on a "
           "Pulse server of its own)\n");
    return daw_test_summary();
  }

  test_audio(48000, 256);
  test_audio(44100, 1024);
  test_exclusive();
  test_midi();

  return daw_test_summary();
}
