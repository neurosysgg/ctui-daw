#define _GNU_SOURCE /* usleep */

#include "daw_test.h"

#include <poll.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "io/loader.h"

/* The loader (ctui-wm's notes/daw-threads.md u1a): jobs run on its
 * thread in the order posted and applied on the caller's when collected,
 * the fd readable while one waits; a cancelled key's job never applied
 * (queued, running or done); its progress readable meanwhile; freed with
 * jobs left, each freed once. */

typedef struct {
  DAW_JOB job;
  int n;          /* which */
  int ran;        /* run() went to its end */
  _Atomic int go; /* a held job's: let it finish */
  int held;       /* run() waits for go, or a cancel */
} TJOB;

static int applied[64], n_applied, n_freed;

static void t_run(DAW_JOB *j) {
  TJOB *t = (TJOB *)j;
  atomic_store(&j->progress, 500);
  while (t->held && !atomic_load(&t->go) && !atomic_load(&j->cancelled)) {
    usleep(200);
  }
  t->ran = !atomic_load(&j->cancelled);
}

static void t_apply(DAW_JOB *j, void *ui) {
  (void)ui;
  applied[n_applied++] = ((TJOB *)j)->n;
}

static void t_free(DAW_JOB *j) {
  n_freed++;
  free(j);
}

static TJOB *job(int n, uint64_t key, int held) {
  TJOB *t = calloc(1, sizeof(*t));
  t->job.run = t_run;
  t->job.apply = t_apply;
  t->job.free = t_free;
  t->job.key = key;
  t->n = n;
  t->held = held;
  return t;
}

/* waits up to 2 s for the fd, then collects */
static size_t collect(DAW_LOADER *l) {
  struct pollfd p = {daw_loader_fd(l), POLLIN, 0};
  if (poll(&p, 1, 2000) != 1) {
    return 0;
  }
  return daw_loader_collect(l, NULL);
}

/* collects until want jobs are applied or 2 s pass */
static void drain(DAW_LOADER *l, int want) {
  for (int i = 0; i < 100 && n_applied < want; i++) {
    collect(l);
  }
}

static void test_order(void) {
  DAW_LOADER *l = daw_loader_new();
  n_applied = n_freed = 0;
  for (int i = 0; i < 20; i++) {
    daw_loader_post(l, &job(i, (uint64_t)i + 1, 0)->job);
  }
  drain(l, 20);
  int in_order = n_applied == 20;
  for (int i = 0; i < n_applied && in_order; i++) {
    in_order = applied[i] == i;
  }
  DAW_TEST_ASSERT(in_order && n_freed == 20,
                  "20 jobs: applied in the order posted, each freed (%d, %d)",
                  n_applied, n_freed);
  DAW_TEST_ASSERT(daw_loader_pending(l, NULL) == 0 &&
                      daw_loader_collect(l, NULL) == 0,
                  "then nothing pending, nothing to collect");
  daw_loader_free(l);
}

static void test_cancel(void) {
  DAW_LOADER *l = daw_loader_new();
  n_applied = n_freed = 0;
  TJOB *held = job(0, 10, 1);
  daw_loader_post(l, &held->job);
  daw_loader_post(l, &job(1, 11, 0)->job);
  daw_loader_post(l, &job(2, 12, 0)->job);
  /* the held one running, its progress read */
  uint32_t pr = 0;
  for (int i = 0; i < 2000 && pr != 500; i++) {
    daw_loader_pending(l, &pr);
    usleep(500);
  }
  DAW_TEST_ASSERT(
      pr == 500 && daw_loader_pending(l, NULL) == 3 && daw_loader_has(l, 11),
      "running: its progress (%u), three pending, key 11 there", pr);
  daw_loader_cancel(l, 11); /* queued */
  daw_loader_cancel(l, 10); /* running: stops */
  DAW_TEST_ASSERT(!daw_loader_has(l, 11) && daw_loader_pending(l, NULL) == 1,
                  "cancelled: one left");
  drain(l, 1);
  usleep(20000);
  collect(l);
  DAW_TEST_ASSERT(n_applied == 1 && applied[0] == 2 && n_freed == 3,
                  "only the third applied; all three freed (%d, %d)", n_applied,
                  n_freed);
  /* done, not yet collected, then cancelled */
  daw_loader_post(l, &job(3, 13, 0)->job);
  for (int i = 0; i < 2000 && daw_loader_has(l, 13); i++) {
    struct pollfd p = {daw_loader_fd(l), POLLIN, 0};
    if (poll(&p, 1, 1) == 1) {
      break;
    }
  }
  daw_loader_cancel(l, 13);
  DAW_TEST_ASSERT(daw_loader_collect(l, NULL) == 0 && n_applied == 1 &&
                      n_freed == 4,
                  "a done job cancelled before its collect: not applied");
  daw_loader_free(l);
}

static void test_free_pending(void) {
  DAW_LOADER *l = daw_loader_new();
  n_applied = n_freed = 0;
  daw_loader_post(l, &job(0, 1, 1)->job); /* held: running at the free */
  for (int i = 1; i < 8; i++) {
    daw_loader_post(l, &job(i, (uint64_t)i + 1, 0)->job);
  }
  usleep(5000);
  daw_loader_free(l);
  DAW_TEST_ASSERT(n_applied == 0 && n_freed == 8,
                  "freed with jobs left: the running one stopped, none "
                  "applied, all eight freed (%d)",
                  n_freed);
  DAW_TEST_ASSERT(daw_loader_post(NULL, &job(9, 1, 0)->job) == 0 &&
                      n_freed == 9,
                  "posted to no loader: freed at once");
}

int main(void) {
  test_order();
  test_cancel();
  test_free_pending();
  return daw_test_summary();
}
