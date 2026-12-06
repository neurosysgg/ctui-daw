#define _POSIX_C_SOURCE 200809L

#include "project.h"
#include "project_internal.h"
#include "sample_load.h"

#include <dirent.h>
#include <errno.h>
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "audio_clip.h"
#include "devjson.h"
#include "engine/automation.h"
#include "engine/midi.h"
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

void daw_reader_warn(READER *r, const char *fmt, const char *a, const char *b) {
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

float daw_reader_float(const CTUI_JSON *v, float fallback) {
  const double d = ctui_json_num(v, fallback);
  return d != d         ? fallback
         : d > FLT_MAX  ? FLT_MAX
         : d < -FLT_MAX ? -FLT_MAX
                        : (float)d;
}

/* what a clip of either kind keeps beside its contents */
static void clip_looks(DAW_CLIP *c, const CTUI_JSON *cv) {
  c->muted = ctui_json_bool(ctui_json_get(cv, "muted"), 0);
  snprintf(c->name, sizeof c->name, "%s",
           ctui_json_str(ctui_json_get(cv, "name"), ""));
  c->color = daw_color_parse(ctui_json_str(ctui_json_get(cv, "color"), ""));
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
    int fresh;
    const DAW_SAMPLE *s = daw_sample_missing(p, path, &fresh);
    if (fresh) {
      daw_reader_warn(r, "a tracker voice is silent: %s%s\n", why, "");
    }
    return s;
  }
  return daw_sample_add(p, path, frames, n, rate, ch);
}

/* whether a state's path stays in the project's folder: a project from
 * elsewhere could name any file, read and copied into plugins/ at the next save
 */
static int inside(const char *path) {
  if (path[0] == '/') {
    return 0;
  }
  for (const char *c = path; c; c = strchr(c, '/')) {
    c += *c == '/';
    if (c[0] == '.' && c[1] == '.' && (!c[2] || c[2] == '/')) {
      return 0;
    }
  }
  return 1;
}

static void *state_in(DAW_DEVJSON *j, const char *written, size_t *len) {
  READER *r = j->user;
  char buf[4096], why[512];
  if (!inside(written)) {
    daw_reader_warn(r, "a plugin starts from its values alone: %s%s\n", written,
                    " is outside the project");
    return NULL;
  }
  const char *path = path_in(j, written, buf, sizeof buf);
  void *st =
      daw_file_bytes(path, MAX_STATE, len, "a plugin's state", why, sizeof why);
  if (!st) {
    daw_reader_warn(r, "a plugin starts from its values alone: %s%s\n", why,
                    "");
  }
  return st;
}

/* a placeholder's picked knobs, the plugin's ids as they came (devjson
 * leaves them: it has no parameters to look them up in); 0 out of memory */
static int shown_ids(DAW_PLUGIN *pl, const CTUI_JSON *v) {
  const CTUI_JSON *sh = ctui_json_get(v, "shown");
  if (!sh || sh->type != CTUI_JSON_ARRAY) {
    return 1;
  }
  pl->configured = 1;
  if (!sh->count) {
    return 1;
  }
  pl->shown = malloc((size_t)sh->count * sizeof(*pl->shown));
  if (!pl->shown) {
    return 0;
  }
  for (int i = 0; i < sh->count; i++) {
    pl->shown[pl->n_shown++] = ctui_json_uint(&sh->items[i], 0);
  }
  return 1;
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
    if (!pl || (path && !(pl->state = strdup(path))) || !shown_ids(pl, v)) {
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

/* the ports the clock goes to (m4b): names, what isn't one skipped */
static int read_info(READER *r, const CTUI_JSON *v) {
  for (int i = 0; v && i < DAW_INFO_FIELDS; i++) {
    const char *t =
        ctui_json_str(ctui_json_get(v, daw_info_key((DAW_INFO)i)), NULL);
    if (t && !daw_project_set_info(r->j.p, (DAW_INFO)i, t)) {
      fail(r, "%s", "out of memory");
      return 0;
    }
  }
  return 1;
}

static int read_clock(READER *r, const CTUI_JSON *v) {
  for (int i = 0; v && v->type == CTUI_JSON_ARRAY && i < v->count; i++) {
    const char *port = ctui_json_str(&v->items[i], NULL);
    if (port && !daw_project_set_clock(r->j.p, port, 1)) {
      fail(r, "%s", "out of memory");
      return 0;
    }
  }
  return 1;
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

int daw_reader_tempo(READER *r, const CTUI_JSON *v) {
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
  if (r->take && !r->keep_frozen) {
    daw_reader_warn(r, "%s plays its devices: frozen at another tempo%s\n",
                    t->name, "");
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
    daw_reader_warn(r, "%s isn't frozen any more: %s\n", t->name, why);
    return 1;
  }
  t->frozen = s;
  t->frozen_frames = frames;
  return 1;
}

/* an audio clip (its sample: a missing one is a line in warn, the clip
 * kept, silent, and saved again as it was); 0 out of memory */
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
    int fresh;
    s = daw_sample_missing(r->j.p, path, &fresh);
    if (!s) {
      fail(r, "%s", "out of memory");
      return 0;
    }
    if (fresh) {
      daw_reader_warn(r, "a sample is missing, its clips silent: %s%s\n", why,
                      "");
    }
  }
  DAW_CLIP *c = daw_clip_add_audio(
      t, ctui_json_llong(ctui_json_get(cv, "start"), 0),
      ctui_json_llong(ctui_json_get(cv, "length"), 0), s,
      ctui_json_llong(ctui_json_get(cv, "offset"), 0), r->j.p->rate);
  if (!c) {
    fail(r, "%s", "out of memory");
    return 0;
  }
  c->gain = daw_reader_float(ctui_json_get(cv, "gain"), 0.0f);
  clip_looks(c, cv);
  for (size_t i = 0; i < DAW_CLIP_FX_N; i++) {
    c->fx |= ctui_json_bool(ctui_json_get(cv, DAW_CLIP_FX[i].key), 0)
                 ? DAW_CLIP_FX[i].flag
                 : 0;
  }
  c->fade_in = ctui_json_llong(ctui_json_get(cv, "fade_in"), c->fade_in);
  c->fade_out = ctui_json_llong(ctui_json_get(cv, "fade_out"), c->fade_out);
  c->curve_in = daw_reader_float(ctui_json_get(cv, "curve_in"), 0.0f);
  c->curve_out = daw_reader_float(ctui_json_get(cv, "curve_out"), 0.0f);
  c->curve_in = c->curve_in < -DAW_CLIP_CURVE_MAX  ? -DAW_CLIP_CURVE_MAX
                : c->curve_in > DAW_CLIP_CURVE_MAX ? DAW_CLIP_CURVE_MAX
                                                   : c->curve_in;
  c->curve_out = c->curve_out < -DAW_CLIP_CURVE_MAX  ? -DAW_CLIP_CURVE_MAX
                 : c->curve_out > DAW_CLIP_CURVE_MAX ? DAW_CLIP_CURVE_MAX
                                                     : c->curve_out;
  c->tonal = ctui_json_bool(ctui_json_get(cv, "tonal"), 0);
  const long long cents = ctui_json_llong(ctui_json_get(cv, "transpose"), 0);
  c->transpose =
      (int32_t)(cents < -DAW_CLIP_TRANSPOSE_MAX  ? -DAW_CLIP_TRANSPOSE_MAX
                : cents > DAW_CLIP_TRANSPOSE_MAX ? DAW_CLIP_TRANSPOSE_MAX
                                                 : cents);
  c->formants =
      c->transpose && ctui_json_bool(ctui_json_get(cv, "formants"), 0);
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

/* a clip's controller lanes' points (m2): [kind, number, tick, value 0..1,
 * curve, shape]; a lane it can't have, or a kind unknown (a later
 * version's), skipped; a shape unknown a curve */
static int clip_ctls(READER *r, DAW_CLIP *c, const CTUI_JSON *v) {
  for (int k = 0; v && v->type == CTUI_JSON_ARRAY && k < v->count; k++) {
    const CTUI_JSON *pt = &v->items[k];
    if (pt->type != CTUI_JSON_ARRAY || pt->count < 4) {
      continue;
    }
    const int kind = daw_clip_ctl_kind_of(ctui_json_str(&pt->items[0], NULL));
    const int number = ctui_json_int(&pt->items[1], -1);
    const double value = ctui_json_num(&pt->items[3], -1);
    if (kind < 0 || number < 0 || number > 16383 ||
        !daw_clip_ctl_lane_ok((uint8_t)kind, (uint16_t)number) ||
        !(value >= 0 && value <= 1)) {
      continue;
    }
    const int at =
        daw_clip_ctl_add(c, (uint8_t)kind, (uint16_t)number,
                         ctui_json_llong(&pt->items[2], 0), (float)value);
    if (at < 0) {
      fail(r, "%s", "out of memory");
      return 0;
    }
    if (pt->count > 4) {
      const float cv = daw_reader_float(&pt->items[4], 0);
      c->ctls[at].curve = cv < -1.0f ? -1.0f : (cv > 1.0f ? 1.0f : cv);
    }
    const int sh = pt->count > 5
                       ? daw_env_shape_of(ctui_json_str(&pt->items[5], NULL))
                       : -1;
    c->ctls[at].shape = (uint8_t)(sh < 0 ? DAW_AUTO_CURVE : sh);
  }
  return 1;
}

/* a clip's notes' expressions (m7): [note, dimension, tick, value, curve,
 * shape], the note its index in the file's "notes" (at[] its index in the
 * clip, -1 skipped); a dimension unknown (a later version's) or a note
 * that isn't one skipped, a shape unknown a curve */
static int clip_expr(READER *r, DAW_CLIP *c, const CTUI_JSON *v, const long *at,
                     int n_at) {
  for (int k = 0; v && v->type == CTUI_JSON_ARRAY && k < v->count; k++) {
    const CTUI_JSON *pt = &v->items[k];
    if (pt->type != CTUI_JSON_ARRAY || pt->count < 4) {
      continue;
    }
    const long note = ctui_json_llong(&pt->items[0], -1);
    const int dim = daw_expr_of(ctui_json_str(&pt->items[1], NULL));
    const double value = ctui_json_num(&pt->items[3], NAN);
    if (note < 0 || note >= n_at || at[note] < 0 || dim < 0 ||
        !isfinite(value)) {
      continue;
    }
    const uint32_t key = daw_note_ex_key(c, (size_t)at[note]);
    const int i = daw_note_ex_add(
        c, key, (uint8_t)dim, ctui_json_llong(&pt->items[2], 0), (float)value);
    if (i < 0) {
      fail(r, "%s", "out of memory");
      return 0;
    }
    if (pt->count > 4) {
      const float cv = daw_reader_float(&pt->items[4], 0);
      c->ex[i].curve = cv < -1.0f ? -1.0f : (cv > 1.0f ? 1.0f : cv);
    }
    const int sh = pt->count > 5
                       ? daw_env_shape_of(ctui_json_str(&pt->items[5], NULL))
                       : -1;
    c->ex[i].shape = (uint8_t)(sh < 0 ? DAW_AUTO_CURVE : sh);
  }
  return 1;
}

static int hex(char ch) {
  return ch >= '0' && ch <= '9'   ? ch - '0'
         : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10
         : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10
                                  : -1;
}

/* a clip's SysEx (m5c): [tick, the bytes as hex]; one that isn't a whole
 * message skipped */
static int clip_sysex(READER *r, DAW_CLIP *c, const CTUI_JSON *v) {
  for (int k = 0; v && v->type == CTUI_JSON_ARRAY && k < v->count; k++) {
    const CTUI_JSON *m = &v->items[k];
    const char *x = m->type == CTUI_JSON_ARRAY && m->count >= 2
                        ? ctui_json_str(&m->items[1], NULL)
                        : NULL;
    const size_t n = x ? strlen(x) : 0;
    if (!x || n % 2 || n / 2 > DAW_MIDI_SYSEX_MAX) {
      continue;
    }
    uint8_t *msg = malloc(n / 2 + 1);
    if (!msg) {
      fail(r, "%s", "out of memory");
      return 0;
    }
    size_t i = 0;
    for (; i < n / 2; i++) {
      const int hi = hex(x[2 * i]), lo = hex(x[2 * i + 1]);
      if (hi < 0 || lo < 0) {
        break;
      }
      msg[i] = (uint8_t)(hi << 4 | lo);
    }
    const int ok = i == n / 2 && daw_midi_sysex_ok(msg, i);
    if (ok && daw_clip_sysex_add(c, ctui_json_llong(&m->items[0], 0), msg,
                                 (uint32_t)i) < 0) {
      free(msg);
      fail(r, "%s", "out of memory");
      return 0;
    }
    free(msg);
  }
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
    clip_looks(c, cv);
    const CTUI_JSON *notes = ctui_json_get(cv, "notes");
    const int nn = notes && notes->type == CTUI_JSON_ARRAY ? notes->count : 0;
    /* each of the file's notes' index in the clip (-1 skipped): what
     * "expr" names them by */
    long *at = nn ? malloc((size_t)nn * sizeof *at) : NULL;
    if (nn && !at) {
      fail(r, "%s", "out of memory");
      return 0;
    }
    for (int k = 0; k < nn; k++) {
      const CTUI_JSON *n = &notes->items[k];
      at[k] = -1;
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
        free(at);
        fail(r, "%s", "out of memory");
        return 0;
      }
      at[k] = len > 0 ? (long)c->n_notes - 1 : -1;
    }
    const int ok = clip_expr(r, c, ctui_json_get(cv, "expr"), at, nn);
    free(at);
    if (!ok || !clip_ctls(r, c, ctui_json_get(cv, "ctls")) ||
        !clip_sysex(r, c, ctui_json_get(cv, "sysex"))) {
      return 0;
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

/* a MIDI track's input and monitoring (m3; none in older files: every
 * port's every channel, Auto) */
static int read_midi_in(DAW_TRACK *t, const CTUI_JSON *tv) {
  const CTUI_JSON *in = ctui_json_get(tv, "midi_in");
  const char *port = ctui_json_str(ctui_json_get(in, "port"), "");
  if (port[0] && !(t->midi_in = strdup(port))) {
    return 0;
  }
  const uint32_t ch = ctui_json_uint(ctui_json_get(in, "channel"), 0);
  t->midi_channel = (uint8_t)(ch <= 16 ? ch : 0);
  /* m7 e5a: an MPE zone and its notes' bend range (none in older files) */
  const char *mpe = ctui_json_str(ctui_json_get(in, "mpe"), "");
  t->midi_mpe = !strcmp(mpe, "lower")   ? DAW_MPE_LOWER
                : !strcmp(mpe, "upper") ? DAW_MPE_UPPER
                                        : DAW_MPE_OFF;
  const uint32_t bend = ctui_json_uint(ctui_json_get(in, "mpe_bend"), 0);
  t->mpe_bend = (uint8_t)(bend <= 96 ? bend : 0);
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
    int by_id = 0;
    if (mixer) {
      int send = ctui_json_int(ctui_json_get(ev, "send"), -1);
      if (r->take && send >= 0 && send < DAW_SENDS) {
        send = r->send_map[send] >= 0 ? r->send_map[send] : DAW_SENDS;
      }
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
      const CTUI_JSON *id = ctui_json_get(ev, "param");
      /* a placeholder's lane by the plugin's id: kept as it is, bound
       * when the plugin's scanned (a save mustn't lose it meanwhile) */
      by_id = d && !index && id && daw_device_missing(d);
      const int idx = !d ? -1
                      : index && daw_device_missing(d)
                          ? (int)ctui_json_uint(index, UINT32_MAX)
                      : by_id ? (int)ctui_json_uint(id, UINT32_MAX)
                              : daw_param_by_id(d->type, ctui_json_uint(id, 0));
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
    e->by_id = (uint8_t)by_id;
    e->off = ctui_json_bool(ctui_json_get(ev, "off"), 0);
    e->shown = ctui_json_bool(ctui_json_get(ev, "shown"), 0);
    const CTUI_JSON *pts = ctui_json_get(ev, "points");
    for (int k = 0; pts && pts->type == CTUI_JSON_ARRAY && k < pts->count;
         k++) {
      const CTUI_JSON *pt = &pts->items[k];
      if (pt->type != CTUI_JSON_ARRAY || pt->count < 2) {
        continue;
      }
      const int at = daw_env_insert(e, ctui_json_llong(&pt->items[0], 0),
                                    daw_reader_float(&pt->items[1], 0));
      if (at < 0) {
        fail(r, "%s", "out of memory");
        return 0;
      }
      if (pt->count > 2) {
        const float c = daw_reader_float(&pt->items[2], 0);
        e->points[at].curve = c < -1.0f ? -1.0f : (c > 1.0f ? 1.0f : c);
      }
      /* a shape unknown (a later version's): a curve */
      const int sh = pt->count > 3
                         ? daw_env_shape_of(ctui_json_str(&pt->items[3], NULL))
                         : -1;
      e->points[at].shape = (uint8_t)(sh < 0 ? DAW_AUTO_CURVE : sh);
    }
  }
  return 1;
}

int daw_reader_tracks(READER *r, const CTUI_JSON *v) {
  DAW_PROJECT *p = r->j.p;
  for (int i = 0; v && v->type == CTUI_JSON_ARRAY && i < v->count; i++) {
    const CTUI_JSON *tv = &v->items[i];
    if (r->take && !r->take[i]) {
      continue;
    }
    const char *kind = ctui_json_str(ctui_json_get(tv, "kind"), "midi");
    int parent = ctui_json_int(ctui_json_get(tv, "parent"), -1);
    if (r->take) { /* its group's new place, when it came too */
      parent = parent >= 0 && parent < i ? r->at_of[parent] : -1;
    }
    DAW_TRACK *t =
        daw_track_add(p, ctui_json_str(ctui_json_get(tv, "name"), ""),
                      !strcmp(kind, "group")    ? DAW_TRACK_GROUP
                      : !strcmp(kind, "audio")  ? DAW_TRACK_AUDIO
                      : !strcmp(kind, "return") ? DAW_TRACK_RETURN
                                                : DAW_TRACK_MIDI,
                      parent >= 0 && (r->take || parent < i) ? parent : -1);
    if (!t) {
      fail(r, "track %s: its group isn't one before it",
           ctui_json_str(ctui_json_get(tv, "name"), ""));
      return 0;
    }
    if (r->take) {
      if (!daw_project_grow(&r->added, &r->cap_added, r->n_added,
                            sizeof(*r->added))) {
        daw_track_detach(p, (size_t)daw_track_index(p, t));
        daw_track_free(t);
        fail(r, "%s", "out of memory");
        return 0;
      }
      r->added[r->n_added++] = t;
      r->at_of[i] = daw_track_index(p, t);
    }
    if (!map_add(&r->tracks, &r->n_tracks, &r->cap_tracks,
                 ctui_json_uint(ctui_json_get(tv, "id"), 0), t)) {
      fail(r, "%s", "out of memory");
      return 0;
    }
    /* the group's file id for now, its id once every track's read */
    t->into = t->kind == DAW_TRACK_RETURN
                  ? ctui_json_uint(ctui_json_get(tv, "into"), 0)
                  : 0;
    t->folded = t->kind == DAW_TRACK_GROUP &&
                ctui_json_bool(ctui_json_get(tv, "folded"), 0);
    t->color = daw_color_parse(ctui_json_str(ctui_json_get(tv, "color"), ""));
    const int lane_rows = ctui_json_int(ctui_json_get(tv, "lane_rows"), 0);
    t->lane_rows = lane_rows < 0 ? 0 : lane_rows > 64 ? 64 : lane_rows;
    if ((t->kind == DAW_TRACK_AUDIO && !read_input(t, tv)) ||
        (t->kind == DAW_TRACK_MIDI && !read_midi_in(t, tv))) {
      fail(r, "%s", "out of memory");
      return 0;
    }
    if (!r->preset &&
        (t->kind == DAW_TRACK_AUDIO || t->kind == DAW_TRACK_MIDI) &&
        !read_frozen(r, t, ctui_json_get(tv, "frozen"))) {
      return 0;
    }
    const CTUI_JSON *chain = ctui_json_get(tv, "chain");
    if ((chain && !daw_devjson_chain_fields(&r->j, &t->chain, chain, 0)) ||
        (!r->preset && !read_clips(r, t, ctui_json_get(tv, "clips")))) {
      return 0;
    }
    if (r->preset) {
      memset(t->chain.mixer.send, 0, sizeof t->chain.mixer.send);
    } else if (r->take) { /* its sends into p's returns */
      float send[DAW_SENDS] = {0};
      for (int k = 0; k < DAW_SENDS; k++) {
        if (r->send_map[k] >= 0) {
          send[r->send_map[k]] += t->chain.mixer.send[k];
        } else if (t->chain.mixer.send[k] > 0.0f) {
          r->dropped |= 1u << k;
        }
      }
      memcpy(t->chain.mixer.send, send, sizeof send);
    }
    if (r->preset) { /* the sound alone */
      continue;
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
  for (size_t i = 0; i < r->n_tracks; i++) { /* the returns' groups */
    DAW_TRACK *t = r->tracks[i].obj;
    if (t->into) {
      const DAW_TRACK *g = map_find(r->tracks, r->n_tracks, t->into);
      t->into = g && g->kind == DAW_TRACK_GROUP ? g->id : 0;
    }
  }
  return 1;
}

/* the sidechains' sources by the tracks' new ids */
void daw_reader_inputs(READER *r) {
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
      if (!t && r->take) {
        daw_reader_warn(
            r, "a sidechain from a track not brought is dropped%s%s\n", "", "");
      } else if (t) {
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
    const CTUI_JSON *pid = ctui_json_get(lv, "param");
    /* a placeholder's: by the plugin's id, kept for when it's scanned
     * (the lanes' by_id) */
    const int by_id = d && pid && daw_device_missing(d);
    int idx = by_id ? 0
              : d   ? daw_param_by_id(d->type, ctui_json_uint(pid, 0))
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
    const CTUI_JSON *mn = ctui_json_get(lv, "min"),
                    *mx = ctui_json_get(lv, "max");
    DAW_LEARN *l = &p->learn[p->n_learn++];
    *l = (DAW_LEARN){.kind = (uint8_t)k,
                     .channel = (uint8_t)channel,
                     .number = (uint8_t)number,
                     .by_id = (uint8_t)by_id,
                     .device = d->id};
    if (by_id) { /* clamped when it's bound (daw_control_rebind) */
      l->param = ctui_json_uint(pid, 0);
      l->min = daw_reader_float(mn, 0.0f);
      l->max = daw_reader_float(mx, 1.0f);
    } else {
      const DAW_PARAM_INFO *pi = &d->type->params[idx];
      l->param = (uint32_t)idx;
      l->min = daw_param_clamp(pi, daw_reader_float(mn, pi->min));
      l->max = daw_param_clamp(pi, daw_reader_float(mx, pi->max));
    }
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
  p->lane_zoom = ctui_json_bool(ctui_json_get(root, "lane_zoom"), 0);
  p->wave_log = ctui_json_bool(ctui_json_get(root, "wave_log"), 0);
  const double wave_zoom = ctui_json_num(ctui_json_get(root, "wave_zoom"), 0.0);
  p->wave_zoom = wave_zoom > 64.0  ? 64.0f
                 : wave_zoom > 1.0 ? (float)wave_zoom
                                   : 0.0f;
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

void daw_reader_init(READER *r, DAW_PROJECT *p, const char *dir, uint64_t head,
                     char *err, size_t errlen, char *warn, size_t warnlen) {
  *r = (READER){.dir = dir};
  r->j.p = p;
  r->j.head = head;
  r->j.err = err;
  r->j.errlen = errlen;
  r->j.warn = warnlen ? warn : NULL;
  r->j.warnlen = warnlen;
  r->j.path_in = path_in;
  r->j.state_in = state_in;
  r->j.placeholders = 1;
  r->j.built = built;
  r->j.user = r;
}

CTUI_JSON *daw_reader_root(const char *text, uint32_t *rate, char *err,
                           size_t errlen) {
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
  *rate = ctui_json_uint(ctui_json_get(root, "rate"), 0);
  if (version > VERSION || *rate < 8000 || *rate > 768000) {
    snprintf(err, errlen,
             version > VERSION ? "a project from a newer ctui-daw (version %d)"
                               : "not a rate a project plays at (%d)",
             version > VERSION ? version : (int)*rate);
    ctui_json_free(root);
    return NULL;
  }
  return root;
}

DAW_PROJECT *daw_project_parse(const char *text, const char *dir, uint64_t head,
                               char *err, size_t errlen, char *warn,
                               size_t warnlen) {
  if (warnlen) {
    warn[0] = '\0';
  }
  uint32_t rate;
  CTUI_JSON *root = daw_reader_root(text, &rate, err, errlen);
  if (!root) {
    return NULL;
  }
  DAW_PROJECT *p = daw_project_new(rate);
  READER r;
  daw_reader_init(&r, p, dir, head, err, errlen, warn, warnlen);
  int ok = p != NULL;
  if (ok) {
    p->length = ctui_json_llong(ctui_json_get(root, "length"), 0);
    const CTUI_JSON *master = ctui_json_get(root, "master");
    ok = daw_reader_tempo(&r, ctui_json_get(root, "tempo")) &&
         daw_reader_tracks(&r, ctui_json_get(root, "tracks")) &&
         (!master || daw_devjson_chain_fields(&r.j, &p->master, master, 0)) &&
         read_learn(&r, ctui_json_get(root, "learn")) &&
         read_markers(&r, ctui_json_get(root, "markers")) &&
         read_clock(&r, ctui_json_get(root, "midi_clock")) &&
         read_info(&r, ctui_json_get(root, "info"));
  } else {
    snprintf(err, errlen, "out of memory");
  }
  if (ok) {
    daw_reader_inputs(&r);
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
