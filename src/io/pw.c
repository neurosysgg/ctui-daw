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
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000u + (uint64_t)ts.tv_nsec;
}

/* gcc -O2 sees spa_pod_builder_pad()'s 8-byte zeroes copied for up to 7
 * bytes of padding as out of bounds: SPA's header, not ours (the tests'
 * keyboard says the same) */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Warray-bounds"
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wstringop-overread"
#endif
/* slot k's messages of this cycle into its port's buffer (none: an empty
 * sequence, so what's linked hears nothing again) */
static void midi_write(PW *p, int k, uint32_t frames) {
  struct pw_buffer *b =
      p->midi_out[k] ? pw_filter_dequeue_buffer(p->midi_out[k]) : NULL;
  if (!b) {
    return;
  }
  struct spa_data *d = &b->buffer->datas[0];
  if (!d->data) {
    pw_filter_queue_buffer(p->midi_out[k], b);
    return;
  }
  struct spa_pod_builder bld;
  struct spa_pod_frame f;
  spa_pod_builder_init(&bld, d->data, d->maxsize);
  spa_pod_builder_push_sequence(&bld, &f, 0);
  for (uint32_t i = 0; i < p->n_mout; i++) {
    const DAW_DRIVER_MIDI_OUT *m = &p->mout[i];
    if (m->slot != k) {
      continue;
    }
    const uint32_t at = m->offset < frames ? m->offset : frames - 1;
    if (m->len == 0 && m->sx && m->sx_len) { /* a SysEx's piece (m5) */
#if PW_CHECK_VERSION(1, 1, 0)
      uint32_t w[2 * ((DAW_MIDI_SYSEX_PIECE + 5) / 6 + 1)];
      const size_t nw =
          daw_midi_sysex_ump(m->sx, m->sx_len, w, sizeof w / sizeof w[0]);
      for (size_t j = 0; j < nw; j += 2) {
        spa_pod_builder_control(&bld, at, SPA_CONTROL_UMP);
        spa_pod_builder_bytes(&bld, &w[j], 2 * sizeof w[0]);
      }
#else
      spa_pod_builder_control(&bld, at, SPA_CONTROL_Midi);
      spa_pod_builder_bytes(&bld, m->sx, m->sx_len);
#endif
      continue;
    }
    if (m->len == 0 || m->len > 3) {
      continue;
    }
#if PW_CHECK_VERSION(1, 1, 0)
    /* a MIDI 1.0 packet, group 0: channel voice, or the clock's */
    const uint32_t w = daw_midi_ump_word(m->b, m->len);
    if (!w) {
      continue;
    }
    spa_pod_builder_control(&bld, at, SPA_CONTROL_UMP);
    spa_pod_builder_bytes(&bld, &w, sizeof w);
#else
    spa_pod_builder_control(&bld, at, SPA_CONTROL_Midi);
    spa_pod_builder_bytes(&bld, m->b, m->len);
#endif
  }
  spa_pod_builder_pop(&bld, &f);
  d->chunk->offset = 0;
  d->chunk->size = bld.state.offset;
  d->chunk->stride = 1;
  pw_filter_queue_buffer(p->midi_out[k], b);
}
#pragma GCC diagnostic pop

static void on_process(void *data, struct spa_io_position *pos) {
  PW *p = data;
  const uint32_t n = pos ? (uint32_t)pos->clock.duration : 0;
  if (n == 0) {
    return;
  }
  float *l = pw_filter_get_dsp_buffer(p->out[0], n);
  float *r = pw_filter_get_dsp_buffer(p->out[1], n);
  if (n > PW_MAX_FRAMES) {
    if (l) {
      memset(l, 0, n * sizeof(float));
    }
    if (r) {
      memset(r, 0, n * sizeof(float));
    }
    return;
  }
  daw_driver_rt_thread();
  const uint64_t t0 = ns_now();
  uint32_t rate = pos->clock.rate.denom;
  if (pos->clock.xrun > p->xrun_ns) {
    p->xrun_ns = pos->clock.xrun;
    p->cycle.xruns++;
  }
  for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
    p->cycle.in[k] = pw_filter_get_dsp_buffer(p->in[k], n);
  }
  p->cycle.n_midi =
      p->midi ? daw_pw_midi_take(p->midi, p->midi_buf, DAW_DRIVER_MIDI,
                                 p->sx_buf, sizeof p->sx_buf)
              : 0;
  p->cycle.midi = p->midi_buf;
  p->n_mout = 0;
  p->cycle.midi_out = p->mout;
  p->cycle.midi_out_cap = DAW_DRIVER_MIDI;
  p->cycle.n_midi_out = &p->n_mout;
  p->cfg.process(p->cfg.user, p->buf, n, &p->cycle);
  for (int k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
    midi_write(p, k, n);
  }
  for (uint32_t i = 0; i < n; i++) {
    if (l) {
      l[i] = p->buf[2 * i];
    }
    if (r) {
      r[i] = p->buf[2 * i + 1];
    }
  }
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

/* --- the loop thread: the links --------------------------------------------
 */

static NODE *node_by_name(PW *p, const char *name) {
  for (int i = 0; i < p->n_nodes; i++) {
    if (strcmp(p->nodes[i].name, name) == 0) {
      return &p->nodes[i];
    }
  }
  return NULL;
}

/* node's ports of a direction in their order, the first max the
 * registry showed; how many. Only a source's outputs and a sink's inputs
 * are asked for, so a sink's monitor ports never come up (a virtual
 * source's outputs are monitor ports: they count) */
static int node_ports(PW *p, uint32_t node, int out, const PORT **ports,
                      int max) {
  int n = 0;
  for (int i = 0; i < p->n_ports && n < max; i++) {
    const PORT *q = &p->ports[i];
    if (q->node != node || q->out != out || q->midi) {
      continue;
    }
    int at = n++;
    while (at > 0 && ports[at - 1]->index > q->index) {
      ports[at] = ports[at - 1];
      at--;
    }
    ports[at] = q;
  }
  return n;
}

/* our own port by name; SPA_ID_INVALID until the registry shows it */
static uint32_t own_port(PW *p, uint32_t self, const char *name) {
  for (int i = 0; i < p->n_ports; i++) {
    if (p->ports[i].node == self && strcmp(p->ports[i].name, name) == 0) {
      return p->ports[i].id;
    }
  }
  return SPA_ID_INVALID;
}

static NODE *the_sink(PW *p) {
  NODE *n = p->default_sink[0] ? node_by_name(p, p->default_sink) : NULL;
  for (int i = 0; !(n && n->sink) && i < p->n_nodes; i++) {
    n = p->nodes[i].sink ? &p->nodes[i] : NULL;
  }
  return n && n->sink ? n : NULL;
}

/* the sink port our channel (FL, FR) plays into: its own channel, else
 * a mono one, else by place */
static const PORT *sink_port(const PORT **ports, int n, int right) {
  const char *want = right ? "FR" : "FL";
  for (int i = 0; i < n; i++) {
    if (strcmp(ports[i]->channel, want) == 0) {
      return ports[i];
    }
  }
  for (int i = 0; i < n; i++) {
    if (strcmp(ports[i]->channel, "MONO") == 0) {
      return ports[i];
    }
  }
  return n ? ports[right && n > 1 ? 1 : 0] : NULL;
}

/* a hardware MIDI input a MIDI Out may send to: an input port of a
 * physical or bridge node's, not ours, not Midi Through (it would come
 * back in) */
static int midi_dest(const PW *p, const PORT *q, uint32_t self) {
  const NODE *n = NULL;
  for (int i = 0; i < p->n_nodes && !n; i++) {
    n = p->nodes[i].id == q->node ? &p->nodes[i] : NULL;
  }
  return q->midi && !q->out && q->node != self &&
         (q->physical || (n && n->bridge)) && !strstr(q->alias, "Midi Through");
}

/* the hardware MIDI input by its alias; NULL not there now */
static const PORT *midi_port(PW *p, uint32_t self, const char *alias) {
  for (int i = 0; i < p->n_ports; i++) {
    if (midi_dest(p, &p->ports[i], self) &&
        strcmp(p->ports[i].alias, alias) == 0) {
      return &p->ports[i];
    }
  }
  return NULL;
}

typedef struct {
  uint32_t from, to;
} WANT;

static int wanted(const WANT *w, int n, uint32_t from, uint32_t to) {
  for (int i = 0; i < n; i++) {
    if (w[i].from == from && w[i].to == to) {
      return 1;
    }
  }
  return 0;
}

static void link_make(PW *p, uint32_t from, uint32_t to) {
  const PORT *a = NULL, *b = NULL;
  for (int i = 0; i < p->n_ports; i++) {
    if (p->ports[i].id == from) {
      a = &p->ports[i];
    } else if (p->ports[i].id == to) {
      b = &p->ports[i];
    }
  }
  if (!a || !b || p->n_links >= MAX_LINKS) {
    return;
  }
  char on[16], op[16], in[16], ip[16];
  snprintf(on, sizeof on, "%u", a->node);
  snprintf(op, sizeof op, "%u", a->id);
  snprintf(in, sizeof in, "%u", b->node);
  snprintf(ip, sizeof ip, "%u", b->id);
  struct pw_properties *props =
      pw_properties_new(PW_KEY_LINK_OUTPUT_NODE, on, PW_KEY_LINK_OUTPUT_PORT,
                        op, PW_KEY_LINK_INPUT_NODE, in, PW_KEY_LINK_INPUT_PORT,
                        ip, PW_KEY_OBJECT_LINGER, "false", NULL);
  struct pw_proxy *proxy =
      pw_core_create_object(p->core, "link-factory", PW_TYPE_INTERFACE_Link,
                            PW_VERSION_LINK, &props->dict, 0);
  pw_properties_free(props);
  if (proxy) {
    p->links[p->n_links++] = (LINK){from, to, proxy};
  }
}

/* the links as they should be now: made where missing, dropped where no
 * longer wanted */
static void sync_links(PW *p) {
  if (!p->filter) {
    return;
  }
  const uint32_t self = pw_filter_get_node_id(p->filter);
  WANT want[MAX_LINKS];
  int n_want = 0;
  if (self != SPA_ID_INVALID) {
    const NODE *sink = the_sink(p);
    const PORT *sp[64];
    int n_sp = sink ? node_ports(p, sink->id, 0, sp, 64) : 0;
    for (int ch = 0; ch < 2 && n_sp; ch++) {
      const PORT *to = sink_port(sp, n_sp, ch);
      uint32_t from = own_port(p, self, ch ? "output_FR" : "output_FL");
      if (to && from != SPA_ID_INVALID) {
        want[n_want++] = (WANT){from, to->id};
      }
    }
    for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
      const NODE *src =
          p->patch[k].name[0] ? node_by_name(p, p->patch[k].name) : NULL;
      const PORT *cp[DAW_DRIVER_CHANNELS];
      int n_cp = src && src->source
                     ? node_ports(p, src->id, 1, cp, DAW_DRIVER_CHANNELS)
                     : 0;
      char name[16];
      snprintf(name, sizeof name, "input_%d", k + 1);
      uint32_t to = own_port(p, self, name);
      if (p->patch[k].channel < (uint32_t)n_cp && to != SPA_ID_INVALID) {
        want[n_want++] = (WANT){cp[p->patch[k].channel]->id, to};
      }
    }
    for (int k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
      const PORT *to =
          p->midi_patch[k][0] ? midi_port(p, self, p->midi_patch[k]) : NULL;
      char name[16];
      snprintf(name, sizeof name, "midi_out_%d", k + 1);
      const uint32_t from = own_port(p, self, name);
      if (to && from != SPA_ID_INVALID) {
        want[n_want++] = (WANT){from, to->id};
      }
    }
  }
  for (int i = 0; i < p->n_links;) {
    if (!wanted(want, n_want, p->links[i].from, p->links[i].to)) {
      pw_proxy_destroy(p->links[i].proxy);
      p->links[i] = p->links[--p->n_links];
    } else {
      i++;
    }
  }
  for (int i = 0; i < n_want; i++) {
    int have = 0;
    for (int k = 0; k < p->n_links && !have; k++) {
      have = p->links[k].from == want[i].from && p->links[k].to == want[i].to;
    }
    if (!have) {
      link_make(p, want[i].from, want[i].to);
    }
  }
}

/* default.audio.sink's (and .source's) value: {"name":"alsa_output..."} */
static void sink_from_json(char *out, size_t cap, const char *v) {
  out[0] = '\0';
  const char *k = v ? strstr(v, "\"name\"") : NULL;
  const char *q = k ? strchr(k + 6, '"') : NULL;
  if (!q) {
    return;
  }
  q++;
  size_t n = 0;
  while (q[n] && q[n] != '"' && n + 1 < cap) {
    n++;
  }
  memcpy(out, q, n);
  out[n] = '\0';
}

static int on_property(void *data, uint32_t subject, const char *key,
                       const char *type, const char *value) {
  (void)subject;
  (void)type;
  PW *p = data;
  if (!key || strcmp(key, "default.audio.sink") == 0) {
    sink_from_json(p->default_sink, sizeof p->default_sink, key ? value : NULL);
    sync_links(p);
  }
  if (!key || strcmp(key, "default.audio.source") == 0) {
    sink_from_json(p->default_source, sizeof p->default_source,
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
  PW *p = data;
  if (!props) {
    return;
  }
  if (strcmp(type, PW_TYPE_INTERFACE_Metadata) == 0) {
    const char *name = spa_dict_lookup(props, PW_KEY_METADATA_NAME);
    if (!p->metadata && name && strcmp(name, "default") == 0) {
      p->metadata =
          pw_registry_bind(p->registry, id, type, PW_VERSION_METADATA, 0);
      if (p->metadata) {
        pw_metadata_add_listener(p->metadata, &p->metadata_listener, &METADATA,
                                 p);
      }
    }
    return;
  }
  if (strcmp(type, PW_TYPE_INTERFACE_Node) == 0 && p->n_nodes < MAX_NODES) {
    const char *cls = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
    const char *name = spa_dict_lookup(props, PW_KEY_NODE_NAME);
    const char *desc = spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION);
    if (!name) {
      return;
    }
    NODE *n = &p->nodes[p->n_nodes++];
    n->id = id;
    n->sink = is_class(cls, "Audio/Sink");
    n->source = is_class(cls, "Audio/Source");
    n->bridge = cls && strcmp(cls, "Midi/Bridge") == 0;
    snprintf(n->name, sizeof n->name, "%s", name);
    snprintf(n->desc, sizeof n->desc, "%s", desc ? desc : name);
  } else if (strcmp(type, PW_TYPE_INTERFACE_Port) == 0 &&
             p->n_ports < MAX_PORTS) {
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
    PORT *q = &p->ports[p->n_ports++];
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
  } else {
    return;
  }
  sync_links(p);
}

static void on_global_remove(void *data, uint32_t id) {
  PW *p = data;
  for (int i = 0; i < p->n_nodes; i++) {
    if (p->nodes[i].id == id) {
      p->nodes[i] = p->nodes[--p->n_nodes];
      return;
    }
  }
  for (int i = 0; i < p->n_ports; i++) {
    if (p->ports[i].id == id) {
      p->ports[i] = p->ports[--p->n_ports];
      break;
    }
  }
  /* a link with a port of it went with it: its proxy goes too */
  for (int i = 0; i < p->n_links;) {
    if (p->links[i].from == id || p->links[i].to == id) {
      pw_proxy_destroy(p->links[i].proxy);
      p->links[i] = p->links[--p->n_links];
    } else {
      i++;
    }
  }
  sync_links(p);
}

static const struct pw_registry_events REGISTRY = {
    PW_VERSION_REGISTRY_EVENTS,
    .global = on_global,
    .global_remove = on_global_remove,
};

static void on_state(void *data, enum pw_filter_state old,
                     enum pw_filter_state state, const char *error) {
  (void)old;
  PW *p = data;
  p->state = state;
  if (error) {
    snprintf(p->error, sizeof(p->error), "%s", error);
  }
  if (state == PW_FILTER_STATE_PAUSED || state == PW_FILTER_STATE_STREAMING) {
    sync_links(p); /* its node id is known now */
  }
  pw_thread_loop_signal(p->loop, 0);
}

/* the latency the graph tells a port: the capture side's on an input
 * (how long ago its frames left the source), the playback side's on an
 * output (how long until they reach the sink). A filter keeps Latency to
 * itself unless it says CUSTOM_LATENCY (then it passes none of its own
 * on, which an endpoint has no use for) */
static void on_param(void *data, void *port_data, uint32_t id,
                     const struct spa_pod *param) {
  (void)data;
  PORTDATA *pd = port_data;
  if (!pd || id != SPA_PARAM_Latency || !param) {
    return;
  }
  struct spa_latency_info info;
  if (spa_latency_parse(param, &info) < 0) {
    return;
  }
  if (pd->out ? info.direction == SPA_DIRECTION_INPUT
              : info.direction == SPA_DIRECTION_OUTPUT) {
    pd->lat = info;
    pd->has_lat = 1;
  }
}

static const struct pw_filter_events FILTER = {
    PW_VERSION_FILTER_EVENTS,
    .state_changed = on_state,
    .param_changed = on_param,
    .process = on_process,
};

/* --- the driver ----------------------------------------------------------- */

static void pw_close(void *d);

static PORTDATA *add_port(PW *p, int out, int slot, const char *name,
                          const char *channel) {
  struct pw_properties *props =
      pw_properties_new(PW_KEY_FORMAT_DSP, "32 bit float mono audio",
                        PW_KEY_PORT_NAME, name, NULL);
  if (channel) {
    pw_properties_set(props, PW_KEY_AUDIO_CHANNEL, channel);
  }
  PORTDATA *pd = pw_filter_add_port(
      p->filter, out ? PW_DIRECTION_OUTPUT : PW_DIRECTION_INPUT,
      PW_FILTER_PORT_FLAG_MAP_BUFFERS, sizeof(PORTDATA), props, NULL, 0);
  if (pd) {
    pd->out = out;
    pd->slot = slot;
  }
  return pd;
}

static void *pw_open(const DAW_DRIVER_CONFIG *cfg, char *err, size_t errlen) {
  PW *p = calloc(1, sizeof(*p));
  if (p) {
    p->buf = calloc((size_t)PW_MAX_FRAMES * 2, sizeof(float));
  }
  if (!p || !p->buf) {
    free(p);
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
  pw_thread_loop_lock(p->loop);
  p->context = pw_context_new(pw_thread_loop_get_loop(p->loop), NULL, 0);
  p->core = p->context ? pw_context_connect(p->context, NULL, 0) : NULL;
  if (!p->core) {
    pw_thread_loop_unlock(p->loop);
    snprintf(err, errlen, "PipeWire: no connection");
    pw_close(p);
    return NULL;
  }
  p->filter = pw_filter_new(
      p->core, cfg->name,
      pw_properties_new(
          PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Duplex",
          PW_KEY_MEDIA_ROLE, "Production", PW_KEY_NODE_NAME, cfg->name,
          PW_KEY_NODE_DESCRIPTION, cfg->name, PW_KEY_NODE_LATENCY, latency,
          PW_KEY_NODE_RATE, rate, PW_KEY_NODE_ALWAYS_PROCESS, "true", NULL));
  int ports = p->filter != NULL;
  if (p->filter) {
    pw_filter_add_listener(p->filter, &p->filter_listener, &FILTER, p);
    p->out[0] = add_port(p, 1, 0, "output_FL", "FL");
    p->out[1] = add_port(p, 1, 1, "output_FR", "FR");
    ports = p->out[0] && p->out[1];
    for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
      char name[16];
      snprintf(name, sizeof name, "input_%d", k + 1);
      p->in[k] = add_port(p, 0, k, name, NULL);
      ports = ports && p->in[k];
    }
    for (int k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
      char name[16];
      snprintf(name, sizeof name, "midi_out_%d", k + 1);
      p->midi_out[k] = pw_filter_add_port(
          p->filter, PW_DIRECTION_OUTPUT, PW_FILTER_PORT_FLAG_MAP_BUFFERS, 0,
          pw_properties_new(PW_KEY_FORMAT_DSP,
#if PW_CHECK_VERSION(1, 1, 0)
                            "32 bit raw UMP",
#else
                            "8 bit raw midi",
#endif
                            PW_KEY_PORT_NAME, name, NULL),
          NULL, 0);
      ports = ports && p->midi_out[k];
    }
  }
  if (cfg->midi_in) {
    p->midi = daw_pw_midi_new(p->core, cfg->name); /* none: no MIDI in */
  }
  if (!ports ||
      pw_filter_connect(
          p->filter, PW_FILTER_FLAG_RT_PROCESS | PW_FILTER_FLAG_CUSTOM_LATENCY,
          NULL, 0) < 0 ||
      pw_thread_loop_start(p->loop) < 0) {
    pw_thread_loop_unlock(p->loop);
    snprintf(err, errlen, "PipeWire: no node");
    pw_close(p);
    return NULL;
  }
  p->registry = pw_core_get_registry(p->core, PW_VERSION_REGISTRY, 0);
  if (p->registry) {
    pw_registry_add_listener(p->registry, &p->registry_listener, &REGISTRY, p);
  }
  /* up (paused until it's linked), or refused */
  while (p->state == PW_FILTER_STATE_CONNECTING ||
         p->state == PW_FILTER_STATE_UNCONNECTED) {
    if (pw_thread_loop_timed_wait(p->loop, PW_OPEN_WAIT_S) != 0) {
      break;
    }
  }
  enum pw_filter_state st = p->state;
  pw_thread_loop_unlock(p->loop);
  if (st != PW_FILTER_STATE_PAUSED && st != PW_FILTER_STATE_STREAMING) {
    snprintf(err, errlen, "PipeWire: %s",
             p->error[0] ? p->error
                         : "no connection (is it running? --driver null runs "
                           "without sound)");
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
  for (int i = 0; i < p->n_links; i++) {
    pw_proxy_destroy(p->links[i].proxy);
  }
  if (p->metadata) {
    pw_proxy_destroy((struct pw_proxy *)p->metadata);
  }
  if (p->registry) {
    pw_proxy_destroy((struct pw_proxy *)p->registry);
  }
  if (p->filter) {
    pw_filter_destroy(p->filter);
  }
  /* after the filter: the data loop runs on past the stop above, and its
   * on_process reads this */
  daw_pw_midi_free(p->midi);
  p->midi = NULL;
  if (p->core) {
    pw_core_disconnect(p->core);
  }
  if (p->context) {
    pw_context_destroy(p->context);
  }
  if (p->loop) {
    pw_thread_loop_destroy(p->loop);
  }
  free(p->buf);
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
  pw_filter_update_properties(p->filter, NULL, &dict);
  pw_thread_loop_unlock(p->loop);
}

/* a reported latency in frames at quantum and rate */
static uint32_t frames_of(const PORTDATA *pd, uint32_t quantum, uint32_t rate) {
  if (!pd || !pd->has_lat) {
    return 0;
  }
  double f = (double)pd->lat.min_quantum * quantum + (double)pd->lat.min_rate +
             (double)pd->lat.min_ns * rate / 1e9;
  return f > 0 ? (uint32_t)(f + 0.5) : 0;
}

static void pw_info(void *d, DAW_DRIVER_INFO *info) {
  PW *p = d;
  memset(info, 0, sizeof(*info));
  uint32_t bits = atomic_load_explicit(&p->load_bits, memory_order_relaxed);
  info->rate = atomic_load_explicit(&p->rate, memory_order_relaxed);
  info->quantum = atomic_load_explicit(&p->quantum, memory_order_relaxed);
  info->xruns = atomic_load_explicit(&p->xruns, memory_order_relaxed);
  info->cycles = atomic_load_explicit(&p->cycles, memory_order_relaxed);
  memcpy(&info->load, &bits, sizeof(info->load));
  const uint32_t q = info->quantum ? info->quantum : PW_IDLE_QUANTUM;
  const uint32_t rate = info->rate ? info->rate : p->cfg.rate;
  pw_thread_loop_lock(p->loop);
  uint32_t a = frames_of(p->out[0], q, rate), b = frames_of(p->out[1], q, rate);
  info->out_latency = a > b ? a : b;
  for (int k = 0; k < DAW_DRIVER_INPUTS; k++) {
    info->in_latency[k] =
        p->patch[k].name[0] ? frames_of(p->in[k], q, rate) : 0;
  }
  if (p->state == PW_FILTER_STATE_ERROR) {
    snprintf(info->state, sizeof info->state, "error: %.80s", p->error);
  } else {
    snprintf(info->state, sizeof info->state, "%s, %d links",
             pw_filter_state_as_string(p->state), p->n_links);
  }
  pw_thread_loop_unlock(p->loop);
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

static size_t pw_sources(void *d, DAW_DRIVER_SOURCE *out, size_t max) {
  PW *p = d;
  size_t n = 0;
  pw_thread_loop_lock(p->loop);
  const uint32_t self = pw_filter_get_node_id(p->filter);
  for (int i = 0; i < p->n_nodes && n < max; i++) {
    const NODE *nd = &p->nodes[i];
    const PORT *cp[DAW_DRIVER_CHANNELS];
    int ch = nd->source && nd->id != self
                 ? node_ports(p, nd->id, 1, cp, DAW_DRIVER_CHANNELS)
                 : 0;
    if (ch > 0) {
      snprintf(out[n].name, sizeof out[n].name, "%s", nd->name);
      snprintf(out[n].desc, sizeof out[n].desc, "%s", nd->desc);
      out[n].channels = (uint32_t)ch;
      out[n].is_default = strcmp(nd->name, p->default_source) == 0;
      n++;
    }
  }
  pw_thread_loop_unlock(p->loop);
  return n;
}

static void pw_patch(void *d, const DAW_DRIVER_PATCH *patch, size_t n) {
  PW *p = d;
  pw_thread_loop_lock(p->loop);
  memset(p->patch, 0, sizeof p->patch);
  for (size_t k = 0; k < n && k < DAW_DRIVER_INPUTS; k++) {
    p->patch[k] = patch[k];
  }
  sync_links(p);
  pw_thread_loop_unlock(p->loop);
}

static size_t pw_midi_ports(void *d, DAW_DRIVER_PORT *out, size_t max) {
  PW *p = d;
  size_t n = 0;
  pw_thread_loop_lock(p->loop);
  const uint32_t self = pw_filter_get_node_id(p->filter);
  for (int i = 0; i < p->n_ports && n < max; i++) {
    const PORT *q = &p->ports[i];
    if (!midi_dest(p, q, self)) {
      continue;
    }
    snprintf(out[n].name, sizeof out[n].name, "%s", q->alias);
    /* "TD-3:TD-3 MIDI 1": past the device's name */
    const char *c = strchr(q->alias, ':');
    snprintf(out[n].desc, sizeof out[n].desc, "%s",
             c && c[1] ? c + 1 : q->alias);
    n++;
  }
  pw_thread_loop_unlock(p->loop);
  return n;
}

static void pw_midi_patch(void *d, const char *const *names, size_t n) {
  PW *p = d;
  pw_thread_loop_lock(p->loop);
  for (size_t k = 0; k < DAW_DRIVER_MIDI_OUTS; k++) {
    snprintf(p->midi_patch[k], sizeof p->midi_patch[k], "%s",
             k < n && names[k] ? names[k] : "");
  }
  sync_links(p);
  pw_thread_loop_unlock(p->loop);
}

/* a live pool's worker (driver.h): made by module-rt's thread utils
 * (the context's), which make realtime only threads they made -- by
 * their thread id, which rtkit takes, recorded as the thread starts --
 * at its default priority, the data loop's (rtkit when the process may
 * not set it itself). Joined with pthread_join: the record goes with the
 * context. */
static struct spa_thread_utils *utils(PW *p) {
  return pw_context_get_object(p->context, SPA_TYPE_INTERFACE_ThreadUtils);
}

static int pw_thread(void *v, pthread_t *t, void *(*fn)(void *), void *arg) {
  PW *p = v;
  pw_thread_loop_lock(p->loop);
  struct spa_thread_utils *u = utils(p);
  struct spa_thread *st = u ? spa_thread_utils_create(u, NULL, fn, arg) : NULL;
  pw_thread_loop_unlock(p->loop);
  if (!u) {
    return pthread_create(t, NULL, fn, arg);
  }
  if (!st) {
    return -1;
  }
  *t = (pthread_t)st;
  return 0;
}

/* asked only: module-rt asks rtkit from a thread of its own, and its
 * answer is 0 also when rtkit refuses (its burst limit: 25 requests in
 * 20 s a user) -- driver.c reads what the thread became */
static void pw_realtime(void *v, pthread_t t) {
  PW *p = v;
  pw_thread_loop_lock(p->loop);
  struct spa_thread_utils *u = utils(p);
  if (u) {
    spa_thread_utils_acquire_rt(u, (struct spa_thread *)t, -1);
  }
  pw_thread_loop_unlock(p->loop);
}

static size_t pw_midi_sources(void *d, DAW_DRIVER_PORT *out, size_t max) {
  PW *p = d;
  size_t n = 0;
  pw_thread_loop_lock(p->loop);
  if (p->midi) {
    daw_pw_midi_sources(p->midi, out, max, &n);
  }
  pw_thread_loop_unlock(p->loop);
  return n;
}

static void pw_midi_in_patch(void *d, const char *const *names, size_t n) {
  PW *p = d;
  pw_thread_loop_lock(p->loop);
  if (p->midi) {
    daw_pw_midi_patch(p->midi, names, n);
  }
  pw_thread_loop_unlock(p->loop);
}

const DAW_DRIVER_KIND daw_driver_pipewire = {
    pw_open,         pw_close,      pw_active,     pw_info,
    pw_midi_inputs,  pw_sources,    pw_patch,      pw_thread,
    pw_realtime,     pw_midi_ports, pw_midi_patch, pw_midi_sources,
    pw_midi_in_patch};
