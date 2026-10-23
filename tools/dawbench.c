/* dawbench: a project's render timed the way the realtime thread plays
 * it (session 51) -- a block of the driver's quantum at a time, each
 * timed -- for measuring the engine. Samples are read whole (no
 * streaming), no plugins: the engine and c-µdsp alone.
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
 * by the plan's own steps and ops, by track, and the costliest instances. */

#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "engine/plan.h"
#include "engine/render.h"
#include "import/project.h"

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
} RUN;

static float g_sleep_db = 0.0f; /* --sleep's; 0 off */

static int run(const DAW_PROJECT *p, uint32_t block, uint32_t tail_ms, RUN *r,
               double *open_us, FILE *dump) {
  static float buf[DAW_MAX_BLOCK * 2 * 8];
  char err[512];
  DAW_RENDER rd;
  const double t0 = now_us();
  if (!daw_render_open(&rd, p, tail_ms, err, sizeof err)) {
    fprintf(stderr, "dawbench: %s\n", err);
    return 0;
  }
  *open_us = now_us() - t0;
  daw_plan_sleep(rd.plan, g_sleep_db);
  r->n = 0;
  r->frames = 0;
  r->total = 0;
  r->hash = 0xcbf29ce484222325u;
  for (;;) {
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
    r->block[r->n++] = d;
    r->total += d;
    r->frames += n;
  }
  r->profiled = daw_plan_profile(rd.plan, r->phase);
  free(r->inst);
  r->n_inst = daw_plan_instances(rd.plan);
  r->inst = calloc(r->n_inst ? r->n_inst : 1, sizeof(*r->inst));
  for (size_t i = 0; r->inst && i < r->n_inst; i++) {
    const DAW_DEVICE_TYPE *type;
    const void *data;
    daw_plan_instance(rd.plan, i, &r->inst[i].id, &type, &data);
    r->inst[i].type = type->id;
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

int main(int argc, char **argv) {
  uint32_t block = 256, tail_ms = 1000;
  int runs = 3;
  const char *paths[64], *dump_path = NULL;
  int n_paths = 0;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--block") && i + 1 < argc) {
      block = (uint32_t)strtoul(argv[++i], NULL, 10);
    } else if (!strcmp(argv[i], "--runs") && i + 1 < argc) {
      runs = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--tail-ms") && i + 1 < argc) {
      tail_ms = (uint32_t)strtoul(argv[++i], NULL, 10);
    } else if (!strcmp(argv[i], "--sleep") && i + 1 < argc) {
      g_sleep_db = strtof(argv[++i], NULL);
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
                    "[--tail-ms N] [--dump F] [--sleep DB]\n");
    return 2;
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
    if (best.profiled) {
      profile(p, &best, audio_s);
      printf("\n");
    }
    free(best.block);
    free(cur.block);
    free(best.inst);
    free(cur.inst);
    daw_project_free(p);
  }
  return 0;
}
