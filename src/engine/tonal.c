#include "tonal.h"

#include <stdlib.h>
#include <string.h>

#include "clips.h"
#include "hash.h"
#include "offline/elem.h"
#include "offline/pv.h"
#include "offline/sinc.h"
#include "offline/stretch.h"
#include "tempo.h"

/* the phase vocoder's window: twice the stretcher's (~43 ms), a tone's
 * partials resolved; the formants' lifter ~1.5 ms */
#define WIN_SCALE 2
#define LIFTER_MS 1.5
/* the frames read either side of the map's span: a window and the
 * sinc's taps */
#define SPAN_PAD 64

static int warped(const DAW_CLIP *c) {
  return c->warp && c->bpm_milli && c->sample && c->sample->rate;
}

int daw_tonal_needs(const DAW_CLIP *c) {
  const DAW_SAMPLE *s = c->sample;
  return s && !s->loading && !s->missing && s->total && s->rate && !c->muted &&
         (c->transpose || (c->tonal && warped(c)));
}

static size_t win_of(uint32_t rate) {
  return udsp_stretch_window(rate) * WIN_SCALE;
}

int daw_tonal_spec(const DAW_CLIP *c, const DAW_TEMPO_MAP *m,
                   DAW_TONAL_SPEC *sp) {
  memset(sp, 0, sizeof *sp);
  if (!daw_tonal_needs(c)) {
    return 0;
  }
  const int64_t cs = daw_tempo_map_frame(m, c->start);
  int64_t n = daw_tempo_map_frame(m, c->start + c->length) - cs;
  const int64_t left = daw_clip_sample_end(c, m) - cs;
  n = left < n ? left : n;
  if (n <= 0) {
    return 0;
  }
  sp->rate = c->sample->rate;
  sp->channels = c->sample->channels ? c->sample->channels : 1;
  sp->channels = sp->channels > 2 ? 2 : sp->channels;
  sp->frames = n;
  sp->n_map = (size_t)(n / DAW_TONAL_GRID) + 2;
  sp->map = malloc(sp->n_map * sizeof(double));
  if (!sp->map) {
    return 0;
  }
  double lo = 0.0, hi = 0.0;
  for (size_t i = 0; i < sp->n_map; i++) {
    sp->map[i] = daw_clip_source(c, m, cs + (int64_t)i * DAW_TONAL_GRID);
    lo = i == 0 || sp->map[i] < lo ? sp->map[i] : lo;
    hi = i == 0 || sp->map[i] > hi ? sp->map[i] : hi;
  }
  sp->repitch = warped(c) && !c->tonal;
  sp->cents = c->transpose;
  sp->formants = c->formants && c->transpose;
  /* what it reads: the map's span, a window and the taps either side, in
   * the file */
  const int64_t pad = (int64_t)win_of(sp->rate) + SPAN_PAD;
  const int64_t total = (int64_t)c->sample->total;
  int64_t a = (int64_t)lo - pad, b = (int64_t)hi + 1 + pad;
  a = a < 0 ? 0 : (a > total ? total : a);
  b = b < a ? a : (b > total ? total : b);
  sp->first = a;
  sp->count = b - a;
  return 1;
}

void daw_tonal_spec_fini(DAW_TONAL_SPEC *sp) {
  free(sp->map);
  sp->map = NULL;
}

uint64_t daw_tonal_key(const DAW_CLIP *c, const DAW_TONAL_SPEC *sp) {
  uint64_t h = DAW_FNV_BASIS;
  const uintptr_t smp = (uintptr_t)c->sample;
  const uint32_t rev = (c->fx & DAW_CLIP_REVERSE) != 0;
  h = daw_fnv(h, &smp, sizeof smp);
  h = daw_fnv(h, &rev, sizeof rev);
  h = daw_fnv(h, &sp->frames, sizeof sp->frames);
  h = daw_fnv(h, &sp->channels, sizeof sp->channels);
  h = daw_fnv(h, &sp->repitch, sizeof sp->repitch);
  h = daw_fnv(h, &sp->cents, sizeof sp->cents);
  h = daw_fnv(h, &sp->formants, sizeof sp->formants);
  h = daw_fnv(h, sp->map, sp->n_map * sizeof(double));
  return h ? h : 1; /* 0: a loader job for nothing */
}

/* the map at frame t of the clip (any t: its ends' slopes go on past
 * them), less `first` */
static double map_at(const DAW_TONAL_SPEC *sp, double t) {
  const double g = t / DAW_TONAL_GRID;
  size_t i = g <= 0.0 ? 0 : (size_t)g;
  i = i + 1 < sp->n_map ? i : sp->n_map - 2;
  const double fr = g - (double)i;
  return sp->map[i] + (sp->map[i + 1] - sp->map[i]) * fr - (double)sp->first;
}

/* a position as a frame and its fraction (of 2^32): the frame its floor */
static void fixed(double pos, int64_t *frame, uint32_t *frac) {
  int64_t f = (int64_t)pos;
  f -= (double)f > pos;
  *frame = f;
  *frac = (uint32_t)((pos - (double)f) * 4294967296.0);
}

/* n frames of src read along the map, a grid's run at a time at the speed
 * joining its points (the engine's warped read) */
static void read_along(const DAW_TONAL_SPEC *sp, const UDSP_VSINC *k,
                       const float *src, float *out) {
  const uint32_t ch = sp->channels;
  for (int64_t t = 0; t < sp->frames; t += DAW_TONAL_GRID) {
    const size_t i = (size_t)(t / DAW_TONAL_GRID);
    const int64_t n =
        sp->frames - t < DAW_TONAL_GRID ? sp->frames - t : DAW_TONAL_GRID;
    const double a = sp->map[i] - (double)sp->first;
    const double speed = (sp->map[i + 1] - sp->map[i]) / DAW_TONAL_GRID;
    int64_t frame;
    uint32_t frac;
    fixed(a, &frame, &frac);
    const uint64_t step =
        speed > 0.0 ? (uint64_t)(speed * 4294967296.0 + 0.5) : 0;
    udsp_vsinc_run(k, src, ch, 0, (size_t)sp->count, frame, frac, step,
                   out + (size_t)t * ch, ch, (size_t)n);
  }
}

float *daw_tonal_render(const DAW_TONAL_SPEC *sp, const float *src) {
  const uint32_t ch = sp->channels;
  const size_t n = (size_t)sp->frames;
  const double ratio = udsp_elem_exp(sp->cents / 1200.0 * UDSP_ELEM_LN2);
  float *table = malloc(udsp_vsinc_floats(UDSP_VSINC_ZEROS) * sizeof(float));
  float *out = malloc(n * ch * sizeof(float));
  float *along = sp->repitch ? malloc(n * ch * sizeof(float)) : NULL;
  /* the vocoder's output: the clip ratio times as long */
  const size_t ylen = (size_t)((double)n * ratio) + SPAN_PAD;
  const UDSP_PV pv = {.win = win_of(sp->rate),
                      .channels = ch,
                      .transients = 1,
                      .formant = sp->formants ? ratio : 0.0,
                      .lifter = (size_t)(sp->rate * LIFTER_MS / 1000.0)};
  const size_t frames = udsp_pv_frames(&pv, ylen);
  float *y = malloc(ylen * ch * sizeof(float));
  double *pos = malloc(frames * sizeof(double));
  float *scratch = malloc(udsp_pv_scratch(&pv, ylen) * sizeof(float));
  int ok = table && out && y && pos && scratch && (!sp->repitch || along);
  if (ok) {
    UDSP_VSINC k;
    udsp_vsinc_init(&k, UDSP_VSINC_ZEROS, table);
    const float *x = src;
    size_t xn = (size_t)sp->count;
    if (sp->repitch) { /* as the engine plays it: then frame t is t */
      read_along(sp, &k, src, along);
      x = along;
      xn = n;
    }
    for (size_t j = 0; j < frames; j++) {
      const double t = udsp_pv_centre(&pv, j) / ratio;
      pos[j] = sp->repitch ? t : map_at(sp, t);
    }
    udsp_pv_run(&pv, x, xn, pos, y, ylen, scratch);
    /* read back ratio times faster: the clip's length, the pitch moved */
    const uint64_t step = (uint64_t)(ratio * 4294967296.0 + 0.5);
    udsp_vsinc_run(&k, y, ch, 0, ylen, 0, 0, step, out, ch, n);
  }
  free(scratch);
  free(pos);
  free(y);
  free(along);
  free(table);
  if (!ok) {
    free(out);
    return NULL;
  }
  return out;
}

DAW_TONAL_RENDER *daw_tonal_find(DAW_PROJECT *p, uint64_t key) {
  for (size_t i = 0; i < p->n_renders; i++) {
    if (p->renders[i].key == key) {
      return &p->renders[i];
    }
  }
  return NULL;
}

DAW_TONAL_RENDER *daw_tonal_keep(DAW_PROJECT *p, uint64_t key,
                                 const DAW_TONAL_SPEC *sp, float *frames) {
  DAW_TONAL_RENDER *had = daw_tonal_find(p, key);
  if (had) {
    free(frames);
    return had;
  }
  if (sp->frames > (int64_t)UINT32_MAX) {
    free(frames);
    return NULL;
  }
  if (p->n_renders == p->cap_renders) {
    const size_t cap = p->cap_renders ? 2 * p->cap_renders : 8;
    DAW_TONAL_RENDER *r = realloc(p->renders, cap * sizeof(*r));
    if (!r) {
      free(frames);
      return NULL;
    }
    p->renders = r;
    p->cap_renders = cap;
  }
  DAW_SAMPLE *s = calloc(1, sizeof(*s));
  if (!s) {
    free(frames);
    return NULL;
  }
  s->frames = frames;
  s->frame_count = (uint32_t)sp->frames;
  s->total = (uint64_t)sp->frames;
  s->rate = sp->rate;
  s->channels = sp->channels;
  DAW_TONAL_RENDER *r = &p->renders[p->n_renders++];
  *r = (DAW_TONAL_RENDER){.sample = s, .key = key, .used = 0};
  return r;
}

static void render_free(DAW_TONAL_RENDER *r) {
  daw_peaks_free(r->sample->peaks);
  free(r->sample->frames);
  free(r->sample);
}

/* a track's clips (and its takes') synced; how many are missing */
static size_t
sync_track(DAW_PROJECT *p, DAW_TRACK *t, uint32_t gen, unsigned char *kept,
           size_t n_kept, uint64_t *asked, size_t *n_asked,
           void (*want)(void *, const DAW_CLIP *, uint64_t, DAW_TONAL_SPEC *),
           void *ctx) {
  size_t missing = 0;
  for (size_t i = 0; i < t->n_clips; i++) {
    DAW_CLIP *c = t->clips[i];
    c->render = NULL;
    DAW_TONAL_SPEC sp;
    if (!daw_tonal_spec(c, &p->tempo, &sp)) {
      continue;
    }
    const uint64_t key = daw_tonal_key(c, &sp);
    DAW_TONAL_RENDER *r = daw_tonal_find(p, key);
    if (r) {
      c->render = r->sample;
      r->used = gen;
      /* (a render want just made is past the scratch: it stays) */
      if (kept && (size_t)(r - p->renders) < n_kept) {
        kept[r - p->renders] = 1;
      }
    } else {
      missing++;
      int seen = 0;
      for (size_t k = 0; k < *n_asked && !seen; k++) {
        seen = asked[k] == key;
      }
      if (!seen && want) {
        asked[(*n_asked)++] = key;
        want(ctx, c, key, &sp);
      }
    }
    daw_tonal_spec_fini(&sp);
  }
  for (size_t i = 0; i < t->n_takes; i++) {
    missing += sync_track(p, t->takes[i], gen, kept, n_kept, asked, n_asked,
                          want, ctx);
  }
  return missing;
}

/* the clips of t and its takes */
static size_t clips_of(const DAW_TRACK *t) {
  size_t n = t->n_clips;
  for (size_t i = 0; i < t->n_takes; i++) {
    n += clips_of(t->takes[i]);
  }
  return n;
}

size_t daw_tonal_sync(DAW_PROJECT *p, uint32_t gen, uint32_t retired,
                      int freeing,
                      void (*want)(void *ctx, const DAW_CLIP *c, uint64_t key,
                                   DAW_TONAL_SPEC *sp),
                      void *ctx) {
  size_t clips = 0;
  for (size_t i = 0; i < p->n_tracks; i++) {
    clips += clips_of(p->tracks[i]);
  }
  /* want may add renders (the command line's makes them there and then):
   * those past n_kept are new, kept */
  const size_t n_kept = p->n_renders;
  unsigned char *kept = calloc(n_kept + 1, 1);
  uint64_t *asked = malloc((clips + 1) * sizeof(uint64_t));
  if (!kept || !asked) { /* out of memory: nothing freed, nothing asked */
    free(kept);
    free(asked);
    kept = NULL;
    asked = NULL;
    freeing = 0;
    want = NULL;
  }
  size_t n_asked = 0, missing = 0;
  for (size_t i = 0; i < p->n_tracks; i++) {
    /* without the scratch: every clip assigned all the same */
    missing += sync_track(p, p->tracks[i], gen, kept, n_kept, asked, &n_asked,
                          want, ctx);
  }
  size_t k = 0;
  for (size_t i = 0; i < p->n_renders; i++) {
    DAW_TONAL_RENDER *r = &p->renders[i];
    if (freeing && i < n_kept && !kept[i] && r->used <= retired) {
      render_free(r);
      continue;
    }
    p->renders[k++] = *r;
  }
  /* the renders moved up: the clips point to their samples, which stay */
  p->n_renders = k;
  free(kept);
  free(asked);
  return missing;
}

void daw_tonal_clear(DAW_PROJECT *p) {
  for (size_t i = 0; i < p->n_renders; i++) {
    render_free(&p->renders[i]);
  }
  free(p->renders);
  p->renders = NULL;
  p->n_renders = p->cap_renders = 0;
}
