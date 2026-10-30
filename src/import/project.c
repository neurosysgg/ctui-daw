#define _POSIX_C_SOURCE 200809L

#include "project.h"
#include "project_internal.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "audio_clip.h"
#include "devjson.h"
#include "engine/automation.h"
#include "engine/scale.h"
#include "files.h"
#include "io/wav.h"

int daw_project_is_voice(const DAW_DEVICE_TYPE *t) {
  return !strcmp(t->id, "utrk.voice");
}

int daw_project_is_missing(const DAW_DEVICE_TYPE *t) {
  return !strcmp(t->id, "daw.missing") ||
         !strcmp(t->id, "daw.missing_instrument");
}

/* --- reading ----------------------------------------------------------- */

typedef struct {
  uint32_t file;
  void *obj;
} IDMAP;

typedef struct {
  DAW_DEVICE *d;
  const CTUI_JSON *inputs;
  uint32_t notes_from; /* the file's track id, 0 none (d13b) */
} PENDING_INPUTS;

typedef struct {
  DAW_DEVJSON j;
  const char *dir;
  IDMAP *devices, *tracks;
  size_t n_devices, cap_devices, n_tracks, cap_tracks;
  PENDING_INPUTS *inputs;
  size_t n_inputs, cap_inputs;
} READER;

static int map_add(IDMAP **m, size_t *n, size_t *cap, uint32_t file,
                   void *obj) {
  if (!daw_project_grow(m, cap, *n, sizeof(**m))) {
    return 0;
  }
  (*m)[(*n)++] = (IDMAP){file, obj};
  return 1;
}

static void *map_find(const IDMAP *m, size_t n, uint32_t file) {
  for (size_t i = 0; i < n; i++) {
    if (m[i].file == file) {
      return m[i].obj;
    }
  }
  return NULL;
}

static void warn_line(READER *r, const char *fmt, const char *a,
                      const char *b) {
  if (!r->j.warn) { /* the caller asked for none */
    return;
  }
  size_t used = strlen(r->j.warn);
  snprintf(r->j.warn + used, r->j.warnlen - used, fmt, a, b);
}

static const char *path_in(DAW_DEVJSON *j, const char *path, char *buf,
                           size_t cap) {
  READER *r = j->user;
  if (path[0] == '/' || !r->dir) {
    return path;
  }
  snprintf(buf, cap, "%s/%s", r->dir, path);
  return buf;
}

/* a tracker voice's sample: the project's when it has it, else loaded
 * (a missing one: a line in warn, the voice silent) */
static const DAW_SAMPLE *voice_sample(READER *r, const char *written) {
  char buf[4096];
  const char *path = path_in(&r->j, written, buf, sizeof buf);
  DAW_PROJECT *p = r->j.p;
  for (size_t i = 0; i < p->n_samples; i++) {
    if (p->samples[i]->path && !strcmp(p->samples[i]->path, path)) {
      return p->samples[i];
    }
  }
  float *frames;
  uint32_t n, rate, ch;
  char why[512];
  if (!daw_wav_load(path, &frames, &n, &rate, &ch, why, sizeof why)) {
    warn_line(r, "a tracker voice is silent: %s%s\n", why, "");
    return NULL;
  }
  return daw_sample_add(p, path, frames, n, rate, ch);
}

static void *state_in(DAW_DEVJSON *j, const char *written, size_t *len) {
  READER *r = j->user;
  char buf[4096], why[512];
  const char *path = path_in(j, written, buf, sizeof buf);
  void *st =
      daw_file_bytes(path, MAX_STATE, len, "a plugin's state", why, sizeof why);
  if (!st) {
    warn_line(r, "a plugin starts from its values alone: %s%s\n", why, "");
  }
  return st;
}

static int built(DAW_DEVJSON *j, DAW_DEVICE *d, const CTUI_JSON *v) {
  READER *r = j->user;
  const CTUI_JSON *id = ctui_json_get(v, "id");
  if (id && !map_add(&r->devices, &r->n_devices, &r->cap_devices,
                     ctui_json_uint(id, 0), d)) {
    snprintf(j->err, j->errlen, "out of memory");
    return 0;
  }
  const char *sample = ctui_json_str(ctui_json_get(v, "sample"), "");
  if (sample[0] && daw_project_is_voice(d->type)) {
    d->data = voice_sample(r, sample);
  }
  const CTUI_JSON *pv = ctui_json_get(v, "plugin");
  if (pv && daw_project_is_missing(d->type)) {
    DAW_PLUGIN *pl =
        daw_plugin_add(j->p, ctui_json_str(ctui_json_get(pv, "format"), ""),
                       ctui_json_str(ctui_json_get(pv, "name"), ""),
                       ctui_json_str(ctui_json_get(pv, "vendor"), ""),
                       ctui_json_str(ctui_json_get(pv, "id"), ""));
    /* a .dawproject's file, or the state of a plugin saved here that
     * this host hasn't got */
    const char *st =
        ctui_json_str(ctui_json_get(pv, "state"),
                      ctui_json_str(ctui_json_get(v, "state"), ""));
    char buf[4096];
    const char *path = st[0] ? path_in(j, st, buf, sizeof buf) : NULL;
    if (!pl || (path && !(pl->state = strdup(path)))) {
      snprintf(j->err, j->errlen, "out of memory");
      return 0;
    }
    d->data = pl;
  }
  const CTUI_JSON *inputs = ctui_json_get(v, "inputs");
  const uint32_t nf = ctui_json_uint(ctui_json_get(v, "notes_from"), 0);
  if ((inputs && inputs->type == CTUI_JSON_ARRAY) || nf) {
    if (!daw_project_grow(&r->inputs, &r->cap_inputs, r->n_inputs,
                          sizeof(*r->inputs))) {
      snprintf(j->err, j->errlen, "out of memory");
      return 0;
    }
    r->inputs[r->n_inputs++] = (PENDING_INPUTS){
        d, inputs && inputs->type == CTUI_JSON_ARRAY ? inputs : NULL, nf};
  }
  return 1;
}

static void *fail(READER *r, const char *fmt, const char *what) {
  snprintf(r->j.err, r->j.errlen, fmt, what);
  return NULL;
}

static int read_markers(READER *r, const CTUI_JSON *v) {
  if (!v || v->type != CTUI_JSON_ARRAY) {
    return 1;
  }
  for (int i = 0; i < v->count; i++) {
    const CTUI_JSON *m = &v->items[i];
    int64_t tick = ctui_json_llong(ctui_json_get(m, "tick"), -1);
    if (tick >= 0 &&
        !daw_marker_add(r->j.p, tick,
                        ctui_json_str(ctui_json_get(m, "name"), ""))) {
      snprintf(r->j.err, r->j.errlen, "out of memory");
      return 0;
    }
  }
  return 1;
}

static int read_tempo(READER *r, const CTUI_JSON *v) {
  DAW_PROJECT *p = r->j.p;
  for (int i = 0; v && v->type == CTUI_JSON_ARRAY && i < v->count; i++) {
    const CTUI_JSON *s = &v->items[i];
    DAW_TEMPO t = {
        strtoull(ctui_json_str(ctui_json_get(s, "num"), "0"), NULL, 10),
        strtoull(ctui_json_str(ctui_json_get(s, "den"), "0"), NULL, 10)};
    int64_t tick = ctui_json_llong(ctui_json_get(s, "tick"), -1);
    uint32_t beats = ctui_json_uint(ctui_json_get(s, "beats"), 4);
    uint32_t unit = ctui_json_uint(ctui_json_get(s, "unit"), 4);
    if (!t.num || !t.den || tick < 0 || (i == 0) != (tick == 0) ||
        !daw_tempo_meter_ok(beats, unit)) {
      fail(r, "the tempo map: %s", "a segment that isn't one");
      return 0;
    }
    if (i == 0) {
      DAW_TEMPO_MAP m;
      if (!daw_tempo_map_init(&m, t)) {
        fail(r, "%s", "out of memory");
        return 0;
      }
      m.segs[0].beats_per_bar = beats;
      m.segs[0].beat_unit = unit;
      daw_tempo_map_fini(&p->tempo);
      p->tempo = m;
    } else if (!daw_tempo_map_set_meter(&p->tempo, tick, t, beats, unit)) {
      fail(r, "%s", "out of memory");
      return 0;
    }
    if (ctui_json_bool(ctui_json_get(s, "ramp"), 0) &&
        !daw_tempo_map_set_ramp(&p->tempo, tick, 1)) {
      fail(r, "%s", "out of memory");
      return 0;
    }
  }
  return 1;
}

/* a frozen track's file (d9e): missing, the track's thawed (a line in
 * warn); 0 never (the reader's way) */
static int read_frozen(READER *r, DAW_TRACK *t, const CTUI_JSON *v) {
  const char *written = ctui_json_str(ctui_json_get(v, "sample"), "");
  const int64_t frames = ctui_json_llong(ctui_json_get(v, "frames"), 0);
  if (!written[0] || frames <= 0) {
    return 1;
  }
  char buf[4096], cache[4096], why[512];
  const char *path = path_in(&r->j, written, buf, sizeof buf);
  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    snprintf(cache, sizeof cache, "%s", r->dir ? r->dir : ".");
  }
  DAW_SAMPLE *s =
      daw_clip_sample(r->j.p, path, cache, r->j.head, why, sizeof why);
  if (!s) {
    warn_line(r, "%s isn't frozen any more: %s\n", t->name, why);
    return 1;
  }
  t->frozen = s;
  t->frozen_frames = frames;
  return 1;
}

/* an audio clip (its sample: a missing one is a line in warn, the clip
 * left out); 0 out of memory */
static int read_audio_clip(READER *r, DAW_TRACK *t, const CTUI_JSON *cv,
                           const char *written) {
  char buf[4096], cache[4096], why[512];
  const char *path = path_in(&r->j, written, buf, sizeof buf);
  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    snprintf(cache, sizeof cache, "%s", r->dir ? r->dir : ".");
  }
  DAW_SAMPLE *s =
      daw_clip_sample(r->j.p, path, cache, r->j.head, why, sizeof why);
  if (!s) {
    warn_line(r, "an audio clip is left out: %s%s\n", why, "");
    return 1;
  }
  DAW_CLIP *c = daw_clip_add_audio(
      t, ctui_json_llong(ctui_json_get(cv, "start"), 0),
      ctui_json_llong(ctui_json_get(cv, "length"), 0), s,
      ctui_json_llong(ctui_json_get(cv, "offset"), 0), r->j.p->rate);
  if (!c) {
    fail(r, "%s", "out of memory");
    return 0;
  }
  c->gain = (float)ctui_json_num(ctui_json_get(cv, "gain"), 0.0);
  c->muted = ctui_json_bool(ctui_json_get(cv, "muted"), 0);
  c->fade_in = ctui_json_llong(ctui_json_get(cv, "fade_in"), c->fade_in);
  c->fade_out = ctui_json_llong(ctui_json_get(cv, "fade_out"), c->fade_out);
  const uint32_t bpm = ctui_json_uint(ctui_json_get(cv, "bpm_milli"), 0);
  c->bpm_milli = bpm >= 1000 && bpm <= 999000 ? bpm : 0;
  c->warp = c->bpm_milli && ctui_json_bool(ctui_json_get(cv, "warp"), 0);
  const CTUI_JSON *mk = ctui_json_get(cv, "markers");
  for (int i = 0; mk && mk->type == CTUI_JSON_ARRAY && i < mk->count; i++) {
    const CTUI_JSON *m = &mk->items[i];
    if (m->type == CTUI_JSON_ARRAY && m->count == 2) {
      /* one out of order (a hand-edited file) is left out */
      daw_clip_marker_add(c, ctui_json_llong(&m->items[0], 0),
                          ctui_json_llong(&m->items[1], 0));
    }
  }
  c->offset = c->offset < 0 ? 0 : c->offset;
  c->fade_in = c->fade_in < 0 ? 0 : c->fade_in;
  c->fade_out = c->fade_out < 0 ? 0 : c->fade_out;
  return 1;
}

static int read_clips(READER *r, DAW_TRACK *t, const CTUI_JSON *v) {
  for (int i = 0; v && v->type == CTUI_JSON_ARRAY && i < v->count; i++) {
    const CTUI_JSON *cv = &v->items[i];
    const char *sample = ctui_json_str(ctui_json_get(cv, "sample"), "");
    if (sample[0] || t->kind == DAW_TRACK_AUDIO) {
      if (sample[0] && t->kind == DAW_TRACK_AUDIO &&
          !read_audio_clip(r, t, cv, sample)) {
        return 0;
      }
      continue; /* a MIDI clip on an audio track, or the other way round */
    }
    DAW_CLIP *c =
        daw_clip_add(t, ctui_json_llong(ctui_json_get(cv, "start"), 0),
                     ctui_json_llong(ctui_json_get(cv, "length"), 0));
    if (!c) {
      fail(r, "%s", "out of memory");
      return 0;
    }
    c->muted = ctui_json_bool(ctui_json_get(cv, "muted"), 0);
    const CTUI_JSON *notes = ctui_json_get(cv, "notes");
    for (int k = 0; notes && notes->type == CTUI_JSON_ARRAY && k < notes->count;
         k++) {
      const CTUI_JSON *n = &notes->items[k];
      if (n->type != CTUI_JSON_ARRAY || n->count != 4) {
        continue;
      }
      int pitch = ctui_json_int(&n->items[2], -1);
      double vel = ctui_json_num(&n->items[3], -1);
      if (pitch < 0 || pitch > 127 || !(vel >= 0 && vel <= 1)) {
        continue;
      }
      int64_t len = ctui_json_llong(&n->items[1], 0);
      if (len > 0 && !daw_clip_note(c, ctui_json_llong(&n->items[0], 0), len,
                                    (uint8_t)pitch, (float)vel)) {
        fail(r, "%s", "out of memory");
        return 0;
      }
    }
  }
  return 1;
}

/* an audio track's input, monitoring and arm (d4a; none in older
 * files: no input, Auto) */
static int read_input(DAW_TRACK *t, const CTUI_JSON *tv) {
  const CTUI_JSON *in = ctui_json_get(tv, "input");
  const char *src = ctui_json_str(ctui_json_get(in, "source"), "");
  if (src[0]) {
    t->input.source = strdup(src);
    if (!t->input.source) {
      return 0;
    }
    uint32_t ch = ctui_json_uint(ctui_json_get(in, "channel"), 0);
    uint32_t n = ctui_json_uint(ctui_json_get(in, "channels"), 2);
    t->input.channel = ch < 64 ? ch : 0;
    t->input.channels = n == 1 ? 1 : 2;
  }
  const char *mon = ctui_json_str(ctui_json_get(tv, "monitor"), "auto");
  t->monitor = !strcmp(mon, "in")    ? DAW_MONITOR_IN
               : !strcmp(mon, "off") ? DAW_MONITOR_OFF
                                     : DAW_MONITOR_AUTO;
  t->arm = ctui_json_bool(ctui_json_get(tv, "arm"), 0);
  return 1;
}

/* a track's automation lanes (d5c): a target gone, or a broken entry,
 * skipped */
static int read_automation(READER *r, DAW_TRACK *t, const CTUI_JSON *v) {
  for (int i = 0; v && v->type == CTUI_JSON_ARRAY && i < v->count; i++) {
    const CTUI_JSON *ev = &v->items[i];
    const char *mixer = ctui_json_str(ctui_json_get(ev, "mixer"), NULL);
    DAW_AUTO_KIND kind = mixer ? DAW_AUTO_MIXER : DAW_AUTO_DEVICE;
    uint32_t device = 0, param;
    if (mixer) {
      const int send = ctui_json_int(ctui_json_get(ev, "send"), -1);
      param = !strcmp(mixer, "volume") ? DAW_MIXER_VOLUME
              : !strcmp(mixer, "pan")  ? DAW_MIXER_PAN
              : !strcmp(mixer, "send") && send >= 0 && send < DAW_SENDS
                  ? DAW_MIXER_SEND + (uint32_t)send
                  : UINT32_MAX;
    } else {
      const DAW_DEVICE *d =
          map_find(r->devices, r->n_devices,
                   ctui_json_uint(ctui_json_get(ev, "device"), 0));
      const CTUI_JSON *index = ctui_json_get(ev, "index");
      const int idx =
          !d ? -1
          : index && daw_device_missing(d)
              ? (int)ctui_json_uint(index, UINT32_MAX)
              : daw_param_by_id(d->type,
                                ctui_json_uint(ctui_json_get(ev, "param"), 0));
      device = d ? d->id : 0;
      param = idx >= 0 ? (uint32_t)idx : UINT32_MAX;
    }
    if (param == UINT32_MAX) {
      continue;
    }
    DAW_ENVELOPE *e = daw_env_get(t, kind, device, param);
    if (!e) {
      fail(r, "%s", "out of memory");
      return 0;
    }
    e->off = ctui_json_bool(ctui_json_get(ev, "off"), 0);
    e->shown = ctui_json_bool(ctui_json_get(ev, "shown"), 0);
    const CTUI_JSON *pts = ctui_json_get(ev, "points");
    for (int k = 0; pts && pts->type == CTUI_JSON_ARRAY && k < pts->count;
         k++) {
      const CTUI_JSON *pt = &pts->items[k];
      if (pt->type != CTUI_JSON_ARRAY || pt->count < 2) {
        continue;
      }
      const int at = daw_env_insert(e, (int64_t)ctui_json_num(&pt->items[0], 0),
                                    (float)ctui_json_num(&pt->items[1], 0));
      if (at < 0) {
        fail(r, "%s", "out of memory");
        return 0;
      }
      if (pt->count > 2) {
        const float c = (float)ctui_json_num(&pt->items[2], 0);
        e->points[at].curve = c < -1.0f ? -1.0f : (c > 1.0f ? 1.0f : c);
      }
    }
  }
  return 1;
}

static int read_tracks(READER *r, const CTUI_JSON *v) {
  DAW_PROJECT *p = r->j.p;
  for (int i = 0; v && v->type == CTUI_JSON_ARRAY && i < v->count; i++) {
    const CTUI_JSON *tv = &v->items[i];
    const char *kind = ctui_json_str(ctui_json_get(tv, "kind"), "midi");
    int parent = ctui_json_int(ctui_json_get(tv, "parent"), -1);
    DAW_TRACK *t =
        daw_track_add(p, ctui_json_str(ctui_json_get(tv, "name"), ""),
                      !strcmp(kind, "group")    ? DAW_TRACK_GROUP
                      : !strcmp(kind, "audio")  ? DAW_TRACK_AUDIO
                      : !strcmp(kind, "return") ? DAW_TRACK_RETURN
                                                : DAW_TRACK_MIDI,
                      parent >= 0 && parent < i ? parent : -1);
    if (!t) {
      fail(r, "track %s: its group isn't one before it",
           ctui_json_str(ctui_json_get(tv, "name"), ""));
      return 0;
    }
    if (!map_add(&r->tracks, &r->n_tracks, &r->cap_tracks,
                 ctui_json_uint(ctui_json_get(tv, "id"), 0), t)) {
      fail(r, "%s", "out of memory");
      return 0;
    }
    t->folded = t->kind == DAW_TRACK_GROUP &&
                ctui_json_bool(ctui_json_get(tv, "folded"), 0);
    t->color = daw_color_parse(ctui_json_str(ctui_json_get(tv, "color"), ""));
    if (t->kind == DAW_TRACK_AUDIO && !read_input(t, tv)) {
      fail(r, "%s", "out of memory");
      return 0;
    }
    if ((t->kind == DAW_TRACK_AUDIO || t->kind == DAW_TRACK_MIDI) &&
        !read_frozen(r, t, ctui_json_get(tv, "frozen"))) {
      return 0;
    }
    const CTUI_JSON *chain = ctui_json_get(tv, "chain");
    if ((chain && !daw_devjson_chain_fields(&r->j, &t->chain, chain, 0)) ||
        !read_clips(r, t, ctui_json_get(tv, "clips"))) {
      return 0;
    }
    /* its take lanes (d4d) */
    const CTUI_JSON *takes = ctui_json_get(tv, "takes");
    for (int k = 0; t->kind != DAW_TRACK_GROUP && takes &&
                    takes->type == CTUI_JSON_ARRAY && k < takes->count;
         k++) {
      const CTUI_JSON *lv = &takes->items[k];
      DAW_TRACK *lane =
          daw_take_add(t, ctui_json_str(ctui_json_get(lv, "name"), "Take"));
      if (!lane) {
        fail(r, "%s", "out of memory");
        return 0;
      }
      if (!read_clips(r, lane, ctui_json_get(lv, "clips"))) {
        return 0;
      }
    }
    t->takes_shown =
        t->n_takes && ctui_json_bool(ctui_json_get(tv, "takes_shown"), 0);
    if (!read_automation(r, t, ctui_json_get(tv, "automation"))) {
      return 0;
    }
  }
  return 1;
}

/* the sidechains' sources by the tracks' new ids */
static void read_inputs(READER *r) {
  for (size_t i = 0; i < r->n_inputs; i++) {
    const CTUI_JSON *in = r->inputs[i].inputs;
    const DAW_TRACK *nt =
        r->inputs[i].notes_from
            ? map_find(r->tracks, r->n_tracks, r->inputs[i].notes_from)
            : NULL;
    r->inputs[i].d->notes_from = nt ? nt->id : 0;
    for (int k = 0; in && k < in->count; k++) {
      const CTUI_JSON *e = &in->items[k];
      const DAW_TRACK *t = map_find(
          r->tracks, r->n_tracks, ctui_json_uint(ctui_json_get(e, "track"), 0));
      const char *tap = ctui_json_str(ctui_json_get(e, "tap"), "");
      if (t) {
        daw_device_route(
            r->inputs[i].d, ctui_json_uint(ctui_json_get(e, "bus"), 0), t,
            strcmp(tap, TAPS[DAW_TAP_POST_MIXER]) ? DAW_TAP_POST_FX
                                                  : DAW_TAP_POST_MIXER);
      }
    }
  }
}

static int read_learn(READER *r, const CTUI_JSON *v) {
  DAW_PROJECT *p = r->j.p;
  for (int i = 0; v && v->type == CTUI_JSON_ARRAY && i < v->count; i++) {
    const CTUI_JSON *lv = &v->items[i];
    const DAW_DEVICE *d =
        map_find(r->devices, r->n_devices,
                 ctui_json_uint(ctui_json_get(lv, "device"), 0));
    int idx = d ? daw_param_by_id(d->type,
                                  ctui_json_uint(ctui_json_get(lv, "param"), 0))
                : -1;
    const char *kind = ctui_json_str(ctui_json_get(lv, "kind"), "");
    size_t k = 0;
    while (k < 3 && strcmp(LEARN_KINDS[k], kind)) {
      k++;
    }
    int channel = ctui_json_int(ctui_json_get(lv, "channel"), -1);
    int number = ctui_json_int(ctui_json_get(lv, "number"), -1);
    if (idx < 0 || k == 3 || channel < 0 || channel > 15 || number < 0 ||
        number > 127) {
      continue; /* a target gone, or a broken entry: skipped */
    }
    if (!daw_project_grow(&p->learn, &p->cap_learn, p->n_learn,
                          sizeof(*p->learn))) {
      fail(r, "%s", "out of memory");
      return 0;
    }
    const DAW_PARAM_INFO *pi = &d->type->params[idx];
    const CTUI_JSON *mn = ctui_json_get(lv, "min"),
                    *mx = ctui_json_get(lv, "max");
    p->learn[p->n_learn++] = (DAW_LEARN){
        .kind = (uint8_t)k,
        .channel = (uint8_t)channel,
        .number = (uint8_t)number,
        .device = d->id,
        .param = (uint32_t)idx,
        .min = daw_param_clamp(pi, (float)ctui_json_num(mn, pi->min)),
        .max = daw_param_clamp(pi, (float)ctui_json_num(mx, pi->max))};
  }
  return 1;
}

/* the song's key, the views' grids, the tempo lane: what isn't one is
 * left as new */
static void read_view(DAW_PROJECT *p, const CTUI_JSON *root) {
  const CTUI_JSON *k = ctui_json_get(root, "key");
  if (k) {
    const char *rn = ctui_json_str(ctui_json_get(k, "root"), "C");
    for (int i = 0; i < 12; i++) {
      if (!strcmp(rn, daw_key_name(i))) {
        p->key_root = i;
      }
    }
    const int sc = daw_scale_find(ctui_json_str(ctui_json_get(k, "scale"), ""));
    p->key_scale = sc > 0 ? sc : 0;
    p->key_lock = ctui_json_bool(ctui_json_get(k, "lock"), 0);
  }
  const CTUI_JSON *gs = ctui_json_get(root, "grids");
  DAW_GRIDSET *g[2] = {&p->grid_arrange, &p->grid_roll};
  for (int i = 0; gs && i < 2; i++) {
    const CTUI_JSON *v = ctui_json_get(gs, i ? "roll" : "arrange");
    if (!v) {
      continue;
    }
    const int f = ctui_json_int(ctui_json_get(v, "fixed"), 0);
    const int w = ctui_json_int(ctui_json_get(v, "width"), 2);
    /* 8 .. 1 bars, 1/2 .. 1/32 (ui/arrange/arrange.h's daw_arr_fixed) */
    const int a = f < 0 ? -f : f;
    const int known =
        (a & (a - 1)) == 0 && (f < 0 ? a <= 8 : a <= 32 && a != 1);
    g[i]->fixed = known ? f : 0;
    g[i]->width = w >= 0 && w < 5 ? w : 2;
    g[i]->triplet = ctui_json_bool(ctui_json_get(v, "triplet"), 0);
    g[i]->snap = ctui_json_bool(ctui_json_get(v, "snap"), 1);
  }
  p->tempo_lane = ctui_json_bool(ctui_json_get(root, "tempo_lane"), 0);
  const CTUI_JSON *loop = ctui_json_get(root, "loop");
  const int64_t a = ctui_json_llong(ctui_json_get(loop, "start"), 0),
                e = ctui_json_llong(ctui_json_get(loop, "end"), 0);
  if (a >= 0 && e > a) {
    p->loop[0] = a;
    p->loop[1] = e;
    p->looping = ctui_json_bool(ctui_json_get(loop, "on"), 0);
  }
  p->reduced_latency =
      ctui_json_bool(ctui_json_get(root, "reduced_latency_monitoring"), 0);
  const uint32_t tail =
      ctui_json_uint(ctui_json_get(root, "freeze_tail_ms"), 0);
  p->freeze_tail_ms = tail <= 600000 ? tail : 0;
}

DAW_PROJECT *daw_project_parse(const char *text, const char *dir, uint64_t head,
                               char *err, size_t errlen, char *warn,
                               size_t warnlen) {
  if (warnlen) {
    warn[0] = '\0';
  }
  char why[128];
  CTUI_JSON *root = ctui_json_parse(text, why, sizeof why);
  if (!root) {
    snprintf(err, errlen, "not a project: %s", why);
    return NULL;
  }
  if (strcmp(ctui_json_str(ctui_json_get(root, "ctui-daw"), ""), FORMAT)) {
    snprintf(err, errlen, "not a ctui-daw project");
    ctui_json_free(root);
    return NULL;
  }
  int version = ctui_json_int(ctui_json_get(root, "version"), 0);
  uint32_t rate = ctui_json_uint(ctui_json_get(root, "rate"), 0);
  if (version > VERSION || rate < 8000 || rate > 768000) {
    snprintf(err, errlen,
             version > VERSION ? "a project from a newer ctui-daw (version %d)"
                               : "not a rate a project plays at (%d)",
             version > VERSION ? version : (int)rate);
    ctui_json_free(root);
    return NULL;
  }
  DAW_PROJECT *p = daw_project_new(rate);
  READER r = {.dir = dir};
  r.j.p = p;
  r.j.head = head;
  r.j.err = err;
  r.j.errlen = errlen;
  r.j.warn = warnlen ? warn : NULL;
  r.j.warnlen = warnlen;
  r.j.path_in = path_in;
  r.j.state_in = state_in;
  r.j.placeholders = 1;
  r.j.built = built;
  r.j.user = &r;
  int ok = p != NULL;
  if (ok) {
    p->length = ctui_json_llong(ctui_json_get(root, "length"), 0);
    const CTUI_JSON *master = ctui_json_get(root, "master");
    ok = read_tempo(&r, ctui_json_get(root, "tempo")) &&
         read_tracks(&r, ctui_json_get(root, "tracks")) &&
         (!master || daw_devjson_chain_fields(&r.j, &p->master, master, 0)) &&
         read_learn(&r, ctui_json_get(root, "learn")) &&
         read_markers(&r, ctui_json_get(root, "markers"));
  } else {
    snprintf(err, errlen, "out of memory");
  }
  if (ok) {
    read_inputs(&r);
    read_view(p, root);
  }
  free(r.devices);
  free(r.tracks);
  free(r.inputs);
  ctui_json_free(root);
  if (!ok) {
    daw_project_free(p);
    return NULL;
  }
  return p;
}

/* --- files ------------------------------------------------------------- */

int daw_project_is(const char *path, char *dir, size_t cap) {
  struct stat st;
  char file[4200];
  size_t n = strlen(path);
  while (n > 1 && path[n - 1] == '/') {
    n--;
  }
  const size_t name = strlen(FILE_NAME);
  if (n > name && path[n - name - 1] == '/' &&
      !strncmp(path + n - name, FILE_NAME, name)) {
    snprintf(dir, cap, "%.*s", (int)(n - name - 1), path);
  } else {
    snprintf(dir, cap, "%.*s", (int)n, path);
  }
  snprintf(file, sizeof file, "%s/%s", dir, FILE_NAME);
  return !stat(file, &st) && S_ISREG(st.st_mode);
}

/* the plugins' state files the project's text no longer names (states
 * since replaced) removed */
static void prune_states(const char *dir, const char *text) {
  char folder[4096];
  snprintf(folder, sizeof folder, "%s/%s", dir, PLUGINS);
  DIR *dp = opendir(folder);
  struct dirent *e;
  while (dp && (e = readdir(dp))) {
    size_t n = strlen(e->d_name), x = strlen(STATE_EXT);
    char quoted[600], file[4096 + 300];
    if (n <= x || strcmp(e->d_name + n - x, STATE_EXT) ||
        n > sizeof quoted - sizeof PLUGINS - 4) {
      continue;
    }
    snprintf(quoted, sizeof quoted, "\"%s/%s\"", PLUGINS, e->d_name);
    if (!strstr(text, quoted)) {
      snprintf(file, sizeof file, "%s/%s", folder, e->d_name);
      remove(file);
    }
  }
  if (dp) {
    closedir(dp);
  }
}

int daw_project_save(const DAW_PROJECT *p, const char *dir, char *err,
                     size_t errlen) {
  char file[4200];
  if (snprintf(file, sizeof file, "%s/%s", dir, FILE_NAME) >=
      (int)sizeof file) {
    snprintf(err, errlen, "the path is too long");
    return 0;
  }
  if (!daw_file_mkdirs(dir)) {
    snprintf(err, errlen, "%s: %s", dir, strerror(errno));
    return 0;
  }
  char *text = daw_project_text(p, dir, err, errlen);
  if (!text) {
    return 0;
  }
  int ok = daw_file_put(file, text, err, errlen);
  if (ok) {
    prune_states(dir, text);
  }
  free(text);
  return ok;
}

int daw_project_peek(const char *dir, DAW_PROJECT_INFO *out, char *err,
                     size_t errlen) {
  char file[4200];
  snprintf(file, sizeof file, "%s/%s", dir, FILE_NAME);
  char *text = daw_file_text(file, MAX_TEXT, "a project", err, errlen);
  if (!text) {
    return 0;
  }
  char why[256] = "";
  CTUI_JSON *v = ctui_json_parse(text, why, sizeof why);
  free(text);
  if (!v ||
      strcmp(ctui_json_str(ctui_json_get(v, "ctui-daw"), ""), "project")) {
    snprintf(err, errlen, "%s: not a project", file);
    ctui_json_free(v);
    return 0;
  }
  *out = (DAW_PROJECT_INFO){0};
  out->rate = ctui_json_uint(ctui_json_get(v, "rate"), 48000);
  out->length = ctui_json_llong(ctui_json_get(v, "length"), 0);
  const CTUI_JSON *tempo = ctui_json_get(v, "tempo");
  const int n = tempo && tempo->type == CTUI_JSON_ARRAY ? tempo->count : 0;
  double frames = 0;
  for (int i = 0; i < n; i++) {
    const CTUI_JSON *seg = &tempo->items[i];
    const DAW_TEMPO t = {
        strtoull(ctui_json_str(ctui_json_get(seg, "num"), "0"), NULL, 10),
        strtoull(ctui_json_str(ctui_json_get(seg, "den"), "0"), NULL, 10)};
    if (!t.num || !t.den) {
      continue;
    }
    const int64_t from = ctui_json_llong(ctui_json_get(seg, "tick"), 0);
    int64_t to =
        i + 1 < n
            ? ctui_json_llong(ctui_json_get(&tempo->items[i + 1], "tick"), 0)
            : out->length;
    to = to < out->length ? to : out->length;
    if (i == 0) {
      out->bpm_milli = daw_tempo_bpm_milli(t, out->rate);
      out->beats = ctui_json_uint(ctui_json_get(seg, "beats"), 4);
    }
    if (to > from) {
      frames += (double)t.num / (double)t.den * (double)(to - from);
    }
  }
  out->seconds = out->rate ? frames / out->rate : 0;
  const CTUI_JSON *tracks = ctui_json_get(v, "tracks");
  for (int i = 0;
       tracks && tracks->type == CTUI_JSON_ARRAY && i < tracks->count; i++) {
    out->tracks++;
    const CTUI_JSON *c = ctui_json_get(&tracks->items[i], "clips");
    out->clips += c && c->type == CTUI_JSON_ARRAY ? (size_t)c->count : 0;
  }
  ctui_json_free(v);
  return 1;
}

DAW_PROJECT *daw_project_load(const char *path, uint64_t head, char *err,
                              size_t errlen, char *warn, size_t warnlen) {
  char dir[4096], file[4200];
  if (!daw_project_is(path, dir, sizeof dir)) {
    snprintf(err, errlen, "%s: no %s in it", path, FILE_NAME);
    return NULL;
  }
  snprintf(file, sizeof file, "%s/%s", dir, FILE_NAME);
  char *text = daw_file_text(file, MAX_TEXT, "a project", err, errlen);
  if (!text) {
    return NULL;
  }
  DAW_PROJECT *p =
      daw_project_parse(text, dir, head, err, errlen, warn, warnlen);
  free(text);
  return p;
}
