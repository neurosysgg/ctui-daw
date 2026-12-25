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

static void indent(CTUI_BUF *buf, int depth) {
  ctui_buf_printf(buf, "\n%*s", depth * 2, "");
}

/* path below dir ("dir/samples/a.wav" -> "samples/a.wav"); NULL if it
 * isn't */
static const char *below(const char *dir, const char *path) {
  size_t len = dir ? strlen(dir) : 0;
  while (len > 1 && dir[len - 1] == '/') {
    len--;
  }

  return len && !strncmp(path, dir, len) && path[len] == '/' ? path + len + 1
                                                             : NULL;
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
static void numbered(char *out, size_t cap, const char *name, int len) {
  const char *dot = strrchr(name, '.');
  if (len < 2) {
    snprintf(out, cap, "%s", name);
  }

  else if (dot && dot != name) {
    snprintf(out, cap, "%.*s-%d%s", (int)(dot - name), name, len, dot);
  }

  else {
    snprintf(out, cap, "%s-%d", name, len);
  }
}

/* src's place in the saved folder remembered; what's written (src when
 * out of memory: failed) */
static const char *copied(WRITER *w, const char *src, const char *rel) {
  if (w->n_copied == w->cap_copied) {
    size_t cap = w->cap_copied ? w->cap_copied * 2 : 8;
    COPIED *grown = realloc(w->copied, cap * sizeof(*grown));

    if (!grown) {
      snprintf(w->err, w->errlen, "out of memory");
      w->failed = 1;
      return src;
    }

    w->copied = grown;
    w->cap_copied = cap;
  }

  COPIED *copied = &w->copied[w->n_copied];
  copied->src = strdup(src);
  copied->rel = strdup(rel);

  if (!copied->src || !copied->rel) {
    free(copied->src);
    free(copied->rel);
    snprintf(w->err, w->errlen, "out of memory");
    w->failed = 1;

    return src;
  }

  w->n_copied++;
  return copied->rel;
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
  if (stat(src, &gone)) {
    /* nothing to copy: it stays named, from anywhere */
    char cwd[3000];
    char whole[4096];

    if (src[0] == '/' || !getcwd(cwd, sizeof cwd)) {
      return src;
    }

    snprintf(whole, sizeof whole, "%s/%.1000s", cwd, src);
    return copied(w, src, whole);
  }

  const char *base = strrchr(src, '/');
  base = base ? base + 1 : src;
  char folder[4096];
  char rel[1024];
  char dst[4096 + 1024];

  snprintf(folder, sizeof folder, "%s/%s", w->dir, sub);
  if (!daw_file_mkdirs(folder)) {
    snprintf(w->err, w->errlen, "%s: %s", folder, strerror(errno));
    w->failed = 1;
    return src;
  }

  for (int count = 1;; count++) {
    char name[512];
    numbered(name, sizeof name, base, count);
    snprintf(rel, sizeof rel, "%s/%s", sub, name);
    snprintf(dst, sizeof dst, "%s/%s", w->dir, rel);
    struct stat file_info;

    if (stat(dst, &file_info)) {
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
static const char *sample_out(DAW_DEVJSON *json_io, const DAW_SAMPLE *sample,
                              char *buf, size_t cap) {
  WRITER *w = json_io->user;
  (void)buf;
  (void)cap;

  if (sample->frame_count) {
    return collect(w, sample->path);
  }

  const char *in = below(w->dir, sample->path);
  return in ? in : sample->path;
}

static const char *path_out(DAW_DEVJSON *json_io, const DAW_KEYMAP *keymap,
                            char *buf, size_t cap) {
  WRITER *w = json_io->user;
  (void)buf;
  (void)cap;

  if (keymap->source == DAW_KEYMAP_FILE || keymap->source == DAW_KEYMAP_PAD) {
    return collect(w, keymap->path);
  }

  const char *in = below(w->dir, keymap->path);
  return in ? in : keymap->path;
}

/* a plugin's state written as PLUGINS/<its bytes' FNV-1a>.vst3state:
 * the same state the same file, whatever else the folder holds (a
 * placeholder's); without a folder, inline */
static const char *state_out(DAW_DEVJSON *json_io, const DAW_DEVICE *device,
                             const void *state, size_t len, char *buf,
                             size_t cap) {
  WRITER *w = json_io->user;
  (void)device;

  if (!w->dir || w->failed) {
    return NULL;
  }

  const uint64_t hash = daw_fnv(DAW_FNV_BASIS, state, len);
  char folder[4096];
  char file[4096 + 64];

  snprintf(folder, sizeof folder, "%s/%s", w->dir, PLUGINS);
  snprintf(buf, cap, "%s/%016" PRIx64 "%s", PLUGINS, hash, STATE_EXT);
  snprintf(file, sizeof file, "%s/%s", w->dir, buf);

  if (!daw_file_mkdirs(folder)) {
    snprintf(w->err, w->errlen, "%s: %s", folder, strerror(errno));
    w->failed = 1;
  }

  else if (!daw_file_write(file, state, len, w->err, w->errlen)) {
    w->failed = 1;
  }

  return buf;
}

int daw_project_grow(void *arr, size_t *cap, size_t count, size_t elem) {
  if (count < *cap) {
    return 1;
  }

  size_t new_cap = *cap ? *cap * 2 : 16;
  void *a = realloc(*(void **)arr, new_cap * elem);

  if (!a) {
    return 0;
  }

  *(void **)arr = a;
  *cap = new_cap;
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

static void extra(DAW_DEVJSON *json_io, CTUI_BUF *buf, const DAW_DEVICE *device,
                  int in) {
  WRITER *w = json_io->user;
  if (!daw_project_grow(&w->ids, &w->cap_ids, w->n_ids, sizeof(*w->ids))) {
    snprintf(w->err, w->errlen, "out of memory");
    w->failed = 1;
    return;
  }

  w->ids[w->n_ids++] = device->id;
  ctui_buf_printf(buf, ",");
  indent(buf, in + 1);
  ctui_buf_printf(buf, "\"id\": %zu", w->n_ids);
  const DAW_SAMPLE *sample =
      daw_project_is_voice(device->type) ? device->data : NULL;

  if (sample && sample->path) {
    ctui_buf_printf(buf, ",");
    indent(buf, in + 1);
    ctui_buf_printf(buf, "\"sample\": ");
    ctui_json_quote(buf, collect(w, sample->path));
  }

  const DAW_PLUGIN *plugin =
      daw_project_is_missing(device->type) ? device->data : NULL;
  if (plugin) {
    ctui_buf_printf(buf, ",");
    indent(buf, in + 1);
    ctui_buf_printf(buf, "\"plugin\": {\"format\": ");
    ctui_json_quote(buf, plugin->format);
    ctui_buf_printf(buf, ", \"name\": ");
    ctui_json_quote(buf, plugin->name);
    ctui_buf_printf(buf, ", \"vendor\": ");
    ctui_json_quote(buf, plugin->vendor);
    ctui_buf_printf(buf, ", \"id\": ");
    ctui_json_quote(buf, plugin->id);

    if (plugin->state) {
      ctui_buf_printf(buf, ", \"state\": ");
      ctui_json_quote(buf, collect_in(w, plugin->state, PLUGINS));
    }

    ctui_buf_printf(buf, "}");
    if (plugin->configured) {
      /* its knobs, by the plugin's ids (devjson's) */
      ctui_buf_printf(buf, ",");
      indent(buf, in + 1);
      ctui_buf_printf(buf, "\"shown\": [");

      for (size_t i = 0; i < plugin->n_shown; i++) {
        ctui_buf_printf(buf, "%s%" PRIu32, i ? ", " : "", plugin->shown[i]);
      }

      ctui_buf_add(buf, "]", 1);
    }
  }

  int any = 0;
  for (uint32_t bus = 0; bus < DAW_MAX_BUSES; bus++) {
    const DAW_ROUTE *route = &device->input[bus];
    const uint32_t from = route->track ? file_track(w, route->track) : 0;

    if (!from || route->tap > DAW_TAP_POST_MIXER) {
      continue;
    }

    if (!any++) {
      ctui_buf_printf(buf, ",");
      indent(buf, in + 1);
      ctui_buf_printf(buf, "\"inputs\": [");
    }

    else {
      ctui_buf_printf(buf, ", ");
    }

    ctui_buf_printf(
        buf, "{\"bus\": %" PRIu32 ", \"track\": %" PRIu32 ", \"tap\": \"%s\"}",
        bus, from, TAPS[route->tap]);
  }

  if (any) {
    ctui_buf_printf(buf, "]");
  }

  /* a rack's modulators' notes from another track (d13b) */
  const uint32_t nf =
      device->notes_from ? file_track(w, device->notes_from) : 0;
  if (nf) {
    ctui_buf_printf(buf, ",");
    indent(buf, in + 1);
    ctui_buf_printf(buf, "\"notes_from\": %" PRIu32, nf);
  }
}

static void clip(WRITER *w, CTUI_BUF *buf, const DAW_CLIP *clip, int in) {
  ctui_buf_printf(buf, "{\"start\": %" PRId64 ", \"length\": %" PRId64 ",",
                  clip->start, clip->length);
  if (clip->muted) {
    /* only when it is: older files' text unchanged */
    ctui_buf_printf(buf, " \"muted\": true,");
  }

  if (clip->name[0]) {
    ctui_buf_printf(buf, " \"name\": ");
    ctui_json_quote(buf, clip->name);
    ctui_buf_printf(buf, ",");
  }

  if (clip->color & DAW_COLOR_SET) {
    ctui_buf_printf(buf, " \"color\": \"#%06" PRIx32 "\",",
                    clip->color & 0xffffffu);
  }

  indent(buf, in + 1);
  if (clip->sample) {
    /* an audio clip: its sample collected, where it plays from, how */
    ctui_buf_printf(buf, "\"sample\": ");
    ctui_json_quote(buf, collect(w, clip->sample->path));
    ctui_buf_printf(buf, ", \"offset\": %" PRId64 ", \"gain\": ", clip->offset);
    daw_devjson_number(buf, clip->gain);
    ctui_buf_printf(buf, ", \"fade_in\": %" PRId64 ", \"fade_out\": %" PRId64,
                    clip->fade_in, clip->fade_out);

    if (clip->curve_in != 0.0f) {
      /* the fades' curves, when not linear */
      ctui_buf_printf(buf, ", \"curve_in\": ");
      daw_devjson_number(buf, clip->curve_in);
    }

    if (clip->curve_out != 0.0f) {
      ctui_buf_printf(buf, ", \"curve_out\": ");
      daw_devjson_number(buf, clip->curve_out);
    }

    if (clip->tonal) {
      /* its pitch kept warped (se3) */
      ctui_buf_printf(buf, ", \"tonal\": true");
    }

    if (clip->transpose) {
      /* cents; its formants kept */
      ctui_buf_printf(buf, ", \"transpose\": %" PRId32 "%s", clip->transpose,
                      clip->formants ? ", \"formants\": true" : "");
    }

    if (clip->bpm_milli) {
      /* warped (d7): its audio's tempo, thousandths */
      ctui_buf_printf(buf, ", \"warp\": %s, \"bpm_milli\": %" PRIu32,
                      clip->warp ? "true" : "false", clip->bpm_milli);
    }

    if (clip->n_markers) {
      /* its warp markers (d7b): [tick, frame] each */
      ctui_buf_printf(buf, ", \"markers\": [");
      for (size_t i = 0; i < clip->n_markers; i++) {
        ctui_buf_printf(buf, "%s[%" PRId64 ", %" PRId64 "]", i ? ", " : "",
                        clip->markers[i].tick, clip->markers[i].frame);
      }

      ctui_buf_printf(buf, "]");
    }

    /* only what's on: older files' text unchanged */
    for (size_t i = 0; i < DAW_CLIP_FX_N; i++) {
      if (clip->fx & DAW_CLIP_FX[i].flag) {
        ctui_buf_printf(buf, ", \"%s\": true", DAW_CLIP_FX[i].key);
      }
    }

    ctui_buf_printf(buf, "}");
    return;
  }

  ctui_buf_printf(buf, "\"notes\": [");
  for (size_t i = 0; i < clip->n_notes; i++) {
    const DAW_NOTE *note = &clip->notes[i];
    indent(buf, in + 2);
    ctui_buf_printf(buf, "[%" PRId64 ", %" PRId64 ", %u, ", note->start,
                    note->length, note->pitch);
    daw_devjson_number(buf, note->velocity);
    ctui_buf_printf(buf, "]%s", i + 1 < clip->n_notes ? "," : "");
  }

  if (clip->n_notes) {
    indent(buf, in + 1);
  }

  ctui_buf_printf(buf, "]");
  /* its controller lanes (m2): only when it has some, older files' text
   * unchanged */
  if (clip->n_ctls) {
    ctui_buf_printf(buf, ",");
    indent(buf, in + 1);
    ctui_buf_printf(buf, "\"ctls\": [");
  }

  for (size_t i = 0; i < clip->n_ctls; i++) {
    const DAW_CLIP_CTL *point = &clip->ctls[i];
    indent(buf, in + 2);
    ctui_buf_printf(buf, "[\"%s\", %u, %" PRId64 ", ",
                    daw_clip_ctl_kind_id(point->kind), (unsigned)point->number,
                    point->tick);
    daw_devjson_number(buf, point->value);

    if (point->curve != 0.0f || point->shape != DAW_AUTO_CURVE) {
      ctui_buf_printf(buf, ", ");
      daw_devjson_number(buf, point->curve);
    }

    if (point->shape != DAW_AUTO_CURVE) {
      ctui_buf_printf(buf, ", \"%s\"", daw_env_shape_id(point->shape));
    }

    ctui_buf_printf(buf, "]%s", i + 1 < clip->n_ctls ? "," : "");
  }

  if (clip->n_ctls) {
    indent(buf, in + 1);
    ctui_buf_printf(buf, "]");
  }

  /* its notes' expressions (m7): [note, dimension, tick, value, curve,
   * shape], the note its index in "notes"; only when it has some */
  int ex = 0;
  for (size_t i = 0; i < clip->n_notes; i++) {
    size_t first;
    for (uint8_t d = 0; clip->notes[i].ex && d < DAW_EXPRS; d++) {
      const size_t count = daw_note_ex_lane(clip, clip->notes[i].ex, d, &first);
      for (size_t j = 0; j < count; j++) {
        const DAW_NOTE_EXPR *expr = &clip->ex[first + j];
        ctui_buf_printf(buf, ",");

        if (++ex == 1) {
          indent(buf, in + 1);
          ctui_buf_printf(buf, "\"expr\": [");
        }

        indent(buf, in + 2);
        ctui_buf_printf(buf, "[%zu, \"%s\", %" PRId64 ", ", i, daw_expr_id(d),
                        expr->tick);
        daw_devjson_number(buf, expr->value);

        if (expr->curve != 0.0f || expr->shape != DAW_AUTO_CURVE) {
          ctui_buf_printf(buf, ", ");
          daw_devjson_number(buf, expr->curve);
        }

        if (expr->shape != DAW_AUTO_CURVE) {
          ctui_buf_printf(buf, ", \"%s\"", daw_env_shape_id(expr->shape));
        }

        ctui_buf_printf(buf, "]");
      }
    }
  }

  if (ex) {
    indent(buf, in + 1);
    ctui_buf_printf(buf, "]");
  }

  /* its SysEx (m5c): [tick, the bytes as hex], only when it has some */
  if (clip->n_sysex) {
    ctui_buf_printf(buf, ",");
    indent(buf, in + 1);
    ctui_buf_printf(buf, "\"sysex\": [");
  }

  for (size_t i = 0; i < clip->n_sysex; i++) {
    const uint8_t *mask = daw_clip_sysex_bytes(clip, i);
    indent(buf, in + 2);
    ctui_buf_printf(buf, "[%" PRId64 ", \"", clip->sysex[i].tick);

    for (uint32_t k = 0; k < clip->sysex[i].len; k++) {
      ctui_buf_printf(buf, "%02X", mask[k]);
    }

    ctui_buf_printf(buf, "\"]%s", i + 1 < clip->n_sysex ? "," : "");
  }

  if (clip->n_sysex) {
    indent(buf, in + 1);
    ctui_buf_printf(buf, "]");
  }

  indent(buf, in);
  ctui_buf_printf(buf, "}");
}

/* `track`'s clips: "clips": [...] */
static void clips(WRITER *w, CTUI_BUF *buf, const DAW_TRACK *track, int in) {
  ctui_buf_printf(buf, "\"clips\": [");
  for (size_t i = 0; i < track->n_clips; i++) {
    indent(buf, in + 1);
    clip(w, buf, track->clips[i], in + 1);
    ctui_buf_printf(buf, "%s", i + 1 < track->n_clips ? "," : "");
  }

  if (track->n_clips) {
    indent(buf, in);
  }

  ctui_buf_printf(buf, "]");
}

/* its automation lanes with points (d5c): a device's parameter (the
 * file's ids; a placeholder's by its index) or its mixer's, overridden,
 * shown, the points [tick, value 0..1, curve, shape] */
static void automation(WRITER *w, CTUI_BUF *buf, const DAW_TRACK *track,
                       int in) {
  static const char *const MIXER[] = {"volume", "pan", "send"};
  int count = 0;

  for (size_t i = 0; i < track->n_envs; i++) {
    const DAW_ENVELOPE *env = track->envs[i];
    DAW_DEVICE *device;
    const DAW_PARAM_INFO *info = daw_env_info(w->p, track, env, &device);

    /* a placeholder's (its plugin not here yet): by the parameter's index
     * (an import's) or its id (a file's), kept for when it loads */
    if (!info && env->kind == DAW_AUTO_DEVICE) {
      device = daw_project_device((DAW_PROJECT *)w->p, env->device);
      device = device && daw_device_missing(device) ? device : NULL;
    }

    const uint32_t fid = device ? file_device(w, device->id) : 0;
    if (!env->n_points || (!info && !device) ||
        (env->kind == DAW_AUTO_DEVICE && !fid)) {
      continue; /* empty, or its device gone */
    }

    ctui_buf_printf(buf, ",");
    if (count++ == 0) {
      indent(buf, in);
      ctui_buf_printf(buf, "\"automation\": [");
    }

    indent(buf, in + 1);
    if (env->kind == DAW_AUTO_MIXER) {
      const uint32_t param =
          env->param < DAW_MIXER_SEND ? env->param : DAW_MIXER_SEND;
      ctui_buf_printf(buf, "{\"mixer\": \"%s\"", MIXER[param]);

      if (param == DAW_MIXER_SEND) {
        ctui_buf_printf(buf, ", \"send\": %" PRIu32,
                        env->param - DAW_MIXER_SEND);
      }
    }

    else if (info || env->by_id) {
      /* by_id: a placeholder's, as it came */
      ctui_buf_printf(buf, "{\"device\": %" PRIu32 ", \"param\": %" PRIu32, fid,
                      env->by_id ? env->param : info->id);
    }

    else {
      ctui_buf_printf(buf, "{\"device\": %" PRIu32 ", \"index\": %" PRIu32, fid,
                      env->param);
    }

    ctui_buf_printf(buf, "%s%s, \"points\": [",
                    env->off ? ", \"off\": true" : "",
                    env->shown ? ", \"shown\": true" : "");
    for (size_t j = 0; j < env->n_points; j++) {
      const DAW_AUTO_POINT *point = &env->points[j];
      ctui_buf_printf(buf, "%s[%" PRId64 ", ", j ? ", " : "", point->tick);
      daw_devjson_number(buf, point->value);

      if (point->curve != 0.0f || point->shape != DAW_AUTO_CURVE) {
        ctui_buf_printf(buf, ", ");
        daw_devjson_number(buf, point->curve);
      }

      if (point->shape != DAW_AUTO_CURVE) {
        ctui_buf_printf(buf, ", \"%s\"", daw_env_shape_id(point->shape));
      }

      ctui_buf_printf(buf, "]");
    }

    ctui_buf_printf(buf, "]}");
  }

  if (count) {
    indent(buf, in);
    ctui_buf_printf(buf, "]");
  }
}

/* a track preset's sends, by the returns' names */
static void sends_by_name(WRITER *w, CTUI_BUF *buf, const DAW_TRACK *track,
                          int in) {
  int count = 0;
  for (int k = 0; k < daw_project_returns(w->p); k++) {
    if (track->chain.mixer.send[k] > 0.0f) {
      ctui_buf_printf(buf, "%s", count++ ? ", " : ",");
      if (count == 1) {
        indent(buf, in);
        ctui_buf_printf(buf, "\"sends\": {");
      }

      ctui_json_quote(buf, w->p->tracks[daw_return_track(w->p, k)]->name);
      ctui_buf_printf(buf, ": ");
      daw_devjson_number(buf, track->chain.mixer.send[k]);
    }
  }

  if (count) {
    ctui_buf_printf(buf, "}");
  }
}

static void track(WRITER *w, CTUI_BUF *buf, const DAW_TRACK *track, int in) {
  ctui_buf_printf(buf,
                  "{\"id\": %" PRIu32 ", \"name\": ", file_track(w, track->id));
  ctui_json_quote(buf, track->name);
  int parent = track->parent;

  if (w->take) {
    /* its group's place among the preset's */
    int at = 0;
    for (int i = 0; i < track->parent; i++) {
      at += w->take[i];
    }

    parent = parent >= 0 && w->take[parent] ? at : -1;
  }

  ctui_buf_printf(buf, ", \"kind\": \"%s\", \"parent\": %d,%s",
                  track->kind == DAW_TRACK_GROUP    ? "group"
                  : track->kind == DAW_TRACK_AUDIO  ? "audio"
                  : track->kind == DAW_TRACK_RETURN ? "return"
                                                    : "midi",
                  parent, track->folded ? " \"folded\": true," : "");
  if (track->color & DAW_COLOR_SET) {
    ctui_buf_printf(buf, " \"color\": \"#%06" PRIx32 "\",",
                    track->color & 0xffffffu);
  }

  if (track->lane_rows) {
    ctui_buf_printf(buf, " \"lane_rows\": %d,", track->lane_rows);
  }

  /* a return into a group: the group's file id (none outside a preset's) */
  const uint32_t into = track->kind == DAW_TRACK_RETURN && track->into
                            ? file_track(w, track->into)
                            : 0;
  if (into) {
    ctui_buf_printf(buf, " \"into\": %" PRIu32 ",", into);
  }

  if (track->kind == DAW_TRACK_AUDIO) {
    static const char *const MONITOR[] = {"auto", "in", "off"};
    indent(buf, in + 1);
    ctui_buf_printf(buf, "\"input\": ");

    if (track->input.source) {
      ctui_buf_printf(buf, "{\"source\": ");
      ctui_json_quote(buf, track->input.source);
      ctui_buf_printf(buf,
                      ", \"channel\": %" PRIu32 ", \"channels\": %" PRIu32 "}",
                      track->input.channel, track->input.channels);
    }

    else {
      ctui_buf_printf(buf, "null");
    }

    ctui_buf_printf(buf, ", \"monitor\": \"%s\",%s", MONITOR[track->monitor],
                    track->arm && !w->take ? " \"arm\": true," : "");
  }

  else if (track->kind == DAW_TRACK_MIDI) {
    /* m3: its input when not every port's every channel, its monitoring
     * when not Auto */
    static const char *const MONITOR[] = {"auto", "in", "off"};
    if (track->midi_in || track->midi_channel || track->midi_mpe) {
      indent(buf, in + 1);
      ctui_buf_printf(buf, "\"midi_in\": {\"port\": ");

      if (track->midi_in) {
        ctui_json_quote(buf, track->midi_in);
      }

      else {
        ctui_buf_printf(buf, "null");
      }

      ctui_buf_printf(buf, ", \"channel\": %u", track->midi_channel);
      if (track->midi_mpe == DAW_MPE_LOWER ||
          track->midi_mpe == DAW_MPE_UPPER) {
        ctui_buf_printf(buf, ", \"mpe\": \"%s\"",
                        track->midi_mpe == DAW_MPE_UPPER ? "upper" : "lower");
      }

      if (track->mpe_bend) {
        ctui_buf_printf(buf, ", \"mpe_bend\": %u", track->mpe_bend);
      }

      ctui_buf_printf(buf, "},");
    }

    if (track->monitor != DAW_MONITOR_AUTO) {
      ctui_buf_printf(buf, " \"monitor\": \"%s\",", MONITOR[track->monitor]);
    }

    if (track->arm && !w->take) {
      ctui_buf_printf(buf, " \"arm\": true,");
    }
  }

  else if (track->arm && !w->take) {
    ctui_buf_printf(buf, " \"arm\": true,");
  }

  if (track->frozen && !w->take) {
    /* d9e: its file collected, its length */
    indent(buf, in + 1);
    ctui_buf_printf(buf, "\"frozen\": {\"sample\": ");
    ctui_json_quote(buf, collect(w, track->frozen->path));
    ctui_buf_printf(buf, ", \"frames\": %" PRId64 "},", track->frozen_frames);
  }

  indent(buf, in + 1);
  ctui_buf_printf(buf, "\"chain\": ");
  daw_devjson_chain(&w->j, buf, &track->chain, in + 1);

  if (w->take) {
    /* the sound: no clips, takes or automation */
    sends_by_name(w, buf, track, in + 1);
    indent(buf, in);
    ctui_buf_printf(buf, "}");

    return;
  }

  ctui_buf_printf(buf, ",");
  indent(buf, in + 1);
  clips(w, buf, track, in + 1);

  /* its take lanes (d4d) */
  if (track->n_takes) {
    ctui_buf_printf(buf, ",");
    indent(buf, in + 1);
    ctui_buf_printf(buf, "\"takes_shown\": %s, \"takes\": [",
                    track->takes_shown ? "true" : "false");

    for (size_t k = 0; k < track->n_takes; k++) {
      indent(buf, in + 2);
      ctui_buf_printf(buf, "{\"name\": ");
      ctui_json_quote(buf, track->takes[k]->name);
      ctui_buf_printf(buf, ",");
      indent(buf, in + 3);
      clips(w, buf, track->takes[k], in + 3);
      indent(buf, in + 2);
      ctui_buf_printf(buf, "}%s", k + 1 < track->n_takes ? "," : "");
    }

    indent(buf, in + 1);
    ctui_buf_printf(buf, "]");
  }

  automation(w, buf, track, in + 1);
  indent(buf, in);
  ctui_buf_printf(buf, "}");
}

static void learn(WRITER *w, CTUI_BUF *buf, const DAW_LEARN *learn,
                  int *n_out) {
  DAW_DEVICE *device = daw_project_device((DAW_PROJECT *)w->p, learn->device);
  const uint32_t id = file_device(w, learn->device);

  /* by_id: a placeholder's, the plugin's id as it came */
  if (!device || !id || learn->kind > DAW_LEARN_NOTE ||
      (learn->by_id ? !daw_type_missing(device->type)
                    : learn->param >= device->type->n_params)) {
    return;
  }

  ctui_buf_printf(buf, "%s", (*n_out)++ ? "," : "");
  indent(buf, 2);
  ctui_buf_printf(buf,
                  "{\"kind\": \"%s\", \"channel\": %u, \"number\": %u, "
                  "\"device\": %" PRIu32 ", \"param\": %" PRIu32 ", \"min\": ",
                  LEARN_KINDS[learn->kind], learn->channel, learn->number, id,
                  learn->by_id ? learn->param
                               : device->type->params[learn->param].id);
  daw_devjson_number(buf, learn->min);
  ctui_buf_printf(buf, ", \"max\": ");
  daw_devjson_number(buf, learn->max);
  ctui_buf_printf(buf, "}");
}

int daw_track_preset_save(const DAW_PROJECT *project, const size_t *which,
                          size_t count, const char *dir, const char *name,
                          char *path, size_t cap, char *err, size_t errlen) {
  if (!daw_preset_path(dir, "tracks", name, path, cap, err, errlen)) {
    return 0;
  }

  char *text = daw_track_preset_text(project, which, count, err, errlen);
  const int ok = text && daw_file_put(path, text, err, errlen);

  free(text);
  return ok;
}

static void writer_init(WRITER *w, const DAW_PROJECT *project, const char *dir,
                        char *err, size_t errlen) {
  *w = (WRITER){.p = project, .dir = dir, .err = err, .errlen = errlen};
  w->j.extra = extra;
  w->j.path_out = path_out;
  w->j.sample_out = sample_out;
  w->j.state_out = state_out;
  w->j.user = w;
}

/* `buf`'s text, `writer` let go; NULL with the reason in err */
static char *writer_done(WRITER *w, CTUI_BUF *buf, char *err, size_t errlen) {
  for (size_t i = 0; i < w->n_copied; i++) {
    free(w->copied[i].src);
    free(w->copied[i].rel);
  }

  free(w->copied);
  free(w->ids);

  if (w->failed || !buf->s) {
    if (!w->failed) {
      snprintf(err, errlen, "out of memory");
    }

    free(buf->s);
    return NULL;
  }

  return buf->s;
}

char *daw_track_preset_text(const DAW_PROJECT *project, const size_t *which,
                            size_t count, char *err, size_t errlen) {
  unsigned char *take = calloc(project->n_tracks + 1, 1);
  if (!take) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }

  for (size_t i = 0; i < count; i++) {
    if (which[i] < project->n_tracks) {
      take[which[i]] = 1;
    }
  }

  CTUI_BUF buf = {0};
  ctui_buf_printf(&buf,
                  "{\n  \"ctui-daw\": \"%s\",\n  \"version\": %d,\n"
                  "  \"tracks\": [",
                  DAW_TRACK_PRESET_FORMAT, VERSION);
  int any = 0;

  for (size_t i = 0; i < project->n_tracks; i++) {
    const int parent = project->tracks[i]->parent;
    take[i] |= parent >= 0 && take[parent]; /* a group's its tracks */
  }

  WRITER w;
  writer_init(&w, project, NULL, err, errlen);
  w.take = take;

  for (size_t i = 0; i < project->n_tracks; i++) {
    if (take[i]) {
      ctui_buf_printf(&buf, "%s", any++ ? "," : "");
      indent(&buf, 2);
      track(&w, &buf, project->tracks[i], 2);
    }
  }

  ctui_buf_printf(&buf, "\n  ]\n}\n");
  free(take);
  return writer_done(&w, &buf, err, errlen);
}

char *daw_project_text(const DAW_PROJECT *project, const char *dir, char *err,
                       size_t errlen) {
  WRITER w;
  writer_init(&w, project, dir, err, errlen);

  CTUI_BUF buf = {0};
  ctui_buf_printf(&buf,
                  "{\n  \"ctui-daw\": \"%s\",\n  \"version\": %d,\n"
                  "  \"rate\": %" PRIu32 ",\n  \"length\": %" PRId64 ",\n"
                  "  \"tempo\": [",
                  FORMAT, VERSION, project->rate, project->length);

  /* the points: a ramp's steps are the map's own */
  for (const DAW_TEMPO_SEG *seg = project->tempo.segs, *next; seg; seg = next) {
    next = daw_tempo_map_next(&project->tempo, seg);
    indent(&buf, 2);
    ctui_buf_printf(&buf,
                    "{\"tick\": %" PRId64 ", \"num\": \"%" PRIu64
                    "\", \"den\": \"%" PRIu64 "\", \"beats\": %" PRIu32,
                    seg->tick, seg->rate.num, seg->rate.den,
                    seg->beats_per_bar);

    if (seg->beat_unit && seg->beat_unit != 4) {
      ctui_buf_printf(&buf, ", \"unit\": %" PRIu32, seg->beat_unit);
    }

    if (seg->ramp) {
      ctui_buf_printf(&buf, ", \"ramp\": true");
    }

    ctui_buf_printf(&buf, "}%s", next ? "," : "");
  }

  ctui_buf_printf(&buf, "\n  ],");
  if (project->n_markers) {
    ctui_buf_printf(&buf, "\n  \"markers\": [");
    for (size_t i = 0; i < project->n_markers; i++) {
      indent(&buf, 2);
      ctui_buf_printf(
          &buf, "{\"tick\": %" PRId64 ", \"name\": ", project->markers[i].tick);
      ctui_json_quote(&buf, project->markers[i].name);
      ctui_buf_printf(&buf, "}%s", i + 1 < project->n_markers ? "," : "");
    }

    ctui_buf_printf(&buf, "\n  ],");
  }

  int infos = 0;
  for (int i = 0; i < DAW_INFO_FIELDS; i++) {
    if (project->info[i]) {
      ctui_buf_printf(&buf, "%s\"%s\": ", infos++ ? ", " : "\n  \"info\": {",
                      daw_info_key((DAW_INFO)i));
      ctui_json_quote(&buf, project->info[i]);
    }
  }

  if (infos) {
    ctui_buf_printf(&buf, "},");
  }

  if (project->key_scale || project->key_lock) {
    ctui_buf_printf(
        &buf,
        "\n  \"key\": {\"root\": \"%s\", \"scale\": \"%s\", "
        "\"lock\": %s},",
        daw_key_name(project->key_root),
        daw_scales[project->key_scale > 0 && project->key_scale < DAW_SCALES
                       ? project->key_scale
                       : 0]
            .name,
        project->key_lock ? "true" : "false");
  }

  const DAW_GRIDSET def = {0, 2, 0, 1};
  if (memcmp(&project->grid_arrange, &def, sizeof def) ||
      memcmp(&project->grid_roll, &def, sizeof def)) {
    const DAW_GRIDSET *grids[2] = {&project->grid_arrange, &project->grid_roll};
    ctui_buf_printf(&buf, "\n  \"grids\": {");

    for (int k = 0; k < 2; k++) {
      ctui_buf_printf(&buf,
                      "\"%s\": {\"fixed\": %d, \"width\": %d, \"triplet\": "
                      "%s, \"snap\": %s}%s",
                      k ? "roll" : "arrange", grids[k]->fixed, grids[k]->width,
                      grids[k]->triplet ? "true" : "false",
                      grids[k]->snap ? "true" : "false", k ? "" : ", ");
    }

    ctui_buf_printf(&buf, "},");
  }

  if (project->lane_zoom) {
    ctui_buf_printf(&buf, "\n  \"lane_zoom\": true,");
  }

  if (project->wave_log) {
    ctui_buf_printf(&buf, "\n  \"wave_log\": true,");
  }

  if (project->wave_zoom > 1.0f) {
    ctui_buf_printf(&buf, "\n  \"wave_zoom\": %.3f,",
                    (double)project->wave_zoom);
  }

  if (project->tempo_lane) {
    ctui_buf_printf(&buf, "\n  \"tempo_lane\": true,");
  }

  if (project->loop[1] > project->loop[0]) {
    ctui_buf_printf(&buf,
                    "\n  \"loop\": {\"start\": %" PRId64 ", \"end\": %" PRId64
                    ", \"on\": %s},",
                    project->loop[0], project->loop[1],
                    project->looping ? "true" : "false");
  }

  if (project->reduced_latency) {
    ctui_buf_printf(&buf, "\n  \"reduced_latency_monitoring\": true,");
  }

  if (project->freeze_tail_ms) {
    ctui_buf_printf(&buf, "\n  \"freeze_tail_ms\": %" PRIu32 ",",
                    project->freeze_tail_ms);
  }

  if (project->n_clock_ports) {
    ctui_buf_printf(&buf, "\n  \"midi_clock\": [");
    for (size_t i = 0; i < project->n_clock_ports; i++) {
      ctui_buf_printf(&buf, i ? ", " : "");
      ctui_json_quote(&buf, project->clock_ports[i]);
    }

    ctui_buf_printf(&buf, "],");
  }

  ctui_buf_printf(&buf, "\n  \"tracks\": [");
  for (size_t i = 0; i < project->n_tracks; i++) {
    indent(&buf, 2);
    track(&w, &buf, project->tracks[i], 2);
    ctui_buf_printf(&buf, "%s", i + 1 < project->n_tracks ? "," : "");
  }

  ctui_buf_printf(&buf,
                  "%s],\n  \"master\": ", project->n_tracks ? "\n  " : "");
  daw_devjson_chain(&w.j, &buf, &project->master, 1);
  ctui_buf_printf(&buf, ",\n  \"learn\": [");
  int n_learn = 0;

  for (size_t i = 0; i < project->n_learn; i++) {
    learn(&w, &buf, &project->learn[i], &n_learn);
  }

  ctui_buf_printf(&buf, "%s]\n}\n", n_learn ? "\n  " : "");
  return writer_done(&w, &buf, err, errlen);
}
