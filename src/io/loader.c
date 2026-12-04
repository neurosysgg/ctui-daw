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

static void job_free(DAW_JOB *j) {
  if (j->free) {
    j->free(j);
  } else {
    free(j);
  }
}

static void push(DAW_JOB **head, DAW_JOB **end, DAW_JOB *j) {
  j->next = NULL;
  if (*end) {
    (*end)->next = j;
  } else {
    *head = j;
  }
  *end = j;
}

static void *run(void *arg) {
  DAW_LOADER *l = arg;
  pthread_mutex_lock(&l->lock);
  for (;;) {
    while (!l->stop && !l->queue) {
      pthread_cond_wait(&l->wake, &l->lock);
    }
    if (l->stop) {
      break;
    }
    DAW_JOB *j = l->queue;
    l->queue = j->next;
    if (!l->queue) {
      l->queue_end = NULL;
    }
    l->running = j;
    pthread_mutex_unlock(&l->lock);
    if (!atomic_load(&j->cancelled)) {
      j->run(j);
    }
    pthread_mutex_lock(&l->lock);
    l->running = NULL;
    push(&l->done, &l->done_end, j);
    daw_os_wake_signal(l->ready);
  }
  pthread_mutex_unlock(&l->lock);
  return NULL;
}

DAW_LOADER *daw_loader_new(void) {
  DAW_LOADER *l = calloc(1, sizeof(*l));
  if (!l) {
    return NULL;
  }
  l->ready = daw_os_wake_new();
  if (!l->ready) {
    free(l);
    return NULL;
  }
  pthread_mutex_init(&l->lock, NULL);
  pthread_cond_init(&l->wake, NULL);
  if (pthread_create(&l->thread, NULL, run, l) != 0) {
    pthread_cond_destroy(&l->wake);
    pthread_mutex_destroy(&l->lock);
    daw_os_wake_free(l->ready);
    free(l);
    return NULL;
  }
  return l;
}

static void free_list(DAW_JOB *j) {
  while (j) {
    DAW_JOB *next = j->next;
    job_free(j);
    j = next;
  }
}

void daw_loader_free(DAW_LOADER *l) {
  if (!l) {
    return;
  }
  pthread_mutex_lock(&l->lock);
  for (DAW_JOB *j = l->queue; j; j = j->next) {
    atomic_store(&j->cancelled, 1);
  }
  if (l->running) {
    atomic_store(&l->running->cancelled, 1);
  }
  l->stop = 1;
  pthread_cond_broadcast(&l->wake);
  pthread_mutex_unlock(&l->lock);
  pthread_join(l->thread, NULL);
  free_list(l->queue);
  free_list(l->done);
  pthread_cond_destroy(&l->wake);
  pthread_mutex_destroy(&l->lock);
  daw_os_wake_free(l->ready);
  free(l);
}

intptr_t daw_loader_waitable(const DAW_LOADER *l) {
  return l ? daw_os_wake_waitable(l->ready) : -1;
}

int daw_loader_wait(DAW_LOADER *l, int ms) {
  return l && daw_os_wake_wait(l->ready, ms);
}

int daw_loader_post(DAW_LOADER *l, DAW_JOB *j) {
  if (!l) {
    job_free(j);
    return 0;
  }
  atomic_store(&j->cancelled, 0);
  atomic_store(&j->progress, 0);
  pthread_mutex_lock(&l->lock);
  push(&l->queue, &l->queue_end, j);
  pthread_cond_signal(&l->wake);
  pthread_mutex_unlock(&l->lock);
  return 1;
}

void daw_loader_cancel(DAW_LOADER *l, uint64_t key) {
  if (!l || !key) {
    return;
  }
  pthread_mutex_lock(&l->lock);
  for (DAW_JOB *j = l->queue; j; j = j->next) {
    if (j->key == key) {
      atomic_store(&j->cancelled, 1);
    }
  }
  for (DAW_JOB *j = l->done; j; j = j->next) {
    if (j->key == key) {
      atomic_store(&j->cancelled, 1);
    }
  }
  if (l->running && l->running->key == key) {
    atomic_store(&l->running->cancelled, 1);
  }
  pthread_mutex_unlock(&l->lock);
}

size_t daw_loader_collect(DAW_LOADER *l, void *ui) {
  if (!l) {
    return 0;
  }
  daw_os_wake_drain(l->ready);
  pthread_mutex_lock(&l->lock);
  DAW_JOB *j = l->done;
  l->done = l->done_end = NULL;
  pthread_mutex_unlock(&l->lock);
  size_t k = 0;
  while (j) {
    DAW_JOB *next = j->next;
    /* an apply may cancel a later job (its own key's next one) */
    if (j->apply && !atomic_load(&j->cancelled)) {
      j->apply(j, ui);
      k++;
    }
    job_free(j);
    j = next;
  }
  return k;
}

size_t daw_loader_pending(DAW_LOADER *l, uint32_t *progress) {
  size_t n = 0;
  uint32_t pr = 0;
  if (l) {
    pthread_mutex_lock(&l->lock);
    for (DAW_JOB *j = l->queue; j; j = j->next) {
      n += !atomic_load(&j->cancelled);
    }
    for (DAW_JOB *j = l->done; j; j = j->next) {
      n += !atomic_load(&j->cancelled);
    }
    if (l->running && !atomic_load(&l->running->cancelled)) {
      n++;
      pr = atomic_load(&l->running->progress);
    }
    pthread_mutex_unlock(&l->lock);
  }
  if (progress) {
    *progress = pr;
  }
  return n;
}

int daw_loader_has(DAW_LOADER *l, uint64_t key) {
  int has = 0;
  if (l && key) {
    pthread_mutex_lock(&l->lock);
    for (DAW_JOB *j = l->queue; j && !has; j = j->next) {
      has = j->key == key && !atomic_load(&j->cancelled);
    }
    for (DAW_JOB *j = l->done; j && !has; j = j->next) {
      has = j->key == key && !atomic_load(&j->cancelled);
    }
    has |= l->running && l->running->key == key &&
           !atomic_load(&l->running->cancelled);
    pthread_mutex_unlock(&l->lock);
  }
  return has;
}
