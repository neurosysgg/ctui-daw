#include "loader.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>

#include "os/os.h"

struct DAW_LOADER {
  pthread_t thread;
  pthread_mutex_t lock;
  pthread_cond_t wake;
  DAW_JOB *queue, *queue_end; /* to run */
  DAW_JOB *running;
  DAW_JOB *done, *done_end; /* to apply */
  DAW_OS_WAKE *ready;       /* done jobs waiting */
  int stop;
};

static void job_free(DAW_JOB *job) {
  if (job->free) {
    job->free(job);
  }

  else {
    free(job);
  }
}

static void push(DAW_JOB **head, DAW_JOB **end, DAW_JOB *job) {
  job->next = NULL;
  if (*end) {
    (*end)->next = job;
  }

  else {
    *head = job;
  }

  *end = job;
}

static void *run(void *arg) {
  DAW_LOADER *loader = arg;
  pthread_mutex_lock(&loader->lock);

  for (;;) {
    while (!loader->stop && !loader->queue) {
      pthread_cond_wait(&loader->wake, &loader->lock);
    }

    if (loader->stop) {
      break;
    }

    DAW_JOB *job = loader->queue;
    loader->queue = job->next;

    if (!loader->queue) {
      loader->queue_end = NULL;
    }

    loader->running = job;
    pthread_mutex_unlock(&loader->lock);

    if (!atomic_load(&job->cancelled)) {
      job->run(job);
    }

    pthread_mutex_lock(&loader->lock);
    loader->running = NULL;
    push(&loader->done, &loader->done_end, job);
    daw_os_wake_signal(loader->ready);
  }

  pthread_mutex_unlock(&loader->lock);
  return NULL;
}

DAW_LOADER *daw_loader_new(void) {
  DAW_LOADER *loader = calloc(1, sizeof(*loader));
  if (!loader) {
    return NULL;
  }

  loader->ready = daw_os_wake_new();
  if (!loader->ready) {
    free(loader);
    return NULL;
  }

  pthread_mutex_init(&loader->lock, NULL);
  pthread_cond_init(&loader->wake, NULL);

  if (pthread_create(&loader->thread, NULL, run, loader) != 0) {
    pthread_cond_destroy(&loader->wake);
    pthread_mutex_destroy(&loader->lock);
    daw_os_wake_free(loader->ready);
    free(loader);

    return NULL;
  }

  return loader;
}

static void free_list(DAW_JOB *job) {
  while (job) {
    DAW_JOB *next = job->next;
    job_free(job);
    job = next;
  }
}

void daw_loader_free(DAW_LOADER *loader) {
  if (!loader) {
    return;
  }

  pthread_mutex_lock(&loader->lock);
  for (DAW_JOB *j = loader->queue; j; j = j->next) {
    atomic_store(&j->cancelled, 1);
  }

  if (loader->running) {
    atomic_store(&loader->running->cancelled, 1);
  }

  loader->stop = 1;
  pthread_cond_broadcast(&loader->wake);
  pthread_mutex_unlock(&loader->lock);
  pthread_join(loader->thread, NULL);
  free_list(loader->queue);
  free_list(loader->done);
  pthread_cond_destroy(&loader->wake);
  pthread_mutex_destroy(&loader->lock);
  daw_os_wake_free(loader->ready);
  free(loader);
}

intptr_t daw_loader_waitable(const DAW_LOADER *loader) {
  return loader ? daw_os_wake_waitable(loader->ready) : -1;
}

int daw_loader_wait(DAW_LOADER *loader, int ms) {
  return loader && daw_os_wake_wait(loader->ready, ms);
}

int daw_loader_post(DAW_LOADER *loader, DAW_JOB *job) {
  if (!loader) {
    job_free(job);
    return 0;
  }

  atomic_store(&job->cancelled, 0);
  atomic_store(&job->progress, 0);
  pthread_mutex_lock(&loader->lock);
  push(&loader->queue, &loader->queue_end, job);
  pthread_cond_signal(&loader->wake);
  pthread_mutex_unlock(&loader->lock);

  return 1;
}

void daw_loader_cancel(DAW_LOADER *loader, uint64_t key) {
  if (!loader || !key) {
    return;
  }

  pthread_mutex_lock(&loader->lock);
  for (DAW_JOB *j = loader->queue; j; j = j->next) {
    if (j->key == key) {
      atomic_store(&j->cancelled, 1);
    }
  }

  for (DAW_JOB *j = loader->done; j; j = j->next) {
    if (j->key == key) {
      atomic_store(&j->cancelled, 1);
    }
  }

  if (loader->running && loader->running->key == key) {
    atomic_store(&loader->running->cancelled, 1);
  }

  pthread_mutex_unlock(&loader->lock);
}

size_t daw_loader_collect(DAW_LOADER *loader, void *ui) {
  if (!loader) {
    return 0;
  }

  daw_os_wake_drain(loader->ready);
  pthread_mutex_lock(&loader->lock);
  DAW_JOB *job = loader->done;

  loader->done = loader->done_end = NULL;
  pthread_mutex_unlock(&loader->lock);
  size_t count = 0;

  while (job) {
    DAW_JOB *next = job->next;
    /* an apply may cancel a later job (its own key's next one) */
    if (job->apply && !atomic_load(&job->cancelled)) {
      job->apply(job, ui);
      count++;
    }

    job_free(job);
    job = next;
  }

  return count;
}

size_t daw_loader_pending(DAW_LOADER *loader, uint32_t *progress) {
  size_t count = 0;
  uint32_t pr = 0;

  if (loader) {
    pthread_mutex_lock(&loader->lock);
    for (DAW_JOB *j = loader->queue; j; j = j->next) {
      count += !atomic_load(&j->cancelled);
    }

    for (DAW_JOB *j = loader->done; j; j = j->next) {
      count += !atomic_load(&j->cancelled);
    }

    if (loader->running && !atomic_load(&loader->running->cancelled)) {
      count++;
      pr = atomic_load(&loader->running->progress);
    }

    pthread_mutex_unlock(&loader->lock);
  }

  if (progress) {
    *progress = pr;
  }

  return count;
}

int daw_loader_has(DAW_LOADER *loader, uint64_t key) {
  int has = 0;
  if (loader && key) {
    pthread_mutex_lock(&loader->lock);
    for (DAW_JOB *j = loader->queue; j && !has; j = j->next) {
      has = j->key == key && !atomic_load(&j->cancelled);
    }

    for (DAW_JOB *j = loader->done; j && !has; j = j->next) {
      has = j->key == key && !atomic_load(&j->cancelled);
    }

    has |= loader->running && loader->running->key == key &&
           !atomic_load(&loader->running->cancelled);
    pthread_mutex_unlock(&loader->lock);
  }

  return has;
}
