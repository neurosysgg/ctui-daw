/* FL's Patcher made ours (ctui-wm's notes/flp.md "Patcher"): its state a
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

static uint32_t u32(const uint8_t *p) {
  return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
         (uint32_t)p[3] << 24;
}

/* the record at *at of p's n bytes (its id, bytes, length), *at past it:
 * 0 at the end or a broken one */
static int record(const uint8_t *p, size_t n, size_t *at, uint32_t *id,
                  const uint8_t **v, size_t *len) {
  if (*at + 12 > n) {
    return 0;
  }
  uint64_t l = 0;
  for (int k = 0; k < 8; k++) {
    l |= (uint64_t)p[*at + 4 + (size_t)k] << (8 * k);
  }
  *id = u32(p + *at);
  *at += 12;
  if (l > n - *at) {
    return 0;
  }
  *v = p + *at;
  *len = (size_t)l;
  *at += (size_t)l;
  return 1;
}

/* UTF-16LE v (len bytes, a NUL ending it or not) is ASCII s */
static int wide_is(const uint8_t *v, size_t len, const char *s) {
  size_t k = 0;
  for (; s[k]; k++) {
    if (2 * k + 1 >= len || v[2 * k] != (uint8_t)s[k] || v[2 * k + 1]) {
      return 0;
    }
  }
  return 2 * k + 1 >= len || (v[2 * k] == 0 && v[2 * k + 1] == 0);
}

static void *grow(GRAPH *g, void *arr, size_t *cap, size_t n, size_t elem) {
  if (n < *cap) {
    return arr;
  }
  size_t c = *cap ? *cap * 2 : 16;
  void *a = realloc(arr, c * elem);
  if (!a) {
    g->failed = 1;
    return NULL;
  }
  *cap = c;
  return a;
}

static void add_port(GRAPH *g, uint32_t id, int node, int role) {
  PORT *p = grow(g, g->port, &g->cap_port, g->n_port, sizeof *p);
  if (p) {
    g->port = p;
    g->port[g->n_port++] = (PORT){id, node, role};
  }
}

/* a node's records (5000 first) */
static void add_node(GRAPH *g, const uint8_t *p, size_t n) {
  NODE *a = grow(g, g->node, &g->cap_node, g->n_node, sizeof *a);
  if (!a) {
    return;
  }
  g->node = a;
  NODE *d = &g->node[g->n_node];
  memset(d, 0, sizeof *d);
  d->next = -1;
  const int at_node = (int)g->n_node++;
  uint32_t id;
  const uint8_t *v;
  size_t len, at = 0;
  while (record(p, n, &at, &id, &v, &len)) {
    if (id == 5000 && len >= 8) {
      d->id = u32(v + 4);
    } else if (id == 5004) {
      d->internal = v;
      d->internal_len = len;
      d->plugin = !wide_is(v, len, "Control Surface");
    } else if (id == 5010 || (id == 5008 && !d->name)) {
      d->name = v;
      d->name_len = len;
    } else if (id == 5005) {
      d->state = v;
      d->state_len = len;
    } else if (id == 5009 && len >= 20) {
      const uint32_t kind = u32(v + 16);
      const int role = u32(v) != 0 ? P_OTHER
                       : kind == 3 ? P_IN
                       : kind == 2 ? P_OUT
                       : kind == 0 ? P_SIDE
                                   : P_OTHER;
      add_port(g, u32(v + 8), at_node, role);
    }
  }
}

static const PORT *port_of(const GRAPH *g, uint32_t id) {
  for (size_t i = 0; i < g->n_port; i++) {
    if (g->port[i].id == id) {
      return &g->port[i];
    }
  }
  return NULL;
}

/* the state's graph: 0 not a Patcher's */
static int read_graph(GRAPH *g, const uint8_t *p, size_t n) {
  if (n < 4) {
    return 0;
  }
  uint32_t id;
  const uint8_t *v;
  size_t len, at = 4;
  struct {
    uint32_t to, from;
    float gain;
  } *raw = NULL;
  size_t n_raw = 0, cap_raw = 0;
  while (record(p, n, &at, &id, &v, &len)) {
    if (id != 0) {
      continue;
    }
    uint32_t sid;
    const uint8_t *sv;
    size_t slen, sat = 0;
    if (record(v, len, &sat, &sid, &sv, &slen) && sid == 5000) {
      add_node(g, v, len);
      continue;
    }
    for (sat = 0; record(v, len, &sat, &sid, &sv, &slen);) {
      if (sid == 1400 && slen >= 16) {
        const uint32_t kind = u32(sv + 12);
        add_port(g, u32(sv),
                 kind == 7   ? FROM_FL
                 : kind == 6 ? TO_FL
                             : NOWHERE,
                 kind == 7   ? P_OUT
                 : kind == 6 ? P_IN
                             : P_OTHER);
      } else if (sid == 1300 && slen >= 20) {
        void *r = grow(g, raw, &cap_raw, n_raw, sizeof *raw);
        if (!r) {
          break;
        }
        raw = r;
        float f;
        memcpy(&f, sv + 16, sizeof f);
        raw[n_raw].to = u32(sv);
        raw[n_raw].from = u32(sv + 8);
        raw[n_raw++].gain = f;
      }
    }
  }
  /* the cables by their ports, now every port is known */
  for (size_t i = 0; i < n_raw && !g->failed; i++) {
    const PORT *a = port_of(g, raw[i].from), *b = port_of(g, raw[i].to);
    if (!a || !b || a->role != P_OUT ||
        (b->role != P_IN && b->role != P_SIDE)) {
      continue; /* events', or a port we don't know */
    }
    CABLE *c = grow(g, g->cable, &g->cap_cable, g->n_cable, sizeof *c);
    if (!c) {
      break;
    }
    g->cable = c;
    const float gain = isfinite(raw[i].gain) ? raw[i].gain : 0;
    g->cable[g->n_cable++] =
        (CABLE){a->node, b->role == P_SIDE ? NOWHERE : b->node, gain, 0};
  }
  free(raw);
  return g->n_port > 0;
}

static void graph_free(GRAPH *g) {
  free(g->node);
  free(g->port);
  free(g->cable);
}

/* the nodes reached from FL's audio (fwd) and reaching the output (back)
 * over the cables heard (a gain, not a side input's) */
static void reach(GRAPH *g) {
  for (int changed = 1; changed;) {
    changed = 0;
    for (size_t i = 0; i < g->n_cable; i++) {
      const CABLE *c = &g->cable[i];
      if (c->gain == 0 || c->to == NOWHERE || c->from == NOWHERE) {
        continue;
      }
      NODE *f = c->from >= 0 ? &g->node[c->from] : NULL;
      NODE *t = c->to >= 0 ? &g->node[c->to] : NULL;
      if (t && !t->fwd && (c->from == FROM_FL || (f && f->fwd))) {
        t->fwd = changed = 1;
      }
      if (f && !f->back && (c->to == TO_FL || (t && t->back))) {
        f->back = changed = 1;
      }
    }
  }
}

static int on_way(const GRAPH *g, int k) {
  return k == FROM_FL || k == TO_FL ||
         (k >= 0 && g->node[k].fwd && g->node[k].back);
}

/* node k's name as UTF-8 (malloc'd; NULL none / out of memory) */
static char *text(FLP_BUILD *b, const uint8_t *p, size_t n) {
  return p ? daw_flp_text16(b->doc, p, n) : NULL;
}

/* a chain's plugins from node k on, along the kept cables; the gains on
 * the way multiplied into *gain */
static void make_chain(FLP_BUILD *b, GRAPH *g, DAW_CHAIN *ch, int k,
                       const char *prefix, double *gain, int *made) {
  for (size_t guard = 0; k >= 0 && guard <= g->n_node; guard++) {
    NODE *d = &g->node[k];
    char *internal = text(b, d->internal, d->internal_len);
    char *name = text(b, d->name, d->name_len);
    char pre[64];
    snprintf(pre, sizeof pre, "%s.%d", prefix, ++*made);
    daw_flp_plugin(b, ch, internal, d->state, d->state_len,
                   name       ? name
                   : internal ? internal
                              : "?",
                   pre, 0);
    free(internal);
    free(name);
    if (d->next < 0) {
      return;
    }
    const CABLE *c = &g->cable[d->next];
    *gain *= c->gain;
    k = c->to;
  }
}

int daw_flp_patcher(FLP_BUILD *b, DAW_CHAIN *ch, const uint8_t *p, size_t n,
                    const char *prefix) {
  if (b->patching >= MAX_DEPTH) {
    daw_flp_report(b->doc, "Patcher: one inside %d others: a placeholder",
                   MAX_DEPTH);
    return 0;
  }
  GRAPH g = {0};
  if (!read_graph(&g, p, n) || g.failed) {
    if (g.failed) {
      daw_flp_failed(b);
    }
    graph_free(&g);
    daw_flp_report(b->doc, "Patcher: its state unreadable: a placeholder");
    return 0;
  }
  reach(&g);
  /* the cables kept: heard, between ends on the way */
  int sides = 0, merged = 0, split = 0, starts = 0;
  for (size_t i = 0; i < g.n_cable; i++) {
    CABLE *c = &g.cable[i];
    if (c->to == NOWHERE) {
      sides += c->gain != 0 && on_way(&g, c->from);
      continue;
    }
    if (c->gain == 0 || c->from == NOWHERE || !on_way(&g, c->from) ||
        !on_way(&g, c->to)) {
      continue;
    }
    c->kept = 1;
    if (c->from >= 0) {
      NODE *f = &g.node[c->from];
      split |= ++f->outs > 1;
      f->next = (int)i;
    } else {
      starts++;
    }
    if (c->to >= 0) {
      merged |= ++g.node[c->to].ins > 1;
    }
  }
  if (split || merged) {
    graph_free(&g);
    daw_flp_report(b->doc,
                   "Patcher: a plugin feeding two or fed by two (a graph "
                   "past chains side by side): a placeholder");
    return 0;
  }
  DAW_DEVICE *rack = daw_chain_add(ch, DAW_EFFECT_RACK);
  if (!rack) {
    graph_free(&g);
    daw_flp_failed(b);
    return 1;
  }
  b->patching++;
  int made = 0, chains = 0;
  for (size_t i = 0; i < g.n_cable; i++) {
    const CABLE *c = &g.cable[i];
    if (!c->kept || c->from != FROM_FL) {
      continue;
    }
    char cname[32];
    snprintf(cname, sizeof cname, starts > 1 ? "Patcher %d" : "Patcher",
             ++chains);
    DAW_CHAIN *in = daw_rack_add_chain(rack, cname);
    if (!in) {
      daw_flp_failed(b);
      break;
    }
    double gain = c->gain;
    if (c->to >= 0) {
      make_chain(b, &g, in, c->to, prefix, &gain, &made);
    }
    in->mixer.volume = (float)gain;
  }
  b->patching--;
  int off = 0;
  for (size_t i = 0; i < g.n_node; i++) {
    off += g.node[i].plugin && !(g.node[i].fwd && g.node[i].back);
  }
  daw_flp_report(b->doc, "Patcher: a rack of ours, its plugins as slots' are");
  if (off) {
    daw_flp_report(b->doc, "Patcher: plugins on no way from its input to its "
                           "output (or behind a cable at 0): left out");
  }
  if (sides) {
    daw_flp_report(b->doc, "Patcher: a side input's cable: left out");
  }
  if (!chains) {
    daw_flp_report(b->doc, "Patcher: nothing reaches its output: silent");
  }
  graph_free(&g);
  return 1;
}
