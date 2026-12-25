#define _GNU_SOURCE

#include "daw_test.h"

#include <sched.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "engine/midi.h"
#include "engine/pool.h"
#include "io/driver.h"
#include "rt_guard.h"

#include <pipewire/filter.h>
#include <pipewire/pipewire.h>
#include <spa/control/control.h>
#include <spa/pod/builder.h>
#include <spa/pod/iter.h>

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
                     const DAW_DRIVER_CYCLE *cycle) {
  (void)cycle;
  SINK *sink = user;

  daw_rt_guarded = 1;
  for (uint32_t i = 0; i < frames; i++) {
    out[2 * i] = out[2 * i + 1] = 0.01f * (sink->phase - 0.5f);
    sink->phase = sink->phase + 0.01f >= 1.0f ? 0.0f : sink->phase + 0.01f;
  }

  daw_rt_guarded = 0;
  atomic_fetch_add(&sink->cycles, 1);
  atomic_fetch_add(&sink->frames, (int)frames);
}

static void sleep_ms(int ms) {
  struct timespec now = {ms / 1000, (ms % 1000) * 1000000L};
  nanosleep(&now, NULL);
}

/* waits up to 3 s for the driver's cycles to run at quantum q */
static int wait_quantum(DAW_DRIVER *driver, uint32_t q, DAW_DRIVER_INFO *info) {
  for (int i = 0; i < 150; i++) {
    sleep_ms(20);
    daw_driver_info(driver, info);

    if (info->quantum == q && info->cycles > 2) {
      return 1;
    }
  }

  return 0;
}

static void test_null(void) {
  SINK sink = {0};
  char err[128];
  DAW_DRIVER_CONFIG config = {"ctui-daw-test", 48000, 64, on_cycle, &sink, 0};
  DAW_DRIVER *driver = daw_driver_open("null", &config, err, sizeof(err));
  DAW_DRIVER_INFO info;
  DAW_TEST_ASSERT(driver && wait_quantum(driver, 1024, &info),
                  "null: idle, it runs at the desktop's 1024");
  daw_driver_active(driver, 1);
  DAW_TEST_ASSERT(wait_quantum(driver, 64, &info),
                  "null: active, at the 64 asked");
  daw_driver_close(driver);
  int count = atomic_load(&sink.cycles);

  sleep_ms(30);
  DAW_TEST_ASSERT(count > 0 && atomic_load(&sink.cycles) == count,
                  "no cycle after it closed");
  DAW_TEST_ASSERT(!daw_driver_open("jack", &config, err, sizeof(err)) &&
                      strstr(err, "no driver"),
                  "an unknown driver: %s", err);
}

static void test_no_pipewire(void) {
  const char *env = getenv("PIPEWIRE_REMOTE");
  char *was = env ? strdup(env) : NULL;
  setenv("PIPEWIRE_REMOTE", "daw-test-nobody-here", 1);
  SINK sink = {0};
  char err[128] = "";
  DAW_DRIVER_CONFIG config = {"ctui-daw-test", 48000, 256, on_cycle, &sink, 0};
  DAW_DRIVER *driver = daw_driver_open("pipewire", &config, err, sizeof(err));

  DAW_TEST_ASSERT(!driver && strstr(err, "PipeWire"),
                  "no PipeWire there: it says so (%s)", err);
  daw_driver_close(driver);

  if (was) {
    setenv("PIPEWIRE_REMOTE", was, 1);
    free(was);
  }

  else {
    unsetenv("PIPEWIRE_REMOTE");
  }
}

static void test_pipewire(void) {
  if (!getenv("DAW_TEST_PIPEWIRE")) {
    printf("  (PipeWire: skipped -- `make test-pw` runs it on a PipeWire of "
           "its own)\n");
    return;
  }

  SINK sink = {0};
  char err[128];
  DAW_DRIVER_CONFIG config = {"ctui-daw-test", 48000, 256, on_cycle, &sink, 0};
  int before = atomic_load(&daw_rt_violations);
  DAW_DRIVER *driver = daw_driver_open("pipewire", &config, err, sizeof(err));

  DAW_TEST_ASSERT(driver != NULL, "the stream opens (%s)", driver ? "" : err);
  if (!driver) {
    return;
  }

  DAW_DRIVER_INFO info;
  DAW_TEST_ASSERT(wait_quantum(driver, 1024, &info) && info.rate == 48000,
                  "linked to the sink, idle: cycles at 1024, 48 kHz "
                  "(quantum %u)",
                  info.quantum);
  daw_driver_active(driver, 1);
  DAW_TEST_ASSERT(wait_quantum(driver, 256, &info),
                  "active: the graph runs at the 256 asked (%u)", info.quantum);
  daw_driver_active(driver, 0);
  DAW_TEST_ASSERT(wait_quantum(driver, 1024, &info),
                  "idle again: the 1024 given back (%u)", info.quantum);
  /* a live pool's workers (p3): made by module-rt, realtime as the data
   * thread where the system lets it (rtkit) */
  unsigned rt = 9;
  DAW_POOL *pool = daw_driver_pool(driver, 3, &rt);
  unsigned policy_rt = 0;

  for (unsigned i = 1; pool && i < 3; i++) {
    char path[64];
    char line[512];
    snprintf(path, sizeof path, "/proc/self/task/%d/stat",
             daw_pool_tid(pool, i));
    FILE *file = fopen(path, "r");
    /* the 41st field, past the name's ')': the policy */
    const char *at =
        file && fgets(line, sizeof line, file) ? strrchr(line, ')') : NULL;
    int field = 2;

    for (; at && *at && field < 41; at++) {
      field += *at == ' ';
    }

    const int policy = at ? atoi(at) : 0;
    policy_rt += policy == SCHED_FIFO || policy == SCHED_RR;

    if (file) {
      fclose(file);
    }
  }

  DAW_TEST_ASSERT(pool && rt <= 2 && rt == policy_rt,
                  "a pool of three: its %u realtime workers are the ones "
                  "scheduled so",
                  rt);
  if (!rt) {
    printf("  (no realtime for the workers: no rtkit, no rlimit, or "
           "rtkit's burst limit reached)\n");
  }

  daw_driver_close(driver);
  daw_pool_free(pool); /* joined after the context's gone */
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "nothing allocated or locked in our cycle");
}

/* m5: a SysEx of `len` bytes, its data i & 0x7f; whether b is one */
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
  /* m5: a 300-byte SysEx in one buffer (PipeWire 1.6's own conversion
   * of this raw-MIDI port to our UMP one carries none across buffers;
   * our assembly across them is midi_test's) */
  atomic_int send_sx;
} KEYS;

/* gcc -O2 sees spa_pod_builder_pad()'s 8-byte zeroes copied for up to
 * 7 bytes of padding as out of bounds (gcc 16: as an overread too): SPA's
 * header, not ours, and -isystem doesn't quiet a warning raised past
 * inlining */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wstringop-overread"
#endif
static void keys_process(void *data, struct spa_io_position *position) {
  (void)position;
  KEYS *keys = data;
  struct pw_buffer *pw_buf = pw_filter_dequeue_buffer(keys->port);

  if (!pw_buf) {
    return;
  }

  struct spa_data *other_data = &pw_buf->buffer->datas[0];
  struct spa_pod_builder builder;
  struct spa_pod_frame frame;

  spa_pod_builder_init(&builder, other_data->data, other_data->maxsize);
  spa_pod_builder_push_sequence(&builder, &frame, 0);

  if (atomic_exchange(&keys->send, 0)) {
    const uint8_t on[] = {0x90, 60, 100};
    spa_pod_builder_control(&builder, 17, SPA_CONTROL_Midi);
    spa_pod_builder_bytes(&builder, on, sizeof on);
  }

  if (atomic_exchange(&keys->send_sx, 0)) {
    static uint8_t msg[300];
    sx_make(msg, sizeof msg);
    spa_pod_builder_control(&builder, 4, SPA_CONTROL_Midi);
    spa_pod_builder_bytes(&builder, msg, sizeof msg);
  }

  spa_pod_builder_pop(&builder, &frame);
  other_data->chunk->offset = 0;
  other_data->chunk->size = builder.state.offset;
  other_data->chunk->stride = 1;
  pw_filter_queue_buffer(keys->port, pw_buf);
}
#pragma GCC diagnostic pop

static const struct pw_filter_events KEYS_EVENTS = {
    PW_VERSION_FILTER_EVENTS,
    .process = keys_process,
};

static int keys_open(KEYS *keys) {
  pw_init(NULL, NULL);
  keys->loop = pw_thread_loop_new("test-keys", NULL);
  pw_thread_loop_lock(keys->loop);
  keys->context = pw_context_new(pw_thread_loop_get_loop(keys->loop), NULL, 0);
  keys->core = pw_context_connect(keys->context, NULL, 0);

  if (!keys->core) {
    pw_thread_loop_unlock(keys->loop);
    return 0;
  }

  keys->filter =
      pw_filter_new(keys->core, "test-keys",
                    pw_properties_new(PW_KEY_MEDIA_TYPE, "Midi",
                                      PW_KEY_MEDIA_CLASS, "Midi/Bridge", NULL));
  static struct spa_hook listener;
  pw_filter_add_listener(keys->filter, &listener, &KEYS_EVENTS, keys);
  keys->port = pw_filter_add_port(
      keys->filter, PW_DIRECTION_OUTPUT, PW_FILTER_PORT_FLAG_MAP_BUFFERS, 0,
      pw_properties_new(PW_KEY_FORMAT_DSP, "8 bit raw midi", PW_KEY_PORT_NAME,
                        "capture_0", PW_KEY_PORT_ALIAS,
                        "Test Keys:Test Keys MIDI 1", PW_KEY_PORT_PHYSICAL,
                        "true", NULL),
      NULL, 0);
  int ok =
      pw_filter_connect(keys->filter, PW_FILTER_FLAG_RT_PROCESS, NULL, 0) >= 0;

  pw_thread_loop_unlock(keys->loop);
  return ok && pw_thread_loop_start(keys->loop) >= 0;
}

static void keys_close(KEYS *keys) {
  if (!keys->loop) {
    return;
  }

  pw_thread_loop_stop(keys->loop);
  if (keys->filter) {
    pw_filter_destroy(keys->filter);
  }

  if (keys->core) {
    pw_core_disconnect(keys->core);
  }

  pw_context_destroy(keys->context);
  pw_thread_loop_destroy(keys->loop);
  pw_deinit();
}

typedef struct {
  atomic_int notes, offset, pitch;
  atomic_int port;             /* the last note's input slot (m3) */
  atomic_int sx_len, sx_right; /* the last SysEx's (m5) */
} HEARD;

static void on_midi_cycle(void *user, float *out, uint32_t frames,
                          const DAW_DRIVER_CYCLE *cycle) {
  HEARD *h = user;
  memset(out, 0, (size_t)frames * 2 * sizeof(float));

  for (uint32_t i = 0; i < cycle->n_midi; i++) {
    if (cycle->midi[i].kind == DAW_MIDI_NOTE_ON) {
      atomic_store(&h->offset, (int)cycle->midi[i].offset);
      atomic_store(&h->pitch, cycle->midi[i].data1);
      atomic_store(&h->port, cycle->midi[i].port);
      atomic_fetch_add(&h->notes, 1);
    }

    else if (cycle->midi[i].kind == DAW_MIDI_SYSEX) {
      atomic_store(&h->sx_right,
                   sx_is(cycle->midi[i].data, cycle->midi[i].len, 300));
      atomic_store(&h->sx_len, (int)cycle->midi[i].len);
    }
  }
}

static void test_pipewire_midi(void) {
  if (!getenv("DAW_TEST_PIPEWIRE")) {
    return;
  }

  KEYS keys = {0};
  DAW_TEST_ASSERT(keys_open(&keys), "a test keyboard (a Midi/Bridge node)");
  HEARD h = {0};
  char err[128];
  char names[128] = "";
  DAW_DRIVER_CONFIG config = {"ctui-daw-test", 48000, 256,
                              on_midi_cycle,   &h,    1};
  DAW_DRIVER *driver = daw_driver_open("pipewire", &config, err, sizeof(err));

  DAW_TEST_ASSERT(driver != NULL, "the stream opens with MIDI in (%s)",
                  driver ? "" : err);
  if (!driver) {
    keys_close(&keys);
    return;
  }

  for (int i = 0; i < 150 && !strstr(names, "Test Keys"); i++) {
    sleep_ms(20);
    daw_driver_midi_inputs(driver, names, sizeof names);
  }

  DAW_TEST_ASSERT(strcmp(names, "Test Keys") == 0,
                  "the keyboard found and linked: \"%s\"", names);
  for (int i = 0; i < 100 && !atomic_load(&h.notes); i++) {
    atomic_store(&keys.send, 1);
    sleep_ms(30);
  }

  DAW_TEST_ASSERT(atomic_load(&h.notes) > 0 && atomic_load(&h.pitch) == 60 &&
                      atomic_load(&h.offset) == 17,
                  "its note on reaches our cycle, at frame 17 (%d notes, "
                  "offset %d)",
                  atomic_load(&h.notes), atomic_load(&h.offset));
  DAW_TEST_ASSERT(atomic_load(&h.port) == 0,
                  "on the unnamed ports' slot, 0 (%d)", atomic_load(&h.port));
  /* m3: the keyboard listed among the sources, then named on slot 3 --
   * its link moved there, its notes tagged 3; unnamed again, back to 0 */
  DAW_DRIVER_PORT src[DAW_DRIVER_PORTS];
  const size_t ns = daw_driver_midi_sources(driver, src, DAW_DRIVER_PORTS);
  size_t at = ns;

  for (size_t i = 0; i < ns; i++) {
    at = !strcmp(src[i].name, "Test Keys:Test Keys MIDI 1") ? i : at;
  }

  DAW_TEST_ASSERT(at < ns && !strcmp(src[at].desc, "Test Keys MIDI 1"),
                  "the keyboard among the MIDI sources (%zu of them)", ns);
  const char *patch[DAW_MIDI_IN_SLOTS] = {"", "", "Test Keys:Test Keys MIDI 1"};

  daw_driver_midi_in_patch(driver, patch, DAW_MIDI_IN_SLOTS);
  for (int i = 0; i < 100 && atomic_load(&h.port) != 3; i++) {
    atomic_store(&keys.send, 1);
    sleep_ms(30);
  }

  DAW_TEST_ASSERT(atomic_load(&h.port) == 3 && atomic_load(&h.offset) == 17,
                  "named on slot 3: its notes on 3 (%d), still at frame 17",
                  atomic_load(&h.port));
  daw_driver_midi_in_patch(driver, NULL, 0);

  for (int i = 0; i < 100 && atomic_load(&h.port) != 0; i++) {
    atomic_store(&keys.send, 1);
    sleep_ms(30);
  }

  DAW_TEST_ASSERT(atomic_load(&h.port) == 0, "unnamed: back on 0 (%d)",
                  atomic_load(&h.port));
  /* m5: a SysEx from it, whole in our cycle */
  for (int i = 0; i < 100 && !atomic_load(&h.sx_len); i++) {
    atomic_store(&keys.send_sx, 1);
    sleep_ms(30);
  }

  DAW_TEST_ASSERT(atomic_load(&h.sx_len) == 300 && atomic_load(&h.sx_right),
                  "its SysEx reaches our cycle whole (%d bytes)",
                  atomic_load(&h.sx_len));
  keys_close(&keys);

  for (int i = 0; i < 100 && names[0]; i++) {
    sleep_ms(20);
    daw_driver_midi_inputs(driver, names, sizeof names);
  }

  DAW_TEST_ASSERT(names[0] == '\0', "unplugged: its link gone (\"%s\")", names);
  daw_driver_close(driver);
}

/* --- MIDI out: a synth of the test's own (m4a) -------------------------- */

/* a Midi/Bridge node with one MIDI input port, as the ALSA sequencer
 * bridge shows a USB synth: what reaches it, decoded */
typedef struct {
  struct pw_thread_loop *loop;
  struct pw_context *context;
  struct pw_core *core;
  struct pw_filter *filter;
  void *port;
  atomic_int ons, on_offset, on_pitch, on_status, cc_offset, cc_value;
  atomic_int clocks, clock_offset, position; /* the clock's (m4b) */
  atomic_int sysex, sx200, sx401;            /* the SysEx whole (m5) */
  DAW_MIDI_IN in;
  uint8_t sx[4096];
} SYNTH;

/* a system message's bytes, as they came (the decoder steps over them):
 * a clock's frame counted, a song position's value kept */
static void synth_system(SYNTH *y, const uint8_t *bytes, uint32_t len,
                         uint32_t offset) {
  if (len >= 1 && bytes[0] == DAW_MIDI_CLOCK) {
    atomic_store(&y->clock_offset, (int)offset);
    atomic_fetch_add(&y->clocks, 1);
  }

  else if (len >= 3 && bytes[0] == DAW_MIDI_SONG_POSITION) {
    atomic_store(&y->position, bytes[1] | bytes[2] << 7);
  }
}

static void synth_process(void *data, struct spa_io_position *position) {
  (void)position;
  SYNTH *y = data;
  struct pw_buffer *pw_buf = pw_filter_dequeue_buffer(y->port);

  if (!pw_buf) {
    return;
  }

  struct spa_data *other_data = &pw_buf->buffer->datas[0];
  struct spa_pod *pod =
      other_data->data
          ? spa_pod_from_data(other_data->data, other_data->maxsize,
                              other_data->chunk->offset,
                              other_data->chunk->size)
          : NULL;

  if (pod && spa_pod_is_sequence(pod)) {
    struct spa_pod_control *control;
    SPA_POD_SEQUENCE_FOREACH((struct spa_pod_sequence *)pod, control) {
      const void *body = SPA_POD_BODY(&control->value);
      const uint32_t size = SPA_POD_BODY_SIZE(&control->value);
      DAW_MIDI_EVENT events[4];
      size_t len = 0, used = 0;
#if PW_CHECK_VERSION(1, 1, 0)
      if (control->type == SPA_CONTROL_UMP) {
        len = daw_midi_in_ump(&y->in, body, size / 4, control->offset, events,
                              4, y->sx, sizeof y->sx, &used);
        const uint32_t w = size >= 4 ? *(const uint32_t *)body : 0;
        const uint8_t sys[3] = {(uint8_t)(w >> 16), (uint8_t)(w >> 8),
                                (uint8_t)w};
        if (w >> 28 == 0x1) {
          synth_system(y, sys, 3, control->offset);
        }
      }
      else
#endif
          if (control->type == SPA_CONTROL_Midi) {
        len = daw_midi_in_bytes(&y->in, body, size, control->offset, events, 4,
                                y->sx, sizeof y->sx, &used);
        synth_system(y, body, size, control->offset);
      }
      for (size_t i = 0; i < len; i++) {
        if (events[i].kind == DAW_MIDI_NOTE_ON) {
          atomic_store(&y->on_offset, (int)events[i].offset);
          atomic_store(&y->on_pitch, events[i].data1);
          atomic_store(&y->on_status, 0x90 | events[i].channel);
          atomic_fetch_add(&y->ons, 1);
        }
        else if (events[i].kind == DAW_MIDI_SYSEX) {
          atomic_fetch_add(&y->sysex, 1);
          atomic_fetch_add(&y->sx200,
                           sx_is(events[i].data, events[i].len, 200));
          atomic_fetch_add(&y->sx401,
                           sx_is(events[i].data, events[i].len, 401));
        }
        else if (events[i].kind == DAW_MIDI_CC && events[i].data1 == 74) {
          atomic_store(&y->cc_offset, (int)events[i].offset);
          atomic_store(&y->cc_value, (int)(events[i].value * 127.0f + 0.5f));
        }
      }
    }
  }

  pw_filter_queue_buffer(y->port, pw_buf);
}

static const struct pw_filter_events SYNTH_EVENTS = {
    PW_VERSION_FILTER_EVENTS,
    .process = synth_process,
};

static int synth_open(SYNTH *y) {
  pw_init(NULL, NULL);
  y->loop = pw_thread_loop_new("test-synth", NULL);
  pw_thread_loop_lock(y->loop);
  y->context = pw_context_new(pw_thread_loop_get_loop(y->loop), NULL, 0);
  y->core = pw_context_connect(y->context, NULL, 0);

  if (!y->core) {
    pw_thread_loop_unlock(y->loop);
    return 0;
  }

  y->filter = pw_filter_new(y->core, "test-synth",
                            pw_properties_new(PW_KEY_MEDIA_TYPE, "Midi",
                                              PW_KEY_MEDIA_CLASS, "Midi/Bridge",
                                              PW_KEY_NODE_ALWAYS_PROCESS,
                                              "true", NULL));
  static struct spa_hook listener;
  pw_filter_add_listener(y->filter, &listener, &SYNTH_EVENTS, y);
  y->port = pw_filter_add_port(
      y->filter, PW_DIRECTION_INPUT, PW_FILTER_PORT_FLAG_MAP_BUFFERS, 0,
      pw_properties_new(PW_KEY_FORMAT_DSP,
#if PW_CHECK_VERSION(1, 1, 0)
                        "32 bit raw UMP",
#else
                        "8 bit raw midi",
#endif
                        PW_KEY_PORT_NAME, "playback_0", PW_KEY_PORT_ALIAS,
                        "Test Synth:Test Synth MIDI 1", PW_KEY_PORT_PHYSICAL,
                        "true", NULL),
      NULL, 0);
  int ok =
      pw_filter_connect(y->filter, PW_FILTER_FLAG_RT_PROCESS, NULL, 0) >= 0;

  pw_thread_loop_unlock(y->loop);
  return ok && pw_thread_loop_start(y->loop) >= 0;
}

static void synth_close(SYNTH *y) {
  if (!y->loop) {
    return;
  }

  pw_thread_loop_stop(y->loop);
  if (y->filter) {
    pw_filter_destroy(y->filter);
  }

  if (y->core) {
    pw_core_disconnect(y->core);
  }

  pw_context_destroy(y->context);
  pw_thread_loop_destroy(y->loop);
  pw_deinit();
}

/* the cycle sends, when asked, CC 74 at frame 5, a clock at 9, a song
 * position (sixteenth 137) at 11 and a note on at 17 on slot 2, channel
 * 3 */
typedef struct {
  atomic_int send;
  atomic_int send_sx; /* m5: 1 a whole SysEx, then two pieces of one */
} SENDER;

static void on_send_cycle(void *user, float *out, uint32_t frames,
                          const DAW_DRIVER_CYCLE *cycle) {
  SENDER *sender = user;
  daw_rt_guarded = 1;
  memset(out, 0, (size_t)frames * 2 * sizeof(float));

  if (atomic_exchange(&sender->send, 0) && cycle->midi_out &&
      cycle->midi_out_cap >= 4) {
    cycle->midi_out[0] =
        (DAW_DRIVER_MIDI_OUT){5, 2, 3, {0xb2, 74, 100}, 0, NULL};
    cycle->midi_out[1] =
        (DAW_DRIVER_MIDI_OUT){9, 2, 1, {DAW_MIDI_CLOCK}, 0, NULL};
    cycle->midi_out[2] = (DAW_DRIVER_MIDI_OUT){
        11, 2, 3, {DAW_MIDI_SONG_POSITION, 9, 1}, 0, NULL};
    cycle->midi_out[3] =
        (DAW_DRIVER_MIDI_OUT){17, 2, 3, {0x92, 60, 90}, 0, NULL};
    *cycle->n_midi_out = 4;
  }

  /* m5: a 200-byte SysEx whole; then a 401-byte one in two pieces, the
   * engine's way: F0 and 252 data bytes, then the rest and F7 */
  static uint8_t bytes[200];
  static uint8_t buf[401];
  const int sx = atomic_load(&sender->send_sx);

  if (sx && cycle->midi_out && cycle->midi_out_cap >= 1) {
    sx_make(bytes, sizeof bytes);
    sx_make(buf, sizeof buf);
    const uint8_t *at = sx == 1 ? bytes : sx == 2 ? buf : buf + 253;
    const uint32_t len = sx == 1 ? 200 : sx == 2 ? 253 : 401 - 253;

    cycle->midi_out[*cycle->n_midi_out] =
        (DAW_DRIVER_MIDI_OUT){3, 2, 0, {0}, len, at};
    (*cycle->n_midi_out)++;
    atomic_store(&sender->send_sx, sx == 3 ? 0 : sx + 1);
  }

  daw_rt_guarded = 0;
}

static void test_pipewire_midi_out(void) {
  if (!getenv("DAW_TEST_PIPEWIRE")) {
    return;
  }

  static SYNTH y;
  DAW_TEST_ASSERT(synth_open(&y), "a test synth (a Midi/Bridge node)");

  SENDER sender = {0};
  char err[128];
  DAW_DRIVER_CONFIG config = {"ctui-daw-test", 48000,   256,
                              on_send_cycle,   &sender, 0};
  DAW_DRIVER *driver = daw_driver_open("pipewire", &config, err, sizeof(err));

  DAW_TEST_ASSERT(driver != NULL, "the stream opens (%s)", driver ? "" : err);
  if (!driver) {
    synth_close(&y);
    return;
  }

  DAW_DRIVER_PORT ports[DAW_DRIVER_PORTS];
  size_t len = 0;

  for (int i = 0; i < 150 && len == 0; i++) {
    sleep_ms(20);
    len = daw_driver_midi_ports(driver, ports, DAW_DRIVER_PORTS);
  }

  DAW_TEST_ASSERT(len == 1 &&
                      !strcmp(ports[0].name, "Test Synth:Test Synth MIDI 1") &&
                      !strcmp(ports[0].desc, "Test Synth MIDI 1"),
                  "the synth's input listed, by its alias (%zu: \"%s\")", len,
                  len ? ports[0].name : "");
  const char *patch[3] = {NULL, NULL, ports[0].name};
  const int before = atomic_load(&daw_rt_violations);

  daw_driver_midi_patch(driver, patch, 3);
  for (int i = 0; i < 100 && !atomic_load(&y.ons); i++) {
    atomic_store(&sender.send, 1);
    sleep_ms(30);
  }

  DAW_TEST_ASSERT(atomic_load(&y.ons) > 0 && atomic_load(&y.on_pitch) == 60 &&
                      atomic_load(&y.on_status) == 0x92 &&
                      atomic_load(&y.on_offset) == 17,
                  "slot 2's note on reaches it, channel 3, at frame 17 (%d "
                  "ons, offset %d)",
                  atomic_load(&y.ons), atomic_load(&y.on_offset));
  DAW_TEST_ASSERT(atomic_load(&y.cc_offset) == 5 &&
                      atomic_load(&y.cc_value) == 100,
                  "its CC 74 before it, at frame 5 (offset %d, value %d)",
                  atomic_load(&y.cc_offset), atomic_load(&y.cc_value));
  DAW_TEST_ASSERT(atomic_load(&y.clocks) > 0 &&
                      atomic_load(&y.clock_offset) == 9 &&
                      atomic_load(&y.position) == 137,
                  "a clock at frame 9 and a song position (137) reach it too "
                  "(%d clocks, offset %d, position %d)",
                  atomic_load(&y.clocks), atomic_load(&y.clock_offset),
                  atomic_load(&y.position));
  /* m5: SysEx, whole and in pieces across two cycles */
  atomic_store(&sender.send_sx, 1);

  for (int i = 0; i < 100 && atomic_load(&y.sysex) < 2; i++) {
    sleep_ms(20);
  }

  DAW_TEST_ASSERT(atomic_load(&y.sysex) == 2 && atomic_load(&y.sx200) == 1 &&
                      atomic_load(&y.sx401) == 1,
                  "a SysEx whole and one in two pieces reach it, each as it "
                  "was (%d)",
                  atomic_load(&y.sysex));
  /* unpatched: nothing more */
  daw_driver_midi_patch(driver, NULL, 0);
  sleep_ms(100);
  const int onset = atomic_load(&y.ons);

  for (int i = 0; i < 5; i++) {
    atomic_store(&sender.send, 1);
    sleep_ms(30);
  }

  DAW_TEST_ASSERT(atomic_load(&y.ons) == onset, "unpatched: no more reach it");
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "nothing allocated or locked in our cycle");
  daw_driver_close(driver);
  synth_close(&y);
}

/* --- audio in: a microphone of the test's own --------------------------- */

/* a filter playing a constant on each of its two outputs into
 * pw-private.conf's virtual source, daw-test-mic (0.25 left, 0.5 right),
 * so what the driver captures from the mic says which channel it is */
typedef struct {
  struct pw_thread_loop *loop;
  struct pw_context *context;
  struct pw_core *core;
  struct pw_filter *filter;
  void *port[2];
} TONE;

static void tone_process(void *data, struct spa_io_position *position) {
  TONE *tone = data;
  uint32_t duration = position ? (uint32_t)position->clock.duration : 0;

  for (int c = 0; c < 2; c++) {
    float *out = pw_filter_get_dsp_buffer(tone->port[c], duration);
    for (uint32_t i = 0; out && i < duration; i++) {
      out[i] = c ? 0.5f : 0.25f;
    }
  }
}

static const struct pw_filter_events TONE_EVENTS = {
    PW_VERSION_FILTER_EVENTS,
    .process = tone_process,
};

static int tone_open(TONE *tone) {
  pw_init(NULL, NULL);
  tone->loop = pw_thread_loop_new("test-tone", NULL);
  pw_thread_loop_lock(tone->loop);
  tone->context = pw_context_new(pw_thread_loop_get_loop(tone->loop), NULL, 0);
  tone->core = pw_context_connect(tone->context, NULL, 0);

  if (!tone->core) {
    pw_thread_loop_unlock(tone->loop);
    return 0;
  }

  tone->filter = pw_filter_new(
      tone->core, "test-tone",
      pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_NODE_NAME,
                        "test-tone", PW_KEY_NODE_ALWAYS_PROCESS, "true", NULL));
  static struct spa_hook listener;
  pw_filter_add_listener(tone->filter, &listener, &TONE_EVENTS, tone);

  for (int c = 0; c < 2; c++) {
    tone->port[c] = pw_filter_add_port(
        tone->filter, PW_DIRECTION_OUTPUT, PW_FILTER_PORT_FLAG_MAP_BUFFERS, 0,
        pw_properties_new(PW_KEY_FORMAT_DSP, "32 bit float mono audio",
                          PW_KEY_PORT_NAME, c ? "output_FR" : "output_FL",
                          NULL),
        NULL, 0);
  }

  int ok =
      pw_filter_connect(tone->filter, PW_FILTER_FLAG_RT_PROCESS, NULL, 0) >= 0;
  pw_thread_loop_unlock(tone->loop);

  if (!ok || pw_thread_loop_start(tone->loop) < 0) {
    return 0;
  }

  /* into the mic, once its ports are there */
  for (int i = 0; i < 100; i++) {
    sleep_ms(20);
    if (system("pw-link test-tone:output_FL daw-test-mic:input_FL "
               ">/dev/null 2>&1") == 0 &&
        system("pw-link test-tone:output_FR daw-test-mic:input_FR "
               ">/dev/null 2>&1") == 0) {
      return 1;
    }
  }

  return 0;
}

static void tone_close(TONE *tone) {
  if (!tone->loop) {
    return;
  }

  pw_thread_loop_stop(tone->loop);
  if (tone->filter) {
    pw_filter_destroy(tone->filter);
  }

  if (tone->core) {
    pw_core_disconnect(tone->core);
  }

  pw_context_destroy(tone->context);
  pw_thread_loop_destroy(tone->loop);
  pw_deinit();
}

/* the last value each input slot carried, as float bits (-1: silent) */
typedef struct {
  atomic_int last[2];
} CAPTURED;

static void on_capture_cycle(void *user, float *out, uint32_t frames,
                             const DAW_DRIVER_CYCLE *cycle) {
  CAPTURED *cap = user;
  daw_rt_guarded = 1;
  memset(out, 0, (size_t)frames * 2 * sizeof(float));

  for (int k = 0; k < 2; k++) {
    const float *in = cycle->in[k];
    atomic_store(&cap->last[k],
                 in && frames ? (int)(in[frames - 1] * 1000.0f + 0.5f) : -1);
  }

  daw_rt_guarded = 0;
}

/* waits up to 3 s for slot `idx` to carry `value` (thousandths; -1 silent,
 * which an unlinked port's zeroes count as) */
static int wait_slot(CAPTURED *cap, int idx, int value) {
  for (int i = 0; i < 150; i++) {
    int got = atomic_load(&cap->last[idx]);
    if (got == value || (value == -1 && got == 0)) {
      return 1;
    }

    sleep_ms(20);
  }

  return 0;
}

/* whether `pw-link -l` shows our port linked to that one */
static int linked_to(const char *ours, const char *theirs) {
  FILE *file = popen("pw-link -l 2>/dev/null", "r");
  char line[256];
  char from[256] = "";
  int found = 0;

  while (file && fgets(line, sizeof line, file)) {
    line[strcspn(line, "\n")] = '\0';
    if (line[0] != ' ') {
      snprintf(from, sizeof from, "%s", line);
    }

    else if (strcmp(from, ours) == 0 && strstr(line, theirs)) {
      found = 1;
    }
  }

  if (file) {
    pclose(file);
  }

  return found;
}

static void test_pipewire_capture(void) {
  if (!getenv("DAW_TEST_PIPEWIRE")) {
    return;
  }

  TONE tone = {0};
  DAW_TEST_ASSERT(tone_open(&tone), "a test tone into the virtual mic");
  CAPTURED cap;
  atomic_init(&cap.last[0], -2);
  atomic_init(&cap.last[1], -2);
  char err[128];
  DAW_DRIVER_CONFIG config = {"ctui-daw-test",  48000, 256,
                              on_capture_cycle, &cap,  0};
  int before = atomic_load(&daw_rt_violations);
  DAW_DRIVER *driver = daw_driver_open("pipewire", &config, err, sizeof(err));

  DAW_TEST_ASSERT(driver != NULL, "the node opens (%s)", driver ? "" : err);
  if (!driver) {
    tone_close(&tone);
    return;
  }

  int out_linked = 0;
  for (int i = 0; i < 100 && !out_linked; i++) {
    sleep_ms(20);
    out_linked =
        linked_to("ctui-daw-test:output_FL", "daw-test-sink:playback_FL") &&
        linked_to("ctui-daw-test:output_FR", "daw-test-sink:playback_FR");
  }

  DAW_TEST_ASSERT(out_linked, "its outputs link themselves to the sink");

  DAW_DRIVER_SOURCE sources[DAW_DRIVER_SOURCES];
  size_t len = 0;
  const DAW_DRIVER_SOURCE *mic = NULL;

  for (int i = 0; i < 100 && !mic; i++) {
    len = daw_driver_sources(driver, sources, DAW_DRIVER_SOURCES);
    for (size_t k = 0; k < len; k++) {
      if (strcmp(sources[k].name, "daw-test-mic") == 0) {
        mic = &sources[k];
      }
    }

    sleep_ms(20);
  }

  DAW_TEST_ASSERT(mic && mic->channels == 2 &&
                      strcmp(mic->desc, "Test Mic") == 0,
                  "the virtual mic listed: 2 channels, \"Test Mic\" (%zu "
                  "sources)",
                  len);
  DAW_TEST_ASSERT(wait_slot(&cap, 0, -1) && wait_slot(&cap, 1, -1),
                  "nothing patched: the slots silent");

  DAW_DRIVER_PATCH patch[2] = {{"daw-test-mic", 0}, {"daw-test-mic", 1}};
  daw_driver_patch(driver, patch, 2);
  DAW_TEST_ASSERT(wait_slot(&cap, 0, 250) && wait_slot(&cap, 1, 500),
                  "patched 1, 2: slot 0 hears the left (0.25), slot 1 the "
                  "right (0.5) -- %d %d",
                  atomic_load(&cap.last[0]), atomic_load(&cap.last[1]));
  patch[0].channel = 1;
  daw_driver_patch(driver, patch, 1);
  DAW_TEST_ASSERT(wait_slot(&cap, 0, 500) && wait_slot(&cap, 1, -1),
                  "repatched: slot 0 the right, slot 1 unlinked -- %d %d",
                  atomic_load(&cap.last[0]), atomic_load(&cap.last[1]));
  DAW_DRIVER_PATCH gone = {"daw-test-nothing", 0};

  daw_driver_patch(driver, &gone, 1);
  DAW_TEST_ASSERT(wait_slot(&cap, 0, -1),
                  "a source that isn't there: silent, no link");
  daw_driver_patch(driver, patch, 1);
  DAW_TEST_ASSERT(wait_slot(&cap, 0, 500), "back again");
  DAW_DRIVER_INFO info;
  daw_driver_info(driver, &info);
  printf("  latency reported: out %u, in %u frames (quantum %u)\n",
         info.out_latency, info.in_latency[0], info.quantum);
  daw_driver_close(driver);
  tone_close(&tone);
  DAW_TEST_ASSERT(atomic_load(&daw_rt_violations) == before,
                  "nothing allocated or locked in our cycle");
}

int main(void) {
  test_null();
  test_no_pipewire();
  test_pipewire();
  test_pipewire_midi();
  test_pipewire_midi_out();
  test_pipewire_capture();

  return daw_test_summary();
}
