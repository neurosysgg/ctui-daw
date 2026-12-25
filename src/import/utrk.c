#include "import/utrk.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io/wav.h"
#include "utrk/song.h"

#define UTRK_RATE 48000
/* utracker's mixer clamps a channel's gain there (uos_audio.h) */
#define UTRK_GAIN_MAX 4000

static void note_warn(char *warn, size_t len, const char *fmt, ...) {
  if (!warn || !len) {
    return;
  }

  size_t used = strlen(warn);
  if (used + 1 >= len) {
    return;
  }

  va_list args;
  va_start(args, fmt);
  vsnprintf(warn + used, len - used, fmt, args);
  va_end(args);
  used = strlen(warn);

  if (used + 1 < len) {
    warn[used] = '\n';
    warn[used + 1] = '\0';
  }
}

/* utracker's integer parameters as the floats its fx.c computes from
 * them, expression for expression (the device then does the same
 * arithmetic) */
static void add_fx(DAW_CHAIN *chain, const UTRK_FX_SLOT *slot, char *warn,
                   size_t warnlen) {
  const int32_t *param = slot->param;
  DAW_DEVICE *device = NULL;

  if (strcmp(slot->name, "gain") == 0 &&
      (device = daw_chain_add(chain, "utrk.gain"))) {
    device->params[0] = (float)param[0] * 0.001f;
    device->params[1] = (float)param[1] * 0.001f;
  }

  else if (strcmp(slot->name, "svf") == 0 &&
           (device = daw_chain_add(chain, "udsp.svf"))) {
    device->params[0] = (float)param[0];
    device->params[1] = (float)param[1] * 0.001f;
    device->params[2] = (float)param[2];
  }

  else if (strcmp(slot->name, "delay") == 0 &&
           (device = daw_chain_add(chain, "udsp.delay"))) {
    device->params[0] = (float)param[0];
    device->params[1] = (float)param[1] * 0.001f;
    device->params[2] = (float)param[2] * 0.001f;
  }

  else if (strcmp(slot->name, "clip") == 0 &&
           (device = daw_chain_add(chain, "udsp.clip"))) {
    device->params[0] = (float)param[0] * 0.001f;
  }

  else {
    note_warn(warn, warnlen,
              "an effect \"%s\" isn't known, its slot is left out", slot->name);
  }
}

static int load_lane_sample(DAW_PROJECT *proj, DAW_DEVICE *voice,
                            const UTRK_LANE *lane, const char *dir, char *warn,
                            size_t warnlen) {
  char path[4096];
  if (lane->sample[0] == '/' || !dir || !dir[0]) {
    snprintf(path, sizeof(path), "%s", lane->sample);
  }

  else {
    snprintf(path, sizeof(path), "%s/%s", dir, lane->sample);
  }

  float *frames;
  uint32_t count;
  uint32_t rate;
  uint32_t ch;
  char why[512];

  if (!daw_wav_load(path, &frames, &count, &rate, &ch, why, sizeof(why))) {
    note_warn(warn, warnlen, "lane \"%s\" is silent: %s", lane->name, why);
    return 1;
  }

  DAW_SAMPLE *sample = daw_sample_add(proj, path, frames, count, rate, ch);
  if (!sample) {
    return 0;
  }

  voice->data = sample;
  return 1;
}

typedef struct {
  int open;
  int64_t start;
  uint8_t pitch;
  float velocity;
} OPEN_NOTE;

static int close_note(DAW_CLIP *clip, OPEN_NOTE *open_note, int64_t at) {
  if (!open_note->open) {
    return 1;
  }

  open_note->open = 0;
  return at <= open_note->start ||
         daw_clip_note(clip, open_note->start, at - open_note->start,
                       open_note->pitch, open_note->velocity);
}

DAW_PROJECT *daw_utrk_import_text(const char *text, const char *dir, char *err,
                                  size_t errlen, char *warn, size_t warnlen) {
  if (warn && warnlen) {
    warn[0] = '\0';
  }

  UTRK_SONG *other_song = malloc(sizeof(*other_song));
  DAW_PROJECT *project = daw_project_new(UTRK_RATE);
  DAW_CLIP *clips[UTRK_MAX_LANES] = {0};
  OPEN_NOTE open[UTRK_MAX_LANES] = {0};

  if (!other_song || !project) {
    snprintf(err, errlen, "out of memory");
    goto fail;
  }

  if (!utrk_song_parse(other_song, text, err, (uint32_t)errlen)) {
    goto fail;
  }

  const uint32_t ticks_per_beat = other_song->ticks_per_beat;
  const uint32_t fpt = utrk_frames_per_tick_q16(other_song, UTRK_RATE);

  if (fpt == 0 || DAW_PPQN % ticks_per_beat != 0) {
    snprintf(err, errlen, "%u ticks per beat at %u BPM isn't a tempo here",
             ticks_per_beat, other_song->bpm);
    goto fail;
  }

  /* utracker has no bars: 4 beats to one, the metronome's accent.
   * utracker's tick t fires at floor(t * fpt / 2^16); ours are `multiple` times
   * finer, so frames per tick = fpt / (2^16 * `multiple`) */
  const int64_t multiple = DAW_PPQN / ticks_per_beat;
  const DAW_TEMPO tempo = {fpt, 65536u * (uint64_t)multiple};

  if (!daw_tempo_map_set(&project->tempo, 0, tempo, 4)) {
    snprintf(err, errlen, "out of memory");
    goto fail;
  }

  int64_t song = 0;
  for (uint32_t off = 0; off < other_song->order_count; off++) {
    song += (int64_t)other_song->pattern[other_song->order[off]].rows *
            utrk_ticks_per_row(other_song);
  }

  project->length = song * multiple;

  for (uint32_t i = 0; i < other_song->lane_count; i++) {
    const UTRK_LANE *lane = &other_song->lane[i];
    DAW_TRACK *lane_track = daw_track_add(
        project, lane->name[0] ? lane->name : "lane", DAW_TRACK_MIDI, -1);
    DAW_DEVICE *voice =
        lane_track ? daw_chain_add(&lane_track->chain, "utrk.voice") : NULL;

    clips[i] = lane_track ? daw_clip_add(lane_track, 0, project->length) : NULL;
    if (!voice || !clips[i]) {
      snprintf(err, errlen, "out of memory");
      goto fail;
    }

    voice->params[0] = (float)lane->waveform;
    voice->params[1] = lane->source == UTRK_SRC_SAMPLE ? 1.0f : 0.0f;
    voice->params[2] = (float)lane->root_note;
    voice->params[3] = lane->loop ? 1.0f : 0.0f;

    if (lane->source == UTRK_SRC_SAMPLE &&
        !load_lane_sample(project, voice, lane, dir, warn, warnlen)) {
      snprintf(err, errlen, "out of memory");
      goto fail;
    }

    for (uint32_t fx_idx = 0; fx_idx < UTRK_MAX_FX; fx_idx++) {
      if (lane->fx[fx_idx].name[0]) {
        add_fx(&lane_track->chain, &lane->fx[fx_idx], warn, warnlen);
      }
    }

    uint32_t gain_milli =
        lane->gain_milli > UTRK_GAIN_MAX ? UTRK_GAIN_MAX : lane->gain_milli;
    lane_track->chain.mixer.volume = (float)gain_milli * 0.001f;
    lane_track->chain.mixer.mute = lane->muted;
  }

  int64_t at = 0;
  int automation = 0;

  for (uint32_t off = 0; off < other_song->order_count; off++) {
    const UTRK_PATTERN *pattern = &other_song->pattern[other_song->order[off]];
    automation |= pattern->auto_count > 0;

    for (uint32_t event_idx = 0; event_idx < pattern->event_count;
         event_idx++) {
      const UTRK_EVENT *event = &pattern->events[event_idx];
      if (event->lane >= other_song->lane_count) {
        continue;
      }

      const int64_t tick = (at + event->tick) * multiple;
      OPEN_NOTE *on = &open[event->lane];

      if (!close_note(clips[event->lane], on, tick)) {
        snprintf(err, errlen, "out of memory");
        goto fail;
      }

      if (event->note != UTRK_NOTE_OFF && event->note != UTRK_NOTE_NONE) {
        *on = (OPEN_NOTE){1, tick, event->note, (float)event->volume * 0.01f};
      }
    }

    at += (int64_t)pattern->rows * utrk_ticks_per_row(other_song);
  }

  for (uint32_t i = 0; i < other_song->lane_count; i++) {
    if (!close_note(clips[i], &open[i], project->length)) {
      snprintf(err, errlen, "out of memory");
      goto fail;
    }
  }

  if (automation) {
    note_warn(warn, warnlen, "automation isn't imported");
  }

  free(other_song);
  return project;
fail:
  free(other_song);
  daw_project_free(project);

  return NULL;
}

DAW_PROJECT *daw_utrk_import(const char *path, char *err, size_t errlen,
                             char *warn, size_t warnlen) {
  FILE *file = fopen(path, "rb");
  if (!file) {
    snprintf(err, errlen, "%s: can't open it", path);
    return NULL;
  }

  char *text = NULL;
  size_t len = 0;
  size_t cap = 0;

  for (;;) {
    if (len + 4096 + 1 > cap) {
      cap = cap ? cap * 2 : 65536;
      char *buf = realloc(text, cap);

      if (!buf) {
        free(text);
        text = NULL;
        break;
      }

      text = buf;
    }

    size_t got = fread(text + len, 1, cap - len - 1, file);
    len += got;

    if (got == 0) {
      break;
    }
  }

  fclose(file);
  if (!text) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }

  text[len] = '\0';
  char dir[4096];
  snprintf(dir, sizeof(dir), "%s", path);
  char *slash = strrchr(dir, '/');

  if (slash) {
    *slash = '\0';
  }

  else {
    dir[0] = '\0';
  }

  DAW_PROJECT *project =
      daw_utrk_import_text(text, dir, err, errlen, warn, warnlen);
  free(text);
  return project;
}
