#ifndef DAW_LOADER_H
#define DAW_LOADER_H

#include <stddef.h>
#include <stdint.h>

/* The screen's slow work off its thread (notes/daw-threads.md
 * u1): a job's run() on the loader's one thread -- a file read, a sample
 * converted, a project loaded -- then its apply() back on the UI thread,
 * which owns the model, when the UI collects it. Its waitable (os.h's
 * wake: an fd, Windows an event) is set while a done job waits: ctui's
 * loop watches it (ctui_io_watch) and its handler calls
 * daw_loader_collect.
 *
 * A job names what it's for (key: a clip's, a device's id); an edit that
 * takes that away meanwhile cancels the key, and the job is freed
 * without its apply. Jobs run in the order posted and are applied in
 * that order. run() reads only what the job carries (copies, paths):
 * the model is the UI's. */

typedef struct DAW_JOB DAW_JOB;
struct DAW_JOB {
  void (*run)(DAW_JOB *job);             /* the loader's thread */
  void (*apply)(DAW_JOB *job, void *ui); /* the UI's; NULL: none */
  void (*free)(DAW_JOB *job);            /* either; NULL: free(job) */
  uint64_t key;                          /* what it's for; 0 nothing */
  _Atomic int cancelled;                 /* run() may look and stop */
  _Atomic uint32_t progress;             /* run()'s, 0..1000: shown */
  DAW_JOB *next;                         /* the loader's */
};

typedef struct DAW_LOADER DAW_LOADER;

/* its thread started; NULL if it couldn't */
DAW_LOADER *daw_loader_new(void);
/* every job cancelled (the running one asked to stop and waited for),
 * none applied, the thread ended, `loader` freed */
void daw_loader_free(DAW_LOADER *loader);

/* set while a done job waits to be collected: POSIX an fd (readable),
 * Windows an event's HANDLE; -1 without `loader` */
intptr_t daw_loader_waitable(const DAW_LOADER *loader);
/* until a done job waits, at most ms (-1: no limit): 1 one does, else 0 */
int daw_loader_wait(DAW_LOADER *loader, int ms);

/* `job` queued (the loader owns it from here); 0 if `loader` is NULL (`job`
 * freed) */
int daw_loader_post(DAW_LOADER *loader, DAW_JOB *job);
/* every job for key, queued, running or done: its apply never called */
void daw_loader_cancel(DAW_LOADER *loader, uint64_t key);
/* the UI: each done job's apply(j, ui) in order, then j freed; how many */
size_t daw_loader_collect(DAW_LOADER *loader, void *ui);
/* jobs not yet collected, and the one running's progress (0..1000; 0
 * none) -- the status line's */
size_t daw_loader_pending(DAW_LOADER *loader, uint32_t *progress);
/* whether a job for key is still to be applied */
int daw_loader_has(DAW_LOADER *loader, uint64_t key);

#endif
