#define _GNU_SOURCE /* usleep */

#include "daw_test.h"

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "io/loader.h"

/* The loader (notes/daw-threads.md u1a): jobs run on its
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

static void t_run(DAW_JOB *job) {
  TJOB *tjob = (TJOB *)job;
  atomic_store(&job->progress, 500);

  while (tjob->held && !atomic_load(&tjob->go) &&
         !atomic_load(&job->cancelled)) {
    usleep(200);
  }

  tjob->ran = !atomic_load(&job->cancelled);
}

static void t_apply(DAW_JOB *job, void *ui) {
  (void)ui;
  applied[n_applied++] = ((TJOB *)job)->n;
}

static void t_free(DAW_JOB *job) {
  n_freed++;
  free(job);
}

static TJOB *job(int number, uint64_t key, int held) {
  TJOB *tjob = calloc(1, sizeof(*tjob));
  tjob->job.run = t_run;
  tjob->job.apply = t_apply;
  tjob->job.free = t_free;
  tjob->job.key = key;
  tjob->n = number;
  tjob->held = held;

  return tjob;
}

/* waits up to 2 s for a done job, then collects */
static size_t collect(DAW_LOADER *loader) {
  if (!daw_loader_wait(loader, 2000)) {
    return 0;
  }

  return daw_loader_collect(loader, NULL);
}

/* collects until want jobs are applied or 2 s pass */
static void drain(DAW_LOADER *loader, int want) {
  for (int i = 0; i < 100 && n_applied < want; i++) {
    collect(loader);
  }
}

static void test_order(void) {
  DAW_LOADER *loader = daw_loader_new();
  n_applied = n_freed = 0;

  for (int i = 0; i < 20; i++) {
    daw_loader_post(loader, &job(i, (uint64_t)i + 1, 0)->job);
  }

  drain(loader, 20);
  int in_order = n_applied == 20;

  for (int i = 0; i < n_applied && in_order; i++) {
    in_order = applied[i] == i;
  }

  DAW_TEST_ASSERT(in_order && n_freed == 20,
                  "20 jobs: applied in the order posted, each freed (%d, %d)",
                  n_applied, n_freed);
  DAW_TEST_ASSERT(daw_loader_pending(loader, NULL) == 0 &&
                      daw_loader_collect(loader, NULL) == 0,
                  "then nothing pending, nothing to collect");
  daw_loader_free(loader);
}

static void test_cancel(void) {
  DAW_LOADER *loader = daw_loader_new();
  n_applied = n_freed = 0;
  TJOB *held = job(0, 10, 1);

  daw_loader_post(loader, &held->job);
  daw_loader_post(loader, &job(1, 11, 0)->job);
  daw_loader_post(loader, &job(2, 12, 0)->job);
  /* the held one running, its progress read */
  uint32_t pr = 0;

  for (int i = 0; i < 2000 && pr != 500; i++) {
    daw_loader_pending(loader, &pr);
    usleep(500);
  }

  DAW_TEST_ASSERT(pr == 500 && daw_loader_pending(loader, NULL) == 3 &&
                      daw_loader_has(loader, 11),
                  "running: its progress (%u), three pending, key 11 there",
                  pr);
  daw_loader_cancel(loader, 11); /* queued */
  daw_loader_cancel(loader, 10); /* running: stops */
  DAW_TEST_ASSERT(!daw_loader_has(loader, 11) &&
                      daw_loader_pending(loader, NULL) == 1,
                  "cancelled: one left");
  drain(loader, 1);
  usleep(20000);
  collect(loader);
  DAW_TEST_ASSERT(n_applied == 1 && applied[0] == 2 && n_freed == 3,
                  "only the third applied; all three freed (%d, %d)", n_applied,
                  n_freed);
  /* done, not yet collected, then cancelled */
  daw_loader_post(loader, &job(3, 13, 0)->job);

  for (int i = 0; i < 2000 && daw_loader_has(loader, 13); i++) {
    if (daw_loader_wait(loader, 1)) {
      break;
    }
  }

  daw_loader_cancel(loader, 13);
  DAW_TEST_ASSERT(daw_loader_collect(loader, NULL) == 0 && n_applied == 1 &&
                      n_freed == 4,
                  "a done job cancelled before its collect: not applied");
  daw_loader_free(loader);
}

static void test_free_pending(void) {
  DAW_LOADER *loader = daw_loader_new();
  n_applied = n_freed = 0;
  daw_loader_post(loader, &job(0, 1, 1)->job); /* held: running at the free */

  for (int i = 1; i < 8; i++) {
    daw_loader_post(loader, &job(i, (uint64_t)i + 1, 0)->job);
  }

  usleep(5000);
  daw_loader_free(loader);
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
