/* The .flp's document (flp.c) into a project: the tempo and markers, a
 * track per channel and its instrument, the first arrangement's playlist
 * as clips (fl1; ctui-wm's notes/flp.md). */

#include "flp_internal.h"

#include "engine/tempo.h"
#include "folder.h"
#include "io/vstpreset.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* FL's tempo when a file says none */
#define DEFAULT_BPM 140.0
/* times past this many ticks are clamped (~1e9 beats; the .dawproject
 * import's limit) */
#define TICK_LIMIT ((int64_t)1 << 40)

typedef struct {
  FLP_DOC *doc;
  DAW_PROJECT *p;
  const DAW_FLP_FILES *files;
  DAW_TRACK **track; /* by the channel's index in doc->ch, NULL none */
  DAW_CLIP **open;   /* the item being placed: its clip per channel */
  size_t *touched;   /* the channels open has a clip for */
  size_t n_touched;
  DAW_SAMPLE **sample; /* an audio clip channel's, read once */
  char *tried;
  int64_t end;
  /* counted, a report line each */
  size_t muted, slides, orphans, fine, pan, mods, autos;
} BUILD;

static int64_t tick(const BUILD *b, uint64_t t) {
  const uint64_t ppq = (uint64_t)b->doc->ppq;
  const int64_t k = (int64_t)((t * DAW_PPQN + ppq / 2) / ppq);
  return k < TICK_LIMIT ? k : TICK_LIMIT;
}

static void failed(BUILD *b) { b->doc->failed = 1; }

/* the last part of a Windows (or any) path */
static const char *base_of(const char *path) {
  const char *s = path;
  for (const char *c = path; *c; c++) {
    if (*c == '\\' || *c == '/') {
      s = c + 1;
    }
  }
  return s;
}

/* a channel's name: its own, else its plugin's or sample's */
static void channel_name(const FLP_CHANNEL *c, char *out, size_t cap) {
  if (c->name && c->name[0]) {
    snprintf(out, cap, "%s", c->name);
  } else if (c->sample && c->sample[0]) {
    snprintf(out, cap, "%s", base_of(c->sample));
  } else if (c->plugin && c->plugin[0]) {
    snprintf(out, cap, "%s", c->plugin);
  } else {
    snprintf(out, cap, "Channel %d", c->num + 1);
  }
}

/* --- the tempo, the signature, markers --------------------------------- */

static uint32_t meter(BUILD *b, int num, int den, uint32_t *unit) {
  if (num >= 1 && num <= 64 && den >= 1 && den <= 32 &&
      daw_tempo_meter_ok((uint32_t)num, (uint32_t)den)) {
    *unit = (uint32_t)den;
    return (uint32_t)num;
  }
  daw_flp_report(b->doc, "a time signature of %d/%d: taken as 4/4", num, den);
  *unit = 4;
  return 4;
}

static void tempo(BUILD *b) {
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
  const DAW_TEMPO t = daw_tempo_bpm((uint32_t)llround(bpm * 1000), b->p->rate);
  uint32_t unit, beats = meter(b, d->num, d->den, &unit);
  if (!daw_tempo_map_set_meter(&b->p->tempo, 0, t, beats, unit)) {
    failed(b);
  }
  for (size_t i = 0; i < d->n_markers; i++) {
    const FLP_MARKER *m = &d->markers[i];
    const int64_t at = tick(b, m->pos);
    if (m->type == 8) {
      beats = meter(b, m->num, m->den, &unit);
      if (!daw_tempo_map_set_meter(&b->p->tempo, at, t, beats, unit)) {
        failed(b);
      }
      continue;
    }
    if (!daw_marker_add(b->p, at, m->name ? m->name : "")) {
      failed(b);
    }
  }
}

/* --- instruments ---------------------------------------------------------- */

/* a wrapper's records (event 213 of "Fruity Wrapper"): after a u32,
 * each a u32 id, a u64 length and its bytes */
typedef struct {
  const uint8_t *rec[64];
  size_t len[64];
} RECORDS;

static void records(const uint8_t *p, size_t n, RECORDS *r) {
  memset(r, 0, sizeof *r);
  for (size_t at = 4; at + 12 <= n;) {
    uint32_t id = (uint32_t)p[at] | (uint32_t)p[at + 1] << 8 |
                  (uint32_t)p[at + 2] << 16 | (uint32_t)p[at + 3] << 24;
    uint64_t len = 0;
    for (int k = 0; k < 8; k++) {
      len |= (uint64_t)p[at + 4 + k] << (8 * k);
    }
    at += 12;
    if (len > n - at) {
      return;
    }
    if (id < 64) {
      r->rec[id] = p + at;
      r->len[id] = (size_t)len;
    }
    at += (size_t)len;
  }
}

static void rec_text(const RECORDS *r, int id, char *out, size_t cap) {
  size_t n = r->rec[id] ? r->len[id] : 0;
  n = n < cap ? n : cap - 1;
  memcpy(out, r->rec[id] ? (const char *)r->rec[id] : "", n);
  out[n] = '\0';
  out[strcspn(out, "\n\r")] = '\0';
}

/* name made safe as a file's (no '/', no control characters) */
static void file_name(char *out, size_t cap, int num, const char *name,
                      const char *ext) {
  int k = snprintf(out, cap, "%03d ", num + 1);
  for (const char *c = name; *c && k + 1 < (int)cap; c++) {
    out[k++] = *c == '/' || (unsigned char)*c < 0x20 ? '_' : *c;
  }
  out[k] = '\0';
  snprintf(out + strlen(out), cap - strlen(out), "%s", ext);
}

/* state kept as a file through the hook: its path, NULL none */
static char *keep(BUILD *b, const FLP_CHANNEL *c, const char *name,
                  const char *ext, const void *data, size_t len) {
  if (!b->files || !b->files->state || !data || !len) {
    return NULL;
  }
  char file[300];
  file_name(file, sizeof file, c->num, name, ext);
  return b->files->state(b->files->user, file, data, len);
}

/* a placeholder instrument standing for format's name */
static DAW_DEVICE *placeholder(BUILD *b, DAW_TRACK *t, const char *format,
                               const char *name, const char *vendor,
                               const char *id, char *state) {
  DAW_PLUGIN *pl = daw_plugin_add(b->p, format, name, vendor, id);
  DAW_DEVICE *d =
      pl ? daw_chain_add(&t->chain, "daw.missing_instrument") : NULL;
  if (!d) {
    free(state);
    failed(b);
    return NULL;
  }
  pl->state = state;
  d->data = pl;
  return d;
}

/* a VST3's state (the wrapper's record 53: records again, 3 the
 * component's, 2 the controller's) as a .vstpreset kept beside */
static char *vst3_state(BUILD *b, const FLP_CHANNEL *c, const char *name,
                        const char *cid, const RECORDS *w) {
  RECORDS s;
  records(w->rec[53], w->len[53], &s);
  if (!s.rec[3]) {
    return NULL;
  }
  const size_t comp = s.len[3], cont = s.rec[2] ? s.len[2] : 0;
  if (comp > UINT32_MAX || cont > UINT32_MAX) {
    return NULL;
  }
  uint8_t *blob = malloc(8 + comp + cont);
  if (!blob) {
    failed(b);
    return NULL;
  }
  for (int k = 0; k < 4; k++) {
    blob[k] = (uint8_t)(comp >> (8 * k));
    blob[4 + comp + (size_t)k] = (uint8_t)(cont >> (8 * k));
  }
  memcpy(blob + 4, s.rec[3], comp);
  if (cont) {
    memcpy(blob + 8 + comp, s.rec[2], cont);
  }
  size_t plen;
  void *preset = daw_vstpreset_make(cid, blob, 8 + comp + cont, &plen);
  free(blob);
  if (!preset) {
    failed(b);
    return NULL;
  }
  char *path = keep(b, c, name, ".vstpreset", preset, plen);
  free(preset);
  return path;
}

static void plugin(BUILD *b, DAW_TRACK *t, const FLP_CHANNEL *c) {
  const char *internal = c->plugin ? c->plugin : "";
  if (strcasecmp(internal, "Fruity Wrapper") != 0) {
    /* FL's own: its state kept for a later look, nothing plays it */
    const char *name = internal[0] ? internal : t->name;
    placeholder(b, t, "builtin", name, "Image-Line", name,
                keep(b, c, name, ".flstate", c->state, c->state_len));
    daw_flp_report(b->doc, "%s (FL's own): a placeholder", name);
    return;
  }
  RECORDS w;
  records(c->state, c->state_len, &w);
  char name[256], vendor[256];
  rec_text(&w, 54, name, sizeof name);
  rec_text(&w, 56, vendor, sizeof vendor);
  if (!name[0]) {
    snprintf(name, sizeof name, "%s", t->name);
  }
  int vst3 = 0;
  for (size_t k = 0; w.rec[52] && w.len[52] == 16 && k < 16; k++) {
    vst3 |= w.rec[52][k] != 0;
  }
  if (vst3) {
    char cid[33];
    daw_flp_cid(w.rec[52], cid);
    char *state = w.rec[53] ? vst3_state(b, c, name, cid, &w) : NULL;
    if (w.rec[53] && !state && b->files && b->files->state) {
      daw_flp_report(b->doc,
                     "%s: its state wouldn't keep (it starts from "
                     "its own patch)",
                     name);
    }
    placeholder(b, t, "vst3", name, vendor, cid, state);
    daw_flp_report(b->doc, "%s",
                   "vst3 plugins: played if installed here, else kept as "
                   "placeholders");
    return;
  }
  char id[16] = "";
  if (w.rec[51] && w.len[51] >= 4) {
    snprintf(id, sizeof id, "%.4s", (const char *)w.rec[51]);
  }
  placeholder(b, t, "vst2", name, vendor, id,
              w.rec[53] ? keep(b, c, name, ".fst", w.rec[53], w.len[53])
                        : NULL);
  daw_flp_report(b->doc, "%s (VST2): a placeholder (only VST3s are hosted)",
                 name);
}

/* a sampler channel's sample on our sampler: one shot (FL plays it to
 * its end whatever the note's length) unless it loops or its volume
 * envelope is on */
static void sampler(BUILD *b, DAW_TRACK *t, const FLP_CHANNEL *c) {
  if (!c->sample || !c->sample[0]) {
    daw_flp_report(b->doc, "%s: a sampler channel with no sample", t->name);
    return;
  }
  if (!b->files || !b->files->keymap) {
    return;
  }
  const int loop = (c->sample_flags & FLP_SAMPLE_LOOP) != 0;
  char err[512] = "";
  DAW_KEYMAP *k = b->files->keymap(b->files->user, b->p, c->sample,
                                   !loop && !c->vol_env, err, sizeof err);
  if (!k || !k->n_regions) {
    daw_flp_report(b->doc, "a sample missing: %s (%s)", base_of(c->sample),
                   err);
    return;
  }
  DAW_REGION *r = &k->regions[0];
  r->root = (uint8_t)c->root;
  if (loop && r->loop_mode != DAW_LOOP_CONTINUOUS && r->sample &&
      r->sample->total) {
    r->loop_mode = DAW_LOOP_CONTINUOUS;
    r->loop_start = 0;
    r->loop_end = r->sample->total;
  }
  if (c->fx_flags & FLP_FX_REVERSE) {
    daw_flp_report(b->doc, "%s: a reversed sample: plays forwards", t->name);
  }
  if (c->vol_env) {
    daw_flp_report(b->doc, "%s: its volume envelope: our sampler's own",
                   t->name);
  }
  if (!daw_sampler_add(&t->chain, k)) {
    failed(b);
  }
}

/* --- tracks -----------------------------------------------------------------
 */

/* whether an audio clip channel has a clip on the playlist (FL keeps
 * every one it ever made in the rack, hidden) */
static int placed(const FLP_DOC *d, const FLP_CHANNEL *c) {
  for (size_t i = 0; i < d->n_items; i++) {
    if (d->items[i].item == c->num && !(d->items[i].flags & FLP_ITEM_MUTED)) {
      return 1;
    }
  }
  return 0;
}

static void tracks(BUILD *b) {
  FLP_DOC *d = b->doc;
  size_t unplaced = 0;
  for (size_t i = 0; i < d->n_ch && !d->failed; i++) {
    const FLP_CHANNEL *c = &d->ch[i];
    char name[256];
    channel_name(c, name, sizeof name);
    if (c->type == FLP_AUTOMATION) {
      continue;
    }
    if (c->type == FLP_AUDIO && !placed(d, c)) {
      unplaced++;
      continue;
    }
    if (c->type == FLP_LAYER) {
      daw_flp_report(d, "%s: a layer -- its notes on its %zu channel%s", name,
                     c->n_layer, c->n_layer == 1 ? "" : "s");
      continue;
    }
    DAW_TRACK *t = daw_track_add(
        b->p, name, c->type == FLP_AUDIO ? DAW_TRACK_AUDIO : DAW_TRACK_MIDI,
        -1);
    if (!t) {
      failed(b);
      return;
    }
    b->track[i] = t;
    t->chain.mixer.mute = !c->enabled;
    if (c->type == FLP_SAMPLER) {
      sampler(b, t, c);
    } else if (c->type == FLP_PLUGIN) {
      plugin(b, t, c);
    } else if (c->type != FLP_AUDIO) {
      daw_flp_report(d,
                     "%s: a channel of a kind unknown here (%d): no "
                     "instrument",
                     name, c->type);
    }
  }
  if (unplaced) {
    daw_flp_report(d, "%zu audio clip channel%s not on the playlist: left out",
                   unplaced, unplaced == 1 ? "" : "s");
  }
}

/* --- the playlist ------------------------------------------------------------
 */

static void grow_end(BUILD *b, int64_t end) {
  if (end > b->end) {
    b->end = end;
  }
}

/* note n of an item at pos (its window from so) into channel k's clip */
static void place(BUILD *b, size_t k, const FLP_ITEM *it, uint32_t so,
                  const FLP_NOTE *n) {
  DAW_TRACK *t = b->track[k];
  if (!t || t->kind != DAW_TRACK_MIDI) {
    return;
  }
  DAW_CLIP *clip = b->open[k];
  if (!clip) {
    clip = daw_clip_add(t, tick(b, it->pos), tick(b, it->len));
    if (!clip) {
      failed(b);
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
    failed(b);
  }
}

static void pattern_item(BUILD *b, const FLP_ITEM *it) {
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
static int64_t ms_frames(const BUILD *b, float ms) {
  return isfinite(ms) && ms > 0 && ms < 1e9f
             ? (int64_t)llround(ms / 1000.0 * b->p->rate)
             : 0;
}

/* a stretched clip's audio as a warped clip's tempo (d7, Re-Pitch): the
 * whole sample spans time / 192 beats, times 2^(mult / 10000) -- its
 * BPM, thousandths; 0 when it can't be told (an older file, no length,
 * out of range) */
static uint32_t stretch_bpm(const BUILD *b, const FLP_CHANNEL *c,
                            const DAW_SAMPLE *s) {
  if (!s || !s->total || !c->time_float || !isfinite(c->time) || c->time <= 0) {
    return 0;
  }
  const double beats = c->time / 192.0 * pow(2, c->mult / 10000.0);
  const double secs = (double)s->total / b->p->rate;
  const double bpm = beats * 60 / secs;
  return bpm >= 20 && bpm <= 999 ? (uint32_t)llround(bpm * 1000) : 0;
}

static void audio_item(BUILD *b, size_t k, const FLP_ITEM *it) {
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
        daw_flp_report(b->doc, "a sample missing: %s (%s)", base_of(c->sample),
                       err);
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
    failed(b);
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

static void playlist(BUILD *b) {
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
      b->autos++;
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

static void overlaps(BUILD *b) {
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
static void counted(BUILD *b) {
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
  size_t autos = 0;
  for (size_t i = 0; i < d->n_ch; i++) {
    autos += d->ch[i].type == FLP_AUTOMATION;
  }
  if (autos) {
    daw_flp_report(d, "%zu automation clip%s (%zu placed): not imported yet",
                   autos, autos == 1 ? "" : "s", b->autos);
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
  if (d->mixer) {
    daw_flp_report(d, "the mixer (its inserts, their effects, the routing) "
                      "and the channels' volume and pan: not imported yet");
  }
}

DAW_PROJECT *daw_flp_build(FLP_DOC *doc, uint32_t rate,
                           const DAW_FLP_FILES *files) {
  BUILD b = {.doc = doc, .files = files};
  b.p = daw_project_new(rate);
  const size_t n = doc->n_ch ? doc->n_ch : 1;
  b.track = calloc(n, sizeof *b.track);
  b.open = calloc(n, sizeof *b.open);
  b.touched = calloc(n, sizeof *b.touched);
  b.sample = calloc(n, sizeof *b.sample);
  b.tried = calloc(n, 1);
  if (!b.p || !b.track || !b.open || !b.touched || !b.sample || !b.tried) {
    failed(&b);
  } else {
    tempo(&b);
    tracks(&b);
    playlist(&b);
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
  if (doc->failed) {
    daw_project_free(b.p);
    return NULL;
  }
  return b.p;
}
