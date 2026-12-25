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

int daw_project_is_voice(const DAW_DEVICE_TYPE *type) {
  return !strcmp(type->id, "utrk.voice");
}

int daw_project_is_missing(const DAW_DEVICE_TYPE *type) {
  return !strcmp(type->id, "daw.missing") ||
         !strcmp(type->id, "daw.missing_instrument");
}

/* --- reading ----------------------------------------------------------- */

static int map_add(IDMAP **ids, size_t *count, size_t *cap, uint32_t file,
                   void *obj) {
  if (!daw_project_grow(ids, cap, *count, sizeof(**ids))) {
    return 0;
  }

  (*ids)[(*count)++] = (IDMAP){file, obj};
  return 1;
}

static void *map_find(const IDMAP *ids, size_t count, uint32_t file) {
  for (size_t i = 0; i < count; i++) {
    if (ids[i].file == file) {
      return ids[i].obj;
    }
  }

  return NULL;
}

void daw_reader_warn(READER *reader, const char *fmt, const char *arg,
                     const char *text) {
  if (!reader->j.warn) {
    /* the caller asked for none */
    return;
  }

  size_t used = strlen(reader->j.warn);
  snprintf(reader->j.warn + used, reader->j.warnlen - used, fmt, arg, text);
}

static const char *path_in(DAW_DEVJSON *json_io, const char *path, char *buf,
                           size_t cap) {
  READER *reader = json_io->user;
  if (path[0] == '/' || !reader->dir) {
    return path;
  }

  snprintf(buf, cap, "%s/%s", reader->dir, path);
  return buf;
}

float daw_reader_float(const CTUI_JSON *value, float fallback) {
  const double d = ctui_json_num(value, fallback);
  return d != d         ? fallback
         : d > FLT_MAX  ? FLT_MAX
         : d < -FLT_MAX ? -FLT_MAX
                        : (float)d;
}

/* what a clip of either kind keeps beside its contents */
static void clip_looks(DAW_CLIP *clip, const CTUI_JSON *clip_json) {
  clip->muted = ctui_json_bool(ctui_json_get(clip_json, "muted"), 0);
  snprintf(clip->name, sizeof clip->name, "%s",
           ctui_json_str(ctui_json_get(clip_json, "name"), ""));
  clip->color =
      daw_color_parse(ctui_json_str(ctui_json_get(clip_json, "color"), ""));
}

/* a tracker voice's sample: the project's when it has it, else loaded
 * (a missing one: a line in warn, the voice silent) */
static const DAW_SAMPLE *voice_sample(READER *reader, const char *written) {
  char buf[4096];
  const char *path = path_in(&reader->j, written, buf, sizeof buf);
  DAW_PROJECT *project = reader->j.p;

  for (size_t i = 0; i < project->n_samples; i++) {
    if (project->samples[i]->path && !strcmp(project->samples[i]->path, path)) {
      return project->samples[i];
    }
  }

  float *frames;
  uint32_t count;
  uint32_t rate;
  uint32_t ch;
  char why[512];

  if (!daw_wav_load(path, &frames, &count, &rate, &ch, why, sizeof why)) {
    int fresh;
    const DAW_SAMPLE *sample = daw_sample_missing(project, path, &fresh);

    if (fresh) {
      daw_reader_warn(reader, "a tracker voice is silent: %s%s\n", why, "");
    }

    return sample;
  }

  return daw_sample_add(project, path, frames, count, rate, ch);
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

static void *state_in(DAW_DEVJSON *json_io, const char *written, size_t *len) {
  READER *reader = json_io->user;
  char buf[4096];
  char why[512];

  if (!inside(written)) {
    daw_reader_warn(reader, "a plugin starts from its values alone: %s%s\n",
                    written, " is outside the project");
    return NULL;
  }

  const char *path = path_in(json_io, written, buf, sizeof buf);
  void *state =
      daw_file_bytes(path, MAX_STATE, len, "a plugin's state", why, sizeof why);

  if (!state) {
    daw_reader_warn(reader, "a plugin starts from its values alone: %s%s\n",
                    why, "");
  }

  return state;
}

/* a placeholder's picked knobs, the plugin's ids as they came (devjson
 * leaves them: it has no parameters to look them up in); 0 out of memory */
static int shown_ids(DAW_PLUGIN *plugin, const CTUI_JSON *value) {
  const CTUI_JSON *shown = ctui_json_get(value, "shown");
  if (!shown || shown->type != CTUI_JSON_ARRAY) {
    return 1;
  }

  plugin->configured = 1;
  if (!shown->count) {
    return 1;
  }

  plugin->shown = malloc((size_t)shown->count * sizeof(*plugin->shown));
  if (!plugin->shown) {
    return 0;
  }

  for (int i = 0; i < shown->count; i++) {
    plugin->shown[plugin->n_shown++] = ctui_json_uint(&shown->items[i], 0);
  }

  return 1;
}

static int built(DAW_DEVJSON *json_io, DAW_DEVICE *device,
                 const CTUI_JSON *value) {
  READER *reader = json_io->user;
  const CTUI_JSON *id = ctui_json_get(value, "id");

  if (id && !map_add(&reader->devices, &reader->n_devices, &reader->cap_devices,
                     ctui_json_uint(id, 0), device)) {
    snprintf(json_io->err, json_io->errlen, "out of memory");
    return 0;
  }

  const char *sample = ctui_json_str(ctui_json_get(value, "sample"), "");
  if (sample[0] && daw_project_is_voice(device->type)) {
    device->data = voice_sample(reader, sample);
  }

  const CTUI_JSON *plugin = ctui_json_get(value, "plugin");
  if (plugin && daw_project_is_missing(device->type)) {
    DAW_PLUGIN *the_plugin = daw_plugin_add(
        json_io->p, ctui_json_str(ctui_json_get(plugin, "format"), ""),
        ctui_json_str(ctui_json_get(plugin, "name"), ""),
        ctui_json_str(ctui_json_get(plugin, "vendor"), ""),
        ctui_json_str(ctui_json_get(plugin, "id"), ""));
    /* a .dawproject's file, or the state of a plugin saved here that
     * this host hasn't got */
    const char *state =
        ctui_json_str(ctui_json_get(plugin, "state"),
                      ctui_json_str(ctui_json_get(value, "state"), ""));
    char buf[4096];
    const char *path =
        state[0] ? path_in(json_io, state, buf, sizeof buf) : NULL;

    if (!the_plugin || (path && !(the_plugin->state = strdup(path))) ||
        !shown_ids(the_plugin, value)) {
      snprintf(json_io->err, json_io->errlen, "out of memory");
      return 0;
    }

    device->data = the_plugin;
  }

  const CTUI_JSON *inputs = ctui_json_get(value, "inputs");
  const uint32_t nf = ctui_json_uint(ctui_json_get(value, "notes_from"), 0);

  if ((inputs && inputs->type == CTUI_JSON_ARRAY) || nf) {
    if (!daw_project_grow(&reader->inputs, &reader->cap_inputs,
                          reader->n_inputs, sizeof(*reader->inputs))) {
      snprintf(json_io->err, json_io->errlen, "out of memory");
      return 0;
    }

    reader->inputs[reader->n_inputs++] = (PENDING_INPUTS){
        device, inputs && inputs->type == CTUI_JSON_ARRAY ? inputs : NULL, nf};
  }

  return 1;
}

static void *fail(READER *reader, const char *fmt, const char *what) {
  snprintf(reader->j.err, reader->j.errlen, fmt, what);
  return NULL;
}

/* the ports the clock goes to (m4b): names, what isn't one skipped */
static int read_info(READER *reader, const CTUI_JSON *value) {
  for (int i = 0; value && i < DAW_INFO_FIELDS; i++) {
    const char *text =
        ctui_json_str(ctui_json_get(value, daw_info_key((DAW_INFO)i)), NULL);
    if (text && !daw_project_set_info(reader->j.p, (DAW_INFO)i, text)) {
      fail(reader, "%s", "out of memory");
      return 0;
    }
  }

  return 1;
}

static int read_clock(READER *reader, const CTUI_JSON *value) {
  for (int i = 0; value && value->type == CTUI_JSON_ARRAY && i < value->count;
       i++) {
    const char *port = ctui_json_str(&value->items[i], NULL);
    if (port && !daw_project_set_clock(reader->j.p, port, 1)) {
      fail(reader, "%s", "out of memory");
      return 0;
    }
  }

  return 1;
}

static int read_markers(READER *reader, const CTUI_JSON *value) {
  if (!value || value->type != CTUI_JSON_ARRAY) {
    return 1;
  }

  for (int i = 0; i < value->count; i++) {
    const CTUI_JSON *item = &value->items[i];
    int64_t tick = ctui_json_llong(ctui_json_get(item, "tick"), -1);

    if (tick >= 0 &&
        !daw_marker_add(reader->j.p, tick,
                        ctui_json_str(ctui_json_get(item, "name"), ""))) {
      snprintf(reader->j.err, reader->j.errlen, "out of memory");
      return 0;
    }
  }

  return 1;
}

int daw_reader_tempo(READER *reader, const CTUI_JSON *value) {
  DAW_PROJECT *project = reader->j.p;
  for (int i = 0; value && value->type == CTUI_JSON_ARRAY && i < value->count;
       i++) {
    const CTUI_JSON *item = &value->items[i];
    DAW_TEMPO tempo = {
        strtoull(ctui_json_str(ctui_json_get(item, "num"), "0"), NULL, 10),
        strtoull(ctui_json_str(ctui_json_get(item, "den"), "0"), NULL, 10)};
    int64_t tick = ctui_json_llong(ctui_json_get(item, "tick"), -1);
    uint32_t beats = ctui_json_uint(ctui_json_get(item, "beats"), 4);
    uint32_t unit = ctui_json_uint(ctui_json_get(item, "unit"), 4);

    if (!tempo.num || !tempo.den || tick < 0 || (i == 0) != (tick == 0) ||
        !daw_tempo_meter_ok(beats, unit)) {
      fail(reader, "the tempo map: %s", "a segment that isn't one");
      return 0;
    }

    if (i == 0) {
      DAW_TEMPO_MAP tempo_map;
      if (!daw_tempo_map_init(&tempo_map, tempo)) {
        fail(reader, "%s", "out of memory");
        return 0;
      }

      tempo_map.segs[0].beats_per_bar = beats;
      tempo_map.segs[0].beat_unit = unit;
      daw_tempo_map_fini(&project->tempo);
      project->tempo = tempo_map;
    }

    else if (!daw_tempo_map_set_meter(&project->tempo, tick, tempo, beats,
                                      unit)) {
      fail(reader, "%s", "out of memory");
      return 0;
    }

    if (ctui_json_bool(ctui_json_get(item, "ramp"), 0) &&
        !daw_tempo_map_set_ramp(&project->tempo, tick, 1)) {
      fail(reader, "%s", "out of memory");
      return 0;
    }
  }

  return 1;
}

/* a frozen track's file (d9e): missing, the track's thawed (a line in
 * warn); 0 never (the reader's way) */
static int read_frozen(READER *reader, DAW_TRACK *track,
                       const CTUI_JSON *value) {
  const char *written = ctui_json_str(ctui_json_get(value, "sample"), "");
  const int64_t frames = ctui_json_llong(ctui_json_get(value, "frames"), 0);

  if (!written[0] || frames <= 0) {
    return 1;
  }

  if (reader->take && !reader->keep_frozen) {
    daw_reader_warn(reader, "%s plays its devices: frozen at another tempo%s\n",
                    track->name, "");
    return 1;
  }

  char buf[4096];
  char cache[4096];
  char why[512];
  const char *path = path_in(&reader->j, written, buf, sizeof buf);

  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    snprintf(cache, sizeof cache, "%s", reader->dir ? reader->dir : ".");
  }

  DAW_SAMPLE *sample = daw_clip_sample(reader->j.p, path, cache, reader->j.head,
                                       why, sizeof why);
  if (!sample) {
    daw_reader_warn(reader, "%s isn't frozen any more: %s\n", track->name, why);
    return 1;
  }

  track->frozen = sample;
  track->frozen_frames = frames;
  return 1;
}

/* an audio clip (its sample: a missing one is a line in warn, the clip
 * kept, silent, and saved again as it was); 0 out of memory */
static int read_audio_clip(READER *reader, DAW_TRACK *track,
                           const CTUI_JSON *clip_json, const char *written) {
  char buf[4096];
  char cache[4096];
  char why[512];
  const char *path = path_in(&reader->j, written, buf, sizeof buf);

  if (!daw_clip_cache_dir(cache, sizeof cache)) {
    snprintf(cache, sizeof cache, "%s", reader->dir ? reader->dir : ".");
  }

  DAW_SAMPLE *sample = daw_clip_sample(reader->j.p, path, cache, reader->j.head,
                                       why, sizeof why);
  if (!sample) {
    int fresh;
    sample = daw_sample_missing(reader->j.p, path, &fresh);

    if (!sample) {
      fail(reader, "%s", "out of memory");
      return 0;
    }

    if (fresh) {
      daw_reader_warn(reader, "a sample is missing, its clips silent: %s%s\n",
                      why, "");
    }
  }

  DAW_CLIP *clip = daw_clip_add_audio(
      track, ctui_json_llong(ctui_json_get(clip_json, "start"), 0),
      ctui_json_llong(ctui_json_get(clip_json, "length"), 0), sample,
      ctui_json_llong(ctui_json_get(clip_json, "offset"), 0),
      reader->j.p->rate);
  if (!clip) {
    fail(reader, "%s", "out of memory");
    return 0;
  }

  clip->gain = daw_reader_float(ctui_json_get(clip_json, "gain"), 0.0f);
  clip_looks(clip, clip_json);

  for (size_t i = 0; i < DAW_CLIP_FX_N; i++) {
    clip->fx |= ctui_json_bool(ctui_json_get(clip_json, DAW_CLIP_FX[i].key), 0)
                    ? DAW_CLIP_FX[i].flag
                    : 0;
  }

  clip->fade_in =
      ctui_json_llong(ctui_json_get(clip_json, "fade_in"), clip->fade_in);
  clip->fade_out =
      ctui_json_llong(ctui_json_get(clip_json, "fade_out"), clip->fade_out);
  clip->curve_in = daw_reader_float(ctui_json_get(clip_json, "curve_in"), 0.0f);
  clip->curve_out =
      daw_reader_float(ctui_json_get(clip_json, "curve_out"), 0.0f);
  clip->curve_in = clip->curve_in < -DAW_CLIP_CURVE_MAX  ? -DAW_CLIP_CURVE_MAX
                   : clip->curve_in > DAW_CLIP_CURVE_MAX ? DAW_CLIP_CURVE_MAX
                                                         : clip->curve_in;
  clip->curve_out = clip->curve_out < -DAW_CLIP_CURVE_MAX  ? -DAW_CLIP_CURVE_MAX
                    : clip->curve_out > DAW_CLIP_CURVE_MAX ? DAW_CLIP_CURVE_MAX
                                                           : clip->curve_out;
  clip->tonal = ctui_json_bool(ctui_json_get(clip_json, "tonal"), 0);
  const long long cents =
      ctui_json_llong(ctui_json_get(clip_json, "transpose"), 0);

  clip->transpose =
      (int32_t)(cents < -DAW_CLIP_TRANSPOSE_MAX  ? -DAW_CLIP_TRANSPOSE_MAX
                : cents > DAW_CLIP_TRANSPOSE_MAX ? DAW_CLIP_TRANSPOSE_MAX
                                                 : cents);
  clip->formants = clip->transpose &&
                   ctui_json_bool(ctui_json_get(clip_json, "formants"), 0);
  const uint32_t bpm = ctui_json_uint(ctui_json_get(clip_json, "bpm_milli"), 0);

  clip->bpm_milli = bpm >= 1000 && bpm <= 999000 ? bpm : 0;
  clip->warp =
      clip->bpm_milli && ctui_json_bool(ctui_json_get(clip_json, "warp"), 0);
  const CTUI_JSON *markers = ctui_json_get(clip_json, "markers");

  for (int i = 0;
       markers && markers->type == CTUI_JSON_ARRAY && i < markers->count; i++) {
    const CTUI_JSON *item = &markers->items[i];
    if (item->type == CTUI_JSON_ARRAY && item->count == 2) {
      /* one out of order (a hand-edited file) is left out */
      daw_clip_marker_add(clip, ctui_json_llong(&item->items[0], 0),
                          ctui_json_llong(&item->items[1], 0));
    }
  }

  clip->offset = clip->offset < 0 ? 0 : clip->offset;
  clip->fade_in = clip->fade_in < 0 ? 0 : clip->fade_in;
  clip->fade_out = clip->fade_out < 0 ? 0 : clip->fade_out;

  return 1;
}

/* a clip's controller lanes' points (m2): [kind, number, tick, value 0..1,
 * curve, shape]; a lane it can't have, or a kind unknown (a later
 * version's), skipped; a shape unknown a curve */
static int clip_ctls(READER *reader, DAW_CLIP *clip, const CTUI_JSON *json) {
  for (int k = 0; json && json->type == CTUI_JSON_ARRAY && k < json->count;
       k++) {
    const CTUI_JSON *item = &json->items[k];
    if (item->type != CTUI_JSON_ARRAY || item->count < 4) {
      continue;
    }

    const int kind = daw_clip_ctl_kind_of(ctui_json_str(&item->items[0], NULL));
    const int number = ctui_json_int(&item->items[1], -1);
    const double value = ctui_json_num(&item->items[3], -1);

    if (kind < 0 || number < 0 || number > 16383 ||
        !daw_clip_ctl_lane_ok((uint8_t)kind, (uint16_t)number) ||
        !(value >= 0 && value <= 1)) {
      continue;
    }

    const int at =
        daw_clip_ctl_add(clip, (uint8_t)kind, (uint16_t)number,
                         ctui_json_llong(&item->items[2], 0), (float)value);
    if (at < 0) {
      fail(reader, "%s", "out of memory");
      return 0;
    }

    if (item->count > 4) {
      const float cv = daw_reader_float(&item->items[4], 0);
      clip->ctls[at].curve = cv < -1.0f ? -1.0f : (cv > 1.0f ? 1.0f : cv);
    }

    const int sh = item->count > 5
                       ? daw_env_shape_of(ctui_json_str(&item->items[5], NULL))
                       : -1;
    clip->ctls[at].shape = (uint8_t)(sh < 0 ? DAW_AUTO_CURVE : sh);
  }

  return 1;
}

/* a clip's notes' expressions (m7): [note, dimension, tick, value, curve,
 * shape], the note its index in the file's "notes" (at[] its index in the
 * clip, -1 skipped); a dimension unknown (a later version's) or a note
 * that isn't one skipped, a shape unknown a curve */
static int clip_expr(READER *reader, DAW_CLIP *clip, const CTUI_JSON *json,
                     const long *at, int n_at) {
  for (int k = 0; json && json->type == CTUI_JSON_ARRAY && k < json->count;
       k++) {
    const CTUI_JSON *item = &json->items[k];
    if (item->type != CTUI_JSON_ARRAY || item->count < 4) {
      continue;
    }

    const long note = ctui_json_llong(&item->items[0], -1);
    const int dim = daw_expr_of(ctui_json_str(&item->items[1], NULL));
    const double value = ctui_json_num(&item->items[3], NAN);

    if (note < 0 || note >= n_at || at[note] < 0 || dim < 0 ||
        !isfinite(value)) {
      continue;
    }

    const uint32_t key = daw_note_ex_key(clip, (size_t)at[note]);
    const int i =
        daw_note_ex_add(clip, key, (uint8_t)dim,
                        ctui_json_llong(&item->items[2], 0), (float)value);

    if (i < 0) {
      fail(reader, "%s", "out of memory");
      return 0;
    }

    if (item->count > 4) {
      const float cv = daw_reader_float(&item->items[4], 0);
      clip->ex[i].curve = cv < -1.0f ? -1.0f : (cv > 1.0f ? 1.0f : cv);
    }

    const int sh = item->count > 5
                       ? daw_env_shape_of(ctui_json_str(&item->items[5], NULL))
                       : -1;
    clip->ex[i].shape = (uint8_t)(sh < 0 ? DAW_AUTO_CURVE : sh);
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
static int clip_sysex(READER *reader, DAW_CLIP *clip, const CTUI_JSON *value) {
  for (int k = 0; value && value->type == CTUI_JSON_ARRAY && k < value->count;
       k++) {
    const CTUI_JSON *item = &value->items[k];
    const char *x = item->type == CTUI_JSON_ARRAY && item->count >= 2
                        ? ctui_json_str(&item->items[1], NULL)
                        : NULL;
    const size_t len = x ? strlen(x) : 0;

    if (!x || len % 2 || len / 2 > DAW_MIDI_SYSEX_MAX) {
      continue;
    }

    uint8_t *msg = malloc(len / 2 + 1);
    if (!msg) {
      fail(reader, "%s", "out of memory");
      return 0;
    }

    size_t i = 0;
    for (; i < len / 2; i++) {
      const int hi = hex(x[2 * i]);
      const int lo = hex(x[2 * i + 1]);

      if (hi < 0 || lo < 0) {
        break;
      }

      msg[i] = (uint8_t)(hi << 4 | lo);
    }

    const int ok = i == len / 2 && daw_midi_sysex_ok(msg, i);
    if (ok && daw_clip_sysex_add(clip, ctui_json_llong(&item->items[0], 0), msg,
                                 (uint32_t)i) < 0) {
      free(msg);
      fail(reader, "%s", "out of memory");
      return 0;
    }

    free(msg);
  }

  return 1;
}

static int read_clips(READER *reader, DAW_TRACK *track,
                      const CTUI_JSON *value) {
  for (int i = 0; value && value->type == CTUI_JSON_ARRAY && i < value->count;
       i++) {
    const CTUI_JSON *item = &value->items[i];
    const char *sample = ctui_json_str(ctui_json_get(item, "sample"), "");

    if (sample[0] || track->kind == DAW_TRACK_AUDIO) {
      if (sample[0] && track->kind == DAW_TRACK_AUDIO &&
          !read_audio_clip(reader, track, item, sample)) {
        return 0;
      }

      continue; /* a MIDI clip on an audio track, or the other way round */
    }

    DAW_CLIP *clip =
        daw_clip_add(track, ctui_json_llong(ctui_json_get(item, "start"), 0),
                     ctui_json_llong(ctui_json_get(item, "length"), 0));
    if (!clip) {
      fail(reader, "%s", "out of memory");
      return 0;
    }

    clip_looks(clip, item);
    const CTUI_JSON *notes = ctui_json_get(item, "notes");
    const int count =
        notes && notes->type == CTUI_JSON_ARRAY ? notes->count : 0;
    /* each of the file's notes' index in the clip (-1 skipped): what
     * "expr" names them by */
    long *at = count ? malloc((size_t)count * sizeof *at) : NULL;

    if (count && !at) {
      fail(reader, "%s", "out of memory");
      return 0;
    }

    for (int k = 0; k < count; k++) {
      const CTUI_JSON *note = &notes->items[k];
      at[k] = -1;

      if (note->type != CTUI_JSON_ARRAY || note->count != 4) {
        continue;
      }

      int pitch = ctui_json_int(&note->items[2], -1);
      double velocity = ctui_json_num(&note->items[3], -1);

      if (pitch < 0 || pitch > 127 || !(velocity >= 0 && velocity <= 1)) {
        continue;
      }

      int64_t len = ctui_json_llong(&note->items[1], 0);
      if (len > 0 && !daw_clip_note(clip, ctui_json_llong(&note->items[0], 0),
                                    len, (uint8_t)pitch, (float)velocity)) {
        free(at);
        fail(reader, "%s", "out of memory");
        return 0;
      }

      at[k] = len > 0 ? (long)clip->n_notes - 1 : -1;
    }

    const int ok =
        clip_expr(reader, clip, ctui_json_get(item, "expr"), at, count);
    free(at);

    if (!ok || !clip_ctls(reader, clip, ctui_json_get(item, "ctls")) ||
        !clip_sysex(reader, clip, ctui_json_get(item, "sysex"))) {
      return 0;
    }
  }

  return 1;
}

/* an audio track's input, monitoring and arm (d4a; none in older
 * files: no input, Auto) */
static int read_input(DAW_TRACK *track, const CTUI_JSON *track_json) {
  const CTUI_JSON *input = ctui_json_get(track_json, "input");
  const char *src = ctui_json_str(ctui_json_get(input, "source"), "");

  if (src[0]) {
    track->input.source = strdup(src);
    if (!track->input.source) {
      return 0;
    }

    uint32_t ch = ctui_json_uint(ctui_json_get(input, "channel"), 0);
    uint32_t count = ctui_json_uint(ctui_json_get(input, "channels"), 2);

    track->input.channel = ch < 64 ? ch : 0;
    track->input.channels = count == 1 ? 1 : 2;
  }

  const char *monitor =
      ctui_json_str(ctui_json_get(track_json, "monitor"), "auto");
  track->monitor = !strcmp(monitor, "in")    ? DAW_MONITOR_IN
                   : !strcmp(monitor, "off") ? DAW_MONITOR_OFF
                                             : DAW_MONITOR_AUTO;
  track->arm = ctui_json_bool(ctui_json_get(track_json, "arm"), 0);

  return 1;
}

/* a MIDI track's input and monitoring (m3; none in older files: every
 * port's every channel, Auto) */
static int read_midi_in(DAW_TRACK *track, const CTUI_JSON *track_json) {
  const CTUI_JSON *midi_in = ctui_json_get(track_json, "midi_in");
  const char *port = ctui_json_str(ctui_json_get(midi_in, "port"), "");

  if (port[0] && !(track->midi_in = strdup(port))) {
    return 0;
  }

  const uint32_t ch = ctui_json_uint(ctui_json_get(midi_in, "channel"), 0);
  track->midi_channel = (uint8_t)(ch <= 16 ? ch : 0);
  /* m7 e5a: an MPE zone and its notes' bend range (none in older files) */
  const char *mpe = ctui_json_str(ctui_json_get(midi_in, "mpe"), "");
  track->midi_mpe = !strcmp(mpe, "lower")   ? DAW_MPE_LOWER
                    : !strcmp(mpe, "upper") ? DAW_MPE_UPPER
                                            : DAW_MPE_OFF;
  const uint32_t bend = ctui_json_uint(ctui_json_get(midi_in, "mpe_bend"), 0);
  track->mpe_bend = (uint8_t)(bend <= 96 ? bend : 0);
  const char *monitor =
      ctui_json_str(ctui_json_get(track_json, "monitor"), "auto");

  track->monitor = !strcmp(monitor, "in")    ? DAW_MONITOR_IN
                   : !strcmp(monitor, "off") ? DAW_MONITOR_OFF
                                             : DAW_MONITOR_AUTO;
  track->arm = ctui_json_bool(ctui_json_get(track_json, "arm"), 0);
  return 1;
}

/* a track's automation lanes (d5c): a target gone, or a broken entry,
 * skipped */
static int read_automation(READER *reader, DAW_TRACK *track,
                           const CTUI_JSON *value) {
  for (int i = 0; value && value->type == CTUI_JSON_ARRAY && i < value->count;
       i++) {
    const CTUI_JSON *item = &value->items[i];
    const char *mixer = ctui_json_str(ctui_json_get(item, "mixer"), NULL);
    DAW_AUTO_KIND kind = mixer ? DAW_AUTO_MIXER : DAW_AUTO_DEVICE;
    uint32_t device = 0;
    uint32_t param;
    int by_id = 0;

    if (mixer) {
      int send = ctui_json_int(ctui_json_get(item, "send"), -1);
      if (reader->take && send >= 0 && send < DAW_SENDS) {
        send = reader->send_map[send] >= 0 ? reader->send_map[send] : DAW_SENDS;
      }

      param = !strcmp(mixer, "volume") ? DAW_MIXER_VOLUME
              : !strcmp(mixer, "pan")  ? DAW_MIXER_PAN
              : !strcmp(mixer, "send") && send >= 0 && send < DAW_SENDS
                  ? DAW_MIXER_SEND + (uint32_t)send
                  : UINT32_MAX;
    }

    else {
      const DAW_DEVICE *dev =
          map_find(reader->devices, reader->n_devices,
                   ctui_json_uint(ctui_json_get(item, "device"), 0));
      const CTUI_JSON *index = ctui_json_get(item, "index");
      const CTUI_JSON *param_json = ctui_json_get(item, "param");
      /* a placeholder's lane by the plugin's `param_json`: kept as it is, bound
       * when the plugin's scanned (a save mustn't lose it meanwhile) */
      by_id = dev && !index && param_json && daw_device_missing(dev);
      const int idx =
          !dev ? -1
          : index && daw_device_missing(dev)
              ? (int)ctui_json_uint(index, UINT32_MAX)
          : by_id ? (int)ctui_json_uint(param_json, UINT32_MAX)
                  : daw_param_by_id(dev->type, ctui_json_uint(param_json, 0));

      device = dev ? dev->id : 0;
      param = idx >= 0 ? (uint32_t)idx : UINT32_MAX;
    }

    if (param == UINT32_MAX) {
      continue;
    }

    DAW_ENVELOPE *env = daw_env_get(track, kind, device, param);
    if (!env) {
      fail(reader, "%s", "out of memory");
      return 0;
    }

    env->by_id = (uint8_t)by_id;
    env->off = ctui_json_bool(ctui_json_get(item, "off"), 0);
    env->shown = ctui_json_bool(ctui_json_get(item, "shown"), 0);
    const CTUI_JSON *points = ctui_json_get(item, "points");

    for (int k = 0;
         points && points->type == CTUI_JSON_ARRAY && k < points->count; k++) {
      const CTUI_JSON *entry = &points->items[k];
      if (entry->type != CTUI_JSON_ARRAY || entry->count < 2) {
        continue;
      }

      const int at = daw_env_insert(env, ctui_json_llong(&entry->items[0], 0),
                                    daw_reader_float(&entry->items[1], 0));
      if (at < 0) {
        fail(reader, "%s", "out of memory");
        return 0;
      }

      if (entry->count > 2) {
        const float c = daw_reader_float(&entry->items[2], 0);
        env->points[at].curve = c < -1.0f ? -1.0f : (c > 1.0f ? 1.0f : c);
      }

      /* a shape unknown (a later version's): a curve */
      const int sh =
          entry->count > 3
              ? daw_env_shape_of(ctui_json_str(&entry->items[3], NULL))
              : -1;
      env->points[at].shape = (uint8_t)(sh < 0 ? DAW_AUTO_CURVE : sh);
    }
  }

  return 1;
}

int daw_reader_tracks(READER *reader, const CTUI_JSON *value) {
  DAW_PROJECT *project = reader->j.p;
  for (int i = 0; value && value->type == CTUI_JSON_ARRAY && i < value->count;
       i++) {
    const CTUI_JSON *item = &value->items[i];
    if (reader->take && !reader->take[i]) {
      continue;
    }

    const char *kind = ctui_json_str(ctui_json_get(item, "kind"), "midi");
    int parent = ctui_json_int(ctui_json_get(item, "parent"), -1);

    if (reader->take) {
      /* its group's new place, when it came too */
      parent = parent >= 0 && parent < i ? reader->at_of[parent] : -1;
    }

    DAW_TRACK *name_track = daw_track_add(
        project, ctui_json_str(ctui_json_get(item, "name"), ""),
        !strcmp(kind, "group")    ? DAW_TRACK_GROUP
        : !strcmp(kind, "audio")  ? DAW_TRACK_AUDIO
        : !strcmp(kind, "return") ? DAW_TRACK_RETURN
                                  : DAW_TRACK_MIDI,
        parent >= 0 && (reader->take || parent < i) ? parent : -1);
    if (!name_track) {
      fail(reader, "track %s: its group isn't one before it",
           ctui_json_str(ctui_json_get(item, "name"), ""));
      return 0;
    }

    if (reader->take) {
      if (!daw_project_grow(&reader->added, &reader->cap_added, reader->n_added,
                            sizeof(*reader->added))) {
        daw_track_detach(project, (size_t)daw_track_index(project, name_track));
        daw_track_free(name_track);
        fail(reader, "%s", "out of memory");

        return 0;
      }

      reader->added[reader->n_added++] = name_track;
      reader->at_of[i] = daw_track_index(project, name_track);
    }

    if (!map_add(&reader->tracks, &reader->n_tracks, &reader->cap_tracks,
                 ctui_json_uint(ctui_json_get(item, "id"), 0), name_track)) {
      fail(reader, "%s", "out of memory");
      return 0;
    }

    /* the group's file id for now, its id once every track's read */
    name_track->into = name_track->kind == DAW_TRACK_RETURN
                           ? ctui_json_uint(ctui_json_get(item, "into"), 0)
                           : 0;
    name_track->folded = name_track->kind == DAW_TRACK_GROUP &&
                         ctui_json_bool(ctui_json_get(item, "folded"), 0);
    name_track->color =
        daw_color_parse(ctui_json_str(ctui_json_get(item, "color"), ""));
    const int lane_rows = ctui_json_int(ctui_json_get(item, "lane_rows"), 0);

    name_track->lane_rows = lane_rows < 0 ? 0 : lane_rows > 64 ? 64 : lane_rows;
    if ((name_track->kind == DAW_TRACK_AUDIO &&
         !read_input(name_track, item)) ||
        (name_track->kind == DAW_TRACK_MIDI &&
         !read_midi_in(name_track, item))) {
      fail(reader, "%s", "out of memory");
      return 0;
    }

    if (!reader->preset &&
        (name_track->kind == DAW_TRACK_AUDIO ||
         name_track->kind == DAW_TRACK_MIDI) &&
        !read_frozen(reader, name_track, ctui_json_get(item, "frozen"))) {
      return 0;
    }

    const CTUI_JSON *chain = ctui_json_get(item, "chain");
    if ((chain &&
         !daw_devjson_chain_fields(&reader->j, &name_track->chain, chain, 0)) ||
        (!reader->preset &&
         !read_clips(reader, name_track, ctui_json_get(item, "clips")))) {
      return 0;
    }

    if (reader->preset) {
      memset(name_track->chain.mixer.send, 0,
             sizeof name_track->chain.mixer.send);
    }

    else if (reader->take) {
      /* its sends into `project`'s returns */
      float send[DAW_SENDS] = {0};
      for (int k = 0; k < DAW_SENDS; k++) {
        if (reader->send_map[k] >= 0) {
          send[reader->send_map[k]] += name_track->chain.mixer.send[k];
        }

        else if (name_track->chain.mixer.send[k] > 0.0f) {
          reader->dropped |= 1u << k;
        }
      }

      memcpy(name_track->chain.mixer.send, send, sizeof send);
    }

    if (reader->preset) {
      /* the sound alone */
      continue;
    }

    /* its take lanes (d4d) */
    const CTUI_JSON *takes = ctui_json_get(item, "takes");
    for (int k = 0; name_track->kind != DAW_TRACK_GROUP && takes &&
                    takes->type == CTUI_JSON_ARRAY && k < takes->count;
         k++) {
      const CTUI_JSON *take = &takes->items[k];
      DAW_TRACK *lane = daw_take_add(
          name_track, ctui_json_str(ctui_json_get(take, "name"), "Take"));

      if (!lane) {
        fail(reader, "%s", "out of memory");
        return 0;
      }

      if (!read_clips(reader, lane, ctui_json_get(take, "clips"))) {
        return 0;
      }
    }

    name_track->takes_shown =
        name_track->n_takes &&
        ctui_json_bool(ctui_json_get(item, "takes_shown"), 0);
    if (!read_automation(reader, name_track,
                         ctui_json_get(item, "automation"))) {
      return 0;
    }
  }

  for (size_t i = 0; i < reader->n_tracks; i++) {
    /* the returns' groups */
    DAW_TRACK *track = reader->tracks[i].obj;
    if (track->into) {
      const DAW_TRACK *group =
          map_find(reader->tracks, reader->n_tracks, track->into);
      track->into = group && group->kind == DAW_TRACK_GROUP ? group->id : 0;
    }
  }

  return 1;
}

/* the sidechains' sources by the tracks' new ids */
void daw_reader_inputs(READER *reader) {
  for (size_t i = 0; i < reader->n_inputs; i++) {
    const CTUI_JSON *in = reader->inputs[i].inputs;
    const DAW_TRACK *new_track =
        reader->inputs[i].notes_from
            ? map_find(reader->tracks, reader->n_tracks,
                       reader->inputs[i].notes_from)
            : NULL;

    reader->inputs[i].d->notes_from = new_track ? new_track->id : 0;
    for (int k = 0; in && k < in->count; k++) {
      const CTUI_JSON *item = &in->items[k];
      const DAW_TRACK *track =
          map_find(reader->tracks, reader->n_tracks,
                   ctui_json_uint(ctui_json_get(item, "track"), 0));
      const char *tap = ctui_json_str(ctui_json_get(item, "tap"), "");

      if (!track && reader->take) {
        daw_reader_warn(reader,
                        "a sidechain from a track not brought is dropped%s%s\n",
                        "", "");
      }

      else if (track) {
        daw_device_route(reader->inputs[i].d,
                         ctui_json_uint(ctui_json_get(item, "bus"), 0), track,
                         strcmp(tap, TAPS[DAW_TAP_POST_MIXER])
                             ? DAW_TAP_POST_FX
                             : DAW_TAP_POST_MIXER);
      }
    }
  }
}

static int read_learn(READER *reader, const CTUI_JSON *value) {
  DAW_PROJECT *project = reader->j.p;
  for (int i = 0; value && value->type == CTUI_JSON_ARRAY && i < value->count;
       i++) {
    const CTUI_JSON *item = &value->items[i];
    const DAW_DEVICE *device =
        map_find(reader->devices, reader->n_devices,
                 ctui_json_uint(ctui_json_get(item, "device"), 0));
    const CTUI_JSON *param = ctui_json_get(item, "param");
    /* a placeholder's: by the plugin's id, kept for when it's scanned
     * (the lanes' by_id) */
    const int by_id = device && param && daw_device_missing(device);
    int idx = by_id    ? 0
              : device ? daw_param_by_id(device->type, ctui_json_uint(param, 0))
                       : -1;
    const char *kind = ctui_json_str(ctui_json_get(item, "kind"), "");
    size_t at = 0;

    while (at < 3 && strcmp(LEARN_KINDS[at], kind)) {
      at++;
    }

    int channel = ctui_json_int(ctui_json_get(item, "channel"), -1);
    int number = ctui_json_int(ctui_json_get(item, "number"), -1);

    if (idx < 0 || at == 3 || channel < 0 || channel > 15 || number < 0 ||
        number > 127) {
      continue; /* a target gone, or a broken entry: skipped */
    }

    if (!daw_project_grow(&project->learn, &project->cap_learn,
                          project->n_learn, sizeof(*project->learn))) {
      fail(reader, "%s", "out of memory");
      return 0;
    }

    const CTUI_JSON *min = ctui_json_get(item, "min");
    const CTUI_JSON *max = ctui_json_get(item, "max");
    DAW_LEARN *learn = &project->learn[project->n_learn++];

    *learn = (DAW_LEARN){.kind = (uint8_t)at,
                         .channel = (uint8_t)channel,
                         .number = (uint8_t)number,
                         .by_id = (uint8_t)by_id,
                         .device = device->id};
    if (by_id) {
      /* clamped when it's bound (daw_control_rebind) */
      learn->param = ctui_json_uint(param, 0);
      learn->min = daw_reader_float(min, 0.0f);
      learn->max = daw_reader_float(max, 1.0f);
    }

    else {
      const DAW_PARAM_INFO *info = &device->type->params[idx];
      learn->param = (uint32_t)idx;
      learn->min = daw_param_clamp(info, daw_reader_float(min, info->min));
      learn->max = daw_param_clamp(info, daw_reader_float(max, info->max));
    }
  }

  return 1;
}

/* the song's key, the views' grids, the tempo lane: what isn't one is
 * left as new */
static void read_view(DAW_PROJECT *project, const CTUI_JSON *root) {
  const CTUI_JSON *key = ctui_json_get(root, "key");
  if (key) {
    const char *text = ctui_json_str(ctui_json_get(key, "root"), "C");
    for (int i = 0; i < 12; i++) {
      if (!strcmp(text, daw_key_name(i))) {
        project->key_root = i;
      }
    }

    const int at =
        daw_scale_find(ctui_json_str(ctui_json_get(key, "scale"), ""));
    project->key_scale = at > 0 ? at : 0;
    project->key_lock = ctui_json_bool(ctui_json_get(key, "lock"), 0);
  }

  project->lane_zoom = ctui_json_bool(ctui_json_get(root, "lane_zoom"), 0);
  project->wave_log = ctui_json_bool(ctui_json_get(root, "wave_log"), 0);
  const double wave_zoom = ctui_json_num(ctui_json_get(root, "wave_zoom"), 0.0);
  project->wave_zoom = wave_zoom > 64.0  ? 64.0f
                       : wave_zoom > 1.0 ? (float)wave_zoom
                                         : 0.0f;
  const CTUI_JSON *grids = ctui_json_get(root, "grids");
  DAW_GRIDSET *other_grids[2] = {&project->grid_arrange, &project->grid_roll};

  for (int i = 0; grids && i < 2; i++) {
    const CTUI_JSON *value = ctui_json_get(grids, i ? "roll" : "arrange");
    if (!value) {
      continue;
    }

    const int fixed = ctui_json_int(ctui_json_get(value, "fixed"), 0);
    const int w = ctui_json_int(ctui_json_get(value, "width"), 2);
    /* 8 .. 1 bars, 1/2 .. 1/32 (ui/arrange/arrange.h's daw_arr_fixed) */
    const int a = fixed < 0 ? -fixed : fixed;
    const int known =
        (a & (a - 1)) == 0 && (fixed < 0 ? a <= 8 : a <= 32 && a != 1);

    other_grids[i]->fixed = known ? fixed : 0;
    other_grids[i]->width = w >= 0 && w < 5 ? w : 2;
    other_grids[i]->triplet =
        ctui_json_bool(ctui_json_get(value, "triplet"), 0);
    other_grids[i]->snap = ctui_json_bool(ctui_json_get(value, "snap"), 1);
  }

  project->tempo_lane = ctui_json_bool(ctui_json_get(root, "tempo_lane"), 0);
  const CTUI_JSON *loop = ctui_json_get(root, "loop");
  const int64_t value = ctui_json_llong(ctui_json_get(loop, "start"), 0);
  const int64_t end = ctui_json_llong(ctui_json_get(loop, "end"), 0);

  if (value >= 0 && end > value) {
    project->loop[0] = value;
    project->loop[1] = end;
    project->looping = ctui_json_bool(ctui_json_get(loop, "on"), 0);
  }

  project->reduced_latency =
      ctui_json_bool(ctui_json_get(root, "reduced_latency_monitoring"), 0);
  const uint32_t tail =
      ctui_json_uint(ctui_json_get(root, "freeze_tail_ms"), 0);

  project->freeze_tail_ms = tail <= 600000 ? tail : 0;
}

void daw_reader_init(READER *reader, DAW_PROJECT *project, const char *dir,
                     uint64_t head, char *err, size_t errlen, char *warn,
                     size_t warnlen) {
  *reader = (READER){.dir = dir};
  reader->j.p = project;
  reader->j.head = head;
  reader->j.err = err;
  reader->j.errlen = errlen;
  reader->j.warn = warnlen ? warn : NULL;
  reader->j.warnlen = warnlen;
  reader->j.path_in = path_in;
  reader->j.state_in = state_in;
  reader->j.placeholders = 1;
  reader->j.built = built;
  reader->j.user = reader;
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

  DAW_PROJECT *project = daw_project_new(rate);
  READER reader;
  daw_reader_init(&reader, project, dir, head, err, errlen, warn, warnlen);

  int ok = project != NULL;
  if (ok) {
    project->length = ctui_json_llong(ctui_json_get(root, "length"), 0);
    const CTUI_JSON *master = ctui_json_get(root, "master");

    ok = daw_reader_tempo(&reader, ctui_json_get(root, "tempo")) &&
         daw_reader_tracks(&reader, ctui_json_get(root, "tracks")) &&
         (!master ||
          daw_devjson_chain_fields(&reader.j, &project->master, master, 0)) &&
         read_learn(&reader, ctui_json_get(root, "learn")) &&
         read_markers(&reader, ctui_json_get(root, "markers")) &&
         read_clock(&reader, ctui_json_get(root, "midi_clock")) &&
         read_info(&reader, ctui_json_get(root, "info"));
  }

  else {
    snprintf(err, errlen, "out of memory");
  }

  if (ok) {
    daw_reader_inputs(&reader);
    read_view(project, root);
  }

  free(reader.devices);
  free(reader.tracks);
  free(reader.inputs);
  ctui_json_free(root);

  if (!ok) {
    daw_project_free(project);
    return NULL;
  }

  return project;
}
