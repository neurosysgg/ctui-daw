/* The .flp's document (flp.c) into a project: the tempo and markers,
 * the tracks (flp_mixer.c), the first arrangement's playlist as clips
 * (fl1; notes/flp.md). */

#include "flp_internal.h"

#include "engine/tempo.h"

#include <math.h>
#include <stdarg.h>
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

static int64_t tick(const FLP_BUILD *build, uint64_t ticks) {
  const uint64_t ppq = (uint64_t)build->doc->ppq;
  const int64_t idx = (int64_t)((ticks * DAW_PPQN + ppq / 2) / ppq);
  return idx < TICK_LIMIT ? idx : TICK_LIMIT;
}

int64_t daw_flp_tick(const FLP_BUILD *build, uint64_t ticks) {
  return tick(build, ticks);
}

void daw_flp_failed(FLP_BUILD *build) { build->doc->failed = 1; }

/* the last part of a Windows (or any) path */
const char *daw_flp_base(const char *path) {
  const char *text = path;
  for (const char *c = path; *c; c++) {
    if (*c == '\\' || *c == '/') {
      text = c + 1;
    }
  }

  return text;
}

/* --- the tempo, the signature, markers --------------------------------- */

static uint32_t meter(FLP_BUILD *build, int num, int den, uint32_t *unit) {
  if (num >= 1 && num <= 64 && den >= 1 && den <= 32 &&
      daw_tempo_meter_ok((uint32_t)num, (uint32_t)den)) {
    *unit = (uint32_t)den;
    return (uint32_t)num;
  }

  daw_flp_report(build->doc, "a time signature of %d/%d: taken as 4/4", num,
                 den);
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
  const CHANGE *a = x;
  const CHANGE *b = y;
  return a->tick < b->tick ? -1 : a->tick > b->tick;
}

static double bpm_ok(FLP_BUILD *build, double bpm) {
  if (bpm < 10 || bpm > 999 || !isfinite(bpm)) {
    daw_flp_report(build->doc, "a tempo of %g BPM: taken as %g", bpm,
                   bpm < 10 ? 10.0 : 999.0);
    return bpm < 10 || !isfinite(bpm) ? 10 : 999;
  }

  return bpm;
}

static void tempo(FLP_BUILD *build) {
  FLP_DOC *doc = build->doc;
  double bpm = doc->tempo > 0 ? doc->tempo
               : doc->tempo_coarse > 0
                   ? doc->tempo_coarse + doc->tempo_fine / 1000.0
                   : 0;

  if (bpm <= 0) {
    daw_flp_report(doc, "no tempo in it: %g BPM (FL's default)", DEFAULT_BPM);
    bpm = DEFAULT_BPM;
  }

  if (bpm < 10 || bpm > 999) {
    daw_flp_report(doc, "a tempo of %g BPM: taken as %g", bpm, DEFAULT_BPM);
    bpm = DEFAULT_BPM;
  }

  uint32_t unit;
  uint32_t beats = meter(build, doc->num, doc->den, &unit);

  if (!daw_tempo_map_set_meter(
          &build->p->tempo, 0,
          daw_tempo_bpm((uint32_t)llround(bpm * 1000), build->p->rate), beats,
          unit)) {
    daw_flp_failed(build);
  }

  for (int i = 0; i < DAW_INFO_FIELDS; i++) {
    if (doc->info[i] &&
        !daw_project_set_info(build->p, (DAW_INFO)i, doc->info[i])) {
      daw_flp_failed(build);
    }
  }

  /* the signature's changes and the tempo's automation, by tick */
  size_t n_auto = 0;
  size_t count = 0;
  FLP_TEMPO *ta = daw_flp_tempo_auto(build, &n_auto);
  CHANGE *ev = malloc((doc->n_markers + n_auto + 1) * sizeof *ev);

  if (!ev) {
    free(ta);
    daw_flp_failed(build);
    return;
  }

  for (size_t i = 0; i < doc->n_markers; i++) {
    const FLP_MARKER *marker = &doc->markers[i];
    const int64_t at = tick(build, marker->pos);

    if (marker->type == 8) {
      CHANGE change = {.tick = at};
      change.beats = meter(build, marker->num, marker->den, &change.unit);
      ev[count++] = change;
    }

    else if (!daw_marker_add(build->p, at, marker->name ? marker->name : "")) {
      daw_flp_failed(build);
    }
  }

  for (size_t i = 0; i < n_auto; i++) {
    ev[count++] = (CHANGE){.tick = ta[i].tick,
                           .bpm = bpm_ok(build, ta[i].bpm),
                           .ramp = ta[i].ramp};
  }

  free(ta);
  if (count > 1) {
    qsort(ev, count, sizeof *ev, change_cmp);
  }

  /* a meter's change inside a ramp is a point of it: the line's tempo
   * there, ramping on (the .dawproject import's way) */
  for (size_t i = 0, last = SIZE_MAX; i < count; i++) {
    if (ev[i].bpm > 0) {
      last = i;
      continue;
    }

    if (last == SIZE_MAX || !ev[last].ramp) {
      continue;
    }

    size_t j = i + 1;
    while (j < count && ev[j].bpm <= 0) {
      j++;
    }

    if (j < count && ev[j].tick > ev[last].tick) {
      const double x = (double)(ev[i].tick - ev[last].tick) /
                       (double)(ev[j].tick - ev[last].tick);
      ev[i].bpm = ev[last].bpm + (ev[j].bpm - ev[last].bpm) * x;
      ev[i].ramp = 1;
    }
  }

  int ramping = 0;
  for (size_t i = 0; i < count && !doc->failed; i++) {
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

    const DAW_TEMPO tempo =
        daw_tempo_bpm((uint32_t)llround(bpm * 1000), build->p->rate);
    if (!daw_tempo_map_set_meter(&build->p->tempo, ev[i].tick, tempo, beats,
                                 unit) ||
        (ev[i].bpm > 0 &&
         !daw_tempo_map_set_ramp(&build->p->tempo, ev[i].tick, ev[i].ramp))) {
      daw_flp_failed(build);
    }
  }

  free(ev);
}

/* --- the playlist ------------------------------------------------------------
 */

static void grow_end(FLP_BUILD *build, int64_t end) {
  if (!build->muting && end > build->end) {
    build->end = end;
  }
}

/* `note` of an item at pos (its window from so) into channel `idx`'s clip */
static void place(FLP_BUILD *build, size_t idx, const FLP_ITEM *item,
                  uint32_t so, const FLP_NOTE *note) {
  DAW_TRACK *track = build->noted[idx] ? build->noted[idx] : build->track[idx];
  if (!track || track->kind != DAW_TRACK_MIDI) {
    return;
  }

  DAW_CLIP *clip = build->open[idx];
  if (!clip) {
    clip = daw_clip_add(track, tick(build, item->pos), tick(build, item->len));
    if (!clip) {
      daw_flp_failed(build);
      return;
    }

    clip->muted = (item->flags & FLP_ITEM_MUTED) != 0;
    build->open[idx] = clip;
    build->touched[build->n_touched++] = idx;
  }

  const uint32_t len = note->len ? note->len : (uint32_t)build->doc->ppq / 4;
  const int64_t start = tick(build, note->pos - so);

  if (start >= clip->length) {
    return; /* inside the item, at its end once in our ticks */
  }

  int64_t length = tick(build, len);
  length = length > 0 ? length : 1;
  const uint8_t key = (uint8_t)(note->key < 128 ? note->key : 127);
  const float velocity =
      (note->vel ? (note->vel < 128 ? note->vel : 128) : 1) / 128.0f;

  if (!daw_clip_note(clip, start, length, key, velocity)) {
    daw_flp_failed(build);
  }
}

static void pattern_item(FLP_BUILD *build, const FLP_ITEM *item) {
  FLP_DOC *doc = build->doc;
  const int num = item->item - FLP_PATTERN_BASE;
  const FLP_PATTERN *pattern = NULL;

  for (size_t i = 0; i < doc->n_pat && !pattern; i++) {
    pattern = doc->pat[i].num == num ? &doc->pat[i] : NULL;
  }

  if (!pattern || tick(build, item->len) <= 0) {
    return;
  }

  const uint32_t start = item->start == 0xffffffffu ? 0 : item->start;
  for (size_t i = 0; i < pattern->n_notes && !doc->failed; i++) {
    const FLP_NOTE *note = &pattern->notes[i];
    if (note->pos < start || note->pos - start >= item->len) {
      continue;
    }

    /* what's left out counted once: a muted item's copies not again */
    const size_t once = !build->muting;
    if (note->flags & FLP_NOTE_SLIDE) {
      build->slides += once;
      continue;
    }

    build->fine += once && note->fine != 120;
    build->pan += once && note->pan != 64;
    build->mods += once && (note->mod_x != 128 || note->mod_y != 128);
    const FLP_CHANNEL *channel = daw_flp_channel(doc, note->chan);

    if (!channel) {
      build->orphans += once;
      continue;
    }

    if (channel->type != FLP_LAYER) {
      place(build, (size_t)(channel - doc->ch), item, start, note);
      continue;
    }

    for (size_t count = 0; count < channel->n_layer; count++) {
      const FLP_CHANNEL *child = daw_flp_channel(doc, channel->layer[count]);
      if (child && child->type != FLP_LAYER) {
        place(build, (size_t)(child - doc->ch), item, start, note);
      }
    }
  }

  for (size_t i = 0; i < build->n_touched; i++) {
    build->open[build->touched[i]] = NULL;
  }

  build->n_touched = 0;
  grow_end(build, tick(build, (uint64_t)item->pos + item->len));
}

/* ms as frames, 0 if not a length */
static int64_t ms_frames(const FLP_BUILD *build, float ms) {
  return isfinite(ms) && ms > 0 && ms < 1e9f
             ? (int64_t)llround(ms / 1000.0 * build->p->rate)
             : 0;
}

/* a stretched clip's audio as a warped clip's tempo (d7, Re-Pitch): the
 * whole sample spans time / 192 beats, times 2^(mult / 10000) -- its
 * BPM, thousandths; 0 when it can't be told (an older file, no length,
 * out of range) */
static uint32_t stretch_bpm(const FLP_BUILD *build, const FLP_CHANNEL *channel,
                            const DAW_SAMPLE *sample) {
  if (!sample || !sample->total || !channel->time_float ||
      !isfinite(channel->time) || channel->time <= 0) {
    return 0;
  }

  const double beats = channel->time / 192.0 * pow(2, channel->mult / 10000.0);
  const double secs = (double)sample->total / build->p->rate;
  const double bpm = beats * 60 / secs;

  return bpm >= 20 && bpm <= 999 ? (uint32_t)llround(bpm * 1000) : 0;
}

static void audio_item(FLP_BUILD *build, size_t idx, const FLP_ITEM *item) {
  const FLP_CHANNEL *channel = &build->doc->ch[idx];
  DAW_TRACK *track = build->track[idx];

  if (!track || tick(build, item->len) <= 0) {
    return;
  }

  if (!build->tried[idx]) {
    build->tried[idx] = 1;
    char err[512] = "";

    if (!channel->sample || !channel->sample[0]) {
      daw_flp_report(build->doc, "%s: an audio clip with no sample",
                     track->name);
    }

    else if (build->files && build->files->clip) {
      build->sample[idx] = build->files->clip(build->files->user, build->p,
                                              channel->sample, err, sizeof err);
      if (!build->sample[idx]) {
        daw_flp_report(build->doc, "a sample missing: %s (%s)",
                       daw_flp_base(channel->sample), err);
      }
    }

    if (channel->stretched &&
        !stretch_bpm(build, channel, build->sample[idx])) {
      daw_flp_report(build->doc,
                     "%s: a stretched audio clip: plays at its own "
                     "speed",
                     track->name);
    }

    else if (channel->stretched && channel->mode != 0) {
      daw_flp_report(build->doc,
                     "audio clips stretched in FL's mode %d (pitch kept, "
                     "it may be): played re-pitched, their speed right",
                     (int)channel->mode);
    }

    if (channel->pitch) {
      daw_flp_report(build->doc,
                     "%s: an audio clip's pitch (%+d cents): left out",
                     track->name, (int)channel->pitch);
    }

    if (channel->fx_flags & FLP_FX_REVERSE) {
      daw_flp_report(build->doc, "%s: a reversed audio clip: plays forwards",
                     track->name);
    }
  }

  const DAW_SAMPLE *sample = build->sample[idx];
  if (!sample) {
    return;
  }

  /* its start in the sample: f32 milliseconds (-1, all ones: none) */
  float ms;
  memcpy(&ms, &item->start, sizeof ms);

  int64_t offset = item->start == 0xffffffffu ? 0 : ms_frames(build, ms);
  if (sample->total && offset > (int64_t)sample->total) {
    offset = (int64_t)sample->total;
  }

  DAW_CLIP *clip =
      daw_clip_add_audio(track, tick(build, item->pos), tick(build, item->len),
                         sample, offset, build->p->rate);
  if (!clip) {
    daw_flp_failed(build);
    return;
  }

  clip->muted = (item->flags & FLP_ITEM_MUTED) != 0;
  const uint32_t bpm =
      channel->stretched ? stretch_bpm(build, channel, sample) : 0;

  if (bpm) {
    clip->warp = 1;
    clip->bpm_milli = bpm;
  }

  if (item->more) {
    const int64_t in = ms_frames(build, item->fade_in);
    const int64_t out = ms_frames(build, item->fade_out);

    clip->fade_in = in > clip->fade_in ? in : clip->fade_in;
    clip->fade_out = out > clip->fade_out ? out : clip->fade_out;

    if (isfinite(item->volume) && item->volume > 0 && item->volume != 1) {
      clip->gain = (float)(20 * log10(item->volume));
    }
  }

  grow_end(build, tick(build, (uint64_t)item->pos + item->len));
}

static void playlist(FLP_BUILD *build) {
  FLP_DOC *doc = build->doc;
  for (size_t i = 0; i < doc->n_items && !doc->failed; i++) {
    const FLP_ITEM *item = &doc->items[i];
    /* a muted one kept as a muted clip (decided, session 91),
     * the song's length left to what plays */
    build->muting = (item->flags & FLP_ITEM_MUTED) != 0;
    build->muted += (size_t)build->muting;

    if (item->item >= FLP_PATTERN_BASE) {
      pattern_item(build, item);
      continue;
    }

    const FLP_CHANNEL *channel = daw_flp_channel(doc, item->item);
    if (!channel) {
      build->orphans++;
    }

    else if (channel->type == FLP_AUTOMATION) {
      continue; /* its lanes: flp_auto.c */
    }

    else if (channel->type == FLP_AUDIO) {
      audio_item(build, (size_t)(channel - doc->ch), item);
    }

    else {
      daw_flp_report(doc, "a playlist clip of a channel of kind %d: left out",
                     channel->type);
    }
  }
}

static int clip_cmp(const void *x, const void *y) {
  const DAW_CLIP *a = *(DAW_CLIP *const *)x;
  const DAW_CLIP *b = *(DAW_CLIP *const *)y;
  return a->start < b->start ? -1 : a->start > b->start;
}

static void overlaps(FLP_BUILD *build) {
  for (size_t i = 0; i < build->p->n_tracks; i++) {
    DAW_TRACK *track = build->p->tracks[i];
    if (track->n_clips > 1) {
      qsort(track->clips, track->n_clips, sizeof *track->clips, clip_cmp);
    }

    for (size_t k = 1; k < track->n_clips; k++) {
      const DAW_CLIP *clip = track->clips[k - 1];
      if (clip->start + clip->length > track->clips[k]->start) {
        daw_flp_report(build->doc,
                       "%s: overlapping clips (from several playlist "
                       "rows): kept as they are",
                       track->name);
        break;
      }
    }
  }
}

/* what was counted, as lines */
static void counted(FLP_BUILD *build) {
  FLP_DOC *doc = build->doc;
  if (doc->major && doc->major < 12) {
    daw_flp_report(doc,
                   "FL %d: an older project than this reader knows, read "
                   "as far as it goes",
                   doc->major);
  }

  if (build->muted) {
    daw_flp_report(doc, "%zu muted playlist clip%s: kept, muted", build->muted,
                   build->muted == 1 ? "" : "s");
  }

  if (doc->n_arrangements > 1) {
    daw_flp_report(doc,
                   "%d other arrangement%s (%zu clips): only the first "
                   "imported",
                   doc->n_arrangements - 1, doc->n_arrangements == 2 ? "" : "s",
                   doc->other_items);
  }

  if (build->slides) {
    daw_flp_report(doc, "%zu slide notes: left out", build->slides);
  }

  if (build->orphans) {
    daw_flp_report(doc,
                   "%zu notes or clips of a channel not in the rack: left "
                   "out",
                   build->orphans);
  }

  if (build->fine) {
    daw_flp_report(doc, "%zu notes' fine pitch: left out", build->fine);
  }

  if (build->pan) {
    daw_flp_report(doc, "%zu notes' pan: left out", build->pan);
  }

  if (build->mods) {
    daw_flp_report(doc, "%zu notes' mod X / Y: left out", build->mods);
  }
}

/* --- the map (tools/flp_verify.py's) ------------------------------------ */

typedef struct {
  char *s;
  size_t n, cap;
  int failed;
} MAPBUF;

static void mput(MAPBUF *text, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
static void mput(MAPBUF *text, const char *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  const int written = vsnprintf(NULL, 0, fmt, args);

  va_end(args);
  if (text->failed || written < 0) {
    text->failed = 1;
    return;
  }

  if (text->n + (size_t)written + 1 > text->cap) {
    const size_t cap = (text->n + (size_t)written + 1) * 2;
    char *buf = realloc(text->s, cap);

    if (!buf) {
      text->failed = 1;
      return;
    }

    text->s = buf;
    text->cap = cap;
  }

  va_start(args, fmt);
  vsnprintf(text->s + text->n, text->cap - text->n, fmt, args);
  va_end(args);
  text->n += (size_t)written;
}

/* `device`'s path below `chain` (indexes, depth of them), 1 if it's there */
static int path_of(const DAW_CHAIN *chain, const DAW_DEVICE *device, int *path,
                   int depth, int *len) {
  for (size_t i = 0; i < chain->n_devices && depth < 30; i++) {
    path[depth] = (int)i;
    if (chain->devices[i] == device) {
      *len = depth + 1;
      return 1;
    }

    for (size_t k = 0; k < chain->devices[i]->n_chains && depth + 2 < 30; k++) {
      path[depth + 1] = (int)k;
      if (path_of(chain->devices[i]->chains[k], device, path, depth + 2, len)) {
        return 1;
      }
    }
  }

  return 0;
}

static void map_track(MAPBUF *text, const DAW_PROJECT *project,
                      const DAW_TRACK *track) {
  if (!track) {
    mput(text, "null");
  }

  else {
    mput(text, "%d", daw_track_index(project, track));
  }
}

static char *map_text(const FLP_BUILD *build) {
  const FLP_DOC *doc = build->doc;
  MAPBUF text = {0};

  mput(&text, "{\"inserts\": [");
  for (size_t i = 0; build->placed && i < (size_t)doc->n_ins; i++) {
    const FLP_PLACED *placed = &build->placed[i];
    mput(&text, "%s\n  {\"insert\": %zu, \"track\": ", i ? "," : "", i);

    if (i == 0) {
      mput(&text, "-1");
    }

    else {
      map_track(&text, build->p, placed->track);
    }

    mput(&text, ", \"ret\": %d, \"flat\": %d, \"slots\": {", placed->ret,
         placed->flat);
    const DAW_CHAIN *chain = i == 0          ? &build->p->master
                             : placed->track ? &placed->track->chain
                                             : NULL;
    int first = 1;

    for (int k = 0; chain && k < FLP_SLOTS; k++) {
      int path[30];
      int len = 0;

      if (!placed->slot[k] || !path_of(chain, placed->slot[k], path, 0, &len)) {
        continue;
      }

      mput(&text, "%s\"%d\": [", first ? "" : ", ", k);
      for (int j = 0; j < len; j++) {
        mput(&text, "%s%d", j ? ", " : "", path[j]);
      }

      mput(&text, "]");
      first = 0;
    }

    mput(&text, "}}");
  }

  mput(&text, "],\n \"channels\": [");
  for (size_t i = 0; i < doc->n_ch; i++) {
    mput(&text, "%s\n  {\"channel\": %d, \"track\": ", i ? "," : "",
         doc->ch[i].num);
    map_track(&text, build->p, build->track[i]);
    mput(&text, "}");
  }

  mput(&text, "]}\n");
  if (text.failed) {
    free(text.s);
    return NULL;
  }

  return text.s;
}

DAW_PROJECT *daw_flp_build(FLP_DOC *doc, uint32_t rate,
                           const DAW_FLP_FILES *files) {
  FLP_BUILD build = {
      .doc = doc, .files = files, .kick_ins = -1, .kick_ch = -1, .cur_ins = -1};
  build.p = daw_project_new(rate);
  const size_t n_ch = doc->n_ch ? doc->n_ch : 1;

  build.track = calloc(n_ch, sizeof *build.track);
  build.open = calloc(n_ch, sizeof *build.open);
  build.touched = calloc(n_ch, sizeof *build.touched);
  build.sample = calloc(n_ch, sizeof *build.sample);
  build.tried = calloc(n_ch, 1);
  build.inst = calloc(n_ch, sizeof *build.inst);
  build.noted = calloc(n_ch, sizeof *build.noted);

  if (!build.p || !build.track || !build.open || !build.touched ||
      !build.sample || !build.tried || !build.inst || !build.noted) {
    daw_flp_failed(&build);
  }

  else {
    tempo(&build);
    daw_flp_tracks(&build);
    daw_flp_ears(&build);
    playlist(&build);
    daw_flp_automation(&build);
    daw_flp_live_gains(&build);
    overlaps(&build);
    counted(&build);

    if (build.end > build.p->length) {
      build.p->length = build.end;
    }

    if (files && files->map && !doc->failed) {
      *files->map = map_text(&build);
    }
  }

  free(build.track);
  free(build.open);
  free(build.touched);
  free(build.sample);
  free(build.tried);
  free(build.inst);
  free(build.noted);
  free(build.in_kick);
  free(build.ducks);
  free(build.placed);
  free(build.natives);
  free(build.ears);

  if (doc->failed) {
    daw_project_free(build.p);
    return NULL;
  }

  return build.p;
}
