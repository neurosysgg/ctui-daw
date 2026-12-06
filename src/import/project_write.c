#define _POSIX_C_SOURCE 200809L

#include "project.h"
#include "project_internal.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "devjson.h"
#include "engine/automation.h"
#include "engine/hash.h"
#include "engine/scale.h"
#include "files.h"
#include "preset.h"

const DAW_CLIP_FX_NAME DAW_CLIP_FX[DAW_CLIP_FX_N] = {
    {DAW_CLIP_REVERSE, "reverse"},     {DAW_CLIP_INVERT, "invert"},
    {DAW_CLIP_SWAP, "swap"},           {DAW_CLIP_MONO, "mono"},
    {DAW_CLIP_NORMALIZE, "normalize"},
};

static void indent(CTUI_BUF *b, int depth) {
  ctui_buf_printf(b, "\n%*s", depth * 2, "");
}

/* path below dir ("dir/samples/a.wav" -> "samples/a.wav"); NULL if it
 * isn't */
static const char *below(const char *dir, const char *path) {
  size_t n = dir ? strlen(dir) : 0;
  while (n > 1 && dir[n - 1] == '/') {
    n--;
  }
  return n && !strncmp(path, dir, n) && path[n] == '/' ? path + n + 1 : NULL;
}

/* --- writing ----------------------------------------------------------- */

typedef struct {
  char *src, *rel;
} COPIED;

typedef struct {
  DAW_DEVJSON j;
  const DAW_PROJECT *p;
  const char *dir;
  char *err;
  size_t errlen;
  int failed;
  COPIED *copied;
  size_t n_copied, cap_copied;
  /* the devices' ids as written, in order: the file's id is the place
   * + 1 (a track's its index + 1), so the same project writes the same
   * text whatever ids this process gave it */
  uint32_t *ids;
  size_t n_ids, cap_ids;
  /* a track preset: the project's tracks in it, by index; NULL all */
  const unsigned char *take;
} WRITER;

/* name with "-n" before its extension ("kick.wav" -> "kick-2.wav") */
static void numbered(char *out, size_t cap, const char *name, int n) {
  const char *dot = strrchr(name, '.');
  if (n < 2) {
    snprintf(out, cap, "%s", name);
  } else if (dot && dot != name) {
    snprintf(out, cap, "%.*s-%d%s", (int)(dot - name), name, n, dot);
  } else {
    snprintf(out, cap, "%s-%d", name, n);
  }
}

/* src's place in the saved folder remembered; what's written (src when
 * out of memory: failed) */
static const char *copied(WRITER *w, const char *src, const char *rel) {
  if (w->n_copied == w->cap_copied) {
    size_t cap = w->cap_copied ? w->cap_copied * 2 : 8;
    COPIED *a = realloc(w->copied, cap * sizeof(*a));
    if (!a) {
      snprintf(w->err, w->errlen, "out of memory");
      w->failed = 1;
      return src;
    }
    w->copied = a;
    w->cap_copied = cap;
  }
  COPIED *c = &w->copied[w->n_copied];
  c->src = strdup(src);
  c->rel = strdup(rel);
  if (!c->src || !c->rel) {
    free(c->src);
    free(c->rel);
    snprintf(w->err, w->errlen, "out of memory");
    w->failed = 1;
    return src;
  }
  w->n_copied++;
  return c->rel;
}

/* a single file the project plays, in the folder's samples/: copied
 * there once a save (a file of the same name and other bytes there
 * already: "-2", "-3", ...); the path it's written as */
static const char *collect_in(WRITER *w, const char *src, const char *sub) {
  if (!w->dir || w->failed) {
    return src;
  }
  const char *in = below(w->dir, src);
  if (in) {
    return in;
  }
  for (size_t i = 0; i < w->n_copied; i++) {
    if (!strcmp(w->copied[i].src, src)) {
      return w->copied[i].rel;
    }
  }
  struct stat gone;
  if (stat(src, &gone)) { /* nothing to copy: it stays named, from anywhere */
    char cwd[3000], whole[4096];
    if (src[0] == '/' || !getcwd(cwd, sizeof cwd)) {
      return src;
    }
    snprintf(whole, sizeof whole, "%s/%.1000s", cwd, src);
    return copied(w, src, whole);
  }
  const char *base = strrchr(src, '/');
  base = base ? base + 1 : src;
  char folder[4096], rel[1024], dst[4096 + 1024];
  snprintf(folder, sizeof folder, "%s/%s", w->dir, sub);
  if (!daw_file_mkdirs(folder)) {
    snprintf(w->err, w->errlen, "%s: %s", folder, strerror(errno));
    w->failed = 1;
    return src;
  }
  for (int n = 1;; n++) {
    char name[512];
    numbered(name, sizeof name, base, n);
    snprintf(rel, sizeof rel, "%s/%s", sub, name);
    snprintf(dst, sizeof dst, "%s/%s", w->dir, rel);
    struct stat st;
    if (stat(dst, &st)) {
      if (!daw_file_copy(src, dst, w->err, w->errlen)) {
        w->failed = 1;
        return src;
      }
      break;
    }
    if (daw_file_same(src, dst)) {
      break;
    }
  }
  return copied(w, src, rel);
}

static const char *collect(WRITER *w, const char *src) {
  return collect_in(w, src, SAMPLES);
}

/* a device's sample (a convolver's response) into the project's folder,
 * as a sampler's file is; one that didn't load (no frames) as it was */
static const char *sample_out(DAW_DEVJSON *j, const DAW_SAMPLE *smp, char *buf,
                              size_t cap) {
  WRITER *w = j->user;
  (void)buf;
  (void)cap;
  if (smp->frame_count) {
    return collect(w, smp->path);
  }
  const char *in = below(w->dir, smp->path);
  return in ? in : smp->path;
}

static const char *path_out(DAW_DEVJSON *j, const DAW_KEYMAP *k, char *buf,
                            size_t cap) {
  WRITER *w = j->user;
  (void)buf;
  (void)cap;
  if (k->source == DAW_KEYMAP_FILE || k->source == DAW_KEYMAP_PAD) {
    return collect(w, k->path);
  }
  const char *in = below(w->dir, k->path);
  return in ? in : k->path;
}

/* a plugin's state written as PLUGINS/<its bytes' FNV-1a>.vst3state:
 * the same state the same file, whatever else the folder holds (a
 * placeholder's); without a folder, inline */
static const char *state_out(DAW_DEVJSON *j, const DAW_DEVICE *d,
                             const void *st, size_t len, char *buf,
                             size_t cap) {
  WRITER *w = j->user;
  (void)d;
  if (!w->dir || w->failed) {
    return NULL;
  }
  const uint64_t h = daw_fnv(DAW_FNV_BASIS, st, len);
  char folder[4096], file[4096 + 64];
  snprintf(folder, sizeof folder, "%s/%s", w->dir, PLUGINS);
  snprintf(buf, cap, "%s/%016" PRIx64 "%s", PLUGINS, h, STATE_EXT);
  snprintf(file, sizeof file, "%s/%s", w->dir, buf);
  if (!daw_file_mkdirs(folder)) {
    snprintf(w->err, w->errlen, "%s: %s", folder, strerror(errno));
    w->failed = 1;
  } else if (!daw_file_write(file, st, len, w->err, w->errlen)) {
    w->failed = 1;
  }
  return buf;
}

int daw_project_grow(void *arr, size_t *cap, size_t n, size_t elem) {
  if (n < *cap) {
    return 1;
  }
  size_t c = *cap ? *cap * 2 : 16;
  void *a = realloc(*(void **)arr, c * elem);
  if (!a) {
    return 0;
  }
  *(void **)arr = a;
  *cap = c;
  return 1;
}

/* the file's id of the device with id (0: not written) */
static uint32_t file_device(const WRITER *w, uint32_t id) {
  for (size_t i = 0; i < w->n_ids; i++) {
    if (w->ids[i] == id) {
      return (uint32_t)i + 1;
    }
  }
  return 0;
}

/* the file's id of the track with id (0: none) */
static uint32_t file_track(const WRITER *w, uint32_t id) {
  for (size_t i = 0; i < w->p->n_tracks; i++) {
    if (w->p->tracks[i]->id == id) {
      return !w->take || w->take[i] ? (uint32_t)i + 1 : 0;
    }
  }
  return 0;
}

static void extra(DAW_DEVJSON *j, CTUI_BUF *b, const DAW_DEVICE *d, int in) {
  WRITER *w = j->user;
  if (!daw_project_grow(&w->ids, &w->cap_ids, w->n_ids, sizeof(*w->ids))) {
    snprintf(w->err, w->errlen, "out of memory");
    w->failed = 1;
    return;
  }
  w->ids[w->n_ids++] = d->id;
  ctui_buf_printf(b, ",");
  indent(b, in + 1);
  ctui_buf_printf(b, "\"id\": %zu", w->n_ids);
  const DAW_SAMPLE *s = daw_project_is_voice(d->type) ? d->data : NULL;
  if (s && s->path) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"sample\": ");
    ctui_json_quote(b, collect(w, s->path));
  }
  const DAW_PLUGIN *pl = daw_project_is_missing(d->type) ? d->data : NULL;
  if (pl) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"plugin\": {\"format\": ");
    ctui_json_quote(b, pl->format);
    ctui_buf_printf(b, ", \"name\": ");
    ctui_json_quote(b, pl->name);
    ctui_buf_printf(b, ", \"vendor\": ");
    ctui_json_quote(b, pl->vendor);
    ctui_buf_printf(b, ", \"id\": ");
    ctui_json_quote(b, pl->id);
    if (pl->state) {
      ctui_buf_printf(b, ", \"state\": ");
      ctui_json_quote(b, collect_in(w, pl->state, PLUGINS));
    }
    ctui_buf_printf(b, "}");
    if (pl->configured) { /* its knobs, by the plugin's ids (devjson's) */
      ctui_buf_printf(b, ",");
      indent(b, in + 1);
      ctui_buf_printf(b, "\"shown\": [");
      for (size_t i = 0; i < pl->n_shown; i++) {
        ctui_buf_printf(b, "%s%" PRIu32, i ? ", " : "", pl->shown[i]);
      }
      ctui_buf_add(b, "]", 1);
    }
  }
  int any = 0;
  for (uint32_t bus = 0; bus < DAW_MAX_BUSES; bus++) {
    const DAW_ROUTE *r = &d->input[bus];
    const uint32_t from = r->track ? file_track(w, r->track) : 0;
    if (!from || r->tap > DAW_TAP_POST_MIXER) {
      continue;
    }
    if (!any++) {
      ctui_buf_printf(b, ",");
      indent(b, in + 1);
      ctui_buf_printf(b, "\"inputs\": [");
    } else {
      ctui_buf_printf(b, ", ");
    }
    ctui_buf_printf(
        b, "{\"bus\": %" PRIu32 ", \"track\": %" PRIu32 ", \"tap\": \"%s\"}",
        bus, from, TAPS[r->tap]);
  }
  if (any) {
    ctui_buf_printf(b, "]");
  }
  /* a rack's modulators' notes from another track (d13b) */
  const uint32_t nf = d->notes_from ? file_track(w, d->notes_from) : 0;
  if (nf) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"notes_from\": %" PRIu32, nf);
  }
}

static void clip(WRITER *w, CTUI_BUF *b, const DAW_CLIP *c, int in) {
  ctui_buf_printf(b, "{\"start\": %" PRId64 ", \"length\": %" PRId64 ",",
                  c->start, c->length);
  if (c->muted) { /* only when it is: older files' text unchanged */
    ctui_buf_printf(b, " \"muted\": true,");
  }
  if (c->name[0]) {
    ctui_buf_printf(b, " \"name\": ");
    ctui_json_quote(b, c->name);
    ctui_buf_printf(b, ",");
  }
  if (c->color & DAW_COLOR_SET) {
    ctui_buf_printf(b, " \"color\": \"#%06" PRIx32 "\",", c->color & 0xffffffu);
  }
  indent(b, in + 1);
  if (c->sample) {
    /* an audio clip: its sample collected, where it plays from, how */
    ctui_buf_printf(b, "\"sample\": ");
    ctui_json_quote(b, collect(w, c->sample->path));
    ctui_buf_printf(b, ", \"offset\": %" PRId64 ", \"gain\": ", c->offset);
    daw_devjson_number(b, c->gain);
    ctui_buf_printf(b, ", \"fade_in\": %" PRId64 ", \"fade_out\": %" PRId64,
                    c->fade_in, c->fade_out);
    if (c->curve_in != 0.0f) { /* the fades' curves, when not linear */
      ctui_buf_printf(b, ", \"curve_in\": ");
      daw_devjson_number(b, c->curve_in);
    }
    if (c->curve_out != 0.0f) {
      ctui_buf_printf(b, ", \"curve_out\": ");
      daw_devjson_number(b, c->curve_out);
    }
    if (c->tonal) { /* its pitch kept warped (se3) */
      ctui_buf_printf(b, ", \"tonal\": true");
    }
    if (c->transpose) { /* cents; its formants kept */
      ctui_buf_printf(b, ", \"transpose\": %" PRId32 "%s", c->transpose,
                      c->formants ? ", \"formants\": true" : "");
    }
    if (c->bpm_milli) { /* warped (d7): its audio's tempo, thousandths */
      ctui_buf_printf(b, ", \"warp\": %s, \"bpm_milli\": %" PRIu32,
                      c->warp ? "true" : "false", c->bpm_milli);
    }
    if (c->n_markers) { /* its warp markers (d7b): [tick, frame] each */
      ctui_buf_printf(b, ", \"markers\": [");
      for (size_t i = 0; i < c->n_markers; i++) {
        ctui_buf_printf(b, "%s[%" PRId64 ", %" PRId64 "]", i ? ", " : "",
                        c->markers[i].tick, c->markers[i].frame);
      }
      ctui_buf_printf(b, "]");
    }
    /* only what's on: older files' text unchanged */
    for (size_t i = 0; i < DAW_CLIP_FX_N; i++) {
      if (c->fx & DAW_CLIP_FX[i].flag) {
        ctui_buf_printf(b, ", \"%s\": true", DAW_CLIP_FX[i].key);
      }
    }
    ctui_buf_printf(b, "}");
    return;
  }
  ctui_buf_printf(b, "\"notes\": [");
  for (size_t i = 0; i < c->n_notes; i++) {
    const DAW_NOTE *n = &c->notes[i];
    indent(b, in + 2);
    ctui_buf_printf(b, "[%" PRId64 ", %" PRId64 ", %u, ", n->start, n->length,
                    n->pitch);
    daw_devjson_number(b, n->velocity);
    ctui_buf_printf(b, "]%s", i + 1 < c->n_notes ? "," : "");
  }
  if (c->n_notes) {
    indent(b, in + 1);
  }
  ctui_buf_printf(b, "]");
  /* its controller lanes (m2): only when it has some, older files' text
   * unchanged */
  if (c->n_ctls) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"ctls\": [");
  }
  for (size_t i = 0; i < c->n_ctls; i++) {
    const DAW_CLIP_CTL *k = &c->ctls[i];
    indent(b, in + 2);
    ctui_buf_printf(b, "[\"%s\", %u, %" PRId64 ", ",
                    daw_clip_ctl_kind_id(k->kind), (unsigned)k->number,
                    k->tick);
    daw_devjson_number(b, k->value);
    if (k->curve != 0.0f || k->shape != DAW_AUTO_CURVE) {
      ctui_buf_printf(b, ", ");
      daw_devjson_number(b, k->curve);
    }
    if (k->shape != DAW_AUTO_CURVE) {
      ctui_buf_printf(b, ", \"%s\"", daw_env_shape_id(k->shape));
    }
    ctui_buf_printf(b, "]%s", i + 1 < c->n_ctls ? "," : "");
  }
  if (c->n_ctls) {
    indent(b, in + 1);
    ctui_buf_printf(b, "]");
  }
  /* its notes' expressions (m7): [note, dimension, tick, value, curve,
   * shape], the note its index in "notes"; only when it has some */
  int ex = 0;
  for (size_t i = 0; i < c->n_notes; i++) {
    size_t first;
    for (uint8_t d = 0; c->notes[i].ex && d < DAW_EXPRS; d++) {
      const size_t n = daw_note_ex_lane(c, c->notes[i].ex, d, &first);
      for (size_t j = 0; j < n; j++) {
        const DAW_NOTE_EXPR *k = &c->ex[first + j];
        ctui_buf_printf(b, ",");
        if (++ex == 1) {
          indent(b, in + 1);
          ctui_buf_printf(b, "\"expr\": [");
        }
        indent(b, in + 2);
        ctui_buf_printf(b, "[%zu, \"%s\", %" PRId64 ", ", i, daw_expr_id(d),
                        k->tick);
        daw_devjson_number(b, k->value);
        if (k->curve != 0.0f || k->shape != DAW_AUTO_CURVE) {
          ctui_buf_printf(b, ", ");
          daw_devjson_number(b, k->curve);
        }
        if (k->shape != DAW_AUTO_CURVE) {
          ctui_buf_printf(b, ", \"%s\"", daw_env_shape_id(k->shape));
        }
        ctui_buf_printf(b, "]");
      }
    }
  }
  if (ex) {
    indent(b, in + 1);
    ctui_buf_printf(b, "]");
  }
  /* its SysEx (m5c): [tick, the bytes as hex], only when it has some */
  if (c->n_sysex) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"sysex\": [");
  }
  for (size_t i = 0; i < c->n_sysex; i++) {
    const uint8_t *m = daw_clip_sysex_bytes(c, i);
    indent(b, in + 2);
    ctui_buf_printf(b, "[%" PRId64 ", \"", c->sysex[i].tick);
    for (uint32_t k = 0; k < c->sysex[i].len; k++) {
      ctui_buf_printf(b, "%02X", m[k]);
    }
    ctui_buf_printf(b, "\"]%s", i + 1 < c->n_sysex ? "," : "");
  }
  if (c->n_sysex) {
    indent(b, in + 1);
    ctui_buf_printf(b, "]");
  }
  indent(b, in);
  ctui_buf_printf(b, "}");
}

/* t's clips: "clips": [...] */
static void clips(WRITER *w, CTUI_BUF *b, const DAW_TRACK *t, int in) {
  ctui_buf_printf(b, "\"clips\": [");
  for (size_t i = 0; i < t->n_clips; i++) {
    indent(b, in + 1);
    clip(w, b, t->clips[i], in + 1);
    ctui_buf_printf(b, "%s", i + 1 < t->n_clips ? "," : "");
  }
  if (t->n_clips) {
    indent(b, in);
  }
  ctui_buf_printf(b, "]");
}

/* its automation lanes with points (d5c): a device's parameter (the
 * file's ids; a placeholder's by its index) or its mixer's, overridden,
 * shown, the points [tick, value 0..1, curve, shape] */
static void automation(WRITER *w, CTUI_BUF *b, const DAW_TRACK *t, int in) {
  static const char *const MIXER[] = {"volume", "pan", "send"};
  int n = 0;
  for (size_t i = 0; i < t->n_envs; i++) {
    const DAW_ENVELOPE *e = t->envs[i];
    DAW_DEVICE *d;
    const DAW_PARAM_INFO *pi = daw_env_info(w->p, t, e, &d);
    /* a placeholder's (its plugin not here yet): by the parameter's index
     * (an import's) or its id (a file's), kept for when it loads */
    if (!pi && e->kind == DAW_AUTO_DEVICE) {
      d = daw_project_device((DAW_PROJECT *)w->p, e->device);
      d = d && daw_device_missing(d) ? d : NULL;
    }
    const uint32_t fid = d ? file_device(w, d->id) : 0;
    if (!e->n_points || (!pi && !d) || (e->kind == DAW_AUTO_DEVICE && !fid)) {
      continue; /* empty, or its device gone */
    }
    ctui_buf_printf(b, ",");
    if (n++ == 0) {
      indent(b, in);
      ctui_buf_printf(b, "\"automation\": [");
    }
    indent(b, in + 1);
    if (e->kind == DAW_AUTO_MIXER) {
      const uint32_t k = e->param < DAW_MIXER_SEND ? e->param : DAW_MIXER_SEND;
      ctui_buf_printf(b, "{\"mixer\": \"%s\"", MIXER[k]);
      if (k == DAW_MIXER_SEND) {
        ctui_buf_printf(b, ", \"send\": %" PRIu32, e->param - DAW_MIXER_SEND);
      }
    } else if (pi || e->by_id) { /* by_id: a placeholder's, as it came */
      ctui_buf_printf(b, "{\"device\": %" PRIu32 ", \"param\": %" PRIu32, fid,
                      e->by_id ? e->param : pi->id);
    } else {
      ctui_buf_printf(b, "{\"device\": %" PRIu32 ", \"index\": %" PRIu32, fid,
                      e->param);
    }
    ctui_buf_printf(b, "%s%s, \"points\": [", e->off ? ", \"off\": true" : "",
                    e->shown ? ", \"shown\": true" : "");
    for (size_t j = 0; j < e->n_points; j++) {
      const DAW_AUTO_POINT *pt = &e->points[j];
      ctui_buf_printf(b, "%s[%" PRId64 ", ", j ? ", " : "", pt->tick);
      daw_devjson_number(b, pt->value);
      if (pt->curve != 0.0f || pt->shape != DAW_AUTO_CURVE) {
        ctui_buf_printf(b, ", ");
        daw_devjson_number(b, pt->curve);
      }
      if (pt->shape != DAW_AUTO_CURVE) {
        ctui_buf_printf(b, ", \"%s\"", daw_env_shape_id(pt->shape));
      }
      ctui_buf_printf(b, "]");
    }
    ctui_buf_printf(b, "]}");
  }
  if (n) {
    indent(b, in);
    ctui_buf_printf(b, "]");
  }
}

/* a track preset's sends, by the returns' names */
static void sends_by_name(WRITER *w, CTUI_BUF *b, const DAW_TRACK *t, int in) {
  int n = 0;
  for (int k = 0; k < daw_project_returns(w->p); k++) {
    if (t->chain.mixer.send[k] > 0.0f) {
      ctui_buf_printf(b, "%s", n++ ? ", " : ",");
      if (n == 1) {
        indent(b, in);
        ctui_buf_printf(b, "\"sends\": {");
      }
      ctui_json_quote(b, w->p->tracks[daw_return_track(w->p, k)]->name);
      ctui_buf_printf(b, ": ");
      daw_devjson_number(b, t->chain.mixer.send[k]);
    }
  }
  if (n) {
    ctui_buf_printf(b, "}");
  }
}

static void track(WRITER *w, CTUI_BUF *b, const DAW_TRACK *t, int in) {
  ctui_buf_printf(b, "{\"id\": %" PRIu32 ", \"name\": ", file_track(w, t->id));
  ctui_json_quote(b, t->name);
  int parent = t->parent;
  if (w->take) { /* its group's place among the preset's */
    int at = 0;
    for (int i = 0; i < t->parent; i++) {
      at += w->take[i];
    }
    parent = parent >= 0 && w->take[parent] ? at : -1;
  }
  ctui_buf_printf(b, ", \"kind\": \"%s\", \"parent\": %d,%s",
                  t->kind == DAW_TRACK_GROUP    ? "group"
                  : t->kind == DAW_TRACK_AUDIO  ? "audio"
                  : t->kind == DAW_TRACK_RETURN ? "return"
                                                : "midi",
                  parent, t->folded ? " \"folded\": true," : "");
  if (t->color & DAW_COLOR_SET) {
    ctui_buf_printf(b, " \"color\": \"#%06" PRIx32 "\",", t->color & 0xffffffu);
  }
  if (t->lane_rows) {
    ctui_buf_printf(b, " \"lane_rows\": %d,", t->lane_rows);
  }
  /* a return into a group: the group's file id (none outside a preset's) */
  const uint32_t into =
      t->kind == DAW_TRACK_RETURN && t->into ? file_track(w, t->into) : 0;
  if (into) {
    ctui_buf_printf(b, " \"into\": %" PRIu32 ",", into);
  }
  if (t->kind == DAW_TRACK_AUDIO) {
    static const char *const MONITOR[] = {"auto", "in", "off"};
    indent(b, in + 1);
    ctui_buf_printf(b, "\"input\": ");
    if (t->input.source) {
      ctui_buf_printf(b, "{\"source\": ");
      ctui_json_quote(b, t->input.source);
      ctui_buf_printf(b,
                      ", \"channel\": %" PRIu32 ", \"channels\": %" PRIu32 "}",
                      t->input.channel, t->input.channels);
    } else {
      ctui_buf_printf(b, "null");
    }
    ctui_buf_printf(b, ", \"monitor\": \"%s\",%s", MONITOR[t->monitor],
                    t->arm && !w->take ? " \"arm\": true," : "");
  } else if (t->kind == DAW_TRACK_MIDI) {
    /* m3: its input when not every port's every channel, its monitoring
     * when not Auto */
    static const char *const MONITOR[] = {"auto", "in", "off"};
    if (t->midi_in || t->midi_channel || t->midi_mpe) {
      indent(b, in + 1);
      ctui_buf_printf(b, "\"midi_in\": {\"port\": ");
      if (t->midi_in) {
        ctui_json_quote(b, t->midi_in);
      } else {
        ctui_buf_printf(b, "null");
      }
      ctui_buf_printf(b, ", \"channel\": %u", t->midi_channel);
      if (t->midi_mpe == DAW_MPE_LOWER || t->midi_mpe == DAW_MPE_UPPER) {
        ctui_buf_printf(b, ", \"mpe\": \"%s\"",
                        t->midi_mpe == DAW_MPE_UPPER ? "upper" : "lower");
      }
      if (t->mpe_bend) {
        ctui_buf_printf(b, ", \"mpe_bend\": %u", t->mpe_bend);
      }
      ctui_buf_printf(b, "},");
    }
    if (t->monitor != DAW_MONITOR_AUTO) {
      ctui_buf_printf(b, " \"monitor\": \"%s\",", MONITOR[t->monitor]);
    }
    if (t->arm && !w->take) {
      ctui_buf_printf(b, " \"arm\": true,");
    }
  } else if (t->arm && !w->take) {
    ctui_buf_printf(b, " \"arm\": true,");
  }
  if (t->frozen && !w->take) { /* d9e: its file collected, its length */
    indent(b, in + 1);
    ctui_buf_printf(b, "\"frozen\": {\"sample\": ");
    ctui_json_quote(b, collect(w, t->frozen->path));
    ctui_buf_printf(b, ", \"frames\": %" PRId64 "},", t->frozen_frames);
  }
  indent(b, in + 1);
  ctui_buf_printf(b, "\"chain\": ");
  daw_devjson_chain(&w->j, b, &t->chain, in + 1);
  if (w->take) { /* the sound: no clips, takes or automation */
    sends_by_name(w, b, t, in + 1);
    indent(b, in);
    ctui_buf_printf(b, "}");
    return;
  }
  ctui_buf_printf(b, ",");
  indent(b, in + 1);
  clips(w, b, t, in + 1);
  /* its take lanes (d4d) */
  if (t->n_takes) {
    ctui_buf_printf(b, ",");
    indent(b, in + 1);
    ctui_buf_printf(b, "\"takes_shown\": %s, \"takes\": [",
                    t->takes_shown ? "true" : "false");
    for (size_t k = 0; k < t->n_takes; k++) {
      indent(b, in + 2);
      ctui_buf_printf(b, "{\"name\": ");
      ctui_json_quote(b, t->takes[k]->name);
      ctui_buf_printf(b, ",");
      indent(b, in + 3);
      clips(w, b, t->takes[k], in + 3);
      indent(b, in + 2);
      ctui_buf_printf(b, "}%s", k + 1 < t->n_takes ? "," : "");
    }
    indent(b, in + 1);
    ctui_buf_printf(b, "]");
  }
  automation(w, b, t, in + 1);
  indent(b, in);
  ctui_buf_printf(b, "}");
}

static void learn(WRITER *w, CTUI_BUF *b, const DAW_LEARN *l, int *n_out) {
  DAW_DEVICE *d = daw_project_device((DAW_PROJECT *)w->p, l->device);
  const uint32_t id = file_device(w, l->device);
  /* by_id: a placeholder's, the plugin's id as it came */
  if (!d || !id || l->kind > DAW_LEARN_NOTE ||
      (l->by_id ? !daw_type_missing(d->type) : l->param >= d->type->n_params)) {
    return;
  }
  ctui_buf_printf(b, "%s", (*n_out)++ ? "," : "");
  indent(b, 2);
  ctui_buf_printf(b,
                  "{\"kind\": \"%s\", \"channel\": %u, \"number\": %u, "
                  "\"device\": %" PRIu32 ", \"param\": %" PRIu32 ", \"min\": ",
                  LEARN_KINDS[l->kind], l->channel, l->number, id,
                  l->by_id ? l->param : d->type->params[l->param].id);
  daw_devjson_number(b, l->min);
  ctui_buf_printf(b, ", \"max\": ");
  daw_devjson_number(b, l->max);
  ctui_buf_printf(b, "}");
}

int daw_track_preset_save(const DAW_PROJECT *p, const size_t *which, size_t n,
                          const char *dir, const char *name, char *path,
                          size_t cap, char *err, size_t errlen) {
  if (!daw_preset_path(dir, "tracks", name, path, cap, err, errlen)) {
    return 0;
  }
  char *text = daw_track_preset_text(p, which, n, err, errlen);
  const int ok = text && daw_file_put(path, text, err, errlen);
  free(text);
  return ok;
}

static void writer_init(WRITER *w, const DAW_PROJECT *p, const char *dir,
                        char *err, size_t errlen) {
  *w = (WRITER){.p = p, .dir = dir, .err = err, .errlen = errlen};
  w->j.extra = extra;
  w->j.path_out = path_out;
  w->j.sample_out = sample_out;
  w->j.state_out = state_out;
  w->j.user = w;
}

/* b's text, w let go; NULL with the reason in err */
static char *writer_done(WRITER *w, CTUI_BUF *b, char *err, size_t errlen) {
  for (size_t i = 0; i < w->n_copied; i++) {
    free(w->copied[i].src);
    free(w->copied[i].rel);
  }
  free(w->copied);
  free(w->ids);
  if (w->failed || !b->s) {
    if (!w->failed) {
      snprintf(err, errlen, "out of memory");
    }
    free(b->s);
    return NULL;
  }
  return b->s;
}

char *daw_track_preset_text(const DAW_PROJECT *p, const size_t *which, size_t n,
                            char *err, size_t errlen) {
  unsigned char *take = calloc(p->n_tracks + 1, 1);
  if (!take) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  for (size_t i = 0; i < n; i++) {
    if (which[i] < p->n_tracks) {
      take[which[i]] = 1;
    }
  }
  CTUI_BUF b = {0};
  ctui_buf_printf(&b,
                  "{\n  \"ctui-daw\": \"%s\",\n  \"version\": %d,\n"
                  "  \"tracks\": [",
                  DAW_TRACK_PRESET_FORMAT, VERSION);
  int any = 0;
  for (size_t i = 0; i < p->n_tracks; i++) {
    const int parent = p->tracks[i]->parent;
    take[i] |= parent >= 0 && take[parent]; /* a group's its tracks */
  }
  WRITER w;
  writer_init(&w, p, NULL, err, errlen);
  w.take = take;
  for (size_t i = 0; i < p->n_tracks; i++) {
    if (take[i]) {
      ctui_buf_printf(&b, "%s", any++ ? "," : "");
      indent(&b, 2);
      track(&w, &b, p->tracks[i], 2);
    }
  }
  ctui_buf_printf(&b, "\n  ]\n}\n");
  free(take);
  return writer_done(&w, &b, err, errlen);
}

char *daw_project_text(const DAW_PROJECT *p, const char *dir, char *err,
                       size_t errlen) {
  WRITER w;
  writer_init(&w, p, dir, err, errlen);
  CTUI_BUF b = {0};
  ctui_buf_printf(&b,
                  "{\n  \"ctui-daw\": \"%s\",\n  \"version\": %d,\n"
                  "  \"rate\": %" PRIu32 ",\n  \"length\": %" PRId64 ",\n"
                  "  \"tempo\": [",
                  FORMAT, VERSION, p->rate, p->length);
  /* the points: a ramp's steps are the map's own */
  for (const DAW_TEMPO_SEG *s = p->tempo.segs, *next; s; s = next) {
    next = daw_tempo_map_next(&p->tempo, s);
    indent(&b, 2);
    ctui_buf_printf(&b,
                    "{\"tick\": %" PRId64 ", \"num\": \"%" PRIu64
                    "\", \"den\": \"%" PRIu64 "\", \"beats\": %" PRIu32,
                    s->tick, s->rate.num, s->rate.den, s->beats_per_bar);
    if (s->beat_unit && s->beat_unit != 4) {
      ctui_buf_printf(&b, ", \"unit\": %" PRIu32, s->beat_unit);
    }
    if (s->ramp) {
      ctui_buf_printf(&b, ", \"ramp\": true");
    }
    ctui_buf_printf(&b, "}%s", next ? "," : "");
  }
  ctui_buf_printf(&b, "\n  ],");
  if (p->n_markers) {
    ctui_buf_printf(&b, "\n  \"markers\": [");
    for (size_t i = 0; i < p->n_markers; i++) {
      indent(&b, 2);
      ctui_buf_printf(&b,
                      "{\"tick\": %" PRId64 ", \"name\": ", p->markers[i].tick);
      ctui_json_quote(&b, p->markers[i].name);
      ctui_buf_printf(&b, "}%s", i + 1 < p->n_markers ? "," : "");
    }
    ctui_buf_printf(&b, "\n  ],");
  }
  int infos = 0;
  for (int i = 0; i < DAW_INFO_FIELDS; i++) {
    if (p->info[i]) {
      ctui_buf_printf(&b, "%s\"%s\": ", infos++ ? ", " : "\n  \"info\": {",
                      daw_info_key((DAW_INFO)i));
      ctui_json_quote(&b, p->info[i]);
    }
  }
  if (infos) {
    ctui_buf_printf(&b, "},");
  }
  if (p->key_scale || p->key_lock) {
    ctui_buf_printf(
        &b,
        "\n  \"key\": {\"root\": \"%s\", \"scale\": \"%s\", "
        "\"lock\": %s},",
        daw_key_name(p->key_root),
        daw_scales[p->key_scale > 0 && p->key_scale < DAW_SCALES ? p->key_scale
                                                                 : 0]
            .name,
        p->key_lock ? "true" : "false");
  }
  const DAW_GRIDSET def = {0, 2, 0, 1};
  if (memcmp(&p->grid_arrange, &def, sizeof def) ||
      memcmp(&p->grid_roll, &def, sizeof def)) {
    const DAW_GRIDSET *g[2] = {&p->grid_arrange, &p->grid_roll};
    ctui_buf_printf(&b, "\n  \"grids\": {");
    for (int k = 0; k < 2; k++) {
      ctui_buf_printf(&b,
                      "\"%s\": {\"fixed\": %d, \"width\": %d, \"triplet\": "
                      "%s, \"snap\": %s}%s",
                      k ? "roll" : "arrange", g[k]->fixed, g[k]->width,
                      g[k]->triplet ? "true" : "false",
                      g[k]->snap ? "true" : "false", k ? "" : ", ");
    }
    ctui_buf_printf(&b, "},");
  }
  if (p->lane_zoom) {
    ctui_buf_printf(&b, "\n  \"lane_zoom\": true,");
  }
  if (p->wave_log) {
    ctui_buf_printf(&b, "\n  \"wave_log\": true,");
  }
  if (p->wave_zoom > 1.0f) {
    ctui_buf_printf(&b, "\n  \"wave_zoom\": %.3f,", (double)p->wave_zoom);
  }
  if (p->tempo_lane) {
    ctui_buf_printf(&b, "\n  \"tempo_lane\": true,");
  }
  if (p->loop[1] > p->loop[0]) {
    ctui_buf_printf(&b,
                    "\n  \"loop\": {\"start\": %" PRId64 ", \"end\": %" PRId64
                    ", \"on\": %s},",
                    p->loop[0], p->loop[1], p->looping ? "true" : "false");
  }
  if (p->reduced_latency) {
    ctui_buf_printf(&b, "\n  \"reduced_latency_monitoring\": true,");
  }
  if (p->freeze_tail_ms) {
    ctui_buf_printf(&b, "\n  \"freeze_tail_ms\": %" PRIu32 ",",
                    p->freeze_tail_ms);
  }
  if (p->n_clock_ports) {
    ctui_buf_printf(&b, "\n  \"midi_clock\": [");
    for (size_t i = 0; i < p->n_clock_ports; i++) {
      ctui_buf_printf(&b, i ? ", " : "");
      ctui_json_quote(&b, p->clock_ports[i]);
    }
    ctui_buf_printf(&b, "],");
  }
  ctui_buf_printf(&b, "\n  \"tracks\": [");
  for (size_t i = 0; i < p->n_tracks; i++) {
    indent(&b, 2);
    track(&w, &b, p->tracks[i], 2);
    ctui_buf_printf(&b, "%s", i + 1 < p->n_tracks ? "," : "");
  }
  ctui_buf_printf(&b, "%s],\n  \"master\": ", p->n_tracks ? "\n  " : "");
  daw_devjson_chain(&w.j, &b, &p->master, 1);
  ctui_buf_printf(&b, ",\n  \"learn\": [");
  int n_learn = 0;
  for (size_t i = 0; i < p->n_learn; i++) {
    learn(&w, &b, &p->learn[i], &n_learn);
  }
  ctui_buf_printf(&b, "%s]\n}\n", n_learn ? "\n  " : "");
  return writer_done(&w, &b, err, errlen);
}
