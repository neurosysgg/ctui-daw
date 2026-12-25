#define _POSIX_C_SOURCE 200809L

/* The clips' renders (engine/tonal.h) made behind: before each install
 * every clip is given its render if the project has it, and those it
 * hasn't are posted to the loader -- read and rendered on its thread,
 * kept and the song installed again when they're done; the clip plays
 * Re-Pitch meanwhile. One posted that no clip wants any more (a knob
 * dragged past it) is cancelled; one that failed is said once and not
 * asked for again (a key is what it's made from: a change asks anew).
 * A render no clip plays is freed once the engine has let go of the
 * songs that played it, and never while an export or a freeze (their
 * own songs) runs. */

#include "screen_internal.h"

#include <stdlib.h>
#include <string.h>

#include "import/audio_clip.h"
#include "io/tonal_src.h"

typedef struct {
  DAW_JOB job;
  DAW_PROJECT *p; /* the project it's for: another open, dropped */
  DAW_TONAL_SPEC sp;
  uint64_t key;
  float *src;     /* its frames, when they're in memory (copied here) */
  char *path;     /* else the file's */
  DAW_SAMPLE smp; /* what reading the file needs of the sample */
  int reversed;
  float *frames;    /* run()'s */
  DAW_PEAKS *peaks; /* their waveform, run()'s */
  char err[512];
} TONAL_JOB;

static void tonal_run(DAW_JOB *job) {
  TONAL_JOB *this_job = (TONAL_JOB *)job;
  if (!this_job->src) {
    this_job->smp.path = this_job->path;
    this_job->src =
        daw_tonal_source(&this_job->smp, this_job->reversed, &this_job->sp,
                         this_job->err, sizeof this_job->err);
  }

  if (this_job->src && !atomic_load(&job->cancelled)) {
    this_job->frames = daw_tonal_render(&this_job->sp, this_job->src);
    if (!this_job->frames) {
      snprintf(this_job->err, sizeof this_job->err, "out of memory");
    }

    else {
      /* the Arrangement's waveform (none: drawn from the sample) */
      this_job->peaks =
          daw_peaks_of(this_job->frames, (uint64_t)this_job->sp.frames,
                       this_job->sp.channels, this_job->sp.rate);
    }
  }
}

/* key's entry in screen->tonal (for screen->p); n_tonal none */
static size_t entry(const SCREEN *screen, uint64_t key) {
  for (size_t i = 0; i < screen->n_tonal; i++) {
    if (screen->tonal[i].key == key && screen->tonal[i].p == screen->p) {
      return i;
    }
  }

  return screen->n_tonal;
}

static void tonal_apply(DAW_JOB *job, void *ui) {
  TONAL_JOB *this_job = (TONAL_JOB *)job;
  SCREEN *screen = ui;

  if (this_job->p != screen->p) {
    return;
  }

  const size_t at = entry(screen, this_job->key);
  if (!this_job->frames) {
    if (at < screen->n_tonal) {
      /* kept: not asked for again */
      screen->tonal[at].failed = 1;
    }

    daw_screen_fail(screen, "A clip's render: %s", this_job->err);
    return;
  }

  if (at < screen->n_tonal) {
    screen->tonal[at] = screen->tonal[--screen->n_tonal];
  }

  float *frame = this_job->frames;
  this_job->frames = NULL;
  DAW_TONAL_RENDER *kept =
      daw_tonal_keep(screen->p, this_job->key, &this_job->sp, frame);

  if (!kept) {
    daw_screen_fail(screen, "A clip's render: out of memory");
    return;
  }

  if (!kept->sample->peaks) {
    kept->sample->peaks = this_job->peaks;
    this_job->peaks = NULL;
  }

  daw_screen_reinstall(screen);
}

static void tonal_free(DAW_JOB *job) {
  TONAL_JOB *this_job = (TONAL_JOB *)job;
  daw_tonal_spec_fini(&this_job->sp);
  free(this_job->src);
  free(this_job->path);
  free(this_job->frames);
  daw_peaks_free(this_job->peaks);
  free(this_job);
}

/* a clip's render asked for: posted, unless one for its key is on its way */
static void want(void *ctx, const DAW_CLIP *clip, uint64_t key,
                 DAW_TONAL_SPEC *spec) {
  SCREEN *screen = ctx;
  const size_t at = entry(screen, key);

  if (at < screen->n_tonal) {
    /* on its way, or failed */
    screen->tonal[at].wanted = 1;
    return;
  }

  if (screen->n_tonal == screen->cap_tonal) {
    const size_t cap = screen->cap_tonal ? 2 * screen->cap_tonal : 16;
    void *t = realloc(screen->tonal, cap * sizeof(*screen->tonal));

    if (!t) {
      return;
    }

    screen->tonal = t;
    screen->cap_tonal = cap;
  }

  const DAW_SAMPLE *sample = clip->sample;
  const int reversed = (clip->fx & DAW_CLIP_REVERSE) != 0;
  /* in memory: copied now, on the UI's thread; else its file read there */
  char err[256];
  const int held = !sample->streamed && sample->frames &&
                   sample->total <= (uint64_t)sample->frame_count;
  float *src =
      held ? daw_tonal_source(sample, reversed, spec, err, sizeof err) : NULL;
  char *path = !held && sample->path ? strdup(sample->path) : NULL;
  TONAL_JOB *job = (src || path) ? calloc(1, sizeof(*job)) : NULL;

  if (!job) {
    free(src);
    free(path);
    return;
  }

  job->job.run = tonal_run;
  job->job.apply = tonal_apply;
  job->job.free = tonal_free;
  job->job.key = key;
  job->p = screen->p;
  job->key = key;
  job->sp = *spec;
  spec->map = NULL; /* the job's now */
  job->reversed = reversed;
  job->src = src;
  job->path = path;
  job->smp = *sample;
  job->smp.frames = NULL; /* the model's: never read off its thread */
  job->smp.path = NULL;
  job->smp.peaks = NULL;
  job->smp.streamed = 1; /* read from its file */
  screen->tonal[screen->n_tonal].p = screen->p;
  screen->tonal[screen->n_tonal].key = key;
  screen->tonal[screen->n_tonal].failed = 0;
  screen->tonal[screen->n_tonal++].wanted = 1;
  daw_loader_post(screen->loader, &job->job);
}

/* whether a wanted entry has key (the same render for the project open
 * now: its job is that one's to keep) */
static int wanted_again(const SCREEN *screen, uint64_t key) {
  for (size_t i = 0; i < screen->n_tonal; i++) {
    if (screen->tonal[i].wanted && screen->tonal[i].key == key) {
      return 1;
    }
  }

  return 0;
}

void daw_screen_renders(SCREEN *screen) {
  DAW_ENGINE *engine = screen->e;
  const uint32_t gen = engine ? daw_engine_generation(engine) + 1 : 0;
  const uint32_t retired = engine ? daw_engine_retired(engine) : 0;
  const int freeing = engine && !screen->ex.x && !screen->fz.f;

  if (!screen->loader) {
    /* none: made here and now */
    char err[512];
    if (!daw_tonal_make_all(screen->p, err, sizeof err)) {
      daw_screen_fail(screen, "%s", err);
    }
  }

  for (size_t i = 0; i < screen->n_tonal; i++) {
    screen->tonal[i].wanted = 0;
  }

  daw_tonal_sync(screen->p, gen, retired, freeing, screen->loader ? want : NULL,
                 screen);
  /* posted for what no clip asks for now (or another project): dropped;
   * a failure no clip asks for forgotten (asked for again, it's tried) */
  for (size_t i = 0; i < screen->n_tonal;) {
    if (!screen->tonal[i].wanted) {
      if (!screen->tonal[i].failed &&
          !wanted_again(screen, screen->tonal[i].key)) {
        daw_loader_cancel(screen->loader, screen->tonal[i].key);
      }

      screen->tonal[i] = screen->tonal[--screen->n_tonal];
    }

    else {
      i++;
    }
  }
}
