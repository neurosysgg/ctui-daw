#define _GNU_SOURCE

#include "daw_test.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "io/driver.h"
#include "rt_guard.h"

#include <pipewire/filter.h>
#include <pipewire/pipewire.h>
#include <spa/control/control.h>
#include <spa/pod/builder.h>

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
  DAW_DRIVER_CONFIG cfg = {"ctui-daw-test", 48000, 64, on_cycle, &s, 0};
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
  DAW_DRIVER_CONFIG cfg = {"ctui-daw-test", 48000, 256, on_cycle, &s, 0};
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
  DAW_DRIVER_CONFIG cfg = {"ctui-daw-test", 48000, 256, on_cycle, &s, 0};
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

/* --- MIDI in: a keyboard of the test's own --------------------------- */

/* a Midi/Bridge node with one raw-MIDI output port, as the ALSA
 * sequencer bridge shows a USB keyboard; `send` makes its next cycle
 * carry a note on at frame 17 */
typedef struct {
  struct pw_thread_loop *loop;
  struct pw_context *context;
  struct pw_core *core;
  struct pw_filter *filter;
  void *port;
  atomic_int send;
} KEYS;

/* gcc -O2 sees spa_pod_builder_pad()'s 8-byte zeroes copied for up to
 * 7 bytes of padding as out of bounds: SPA's header, not ours */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds"
static void keys_process(void *data, struct spa_io_position *position) {
  (void)position;
  KEYS *k = data;
  struct pw_buffer *b = pw_filter_dequeue_buffer(k->port);
  if (!b) {
    return;
  }
  struct spa_data *d = &b->buffer->datas[0];
  struct spa_pod_builder bld;
  struct spa_pod_frame f;
  spa_pod_builder_init(&bld, d->data, d->maxsize);
  spa_pod_builder_push_sequence(&bld, &f, 0);
  if (atomic_exchange(&k->send, 0)) {
    const uint8_t on[] = {0x90, 60, 100};
    spa_pod_builder_control(&bld, 17, SPA_CONTROL_Midi);
    spa_pod_builder_bytes(&bld, on, sizeof on);
  }
  spa_pod_builder_pop(&bld, &f);
  d->chunk->offset = 0;
  d->chunk->size = bld.state.offset;
  d->chunk->stride = 1;
  pw_filter_queue_buffer(k->port, b);
}
#pragma GCC diagnostic pop

static const struct pw_filter_events KEYS_EVENTS = {
    PW_VERSION_FILTER_EVENTS,
    .process = keys_process,
};

static int keys_open(KEYS *k) {
  pw_init(NULL, NULL);
  k->loop = pw_thread_loop_new("test-keys", NULL);
  pw_thread_loop_lock(k->loop);
  k->context = pw_context_new(pw_thread_loop_get_loop(k->loop), NULL, 0);
  k->core = pw_context_connect(k->context, NULL, 0);
  if (!k->core) {
    pw_thread_loop_unlock(k->loop);
    return 0;
  }
  k->filter =
      pw_filter_new(k->core, "test-keys",
                    pw_properties_new(PW_KEY_MEDIA_TYPE, "Midi",
                                      PW_KEY_MEDIA_CLASS, "Midi/Bridge", NULL));
  static struct spa_hook listener;
  pw_filter_add_listener(k->filter, &listener, &KEYS_EVENTS, k);
  k->port = pw_filter_add_port(
      k->filter, PW_DIRECTION_OUTPUT, PW_FILTER_PORT_FLAG_MAP_BUFFERS, 0,
      pw_properties_new(PW_KEY_FORMAT_DSP, "8 bit raw midi", PW_KEY_PORT_NAME,
                        "capture_0", PW_KEY_PORT_ALIAS,
                        "Test Keys:Test Keys MIDI 1", PW_KEY_PORT_PHYSICAL,
                        "true", NULL),
      NULL, 0);
  int ok =
      pw_filter_connect(k->filter, PW_FILTER_FLAG_RT_PROCESS, NULL, 0) >= 0;
  pw_thread_loop_unlock(k->loop);
  return ok && pw_thread_loop_start(k->loop) >= 0;
}

static void keys_close(KEYS *k) {
  if (!k->loop) {
    return;
  }
  pw_thread_loop_stop(k->loop);
  if (k->filter) {
    pw_filter_destroy(k->filter);
  }
  if (k->core) {
    pw_core_disconnect(k->core);
  }
  pw_context_destroy(k->context);
  pw_thread_loop_destroy(k->loop);
  pw_deinit();
}

typedef struct {
  atomic_int notes, offset, pitch;
} HEARD;

static void on_midi_cycle(void *user, float *out, uint32_t frames,
                          const DAW_DRIVER_CYCLE *c) {
  HEARD *h = user;
  memset(out, 0, (size_t)frames * 2 * sizeof(float));
  for (uint32_t i = 0; i < c->n_midi; i++) {
    if (c->midi[i].kind == DAW_MIDI_NOTE_ON) {
      atomic_store(&h->offset, (int)c->midi[i].offset);
      atomic_store(&h->pitch, c->midi[i].data1);
      atomic_fetch_add(&h->notes, 1);
    }
  }
}

static void test_pipewire_midi(void) {
  if (!getenv("DAW_TEST_PIPEWIRE")) {
    return;
  }
  KEYS k = {0};
  DAW_TEST_ASSERT(keys_open(&k), "a test keyboard (a Midi/Bridge node)");
  HEARD h = {0};
  char err[128], names[128] = "";
  DAW_DRIVER_CONFIG cfg = {"ctui-daw-test", 48000, 256, on_midi_cycle, &h, 1};
  DAW_DRIVER *d = daw_driver_open("pipewire", &cfg, err, sizeof(err));
  DAW_TEST_ASSERT(d != NULL, "the stream opens with MIDI in (%s)",
                  d ? "" : err);
  if (!d) {
    keys_close(&k);
    return;
  }
  for (int i = 0; i < 150 && !strstr(names, "Test Keys"); i++) {
    sleep_ms(20);
    daw_driver_midi_inputs(d, names, sizeof names);
  }
  DAW_TEST_ASSERT(strcmp(names, "Test Keys") == 0,
                  "the keyboard found and linked: \"%s\"", names);
  for (int i = 0; i < 100 && !atomic_load(&h.notes); i++) {
    atomic_store(&k.send, 1);
    sleep_ms(30);
  }
  DAW_TEST_ASSERT(atomic_load(&h.notes) > 0 && atomic_load(&h.pitch) == 60 &&
                      atomic_load(&h.offset) == 17,
                  "its note on reaches our cycle, at frame 17 (%d notes, "
                  "offset %d)",
                  atomic_load(&h.notes), atomic_load(&h.offset));
  keys_close(&k);
  for (int i = 0; i < 100 && names[0]; i++) {
    sleep_ms(20);
    daw_driver_midi_inputs(d, names, sizeof names);
  }
  DAW_TEST_ASSERT(names[0] == '\0', "unplugged: its link gone (\"%s\")", names);
  daw_driver_close(d);
}

int main(void) {
  test_null();
  test_no_pipewire();
  test_pipewire();
  test_pipewire_midi();
  return daw_test_summary();
}
