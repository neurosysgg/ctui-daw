/* dawbench: a project's render timed the way the realtime thread plays
 * it (session 51) -- a block of the driver's quantum at a time, each
 * timed -- for measuring the engine. Samples are read whole (no
 * streaming), no plugins (--plugins: them too): the engine and c-µdsp
 * alone.
 *
 *   dawbench PROJECT... [--block N] [--runs N] [--tail-ms N] [--dump F]
 *            [--sleep DB]
 *
 * prints per project: the load and the plan's build, then over the best
 * of the runs the render's time against the audio's (% of a core while
 * it plays), and its blocks' median, 99th percentile and worst against
 * the quantum's deadline, and a hash of the render's bits (FNV-1a: a
 * change meant to keep them shows the same; --dump writes the last
 * run's floats to F, for finding where two differ). --sleep plays it
 * as the engine does: effects asleep in silence (daw_plan_sleep; the
 * engine's -90). Built with `make PROFILE=1`
 * (engine/profile.h) it shows where the best run's time went: by device type,
 * by the plan's own steps and ops, by track, and the costliest instances.
 *
 * --graph (PROFILE=1; ctui-wm's notes/daw-threads.md p0) runs it once
 * more, the ops timed one by one (daw_plan_profile_hook), and plays each
 * process again on paper on 2, 4 and 8 threads: the ops' dependencies
 * (daw_plan_op_deps) as tasks (a run of ops each waiting only for the one
 * before), a thread that ends one going on with what it made ready, the
 * costliest path first, any other picked up --handoff NS later (default
 * 500). What's outside the ops (the steps before them, the render's own)
 * stays on one thread. Prints the blocks as the bench does, per thread
 * count, and the critical path (endless threads, no hand-off).
 *
 * --shuffle SEED renders with the ops in another order their
 * dependencies allow (daw_plan_shuffle, p1): the hash must not move.
 * --threads N renders on a pool of N threads (pool.h, p2; a plain
 * build: PROFILE=1 keeps the ops on one): the hash must not move.
 *
 * --plugins plays the VST3 plugins a project names (the cache's, through
 * their helpers offline, as `ctui-daw render` does; p4): the plan's time
 * then has their round trips in it. Without it they're placeholders,
 * silent and free.
 *
 * Blocks end where the calls' frames do (DAW_RENDER.cut: the driver's
 * quantum, as live); --grid puts them on the song's own grid instead
 * (DAW_MAX_BLOCK frames, as `ctui-daw render` does).
 *
 * --split renders it as the engine plays ahead (ctui-wm's notes/
 * daw-threads.md "a"): the plan in two, the tracks that can be ahead
 * first each block, the rest taking their outputs -- the hash must not
 * move.
 *
 * --fx-on plays what's switched off as if it weren't -- bypassed devices,
 * muted chains and tracks -- and --clips-on the muted clips (an FL project's
 * consolidated parts' MIDI): in memory, what a project would cost whole.
 *
 * The caches (ctui-wm's notes/dsp-cache.md k0): --census prints the
 * working set -- the instances' states by device type (their size()) and
 * the plan's buffers, allocated and touched a block; --evict MB walks MB
 * of memory before every block, outside its time, so each block finds
 * the caches holding nothing of the plan's (64: past the L3). The
 * difference against a run without is what the caches save; by device
 * type under PROFILE=1. --pin (with --threads) puts the caller and each
 * worker on a core of its own (CPU i for thread i), so a task the same
 * thread takes is on the same core too. --gap US sleeps US between
 * blocks, as the realtime thread idles between cycles (the core's idle
 * states, what else runs there meanwhile); with --spin it spins instead,
 * the core kept awake. */

#define _GNU_SOURCE /* sched_setaffinity: --pin */
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "engine/plan/plan.h"
#include "engine/pool.h"
#include "engine/render.h"
#include "engine/stream.h"
#include "import/project.h"
#include "io/plugins/plugins.h"

static double now_us(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec / 1e3;
}

static int cmp_double(const void *a, const void *b) {
  const double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y;
}

/* an instance's time, and what it is */
typedef struct {
  uint32_t id;
  const char *type;
  size_t size; /* its state's bytes */
  DAW_PROF_COUNT c;
} PROF_INST;

typedef struct {
  double total;  /* us */
  uint64_t hash; /* the render's bytes, FNV-1a */
  double *block;
  size_t n, cap;
  size_t frames;
  int profiled; /* a PROFILE=1 build: what follows is filled */
  DAW_PROF_COUNT phase[DAW_PROF_PHASES];
  PROF_INST *inst;
  size_t n_inst;
  size_t n_bufs;               /* the plan's buffers */
  size_t n_slots;              /* --split: the tracks ahead */
  double pool_wall, pool_work; /* --threads: daw_plan_cost's, us */
} RUN;

static float g_sleep_db = 0.0f; /* --sleep's; 0 off */
typedef struct GRAPH GRAPH;
static GRAPH *g_graph; /* --graph's run: the plan on paper */
static double g_handoff = 500;
static uint64_t g_shuffle;      /* --shuffle's seed; 0 the ops in order */
static DAW_POOL *g_pool;        /* --threads's, NULL one */
static int g_plugins;           /* --plugins's */
static int g_grid;              /* --grid's: blocks on the song's grid */
static double g_slow_us = 1e12; /* --slow US: blocks past it listed */
static struct {
  size_t at;
  double us;
} g_slow[16];
static int g_slow_n;
static int g_split; /* --split's: the plan in two (playing ahead) */

/* thread i on CPU i: the caller and each of g_pool's workers */
static void pin(void) {
  for (unsigned i = 0; i < daw_pool_threads(g_pool); i++) {
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(i, &set);
    if (sched_setaffinity(i ? daw_pool_tid(g_pool, i) : 0, sizeof set, &set)) {
      fprintf(stderr, "dawbench: thread %u not pinned\n", i);
    }
  }
}
static long g_gap_us;          /* --gap's: asleep between blocks */
static int g_spin;             /* --spin: the gap spun, not slept */
static unsigned char *g_evict; /* --evict's memory, walked a block */
static size_t g_evict_n;

/* every line of g_evict written: what the caches held is gone (written,
 * not read, so the plan's dirty lines are written back too) */
static void evict(void) {
  for (size_t i = 0; i < g_evict_n; i += 64) {
    g_evict[i]++;
  }
}
static void graph_open(GRAPH *g, DAW_PLAN *pl, double handoff);
static void graph_block(GRAPH *g, double d);
static void graph_hook(void *user, const uint64_t *op_ns, uint64_t serial_ns);

static int run(const DAW_PROJECT *p, uint32_t block, uint32_t tail_ms, RUN *r,
               double *open_us, FILE *dump) {
  static float buf[DAW_MAX_BLOCK * 2 * 8];
  char err[512];
  DAW_RENDER rd;
  const double t0 = now_us();
  DAW_HOST host = {.pool = g_pool};
  if (g_plugins) {
    daw_plugins_bridge(&host, 1);
  }
  const int opened =
      g_split ? daw_render_open_split(&rd, p, tail_ms, &host, err, sizeof err)
              : daw_render_open_host(&rd, p, tail_ms, &host, err, sizeof err);
  if (!opened) {
    fprintf(stderr, "dawbench: %s\n", err);
    return 0;
  }
  *open_us = now_us() - t0;
  rd.cut = !g_grid; /* the driver's quantum, not the song's grid */
  daw_plan_sleep(rd.plan, g_sleep_db);
  if (g_shuffle && !daw_plan_shuffle(rd.plan, g_shuffle)) {
    fprintf(stderr, "dawbench: out of memory\n");
    return 0;
  }
  if (g_graph) {
    graph_open(g_graph, rd.plan, g_handoff);
    daw_plan_profile_hook(rd.plan, graph_hook, g_graph);
  }
  r->n = 0;
  r->frames = 0;
  r->total = 0;
  r->hash = 0xcbf29ce484222325u;
  for (;;) {
    if (g_evict) {
      evict();
    }
    if (g_gap_us && g_spin) {
      const double until = now_us() + (double)g_gap_us;
      while (now_us() < until) {
      }
    } else if (g_gap_us) {
      const struct timespec ts = {g_gap_us / 1000000,
                                  g_gap_us % 1000000 * 1000};
      nanosleep(&ts, NULL);
    }
    const double a = now_us();
    const size_t n = daw_render_next(&rd, buf, block);
    const double d = now_us() - a;
    if (!n) {
      break;
    }
    if (r->n == r->cap) {
      r->cap = r->cap ? r->cap * 2 : 4096;
      r->block = realloc(r->block, r->cap * sizeof(double));
      if (!r->block) {
        fprintf(stderr, "dawbench: out of memory\n");
        exit(1);
      }
    }
    const unsigned char *b = (const unsigned char *)buf;
    for (size_t i = 0; i < n * 2 * sizeof(float); i++) {
      r->hash = (r->hash ^ b[i]) * 0x100000001b3u;
    }
    if (dump) {
      fwrite(buf, sizeof(float), n * 2, dump);
    }
    if (d > g_slow_us && g_slow_n < 16) { /* --slow: when they happen */
      g_slow[g_slow_n].at = r->n;
      g_slow[g_slow_n++].us = d;
    }
    r->block[r->n++] = d;
    if (g_graph) {
      graph_block(g_graph, d);
    }
    r->total += d;
    r->frames += n;
  }
  r->profiled = daw_plan_profile(rd.plan, r->phase);
  uint64_t wall, work;
  daw_plan_cost(rd.plan, &wall, &work);
  r->pool_wall = (double)wall / 1e3;
  r->pool_work = (double)work / 1e3;
  free(r->inst);
  r->n_inst = daw_plan_instances(rd.plan);
  r->n_bufs = daw_plan_buffers(rd.plan);
  r->n_slots = rd.ahead ? daw_plan_slots(rd.ahead) : 0;
  r->inst = calloc(r->n_inst ? r->n_inst : 1, sizeof(*r->inst));
  for (size_t i = 0; r->inst && i < r->n_inst; i++) {
    const DAW_DEVICE_TYPE *type;
    const void *data;
    daw_plan_instance(rd.plan, i, &r->inst[i].id, &type, &data);
    r->inst[i].type = type->id;
    r->inst[i].size = daw_plan_instance_size(rd.plan, i);
    daw_plan_profile_inst(rd.plan, i, &r->inst[i].c);
  }
  daw_render_close(&rd);
  return 1;
}

/* --- where the time went (a PROFILE=1 build) --------------------------- */

/* a device id's track (-1: the master) by walking the project; the band
 * splits' and MIDI merges' instances carry their rack's id in the low
 * bits (plan.c's BANDS_ID, MERGE_ID) */
static int chain_has(const DAW_CHAIN *c, uint32_t id) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    if (d->id == id) {
      return 1;
    }
    for (size_t k = 0; k < d->n_chains; k++) {
      if (chain_has(d->chains[k], id)) {
        return 1;
      }
    }
    for (size_t k = 0; k < d->n_returns; k++) {
      if (chain_has(d->returns[k], id)) {
        return 1;
      }
    }
  }
  return 0;
}

static int track_of(const DAW_PROJECT *p, uint32_t id) {
  id &= 0x3fffffffu;
  for (size_t i = 0; i < p->n_tracks; i++) {
    if (chain_has(&p->tracks[i]->chain, id)) {
      return (int)i;
    }
  }
  return -1;
}

typedef struct {
  const char *name;
  double ns;
  uint64_t calls;
  int n;
} ROW;

static int cmp_row(const void *a, const void *b) {
  const double x = ((const ROW *)a)->ns, y = ((const ROW *)b)->ns;
  return x < y ? 1 : x > y ? -1 : 0;
}

static void rows_add(ROW *rows, size_t *n, const char *name, double ns,
                     uint64_t calls) {
  for (size_t i = 0; i < *n; i++) {
    if (!strcmp(rows[i].name, name)) {
      rows[i].ns += ns;
      rows[i].calls += calls;
      rows[i].n++;
      return;
    }
  }
  rows[(*n)++] = (ROW){name, ns, calls, 1};
}

static void rows_print(const char *title, ROW *rows, size_t n, size_t top,
                       double total_ns, double audio_s) {
  qsort(rows, n, sizeof(*rows), cmp_row);
  printf("  %-28s %5s %9s %7s %8s\n", title, "n", "ms", "%", "% core");
  for (size_t i = 0; i < n && i < top; i++) {
    printf("  %-28.28s %5d %9.1f %6.1f%% %7.2f%%\n", rows[i].name, rows[i].n,
           rows[i].ns / 1e6, 100 * rows[i].ns / total_ns,
           100 * rows[i].ns / 1e9 / audio_s);
  }
}

static void profile(const DAW_PROJECT *p, const RUN *r, double audio_s) {
  const double total = r->total * 1e3; /* ns */
  double in_plan = 0;
  size_t n = 0;
  ROW *rows =
      calloc(r->n_inst + DAW_PROF_PHASES + p->n_tracks + 2, sizeof(*rows));
  char (*names)[96] = calloc(r->n_inst + 1, sizeof(*names));
  if (!rows || !names) {
    fprintf(stderr, "dawbench: out of memory\n");
    exit(1);
  }
  printf("\n  where %.1f ms went (%%: of the render, %% core: of a core "
         "while it plays)\n",
         total / 1e6);
  /* by device type, with the plan's own steps among them */
  for (size_t i = 0; i < r->n_inst; i++) {
    rows_add(rows, &n, r->inst[i].type, (double)r->inst[i].c.ns,
             r->inst[i].c.calls);
    in_plan += (double)r->inst[i].c.ns;
  }
  for (int k = 0; k < DAW_PROF_PHASES; k++) {
    if (r->phase[k].calls) {
      rows_add(rows, &n, daw_prof_names[k], (double)r->phase[k].ns,
               r->phase[k].calls);
      in_plan += (double)r->phase[k].ns;
    }
  }
  rows_add(rows, &n, "(outside the plan)", total - in_plan, 0);
  rows_print("by device type / plan step", rows, n, 64, total, audio_s);
  /* by track (a group's or a return's own chain: its devices alone) */
  n = 0;
  for (size_t i = 0; i < r->n_inst; i++) {
    const int t = track_of(p, r->inst[i].id);
    rows_add(rows, &n, t < 0 ? "(master)" : p->tracks[t]->name,
             (double)r->inst[i].c.ns, r->inst[i].c.calls);
  }
  printf("\n");
  rows_print("by track (its devices)", rows, n, 20, total, audio_s);
  /* the costliest instances */
  n = 0;
  for (size_t i = 0; i < r->n_inst; i++) {
    const int t = track_of(p, r->inst[i].id);
    snprintf(names[i], sizeof names[i], "%s: %s",
             t < 0 ? "master" : p->tracks[t]->name, r->inst[i].type);
    rows[n++] = (ROW){names[i], (double)r->inst[i].c.ns, r->inst[i].c.calls, 1};
  }
  printf("\n");
  rows_print("instances", rows, n, 20, total, audio_s);
  free(rows);
  free(names);
}

/* --- the working set (--census) ---------------------------------------- */

typedef struct {
  const char *type;
  size_t n, bytes, largest;
} CENSUS;

static int cmp_census(const void *a, const void *b) {
  const size_t x = ((const CENSUS *)a)->bytes, y = ((const CENSUS *)b)->bytes;
  return x < y ? 1 : x > y ? -1 : 0;
}

static void census(const RUN *r, uint32_t block) {
  CENSUS *rows = calloc(r->n_inst + 1, sizeof(*rows));
  size_t n = 0, total = 0;
  if (!rows) {
    fprintf(stderr, "dawbench: out of memory\n");
    exit(1);
  }
  for (size_t i = 0; i < r->n_inst; i++) {
    size_t k = 0;
    while (k < n && strcmp(rows[k].type, r->inst[i].type)) {
      k++;
    }
    if (k == n) {
      rows[n++].type = r->inst[i].type;
    }
    rows[k].n++;
    rows[k].bytes += r->inst[i].size;
    if (r->inst[i].size > rows[k].largest) {
      rows[k].largest = r->inst[i].size;
    }
    total += r->inst[i].size;
  }
  qsort(rows, n, sizeof(*rows), cmp_census);
  printf("\n  the working set: states by device type (size())\n");
  printf("  %-28s %5s %10s %10s\n", "type", "n", "KB", "largest KB");
  for (size_t k = 0; k < n; k++) {
    printf("  %-28.28s %5zu %10.1f %10.1f\n", rows[k].type, rows[k].n,
           rows[k].bytes / 1024.0, rows[k].largest / 1024.0);
  }
  const size_t blk = block < DAW_MAX_BLOCK ? block : DAW_MAX_BLOCK;
  printf("  %-28s %5zu %10.1f\n", "(all states)", r->n_inst, total / 1024.0);
  printf("  %-28s %5zu %10.1f %10.1f  (allocated; touched a %u-frame "
         "block)\n",
         "(the plan's buffers)", r->n_bufs,
         r->n_bufs * (double)DAW_MAX_BLOCK * 2 * sizeof(float) / 1024.0,
         r->n_bufs * (double)blk * 2 * sizeof(float) / 1024.0, (unsigned)blk);
  free(rows);
}

/* --- the plan on paper on several threads (--graph) -------------------- */

#define G_THREADS 4 /* 2, 4, 8 and the critical path */
static const int g_threads[G_THREADS] = {2, 4, 8, 0};

struct GRAPH {
  DAW_PLAN *pl;
  size_t n_ops, n_tasks;
  uint32_t *task_of;       /* by op */
  uint32_t *dep_at, *deps; /* the tasks a task waits for */
  uint32_t *out_at, *outs; /* the tasks waiting for it */
  /* a process's: the tasks' time, longest path from it, waits left,
   * when ready; the heap of ready tasks */
  double *w, *bl, *ready;
  uint32_t *left, *heap;
  size_t n_heap;
  double handoff; /* ns */
  /* this block's so far: the ops' and steps' time measured, on paper per
   * thread count; the hook's own time */
  double measured, sim[G_THREADS], hook_ns;
  uint64_t calls;
  /* per block, per thread count (us) */
  double *blocks[G_THREADS], *one; /* one: measured, less the hook */
  size_t n_blocks, cap_blocks;
  size_t edges, max_width, n_bufs;
  unsigned char *on_path;
  const char **op_kind; /* daw_plan_op's, kept: the plan's gone by print */
  uint32_t *op_dev;
  double *crit_ns; /* by op: its time while on a process's critical path */
};

static void *xcalloc(size_t n, size_t size) {
  void *p = calloc(n ? n : 1, size);
  if (!p) {
    fprintf(stderr, "dawbench: out of memory\n");
    exit(1);
  }
  return p;
}

static void graph_open(GRAPH *g, DAW_PLAN *pl, double handoff) {
  memset(g, 0, sizeof *g);
  g->pl = pl;
  g->handoff = handoff;
  const size_t n = g->n_ops = daw_plan_ops(pl);
  g->n_bufs = daw_plan_buffers(pl);
  g->task_of = xcalloc(n, sizeof(uint32_t));
  g->op_kind = xcalloc(n, sizeof(char *));
  g->op_dev = xcalloc(n, sizeof(uint32_t));
  for (size_t i = 0; i < n; i++) {
    g->op_kind[i] = daw_plan_op(pl, i, &g->op_dev[i]);
  }
  uint32_t *n_out = xcalloc(n, sizeof(uint32_t));
  for (size_t i = 0; i < n; i++) {
    size_t nd;
    const uint32_t *d = daw_plan_op_deps(pl, i, &nd);
    for (size_t k = 0; k < nd; k++) {
      n_out[d[k]]++;
    }
  }
  /* a run: an op waiting only for the one before, the only one waiting
   * for that -- its first op's waits are the task's */
  uint32_t *first = xcalloc(n, sizeof(uint32_t));
  for (size_t i = 0; i < n; i++) {
    size_t nd;
    const uint32_t *d = daw_plan_op_deps(pl, i, &nd);
    if (nd == 1 && n_out[d[0]] == 1) {
      g->task_of[i] = g->task_of[d[0]];
    } else {
      first[g->n_tasks] = (uint32_t)i;
      g->task_of[i] = (uint32_t)g->n_tasks++;
    }
  }
  const size_t t = g->n_tasks;
  g->dep_at = xcalloc(t + 1, sizeof(uint32_t));
  g->deps = xcalloc(n * 4 + 1, sizeof(uint32_t));
  size_t nd_all = 0;
  for (size_t k = 0; k < t; k++) {
    g->dep_at[k] = (uint32_t)nd_all;
    size_t nd;
    const uint32_t *d = daw_plan_op_deps(pl, first[k], &nd);
    for (size_t j = 0; j < nd; j++) {
      const uint32_t dt = g->task_of[d[j]];
      int seen = 0;
      for (size_t q = g->dep_at[k]; q < nd_all; q++) {
        seen |= g->deps[q] == dt;
      }
      if (!seen) {
        if (nd_all >= n * 4) {
          g->deps = realloc(g->deps, (nd_all * 2 + 1) * sizeof(uint32_t));
        }
        g->deps[nd_all++] = dt;
      }
    }
  }
  g->dep_at[t] = (uint32_t)nd_all;
  g->edges = nd_all;
  uint32_t *cnt = xcalloc(t + 1, sizeof(uint32_t));
  for (size_t q = 0; q < nd_all; q++) {
    cnt[g->deps[q]]++;
  }
  g->out_at = xcalloc(t + 1, sizeof(uint32_t));
  for (size_t k = 0; k < t; k++) {
    g->out_at[k + 1] = g->out_at[k] + cnt[k];
    cnt[k] = g->out_at[k];
  }
  g->outs = xcalloc(nd_all, sizeof(uint32_t));
  for (size_t k = 0; k < t; k++) {
    for (size_t q = g->dep_at[k]; q < g->dep_at[k + 1]; q++) {
      g->outs[cnt[g->deps[q]]++] = (uint32_t)k;
    }
  }
  /* the widest level (tasks by depth) */
  uint32_t *depth = xcalloc(t, sizeof(uint32_t)), *at = xcalloc(t + 1, 4);
  for (size_t k = 0; k < t; k++) {
    for (size_t q = g->dep_at[k]; q < g->dep_at[k + 1]; q++) {
      const uint32_t dd = depth[g->deps[q]] + 1;
      depth[k] = dd > depth[k] ? dd : depth[k];
    }
    if (++at[depth[k]] > g->max_width) {
      g->max_width = at[depth[k]];
    }
  }
  free(depth);
  free(at);
  free(cnt);
  free(first);
  free(n_out);
  g->w = xcalloc(t, sizeof(double));
  g->bl = xcalloc(t, sizeof(double));
  g->ready = xcalloc(t, sizeof(double));
  g->left = xcalloc(t, sizeof(uint32_t));
  g->heap = xcalloc(t, sizeof(uint32_t));
  g->crit_ns = xcalloc(n, sizeof(double));
  g->on_path = xcalloc(t, 1);
}

static void heap_push(GRAPH *g, uint32_t k) {
  size_t i = g->n_heap++;
  while (i && g->bl[g->heap[(i - 1) / 2]] < g->bl[k]) {
    g->heap[i] = g->heap[(i - 1) / 2];
    i = (i - 1) / 2;
  }
  g->heap[i] = k;
}

static uint32_t heap_pop(GRAPH *g) {
  const uint32_t top = g->heap[0], last = g->heap[--g->n_heap];
  size_t i = 0;
  for (;;) {
    size_t c = 2 * i + 1;
    if (c >= g->n_heap) {
      break;
    }
    if (c + 1 < g->n_heap && g->bl[g->heap[c + 1]] > g->bl[g->heap[c]]) {
      c++;
    }
    if (g->bl[g->heap[c]] <= g->bl[last]) {
      break;
    }
    g->heap[i] = g->heap[c];
    i = c;
  }
  if (g->n_heap) {
    g->heap[i] = last;
  }
  return top;
}

/* the tasks (w, bl set) on p threads: when the last ends (ns) */
static double simulate(GRAPH *g, int p) {
  const size_t t = g->n_tasks;
  double until[16];
  int64_t cur[16];
  g->n_heap = 0;
  for (size_t k = 0; k < t; k++) {
    g->left[k] = g->dep_at[k + 1] - g->dep_at[k];
    if (!g->left[k]) {
      g->ready[k] = 0;
      heap_push(g, (uint32_t)k);
    }
  }
  /* the calling thread starts at once, the others are woken */
  for (int i = 0; i < p; i++) {
    cur[i] = -1;
    until[i] = i ? g->handoff : 0;
  }
  double end = 0;
  size_t done = 0;
  int fresh = 1; /* the calling thread's first: its own */
  while (done < t) {
    /* idle threads take from the queue */
    for (int i = 0; i < p && g->n_heap; i++) {
      if (cur[i] < 0) {
        const uint32_t k = heap_pop(g);
        const double from = g->ready[k] + (fresh && !i ? 0 : g->handoff);
        fresh = 0;
        const double start = until[i] > from ? until[i] : from;
        cur[i] = k;
        until[i] = start + g->w[k];
      }
    }
    /* the next to end */
    int e = -1;
    for (int i = 0; i < p; i++) {
      if (cur[i] >= 0 && (e < 0 || until[i] < until[e])) {
        e = i;
      }
    }
    if (e < 0) {
      fprintf(stderr, "dawbench: the tasks wait in a loop\n");
      exit(1);
    }
    const uint32_t k = (uint32_t)cur[e];
    const double f = until[e];
    end = f > end ? f : end;
    done++;
    cur[e] = -1;
    int64_t mine = -1;
    for (size_t q = g->out_at[k]; q < g->out_at[k + 1]; q++) {
      const uint32_t o = g->outs[q];
      if (--g->left[o]) {
        continue;
      }
      g->ready[o] = f;
      if (mine < 0 || g->bl[o] > g->bl[mine]) {
        if (mine >= 0) {
          heap_push(g, (uint32_t)mine);
        }
        mine = o;
      } else {
        heap_push(g, o);
      }
    }
    if (mine >= 0) { /* goes on with it, no hand-off */
      cur[e] = mine;
      until[e] = f + g->w[mine];
    } else {
      /* idle from f: what it picks up next comes a hand-off later */
      until[e] = f;
    }
    /* an idle thread waits from when it went idle; one woken pays the
     * hand-off from the task's readiness (above) */
  }
  return end;
}

static void graph_hook(void *user, const uint64_t *op_ns, uint64_t serial_ns) {
  GRAPH *g = user;
  const double h0 = now_us();
  const size_t t = g->n_tasks;
  memset(g->w, 0, t * sizeof(double));
  double sum = 0;
  for (size_t i = 0; i < g->n_ops; i++) {
    g->w[g->task_of[i]] += (double)op_ns[i];
    sum += (double)op_ns[i];
  }
  double crit = 0;
  for (size_t k = t; k-- > 0;) {
    double m = 0;
    for (size_t q = g->out_at[k]; q < g->out_at[k + 1]; q++) {
      m = g->bl[g->outs[q]] > m ? g->bl[g->outs[q]] : m;
    }
    g->bl[k] = g->w[k] + m;
    crit = g->bl[k] > crit ? g->bl[k] : crit;
  }
  /* the critical path, from its first task down the longest */
  int64_t c = -1;
  for (size_t k = 0; k < t; k++) {
    if (g->dep_at[k + 1] == g->dep_at[k] && (c < 0 || g->bl[k] > g->bl[c])) {
      c = (int64_t)k;
    }
  }
  while (c >= 0) {
    g->on_path[c] = 1;
    int64_t next = -1;
    for (size_t q = g->out_at[c]; q < g->out_at[c + 1]; q++) {
      const uint32_t o = g->outs[q];
      if (next < 0 || g->bl[o] > g->bl[next]) {
        next = o;
      }
    }
    c = next;
  }
  for (size_t i = 0; i < g->n_ops; i++) {
    if (g->on_path[g->task_of[i]]) {
      g->crit_ns[i] += (double)op_ns[i];
    }
  }
  memset(g->on_path, 0, t);
  g->measured += sum + (double)serial_ns;
  for (int j = 0; j < G_THREADS; j++) {
    g->sim[j] +=
        (double)serial_ns + (g_threads[j] ? simulate(g, g_threads[j]) : crit);
  }
  g->calls++;
  g->hook_ns += (now_us() - h0) * 1e3;
}

/* the block measured d us (the hook's own time in it): on paper */
static void graph_block(GRAPH *g, double d) {
  if (g->n_blocks == g->cap_blocks) {
    g->cap_blocks = g->cap_blocks ? g->cap_blocks * 2 : 4096;
    g->one = realloc(g->one, g->cap_blocks * sizeof(double));
    for (int j = 0; j < G_THREADS; j++) {
      g->blocks[j] = realloc(g->blocks[j], g->cap_blocks * sizeof(double));
      if (!g->blocks[j] || !g->one) {
        fprintf(stderr, "dawbench: out of memory\n");
        exit(1);
      }
    }
  }
  g->one[g->n_blocks] = d - g->hook_ns / 1e3;
  const double outside = g->one[g->n_blocks] - g->measured / 1e3;
  for (int j = 0; j < G_THREADS; j++) {
    g->blocks[j][g->n_blocks] = (outside > 0 ? outside : 0) + g->sim[j] / 1e3;
    g->sim[j] = 0;
  }
  g->n_blocks++;
  g->measured = g->hook_ns = 0;
}

static void graph_print(GRAPH *g, const DAW_PROJECT *p, double audio_s,
                        double dl) {
  double one = 0;
  for (size_t i = 0; i < g->n_blocks; i++) {
    one += g->one[i];
  }
  printf("\n  on paper (--graph): %zu ops in %zu tasks, %zu waits, the widest "
         "level %zu, %zu buffers; %.2f processes a block; hand-off %.0f ns\n",
         g->n_ops, g->n_tasks, g->edges, g->max_width, g->n_bufs,
         (double)g->calls / (double)(g->n_blocks ? g->n_blocks : 1),
         g->handoff);
  printf("  %-12s %9s %7s %8s %8s %8s %8s\n", "threads", "render ms", "% core",
         "blk med", "blk p99", "blk max", "speedup");
  for (int j = -1; j < G_THREADS; j++) {
    double *b = j < 0 ? g->one : g->blocks[j];
    const size_t n = g->n_blocks;
    double tot = 0;
    for (size_t i = 0; i < n; i++) {
      tot += b[i];
    }
    qsort(b, n, sizeof(double), cmp_double);
    char name[32];
    if (j < 0) {
      snprintf(name, sizeof name, "1 (measured)");
    } else if (g_threads[j]) {
      snprintf(name, sizeof name, "%d", g_threads[j]);
    } else {
      snprintf(name, sizeof name, "crit. path");
    }
    printf("  %-12s %9.1f %6.1f%% %6.1fus %6.1fus %6.0fus %7.2fx\n", name,
           tot / 1e3, 100.0 * tot / 1e6 / audio_s, b[n / 2], b[n * 99 / 100],
           b[n - 1], one / tot);
  }
  printf("  (deadline %.0f us)\n", dl);
  /* what the critical paths were made of: by track, the master's by kind */
  ROW *rows = xcalloc(g->n_ops + 1, sizeof(ROW));
  char (*names)[96] = xcalloc(g->n_ops + 1, sizeof(*names));
  size_t nr = 0;
  double crit = 0;
  for (size_t i = 0; i < g->n_ops; i++) {
    if (!g->crit_ns[i]) {
      continue;
    }
    const uint32_t id = g->op_dev[i];
    const char *kind = g->op_kind[i];
    const int tr = id ? track_of(p, id) : -2;
    snprintf(names[i], sizeof names[i], "%s",
             tr >= 0    ? p->tracks[tr]->name
             : tr == -1 ? "(master)"
                        : kind);
    rows_add(rows, &nr, names[i], g->crit_ns[i], 0);
    crit += g->crit_ns[i];
  }
  printf("\n");
  rows_print("critical path (devices: track)", rows, nr, 15, crit, audio_s);
  free(rows);
  free(names);
}

/* c's devices and chains all on */
static void chain_on(DAW_CHAIN *c) {
  c->mixer.mute = 0;
  for (size_t i = 0; i < c->n_devices; i++) {
    DAW_DEVICE *d = c->devices[i];
    d->bypass = 0;
    for (size_t k = 0; k < daw_rack_inner_n(d); k++) {
      chain_on(daw_rack_inner(d, k));
    }
  }
}

static int fx_on, clips_on;

static void all_on(DAW_PROJECT *p) {
  for (size_t i = 0; i < p->n_tracks; i++) {
    DAW_TRACK *t = p->tracks[i];
    if (fx_on) {
      chain_on(&t->chain);
    }
    for (size_t k = 0; clips_on && k < t->n_clips; k++) {
      t->clips[k]->muted = 0;
    }
  }
  if (fx_on) {
    chain_on(&p->master);
  }
}

int main(int argc, char **argv) {
  uint32_t block = 256, tail_ms = 1000;
  int runs = 3;
  const char *paths[64], *dump_path = NULL;
  int n_paths = 0, graph = 0, want_census = 0, want_pin = 0;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--block") && i + 1 < argc) {
      block = (uint32_t)strtoul(argv[++i], NULL, 10);
    } else if (!strcmp(argv[i], "--runs") && i + 1 < argc) {
      runs = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--tail-ms") && i + 1 < argc) {
      tail_ms = (uint32_t)strtoul(argv[++i], NULL, 10);
    } else if (!strcmp(argv[i], "--sleep") && i + 1 < argc) {
      g_sleep_db = strtof(argv[++i], NULL);
    } else if (!strcmp(argv[i], "--threads") && i + 1 < argc) {
      const unsigned n = (unsigned)strtoul(argv[++i], NULL, 10);
      if (n > 1 && !(g_pool = daw_pool_new(n))) {
        fprintf(stderr, "dawbench: no pool of %u threads\n", n);
        return 1;
      }
    } else if (!strcmp(argv[i], "--shuffle") && i + 1 < argc) {
      g_shuffle = strtoull(argv[++i], NULL, 0);
    } else if (!strcmp(argv[i], "--graph")) {
      graph = 1;
    } else if (!strcmp(argv[i], "--gap") && i + 1 < argc) {
      g_gap_us = strtol(argv[++i], NULL, 10);
    } else if (!strcmp(argv[i], "--spin")) {
      g_spin = 1;
    } else if (!strcmp(argv[i], "--pin")) {
      want_pin = 1;
    } else if (!strcmp(argv[i], "--census")) {
      want_census = 1;
    } else if (!strcmp(argv[i], "--evict") && i + 1 < argc) {
      g_evict_n = (size_t)strtoul(argv[++i], NULL, 10) << 20;
      if (!g_evict_n || !(g_evict = calloc(g_evict_n, 1))) {
        fprintf(stderr, "dawbench: no %zu bytes to evict with\n", g_evict_n);
        return 1;
      }
    } else if (!strcmp(argv[i], "--split")) {
      g_split = 1;
    } else if (!strcmp(argv[i], "--fx-on")) {
      fx_on = 1;
    } else if (!strcmp(argv[i], "--clips-on")) {
      clips_on = 1;
    } else if (!strcmp(argv[i], "--slow") && i + 1 < argc) {
      g_slow_us = atof(argv[++i]);
    } else if (!strcmp(argv[i], "--grid")) {
      g_grid = 1;
    } else if (!strcmp(argv[i], "--plugins")) {
      g_plugins = 1;
    } else if (!strcmp(argv[i], "--handoff") && i + 1 < argc) {
      g_handoff = strtod(argv[++i], NULL);
    } else if (!strcmp(argv[i], "--dump") && i + 1 < argc) {
      dump_path = argv[++i];
    } else if (argv[i][0] != '-' && n_paths < 64) {
      paths[n_paths++] = argv[i];
    } else {
      n_paths = 0;
      break;
    }
  }
  if (!n_paths || block < 1 || block > DAW_MAX_BLOCK * 8 || runs < 1) {
    fprintf(stderr, "usage: dawbench PROJECT... [--block N] [--runs N] "
                    "[--tail-ms N] [--dump F] [--sleep DB] [--graph] "
                    "[--handoff NS] [--shuffle SEED] [--threads N] "
                    "[--plugins] [--grid] [--census] [--evict MB] [--pin] "
                    "[--gap US [--spin]] [--split]\n");
    return 2;
  }
  if (want_pin && g_pool) {
    pin();
  }
  if (g_plugins && !daw_plugins_init()) {
    fprintf(stderr, "dawbench: no plugins (ctui-daw-vst3, its cache)\n");
    return 1;
  }
  printf("%-10s %8s %8s %8s %9s %7s %8s %8s %8s %8s  %s\n", "project",
         "load ms", "plan ms", "audio s", "render ms", "% core", "blk med",
         "blk p99", "blk max", "deadline", "hash");
  for (int k = 0; k < n_paths; k++) {
    char err[512], warn[2048] = "";
    const double t0 = now_us();
    DAW_PROJECT *p =
        daw_project_load(paths[k], 0, err, sizeof err, warn, sizeof warn);
    const double load_us = now_us() - t0;
    if (!p) {
      fprintf(stderr, "dawbench: %s: %s\n", paths[k], err);
      return 1;
    }
    if (warn[0]) {
      fprintf(stderr, "dawbench: %s: %s", paths[k], warn);
    }
    all_on(p);
    if (g_plugins) {
      char report[2048] = "";
      daw_plugins_resolve(p, report, sizeof report);
      fprintf(stderr, "%s", report);
    }
    RUN best = {0}, cur = {0};
    double open_us = 0, best_open = 1e30;
    for (int i = 0; i < runs; i++) {
      FILE *dump = NULL;
      if (dump_path && i == runs - 1 && !(dump = fopen(dump_path, "wb"))) {
        fprintf(stderr, "dawbench: %s: cannot write\n", dump_path);
        return 1;
      }
      const int ok = run(p, block, tail_ms, &cur, &open_us, dump);
      if (dump) {
        fclose(dump);
      }
      if (!ok) {
        return 1;
      }
      best_open = open_us < best_open ? open_us : best_open;
      if (!i || cur.total < best.total) {
        RUN t = best;
        best = cur;
        cur = t;
      }
    }
    qsort(best.block, best.n, sizeof(double), cmp_double);
    const double audio_s = (double)best.frames / p->rate;
    const char *name = strrchr(paths[k], '/');
    name = name && name[1] ? name + 1 : paths[k];
    printf("%-10.10s %8.1f %8.1f %8.2f %9.1f %6.1f%% %6.1fus %6.1fus "
           "%6.0fus %6.0fus  %016llx\n",
           name, load_us / 1e3, best_open / 1e3, audio_s, best.total / 1e3,
           100.0 * best.total / 1e6 / audio_s, best.block[best.n / 2],
           best.block[best.n * 99 / 100], best.block[best.n - 1],
           1e6 * block / p->rate, (unsigned long long)best.hash);
    size_t over = 0;
    while (over < best.n &&
           best.block[best.n - 1 - over] > 1e6 * block / p->rate) {
      over++;
    }
    printf("  over the deadline: %zu of %zu blocks\n", over, best.n);
    for (int i = 0; i < g_slow_n; i++) {
      printf("  slow: block %zu (%.3f s) %.0f us\n", g_slow[i].at,
             (double)g_slow[i].at * block / p->rate, g_slow[i].us);
    }
    if (g_split) {
      printf("  ahead: %zu of %zu tracks\n", best.n_slots, p->n_tracks);
    }
    if (g_pool) {
      /* the threads' summed work against the same plan on one: what
       * running on several costs (caches, a task moving cores) */
      printf("  the pool: %.1f ms on the caller, %.1f ms of work\n",
             best.pool_wall / 1e3, best.pool_work / 1e3);
    }
    if (want_census) {
      census(&best, g_grid ? DAW_MAX_BLOCK : block);
    }
    if (best.profiled) {
      profile(p, &best, audio_s);
      printf("\n");
    }
    if (graph && best.profiled) {
      /* once more, timed op by op: the measured blocks are this run's */
      GRAPH g;
      g_graph = &g;
      if (!run(p, block, tail_ms, &cur, &open_us, NULL)) {
        return 1;
      }
      g_graph = NULL;
      graph_print(&g, p, audio_s, 1e6 * block / p->rate);
      printf("\n");
    } else if (graph) {
      fprintf(stderr, "dawbench: --graph wants a PROFILE=1 build\n");
    }
    free(best.block);
    free(cur.block);
    free(best.inst);
    free(cur.inst);
    daw_project_free(p);
  }
  free(g_evict);
  if (g_plugins) {
    daw_plugins_fini();
  }
  return 0;
}
