#define _GNU_SOURCE

#include <pipewire/pipewire.h>
#include <spa/node/io.h>
#include <spa/param/audio/format-utils.h>

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "driver.h"
#include "pw_midi.h"

/* The PipeWire driver: one playback pw_stream, interleaved float stereo,
 * process() on PipeWire's realtime data thread (RT_PROCESS; the
 * client.conf's module-rt gets it its priority through rtkit). The
 * session manager links it to the default sink and moves it with it.
 *
 * Not a pw_filter, as notes/daw.md "I/O" first had it: WirePlumber
 * handles every "Stream/..." node as an adapter and wants a node-level
 * format, which a filter's DSP ports don't offer ("no usable format
 * found"), so a filter is left unlinked and never runs -- a filter has
 * to link its ports itself, as JACK clients do. Capture in the same
 * cycle (d4) brings that question back. MIDI in is such a filter
 * (pw_midi.c), linking itself; what it took in a cycle reaches the
 * stream's next one at the same offsets -- the same cycle when the
 * graph runs it first. */

/* what the node asks for while idle: the desktop's quantum, i.e.
 * nothing of its own */
#define PW_IDLE_QUANTUM 1024
#define PW_OPEN_WAIT_S 2

typedef struct {
  DAW_DRIVER_CONFIG cfg;
  struct pw_thread_loop *loop;
  struct pw_context *context;
  struct pw_core *core;
  struct pw_stream *stream;
  struct spa_hook stream_listener;
  PW_MIDI *midi;
  enum pw_stream_state state;
  char error[128];
  struct spa_io_position *position;
  /* the data thread's */
  uint64_t xrun_ns;
  DAW_DRIVER_CYCLE cycle;
  DAW_MIDI_EVENT midi_buf[DAW_DRIVER_MIDI];
  /* published by the data thread */
  atomic_uint rate, quantum, xruns, load_bits;
  atomic_uint_fast64_t cycles;
} PW;

static void on_state(void *data, enum pw_stream_state old,
                     enum pw_stream_state state, const char *error) {
  (void)old;
  PW *p = data;
  p->state = state;
  if (error) {
    snprintf(p->error, sizeof(p->error), "%s", error);
  }
  pw_thread_loop_signal(p->loop, 0);
}

static void on_io(void *data, uint32_t id, void *area, uint32_t size) {
  (void)size;
  if (id == SPA_IO_Position) {
    ((PW *)data)->position = area;
  }
}

static uint64_t ns_now(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

static void on_process(void *data) {
  PW *p = data;
  struct pw_buffer *b = pw_stream_dequeue_buffer(p->stream);
  if (!b) {
    return;
  }
  struct spa_data *d = &b->buffer->datas[0];
  float *out = d->data;
  const uint32_t stride = 2 * sizeof(float);
  uint32_t n = d->maxsize / stride;
  if (b->requested && b->requested < n) {
    n = (uint32_t)b->requested;
  }
  if (!out || n == 0) {
    pw_stream_queue_buffer(p->stream, b);
    return;
  }
  daw_driver_rt_thread();
  const uint64_t t0 = ns_now();
  const struct spa_io_position *pos = p->position;
  uint32_t rate = pos ? pos->clock.rate.denom : p->cfg.rate;
  if (pos && pos->clock.xrun > p->xrun_ns) {
    p->xrun_ns = pos->clock.xrun;
    p->cycle.xruns++;
  }
  p->cycle.n_midi =
      p->midi ? daw_pw_midi_take(p->midi, p->midi_buf, DAW_DRIVER_MIDI) : 0;
  p->cycle.midi = p->midi_buf;
  p->cfg.process(p->cfg.user, out, n, &p->cycle);
  d->chunk->offset = 0;
  d->chunk->stride = (int32_t)stride;
  d->chunk->size = n * stride;
  pw_stream_queue_buffer(p->stream, b);
  rate = rate ? rate : p->cfg.rate;
  p->cycle.load = (float)((double)(ns_now() - t0) * rate / 1e9 / n);
  uint32_t bits;
  memcpy(&bits, &p->cycle.load, sizeof(bits));
  atomic_store_explicit(&p->load_bits, bits, memory_order_relaxed);
  atomic_store_explicit(&p->rate, rate, memory_order_relaxed);
  atomic_store_explicit(&p->quantum, n, memory_order_relaxed);
  atomic_store_explicit(&p->xruns, p->cycle.xruns, memory_order_relaxed);
  atomic_fetch_add_explicit(&p->cycles, 1, memory_order_relaxed);
}

static const struct pw_stream_events EVENTS = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = on_state,
    .io_changed = on_io,
    .process = on_process,
};

static void pw_close(void *d);

static void *pw_open(const DAW_DRIVER_CONFIG *cfg, char *err, size_t errlen) {
  PW *p = calloc(1, sizeof(*p));
  if (!p) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  p->cfg = *cfg;
  pw_init(NULL, NULL);
  p->loop = pw_thread_loop_new("ctui-daw", NULL);
  if (!p->loop) {
    snprintf(err, errlen, "PipeWire: no loop");
    pw_close(p);
    return NULL;
  }
  char latency[32], rate[32];
  snprintf(latency, sizeof(latency), "%u/%u", PW_IDLE_QUANTUM, cfg->rate);
  snprintf(rate, sizeof(rate), "1/%u", cfg->rate);
  struct pw_properties *props = pw_properties_new(
      PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Playback",
      PW_KEY_MEDIA_ROLE, "Production", PW_KEY_NODE_NAME, cfg->name,
      PW_KEY_NODE_LATENCY, latency, PW_KEY_NODE_RATE, rate, NULL);
  uint8_t pod[1024];
  struct spa_pod_builder bld = SPA_POD_BUILDER_INIT(pod, sizeof(pod));
  struct spa_audio_info_raw info = {
      .format = SPA_AUDIO_FORMAT_F32,
      .rate = cfg->rate,
      .channels = 2,
      .position = {SPA_AUDIO_CHANNEL_FL, SPA_AUDIO_CHANNEL_FR},
  };
  const struct spa_pod *params[1] = {
      spa_format_audio_raw_build(&bld, SPA_PARAM_EnumFormat, &info)};
  pw_thread_loop_lock(p->loop);
  p->context = pw_context_new(pw_thread_loop_get_loop(p->loop), NULL, 0);
  p->core = p->context ? pw_context_connect(p->context, NULL, 0) : NULL;
  if (!p->core) {
    pw_thread_loop_unlock(p->loop);
    pw_properties_free(props);
    snprintf(err, errlen, "PipeWire: no connection");
    pw_close(p);
    return NULL;
  }
  p->stream = pw_stream_new(p->core, cfg->name, props);
  if (p->stream) {
    pw_stream_add_listener(p->stream, &p->stream_listener, &EVENTS, p);
  }
  if (cfg->midi_in) {
    p->midi = daw_pw_midi_new(p->core, cfg->name); /* none: no MIDI in */
  }
  if (!p->stream ||
      pw_stream_connect(p->stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
                        PW_STREAM_FLAG_AUTOCONNECT |
                            PW_STREAM_FLAG_MAP_BUFFERS |
                            PW_STREAM_FLAG_RT_PROCESS,
                        params, 1) < 0 ||
      pw_thread_loop_start(p->loop) < 0) {
    pw_thread_loop_unlock(p->loop);
    snprintf(err, errlen, "PipeWire: no stream");
    pw_close(p);
    return NULL;
  }
  /* up (paused until it's linked), or refused */
  while (p->state == PW_STREAM_STATE_CONNECTING ||
         p->state == PW_STREAM_STATE_UNCONNECTED) {
    if (pw_thread_loop_timed_wait(p->loop, PW_OPEN_WAIT_S) != 0) {
      break;
    }
  }
  enum pw_stream_state st = p->state;
  pw_thread_loop_unlock(p->loop);
  if (st != PW_STREAM_STATE_PAUSED && st != PW_STREAM_STATE_STREAMING) {
    snprintf(err, errlen, "PipeWire: %s",
             p->error[0] ? p->error : "no connection");
    pw_close(p);
    return NULL;
  }
  return p;
}

static void pw_close(void *d) {
  PW *p = d;
  if (p->loop) {
    pw_thread_loop_stop(p->loop);
  }
  daw_pw_midi_free(p->midi);
  if (p->stream) {
    pw_stream_destroy(p->stream);
  }
  if (p->core) {
    pw_core_disconnect(p->core);
  }
  if (p->context) {
    pw_context_destroy(p->context);
  }
  if (p->loop) {
    pw_thread_loop_destroy(p->loop);
  }
  free(p);
  pw_deinit();
}

static void pw_active(void *d, int active) {
  PW *p = d;
  char latency[32];
  snprintf(latency, sizeof(latency), "%u/%u",
           active ? p->cfg.quantum : PW_IDLE_QUANTUM, p->cfg.rate);
  const struct spa_dict_item items[] = {{PW_KEY_NODE_LATENCY, latency}};
  const struct spa_dict dict = SPA_DICT_INIT_ARRAY(items);
  pw_thread_loop_lock(p->loop);
  pw_stream_update_properties(p->stream, &dict);
  pw_thread_loop_unlock(p->loop);
}

static void pw_info(void *d, DAW_DRIVER_INFO *info) {
  PW *p = d;
  uint32_t bits = atomic_load_explicit(&p->load_bits, memory_order_relaxed);
  info->rate = atomic_load_explicit(&p->rate, memory_order_relaxed);
  info->quantum = atomic_load_explicit(&p->quantum, memory_order_relaxed);
  info->xruns = atomic_load_explicit(&p->xruns, memory_order_relaxed);
  info->cycles = atomic_load_explicit(&p->cycles, memory_order_relaxed);
  memcpy(&info->load, &bits, sizeof(info->load));
}

static void pw_midi_inputs(void *d, char *buf, size_t len) {
  PW *p = d;
  if (!p->midi) {
    return;
  }
  pw_thread_loop_lock(p->loop);
  daw_pw_midi_names(p->midi, buf, len);
  pw_thread_loop_unlock(p->loop);
}

const DAW_DRIVER_KIND daw_driver_pipewire = {pw_open, pw_close, pw_active,
                                             pw_info, pw_midi_inputs};
