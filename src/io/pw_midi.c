#define _GNU_SOURCE

#include "pw_midi.h"

#include <pipewire/filter.h>
#include <spa/control/control.h>
#include <spa/pod/iter.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/ring.h"

#define MIDI_RING 1024     /* events between two takes */
#define SX_RING (1u << 18) /* SysEx bytes between two takes */
#define MAX_NODES 128
#define MAX_PORTS 512
#define MAX_LINKS 32

typedef struct {
  uint32_t id;
  int bridge; /* media.class Midi/Bridge */
  int server; /* Bluetooth MIDI's own endpoint: bluez_midi.server (the
               * registry's props lack its api.bluez5.role) */
  char desc[64];
} NODE;

typedef struct {
  uint32_t id, node;
  int out, midi, physical;
  char alias[96];
  char name[64]; /* the port's own name: the filter's "midi_in_3" */
} PORT;

/* the filter's ports: what no slot names (0), then the slots' (m3) */
#define SLOTS (DAW_MIDI_IN_SLOTS + 1)

typedef struct {
  uint32_t from; /* the source port's id */
  int to;        /* the filter's port it goes to: 0, or a slot's */
  struct pw_proxy *proxy;
} LINK;

struct PW_MIDI {
  struct pw_core *core;
  struct pw_registry *registry;
  struct spa_hook registry_listener;
  struct pw_filter *filter;
  struct spa_hook filter_listener;
  void *port[SLOTS];
  /* the loop thread's: what the registry showed */
  NODE nodes[MAX_NODES];
  int n_nodes;
  PORT ports[MAX_PORTS];
  int n_ports;
  LINK links[MAX_LINKS];
  int n_links;
  char patch[DAW_MIDI_IN_SLOTS][96]; /* the slots' ports, by alias */
  /* the data thread's: a port's decoding (running status, the SysEx
   * being assembled), the SysEx ended in a buffer's control; the events
   * and their SysEx bytes, in order, for the stream's cycle */
  DAW_MIDI_IN in[SLOTS];
  uint8_t sx[DAW_MIDI_SYSEX_MAX];
  DAW_RING ring;
  DAW_RING sx_ring;
};

/* --- the data thread: what came in -------------------------------------- */

/* what came on the filter's port k: each event tagged with it */
static void take_port(PW_MIDI *m, int k) {
  struct pw_buffer *b =
      m->port[k] ? pw_filter_dequeue_buffer(m->port[k]) : NULL;
  if (!b) {
    return;
  }
  struct spa_data *d = &b->buffer->datas[0];
  struct spa_pod *pod =
      d->data ? spa_pod_from_data(d->data, d->maxsize, d->chunk->offset,
                                  d->chunk->size)
              : NULL;
  if (pod && spa_pod_is_sequence(pod)) {
    struct spa_pod_control *c;
    SPA_POD_SEQUENCE_FOREACH((struct spa_pod_sequence *)pod, c) {
      DAW_MIDI_EVENT ev[16];
      size_t n = 0, used = 0;
      const void *body = SPA_POD_BODY(&c->value);
      uint32_t size = SPA_POD_BODY_SIZE(&c->value);
#if PW_CHECK_VERSION(1, 1, 0)
      if (c->type == SPA_CONTROL_UMP) {
        n = daw_midi_in_ump(&m->in[k], body, size / 4, c->offset, ev, 16, m->sx,
                            sizeof m->sx, &used);
      } else
#endif
          if (c->type == SPA_CONTROL_Midi) {
        n = daw_midi_in_bytes(&m->in[k], body, size, c->offset, ev, 16, m->sx,
                              sizeof m->sx, &used);
      }
      for (size_t i = 0; i < n; i++) {
        ev[i].port = (uint8_t)k;
        if (ev[i].kind == DAW_MIDI_SYSEX) {
          /* its bytes beside it, the event its count (no room: dropped) */
          if (daw_ring_space(&m->sx_ring) < ev[i].len ||
              daw_ring_space(&m->ring) == 0) {
            continue;
          }
          for (uint32_t j = 0; j < ev[i].len; j++) {
            daw_ring_push(&m->sx_ring, &ev[i].data[j]);
          }
          ev[i].data = NULL;
        }
        daw_ring_push(&m->ring, &ev[i]); /* full: dropped */
      }
    }
  }
  pw_filter_queue_buffer(m->port[k], b);
}

static void on_process(void *data, struct spa_io_position *position) {
  (void)position;
  PW_MIDI *m = data;
  for (int k = 0; k < SLOTS; k++) {
    take_port(m, k);
  }
}

uint32_t daw_pw_midi_take(PW_MIDI *m, DAW_MIDI_EVENT *out, uint32_t max,
                          uint8_t *sx, size_t cap) {
  uint32_t n = 0;
  size_t used = 0;
  const DAW_MIDI_EVENT *ev;
  while (n < max && (ev = daw_ring_peek(&m->ring))) {
    if (ev->kind == DAW_MIDI_SYSEX && used + ev->len > cap) {
      break; /* the next cycle's */
    }
    out[n] = *ev;
    if (ev->kind == DAW_MIDI_SYSEX) {
      for (uint32_t j = 0; j < ev->len; j++) {
        sx[used + j] = *(const uint8_t *)daw_ring_peek(&m->sx_ring);
        daw_ring_pop(&m->sx_ring);
      }
      out[n].data = sx + used;
      used += ev->len;
    }
    daw_ring_pop(&m->ring);
    n++;
  }
  return n;
}

/* --- the loop thread: the links ---------------------------------------- */

static NODE *node(PW_MIDI *m, uint32_t id) {
  for (int i = 0; i < m->n_nodes; i++) {
    if (m->nodes[i].id == id) {
      return &m->nodes[i];
    }
  }
  return NULL;
}

/* the link from a source port; -1 none */
static int link_of(const PW_MIDI *m, uint32_t from) {
  for (int i = 0; i < m->n_links; i++) {
    if (m->links[i].from == from) {
      return i;
    }
  }
  return -1;
}

/* the filter's port a source goes to: the slot naming it, else 0 */
static int slot_for(const PW_MIDI *m, const PORT *p) {
  for (int k = 0; k < DAW_MIDI_IN_SLOTS; k++) {
    if (m->patch[k][0] && !strcmp(m->patch[k], p->alias)) {
      return k + 1;
    }
  }
  return 0;
}

static void port_name(int k, char *buf, size_t len) {
  if (k) {
    snprintf(buf, len, "midi_in_%d", k);
  } else {
    snprintf(buf, len, "midi_in");
  }
}

static int source(PW_MIDI *m, const PORT *p, uint32_t self) {
  const NODE *n = node(m, p->node);
  return p->out && p->midi && p->node != self &&
         (p->physical || (n && n->bridge)) && !strstr(p->alias, "Midi Through");
}

/* every source linked to the filter's port its slot says (a link to
 * another undone first), once the filter's own ports are known */
static void link_all(PW_MIDI *m) {
  uint32_t self = pw_filter_get_node_id(m->filter), in[SLOTS];
  if (self == SPA_ID_INVALID) {
    return;
  }
  for (int k = 0; k < SLOTS; k++) {
    char want[32];
    port_name(k, want, sizeof want);
    in[k] = SPA_ID_INVALID;
    for (int i = 0; i < m->n_ports; i++) {
      if (m->ports[i].node == self && !m->ports[i].out &&
          !strcmp(m->ports[i].name, want)) {
        in[k] = m->ports[i].id;
      }
    }
  }
  for (int i = 0; i < m->n_ports; i++) {
    const PORT *p = &m->ports[i];
    if (!source(m, p, self)) {
      continue;
    }
    const int to = slot_for(m, p);
    const int l = link_of(m, p->id);
    if (l >= 0 && m->links[l].to == to) {
      continue;
    }
    if (l >= 0) { /* to another port of ours: undone */
      pw_proxy_destroy(m->links[l].proxy);
      m->links[l] = m->links[--m->n_links];
    }
    if (in[to] == SPA_ID_INVALID || m->n_links == MAX_LINKS) {
      continue; /* its port not shown yet: linked once it is */
    }
    char out_node[16], out_port[16], in_node[16], in_port[16];
    snprintf(out_node, sizeof out_node, "%u", p->node);
    snprintf(out_port, sizeof out_port, "%u", p->id);
    snprintf(in_node, sizeof in_node, "%u", self);
    snprintf(in_port, sizeof in_port, "%u", in[to]);
    struct pw_properties *props = pw_properties_new(
        PW_KEY_LINK_OUTPUT_NODE, out_node, PW_KEY_LINK_OUTPUT_PORT, out_port,
        PW_KEY_LINK_INPUT_NODE, in_node, PW_KEY_LINK_INPUT_PORT, in_port,
        PW_KEY_OBJECT_LINGER, "false", NULL);
    struct pw_proxy *proxy =
        pw_core_create_object(m->core, "link-factory", PW_TYPE_INTERFACE_Link,
                              PW_VERSION_LINK, &props->dict, 0);
    pw_properties_free(props);
    if (proxy) {
      m->links[m->n_links].from = p->id;
      m->links[m->n_links].to = to;
      m->links[m->n_links].proxy = proxy;
      m->n_links++;
    }
  }
}

static int has_midi(const char *dsp) {
  return dsp && (strstr(dsp, "midi") || strstr(dsp, "UMP"));
}

static void on_global(void *data, uint32_t id, uint32_t perms, const char *type,
                      uint32_t version, const struct spa_dict *props) {
  (void)perms;
  (void)version;
  PW_MIDI *m = data;
  if (!props) {
    return;
  }
  if (strcmp(type, PW_TYPE_INTERFACE_Node) == 0) {
    const char *cls = spa_dict_lookup(props, PW_KEY_MEDIA_CLASS);
    const char *name = spa_dict_lookup(props, PW_KEY_NODE_NAME);
    const char *desc = spa_dict_lookup(props, PW_KEY_NODE_DESCRIPTION);
    /* MIDI's only: a busy desktop's streams would fill the table */
    const int midi = (cls && strstr(cls, "Midi")) ||
                     (name && strncmp(name, "bluez_midi", 10) == 0);
    if (m->n_nodes == MAX_NODES || !midi) {
      return;
    }
    NODE *n = &m->nodes[m->n_nodes++];
    n->id = id;
    n->bridge = cls && strcmp(cls, "Midi/Bridge") == 0;
    n->server = name && strncmp(name, "bluez_midi.server", 17) == 0;
    snprintf(n->desc, sizeof n->desc, "%s", desc ? desc : "");
  } else if (strcmp(type, PW_TYPE_INTERFACE_Port) == 0 &&
             m->n_ports < MAX_PORTS) {
    const char *nid = spa_dict_lookup(props, PW_KEY_NODE_ID);
    const char *dir = spa_dict_lookup(props, PW_KEY_PORT_DIRECTION);
    const char *dsp = spa_dict_lookup(props, PW_KEY_FORMAT_DSP);
    const char *phys = spa_dict_lookup(props, PW_KEY_PORT_PHYSICAL);
    const char *pname = spa_dict_lookup(props, PW_KEY_PORT_NAME);
    const char *alias = spa_dict_lookup(props, PW_KEY_PORT_ALIAS);
    if (!alias) {
      alias = pname;
    }
    if (!nid || !dir || !has_midi(dsp)) {
      return;
    }
    PORT *p = &m->ports[m->n_ports++];
    p->id = id;
    p->node = (uint32_t)strtoul(nid, NULL, 10);
    p->out = strcmp(dir, "out") == 0;
    p->midi = 1;
    p->physical = phys && strcmp(phys, "true") == 0;
    snprintf(p->alias, sizeof p->alias, "%s", alias ? alias : "MIDI");
    snprintf(p->name, sizeof p->name, "%s", pname ? pname : "");
  } else {
    return;
  }
  link_all(m);
}

static void on_global_remove(void *data, uint32_t id) {
  PW_MIDI *m = data;
  for (int i = 0; i < m->n_nodes; i++) {
    if (m->nodes[i].id == id) {
      m->nodes[i] = m->nodes[--m->n_nodes];
      return;
    }
  }
  for (int i = 0; i < m->n_ports; i++) {
    if (m->ports[i].id == id) {
      m->ports[i] = m->ports[--m->n_ports];
      break;
    }
  }
  for (int i = 0; i < m->n_links; i++) {
    if (m->links[i].from == id) {
      pw_proxy_destroy(m->links[i].proxy);
      m->links[i] = m->links[--m->n_links];
      break;
    }
  }
}

static const struct pw_registry_events REGISTRY = {
    PW_VERSION_REGISTRY_EVENTS,
    .global = on_global,
    .global_remove = on_global_remove,
};

static void on_state(void *data, enum pw_filter_state old,
                     enum pw_filter_state state, const char *error) {
  (void)old;
  (void)error;
  if (state == PW_FILTER_STATE_PAUSED || state == PW_FILTER_STATE_STREAMING) {
    link_all(data); /* its node id is known now */
  }
}

static const struct pw_filter_events FILTER = {
    PW_VERSION_FILTER_EVENTS,
    .state_changed = on_state,
    .process = on_process,
};

PW_MIDI *daw_pw_midi_new(struct pw_core *core, const char *name) {
  PW_MIDI *m = calloc(1, sizeof(*m));
  if (!m || !daw_ring_init(&m->ring, sizeof(DAW_MIDI_EVENT), MIDI_RING)) {
    free(m);
    return NULL;
  }
  if (!daw_ring_init(&m->sx_ring, 1, SX_RING)) {
    daw_ring_fini(&m->ring);
    free(m);
    return NULL;
  }
  m->core = core;
  char node[96];
  snprintf(node, sizeof node, "%s-midi", name);
  m->filter = pw_filter_new(
      core, node,
      pw_properties_new(PW_KEY_MEDIA_TYPE, "Midi", PW_KEY_MEDIA_CATEGORY,
                        "Capture", PW_KEY_MEDIA_ROLE, "DSP",
                        PW_KEY_NODE_DESCRIPTION, "ctui-daw MIDI in",
                        /* scheduled every cycle with the graph's driver,
                         * whatever its sources do (a bridge only runs
                         * when something active pulls on it) */
                        PW_KEY_NODE_ALWAYS_PROCESS, "true", NULL));
  if (!m->filter) {
    daw_ring_fini(&m->ring);
    daw_ring_fini(&m->sx_ring);
    free(m);
    return NULL;
  }
  pw_filter_add_listener(m->filter, &m->filter_listener, &FILTER, m);
  int ports = 1;
  for (int k = 0; k < SLOTS; k++) {
    char pname[32];
    port_name(k, pname, sizeof pname);
    m->port[k] = pw_filter_add_port(
        m->filter, PW_DIRECTION_INPUT, PW_FILTER_PORT_FLAG_MAP_BUFFERS, 0,
        pw_properties_new(PW_KEY_FORMAT_DSP, "32 bit raw UMP", PW_KEY_PORT_NAME,
                          pname, NULL),
        NULL, 0);
    ports = ports && m->port[k];
  }
  if (!ports ||
      pw_filter_connect(m->filter, PW_FILTER_FLAG_RT_PROCESS, NULL, 0) < 0) {
    daw_pw_midi_free(m);
    return NULL;
  }
  m->registry = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
  if (m->registry) {
    pw_registry_add_listener(m->registry, &m->registry_listener, &REGISTRY, m);
  }
  return m;
}

void daw_pw_midi_free(PW_MIDI *m) {
  if (!m) {
    return;
  }
  for (int i = 0; i < m->n_links; i++) {
    pw_proxy_destroy(m->links[i].proxy);
  }
  if (m->registry) {
    spa_hook_remove(&m->registry_listener);
    pw_proxy_destroy((struct pw_proxy *)m->registry);
  }
  if (m->filter) {
    pw_filter_destroy(m->filter);
  }
  daw_ring_fini(&m->ring);
  daw_ring_fini(&m->sx_ring);
  free(m);
}

void daw_pw_midi_names(PW_MIDI *m, char *buf, size_t len) {
  size_t at = 0;
  if (len) {
    buf[0] = '\0';
  }
  for (int i = 0; i < m->n_links; i++) {
    const PORT *p = NULL;
    for (int k = 0; k < m->n_ports; k++) {
      if (m->ports[k].id == m->links[i].from) {
        p = &m->ports[k];
      }
    }
    const NODE *n = p ? node(m, p->node) : NULL;
    if (!p || (n && n->server)) {
      continue; /* linked, unnamed: this machine's own Bluetooth MIDI
                 * endpoint ("out"), no device behind it */
    }
    /* "USB MIDI Keyboard:USB MIDI Keyboard MIDI 1": the device, before ':';
     * an alias without one: its node's description */
    char dev[96];
    snprintf(dev, sizeof dev, "%s",
             !strchr(p->alias, ':') && n && n->desc[0] ? n->desc : p->alias);
    char *colon = strchr(dev, ':');
    if (colon) {
      *colon = '\0';
    }
    if (strstr(buf, dev)) {
      continue; /* one device's second port */
    }
    int w = snprintf(buf + at, len > at ? len - at : 0, "%s%s", at ? ", " : "",
                     dev);
    at += w > 0 ? (size_t)w : 0;
    if (at >= len) {
      break;
    }
  }
}

void daw_pw_midi_sources(PW_MIDI *m, DAW_DRIVER_PORT *out, size_t max,
                         size_t *n) {
  const uint32_t self = pw_filter_get_node_id(m->filter);
  *n = 0;
  for (int i = 0; i < m->n_ports && *n < max; i++) {
    const PORT *p = &m->ports[i];
    const NODE *nd = node(m, p->node);
    if (!source(m, p, self) || (nd && nd->server)) {
      continue; /* this machine's own Bluetooth endpoint: no device */
    }
    snprintf(out[*n].name, sizeof out[*n].name, "%s", p->alias);
    /* "USB MIDI Keyboard:USB MIDI Keyboard MIDI 1": past the device's
     * name (pw.c's outputs' way) */
    const char *c = strchr(p->alias, ':');
    snprintf(out[*n].desc, sizeof out[*n].desc, "%s",
             c && c[1] ? c + 1 : p->alias);
    (*n)++;
  }
}

void daw_pw_midi_patch(PW_MIDI *m, const char *const *names, size_t n) {
  for (size_t k = 0; k < DAW_MIDI_IN_SLOTS; k++) {
    snprintf(m->patch[k], sizeof m->patch[k], "%s",
             k < n && names[k] ? names[k] : "");
  }
  link_all(m);
}
