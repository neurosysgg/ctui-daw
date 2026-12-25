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

/* what came on the filter's port `idx`: each event tagged with it */
static void take_port(PW_MIDI *midi, int idx) {
  struct pw_buffer *pw_buf =
      midi->port[idx] ? pw_filter_dequeue_buffer(midi->port[idx]) : NULL;
  if (!pw_buf) {
    return;
  }

  struct spa_data *data = &pw_buf->buffer->datas[0];
  struct spa_pod *pod =
      data->data ? spa_pod_from_data(data->data, data->maxsize,
                                     data->chunk->offset, data->chunk->size)
                 : NULL;

  if (pod && spa_pod_is_sequence(pod)) {
    struct spa_pod_control *control;
    SPA_POD_SEQUENCE_FOREACH((struct spa_pod_sequence *)pod, control) {
      DAW_MIDI_EVENT events[16];
      size_t len = 0, used = 0;
      const void *body = SPA_POD_BODY(&control->value);
      uint32_t size = SPA_POD_BODY_SIZE(&control->value);
#if PW_CHECK_VERSION(1, 1, 0)
      if (control->type == SPA_CONTROL_UMP) {
        len = daw_midi_in_ump(&midi->in[idx], body, size / 4, control->offset,
                              events, 16, midi->sx, sizeof midi->sx, &used);
      }
      else
#endif
          if (control->type == SPA_CONTROL_Midi) {
        len = daw_midi_in_bytes(&midi->in[idx], body, size, control->offset,
                                events, 16, midi->sx, sizeof midi->sx, &used);
      }
      for (size_t i = 0; i < len; i++) {
        events[i].port = (uint8_t)idx;
        if (events[i].kind == DAW_MIDI_SYSEX) {
          /* its bytes beside it, the event its count (no room: dropped) */
          if (daw_ring_space(&midi->sx_ring) < events[i].len ||
              daw_ring_space(&midi->ring) == 0) {
            continue;
          }
          for (uint32_t j = 0; j < events[i].len; j++) {
            daw_ring_push(&midi->sx_ring, &events[i].data[j]);
          }
          events[i].data = NULL;
        }
        daw_ring_push(&midi->ring, &events[i]); /* full: dropped */
      }
    }
  }

  pw_filter_queue_buffer(midi->port[idx], pw_buf);
}

static void on_process(void *data, struct spa_io_position *position) {
  (void)position;
  PW_MIDI *midi = data;

  for (int k = 0; k < SLOTS; k++) {
    take_port(midi, k);
  }
}

uint32_t daw_pw_midi_take(PW_MIDI *midi, DAW_MIDI_EVENT *out, uint32_t max,
                          uint8_t *sysex, size_t cap) {
  uint32_t count = 0;
  size_t used = 0;
  const DAW_MIDI_EVENT *event;

  while (count < max && (event = daw_ring_peek(&midi->ring))) {
    if (event->kind == DAW_MIDI_SYSEX && used + event->len > cap) {
      break; /* the next cycle's */
    }

    out[count] = *event;
    if (event->kind == DAW_MIDI_SYSEX) {
      for (uint32_t j = 0; j < event->len; j++) {
        sysex[used + j] = *(const uint8_t *)daw_ring_peek(&midi->sx_ring);
        daw_ring_pop(&midi->sx_ring);
      }

      out[count].data = sysex + used;
      used += event->len;
    }

    daw_ring_pop(&midi->ring);
    count++;
  }

  return count;
}

/* --- the loop thread: the links ---------------------------------------- */

static NODE *node(PW_MIDI *midi, uint32_t id) {
  for (int i = 0; i < midi->n_nodes; i++) {
    if (midi->nodes[i].id == id) {
      return &midi->nodes[i];
    }
  }

  return NULL;
}

/* the link from a source port; -1 none */
static int link_of(const PW_MIDI *midi, uint32_t from) {
  for (int i = 0; i < midi->n_links; i++) {
    if (midi->links[i].from == from) {
      return i;
    }
  }

  return -1;
}

/* the filter's port a source goes to: the slot naming it, else 0 */
static int slot_for(const PW_MIDI *midi, const PORT *port) {
  for (int k = 0; k < DAW_MIDI_IN_SLOTS; k++) {
    if (midi->patch[k][0] && !strcmp(midi->patch[k], port->alias)) {
      return k + 1;
    }
  }

  return 0;
}

static void port_name(int idx, char *buf, size_t len) {
  if (idx) {
    snprintf(buf, len, "midi_in_%d", idx);
  }

  else {
    snprintf(buf, len, "midi_in");
  }
}

static int source(PW_MIDI *midi, const PORT *port, uint32_t self) {
  const NODE *the_node = node(midi, port->node);
  return port->out && port->midi && port->node != self &&
         (port->physical || (the_node && the_node->bridge)) &&
         !strstr(port->alias, "Midi Through");
}

/* every source linked to the filter's port its slot says (a link to
 * another undone first), once the filter's own ports are known */
static void link_all(PW_MIDI *midi) {
  uint32_t self = pw_filter_get_node_id(midi->filter);
  uint32_t in[SLOTS];

  if (self == SPA_ID_INVALID) {
    return;
  }

  for (int k = 0; k < SLOTS; k++) {
    char want[32];
    port_name(k, want, sizeof want);
    in[k] = SPA_ID_INVALID;

    for (int i = 0; i < midi->n_ports; i++) {
      if (midi->ports[i].node == self && !midi->ports[i].out &&
          !strcmp(midi->ports[i].name, want)) {
        in[k] = midi->ports[i].id;
      }
    }
  }

  for (int i = 0; i < midi->n_ports; i++) {
    const PORT *port = &midi->ports[i];
    if (!source(midi, port, self)) {
      continue;
    }

    const int to = slot_for(midi, port);
    const int count = link_of(midi, port->id);

    if (count >= 0 && midi->links[count].to == to) {
      continue;
    }

    if (count >= 0) {
      /* to another port of ours: undone */
      pw_proxy_destroy(midi->links[count].proxy);
      midi->links[count] = midi->links[--midi->n_links];
    }

    if (in[to] == SPA_ID_INVALID || midi->n_links == MAX_LINKS) {
      continue; /* its port not shown yet: linked once it is */
    }

    char out_node[16];
    char out_port[16];
    char in_node[16];
    char in_port[16];

    snprintf(out_node, sizeof out_node, "%u", port->node);
    snprintf(out_port, sizeof out_port, "%u", port->id);
    snprintf(in_node, sizeof in_node, "%u", self);
    snprintf(in_port, sizeof in_port, "%u", in[to]);
    struct pw_properties *props = pw_properties_new(
        PW_KEY_LINK_OUTPUT_NODE, out_node, PW_KEY_LINK_OUTPUT_PORT, out_port,
        PW_KEY_LINK_INPUT_NODE, in_node, PW_KEY_LINK_INPUT_PORT, in_port,
        PW_KEY_OBJECT_LINGER, "false", NULL);
    struct pw_proxy *proxy = pw_core_create_object(
        midi->core, "link-factory", PW_TYPE_INTERFACE_Link, PW_VERSION_LINK,
        &props->dict, 0);

    pw_properties_free(props);
    if (proxy) {
      midi->links[midi->n_links].from = port->id;
      midi->links[midi->n_links].to = to;
      midi->links[midi->n_links].proxy = proxy;
      midi->n_links++;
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
  PW_MIDI *other_midi = data;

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

    if (other_midi->n_nodes == MAX_NODES || !midi) {
      return;
    }

    NODE *node = &other_midi->nodes[other_midi->n_nodes++];
    node->id = id;
    node->bridge = cls && strcmp(cls, "Midi/Bridge") == 0;
    node->server = name && strncmp(name, "bluez_midi.server", 17) == 0;
    snprintf(node->desc, sizeof node->desc, "%s", desc ? desc : "");
  }

  else if (strcmp(type, PW_TYPE_INTERFACE_Port) == 0 &&
           other_midi->n_ports < MAX_PORTS) {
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

    PORT *port = &other_midi->ports[other_midi->n_ports++];
    port->id = id;
    port->node = (uint32_t)strtoul(nid, NULL, 10);
    port->out = strcmp(dir, "out") == 0;
    port->midi = 1;
    port->physical = phys && strcmp(phys, "true") == 0;
    snprintf(port->alias, sizeof port->alias, "%s", alias ? alias : "MIDI");
    snprintf(port->name, sizeof port->name, "%s", pname ? pname : "");
  }

  else {
    return;
  }

  link_all(other_midi);
}

static void on_global_remove(void *data, uint32_t id) {
  PW_MIDI *midi = data;
  for (int i = 0; i < midi->n_nodes; i++) {
    if (midi->nodes[i].id == id) {
      midi->nodes[i] = midi->nodes[--midi->n_nodes];
      return;
    }
  }

  for (int i = 0; i < midi->n_ports; i++) {
    if (midi->ports[i].id == id) {
      midi->ports[i] = midi->ports[--midi->n_ports];
      break;
    }
  }

  for (int i = 0; i < midi->n_links; i++) {
    if (midi->links[i].from == id) {
      pw_proxy_destroy(midi->links[i].proxy);
      midi->links[i] = midi->links[--midi->n_links];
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
  PW_MIDI *midi = calloc(1, sizeof(*midi));
  if (!midi || !daw_ring_init(&midi->ring, sizeof(DAW_MIDI_EVENT), MIDI_RING)) {
    free(midi);
    return NULL;
  }

  if (!daw_ring_init(&midi->sx_ring, 1, SX_RING)) {
    daw_ring_fini(&midi->ring);
    free(midi);
    return NULL;
  }

  midi->core = core;
  char node[96];

  snprintf(node, sizeof node, "%s-midi", name);
  midi->filter = pw_filter_new(
      core, node,
      pw_properties_new(PW_KEY_MEDIA_TYPE, "Midi", PW_KEY_MEDIA_CATEGORY,
                        "Capture", PW_KEY_MEDIA_ROLE, "DSP",
                        PW_KEY_NODE_DESCRIPTION, "ctui-daw MIDI in",
                        /* scheduled every cycle with the graph's driver,
                         * whatever its sources do (a bridge only runs
                         * when something active pulls on it) */
                        PW_KEY_NODE_ALWAYS_PROCESS, "true", NULL));

  if (!midi->filter) {
    daw_ring_fini(&midi->ring);
    daw_ring_fini(&midi->sx_ring);
    free(midi);

    return NULL;
  }

  pw_filter_add_listener(midi->filter, &midi->filter_listener, &FILTER, midi);
  int ports = 1;

  for (int k = 0; k < SLOTS; k++) {
    char pname[32];
    port_name(k, pname, sizeof pname);
    midi->port[k] = pw_filter_add_port(
        midi->filter, PW_DIRECTION_INPUT, PW_FILTER_PORT_FLAG_MAP_BUFFERS, 0,
        pw_properties_new(PW_KEY_FORMAT_DSP, "32 bit raw UMP", PW_KEY_PORT_NAME,
                          pname, NULL),
        NULL, 0);
    ports = ports && midi->port[k];
  }

  if (!ports ||
      pw_filter_connect(midi->filter, PW_FILTER_FLAG_RT_PROCESS, NULL, 0) < 0) {
    daw_pw_midi_free(midi);
    return NULL;
  }

  midi->registry = pw_core_get_registry(core, PW_VERSION_REGISTRY, 0);
  if (midi->registry) {
    pw_registry_add_listener(midi->registry, &midi->registry_listener,
                             &REGISTRY, midi);
  }

  return midi;
}

void daw_pw_midi_free(PW_MIDI *midi) {
  if (!midi) {
    return;
  }

  for (int i = 0; i < midi->n_links; i++) {
    pw_proxy_destroy(midi->links[i].proxy);
  }

  if (midi->registry) {
    spa_hook_remove(&midi->registry_listener);
    pw_proxy_destroy((struct pw_proxy *)midi->registry);
  }

  if (midi->filter) {
    pw_filter_destroy(midi->filter);
  }

  daw_ring_fini(&midi->ring);
  daw_ring_fini(&midi->sx_ring);
  free(midi);
}

void daw_pw_midi_names(PW_MIDI *midi, char *buf, size_t len) {
  size_t at = 0;
  if (len) {
    buf[0] = '\0';
  }

  for (int i = 0; i < midi->n_links; i++) {
    const PORT *port = NULL;
    for (int k = 0; k < midi->n_ports; k++) {
      if (midi->ports[k].id == midi->links[i].from) {
        port = &midi->ports[k];
      }
    }

    const NODE *the_node = port ? node(midi, port->node) : NULL;
    if (!port || (the_node && the_node->server)) {
      continue; /* linked, unnamed: this machine's own Bluetooth MIDI
                 * endpoint ("out"), no device behind it */
    }

    /* "USB MIDI Keyboard:USB MIDI Keyboard MIDI 1": the device, before ':';
     * an alias without one: its node's description */
    char dev[96];
    snprintf(dev, sizeof dev, "%s",
             !strchr(port->alias, ':') && the_node && the_node->desc[0]
                 ? the_node->desc
                 : port->alias);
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

void daw_pw_midi_sources(PW_MIDI *midi, DAW_DRIVER_PORT *out, size_t max,
                         size_t *len) {
  const uint32_t self = pw_filter_get_node_id(midi->filter);
  *len = 0;

  for (int i = 0; i < midi->n_ports && *len < max; i++) {
    const PORT *port = &midi->ports[i];
    const NODE *the_node = node(midi, port->node);

    if (!source(midi, port, self) || (the_node && the_node->server)) {
      continue; /* this machine's own Bluetooth endpoint: no device */
    }

    snprintf(out[*len].name, sizeof out[*len].name, "%s", port->alias);
    /* "USB MIDI Keyboard:USB MIDI Keyboard MIDI 1": past the device's
     * name (pw.c's outputs' way) */
    const char *cur = strchr(port->alias, ':');

    snprintf(out[*len].desc, sizeof out[*len].desc, "%s",
             cur && cur[1] ? cur + 1 : port->alias);
    (*len)++;
  }
}

void daw_pw_midi_patch(PW_MIDI *midi, const char *const *names, size_t count) {
  for (size_t k = 0; k < DAW_MIDI_IN_SLOTS; k++) {
    snprintf(midi->patch[k], sizeof midi->patch[k], "%s",
             k < count && names[k] ? names[k] : "");
  }

  link_all(midi);
}
