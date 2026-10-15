#include "import/utrk.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "io/wav.h"
#include "utrk/song.h"

#define UTRK_RATE 48000
/* µOS's mixer clamps a channel's gain there (uos_audio.h) */
#define UTRK_GAIN_MAX 4000

static void note_warn(char *warn, size_t len, const char *fmt, ...) {
  if (!warn || !len) {
    return;
  }
  size_t used = strlen(warn);
  if (used + 1 >= len) {
    return;
  }
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(warn + used, len - used, fmt, ap);
  va_end(ap);
  used = strlen(warn);
  if (used + 1 < len) {
    warn[used] = '\n';
    warn[used + 1] = '\0';
  }
}

/* utracker's integer parameters as the floats its fx.c computes from
 * them, expression for expression (the device then does the same
 * arithmetic) */
static void add_fx(DAW_CHAIN *c, const UTRK_FX_SLOT *slot, char *warn,
                   size_t warnlen) {
  const int32_t *p = slot->param;
  DAW_DEVICE *d = NULL;
  if (strcmp(slot->name, "gain") == 0 && (d = daw_chain_add(c, "utrk.gain"))) {
    d->params[0] = (float)p[0] * 0.001f;
    d->params[1] = (float)p[1] * 0.001f;
  } else if (strcmp(slot->name, "svf") == 0 &&
             (d = daw_chain_add(c, "udsp.svf"))) {
    d->params[0] = (float)p[0];
    d->params[1] = (float)p[1] * 0.001f;
    d->params[2] = (float)p[2];
  } else if (strcmp(slot->name, "delay") == 0 &&
             (d = daw_chain_add(c, "udsp.delay"))) {
    d->params[0] = (float)p[0];
    d->params[1] = (float)p[1] * 0.001f;
    d->params[2] = (float)p[2] * 0.001f;
  } else if (strcmp(slot->name, "clip") == 0 &&
             (d = daw_chain_add(c, "udsp.clip"))) {
    d->params[0] = (float)p[0] * 0.001f;
  } else {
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
  } else {
    snprintf(path, sizeof(path), "%s/%s", dir, lane->sample);
  }
  float *frames;
  uint32_t n, rate, ch;
  char why[512];
  if (!daw_wav_load(path, &frames, &n, &rate, &ch, why, sizeof(why))) {
    note_warn(warn, warnlen, "lane \"%s\" is silent: %s", lane->name, why);
    return 1;
  }
  DAW_SAMPLE *s = daw_sample_add(proj, path, frames, n, rate, ch);
  if (!s) {
    return 0;
  }
  voice->sample = s;
  return 1;
}

typedef struct {
  int open;
  int64_t start;
  uint8_t pitch;
  float velocity;
} OPEN_NOTE;

static int close_note(DAW_CLIP *clip, OPEN_NOTE *o, int64_t at) {
  if (!o->open) {
    return 1;
  }
  o->open = 0;
  return at <= o->start ||
         daw_clip_note(clip, o->start, at - o->start, o->pitch, o->velocity);
}

DAW_PROJECT *daw_utrk_import_text(const char *text, const char *dir, char *err,
                                  size_t errlen, char *warn, size_t warnlen) {
  if (warn && warnlen) {
    warn[0] = '\0';
  }
  UTRK_SONG *s = malloc(sizeof(*s));
  DAW_PROJECT *p = daw_project_new(UTRK_RATE);
  DAW_CLIP *clips[UTRK_MAX_LANES] = {0};
  OPEN_NOTE open[UTRK_MAX_LANES] = {0};
  if (!s || !p) {
    snprintf(err, errlen, "out of memory");
    goto fail;
  }
  if (!utrk_song_parse(s, text, err, (uint32_t)errlen)) {
    goto fail;
  }
  const uint32_t tpb = s->ticks_per_beat;
  const uint32_t fpt = utrk_frames_per_tick_q16(s, UTRK_RATE);
  if (fpt == 0 || DAW_PPQN % tpb != 0) {
    snprintf(err, errlen, "%u ticks per beat at %u BPM isn't a tempo here", tpb,
             s->bpm);
    goto fail;
  }
  /* utracker has no bars: 4 beats to one, the metronome's accent.
   * utracker's tick t fires at floor(t * fpt / 2^16); ours are k times
   * finer, so frames per tick = fpt / (2^16 * k) */
  const int64_t k = DAW_PPQN / tpb;
  const DAW_TEMPO tempo = {fpt, 65536u * (uint64_t)k};
  if (!daw_tempo_map_set(&p->tempo, 0, tempo, 4)) {
    snprintf(err, errlen, "out of memory");
    goto fail;
  }

  int64_t song = 0;
  for (uint32_t o = 0; o < s->order_count; o++) {
    song += (int64_t)s->pattern[s->order[o]].rows * utrk_ticks_per_row(s);
  }
  p->length = song * k;

  for (uint32_t i = 0; i < s->lane_count; i++) {
    const UTRK_LANE *lane = &s->lane[i];
    DAW_TRACK *t = daw_track_add(p, lane->name[0] ? lane->name : "lane",
                                 DAW_TRACK_MIDI, -1);
    DAW_DEVICE *voice = t ? daw_chain_add(&t->chain, "utrk.voice") : NULL;
    clips[i] = t ? daw_clip_add(t, 0, p->length) : NULL;
    if (!voice || !clips[i]) {
      snprintf(err, errlen, "out of memory");
      goto fail;
    }
    voice->params[0] = (float)lane->waveform;
    voice->params[1] = lane->source == UTRK_SRC_SAMPLE ? 1.0f : 0.0f;
    voice->params[2] = (float)lane->root_note;
    voice->params[3] = lane->loop ? 1.0f : 0.0f;
    if (lane->source == UTRK_SRC_SAMPLE &&
        !load_lane_sample(p, voice, lane, dir, warn, warnlen)) {
      snprintf(err, errlen, "out of memory");
      goto fail;
    }
    for (uint32_t f = 0; f < UTRK_MAX_FX; f++) {
      if (lane->fx[f].name[0]) {
        add_fx(&t->chain, &lane->fx[f], warn, warnlen);
      }
    }
    uint32_t g =
        lane->gain_milli > UTRK_GAIN_MAX ? UTRK_GAIN_MAX : lane->gain_milli;
    t->chain.mixer.volume = (float)g * 0.001f;
    t->chain.mixer.mute = lane->muted;
  }

  int64_t at = 0;
  int automation = 0;
  for (uint32_t o = 0; o < s->order_count; o++) {
    const UTRK_PATTERN *pat = &s->pattern[s->order[o]];
    automation |= pat->auto_count > 0;
    for (uint32_t e = 0; e < pat->event_count; e++) {
      const UTRK_EVENT *ev = &pat->events[e];
      if (ev->lane >= s->lane_count) {
        continue;
      }
      const int64_t tick = (at + ev->tick) * k;
      OPEN_NOTE *on = &open[ev->lane];
      if (!close_note(clips[ev->lane], on, tick)) {
        snprintf(err, errlen, "out of memory");
        goto fail;
      }
      if (ev->note != UTRK_NOTE_OFF && ev->note != UTRK_NOTE_NONE) {
        *on = (OPEN_NOTE){1, tick, ev->note, (float)ev->volume * 0.01f};
      }
    }
    at += (int64_t)pat->rows * utrk_ticks_per_row(s);
  }
  for (uint32_t i = 0; i < s->lane_count; i++) {
    if (!close_note(clips[i], &open[i], p->length)) {
      snprintf(err, errlen, "out of memory");
      goto fail;
    }
  }
  if (automation) {
    note_warn(warn, warnlen, "automation isn't imported yet (d5)");
  }
  free(s);
  return p;
fail:
  free(s);
  daw_project_free(p);
  return NULL;
}

DAW_PROJECT *daw_utrk_import(const char *path, char *err, size_t errlen,
                             char *warn, size_t warnlen) {
  FILE *f = fopen(path, "rb");
  if (!f) {
    snprintf(err, errlen, "%s: can't open it", path);
    return NULL;
  }
  char *text = NULL;
  size_t n = 0, cap = 0;
  for (;;) {
    if (n + 4096 + 1 > cap) {
      cap = cap ? cap * 2 : 65536;
      char *t = realloc(text, cap);
      if (!t) {
        free(text);
        text = NULL;
        break;
      }
      text = t;
    }
    size_t got = fread(text + n, 1, cap - n - 1, f);
    n += got;
    if (got == 0) {
      break;
    }
  }
  fclose(f);
  if (!text) {
    snprintf(err, errlen, "out of memory");
    return NULL;
  }
  text[n] = '\0';
  char dir[4096];
  snprintf(dir, sizeof(dir), "%s", path);
  char *slash = strrchr(dir, '/');
  if (slash) {
    *slash = '\0';
  } else {
    dir[0] = '\0';
  }
  DAW_PROJECT *p = daw_utrk_import_text(text, dir, err, errlen, warn, warnlen);
  free(text);
  return p;
}
