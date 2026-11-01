#include "plan_internal.h"

/* --- the ops' dependencies (ctui-wm's notes/daw-threads.md p0, p1) -----
 * What each op waits for when the ops run on several threads: for each
 * thing it reads -- a buffer, an instance's state (a band split's parts
 * read its first's), a meter, a stem, an audio track's player -- the
 * last op before it to write that; for each it writes, that op too and
 * every op that read it since (a rack's input copied out before the
 * buffer's cleared). The discard, the zero buffer and the stems' scratch
 * don't count (per thread then, or never written). */

typedef struct {
  uint32_t op, next; /* a reader since the last write; next: UINT32_MAX */
} READER;

typedef struct {
  uint32_t *last;    /* by thing: the op that wrote it last, UINT32_MAX */
  uint32_t *readers; /* by thing: its readers since (a list in rd) */
  READER *rd;
  size_t n_rd, cap_rd;
  uint32_t buf0, inst0, meter0, stem0, audio0, n;
  uint32_t *deps;
  size_t n_deps, cap_deps;
  int failed;
} DEPS;

static void dep_add(DEPS *d, size_t from, uint32_t op) {
  for (size_t k = from; k < d->n_deps; k++) {
    if (d->deps[k] == op) {
      return;
    }
  }
  if (!daw_plan_grow(&d->deps, &d->cap_deps, d->n_deps, sizeof(uint32_t))) {
    d->failed = 1;
    return;
  }
  d->deps[d->n_deps++] = op;
}

static uint32_t buf_thing(const DAW_PLAN *pl, const DEPS *d, uint32_t buf) {
  return buf < pl->n_bufs && buf != pl->discard ? d->buf0 + buf : UINT32_MAX;
}

/* an op's reads and writes, worked out before they're applied */
typedef struct {
  uint32_t r[DAW_MAX_BUSES + 4], w[2];
  int nr, nw;
} USES;

static void reads(const DEPS *d, USES *u, uint32_t thing) {
  if (thing < d->n && u->nr < (int)(sizeof u->r / sizeof u->r[0])) {
    u->r[u->nr++] = thing;
  }
}

static void writes(const DEPS *d, USES *u, uint32_t thing) {
  if (thing < d->n) {
    u->w[u->nw++] = thing;
  }
}

static void uses_of(const DAW_PLAN *pl, const DEPS *d, const OP *op, USES *u) {
  u->nr = u->nw = 0;
  const uint32_t dst = buf_thing(pl, d, op->dst);
  const uint32_t src = buf_thing(pl, d, op->src);
  switch (op->kind) {
  case OP_CLEAR:
    writes(d, u, dst);
    break;
  case OP_COPY:
    reads(d, u, src);
    writes(d, u, dst);
    break;
  case OP_DEVICE: {
    const INST *in = &pl->inst[op->inst];
    reads(d, u, dst);
    for (uint32_t k = 0; k < in->n_in; k++) {
      if (in->in_buf[k] != BUF_MAIN) {
        reads(d, u, buf_thing(pl, d, in->in_buf[k]));
      }
    }
    reads(d, u, d->inst0 + op->inst);
    writes(d, u, dst);
    writes(d, u, d->inst0 + op->inst);
    break;
  }
  case OP_SPLIT:
    reads(d, u, src);
    if (daw_rack_banded(op->split)) {
      reads(d, u, d->inst0 + op->inst);
      if (op->part == 0) {
        writes(d, u, d->inst0 + op->inst);
      }
    }
    writes(d, u, dst);
    break;
  case OP_MIX:
    reads(d, u, src);
    reads(d, u, dst);
    writes(d, u, dst);
    break;
  case OP_SCALE:
  case OP_DELAY:
    reads(d, u, dst);
    writes(d, u, dst);
    break;
  case OP_METER:
    reads(d, u, src);
    reads(d, u, d->meter0 + op->inst);
    writes(d, u, d->meter0 + op->inst);
    break;
  case OP_STEM:
    reads(d, u, src);
    reads(d, u, d->stem0 + op->inst);
    writes(d, u, d->stem0 + op->inst);
    break;
  case OP_AUDIO:
    reads(d, u, d->audio0 + op->inst);
    writes(d, u, dst);
    writes(d, u, d->audio0 + op->inst);
    break;
  case OP_TAKE:
    writes(d, u, dst);
    break;
  }
}

static int written(const USES *u, uint32_t thing) {
  for (int k = 0; k < u->nw; k++) {
    if (u->w[k] == thing) {
      return 1;
    }
  }
  return 0;
}

static void deps_op(DEPS *d, uint32_t i, const USES *u) {
  const size_t from = d->n_deps;
  for (int k = 0; k < u->nr; k++) {
    if (d->last[u->r[k]] != UINT32_MAX) {
      dep_add(d, from, d->last[u->r[k]]);
    }
  }
  for (int k = 0; k < u->nw; k++) {
    const uint32_t t = u->w[k];
    if (d->last[t] != UINT32_MAX) {
      dep_add(d, from, d->last[t]);
    }
    for (uint32_t r = d->readers[t]; r != UINT32_MAX; r = d->rd[r].next) {
      if (d->rd[r].op != i) {
        dep_add(d, from, d->rd[r].op);
      }
    }
  }
  for (int k = 0; k < u->nr; k++) {
    const uint32_t t = u->r[k];
    if (written(u, t)) {
      continue;
    }
    if (!daw_plan_grow(&d->rd, &d->cap_rd, d->n_rd, sizeof(READER))) {
      d->failed = 1;
      return;
    }
    d->rd[d->n_rd] = (READER){i, d->readers[t]};
    d->readers[t] = (uint32_t)d->n_rd++;
  }
  for (int k = 0; k < u->nw; k++) {
    d->last[u->w[k]] = i;
    d->readers[u->w[k]] = UINT32_MAX;
  }
}

/* a pool's run state (p2): each task's waits left, the queue, the edges
 * freed, the threads' scratch -- thread 0's the plan's own */
void daw_plan_scratch_free(DAW_PLAN *pl) {
  for (unsigned k = 1; k < pl->n_scratch; k++) {
    free(pl->scratch[k].ramp2);
    free(pl->scratch[k].stem_buf);
    free(pl->scratch[k].discard);
  }
  free(pl->scratch);
  free(pl->busy);
  free(pl->parks);
  free(pl->n_park);
  pl->scratch = NULL;
  pl->busy = NULL;
  pl->parks = NULL;
  pl->n_park = NULL;
  pl->n_scratch = 0;
}

static uint32_t async_count(const DAW_PLAN *pl) {
  uint32_t n = 0;
  for (size_t i = 0; i < pl->n_inst; i++) {
    n += pl->inst[i].type->start != NULL;
  }
  return n;
}

static int pool_alloc(DAW_PLAN *pl) {
  const size_t nt = pl->n_tasks ? pl->n_tasks : 1;
  const size_t ne = pl->tout_at[pl->n_tasks] + 1;
  free(pl->left);
  free(pl->slots);
  free(pl->freed);
  pl->left = malloc(nt * sizeof(*pl->left));
  pl->slots = calloc(nt, sizeof(*pl->slots));
  pl->freed = calloc(ne, 1);
  if (!pl->left || !pl->slots || !pl->freed) {
    return 0;
  }
  const unsigned threads = daw_pool_threads(pl->pool);
  const uint32_t n_async = async_count(pl);
  if (pl->n_scratch == threads && pl->n_async == n_async) {
    return 1;
  }
  daw_plan_scratch_free(pl);
  pl->n_async = n_async;
  pl->scratch = calloc(threads, sizeof(SCRATCH));
  pl->busy = calloc(threads, sizeof(*pl->busy));
  pl->parks = calloc((size_t)threads * (n_async ? n_async : 1), sizeof(PARK));
  pl->n_park = calloc(threads, sizeof(*pl->n_park));
  if (!pl->scratch || !pl->busy || !pl->parks || !pl->n_park) {
    return 0;
  }
  pl->n_scratch = threads;
  const size_t block = (size_t)DAW_MAX_BLOCK * 2 * sizeof(float);
  pl->scratch[0] =
      (SCRATCH){pl->ramp2, pl->stem_buf,
                pl->discard == BUF_NONE
                    ? NULL
                    : pl->bufs + (size_t)pl->discard * DAW_MAX_BLOCK * 2};
  for (unsigned k = 1; k < threads; k++) {
    SCRATCH *sc = &pl->scratch[k];
    sc->ramp2 = malloc(block);
    sc->stem_buf = malloc(block);
    sc->discard = pl->discard == BUF_NONE ? NULL : malloc(block);
    if (!sc->ramp2 || !sc->stem_buf ||
        (pl->discard != BUF_NONE && !sc->discard)) {
      return 0;
    }
  }
  return 1;
}

/* failing, nothing left half made: the plan runs its ops in order, its plugins
 * one round trip at a time (daw_plan_process goes by n_async) */
static int pool_state(DAW_PLAN *pl) {
  if (pool_alloc(pl)) {
    return 1;
  }
  daw_plan_scratch_free(pl);
  pl->n_async = 0;
  return 0;
}

int daw_plan_pool(DAW_PLAN *pl, DAW_POOL *pool) {
#ifdef DAW_PROFILE
  /* the clock's counters are one thread's: profiled, the ops in order */
  (void)pl;
  (void)pool;
  return 1;
#else
  if (!pool || daw_pool_threads(pool) < 2) {
    pl->pool = NULL;
    /* its plugins' round trips overlapped on one thread still (p4) */
    return !async_count(pl) || pool_state(pl);
  }
  pl->pool = pool;
  if (!pool_state(pl)) {
    pl->pool = NULL;
    return 0;
  }
  return 1;
#endif
}

void daw_plan_wake(DAW_PLAN *pl) { daw_pool_wake(pl->pool); }

void daw_plan_rest(DAW_PLAN *pl) { daw_pool_rest(pl->pool); }

void daw_plan_cost(DAW_PLAN *pl, uint64_t *wall, uint64_t *work) {
  *wall = pl->cost_wall;
  *work = pl->cost_work;
  pl->cost_wall = pl->cost_work = 0;
}

/* the ops as tasks (p2; the plan's comment on task_at): made with the
 * dependencies, again after a shuffle. Task ids follow their first ops,
 * so a task waits only for lower ones. */
void daw_plan_tasks_free(DAW_PLAN *pl) {
  free(pl->task_at);
  free(pl->task_ops);
  free(pl->tdeps);
  free(pl->tout_at);
  free(pl->touts);
  free(pl->drop_op);
  free(pl->tprio);
  free(pl->left);
  free(pl->slots);
  free(pl->freed);
  pl->task_at = pl->task_ops = pl->tdeps = pl->tout_at = pl->touts =
      pl->drop_op = pl->tprio = NULL;
  pl->left = NULL;
  pl->slots = NULL;
  pl->freed = NULL;
  pl->n_tasks = 0;
}

static int tasks(DAW_PLAN *pl) {
  daw_plan_tasks_free(pl);
  const size_t n = pl->n_ops, n1 = n ? n : 1;
  uint32_t *n_out = calloc(n1, sizeof(uint32_t));
  uint32_t *task_of = malloc(n1 * sizeof(uint32_t));
  uint32_t *first = malloc(n1 * sizeof(uint32_t));
  int ok = n_out && task_of && first;
  for (size_t i = 0; ok && i < n; i++) {
    for (uint32_t k = pl->dep_at[i]; k < pl->dep_at[i + 1]; k++) {
      n_out[pl->deps[k]]++;
    }
  }
  uint32_t nt = 0;
  for (size_t i = 0; ok && i < n; i++) {
    const uint32_t nd = pl->dep_at[i + 1] - pl->dep_at[i];
    const uint32_t d = nd == 1 ? pl->deps[pl->dep_at[i]] : 0;
    if (nd == 1 && n_out[d] == 1) {
      task_of[i] = task_of[d];
    } else {
      first[nt] = (uint32_t)i;
      task_of[i] = nt++;
    }
  }
  /* each task's ops in order; its waits (its first op's, by task),
   * then who waits for it */
  pl->n_tasks = nt;
  const size_t nt1 = nt ? nt : 1;
  pl->task_at = calloc(nt1 + 1, sizeof(uint32_t));
  pl->task_ops = malloc(n1 * sizeof(uint32_t));
  pl->tdeps = calloc(nt1, sizeof(uint32_t));
  pl->tout_at = calloc(nt1 + 1, sizeof(uint32_t));
  pl->tprio = calloc(nt1, sizeof(uint32_t));
  uint32_t *fill = calloc(nt1 + 1, sizeof(uint32_t));
  uint32_t *from = malloc((pl->dep_at[n] + 1) * sizeof(uint32_t));
  ok = ok && pl->task_at && pl->task_ops && pl->tdeps && pl->tout_at &&
       pl->tprio && fill && from;
  for (size_t i = 0; ok && i < n; i++) {
    pl->task_at[task_of[i] + 1]++;
  }
  for (uint32_t t = 0; ok && t < nt; t++) {
    pl->task_at[t + 1] += pl->task_at[t];
  }
  for (size_t i = 0; ok && i < n; i++) {
    const uint32_t t = task_of[i];
    pl->task_ops[pl->task_at[t] + fill[t]++] = (uint32_t)i;
  }
  /* the edges: from[] the waited task of each of a task's waits */
  size_t n_e = 0;
  uint32_t *e_at = calloc(nt1 + 1, sizeof(uint32_t));
  ok = ok && e_at;
  for (uint32_t t = 0; ok && t < nt; t++) {
    e_at[t] = (uint32_t)n_e;
    const uint32_t i = first[t];
    for (uint32_t k = pl->dep_at[i]; k < pl->dep_at[i + 1]; k++) {
      const uint32_t f = task_of[pl->deps[k]];
      int seen = 0;
      for (size_t q = e_at[t]; q < n_e; q++) {
        seen |= from[q] == f;
      }
      if (!seen) {
        from[n_e++] = f;
        pl->tout_at[f + 1]++;
      }
    }
    pl->tdeps[t] = (uint32_t)(n_e - e_at[t]);
  }
  if (ok) {
    e_at[nt] = (uint32_t)n_e;
  }
  pl->touts = malloc((n_e + 1) * sizeof(uint32_t));
  pl->drop_op = calloc(n_e + 1, sizeof(uint32_t));
  ok = ok && pl->touts && pl->drop_op;
  for (uint32_t t = 0; ok && t < nt; t++) {
    pl->tout_at[t + 1] += pl->tout_at[t];
    fill[t] = 0;
  }
  for (uint32_t t = 0; ok && t < nt; t++) {
    /* a mix starting t, waiting for f only through its source: the edge
     * f -> t freed while it's silent -- unless another of its waits is
     * in f too */
    const uint32_t i = first[t];
    const uint32_t ms = pl->mix_src[i];
    uint32_t mf = UINT32_MAX;
    if (ms) {
      mf = task_of[ms - 1];
      for (uint32_t k = pl->dep_at[i]; k < pl->dep_at[i + 1]; k++) {
        if (pl->deps[k] != ms - 1 && task_of[pl->deps[k]] == mf) {
          mf = UINT32_MAX;
        }
      }
    }
    for (uint32_t q = e_at[t]; q < e_at[t + 1]; q++) {
      const uint32_t f = from[q];
      const uint32_t e = pl->tout_at[f] + fill[f]++;
      pl->touts[e] = t;
      pl->drop_op[e] = f == mf ? i + 1 : 0;
    }
  }
  /* the priorities, from the last task back */
  for (uint32_t t = nt; ok && t-- > 0;) {
    uint32_t w = 0, m = 0;
    for (uint32_t k = pl->task_at[t]; k < pl->task_at[t + 1]; k++) {
      w += pl->ops[pl->task_ops[k]].kind == OP_DEVICE ? 8 : 1;
    }
    for (uint32_t e = pl->tout_at[t]; e < pl->tout_at[t + 1]; e++) {
      m = pl->tprio[pl->touts[e]] > m ? pl->tprio[pl->touts[e]] : m;
    }
    pl->tprio[t] = w + m;
  }
  free(e_at);
  free(fill);
  free(from);
  free(first);
  free(task_of);
  free(n_out);
  if (!ok) {
    daw_plan_tasks_free(pl);
    return 0;
  }
  /* a pool's run state follows the tasks (a shuffle makes them again);
   * a plan with plugins has it on one thread too (p4) */
  return (!pl->pool && !async_count(pl)) || pool_state(pl);
}

int daw_plan_deps(DAW_PLAN *pl) {
  uint32_t stems = 0;
  for (size_t i = 0; i < pl->n_ops; i++) {
    if (pl->ops[i].kind == OP_STEM && pl->ops[i].inst + 1 > stems) {
      stems = pl->ops[i].inst + 1;
    }
  }
  DEPS d = {.buf0 = 0, .inst0 = pl->n_bufs};
  d.meter0 = d.inst0 + (uint32_t)pl->n_inst;
  d.stem0 = d.meter0 + (uint32_t)pl->n_meters;
  d.audio0 = d.stem0 + stems;
  d.n = d.audio0 + (uint32_t)pl->n_audio;
  const size_t things = d.n ? d.n : 1;
  d.last = malloc(things * sizeof(uint32_t));
  d.readers = malloc(things * sizeof(uint32_t));
  free(pl->dep_at);
  free(pl->deps);
  free(pl->mix_src);
  pl->deps = NULL;
  pl->dep_at = malloc((pl->n_ops + 1) * sizeof(uint32_t));
  pl->mix_src = calloc(pl->n_ops ? pl->n_ops : 1, sizeof(uint32_t));
  if (!d.last || !d.readers || !pl->dep_at || !pl->mix_src) {
    free(d.last);
    free(d.readers);
    return 0;
  }
  memset(d.last, 0xff, things * sizeof(uint32_t));
  memset(d.readers, 0xff, things * sizeof(uint32_t));
  for (size_t i = 0; i < pl->n_ops && !d.failed; i++) {
    USES u;
    pl->dep_at[i] = (uint32_t)d.n_deps;
    const OP *op = &pl->ops[i];
    uses_of(pl, &d, op, &u);
    const uint32_t src = buf_thing(pl, &d, op->src);
    const uint32_t dst = buf_thing(pl, &d, op->dst);
    if (op->kind == OP_MIX && src < d.n && dst < d.n &&
        d.last[src] != UINT32_MAX && d.last[src] != d.last[dst]) {
      /* the source's writer, unless it's waited for as the dst's too */
      int also = 0;
      for (uint32_t r = d.readers[dst]; r != UINT32_MAX; r = d.rd[r].next) {
        also |= d.rd[r].op == d.last[src];
      }
      pl->mix_src[i] = also ? 0 : d.last[src] + 1;
    }
    deps_op(&d, (uint32_t)i, &u);
  }
  pl->dep_at[pl->n_ops] = (uint32_t)d.n_deps;
  pl->deps = d.deps;
  free(d.last);
  free(d.readers);
  free(d.rd);
  if (d.failed || !tasks(pl)) {
    return 0;
  }
#ifdef DAW_PROFILE
  free(pl->prof_op);
  pl->prof_op = calloc(pl->n_ops ? pl->n_ops : 1, sizeof(uint64_t));
  if (!pl->prof_op) {
    return 0;
  }
#endif
  return !d.failed;
}

const uint32_t *daw_plan_op_deps(const DAW_PLAN *pl, size_t i, size_t *n) {
  *n = pl->dep_at[i + 1] - pl->dep_at[i];
  return pl->deps + pl->dep_at[i];
}

int daw_plan_shuffle(DAW_PLAN *pl, uint64_t seed) {
  const size_t n = pl->n_ops;
  uint32_t *left = calloc(n ? n : 1, sizeof(uint32_t));
  uint32_t *out_at = calloc(n + 1, sizeof(uint32_t));
  uint32_t *outs =
      malloc((pl->dep_at[n] ? pl->dep_at[n] : 1) * sizeof(uint32_t));
  uint32_t *ready = malloc((n ? n : 1) * sizeof(uint32_t));
  OP *ops = malloc((n ? n : 1) * sizeof(OP));
  if (!left || !out_at || !outs || !ready || !ops) {
    free(left);
    free(out_at);
    free(outs);
    free(ready);
    free(ops);
    return 0;
  }
  /* who waits for each op, then Kahn's order with a random pick */
  for (size_t i = 0; i < n; i++) {
    left[i] = pl->dep_at[i + 1] - pl->dep_at[i];
    for (uint32_t k = pl->dep_at[i]; k < pl->dep_at[i + 1]; k++) {
      out_at[pl->deps[k] + 1]++;
    }
  }
  for (size_t i = 0; i < n; i++) {
    out_at[i + 1] += out_at[i];
  }
  uint32_t *fill = calloc(n ? n : 1, sizeof(uint32_t));
  if (!fill) {
    free(left);
    free(out_at);
    free(outs);
    free(ready);
    free(ops);
    return 0;
  }
  for (size_t i = 0; i < n; i++) {
    for (uint32_t k = pl->dep_at[i]; k < pl->dep_at[i + 1]; k++) {
      const uint32_t d = pl->deps[k];
      outs[out_at[d] + fill[d]++] = (uint32_t)i;
    }
  }
  size_t n_ready = 0, done = 0;
  for (size_t i = 0; i < n; i++) {
    if (!left[i]) {
      ready[n_ready++] = (uint32_t)i;
    }
  }
  uint64_t x = seed | 1;
  while (n_ready) {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    const size_t pick = (size_t)(x % n_ready);
    const uint32_t i = ready[pick];
    ready[pick] = ready[--n_ready];
    ops[done++] = pl->ops[i];
    for (uint32_t k = out_at[i]; k < out_at[i + 1]; k++) {
      if (!--left[outs[k]]) {
        ready[n_ready++] = outs[k];
      }
    }
  }
  if (done == n) {
    memcpy(pl->ops, ops, n * sizeof(OP));
  }
  free(fill);
  free(left);
  free(out_at);
  free(outs);
  free(ready);
  free(ops);
  return done == n && daw_plan_deps(pl);
}
