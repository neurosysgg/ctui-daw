/* The .flp's document (flp.c) into a project: the tempo and markers,
 * the tracks (flp_mixer.c), the first arrangement's playlist as clips
 * (fl1; ctui-wm's notes/flp.md). */

#include "flp_internal.h"

#include "engine/tempo.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* FL's tempo when a file says none */
#define DEFAULT_BPM 140.0
/* times past this many ticks are clamped (~1e9 beats; the .dawproject
 * import's limit) */
#define TICK_LIMIT ((int64_t)1 << 40)

static int64_t tick(const FLP_BUILD *b, uint64_t t) {
  const uint64_t ppq = (uint64_t)b->doc->ppq;
  const int64_t k = (int64_t)((t * DAW_PPQN + ppq / 2) / ppq);
  return k < TICK_LIMIT ? k : TICK_LIMIT;
}

int64_t daw_flp_tick(const FLP_BUILD *b, uint64_t t) { return tick(b, t); }

void daw_flp_failed(FLP_BUILD *b) { b->doc->failed = 1; }

/* the last part of a Windows (or any) path */
const char *daw_flp_base(const char *path) {
  const char *s = path;
  for (const char *c = path; *c; c++) {
    if (*c == '\\' || *c == '/') {
      s = c + 1;
    }
  }
  return s;
}

/* --- the tempo, the signature, markers --------------------------------- */

static uint32_t meter(FLP_BUILD *b, int num, int den, uint32_t *unit) {
  if (num >= 1 && num <= 64 && den >= 1 && den <= 32 &&
      daw_tempo_meter_ok((uint32_t)num, (uint32_t)den)) {
    *unit = (uint32_t)den;
    return (uint32_t)num;
  }
  daw_flp_report(b->doc, "a time signature of %d/%d: taken as 4/4", num, den);
  *unit = 4;
  return 4;
}

/* a change of the tempo map: a tempo (bpm > 0, ramping on or not), a
 * meter (beats > 0), or both */
typedef struct {
  int64_t tick;
  double bpm;
  int ramp;
  uint32_t beats, unit;
} CHANGE;

static int change_cmp(const void *x, const void *y) {
  const CHANGE *a = x, *b = y;
  return a->tick < b->tick ? -1 : a->tick > b->tick;
}

static double bpm_ok(FLP_BUILD *b, double bpm) {
  if (bpm < 10 || bpm > 999 || !isfinite(bpm)) {
    daw_flp_report(b->doc, "a tempo of %g BPM: taken as %g", bpm,
                   bpm < 10 ? 10.0 : 999.0);
    return bpm < 10 || !isfinite(bpm) ? 10 : 999;
  }
  return bpm;
}

static void tempo(FLP_BUILD *b) {
  FLP_DOC *d = b->doc;
  double bpm = d->tempo > 0          ? d->tempo
               : d->tempo_coarse > 0 ? d->tempo_coarse + d->tempo_fine / 1000.0
                                     : 0;
  if (bpm <= 0) {
    daw_flp_report(d, "no tempo in it: %g BPM (FL's default)", DEFAULT_BPM);
    bpm = DEFAULT_BPM;
  }
  if (bpm < 10 || bpm > 999) {
    daw_flp_report(d, "a tempo of %g BPM: taken as %g", bpm, DEFAULT_BPM);
    bpm = DEFAULT_BPM;
  }
  uint32_t unit, beats = meter(b, d->num, d->den, &unit);
  if (!daw_tempo_map_set_meter(
          &b->p->tempo, 0,
          daw_tempo_bpm((uint32_t)llround(bpm * 1000), b->p->rate), beats,
          unit)) {
    daw_flp_failed(b);
  }
  /* the signature's changes and the tempo's automation, by tick */
  size_t n_auto = 0, n = 0;
  FLP_TEMPO *ta = daw_flp_tempo_auto(b, &n_auto);
  CHANGE *ev = malloc((d->n_markers + n_auto + 1) * sizeof *ev);
  if (!ev) {
    free(ta);
    daw_flp_failed(b);
    return;
  }
  for (size_t i = 0; i < d->n_markers; i++) {
    const FLP_MARKER *m = &d->markers[i];
    const int64_t at = tick(b, m->pos);
    if (m->type == 8) {
      CHANGE c = {.tick = at};
      c.beats = meter(b, m->num, m->den, &c.unit);
      ev[n++] = c;
    } else if (!daw_marker_add(b->p, at, m->name ? m->name : "")) {
      daw_flp_failed(b);
    }
  }
  for (size_t i = 0; i < n_auto; i++) {
    ev[n++] = (CHANGE){
        .tick = ta[i].tick, .bpm = bpm_ok(b, ta[i].bpm), .ramp = ta[i].ramp};
  }
  free(ta);
  if (n > 1) {
    qsort(ev, n, sizeof *ev, change_cmp);
  }
  /* a meter's change inside a ramp is a point of it: the line's tempo
   * there, ramping on (the .dawproject import's way) */
  for (size_t i = 0, last = SIZE_MAX; i < n; i++) {
    if (ev[i].bpm > 0) {
      last = i;
      continue;
    }
    if (last == SIZE_MAX || !ev[last].ramp) {
      continue;
    }
    size_t j = i + 1;
    while (j < n && ev[j].bpm <= 0) {
      j++;
    }
    if (j < n && ev[j].tick > ev[last].tick) {
      const double x = (double)(ev[i].tick - ev[last].tick) /
                       (double)(ev[j].tick - ev[last].tick);
      ev[i].bpm = ev[last].bpm + (ev[j].bpm - ev[last].bpm) * x;
      ev[i].ramp = 1;
    }
  }
  int ramping = 0;
  for (size_t i = 0; i < n && !d->failed; i++) {
    /* a tempo that changes nothing (a clip holding the song's own) no
     * point */
    if (ev[i].bpm > 0 && !ev[i].beats && !ev[i].ramp && !ramping &&
        fabs(ev[i].bpm - bpm) < 1e-9) {
      continue;
    }
    if (ev[i].bpm > 0) {
      bpm = ev[i].bpm;
      ramping = ev[i].ramp;
    }
    if (ev[i].beats) {
      beats = ev[i].beats;
      unit = ev[i].unit;
    }
    const DAW_TEMPO t =
        daw_tempo_bpm((uint32_t)llround(bpm * 1000), b->p->rate);
    if (!daw_tempo_map_set_meter(&b->p->tempo, ev[i].tick, t, beats, unit) ||
        (ev[i].bpm > 0 &&
         !daw_tempo_map_set_ramp(&b->p->tempo, ev[i].tick, ev[i].ramp))) {
      daw_flp_failed(b);
    }
  }
  free(ev);
}

/* --- the playlist ------------------------------------------------------------
 */

static void grow_end(FLP_BUILD *b, int64_t end) {
  if (end > b->end) {
    b->end = end;
  }
}

/* note n of an item at pos (its window from so) into channel k's clip */
static void place(FLP_BUILD *b, size_t k, const FLP_ITEM *it, uint32_t so,
                  const FLP_NOTE *n) {
  DAW_TRACK *t = b->track[k];
  if (!t || t->kind != DAW_TRACK_MIDI) {
    return;
  }
  DAW_CLIP *clip = b->open[k];
  if (!clip) {
    clip = daw_clip_add(t, tick(b, it->pos), tick(b, it->len));
    if (!clip) {
      daw_flp_failed(b);
      return;
    }
    b->open[k] = clip;
    b->touched[b->n_touched++] = k;
  }
  const uint32_t len = n->len ? n->len : (uint32_t)b->doc->ppq / 4;
  const int64_t start = tick(b, n->pos - so);
  if (start >= clip->length) {
    return; /* inside the item, at its end once in our ticks */
  }
  int64_t length = tick(b, len);
  length = length > 0 ? length : 1;
  const uint8_t key = (uint8_t)(n->key < 128 ? n->key : 127);
  const float vel = (n->vel ? (n->vel < 128 ? n->vel : 128) : 1) / 128.0f;
  if (!daw_clip_note(clip, start, length, key, vel)) {
    daw_flp_failed(b);
  }
}

static void pattern_item(FLP_BUILD *b, const FLP_ITEM *it) {
  FLP_DOC *d = b->doc;
  const int num = it->item - FLP_PATTERN_BASE;
  const FLP_PATTERN *pat = NULL;
  for (size_t i = 0; i < d->n_pat && !pat; i++) {
    pat = d->pat[i].num == num ? &d->pat[i] : NULL;
  }
  if (!pat || tick(b, it->len) <= 0) {
    return;
  }
  const uint32_t so = it->start == 0xffffffffu ? 0 : it->start;
  for (size_t i = 0; i < pat->n_notes && !d->failed; i++) {
    const FLP_NOTE *n = &pat->notes[i];
    if (n->pos < so || n->pos - so >= it->len) {
      continue;
    }
    if (n->flags & FLP_NOTE_SLIDE) {
      b->slides++;
      continue;
    }
    b->fine += n->fine != 120;
    b->pan += n->pan != 64;
    b->mods += n->mod_x != 128 || n->mod_y != 128;
    const FLP_CHANNEL *c = daw_flp_channel(d, n->chan);
    if (!c) {
      b->orphans++;
      continue;
    }
    if (c->type != FLP_LAYER) {
      place(b, (size_t)(c - d->ch), it, so, n);
      continue;
    }
    for (size_t l = 0; l < c->n_layer; l++) {
      const FLP_CHANNEL *child = daw_flp_channel(d, c->layer[l]);
      if (child && child->type != FLP_LAYER) {
        place(b, (size_t)(child - d->ch), it, so, n);
      }
    }
  }
  for (size_t i = 0; i < b->n_touched; i++) {
    b->open[b->touched[i]] = NULL;
  }
  b->n_touched = 0;
  grow_end(b, tick(b, (uint64_t)it->pos + it->len));
}

/* ms as frames, 0 if not a length */
static int64_t ms_frames(const FLP_BUILD *b, float ms) {
  return isfinite(ms) && ms > 0 && ms < 1e9f
             ? (int64_t)llround(ms / 1000.0 * b->p->rate)
             : 0;
}

/* a stretched clip's audio as a warped clip's tempo (d7, Re-Pitch): the
 * whole sample spans time / 192 beats, times 2^(mult / 10000) -- its
 * BPM, thousandths; 0 when it can't be told (an older file, no length,
 * out of range) */
static uint32_t stretch_bpm(const FLP_BUILD *b, const FLP_CHANNEL *c,
                            const DAW_SAMPLE *s) {
  if (!s || !s->total || !c->time_float || !isfinite(c->time) || c->time <= 0) {
    return 0;
  }
  const double beats = c->time / 192.0 * pow(2, c->mult / 10000.0);
  const double secs = (double)s->total / b->p->rate;
  const double bpm = beats * 60 / secs;
  return bpm >= 20 && bpm <= 999 ? (uint32_t)llround(bpm * 1000) : 0;
}

static void audio_item(FLP_BUILD *b, size_t k, const FLP_ITEM *it) {
  const FLP_CHANNEL *c = &b->doc->ch[k];
  DAW_TRACK *t = b->track[k];
  if (!t || tick(b, it->len) <= 0) {
    return;
  }
  if (!b->tried[k]) {
    b->tried[k] = 1;
    char err[512] = "";
    if (!c->sample || !c->sample[0]) {
      daw_flp_report(b->doc, "%s: an audio clip with no sample", t->name);
    } else if (b->files && b->files->clip) {
      b->sample[k] =
          b->files->clip(b->files->user, b->p, c->sample, err, sizeof err);
      if (!b->sample[k]) {
        daw_flp_report(b->doc, "a sample missing: %s (%s)",
                       daw_flp_base(c->sample), err);
      }
    }
    if (c->stretched && !stretch_bpm(b, c, b->sample[k])) {
      daw_flp_report(b->doc,
                     "%s: a stretched audio clip: plays at its own "
                     "speed",
                     t->name);
    } else if (c->stretched && c->mode != 0) {
      daw_flp_report(b->doc,
                     "audio clips stretched in FL's mode %d (pitch kept, "
                     "it may be): played re-pitched, their speed right",
                     (int)c->mode);
    }
    if (c->pitch) {
      daw_flp_report(b->doc, "%s: an audio clip's pitch (%+d cents): left out",
                     t->name, (int)c->pitch);
    }
    if (c->fx_flags & FLP_FX_REVERSE) {
      daw_flp_report(b->doc, "%s: a reversed audio clip: plays forwards",
                     t->name);
    }
  }
  const DAW_SAMPLE *s = b->sample[k];
  if (!s) {
    return;
  }
  /* its start in the sample: f32 milliseconds (-1, all ones: none) */
  float ms;
  memcpy(&ms, &it->start, sizeof ms);
  int64_t offset = it->start == 0xffffffffu ? 0 : ms_frames(b, ms);
  if (s->total && offset > (int64_t)s->total) {
    offset = (int64_t)s->total;
  }
  DAW_CLIP *clip = daw_clip_add_audio(t, tick(b, it->pos), tick(b, it->len), s,
                                      offset, b->p->rate);
  if (!clip) {
    daw_flp_failed(b);
    return;
  }
  const uint32_t bpm = c->stretched ? stretch_bpm(b, c, s) : 0;
  if (bpm) {
    clip->warp = 1;
    clip->bpm_milli = bpm;
  }
  if (it->more) {
    const int64_t in = ms_frames(b, it->fade_in),
                  out = ms_frames(b, it->fade_out);
    clip->fade_in = in > clip->fade_in ? in : clip->fade_in;
    clip->fade_out = out > clip->fade_out ? out : clip->fade_out;
    if (isfinite(it->volume) && it->volume > 0 && it->volume != 1) {
      clip->gain = (float)(20 * log10(it->volume));
    }
  }
  grow_end(b, tick(b, (uint64_t)it->pos + it->len));
}

static void playlist(FLP_BUILD *b) {
  FLP_DOC *d = b->doc;
  for (size_t i = 0; i < d->n_items && !d->failed; i++) {
    const FLP_ITEM *it = &d->items[i];
    if (it->flags & FLP_ITEM_MUTED) {
      b->muted++;
      continue;
    }
    if (it->item >= FLP_PATTERN_BASE) {
      pattern_item(b, it);
      continue;
    }
    const FLP_CHANNEL *c = daw_flp_channel(d, it->item);
    if (!c) {
      b->orphans++;
    } else if (c->type == FLP_AUTOMATION) {
      continue; /* its lanes: flp_auto.c */
    } else if (c->type == FLP_AUDIO) {
      audio_item(b, (size_t)(c - d->ch), it);
    } else {
      daw_flp_report(d, "a playlist clip of a channel of kind %d: left out",
                     c->type);
    }
  }
}

static int clip_cmp(const void *x, const void *y) {
  const DAW_CLIP *a = *(DAW_CLIP *const *)x, *b = *(DAW_CLIP *const *)y;
  return a->start < b->start ? -1 : a->start > b->start;
}

static void overlaps(FLP_BUILD *b) {
  for (size_t i = 0; i < b->p->n_tracks; i++) {
    DAW_TRACK *t = b->p->tracks[i];
    if (t->n_clips > 1) {
      qsort(t->clips, t->n_clips, sizeof *t->clips, clip_cmp);
    }
    for (size_t k = 1; k < t->n_clips; k++) {
      const DAW_CLIP *a = t->clips[k - 1];
      if (a->start + a->length > t->clips[k]->start) {
        daw_flp_report(b->doc,
                       "%s: overlapping clips (from several playlist "
                       "rows): kept as they are",
                       t->name);
        break;
      }
    }
  }
}

/* what was counted, as lines */
static void counted(FLP_BUILD *b) {
  FLP_DOC *d = b->doc;
  if (d->major && d->major < 12) {
    daw_flp_report(d,
                   "FL %d: an older project than this reader knows, read "
                   "as far as it goes",
                   d->major);
  }
  if (b->muted) {
    daw_flp_report(d, "%zu muted playlist clip%s: left out", b->muted,
                   b->muted == 1 ? "" : "s");
  }
  if (d->n_arrangements > 1) {
    daw_flp_report(d,
                   "%d other arrangement%s (%zu clips): only the first "
                   "imported",
                   d->n_arrangements - 1, d->n_arrangements == 2 ? "" : "s",
                   d->other_items);
  }
  if (b->slides) {
    daw_flp_report(d, "%zu slide notes: left out", b->slides);
  }
  if (b->orphans) {
    daw_flp_report(d,
                   "%zu notes or clips of a channel not in the rack: left "
                   "out",
                   b->orphans);
  }
  if (b->fine) {
    daw_flp_report(d, "%zu notes' fine pitch: left out", b->fine);
  }
  if (b->pan) {
    daw_flp_report(d, "%zu notes' pan: left out", b->pan);
  }
  if (b->mods) {
    daw_flp_report(d, "%zu notes' mod X / Y: left out", b->mods);
  }
}

DAW_PROJECT *daw_flp_build(FLP_DOC *doc, uint32_t rate,
                           const DAW_FLP_FILES *files) {
  FLP_BUILD b = {.doc = doc, .files = files};
  b.p = daw_project_new(rate);
  const size_t n = doc->n_ch ? doc->n_ch : 1;
  b.track = calloc(n, sizeof *b.track);
  b.open = calloc(n, sizeof *b.open);
  b.touched = calloc(n, sizeof *b.touched);
  b.sample = calloc(n, sizeof *b.sample);
  b.tried = calloc(n, 1);
  b.inst = calloc(n, sizeof *b.inst);
  if (!b.p || !b.track || !b.open || !b.touched || !b.sample || !b.tried ||
      !b.inst) {
    daw_flp_failed(&b);
  } else {
    tempo(&b);
    daw_flp_tracks(&b);
    daw_flp_ears(&b);
    playlist(&b);
    daw_flp_automation(&b);
    overlaps(&b);
    counted(&b);
    if (b.end > b.p->length) {
      b.p->length = b.end;
    }
  }
  free(b.track);
  free(b.open);
  free(b.touched);
  free(b.sample);
  free(b.tried);
  free(b.inst);
  free(b.placed);
  free(b.natives);
  free(b.ears);
  if (doc->failed) {
    daw_project_free(b.p);
    return NULL;
  }
  return b.p;
}
