/* FL's Patcher made ours (notes/flp.md "Patcher"): its state a
 * graph of FL plugins -- each node one plugin with its state as a mixer
 * slot's, its ports, cables between them with a gain -- read, the cables
 * at 0 and the plugins off the way from FL's audio to its output left
 * out; what's left chains side by side becomes a rack, a chain each, the
 * plugins made by daw_flp_plugin as a slot's would be. A plugin fed by
 * two or feeding two leaves the Patcher a placeholder; a side input's
 * cable is reported, left out.
 *
 * The state: a u32 (4), then records -- a u32 id, a u64 length, its
 * bytes. Record 0 holds records of its own: a node (5000 first: its id at
 * 4; 5004 the plugin's internal name -- "Control Surface" the knobs' --,
 * 5008 its name, 5010 the one shown, all UTF-16LE; 5005 its state; 5009 a port
 * each: a u32 1 events / 0 audio, its index, its id, then at 16 its kind: 3 the
 * audio in, 2 out, 0 a side input), FL's side (1400: the port's id, at 12 7
 * FL's audio coming in, 6 the output) or a cable (1300: the port into at 0, the
 * one out of at 8, its gain an f32 at 16). The rest (1000-1004, 1500, 1600) is
 * the window's. */

#include "flp_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* how deep Patchers go inside each other before one is a placeholder */
#define MAX_DEPTH 4
/* ends of a cable that aren't nodes */
enum { FROM_FL = -1, TO_FL = -2, NOWHERE = -3 };
/* a port's role */
enum { P_OTHER, P_IN, P_OUT, P_SIDE };

typedef struct {
  uint32_t id;
  int plugin; /* not the control surface */
  const uint8_t *internal, *name, *state;
  size_t internal_len, name_len, state_len;
  int ins, outs; /* kept cables into it, out of it */
  int fwd, back; /* reached from FL's audio, reaches the output */
  int next;      /* the kept cable out of it (-1 none) */
} NODE;

typedef struct {
  uint32_t id;
  int node; /* its node's index, FROM_FL / TO_FL FL's */
  int role;
} PORT;

typedef struct {
  int from, to; /* the nodes' indices, FROM_FL / TO_FL */
  float gain;
  int kept;
} CABLE;

typedef struct {
  NODE *node;
  PORT *port;
  CABLE *cable;
  size_t n_node, n_port, n_cable, cap_node, cap_port, cap_cable;
  int failed;
} GRAPH;

static uint32_t u32(const uint8_t *bytes) {
  return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
         (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

/* the record at *at of `bytes`'s `byte_len` bytes (its id, bytes, length),
 * *at past it: 0 at the end or a broken one */
static int record(const uint8_t *bytes, size_t byte_len, size_t *at,
                  uint32_t *id, const uint8_t **value, size_t *len) {
  if (*at + 12 > byte_len) {
    return 0;
  }

  uint64_t count = 0;
  for (int k = 0; k < 8; k++) {
    count |= (uint64_t)bytes[*at + 4 + (size_t)k] << (8 * k);
  }

  *id = u32(bytes + *at);
  *at += 12;

  if (count > byte_len - *at) {
    return 0;
  }

  *value = bytes + *at;
  *len = (size_t)count;
  *at += (size_t)count;

  return 1;
}

/* UTF-16LE `value` (len bytes, a NUL ending it or not) is ASCII `text` */
static int wide_is(const uint8_t *value, size_t len, const char *text) {
  size_t idx = 0;
  for (; text[idx]; idx++) {
    if (2 * idx + 1 >= len || value[2 * idx] != (uint8_t)text[idx] ||
        value[2 * idx + 1]) {
      return 0;
    }
  }

  return 2 * idx + 1 >= len || (value[2 * idx] == 0 && value[2 * idx + 1] == 0);
}

static void *grow(GRAPH *graph, void *arr, size_t *cap, size_t count,
                  size_t elem) {
  if (count < *cap) {
    return arr;
  }

  size_t new_cap = *cap ? *cap * 2 : 16;
  void *a = realloc(arr, new_cap * elem);

  if (!a) {
    graph->failed = 1;
    return NULL;
  }

  *cap = new_cap;
  return a;
}

static void add_port(GRAPH *graph, uint32_t id, int node, int role) {
  PORT *port =
      grow(graph, graph->port, &graph->cap_port, graph->n_port, sizeof *port);
  if (port) {
    graph->port = port;
    graph->port[graph->n_port++] = (PORT){id, node, role};
  }
}

/* a node's records (5000 first) */
static void add_node(GRAPH *graph, const uint8_t *bytes, size_t byte_len) {
  NODE *node =
      grow(graph, graph->node, &graph->cap_node, graph->n_node, sizeof *node);
  if (!node) {
    return;
  }

  graph->node = node;
  NODE *other_node = &graph->node[graph->n_node];

  memset(other_node, 0, sizeof *other_node);
  other_node->next = -1;
  const int at_node = (int)graph->n_node++;
  uint32_t id;
  const uint8_t *value;
  size_t len;
  size_t at = 0;

  while (record(bytes, byte_len, &at, &id, &value, &len)) {
    if (id == 5000 && len >= 8) {
      other_node->id = u32(value + 4);
    }

    else if (id == 5004) {
      other_node->internal = value;
      other_node->internal_len = len;
      other_node->plugin = !wide_is(value, len, "Control Surface");
    }

    else if (id == 5010 || (id == 5008 && !other_node->name)) {
      other_node->name = value;
      other_node->name_len = len;
    }

    else if (id == 5005) {
      other_node->state = value;
      other_node->state_len = len;
    }

    else if (id == 5009 && len >= 20) {
      const uint32_t kind = u32(value + 16);
      const int role = u32(value) != 0 ? P_OTHER
                       : kind == 3     ? P_IN
                       : kind == 2     ? P_OUT
                       : kind == 0     ? P_SIDE
                                       : P_OTHER;

      add_port(graph, u32(value + 8), at_node, role);
    }
  }
}

static const PORT *port_of(const GRAPH *graph, uint32_t id) {
  for (size_t i = 0; i < graph->n_port; i++) {
    if (graph->port[i].id == id) {
      return &graph->port[i];
    }
  }

  return NULL;
}

/* the state's graph: 0 not a Patcher's */
static int read_graph(GRAPH *graph, const uint8_t *bytes, size_t byte_len) {
  if (byte_len < 4) {
    return 0;
  }

  uint32_t id;
  const uint8_t *value;
  size_t len;
  size_t at = 4;
  struct {
    uint32_t to, from;
    float gain;
  } *raw = NULL;
  size_t n_raw = 0;
  size_t cap_raw = 0;

  while (record(bytes, byte_len, &at, &id, &value, &len)) {
    if (id != 0) {
      continue;
    }

    uint32_t sid;
    const uint8_t *sv;
    size_t slen;
    size_t sat = 0;

    if (record(value, len, &sat, &sid, &sv, &slen) && sid == 5000) {
      add_node(graph, value, len);
      continue;
    }

    for (sat = 0; record(value, len, &sat, &sid, &sv, &slen);) {
      if (sid == 1400 && slen >= 16) {
        const uint32_t kind = u32(sv + 12);
        add_port(graph, u32(sv),
                 kind == 7   ? FROM_FL
                 : kind == 6 ? TO_FL
                             : NOWHERE,
                 kind == 7   ? P_OUT
                 : kind == 6 ? P_IN
                             : P_OTHER);
      }

      else if (sid == 1300 && slen >= 20) {
        void *grown = grow(graph, raw, &cap_raw, n_raw, sizeof *raw);
        if (!grown) {
          break;
        }

        raw = grown;
        float f;
        memcpy(&f, sv + 16, sizeof f);
        raw[n_raw].to = u32(sv);
        raw[n_raw].from = u32(sv + 8);
        raw[n_raw++].gain = f;
      }
    }
  }

  /* the cables by their ports, now every port is known */
  for (size_t i = 0; i < n_raw && !graph->failed; i++) {
    const PORT *a = port_of(graph, raw[i].from);
    const PORT *b = port_of(graph, raw[i].to);

    if (!a || !b || a->role != P_OUT ||
        (b->role != P_IN && b->role != P_SIDE)) {
      continue; /* events', or a port we don't know */
    }

    CABLE *cable = grow(graph, graph->cable, &graph->cap_cable, graph->n_cable,
                        sizeof *cable);
    if (!cable) {
      break;
    }

    graph->cable = cable;
    const float gain = isfinite(raw[i].gain) ? raw[i].gain : 0;

    graph->cable[graph->n_cable++] =
        (CABLE){a->node, b->role == P_SIDE ? NOWHERE : b->node, gain, 0};
  }

  free(raw);
  return graph->n_port > 0;
}

static void graph_free(GRAPH *graph) {
  free(graph->node);
  free(graph->port);
  free(graph->cable);
}

/* the nodes reached from FL's audio (fwd) and reaching the output (back)
 * over the cables heard (a gain, not a side input's) */
static void reach(GRAPH *graph) {
  for (int changed = 1; changed;) {
    changed = 0;
    for (size_t i = 0; i < graph->n_cable; i++) {
      const CABLE *cable = &graph->cable[i];
      if (cable->gain == 0 || cable->to == NOWHERE || cable->from == NOWHERE) {
        continue;
      }

      NODE *node = cable->from >= 0 ? &graph->node[cable->from] : NULL;
      NODE *other_node = cable->to >= 0 ? &graph->node[cable->to] : NULL;

      if (other_node && !other_node->fwd &&
          (cable->from == FROM_FL || (node && node->fwd))) {
        other_node->fwd = changed = 1;
      }

      if (node && !node->back &&
          (cable->to == TO_FL || (other_node && other_node->back))) {
        node->back = changed = 1;
      }
    }
  }
}

static int on_way(const GRAPH *graph, int idx) {
  return idx == FROM_FL || idx == TO_FL ||
         (idx >= 0 && graph->node[idx].fwd && graph->node[idx].back);
}

/* node k's name as UTF-8 (malloc'd; NULL none / out of memory) */
static char *text(FLP_BUILD *build, const uint8_t *bytes, size_t len) {
  return bytes ? daw_flp_text16(build->doc, bytes, len) : NULL;
}

/* a chain's plugins from node `idx` on, along the kept cables; the gains on
 * the way multiplied into *gain */
static void make_chain(FLP_BUILD *build, GRAPH *graph, DAW_CHAIN *chain,
                       int idx, const char *prefix, double *gain, int *made) {
  for (size_t guard = 0; idx >= 0 && guard <= graph->n_node; guard++) {
    NODE *node = &graph->node[idx];
    char *internal = text(build, node->internal, node->internal_len);
    char *name = text(build, node->name, node->name_len);
    char pre[64];

    snprintf(pre, sizeof pre, "%s.%d", prefix, ++*made);
    daw_flp_plugin(build, chain, internal, node->state, node->state_len,
                   name       ? name
                   : internal ? internal
                              : "?",
                   pre, 0);
    free(internal);
    free(name);

    if (node->next < 0) {
      return;
    }

    const CABLE *cable = &graph->cable[node->next];
    *gain *= cable->gain;
    idx = cable->to;
  }
}

int daw_flp_patcher(FLP_BUILD *build, DAW_CHAIN *chain, const uint8_t *bytes,
                    size_t len, const char *prefix) {
  if (build->patching >= MAX_DEPTH) {
    daw_flp_report(build->doc, "Patcher: one inside %d others: a placeholder",
                   MAX_DEPTH);
    return 0;
  }

  GRAPH graph = {0};
  if (!read_graph(&graph, bytes, len) || graph.failed) {
    if (graph.failed) {
      daw_flp_failed(build);
    }

    graph_free(&graph);
    daw_flp_report(build->doc, "Patcher: its state unreadable: a placeholder");
    return 0;
  }

  reach(&graph);
  /* the cables kept: heard, between ends on the way */
  int sides = 0;
  int merged = 0;
  int split = 0;
  int starts = 0;

  for (size_t i = 0; i < graph.n_cable; i++) {
    CABLE *cable = &graph.cable[i];
    if (cable->to == NOWHERE) {
      sides += cable->gain != 0 && on_way(&graph, cable->from);
      continue;
    }

    if (cable->gain == 0 || cable->from == NOWHERE ||
        !on_way(&graph, cable->from) || !on_way(&graph, cable->to)) {
      continue;
    }

    cable->kept = 1;
    if (cable->from >= 0) {
      NODE *node = &graph.node[cable->from];
      split |= ++node->outs > 1;
      node->next = (int)i;
    }

    else {
      starts++;
    }

    if (cable->to >= 0) {
      merged |= ++graph.node[cable->to].ins > 1;
    }
  }

  if (split || merged) {
    graph_free(&graph);
    daw_flp_report(build->doc,
                   "Patcher: a plugin feeding two or fed by two (a graph "
                   "past chains side by side): a placeholder");
    return 0;
  }

  DAW_DEVICE *rack = daw_chain_add(chain, DAW_EFFECT_RACK);
  if (!rack) {
    graph_free(&graph);
    daw_flp_failed(build);
    return 1;
  }

  build->patching++;
  int made = 0;
  int chains = 0;

  for (size_t i = 0; i < graph.n_cable; i++) {
    const CABLE *cable = &graph.cable[i];
    if (!cable->kept || cable->from != FROM_FL) {
      continue;
    }

    char cname[32];
    snprintf(cname, sizeof cname, starts > 1 ? "Patcher %d" : "Patcher",
             ++chains);
    DAW_CHAIN *in = daw_rack_add_chain(rack, cname);

    if (!in) {
      daw_flp_failed(build);
      break;
    }

    double gain = cable->gain;
    if (cable->to >= 0) {
      make_chain(build, &graph, in, cable->to, prefix, &gain, &made);
    }

    in->mixer.volume = (float)gain;
  }

  build->patching--;
  int off = 0;

  for (size_t i = 0; i < graph.n_node; i++) {
    off += graph.node[i].plugin && !(graph.node[i].fwd && graph.node[i].back);
  }

  daw_flp_report(build->doc,
                 "Patcher: a rack of ours, its plugins as slots' are");
  if (off) {
    daw_flp_report(build->doc,
                   "Patcher: plugins on no way from its input to its "
                   "output (or behind a cable at 0): left out");
  }

  if (sides) {
    daw_flp_report(build->doc, "Patcher: a side input's cable: left out");
  }

  if (!chains) {
    daw_flp_report(build->doc, "Patcher: nothing reaches its output: silent");
  }

  graph_free(&graph);
  return 1;
}
