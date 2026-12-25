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

static int warped(const DAW_CLIP *clip) {
  return clip->warp && clip->bpm_milli && clip->sample && clip->sample->rate;
}

int daw_tonal_needs(const DAW_CLIP *clip) {
  const DAW_SAMPLE *sample = clip->sample;
  return sample && !sample->loading && !sample->missing && sample->total &&
         sample->rate && !clip->muted &&
         (clip->transpose || (clip->tonal && warped(clip)));
}

static size_t win_of(uint32_t rate) {
  return udsp_stretch_window(rate) * WIN_SCALE;
}

int daw_tonal_spec(const DAW_CLIP *clip, const DAW_TEMPO_MAP *tempo_map,
                   DAW_TONAL_SPEC *spec) {
  memset(spec, 0, sizeof *spec);
  if (!daw_tonal_needs(clip)) {
    return 0;
  }

  const int64_t frame = daw_tempo_map_frame(tempo_map, clip->start);
  int64_t count =
      daw_tempo_map_frame(tempo_map, clip->start + clip->length) - frame;
  const int64_t left = daw_clip_sample_end(clip, tempo_map) - frame;

  count = left < count ? left : count;
  if (count <= 0) {
    return 0;
  }

  spec->rate = clip->sample->rate;
  spec->channels = clip->sample->channels ? clip->sample->channels : 1;
  spec->channels = spec->channels > 2 ? 2 : spec->channels;
  spec->frames = count;
  spec->n_map = (size_t)(count / DAW_TONAL_GRID) + 2;
  spec->map = malloc(spec->n_map * sizeof(double));

  if (!spec->map) {
    return 0;
  }

  double lo = 0.0;
  double hi = 0.0;

  for (size_t i = 0; i < spec->n_map; i++) {
    spec->map[i] =
        daw_clip_source(clip, tempo_map, frame + (int64_t)i * DAW_TONAL_GRID);
    lo = i == 0 || spec->map[i] < lo ? spec->map[i] : lo;
    hi = i == 0 || spec->map[i] > hi ? spec->map[i] : hi;
  }

  spec->repitch = warped(clip) && !clip->tonal;
  spec->cents = clip->transpose;
  spec->formants = clip->formants && clip->transpose;
  /* what it reads: the map's span, a window and the taps either side, in
   * the file */
  const int64_t pad = (int64_t)win_of(spec->rate) + SPAN_PAD;
  const int64_t total = (int64_t)clip->sample->total;
  int64_t a = (int64_t)lo - pad;
  int64_t b = (int64_t)hi + 1 + pad;

  a = a < 0 ? 0 : (a > total ? total : a);
  b = b < a ? a : (b > total ? total : b);
  spec->first = a;
  spec->count = b - a;

  return 1;
}

void daw_tonal_spec_fini(DAW_TONAL_SPEC *spec) {
  free(spec->map);
  spec->map = NULL;
}

uint64_t daw_tonal_key(const DAW_CLIP *clip, const DAW_TONAL_SPEC *spec) {
  uint64_t hash = DAW_FNV_BASIS;
  const uintptr_t smp = (uintptr_t)clip->sample;
  const uint32_t rev = (clip->fx & DAW_CLIP_REVERSE) != 0;

  hash = daw_fnv(hash, &smp, sizeof smp);
  hash = daw_fnv(hash, &rev, sizeof rev);
  hash = daw_fnv(hash, &spec->frames, sizeof spec->frames);
  hash = daw_fnv(hash, &spec->channels, sizeof spec->channels);
  hash = daw_fnv(hash, &spec->repitch, sizeof spec->repitch);
  hash = daw_fnv(hash, &spec->cents, sizeof spec->cents);
  hash = daw_fnv(hash, &spec->formants, sizeof spec->formants);
  hash = daw_fnv(hash, spec->map, spec->n_map * sizeof(double));

  return hash ? hash : 1; /* 0: a loader job for nothing */
}

/* the map at frame t of the clip (any t: its ends' slopes go on past
 * them), less `first` */
static double map_at(const DAW_TONAL_SPEC *spec, double t) {
  const double grid_at = t / DAW_TONAL_GRID;
  size_t i = grid_at <= 0.0 ? 0 : (size_t)grid_at;
  i = i + 1 < spec->n_map ? i : spec->n_map - 2;
  const double fr = grid_at - (double)i;

  return spec->map[i] + (spec->map[i + 1] - spec->map[i]) * fr -
         (double)spec->first;
}

/* a position as a frame and its fraction (of 2^32): the frame its floor */
static void fixed(double pos, int64_t *frame, uint32_t *frac) {
  int64_t frame_at = (int64_t)pos;
  frame_at -= (double)frame_at > pos;
  *frame = frame_at;
  *frac = (uint32_t)((pos - (double)frame_at) * 4294967296.0);
}

/* `part` frames of src read along the map, a grid's run at a time at the speed
 * joining its points (the engine's warped read) */
static void read_along(const DAW_TONAL_SPEC *spec, const UDSP_VSINC *vsinc,
                       const float *src, float *out) {
  const uint32_t ch = spec->channels;
  for (int64_t tick = 0; tick < spec->frames; tick += DAW_TONAL_GRID) {
    const size_t i = (size_t)(tick / DAW_TONAL_GRID);
    const int64_t part = spec->frames - tick < DAW_TONAL_GRID
                             ? spec->frames - tick
                             : DAW_TONAL_GRID;
    const double a = spec->map[i] - (double)spec->first;
    const double speed = (spec->map[i + 1] - spec->map[i]) / DAW_TONAL_GRID;
    int64_t frame;
    uint32_t frac;
    fixed(a, &frame, &frac);

    const uint64_t step =
        speed > 0.0 ? (uint64_t)(speed * 4294967296.0 + 0.5) : 0;
    udsp_vsinc_run(vsinc, src, ch, 0, (size_t)spec->count, frame, frac, step,
                   out + (size_t)tick * ch, ch, (size_t)part);
  }
}

float *daw_tonal_render(const DAW_TONAL_SPEC *spec, const float *src) {
  const uint32_t ch = spec->channels;
  const size_t frame_count = (size_t)spec->frames;
  const double ratio = udsp_elem_exp(spec->cents / 1200.0 * UDSP_ELEM_LN2);
  float *table = malloc(udsp_vsinc_floats(UDSP_VSINC_ZEROS) * sizeof(float));
  float *out = malloc(frame_count * ch * sizeof(float));
  float *along =
      spec->repitch ? malloc(frame_count * ch * sizeof(float)) : NULL;
  /* the vocoder's output: the clip ratio times as long */
  const size_t ylen = (size_t)((double)frame_count * ratio) + SPAN_PAD;
  const UDSP_PV pv = {.win = win_of(spec->rate),
                      .channels = ch,
                      .transients = 1,
                      .formant = spec->formants ? ratio : 0.0,
                      .lifter = (size_t)(spec->rate * LIFTER_MS / 1000.0)};
  const size_t frames = udsp_pv_frames(&pv, ylen);
  float *y = malloc(ylen * ch * sizeof(float));
  double *pos = malloc(frames * sizeof(double));
  float *scratch = malloc(udsp_pv_scratch(&pv, ylen) * sizeof(float));
  int ok = table && out && y && pos && scratch && (!spec->repitch || along);

  if (ok) {
    UDSP_VSINC vsinc;
    udsp_vsinc_init(&vsinc, UDSP_VSINC_ZEROS, table);

    const float *x = src;
    size_t count = (size_t)spec->count;

    if (spec->repitch) {
      /* as the engine plays it: then frame t is t */
      read_along(spec, &vsinc, src, along);
      x = along;
      count = frame_count;
    }

    for (size_t j = 0; j < frames; j++) {
      const double t = udsp_pv_centre(&pv, j) / ratio;
      pos[j] = spec->repitch ? t : map_at(spec, t);
    }

    udsp_pv_run(&pv, x, count, pos, y, ylen, scratch);
    /* read back ratio times faster: the clip's length, the pitch moved */
    const uint64_t step = (uint64_t)(ratio * 4294967296.0 + 0.5);

    udsp_vsinc_run(&vsinc, y, ch, 0, ylen, 0, 0, step, out, ch, frame_count);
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

DAW_TONAL_RENDER *daw_tonal_find(DAW_PROJECT *project, uint64_t key) {
  for (size_t i = 0; i < project->n_renders; i++) {
    if (project->renders[i].key == key) {
      return &project->renders[i];
    }
  }

  return NULL;
}

DAW_TONAL_RENDER *daw_tonal_keep(DAW_PROJECT *project, uint64_t key,
                                 const DAW_TONAL_SPEC *spec, float *frames) {
  DAW_TONAL_RENDER *had = daw_tonal_find(project, key);
  if (had) {
    free(frames);
    return had;
  }

  if (spec->frames > (int64_t)UINT32_MAX) {
    free(frames);
    return NULL;
  }

  if (project->n_renders == project->cap_renders) {
    const size_t cap = project->cap_renders ? 2 * project->cap_renders : 8;
    DAW_TONAL_RENDER *grown = realloc(project->renders, cap * sizeof(*grown));

    if (!grown) {
      free(frames);
      return NULL;
    }

    project->renders = grown;
    project->cap_renders = cap;
  }

  DAW_SAMPLE *sample = calloc(1, sizeof(*sample));
  if (!sample) {
    free(frames);
    return NULL;
  }

  sample->frames = frames;
  sample->frame_count = (uint32_t)spec->frames;
  sample->total = (uint64_t)spec->frames;
  sample->rate = spec->rate;
  sample->channels = spec->channels;
  DAW_TONAL_RENDER *tonal_render = &project->renders[project->n_renders++];

  *tonal_render = (DAW_TONAL_RENDER){.sample = sample, .key = key, .used = 0};
  return tonal_render;
}

static void render_free(DAW_TONAL_RENDER *tonal_render) {
  daw_peaks_free(tonal_render->sample->peaks);
  free(tonal_render->sample->frames);
  free(tonal_render->sample);
}

/* a track's clips (and its takes') synced; how many are missing */
static size_t
sync_track(DAW_PROJECT *project, DAW_TRACK *track, uint32_t gen,
           unsigned char *kept, size_t n_kept, uint64_t *asked, size_t *n_asked,
           void (*want)(void *, const DAW_CLIP *, uint64_t, DAW_TONAL_SPEC *),
           void *ctx) {
  size_t missing = 0;
  for (size_t i = 0; i < track->n_clips; i++) {
    DAW_CLIP *clip = track->clips[i];
    clip->render = NULL;
    DAW_TONAL_SPEC spec;

    if (!daw_tonal_spec(clip, &project->tempo, &spec)) {
      continue;
    }

    const uint64_t key = daw_tonal_key(clip, &spec);
    DAW_TONAL_RENDER *tonal_render = daw_tonal_find(project, key);

    if (tonal_render) {
      clip->render = tonal_render->sample;
      tonal_render->used = gen;

      /* (a render want just made is past the scratch: it stays) */
      if (kept && (size_t)(tonal_render - project->renders) < n_kept) {
        kept[tonal_render - project->renders] = 1;
      }
    }

    else {
      missing++;
      int seen = 0;

      for (size_t k = 0; k < *n_asked && !seen; k++) {
        seen = asked[k] == key;
      }

      if (!seen && want) {
        asked[(*n_asked)++] = key;
        want(ctx, clip, key, &spec);
      }
    }

    daw_tonal_spec_fini(&spec);
  }

  for (size_t i = 0; i < track->n_takes; i++) {
    missing += sync_track(project, track->takes[i], gen, kept, n_kept, asked,
                          n_asked, want, ctx);
  }

  return missing;
}

/* the clips of `track` and its takes */
static size_t clips_of(const DAW_TRACK *track) {
  size_t n_clips = track->n_clips;
  for (size_t i = 0; i < track->n_takes; i++) {
    n_clips += clips_of(track->takes[i]);
  }

  return n_clips;
}

size_t daw_tonal_sync(DAW_PROJECT *project, uint32_t gen, uint32_t retired,
                      int freeing,
                      void (*want)(void *ctx, const DAW_CLIP *clip,
                                   uint64_t key, DAW_TONAL_SPEC *spec),
                      void *ctx) {
  size_t clips = 0;
  for (size_t i = 0; i < project->n_tracks; i++) {
    clips += clips_of(project->tracks[i]);
  }

  /* want may add renders (the command line's makes them there and then):
   * those past n_kept are new, kept */
  const size_t n_kept = project->n_renders;
  unsigned char *kept = calloc(n_kept + 1, 1);
  uint64_t *asked = malloc((clips + 1) * sizeof(uint64_t));

  if (!kept || !asked) {
    /* out of memory: nothing freed, nothing asked */
    free(kept);
    free(asked);
    kept = NULL;
    asked = NULL;
    freeing = 0;
    want = NULL;
  }

  size_t n_asked = 0;
  size_t missing = 0;

  for (size_t i = 0; i < project->n_tracks; i++) {
    /* without the scratch: every clip assigned all the same */
    missing += sync_track(project, project->tracks[i], gen, kept, n_kept, asked,
                          &n_asked, want, ctx);
  }

  size_t count = 0;
  for (size_t i = 0; i < project->n_renders; i++) {
    DAW_TONAL_RENDER *tonal_render = &project->renders[i];
    if (freeing && i < n_kept && !kept[i] && tonal_render->used <= retired) {
      render_free(tonal_render);
      continue;
    }

    project->renders[count++] = *tonal_render;
  }

  /* the renders moved up: the clips point to their samples, which stay */
  project->n_renders = count;
  free(kept);
  free(asked);

  return missing;
}

void daw_tonal_clear(DAW_PROJECT *project) {
  for (size_t i = 0; i < project->n_renders; i++) {
    render_free(&project->renders[i]);
  }

  free(project->renders);
  project->renders = NULL;
  project->n_renders = project->cap_renders = 0;
}
