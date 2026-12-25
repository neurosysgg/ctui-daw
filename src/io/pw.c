#define _GNU_SOURCE

#include <spa/utils/hook.h>

#include <pipewire/extensions/metadata.h>
#include <pipewire/filter.h>
#include <pipewire/pipewire.h>
#include <spa/control/control.h>
#include <spa/param/latency-utils.h>
#include <spa/pod/builder.h>
#include <spa/support/thread.h>

#include <pthread.h>

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "driver.h"
#include "pw_midi.h"

/* The PipeWire driver: one node, a pw_filter with two output ports (FL,
 * FR) and DAW_DRIVER_INPUTS mono input ports, process() on PipeWire's
 * realtime data thread (RT_PROCESS; the client.conf's module-rt gets it
 * its priority through rtkit). What it plays and what it captures are
 * the same cycle's: duplex, as notes/daw.md "I/O" asked for (d4).
 *
 * WirePlumber links no filter: it handles every "Stream/..." node as an
 * adapter wanting a node-level format, which DSP ports don't offer (d1
 * found it, and played through a pw_stream until d4). So the node links
 * itself, JACK-style, from the registry: its outputs to the default
 * sink's playback ports (the "default" metadata's default.audio.sink,
 * followed when it changes; without one, the first sink), its inputs
 * to the source channels the patch names, each link made and dropped as
 * ports come and go. MIDI in is a filter of its own doing the same
 * (pw_midi.c); what it took in a cycle reaches the next cycle here at
 * the same offsets -- the same cycle when the graph runs it first.
 *
 * MIDI out (m4a) is this node's: DAW_DRIVER_MIDI_OUTS MIDI output ports,
 * each linked to the hardware port the MIDI patch names (by its alias),
 * written in the cycle the process made them, at their frames -- what's
 * linked after us in the graph takes them in the same cycle. UMP from
 * PipeWire 1.1 (MIDI 1.0 channel voice packets), bytes before.
 *
 * DSP ports carry the graph's rate: node.rate asks for the project's,
 * and a graph held at another one (allowed-rates) plays the engine at
 * the wrong speed -- the info's rate shows it. */

/* what the node asks for while idle: the desktop's quantum, i.e.
 * nothing of its own */
#define PW_IDLE_QUANTUM 1024u
#define PW_OPEN_WAIT_S 2
/* the most frames a cycle may have (PipeWire's clock.max-quantum is
 * 8192); a longer one plays silence */
#define PW_MAX_FRAMES 16384
#define MAX_NODES 256
#define MAX_PORTS 1024
#define MAX_LINKS (2 + DAW_DRIVER_INPUTS + DAW_DRIVER_MIDI_OUTS)

typedef struct {
  uint32_t id;
  int sink, source, bridge; /* bridge: media.class Midi/Bridge */
  char name[128], desc[96];
} NODE;

/* an audio port the registry showed (DSP: mono float), or a MIDI one */
typedef struct {
  uint32_t id, node;
  uint32_t index; /* port.id: its place among its node's */
  int out, midi, physical;
  char name[64], channel[16];
  char alias[96]; /* a MIDI port's */
} PORT;

typedef struct {
  uint32_t from, to; /* port ids */
  struct pw_proxy *proxy;
} LINK;

/* each port's own data (pw_filter_add_port's): which one it is, and the
 * latency the graph reported to it (the loop thread's) */
typedef struct {
  int out, slot;
  struct spa_latency_info lat;
  int has_lat;
} PORTDATA;

typedef struct {
  DAW_DRIVER_CONFIG cfg;
  struct pw_thread_loop *loop;
  struct pw_context *context;
  struct pw_core *core;
  struct pw_filter *filter;
  struct spa_hook filter_listener;
  struct pw_registry *registry;
  struct spa_hook registry_listener;
  struct pw_metadata *metadata;
  struct spa_hook metadata_listener;
  PW_MIDI *midi;
  PORTDATA *out[2];
  PORTDATA *in[DAW_DRIVER_INPUTS];
  void *midi_out[DAW_DRIVER_MIDI_OUTS];
  enum pw_filter_state state;
  char error[128];
  /* the loop thread's: what the registry showed, the links made, the
   * default sink, the patch */
  NODE nodes[MAX_NODES];
  int n_nodes;
  PORT ports[MAX_PORTS];
  int n_ports;
  LINK links[MAX_LINKS];
  int n_links;
  char default_sink[128], default_source[128];
  DAW_DRIVER_PATCH patch[DAW_DRIVER_INPUTS];
  char midi_patch[DAW_DRIVER_MIDI_OUTS][96];
  /* the data thread's */
  uint64_t xrun_ns;
  DAW_DRIVER_CYCLE cycle;
  DAW_MIDI_EVENT midi_buf[DAW_DRIVER_MIDI];
  uint8_t sx_buf[2 * DAW_MIDI_SYSEX_MAX]; /* the cycle's SysEx bytes (m5) */
  DAW_DRIVER_MIDI_OUT mout[DAW_DRIVER_MIDI];
  uint32_t n_mout;
  float *buf; /* PW_MAX_FRAMES interleaved stereo */
  /* published by the data thread */
  atomic_uint rate, quantum, xruns, load_bits;
  atomic_uint_fast64_t cycles;
} PW;

/* --- the data thread ------------------------------------------------------ */

static uint64_t ns_now(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000000000u + (uint64_t)now.tv_nsec;
}

/* gcc -O2 sees spa_pod_builder_pad()'s 8-byte zeroes copied for up to 7
 * bytes of padding as out of bounds: SPA's header, not ours (the tests'
 * keyboard says the same) */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wstringop-overread"
#endif
/* slot `idx`'s messages of this cycle into its port's buffer (none: an empty
 * sequence, so what's linked hears nothing again) */
static void midi_write(PW *pw, int idx, uint32_t frames) {
  struct pw_buffer *pw_buf =
      pw->midi_out[idx] ? pw_filter_dequeue_buffer(pw->midi_out[idx]) : NULL;
  if (!pw_buf) {
    return;
  }

  struct spa_data *data = &pw_buf->buffer->datas[0];
  if (!data->data) {
    pw_filter_queue_buffer(pw->midi_out[idx], pw_buf);
    return;
  }

  struct spa_pod_builder builder;
  struct spa_pod_frame frame;

  spa_pod_builder_init(&builder, data->data, data->maxsize);
  spa_pod_builder_push_sequence(&builder, &frame, 0);

  for (uint32_t i = 0; i < pw->n_mout; i++) {
    const DAW_DRIVER_MIDI_OUT *midi_out = &pw->mout[i];
    if (midi_out->slot != idx) {
      continue;
    }

    const uint32_t at =
        midi_out->offset < frames ? midi_out->offset : frames - 1;
    if (midi_out->len == 0 && midi_out->sx && midi_out->sx_len) {
      /* a SysEx's piece (m5) */
#if PW_CHECK_VERSION(1, 1, 0)
      uint32_t w[2 * ((DAW_MIDI_SYSEX_PIECE + 5) / 6 + 1)];
      const size_t wanted = daw_midi_sysex_ump(midi_out->sx, midi_out->sx_len,
                                               w, sizeof w / sizeof w[0]);

      for (size_t j = 0; j < wanted; j += 2) {
        spa_pod_builder_control(&builder, at, SPA_CONTROL_UMP);
        spa_pod_builder_bytes(&builder, &w[j], 2 * sizeof w[0]);
      }
#else
      spa_pod_builder_control(&builder, at, SPA_CONTROL_Midi);
      spa_pod_builder_bytes(&builder, midi_out->sx, midi_out->sx_len);
#endif
      continue;
    }

    if (midi_out->len == 0 || midi_out->len > 3) {
      continue;
    }
#if PW_CHECK_VERSION(1, 1, 0)
    /* a MIDI 1.0 packet, group 0: channel voice, or the clock's */
    const uint32_t w = daw_midi_ump_word(midi_out->b, midi_out->len);
    if (!w) {
      continue;
    }

    spa_pod_builder_control(&builder, at, SPA_CONTROL_UMP);
    spa_pod_builder_bytes(&builder, &w, sizeof w);
#else
    spa_pod_builder_control(&builder, at, SPA_CONTROL_Midi);
    spa_pod_builder_bytes(&builder, midi_out->b, midi_out->len);
#endif
  }

  spa_pod_builder_pop(&builder, &frame);
  data->chunk->offset = 0;
  data->chunk->size = builder.state.offset;
  data->chunk->stride = 1;
  pw_filter_queue_buffer(pw->midi_out[idx], pw_buf);
}
#pragma GCC diagnostic pop

static void on_process(void *data, struct spa_io_position *pos) {
  PW *pw = data;
  const uint32_t duration = pos ? (uint32_t)pos->clock.duration : 0;

  if (duration == 0) {
    return;
  }

  float *l = pw_filter_get_dsp_buffer(pw->out[0], duration);
  float *r = pw_filter_get_dsp_buffer(pw->out[1], duration);

  if (duration > PW_MAX_FRAMES) {
    if (l) {
      memset(l, 0, duration * sizeof(float));
    }

    if (r) {
      memset(r, 0, duration * sizeof(float));
    }

    return;
  }

  daw_driver_rt_thread();
  const uint64_t start = ns_now();
  uint32_t rate = pos->clock.rate.denom;

  if (pos->clock.xrun > pw->xrun_ns) {
    pw->xrun_ns = pos->clock.xrun;
    pw->cycle.xruns++;
  }

  for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
    pw->cycle.in[k] = pw_filter_get_dsp_buffer(pw->in[k], duration);
  }

  pw->cycle.n_midi =
      pw->midi ? daw_pw_midi_take(pw->midi, pw->midi_buf, DAW_DRIVER_MIDI,
                                  pw->sx_buf, sizeof pw->sx_buf)
               : 0;
  pw->cycle.midi = pw->midi_buf;
  pw->n_mout = 0;
  pw->cycle.midi_out = pw->mout;
  pw->cycle.midi_out_cap = DAW_DRIVER_MIDI;
  pw->cycle.n_midi_out = &pw->n_mout;
  pw->cfg.process(pw->cfg.user, pw->buf, duration, &pw->cycle);

  for (int k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
    midi_write(pw, k, duration);
  }

  for (uint32_t i = 0; i < duration; i++) {
    if (l) {
      l[i] = pw->buf[2 * i];
    }

    if (r) {
      r[i] = pw->buf[2 * i + 1];
    }
  }

  rate = rate ? rate : pw->cfg.rate;
  pw->cycle.load = (float)((double)(ns_now() - start) * rate / 1e9 / duration);
  uint32_t bits;
  memcpy(&bits, &pw->cycle.load, sizeof(bits));
  atomic_store_explicit(&pw->load_bits, bits, memory_order_relaxed);
  atomic_store_explicit(&pw->rate, rate, memory_order_relaxed);
  atomic_store_explicit(&pw->quantum, duration, memory_order_relaxed);
  atomic_store_explicit(&pw->xruns, pw->cycle.xruns, memory_order_relaxed);
  atomic_fetch_add_explicit(&pw->cycles, 1, memory_order_relaxed);
}

/* --- the loop thread: the links --------------------------------------------
 */

static NODE *node_by_name(PW *pw, const char *name) {
  for (int i = 0; i < pw->n_nodes; i++) {
    if (strcmp(pw->nodes[i].name, name) == 0) {
      return &pw->nodes[i];
    }
  }

  return NULL;
}

/* node's ports of a direction in their order, the first max the
 * registry showed; how many. Only a source's outputs and a sink's inputs
 * are asked for, so a sink's monitor ports never come up (a virtual
 * source's outputs are monitor ports: they count) */
static int node_ports(PW *pw, uint32_t node, int out, const PORT **ports,
                      int max) {
  int count = 0;
  for (int i = 0; i < pw->n_ports && count < max; i++) {
    const PORT *q = &pw->ports[i];
    if (q->node != node || q->out != out || q->midi) {
      continue;
    }

    int at = count++;
    while (at > 0 && ports[at - 1]->index > q->index) {
      ports[at] = ports[at - 1];
      at--;
    }

    ports[at] = q;
  }

  return count;
}

/* our own port by name; SPA_ID_INVALID until the registry shows it */
static uint32_t own_port(PW *pw, uint32_t self, const char *name) {
  for (int i = 0; i < pw->n_ports; i++) {
    if (pw->ports[i].node == self && strcmp(pw->ports[i].name, name) == 0) {
      return pw->ports[i].id;
    }
  }

  return SPA_ID_INVALID;
}

static NODE *the_sink(PW *pw) {
  NODE *node = pw->default_sink[0] ? node_by_name(pw, pw->default_sink) : NULL;
  for (int i = 0; !(node && node->sink) && i < pw->n_nodes; i++) {
    node = pw->nodes[i].sink ? &pw->nodes[i] : NULL;
  }

  return node && node->sink ? node : NULL;
}

/* the sink port our channel (FL, FR) plays into: its own channel, else
 * a mono one, else by place */
static const PORT *sink_port(const PORT **ports, int count, int right) {
  const char *want = right ? "FR" : "FL";
  for (int i = 0; i < count; i++) {
    if (strcmp(ports[i]->channel, want) == 0) {
      return ports[i];
    }
  }

  for (int i = 0; i < count; i++) {
    if (strcmp(ports[i]->channel, "MONO") == 0) {
      return ports[i];
    }
  }

  return count ? ports[right && count > 1 ? 1 : 0] : NULL;
}

/* a hardware MIDI input a MIDI Out may send to: an input port of a
 * physical or bridge node's, not ours, not Midi Through (it would come
 * back in) */
static int midi_dest(const PW *pw, const PORT *q, uint32_t self) {
  const NODE *node = NULL;
  for (int i = 0; i < pw->n_nodes && !node; i++) {
    node = pw->nodes[i].id == q->node ? &pw->nodes[i] : NULL;
  }

  return q->midi && !q->out && q->node != self &&
         (q->physical || (node && node->bridge)) &&
         !strstr(q->alias, "Midi Through");
}

/* the hardware MIDI input by its alias; NULL not there now */
static const PORT *midi_port(PW *pw, uint32_t self, const char *alias) {
  for (int i = 0; i < pw->n_ports; i++) {
    if (midi_dest(pw, &pw->ports[i], self) &&
        strcmp(pw->ports[i].alias, alias) == 0) {
      return &pw->ports[i];
    }
  }

  return NULL;
}

typedef struct {
  uint32_t from, to;
} WANT;

static int wanted(const WANT *w, int count, uint32_t from, uint32_t to) {
  for (int i = 0; i < count; i++) {
    if (w[i].from == from && w[i].to == to) {
      return 1;
    }
  }

  return 0;
}

static void link_make(PW *pw, uint32_t from, uint32_t to) {
  const PORT *a = NULL;
  const PORT *b = NULL;

  for (int i = 0; i < pw->n_ports; i++) {
    if (pw->ports[i].id == from) {
      a = &pw->ports[i];
    }

    else if (pw->ports[i].id == to) {
      b = &pw->ports[i];
    }
  }

  if (!a || !b || pw->n_links >= MAX_LINKS) {
    return;
  }

  char on[16];
  char op[16];
  char in[16];
  char ip[16];

  snprintf(on, sizeof on, "%u", a->node);
  snprintf(op, sizeof op, "%u", a->id);
  snprintf(in, sizeof in, "%u", b->node);
  snprintf(ip, sizeof ip, "%u", b->id);
  struct pw_properties *props =
      pw_properties_new(PW_KEY_LINK_OUTPUT_NODE, on, PW_KEY_LINK_OUTPUT_PORT,
                        op, PW_KEY_LINK_INPUT_NODE, in, PW_KEY_LINK_INPUT_PORT,
                        ip, PW_KEY_OBJECT_LINGER, "false", NULL);
  struct pw_proxy *proxy =
      pw_core_create_object(pw->core, "link-factory", PW_TYPE_INTERFACE_Link,
                            PW_VERSION_LINK, &props->dict, 0);

  pw_properties_free(props);
  if (proxy) {
    pw->links[pw->n_links++] = (LINK){from, to, proxy};
  }
}

/* the links as they should be now: made where missing, dropped where no
 * longer wanted */
static void sync_links(PW *pw) {
  if (!pw->filter) {
    return;
  }

  const uint32_t self = pw_filter_get_node_id(pw->filter);
  WANT want[MAX_LINKS];
  int n_want = 0;

  if (self != SPA_ID_INVALID) {
    const NODE *sink = the_sink(pw);
    const PORT *sp[64];
    int n_sp = sink ? node_ports(pw, sink->id, 0, sp, 64) : 0;

    for (int ch = 0; ch < 2 && n_sp; ch++) {
      const PORT *to = sink_port(sp, n_sp, ch);
      uint32_t from = own_port(pw, self, ch ? "output_FR" : "output_FL");

      if (to && from != SPA_ID_INVALID) {
        want[n_want++] = (WANT){from, to->id};
      }
    }

    for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
      const NODE *src =
          pw->patch[k].name[0] ? node_by_name(pw, pw->patch[k].name) : NULL;
      const PORT *cp[DAW_DRIVER_CHANNELS];
      int n_cp = src && src->source
                     ? node_ports(pw, src->id, 1, cp, DAW_DRIVER_CHANNELS)
                     : 0;
      char name[16];
      snprintf(name, sizeof name, "input_%d", k + 1);
      uint32_t to = own_port(pw, self, name);

      if (pw->patch[k].channel < (uint32_t)n_cp && to != SPA_ID_INVALID) {
        want[n_want++] = (WANT){cp[pw->patch[k].channel]->id, to};
      }
    }

    for (int k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
      const PORT *to =
          pw->midi_patch[k][0] ? midi_port(pw, self, pw->midi_patch[k]) : NULL;
      char name[16];
      snprintf(name, sizeof name, "midi_out_%d", k + 1);
      const uint32_t from = own_port(pw, self, name);

      if (to && from != SPA_ID_INVALID) {
        want[n_want++] = (WANT){from, to->id};
      }
    }
  }

  for (int i = 0; i < pw->n_links;) {
    if (!wanted(want, n_want, pw->links[i].from, pw->links[i].to)) {
      pw_proxy_destroy(pw->links[i].proxy);
      pw->links[i] = pw->links[--pw->n_links];
    }

    else {
      i++;
    }
  }

  for (int i = 0; i < n_want; i++) {
    int have = 0;
    for (int k = 0; k < pw->n_links && !have; k++) {
      have = pw->links[k].from == want[i].from && pw->links[k].to == want[i].to;
    }

    if (!have) {
      link_make(pw, want[i].from, want[i].to);
    }
  }
}

/* default.audio.sink's (and .source's) value: {"name":"alsa_output..."} */
static void sink_from_json(char *out, size_t cap, const char *value) {
  out[0] = '\0';
  const char *key = value ? strstr(value, "\"name\"") : NULL;
  const char *q = key ? strchr(key + 6, '"') : NULL;

  if (!q) {
    return;
  }

  q++;
  size_t count = 0;

  while (q[count] && q[count] != '"' && count + 1 < cap) {
    count++;
  }

  memcpy(out, q, count);
  out[count] = '\0';
}

static int on_property(void *data, uint32_t subject, const char *key,
                       const char *type, const char *value) {
  (void)subject;
  (void)type;
  PW *pw = data;

  if (!key || strcmp(key, "default.audio.sink") == 0) {
    sink_from_json(pw->default_sink, sizeof pw->default_sink,
                   key ? value : NULL);
    sync_links(pw);
  }

  if (!key || strcmp(key, "default.audio.source") == 0) {
    sink_from_json(pw->default_source, sizeof pw->default_source,
                   key ? value : NULL);
  }

  return 0;
}

static const struct pw_metadata_events METADATA = {
    PW_VERSION_METADATA_EVENTS,
    .property = on_property,
};

static int is_class(const char *cls, const char *prefix) {
  return cls && strncmp(cls, prefix, strlen(prefix)) == 0;
}

static void on_global(void *data, uint32_t id, uint32_t perms, const char *type,
                      uint32_t version, const struct spa_dict *props) {
  (void)perms;
  (void)version;
  PW *pw = data;

  if (!props) {
    return;
  }

  if (strcmp(type, PW_TYPE_INTERFACE_Metadata) == 0) {
    const char *name = spa_dict_lookup(props, PW_KEY_METADATA_NAME);
    if (!pw->metadata && name && strcmp(name, "default") == 0) {
      pw->metadata =
          pw_registry_bind(pw->registry, id, type, PW_VERSION_METADATA, 0);
      if (pw->metadata) {
        pw_metadata_add_listener(pw->metadata, &pw->metadata_listener,
                                 &METADATA, pw);
      }
    }

    return;
  }

  if (strcmp(type, PW_TYPE_INTERFACE_Node) == 0 && pw->n_nodes < MAX_NODES) {
    const char *cls = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
    const char *name = spa_dict_lookup(props, PW_KEY_NODE_NAME);
    const char *desc = spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION);

    if (!name) {
      return;
    }

    NODE *node = &pw->nodes[pw->n_nodes++];
    node->id = id;
    node->sink = is_class(cls, "Audio/Sink");
    node->source = is_class(cls, "Audio/Source");
    node->bridge = cls && strcmp(cls, "Midi/Bridge") == 0;
    snprintf(node->name, sizeof node->name, "%s", name);
    snprintf(node->desc, sizeof node->desc, "%s", desc ? desc : name);
  }

  else if (strcmp(type, PW_TYPE_INTERFACE_Port) == 0 &&
           pw->n_ports < MAX_PORTS) {
    const char *nid = spa_dict_lookup(props, PW_KEY_NODE_ID);
    const char *dir = spa_dict_lookup(props, PW_KEY_PORT_DIRECTION);
    const char *dsp = spa_dict_lookup(props, PW_KEY_FORMAT_DSP);
    const char *pid = spa_dict_lookup(props, PW_KEY_PORT_ID);
    const char *name = spa_dict_lookup(props, PW_KEY_PORT_NAME);
    const char *ch = spa_dict_lookup(props, PW_KEY_AUDIO_CHANNEL);
    const char *phys = spa_dict_lookup(props, PW_KEY_PORT_PHYSICAL);
    const char *alias = spa_dict_lookup(props, PW_KEY_PORT_ALIAS);
    const int midi = dsp && (strstr(dsp, "midi") || strstr(dsp, "UMP"));

    if (!nid || !dir || !dsp || (!strstr(dsp, "audio") && !midi)) {
      return;
    }

    PORT *q = &pw->ports[pw->n_ports++];
    memset(q, 0, sizeof *q);
    q->id = id;
    q->node = (uint32_t)strtoul(nid, NULL, 10);
    q->index = pid ? (uint32_t)strtoul(pid, NULL, 10) : id;
    q->out = strcmp(dir, "out") == 0;
    q->midi = midi;
    q->physical = phys && strcmp(phys, "true") == 0;
    snprintf(q->name, sizeof q->name, "%s", name ? name : "");
    snprintf(q->channel, sizeof q->channel, "%s", ch ? ch : "");
    snprintf(q->alias, sizeof q->alias, "%s",
             alias ? alias : (name ? name : "MIDI"));
  }

  else {
    return;
  }

  sync_links(pw);
}

static void on_global_remove(void *data, uint32_t id) {
  PW *pw = data;
  for (int i = 0; i < pw->n_nodes; i++) {
    if (pw->nodes[i].id == id) {
      pw->nodes[i] = pw->nodes[--pw->n_nodes];
      return;
    }
  }

  for (int i = 0; i < pw->n_ports; i++) {
    if (pw->ports[i].id == id) {
      pw->ports[i] = pw->ports[--pw->n_ports];
      break;
    }
  }

  /* a link with a port of it went with it: its proxy goes too */
  for (int i = 0; i < pw->n_links;) {
    if (pw->links[i].from == id || pw->links[i].to == id) {
      pw_proxy_destroy(pw->links[i].proxy);
      pw->links[i] = pw->links[--pw->n_links];
    }

    else {
      i++;
    }
  }

  sync_links(pw);
}

static const struct pw_registry_events REGISTRY = {
    PW_VERSION_REGISTRY_EVENTS,
    .global = on_global,
    .global_remove = on_global_remove,
};

static void on_state(void *data, enum pw_filter_state old,
                     enum pw_filter_state state, const char *error) {
  (void)old;
  PW *pw = data;

  pw->state = state;
  if (error) {
    snprintf(pw->error, sizeof(pw->error), "%s", error);
  }

  if (state == PW_FILTER_STATE_PAUSED || state == PW_FILTER_STATE_STREAMING) {
    sync_links(pw); /* its node id is known now */
  }

  pw_thread_loop_signal(pw->loop, 0);
}

/* the latency the graph tells a port: the capture side's on an input
 * (how long ago its frames left the source), the playback side's on an
 * output (how long until they reach the sink). A filter keeps Latency to
 * itself unless it says CUSTOM_LATENCY (then it passes none of its own
 * on, which an endpoint has no use for) */
static void on_param(void *data, void *port_data, uint32_t id,
                     const struct spa_pod *param) {
  (void)data;
  PORTDATA *portdata = port_data;

  if (!portdata || id != SPA_PARAM_Latency || !param) {
    return;
  }

  struct spa_latency_info info;
  if (spa_latency_parse(param, &info) < 0) {
    return;
  }

  if (portdata->out ? info.direction == SPA_DIRECTION_INPUT
                    : info.direction == SPA_DIRECTION_OUTPUT) {
    portdata->lat = info;
    portdata->has_lat = 1;
  }
}

static const struct pw_filter_events FILTER = {
    PW_VERSION_FILTER_EVENTS,
    .state_changed = on_state,
    .param_changed = on_param,
    .process = on_process,
};

/* --- the driver ----------------------------------------------------------- */

static void pw_close(void *ctx);

static PORTDATA *add_port(PW *pw, int out, int slot, const char *name,
                          const char *channel) {
  struct pw_properties *props =
      pw_properties_new(PW_KEY_FORMAT_DSP, "32 bit float mono audio",
                        PW_KEY_PORT_NAME, name, NULL);
  if (channel) {
    pw_properties_set(props, PW_KEY_AUDIO_CHANNEL, channel);
  }

  PORTDATA *portdata = pw_filter_add_port(
      pw->filter, out ? PW_DIRECTION_OUTPUT : PW_DIRECTION_INPUT,
      PW_FILTER_PORT_FLAG_MAP_BUFFERS, sizeof(PORTDATA), props, NULL, 0);
  if (portdata) {
    portdata->out = out;
    portdata->slot = slot;
  }

  return portdata;
}

static void *pw_open(const DAW_DRIVER_CONFIG *config, char *err,
                     size_t errlen) {
  PW *pw = calloc(1, sizeof(*pw));
  if (pw) {
    pw->buf = calloc((size_t)PW_MAX_FRAMES * 2, sizeof(float));
  }

  if (!pw || !pw->buf) {
    free(pw);
    snprintf(err, errlen, "out of memory");
    return NULL;
  }

  pw->cfg = *config;
  pw_init(NULL, NULL);
  pw->loop = pw_thread_loop_new("ctui-daw", NULL);

  if (!pw->loop) {
    snprintf(err, errlen, "PipeWire: no loop");
    pw_close(pw);
    return NULL;
  }

  char latency[32];
  char rate[32];

  snprintf(latency, sizeof(latency), "%u/%u", PW_IDLE_QUANTUM, config->rate);
  snprintf(rate, sizeof(rate), "1/%u", config->rate);
  pw_thread_loop_lock(pw->loop);
  pw->context = pw_context_new(pw_thread_loop_get_loop(pw->loop), NULL, 0);
  pw->core = pw->context ? pw_context_connect(pw->context, NULL, 0) : NULL;

  if (!pw->core) {
    pw_thread_loop_unlock(pw->loop);
    snprintf(err, errlen, "PipeWire: no connection");
    pw_close(pw);

    return NULL;
  }

  pw->filter = pw_filter_new(
      pw->core, config->name,
      pw_properties_new(
          PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Duplex",
          PW_KEY_MEDIA_ROLE, "Production", PW_KEY_NODE_NAME, config->name,
          PW_KEY_NODE_DESCRIPTION, config->name, PW_KEY_NODE_LATENCY, latency,
          PW_KEY_NODE_RATE, rate, PW_KEY_NODE_ALWAYS_PROCESS, "true", NULL));
  int ports = pw->filter != NULL;

  if (pw->filter) {
    pw_filter_add_listener(pw->filter, &pw->filter_listener, &FILTER, pw);
    pw->out[0] = add_port(pw, 1, 0, "output_FL", "FL");
    pw->out[1] = add_port(pw, 1, 1, "output_FR", "FR");
    ports = pw->out[0] && pw->out[1];

    for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
      char name[16];
      snprintf(name, sizeof name, "input_%d", k + 1);
      pw->in[k] = add_port(pw, 0, k, name, NULL);
      ports = ports && pw->in[k];
    }

    for (int k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
      char name[16];
      snprintf(name, sizeof name, "midi_out_%d", k + 1);
      pw->midi_out[k] = pw_filter_add_port(
          pw->filter, PW_DIRECTION_OUTPUT, PW_FILTER_PORT_FLAG_MAP_BUFFERS, 0,
          pw_properties_new(PW_KEY_FORMAT_DSP,
#if PW_CHECK_VERSION(1, 1, 0)
                            "32 bit raw UMP",
#else
                            "8 bit raw midi",
#endif
                            PW_KEY_PORT_NAME, name, NULL),
          NULL, 0);
      ports = ports && pw->midi_out[k];
    }
  }

  if (config->midi_in) {
    pw->midi = daw_pw_midi_new(pw->core, config->name); /* none: no MIDI in */
  }

  if (!ports ||
      pw_filter_connect(
          pw->filter, PW_FILTER_FLAG_RT_PROCESS | PW_FILTER_FLAG_CUSTOM_LATENCY,
          NULL, 0) < 0 ||
      pw_thread_loop_start(pw->loop) < 0) {
    pw_thread_loop_unlock(pw->loop);
    snprintf(err, errlen, "PipeWire: no node");
    pw_close(pw);

    return NULL;
  }

  pw->registry = pw_core_get_registry(pw->core, PW_VERSION_REGISTRY, 0);
  if (pw->registry) {
    pw_registry_add_listener(pw->registry, &pw->registry_listener, &REGISTRY,
                             pw);
  }

  /* up (paused until it's linked), or refused */
  while (pw->state == PW_FILTER_STATE_CONNECTING ||
         pw->state == PW_FILTER_STATE_UNCONNECTED) {
    if (pw_thread_loop_timed_wait(pw->loop, PW_OPEN_WAIT_S) != 0) {
      break;
    }
  }

  enum pw_filter_state st = pw->state;
  pw_thread_loop_unlock(pw->loop);

  if (st != PW_FILTER_STATE_PAUSED && st != PW_FILTER_STATE_STREAMING) {
    snprintf(err, errlen, "PipeWire: %s",
             pw->error[0] ? pw->error
                          : "no connection (is it running? --driver null runs "
                            "without sound)");
    pw_close(pw);
    return NULL;
  }

  return pw;
}

static void pw_close(void *ctx) {
  PW *pw = ctx;
  if (pw->loop) {
    pw_thread_loop_stop(pw->loop);
  }

  for (int i = 0; i < pw->n_links; i++) {
    pw_proxy_destroy(pw->links[i].proxy);
  }

  if (pw->metadata) {
    pw_proxy_destroy((struct pw_proxy *)pw->metadata);
  }

  if (pw->registry) {
    pw_proxy_destroy((struct pw_proxy *)pw->registry);
  }

  if (pw->filter) {
    pw_filter_destroy(pw->filter);
  }

  /* after the filter: the data loop runs on past the stop above, and its
   * on_process reads this */
  daw_pw_midi_free(pw->midi);
  pw->midi = NULL;

  if (pw->core) {
    pw_core_disconnect(pw->core);
  }

  if (pw->context) {
    pw_context_destroy(pw->context);
  }

  if (pw->loop) {
    pw_thread_loop_destroy(pw->loop);
  }

  free(pw->buf);
  free(pw);
  pw_deinit();
}

static void pw_active(void *ctx, int active) {
  PW *pw = ctx;
  char latency[32];
  snprintf(latency, sizeof(latency), "%u/%u",
           active ? pw->cfg.quantum : PW_IDLE_QUANTUM, pw->cfg.rate);
  const struct spa_dict_item items[] = {{PW_KEY_NODE_LATENCY, latency}};
  const struct spa_dict dict = SPA_DICT_INIT_ARRAY(items);

  pw_thread_loop_lock(pw->loop);
  pw_filter_update_properties(pw->filter, NULL, &dict);
  pw_thread_loop_unlock(pw->loop);
}

/* a reported latency in frames at quantum and rate */
static uint32_t frames_of(const PORTDATA *portdata, uint32_t quantum,
                          uint32_t rate) {
  if (!portdata || !portdata->has_lat) {
    return 0;
  }

  double f = (double)portdata->lat.min_quantum * quantum +
             (double)portdata->lat.min_rate +
             (double)portdata->lat.min_ns * rate / 1e9;
  return f > 0 ? (uint32_t)(f + 0.5) : 0;
}

static void pw_info(void *ctx, DAW_DRIVER_INFO *info) {
  PW *pw = ctx;
  memset(info, 0, sizeof(*info));
  uint32_t bits = atomic_load_explicit(&pw->load_bits, memory_order_relaxed);

  info->rate = atomic_load_explicit(&pw->rate, memory_order_relaxed);
  info->quantum = atomic_load_explicit(&pw->quantum, memory_order_relaxed);
  info->xruns = atomic_load_explicit(&pw->xruns, memory_order_relaxed);
  info->cycles = atomic_load_explicit(&pw->cycles, memory_order_relaxed);
  memcpy(&info->load, &bits, sizeof(info->load));
  const uint32_t q = info->quantum ? info->quantum : PW_IDLE_QUANTUM;
  const uint32_t rate = info->rate ? info->rate : pw->cfg.rate;
  pw_thread_loop_lock(pw->loop);
  uint32_t a = frames_of(pw->out[0], q, rate);
  uint32_t b = frames_of(pw->out[1], q, rate);

  info->out_latency = a > b ? a : b;
  for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
    info->in_latency[k] =
        pw->patch[k].name[0] ? frames_of(pw->in[k], q, rate) : 0;
  }

  if (pw->state == PW_FILTER_STATE_ERROR) {
    snprintf(info->state, sizeof info->state, "error: %.80s", pw->error);
  }

  else {
    snprintf(info->state, sizeof info->state, "%s, %d links",
             pw_filter_state_as_string(pw->state), pw->n_links);
  }

  pw_thread_loop_unlock(pw->loop);
}

static void pw_midi_inputs(void *ctx, char *buf, size_t len) {
  PW *pw = ctx;
  if (!pw->midi) {
    return;
  }

  pw_thread_loop_lock(pw->loop);
  daw_pw_midi_names(pw->midi, buf, len);
  pw_thread_loop_unlock(pw->loop);
}

static size_t pw_sources(void *ctx, DAW_DRIVER_SOURCE *out, size_t max) {
  PW *pw = ctx;
  size_t count = 0;
  pw_thread_loop_lock(pw->loop);
  const uint32_t self = pw_filter_get_node_id(pw->filter);

  for (int i = 0; i < pw->n_nodes && count < max; i++) {
    const NODE *node = &pw->nodes[i];
    const PORT *cp[DAW_DRIVER_CHANNELS];
    int ch = node->source && node->id != self
                 ? node_ports(pw, node->id, 1, cp, DAW_DRIVER_CHANNELS)
                 : 0;

    if (ch > 0) {
      snprintf(out[count].name, sizeof out[count].name, "%s", node->name);
      snprintf(out[count].desc, sizeof out[count].desc, "%s", node->desc);
      out[count].channels = (uint32_t)ch;
      out[count].is_default = strcmp(node->name, pw->default_source) == 0;
      count++;
    }
  }

  pw_thread_loop_unlock(pw->loop);
  return count;
}

static void pw_patch(void *ctx, const DAW_DRIVER_PATCH *patch, size_t count) {
  PW *pw = ctx;
  pw_thread_loop_lock(pw->loop);
  memset(pw->patch, 0, sizeof pw->patch);

  for (size_t k = 0; k < count && k < DAW_DRIVER_INPUTS; k++) {
    pw->patch[k] = patch[k];
  }

  sync_links(pw);
  pw_thread_loop_unlock(pw->loop);
}

static size_t pw_midi_ports(void *ctx, DAW_DRIVER_PORT *out, size_t max) {
  PW *pw = ctx;
  size_t count = 0;
  pw_thread_loop_lock(pw->loop);
  const uint32_t self = pw_filter_get_node_id(pw->filter);

  for (int i = 0; i < pw->n_ports && count < max; i++) {
    const PORT *q = &pw->ports[i];
    if (!midi_dest(pw, q, self)) {
      continue;
    }

    snprintf(out[count].name, sizeof out[count].name, "%s", q->alias);
    /* "TD-3:TD-3 MIDI 1": past the device's name */
    const char *cur = strchr(q->alias, ':');

    snprintf(out[count].desc, sizeof out[count].desc, "%s",
             cur && cur[1] ? cur + 1 : q->alias);
    count++;
  }

  pw_thread_loop_unlock(pw->loop);
  return count;
}

static void pw_midi_patch(void *ctx, const char *const *names, size_t count) {
  PW *pw = ctx;
  pw_thread_loop_lock(pw->loop);

  for (size_t k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
    snprintf(pw->midi_patch[k], sizeof pw->midi_patch[k], "%s",
             k < count && names[k] ? names[k] : "");
  }

  sync_links(pw);
  pw_thread_loop_unlock(pw->loop);
}

/* a live pool's worker (driver.h): made by module-rt's thread utils
 * (the context's), which make realtime only threads they made -- by
 * their thread id, which rtkit takes, recorded as the thread starts --
 * at its default priority, the data loop's (rtkit when the process may
 * not set it itself). Joined with pthread_join: the record goes with the
 * context. */
static struct spa_thread_utils *utils(PW *pw) {
  return pw_context_get_object(pw->context, SPA_TYPE_INTERFACE_ThreadUtils);
}

static int pw_thread(void *data, pthread_t *pthread, void *(*fn)(void *),
                     void *arg) {
  PW *pw = data;
  pw_thread_loop_lock(pw->loop);
  struct spa_thread_utils *thread_utils = utils(pw);
  struct spa_thread *st =
      thread_utils ? spa_thread_utils_create(thread_utils, NULL, fn, arg)
                   : NULL;

  pw_thread_loop_unlock(pw->loop);
  if (!thread_utils) {
    return pthread_create(pthread, NULL, fn, arg);
  }

  if (!st) {
    return -1;
  }

  *pthread = (pthread_t)st;
  return 0;
}

/* asked only: module-rt asks rtkit from a thread of its own, and its
 * answer is 0 also when rtkit refuses (its burst limit: 25 requests in
 * 20 s a user) -- driver.c reads what the thread became */
static void pw_realtime(void *data, pthread_t pthread) {
  PW *pw = data;
  pw_thread_loop_lock(pw->loop);
  struct spa_thread_utils *thread_utils = utils(pw);

  if (thread_utils) {
    spa_thread_utils_acquire_rt(thread_utils, (struct spa_thread *)pthread, -1);
  }

  pw_thread_loop_unlock(pw->loop);
}

static size_t pw_midi_sources(void *ctx, DAW_DRIVER_PORT *out, size_t max) {
  PW *pw = ctx;
  size_t len = 0;

  pw_thread_loop_lock(pw->loop);
  if (pw->midi) {
    daw_pw_midi_sources(pw->midi, out, max, &len);
  }

  pw_thread_loop_unlock(pw->loop);
  return len;
}

static void pw_midi_in_patch(void *ctx, const char *const *names,
                             size_t count) {
  PW *pw = ctx;
  pw_thread_loop_lock(pw->loop);

  if (pw->midi) {
    daw_pw_midi_patch(pw->midi, names, count);
  }

  pw_thread_loop_unlock(pw->loop);
}

const DAW_DRIVER_KIND daw_driver_pipewire = {
    pw_open,         pw_close,      pw_active,     pw_info,
    pw_midi_inputs,  pw_sources,    pw_patch,      pw_thread,
    pw_realtime,     pw_midi_ports, pw_midi_patch, pw_midi_sources,
    pw_midi_in_patch};
