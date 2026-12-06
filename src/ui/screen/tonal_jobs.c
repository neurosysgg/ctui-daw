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

static void tonal_run(DAW_JOB *j) {
  TONAL_JOB *r = (TONAL_JOB *)j;
  if (!r->src) {
    r->smp.path = r->path;
    r->src =
        daw_tonal_source(&r->smp, r->reversed, &r->sp, r->err, sizeof r->err);
  }
  if (r->src && !atomic_load(&j->cancelled)) {
    r->frames = daw_tonal_render(&r->sp, r->src);
    if (!r->frames) {
      snprintf(r->err, sizeof r->err, "out of memory");
    } else { /* the Arrangement's waveform (none: drawn from the sample) */
      r->peaks = daw_peaks_of(r->frames, (uint64_t)r->sp.frames, r->sp.channels,
                              r->sp.rate);
    }
  }
}

/* key's entry in s->tonal (for s->p); n_tonal none */
static size_t entry(const SCREEN *s, uint64_t key) {
  for (size_t i = 0; i < s->n_tonal; i++) {
    if (s->tonal[i].key == key && s->tonal[i].p == s->p) {
      return i;
    }
  }
  return s->n_tonal;
}

static void tonal_apply(DAW_JOB *j, void *ui) {
  TONAL_JOB *r = (TONAL_JOB *)j;
  SCREEN *s = ui;
  if (r->p != s->p) {
    return;
  }
  const size_t at = entry(s, r->key);
  if (!r->frames) {
    if (at < s->n_tonal) { /* kept: not asked for again */
      s->tonal[at].failed = 1;
    }
    daw_screen_fail(s, "A clip's render: %s", r->err);
    return;
  }
  if (at < s->n_tonal) {
    s->tonal[at] = s->tonal[--s->n_tonal];
  }
  float *f = r->frames;
  r->frames = NULL;
  DAW_TONAL_RENDER *kept = daw_tonal_keep(s->p, r->key, &r->sp, f);
  if (!kept) {
    daw_screen_fail(s, "A clip's render: out of memory");
    return;
  }
  if (!kept->sample->peaks) {
    kept->sample->peaks = r->peaks;
    r->peaks = NULL;
  }
  daw_screen_reinstall(s);
}

static void tonal_free(DAW_JOB *j) {
  TONAL_JOB *r = (TONAL_JOB *)j;
  daw_tonal_spec_fini(&r->sp);
  free(r->src);
  free(r->path);
  free(r->frames);
  daw_peaks_free(r->peaks);
  free(r);
}

/* a clip's render asked for: posted, unless one for its key is on its way */
static void want(void *ctx, const DAW_CLIP *c, uint64_t key,
                 DAW_TONAL_SPEC *sp) {
  SCREEN *s = ctx;
  const size_t at = entry(s, key);
  if (at < s->n_tonal) { /* on its way, or failed */
    s->tonal[at].wanted = 1;
    return;
  }
  if (s->n_tonal == s->cap_tonal) {
    const size_t cap = s->cap_tonal ? 2 * s->cap_tonal : 16;
    void *t = realloc(s->tonal, cap * sizeof(*s->tonal));
    if (!t) {
      return;
    }
    s->tonal = t;
    s->cap_tonal = cap;
  }
  const DAW_SAMPLE *smp = c->sample;
  const int reversed = (c->fx & DAW_CLIP_REVERSE) != 0;
  /* in memory: copied now, on the UI's thread; else its file read there */
  char err[256];
  const int held =
      !smp->streamed && smp->frames && smp->total <= (uint64_t)smp->frame_count;
  float *src =
      held ? daw_tonal_source(smp, reversed, sp, err, sizeof err) : NULL;
  char *path = !held && smp->path ? strdup(smp->path) : NULL;
  TONAL_JOB *r = (src || path) ? calloc(1, sizeof(*r)) : NULL;
  if (!r) {
    free(src);
    free(path);
    return;
  }
  r->job.run = tonal_run;
  r->job.apply = tonal_apply;
  r->job.free = tonal_free;
  r->job.key = key;
  r->p = s->p;
  r->key = key;
  r->sp = *sp;
  sp->map = NULL; /* the job's now */
  r->reversed = reversed;
  r->src = src;
  r->path = path;
  r->smp = *smp;
  r->smp.frames = NULL; /* the model's: never read off its thread */
  r->smp.path = NULL;
  r->smp.peaks = NULL;
  r->smp.streamed = 1; /* read from its file */
  s->tonal[s->n_tonal].p = s->p;
  s->tonal[s->n_tonal].key = key;
  s->tonal[s->n_tonal].failed = 0;
  s->tonal[s->n_tonal++].wanted = 1;
  daw_loader_post(s->loader, &r->job);
}

/* whether a wanted entry has key (the same render for the project open
 * now: its job is that one's to keep) */
static int wanted_again(const SCREEN *s, uint64_t key) {
  for (size_t i = 0; i < s->n_tonal; i++) {
    if (s->tonal[i].wanted && s->tonal[i].key == key) {
      return 1;
    }
  }
  return 0;
}

void daw_screen_renders(SCREEN *s) {
  DAW_ENGINE *e = s->e;
  const uint32_t gen = e ? daw_engine_generation(e) + 1 : 0;
  const uint32_t retired = e ? daw_engine_retired(e) : 0;
  const int freeing = e && !s->ex.x && !s->fz.f;
  if (!s->loader) { /* none: made here and now */
    char err[512];
    if (!daw_tonal_make_all(s->p, err, sizeof err)) {
      daw_screen_fail(s, "%s", err);
    }
  }
  for (size_t i = 0; i < s->n_tonal; i++) {
    s->tonal[i].wanted = 0;
  }
  daw_tonal_sync(s->p, gen, retired, freeing, s->loader ? want : NULL, s);
  /* posted for what no clip asks for now (or another project): dropped;
   * a failure no clip asks for forgotten (asked for again, it's tried) */
  for (size_t i = 0; i < s->n_tonal;) {
    if (!s->tonal[i].wanted) {
      if (!s->tonal[i].failed && !wanted_again(s, s->tonal[i].key)) {
        daw_loader_cancel(s->loader, s->tonal[i].key);
      }
      s->tonal[i] = s->tonal[--s->n_tonal];
    } else {
      i++;
    }
  }
}
