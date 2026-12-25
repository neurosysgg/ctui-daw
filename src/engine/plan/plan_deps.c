#include "plan_internal.h"

/* --- the ops' dependencies (notes/daw-threads.md p0, p1) -----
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

static void dep_add(DEPS *deps, size_t from, uint32_t op) {
  for (size_t k = from; k < deps->n_deps; k++) {
    if (deps->deps[k] == op) {
      return;
    }
  }

  if (!daw_plan_grow(&deps->deps, &deps->cap_deps, deps->n_deps,
                     sizeof(uint32_t))) {
    deps->failed = 1;
    return;
  }

  deps->deps[deps->n_deps++] = op;
}

static uint32_t buf_thing(const DAW_PLAN *plan, const DEPS *deps,
                          uint32_t buf) {
  return buf < plan->n_bufs && buf != plan->discard ? deps->buf0 + buf
                                                    : UINT32_MAX;
}

/* an op's reads and writes, worked out before they're applied */
typedef struct {
  uint32_t r[DAW_MAX_BUSES + 4], w[2];
  int nr, nw;
} USES;

static void reads(const DEPS *deps, USES *uses, uint32_t thing) {
  if (thing < deps->n && uses->nr < (int)(sizeof uses->r / sizeof uses->r[0])) {
    uses->r[uses->nr++] = thing;
  }
}

static void writes(const DEPS *deps, USES *uses, uint32_t thing) {
  if (thing < deps->n) {
    uses->w[uses->nw++] = thing;
  }
}

static void uses_of(const DAW_PLAN *plan, const DEPS *deps, const OP *op,
                    USES *uses) {
  uses->nr = uses->nw = 0;
  const uint32_t dst = buf_thing(plan, deps, op->dst);
  const uint32_t src = buf_thing(plan, deps, op->src);

  switch (op->kind) {
  case OP_CLEAR:
    writes(deps, uses, dst);
    break;
  case OP_COPY:
    reads(deps, uses, src);
    writes(deps, uses, dst);
    break;
  case OP_DEVICE: {
    const INST *in = &plan->inst[op->inst];
    reads(deps, uses, dst);

    for (uint32_t k = 0; k < in->n_in; k++) {
      if (in->in_buf[k] != BUF_MAIN) {
        reads(deps, uses, buf_thing(plan, deps, in->in_buf[k]));
      }
    }

    reads(deps, uses, deps->inst0 + op->inst);
    writes(deps, uses, dst);
    writes(deps, uses, deps->inst0 + op->inst);
    break;
  }

  case OP_SPLIT:
    reads(deps, uses, src);
    if (daw_rack_banded(op->split)) {
      reads(deps, uses, deps->inst0 + op->inst);
      if (op->part == 0) {
        writes(deps, uses, deps->inst0 + op->inst);
      }
    }

    writes(deps, uses, dst);
    break;
  case OP_MIX:
    reads(deps, uses, src);
    reads(deps, uses, dst);
    writes(deps, uses, dst);
    break;
  case OP_SCALE:
  case OP_DELAY:
    reads(deps, uses, dst);
    writes(deps, uses, dst);
    break;
  case OP_METER:
    reads(deps, uses, src);
    reads(deps, uses, deps->meter0 + op->inst);
    writes(deps, uses, deps->meter0 + op->inst);
    break;
  case OP_STEM:
    reads(deps, uses, src);
    reads(deps, uses, deps->stem0 + op->inst);
    writes(deps, uses, deps->stem0 + op->inst);
    break;
  case OP_AUDIO:
    reads(deps, uses, deps->audio0 + op->inst);
    writes(deps, uses, dst);
    writes(deps, uses, deps->audio0 + op->inst);
    break;
  case OP_TAKE:
    writes(deps, uses, dst);
    break;
  }
}

static int written(const USES *uses, uint32_t thing) {
  for (int k = 0; k < uses->nw; k++) {
    if (uses->w[k] == thing) {
      return 1;
    }
  }

  return 0;
}

static void deps_op(DEPS *deps, uint32_t i, const USES *uses) {
  const size_t from = deps->n_deps;
  for (int k = 0; k < uses->nr; k++) {
    if (deps->last[uses->r[k]] != UINT32_MAX) {
      dep_add(deps, from, deps->last[uses->r[k]]);
    }
  }

  for (int k = 0; k < uses->nw; k++) {
    const uint32_t task = uses->w[k];
    if (deps->last[task] != UINT32_MAX) {
      dep_add(deps, from, deps->last[task]);
    }

    for (uint32_t r = deps->readers[task]; r != UINT32_MAX;
         r = deps->rd[r].next) {
      if (deps->rd[r].op != i) {
        dep_add(deps, from, deps->rd[r].op);
      }
    }
  }

  for (int k = 0; k < uses->nr; k++) {
    const uint32_t task = uses->r[k];
    if (written(uses, task)) {
      continue;
    }

    if (!daw_plan_grow(&deps->rd, &deps->cap_rd, deps->n_rd, sizeof(READER))) {
      deps->failed = 1;
      return;
    }

    deps->rd[deps->n_rd] = (READER){i, deps->readers[task]};
    deps->readers[task] = (uint32_t)deps->n_rd++;
  }

  for (int k = 0; k < uses->nw; k++) {
    deps->last[uses->w[k]] = i;
    deps->readers[uses->w[k]] = UINT32_MAX;
  }
}

/* a pool's run state (p2): each task's waits left, the queue, the edges
 * freed, the threads' scratch -- thread 0's the plan's own */
void daw_plan_scratch_free(DAW_PLAN *plan) {
  for (unsigned k = 1; k < plan->n_scratch; k++) {
    free(plan->scratch[k].ramp2);
    free(plan->scratch[k].stem_buf);
    free(plan->scratch[k].discard);
  }

  free(plan->scratch);
  free(plan->busy);
  free(plan->parks);
  free(plan->n_park);
  plan->scratch = NULL;
  plan->busy = NULL;
  plan->parks = NULL;
  plan->n_park = NULL;
  plan->n_scratch = 0;
}

static uint32_t async_count(const DAW_PLAN *plan) {
  uint32_t count = 0;
  for (size_t i = 0; i < plan->n_inst; i++) {
    count += plan->inst[i].type->start != NULL;
  }

  return count;
}

static int pool_alloc(DAW_PLAN *plan) {
  const size_t n_tasks = plan->n_tasks ? plan->n_tasks : 1;
  const size_t ne = plan->tout_at[plan->n_tasks] + 1;

  free(plan->left);
  free(plan->slots);
  free(plan->freed);
  plan->left = malloc(n_tasks * sizeof(*plan->left));
  plan->slots = calloc(n_tasks, sizeof(*plan->slots));
  plan->freed = calloc(ne, 1);

  if (!plan->left || !plan->slots || !plan->freed) {
    return 0;
  }

  const unsigned threads = daw_pool_threads(plan->pool);
  const uint32_t n_async = async_count(plan);

  if (plan->n_scratch == threads && plan->n_async == n_async) {
    return 1;
  }

  daw_plan_scratch_free(plan);
  plan->n_async = n_async;
  plan->scratch = calloc(threads, sizeof(SCRATCH));
  plan->busy = calloc(threads, sizeof(*plan->busy));
  plan->parks = calloc((size_t)threads * (n_async ? n_async : 1), sizeof(PARK));
  plan->n_park = calloc(threads, sizeof(*plan->n_park));

  if (!plan->scratch || !plan->busy || !plan->parks || !plan->n_park) {
    return 0;
  }

  plan->n_scratch = threads;
  const size_t block = (size_t)DAW_MAX_BLOCK * 2 * sizeof(float);

  plan->scratch[0] =
      (SCRATCH){plan->ramp2, plan->stem_buf,
                plan->discard == BUF_NONE
                    ? NULL
                    : plan->bufs + (size_t)plan->discard * DAW_MAX_BLOCK * 2};
  for (unsigned k = 1; k < threads; k++) {
    SCRATCH *scratch = &plan->scratch[k];
    scratch->ramp2 = malloc(block);
    scratch->stem_buf = malloc(block);
    scratch->discard = plan->discard == BUF_NONE ? NULL : malloc(block);

    if (!scratch->ramp2 || !scratch->stem_buf ||
        (plan->discard != BUF_NONE && !scratch->discard)) {
      return 0;
    }
  }

  return 1;
}

/* failing, nothing left half made: the plan runs its ops in order, its plugins
 * one round trip at a time (daw_plan_process goes by n_async) */
static int pool_state(DAW_PLAN *plan) {
  if (pool_alloc(plan)) {
    return 1;
  }

  daw_plan_scratch_free(plan);
  plan->n_async = 0;
  return 0;
}

int daw_plan_pool(DAW_PLAN *plan, DAW_POOL *pool) {
#ifdef DAW_PROFILE
  /* the clock's counters are one thread's: profiled, the ops in order */
  (void)plan;
  (void)pool;
  return 1;
#else
  if (!pool || daw_pool_threads(pool) < 2) {
    plan->pool = NULL;
    /* its plugins' round trips overlapped on one thread still (p4) */
    return !async_count(plan) || pool_state(plan);
  }

  plan->pool = pool;
  if (!pool_state(plan)) {
    plan->pool = NULL;
    return 0;
  }

  return 1;
#endif
}

void daw_plan_wake(DAW_PLAN *plan) { daw_pool_wake(plan->pool); }

void daw_plan_rest(DAW_PLAN *plan) { daw_pool_rest(plan->pool); }

void daw_plan_cost(DAW_PLAN *plan, uint64_t *wall, uint64_t *work) {
  *wall = plan->cost_wall;
  *work = plan->cost_work;
  plan->cost_wall = plan->cost_work = 0;
}

/* the ops as tasks (p2; the plan's comment on task_at): made with the
 * dependencies, again after a shuffle. Task ids follow their first ops,
 * so a task waits only for lower ones. */
void daw_plan_tasks_free(DAW_PLAN *plan) {
  free(plan->task_at);
  free(plan->task_ops);
  free(plan->tdeps);
  free(plan->tout_at);
  free(plan->touts);
  free(plan->drop_op);
  free(plan->tprio);
  free(plan->left);
  free(plan->slots);
  free(plan->freed);
  plan->task_at = plan->task_ops = plan->tdeps = plan->tout_at = plan->touts =
      plan->drop_op = plan->tprio = NULL;
  plan->left = NULL;
  plan->slots = NULL;
  plan->freed = NULL;
  plan->n_tasks = 0;
}

static int tasks(DAW_PLAN *plan) {
  daw_plan_tasks_free(plan);
  const size_t n_ops = plan->n_ops;
  const size_t n1 = n_ops ? n_ops : 1;
  uint32_t *n_out = calloc(n1, sizeof(uint32_t));
  uint32_t *task_of = malloc(n1 * sizeof(uint32_t));
  uint32_t *first = malloc(n1 * sizeof(uint32_t));
  int ok = n_out && task_of && first;

  for (size_t i = 0; ok && i < n_ops; i++) {
    for (uint32_t k = plan->dep_at[i]; k < plan->dep_at[i + 1]; k++) {
      n_out[plan->deps[k]]++;
    }
  }

  uint32_t track_count = 0;
  for (size_t i = 0; ok && i < n_ops; i++) {
    const uint32_t device_count = plan->dep_at[i + 1] - plan->dep_at[i];
    const uint32_t dep = device_count == 1 ? plan->deps[plan->dep_at[i]] : 0;

    if (device_count == 1 && n_out[dep] == 1) {
      task_of[i] = task_of[dep];
    }

    else {
      first[track_count] = (uint32_t)i;
      task_of[i] = track_count++;
    }
  }

  /* each task's ops in order; its waits (its first op's, by task),
   * then who waits for it */
  plan->n_tasks = track_count;
  const size_t nt1 = track_count ? track_count : 1;

  plan->task_at = calloc(nt1 + 1, sizeof(uint32_t));
  plan->task_ops = malloc(n1 * sizeof(uint32_t));
  plan->tdeps = calloc(nt1, sizeof(uint32_t));
  plan->tout_at = calloc(nt1 + 1, sizeof(uint32_t));
  plan->tprio = calloc(nt1, sizeof(uint32_t));
  uint32_t *fill = calloc(nt1 + 1, sizeof(uint32_t));
  uint32_t *from = malloc((plan->dep_at[n_ops] + 1) * sizeof(uint32_t));

  ok = ok && plan->task_at && plan->task_ops && plan->tdeps && plan->tout_at &&
       plan->tprio && fill && from;
  for (size_t i = 0; ok && i < n_ops; i++) {
    plan->task_at[task_of[i] + 1]++;
  }

  for (uint32_t task = 0; ok && task < track_count; task++) {
    plan->task_at[task + 1] += plan->task_at[task];
  }

  for (size_t i = 0; ok && i < n_ops; i++) {
    const uint32_t task = task_of[i];
    plan->task_ops[plan->task_at[task] + fill[task]++] = (uint32_t)i;
  }

  /* the edges: from[] the waited task of each of a task's waits */
  size_t n_e = 0;
  uint32_t *e_at = calloc(nt1 + 1, sizeof(uint32_t));

  ok = ok && e_at;
  for (uint32_t task = 0; ok && task < track_count; task++) {
    e_at[task] = (uint32_t)n_e;
    const uint32_t i = first[task];

    for (uint32_t k = plan->dep_at[i]; k < plan->dep_at[i + 1]; k++) {
      const uint32_t from_task = task_of[plan->deps[k]];
      int seen = 0;

      for (size_t q = e_at[task]; q < n_e; q++) {
        seen |= from[q] == from_task;
      }

      if (!seen) {
        from[n_e++] = from_task;
        plan->tout_at[from_task + 1]++;
      }
    }

    plan->tdeps[task] = (uint32_t)(n_e - e_at[task]);
  }

  if (ok) {
    e_at[track_count] = (uint32_t)n_e;
  }

  plan->touts = malloc((n_e + 1) * sizeof(uint32_t));
  plan->drop_op = calloc(n_e + 1, sizeof(uint32_t));
  ok = ok && plan->touts && plan->drop_op;

  for (uint32_t task = 0; ok && task < track_count; task++) {
    plan->tout_at[task + 1] += plan->tout_at[task];
    fill[task] = 0;
  }

  for (uint32_t task = 0; ok && task < track_count; task++) {
    /* a mix starting `task`, waiting for `from_task` only through its source:
     * the edge `from_task` -> `task` freed while it's silent -- unless
     * another of its waits is in `from_task` too */
    const uint32_t i = first[task];
    const uint32_t ms = plan->mix_src[i];
    uint32_t mf = UINT32_MAX;

    if (ms) {
      mf = task_of[ms - 1];
      for (uint32_t k = plan->dep_at[i]; k < plan->dep_at[i + 1]; k++) {
        if (plan->deps[k] != ms - 1 && task_of[plan->deps[k]] == mf) {
          mf = UINT32_MAX;
        }
      }
    }

    for (uint32_t q = e_at[task]; q < e_at[task + 1]; q++) {
      const uint32_t from_task = from[q];
      const uint32_t end = plan->tout_at[from_task] + fill[from_task]++;

      plan->touts[end] = task;
      plan->drop_op[end] = from_task == mf ? i + 1 : 0;
    }
  }

  /* the priorities, from the last task back */
  for (uint32_t task = track_count; ok && task-- > 0;) {
    uint32_t w = 0;
    uint32_t count = 0;

    for (uint32_t k = plan->task_at[task]; k < plan->task_at[task + 1]; k++) {
      w += plan->ops[plan->task_ops[k]].kind == OP_DEVICE ? 8 : 1;
    }

    for (uint32_t tout_at = plan->tout_at[task];
         tout_at < plan->tout_at[task + 1]; tout_at++) {
      count = plan->tprio[plan->touts[tout_at]] > count
                  ? plan->tprio[plan->touts[tout_at]]
                  : count;
    }

    plan->tprio[task] = w + count;
  }

  free(e_at);
  free(fill);
  free(from);
  free(first);
  free(task_of);
  free(n_out);

  if (!ok) {
    daw_plan_tasks_free(plan);
    return 0;
  }

  /* a pool's run state follows the tasks (a shuffle makes them again);
   * a plan with plugins has it on one thread too (p4) */
  return (!plan->pool && !async_count(plan)) || pool_state(plan);
}

int daw_plan_deps(DAW_PLAN *plan) {
  uint32_t stems = 0;
  for (size_t i = 0; i < plan->n_ops; i++) {
    if (plan->ops[i].kind == OP_STEM && plan->ops[i].inst + 1 > stems) {
      stems = plan->ops[i].inst + 1;
    }
  }

  DEPS deps = {.buf0 = 0, .inst0 = plan->n_bufs};
  deps.meter0 = deps.inst0 + (uint32_t)plan->n_inst;
  deps.stem0 = deps.meter0 + (uint32_t)plan->n_meters;
  deps.audio0 = deps.stem0 + stems;
  deps.n = deps.audio0 + (uint32_t)plan->n_audio;
  const size_t things = deps.n ? deps.n : 1;

  deps.last = malloc(things * sizeof(uint32_t));
  deps.readers = malloc(things * sizeof(uint32_t));
  free(plan->dep_at);
  free(plan->deps);
  free(plan->mix_src);
  plan->deps = NULL;
  plan->dep_at = malloc((plan->n_ops + 1) * sizeof(uint32_t));
  plan->mix_src = calloc(plan->n_ops ? plan->n_ops : 1, sizeof(uint32_t));

  if (!deps.last || !deps.readers || !plan->dep_at || !plan->mix_src) {
    free(deps.last);
    free(deps.readers);
    return 0;
  }

  memset(deps.last, 0xff, things * sizeof(uint32_t));
  memset(deps.readers, 0xff, things * sizeof(uint32_t));

  for (size_t i = 0; i < plan->n_ops && !deps.failed; i++) {
    USES uses;
    plan->dep_at[i] = (uint32_t)deps.n_deps;
    const OP *op = &plan->ops[i];
    uses_of(plan, &deps, op, &uses);
    const uint32_t src = buf_thing(plan, &deps, op->src);
    const uint32_t dst = buf_thing(plan, &deps, op->dst);

    if (op->kind == OP_MIX && src < deps.n && dst < deps.n &&
        deps.last[src] != UINT32_MAX && deps.last[src] != deps.last[dst]) {
      /* the source's writer, unless it's waited for as the dst's too */
      int also = 0;
      for (uint32_t r = deps.readers[dst]; r != UINT32_MAX;
           r = deps.rd[r].next) {
        also |= deps.rd[r].op == deps.last[src];
      }

      plan->mix_src[i] = also ? 0 : deps.last[src] + 1;
    }

    deps_op(&deps, (uint32_t)i, &uses);
  }

  plan->dep_at[plan->n_ops] = (uint32_t)deps.n_deps;
  plan->deps = deps.deps;
  free(deps.last);
  free(deps.readers);
  free(deps.rd);

  if (deps.failed || !tasks(plan)) {
    return 0;
  }
#ifdef DAW_PROFILE
  free(plan->prof_op);
  plan->prof_op = calloc(plan->n_ops ? plan->n_ops : 1, sizeof(uint64_t));

  if (!plan->prof_op) {
    return 0;
  }
#endif
  return !deps.failed;
}

const uint32_t *daw_plan_op_deps(const DAW_PLAN *plan, size_t i,
                                 size_t *count) {
  *count = plan->dep_at[i + 1] - plan->dep_at[i];
  return plan->deps + plan->dep_at[i];
}

int daw_plan_shuffle(DAW_PLAN *plan, uint64_t seed) {
  const size_t n_ops = plan->n_ops;
  uint32_t *left = calloc(n_ops ? n_ops : 1, sizeof(uint32_t));
  uint32_t *out_at = calloc(n_ops + 1, sizeof(uint32_t));
  uint32_t *outs = malloc((plan->dep_at[n_ops] ? plan->dep_at[n_ops] : 1) *
                          sizeof(uint32_t));
  uint32_t *ready = malloc((n_ops ? n_ops : 1) * sizeof(uint32_t));
  OP *ops = malloc((n_ops ? n_ops : 1) * sizeof(OP));

  if (!left || !out_at || !outs || !ready || !ops) {
    free(left);
    free(out_at);
    free(outs);
    free(ready);
    free(ops);

    return 0;
  }

  /* who waits for each op, then Kahn's order with a random pick */
  for (size_t i = 0; i < n_ops; i++) {
    left[i] = plan->dep_at[i + 1] - plan->dep_at[i];
    for (uint32_t k = plan->dep_at[i]; k < plan->dep_at[i + 1]; k++) {
      out_at[plan->deps[k] + 1]++;
    }
  }

  for (size_t i = 0; i < n_ops; i++) {
    out_at[i + 1] += out_at[i];
  }

  uint32_t *fill = calloc(n_ops ? n_ops : 1, sizeof(uint32_t));
  if (!fill) {
    free(left);
    free(out_at);
    free(outs);
    free(ready);
    free(ops);

    return 0;
  }

  for (size_t i = 0; i < n_ops; i++) {
    for (uint32_t k = plan->dep_at[i]; k < plan->dep_at[i + 1]; k++) {
      const uint32_t dep = plan->deps[k];
      outs[out_at[dep] + fill[dep]++] = (uint32_t)i;
    }
  }

  size_t n_ready = 0;
  size_t done = 0;

  for (size_t i = 0; i < n_ops; i++) {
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
    ops[done++] = plan->ops[i];

    for (uint32_t k = out_at[i]; k < out_at[i + 1]; k++) {
      if (!--left[outs[k]]) {
        ready[n_ready++] = outs[k];
      }
    }
  }

  if (done == n_ops) {
    memcpy(plan->ops, ops, n_ops * sizeof(OP));
  }

  free(fill);
  free(left);
  free(out_at);
  free(outs);
  free(ready);
  free(ops);

  return done == n_ops && daw_plan_deps(plan);
}
