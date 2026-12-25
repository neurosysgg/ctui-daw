/* A MIDI file's tracks as a project (smf.h's second half): the tempo
 * map, markers, a MIDI track a voice -- a file's track, or one channel of
 * a format 0 file's -- with the built-in Synth and one clip. */

#include "smf.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/automation.h"
#include "engine/midi.h"
#include "engine/scale.h"

static void say(char *warn, size_t len, const char *fmt, ...) {
  if (!warn || !len) {
    return;
  }

  size_t used = strlen(warn);
  if (used + 2 >= len) {
    return;
  }

  va_list args;
  va_start(args, fmt);
  vsnprintf(warn + used, len - used - 1, fmt, args);
  va_end(args);
  used = strlen(warn);
  warn[used] = '\n';
  warn[used + 1] = '\0';
}

/* a meta's text as a name: UTF-8 kept where it is UTF-8, other bytes '?',
 * controls as spaces, cut at cap; "" for none */
static void text_of(const DAW_SMF *smf, const DAW_SMF_EVENT *event, char *out,
                    size_t cap) {
  const uint8_t *bytes = smf->bytes + event->at;
  size_t off = 0;

  for (uint32_t i = 0; i < event->len && off + 5 < cap;) {
    const uint8_t c = bytes[i];
    int count = c < 0x80             ? 1
                : (c & 0xe0) == 0xc0 ? 2
                : (c & 0xf0) == 0xe0 ? 3
                : (c & 0xf8) == 0xf0 ? 4
                                     : 0;

    for (int k = 1; count && k < count; k++) {
      count = i + (uint32_t)k < event->len && (bytes[i + k] & 0xc0) == 0x80
                  ? count
                  : 0;
    }

    if (count > 1) {
      memcpy(out + off, bytes + i, (size_t)count);
      off += (size_t)count;
      i += (uint32_t)count;
      continue;
    }

    out[off++] = count == 0 ? '?' : c < 0x20 || c == 0x7f ? ' ' : (char)c;
    i++;
  }

  while (off && out[off - 1] == ' ') {
    off--;
  }

  out[off] = '\0';
}

/* --- the tempo map -------------------------------------------------------- */

static uint64_t gcd(uint64_t a, uint64_t b) {
  while (b) {
    const uint64_t rest = a % b;
    a = b;
    b = rest;
  }

  return a;
}

/* us microseconds a quarter note, exact: frames a tick = rate * us /
 * (10^6 * DAW_PPQN) */
static DAW_TEMPO rate_of(uint32_t us, uint32_t rate) {
  uint64_t num = (uint64_t)rate * us;
  uint64_t den = 1000000ull * DAW_PPQN;
  const uint64_t g = gcd(num, den);

  return (DAW_TEMPO){num / g, den / g};
}

typedef struct {
  int64_t tick;
  uint32_t order;
  const DAW_SMF_EVENT *e;
} TIMED;

static int by_tick(const void *a, const void *b) {
  const TIMED *x = a;
  const TIMED *y = b;

  if (x->tick != y->tick) {
    return x->tick < y->tick ? -1 : 1;
  }

  return x->order < y->order ? -1 : (x->order > y->order);
}

/* every track's tempos, meters, markers and its first key signature (the
 * song has one key), in the order they come; 0 out of memory */
static int conductor(DAW_PROJECT *project, const DAW_SMF *smf, char *warn,
                     size_t warnlen) {
  size_t count = 0;
  for (size_t track_index = 0; track_index < smf->n_tracks; track_index++) {
    for (size_t i = 0; i < smf->tracks[track_index].n; i++) {
      const DAW_SMF_EVENT *event = &smf->tracks[track_index].ev[i];
      count +=
          event->status == 0xff &&
          (event->d1 == DAW_SMF_META_TEMPO || event->d1 == DAW_SMF_META_METER ||
           event->d1 == DAW_SMF_META_MARKER || event->d1 == DAW_SMF_META_KEY);
    }
  }

  TIMED *timed = malloc((count ? count : 1) * sizeof *timed);
  if (!timed) {
    return 0;
  }

  count = 0;
  for (size_t track_index = 0; track_index < smf->n_tracks; track_index++) {
    for (size_t i = 0; i < smf->tracks[track_index].n; i++) {
      const DAW_SMF_EVENT *event = &smf->tracks[track_index].ev[i];
      if (event->status == 0xff &&
          (event->d1 == DAW_SMF_META_TEMPO || event->d1 == DAW_SMF_META_METER ||
           event->d1 == DAW_SMF_META_MARKER || event->d1 == DAW_SMF_META_KEY)) {
        timed[count] = (TIMED){event->tick, (uint32_t)count, event};
        count++;
      }
    }
  }

  qsort(timed, count, sizeof *timed, by_tick);
  uint32_t us = 500000;
  uint32_t num = 4;
  uint32_t den = 4;
  int ok = 1;
  int bad_meter = 0;
  int tempos = 0;
  int key = -1;
  int key_changes = 0;

  for (size_t i = 0; ok && i < count;) {
    const int64_t tick = timed[i].tick;
    const uint32_t was_us = us;
    const uint32_t was_num = num;
    const uint32_t was_den = den;

    for (; i < count && timed[i].tick == tick; i++) {
      const DAW_SMF_EVENT *event = timed[i].e;
      const uint8_t *data = smf->bytes + event->at;

      if (event->d1 == DAW_SMF_META_TEMPO && event->len >= 3 && !smf->smpte) {
        const uint32_t bits =
            (uint32_t)data[0] << 16 | (uint32_t)data[1] << 8 | data[2];
        us = bits ? bits : us;
        tempos++;
      }

      else if (event->d1 == DAW_SMF_META_METER && event->len >= 2) {
        const uint32_t number = data[0];
        const uint32_t dd = data[1] < 6 ? 1u << data[1] : 0;

        if (daw_tempo_meter_ok(number, dd)) {
          num = number;
          den = dd;
        }

        else {
          bad_meter++;
        }
      }

      else if (event->d1 == DAW_SMF_META_MARKER) {
        char name[128];
        text_of(smf, event, name, sizeof name);
        ok = daw_marker_add(project, tick, name[0] ? name : "Marker");
      }

      else if (event->d1 == DAW_SMF_META_KEY && event->len >= 2) {
        /* sharps (+) or flats (-), then major (0) or minor (1) */
        const int sf = (int8_t)data[0];
        const int mi = data[1];

        if (sf >= -7 && sf <= 7 && mi <= 1) {
          const int part = mi << 4 | ((sf * 7 % 12 + 12 + (mi ? 9 : 0)) % 12);
          key_changes += key >= 0 && part != key;
          key = key < 0 ? part : key;
        }
      }
    }

    if (ok && (tick == 0 || us != was_us || num != was_num || den != was_den)) {
      ok = daw_tempo_map_set_meter(&project->tempo, tick,
                                   rate_of(us, project->rate), num, den);
    }
  }

  free(timed);
  if (key >= 0) {
    const int at = daw_scale_find(key >> 4 ? "Minor" : "Major");
    project->key_root = key & 15;
    project->key_scale = at > 0 ? at : 0;
  }

  if (key_changes) {
    say(warn, warnlen, "%d key change%s: the first key kept", key_changes,
        key_changes == 1 ? "" : "s");
  }

  if (smf->smpte) {
    say(warn, warnlen, "timed in SMPTE frames: played at 120 BPM%s",
        tempos ? " (its tempos ignored)" : "");
  }

  if (bad_meter) {
    say(warn, warnlen, "%d time signature%s it can't have: left out", bad_meter,
        bad_meter == 1 ? "" : "s");
  }

  return ok;
}

/* --- a voice: a track's or a channel's notes into one clip --------------- */

#define RING 8 /* notes sounding at once on a channel's pitch */

typedef struct {
  int64_t tick;
  float velocity;
  uint8_t released; /* its off came while the pedal was down */
  uint32_t key;     /* its curves' (MPE's; 0 none) */
} OPEN;

typedef struct {
  OPEN at[16][128][RING];
  uint8_t n[16][128];
  uint8_t pedal[16];
  /* each channel's RPN / NRPN selected */
  DAW_MIDI_PARAM param[16];
  /* MPE (m7 e5b): each note channel's bend, pressure and CC 74 as they
   * are (at rest before any) */
  float ex[16][DAW_EXPRS];
} HELD;

/* the file's MPE zone (m7 e5b), from its configuration message: the zone
 * (DAW_MPE_*), its channels (a bit each, the master's too), its notes'
 * (members) and their bend range in semitones */
typedef struct {
  int zone;
  unsigned chans, members;
  float bend;
} ZONE;

typedef struct {
  DAW_CLIP *c;
  DAW_CLIP_CTL *pts;
  size_t n_pts, cap_pts;
  int64_t last; /* past the last event, ticks */
  int ok;
  /* MPE's: the notes' curves' points as they came, the keys given */
  DAW_NOTE_EXPR *ex;
  size_t n_ex, cap_ex;
  uint32_t keys;
} VOICE;

static void note_out(VOICE *voice, uint8_t pitch, const OPEN *open_note,
                     int64_t end) {
  end = end > open_note->tick ? end
                              : open_note->tick + 1; /* a tick long at least */
  if (voice->ok &&
      !daw_clip_note(voice->c, open_note->tick, end - open_note->tick, pitch,
                     open_note->velocity)) {
    voice->ok = 0;
  }

  if (voice->ok) {
    voice->c->notes[voice->c->n_notes - 1].ex = open_note->key;
  }

  voice->last = end > voice->last ? end : voice->last;
}

/* a point of note `open_note`'s curve `dim` at tick (the file's) */
static void ex_point(VOICE *voice, const OPEN *open_note, int dim, int64_t tick,
                     float value) {
  if (!voice->ok) {
    return;
  }

  if (voice->n_ex == voice->cap_ex) {
    const size_t new_cap = voice->cap_ex ? 2 * voice->cap_ex : 64;
    DAW_NOTE_EXPR *grown = realloc(voice->ex, new_cap * sizeof *grown);

    if (!grown) {
      voice->ok = 0;
      return;
    }

    voice->ex = grown;
    voice->cap_ex = new_cap;
  }

  voice->ex[voice->n_ex] = (DAW_NOTE_EXPR){
      open_note->key, (uint8_t)dim,       DAW_AUTO_HOLD,
      value,          (float)voice->n_ex, tick - open_note->tick};
  voice->n_ex++;
}

/* ring (ch, pitch)'s entry `idx` ended at tick and taken out */
static void end_at(VOICE *voice, HELD *h, int ch, int pitch, int idx,
                   int64_t tick) {
  OPEN *open_note = h->at[ch][pitch];
  note_out(voice, (uint8_t)pitch, &open_note[idx], tick);
  memmove(open_note + idx, open_note + idx + 1,
          (size_t)(h->n[ch][pitch] - idx - 1) * sizeof *open_note);
  h->n[ch][pitch]--;
}

static void note_on(VOICE *voice, HELD *h, int ch, int pitch, float velocity,
                    int64_t tick, int member) {
  /* one held by the pedal struck again ends there; past the room, the
   * oldest */
  for (int k = h->n[ch][pitch]; k-- > 0;) {
    if (h->at[ch][pitch][k].released) {
      end_at(voice, h, ch, pitch, k, tick);
    }
  }

  if (h->n[ch][pitch] == RING) {
    end_at(voice, h, ch, pitch, 0, tick);
  }

  OPEN *open_note = &h->at[ch][pitch][h->n[ch][pitch]++];
  *open_note = (OPEN){tick, velocity, 0, member ? ++voice->keys : 0};

  /* its start the channel's values now: a curve holds its first point's
   * value before it */
  for (int dim = 0; member && dim < DAW_EXPRS; dim++) {
    ex_point(voice, open_note, dim, tick, h->ex[ch][dim]);
  }
}

/* note channel ch's expression `dim` now value: each of its notes' */
static void expr_in(VOICE *voice, HELD *h, int ch, int pitch, int dim,
                    float value, int64_t tick) {
  if (pitch < 0) {
    h->ex[ch][dim] = value;
  }

  for (int p = pitch < 0 ? 0 : pitch; p < (pitch < 0 ? 128 : pitch + 1); p++) {
    for (int k = 0; k < h->n[ch][p]; k++) {
      ex_point(voice, &h->at[ch][p][k], dim, tick, value);
    }
  }
}

static void note_off(VOICE *voice, HELD *h, int ch, int pitch, int64_t tick) {
  for (int k = 0; k < h->n[ch][pitch]; k++) {
    if (!h->at[ch][pitch][k].released) {
      if (h->pedal[ch]) {
        h->at[ch][pitch][k].released = 1;
      }

      else {
        end_at(voice, h, ch, pitch, k, tick);
      }

      return;
    }
  }
}

/* channel ch's notes ended at tick: the released ones (the pedal up), or
 * all of them */
static void end_all(VOICE *voice, HELD *h, int ch, int released, int64_t tick) {
  for (int p = 0; p < 128; p++) {
    for (int k = h->n[ch][p]; k-- > 0;) {
      if (!released || h->at[ch][p][k].released) {
        end_at(voice, h, ch, p, k, tick);
      }
    }
  }
}

static void point(VOICE *voice, uint8_t kind, uint16_t number, int64_t tick,
                  float value) {
  if (!voice->ok) {
    return;
  }

  if (voice->n_pts == voice->cap_pts) {
    const size_t new_cap = voice->cap_pts ? 2 * voice->cap_pts : 64;
    DAW_CLIP_CTL *grown = realloc(voice->pts, new_cap * sizeof *grown);

    if (!grown) {
      voice->ok = 0;
      return;
    }

    voice->pts = grown;
    voice->cap_pts = new_cap;
  }

  voice->pts[voice->n_pts++] =
      (DAW_CLIP_CTL){kind, number, DAW_AUTO_HOLD, value, 0.0f, tick};
}

/* track `track`'s CC at *i through its channel's RPN / NRPN state: 0 not the
 * state's (a CC as it came), 1 a parameter number's part, 2 a data entry
 * -- a point of its parameter's lane, an LSB straight after its MSB (same
 * channel and tick) taken with it, *i moved past it */
static int rpn(VOICE *voice, HELD *h, const DAW_SMF_TRACK *track, size_t *i,
               int64_t tick) {
  const DAW_SMF_EVENT *event = &track->ev[*i];
  DAW_MIDI_PARAM *midi_param = &h->param[event->status & 0x0f];
  DAW_CTL_EVENT incoming;
  const int rc = daw_midi_param_in(midi_param, event->d1, event->d2, &incoming);

  if (rc == DAW_MIDI_PARAM_CC) {
    return 0;
  }

  if (rc == DAW_MIDI_PARAM_EVENT) {
    if (event->d1 == 6 && *i + 1 < track->n &&
        track->ev[*i + 1].status == event->status &&
        track->ev[*i + 1].tick == tick && track->ev[*i + 1].d1 == 38) {
      (*i)++;
      daw_midi_param_in(midi_param, 38, track->ev[*i].d2, &incoming);
    }

    point(voice, incoming.kind, incoming.number, tick, incoming.value);
    return 2;
  }

  return 1;
}

static int by_lane(const void *a, const void *b) {
  const DAW_CLIP_CTL *x = a;
  const DAW_CLIP_CTL *y = b;

  if (x->kind != y->kind || x->number != y->number) {
    return x->kind != y->kind ? (int)x->kind - (int)y->kind
                              : (int)x->number - (int)y->number;
  }

  /* the order made kept at a tick (lanes() put it in curve) */
  return x->tick != y->tick     ? (x->tick < y->tick ? -1 : 1)
         : x->curve != y->curve ? (x->curve < y->curve ? -1 : 1)
                                : 0;
}

/* the points into the clip, by lane and tick, two at a tick at most (its
 * first and last) */
static void lanes(VOICE *voice) {
  if (!voice->ok || !voice->n_pts) {
    return;
  }

  /* the order made, for the sort (exact in a float below 2^24: the most
   * events a file has) */
  for (size_t i = 0; i < voice->n_pts; i++) {
    voice->pts[i].curve = (float)i; /* the order made, for the sort */
  }

  qsort(voice->pts, voice->n_pts, sizeof *voice->pts, by_lane);
  size_t idx = 0;

  for (size_t i = 0; i < voice->n_pts; i++) {
    const DAW_CLIP_CTL *point = &voice->pts[i];
    const int same = i > 0 && point[-1].kind == point->kind &&
                     point[-1].number == point->number &&
                     point[-1].tick == point->tick;
    const int next = i + 1 < voice->n_pts && point[1].kind == point->kind &&
                     point[1].number == point->number &&
                     point[1].tick == point->tick;

    if (!same || !next) {
      /* a run's first and last */
      voice->pts[idx] = *point;
      voice->pts[idx].curve = 0.0f;
      idx++;
    }
  }

  voice->c->ctls = voice->pts;
  voice->c->n_ctls = idx;
  voice->c->cap_ctls = voice->cap_pts;
  voice->pts = NULL;
}

static int by_start(const void *a, const void *b) {
  const DAW_NOTE *x = a;
  const DAW_NOTE *y = b;

  if (x->start != y->start) {
    return x->start < y->start ? -1 : 1;
  }

  return (int)x->pitch - (int)y->pitch;
}

static int by_curve(const void *a, const void *b) {
  const DAW_NOTE_EXPR *x = a;
  const DAW_NOTE_EXPR *y = b;

  if (x->note != y->note || x->dim != y->dim) {
    return x->note != y->note ? (x->note < y->note ? -1 : 1)
                              : (int)x->dim - (int)y->dim;
  }

  return x->tick != y->tick     ? (x->tick < y->tick ? -1 : 1)
         : x->curve != y->curve ? (x->curve < y->curve ? -1 : 1)
                                : 0;
}

/* the points into the clip's curves: by note, dimension and tick, the
 * last at a tick, a value the curve already has left out, a curve that
 * never leaves its rest none; a note with none keyless */
static void curves(VOICE *voice) {
  DAW_CLIP *clip = voice->c;
  if (!voice->ok || !voice->n_ex) {
    for (size_t i = 0; i < clip->n_notes; i++) {
      clip->notes[i].ex = 0;
    }

    return;
  }

  qsort(voice->ex, voice->n_ex, sizeof *voice->ex, by_curve);
  size_t idx = 0;

  for (size_t i = 0; i < voice->n_ex;) {
    size_t j = i;
    int moves = 0;

    while (j < voice->n_ex && voice->ex[j].note == voice->ex[i].note &&
           voice->ex[j].dim == voice->ex[i].dim) {
      moves |= voice->ex[j].value != 0.0f;
      j++;
    }

    for (size_t r = i; moves && r < j; r++) {
      const DAW_NOTE_EXPR *expr = &voice->ex[r];
      if ((r + 1 < j && voice->ex[r + 1].tick == expr->tick) ||
          (idx > 0 && voice->ex[idx - 1].note == expr->note &&
           voice->ex[idx - 1].dim == expr->dim &&
           voice->ex[idx - 1].value == expr->value)) {
        continue;
      }

      voice->ex[idx] = *expr;
      voice->ex[idx].curve = 0.0f;
      idx++;
    }

    i = j;
  }

  clip->ex = voice->ex;
  clip->n_ex = idx;
  clip->cap_ex = voice->cap_ex;
  voice->ex = NULL;

  for (size_t i = 0; i < clip->n_notes; i++) {
    size_t first;
    int any = 0;

    for (uint8_t d = 0; clip->notes[i].ex && d < DAW_EXPRS && !any; d++) {
      any = daw_note_ex_lane(clip, clip->notes[i].ex, d, &first) > 0;
    }

    clip->notes[i].ex = any ? clip->notes[i].ex : 0;
  }
}

typedef struct {
  size_t poly, sysex_bad;
} COUNTS;

/* track `track`'s events of the channels in mask (a bit each; SysEx with them
 * where sysex) into `voice`'s clip, the zone `zone`'s note channels' bend,
 * pressure and CC 74 their notes' curves; 0 out of memory */
static int voice(VOICE *voice, HELD *h, const DAW_SMF *smf,
                 const DAW_SMF_TRACK *track, unsigned mask, int sysex,
                 const ZONE *zone, COUNTS *counts) {
  memset(h, 0, sizeof *h);
  int64_t end = 0;

  for (size_t i = 0; i < track->n && voice->ok; i++) {
    const DAW_SMF_EVENT *event = &track->ev[i];
    end = event->tick > end ? event->tick : end;

    if (event->status == 0xf0) {
      if (!sysex) {
        continue;
      }

      if (!event->len ||
          !daw_midi_sysex_ok(smf->bytes + event->at, event->len)) {
        counts->sysex_bad++;
        continue;
      }

      if (daw_clip_sysex_add(voice->c, event->tick, smf->bytes + event->at,
                             event->len) < 0) {
        voice->ok = 0;
      }

      voice->last =
          event->tick + 1 > voice->last ? event->tick + 1 : voice->last;
      continue;
    }

    if (event->status < 0x80 || event->status >= 0xf0 ||
        !(mask & (1u << (event->status & 0x0f)))) {
      continue;
    }

    const int c = event->status & 0x0f;
    const int64_t tick = event->tick;
    const int member = (zone->members >> c) & 1;
    int lane = 1; /* past the last event: for the clip's end */
    int taken;

    switch (event->status & 0xf0) {
    case 0x80:
    case 0x90: /* an on at velocity 0 is an off */
      if ((event->status & 0xf0) == 0x90 && event->d2) {
        note_on(voice, h, c, event->d1, (float)event->d2 / 127.0f, tick,
                member);
      }

      else {
        note_off(voice, h, c, event->d1, tick);
      }

      lane = 0;
      break;
    case 0xa0:
      if (member) {
        expr_in(voice, h, c, event->d1, DAW_EXPR_PRESSURE,
                (float)event->d2 / 127.0f, tick);
      }

      else {
        counts->poly++;
      }

      lane = 0;
      break;
    case 0xb0:
      if (member && event->d1 == 74) {
        expr_in(voice, h, c, -1, DAW_EXPR_TIMBRE, (float)event->d2 / 127.0f,
                tick);
        lane = 0;
      }

      else if (((zone->chans >> c) & 1) &&
               (event->d1 == 6 || event->d1 == 38 ||
                (event->d1 >= 98 && event->d1 <= 101))) {
        lane = 0; /* the zone's configuration, its bend range: no lane */
      }

      else if (event->d1 == DAW_MIDI_CC_SUSTAIN) {
        h->pedal[c] = event->d2 >= 64;
        if (!h->pedal[c]) {
          end_all(voice, h, c, 1, tick);
        }

        lane = 0;
      }

      else if (event->d1 == 120 || event->d1 == 123) {
        end_all(voice, h, c, 0, tick); /* all sound / notes off */
        lane = 0;
      }

      else if (event->d1 >= 120) {
        lane = 0; /* the channel's modes: no lane */
      }

      else if ((taken = rpn(voice, h, track, &i, tick)) != 0) {
        lane = taken == 2; /* a number's part alone sends nothing */
      }

      else if (event->d1 < 32 && i + 1 < track->n &&
               track->ev[i + 1].status == event->status &&
               track->ev[i + 1].tick == tick &&
               track->ev[i + 1].d1 == event->d1 + 32) {
        /* an MSB, its LSB straight after: one 14-bit point (a lane's
         * pair as written) */
        point(voice, DAW_EV_CC14, event->d1, tick,
              (float)(event->d2 << 7 | track->ev[i + 1].d2) / 16383.0f);
        i++;
      }

      else {
        point(voice, DAW_EV_CC, event->d1, tick, (float)event->d2 / 127.0f);
      }

      break;
    case 0xc0:
      point(voice, DAW_EV_PROGRAM, 0, tick, (float)event->d1 / 127.0f);
      break;
    case 0xd0:
      if (member) {
        expr_in(voice, h, c, -1, DAW_EXPR_PRESSURE, (float)event->d1 / 127.0f,
                tick);
        lane = 0;
      }

      else {
        point(voice, DAW_EV_PRESSURE, 0, tick, (float)event->d1 / 127.0f);
      }

      break;
    case 0xe0:
      if (member) {
        /* midi.c's -1..1, over the zone's range */
        const float b = (float)((event->d2 << 7 | event->d1) - 8192) / 8192.0f;
        expr_in(voice, h, c, -1, DAW_EXPR_PITCH,
                daw_expr_clamp(DAW_EXPR_PITCH, b * zone->bend), tick);
        lane = 0;
      }

      else {
        point(voice, DAW_EV_BEND, 0, tick,
              (float)((event->d2 << 7) | event->d1) / 16383.0f);
      }

      break;
    default:
      lane = 0;
      break;
    }

    if (lane) {
      voice->last = tick + 1 > voice->last ? tick + 1 : voice->last;
    }
  }

  /* what's still sounding ends at the track's end */
  for (int c = 0; c < 16; c++) {
    end_all(voice, h, c, 0, end);
  }

  lanes(voice);
  free(voice->pts);
  voice->pts = NULL;
  curves(voice);
  free(voice->ex);
  voice->ex = NULL;

  if (voice->c->n_notes > 1) {
    qsort(voice->c->notes, voice->c->n_notes, sizeof *voice->c->notes,
          by_start);
  }

  return voice->ok;
}

/* --- the project ---------------------------------------------------------- */

/* the file's MPE zone: its first configuration message (RPN 6 on channel
 * 1 or 16, more than no note channels) in any track, the notes' bend range
 * an RPN 0 on one of its note channels (else MPE's 48); zone DAW_MPE_OFF
 * when there's none */
static ZONE zone_of(const DAW_SMF *smf) {
  ZONE zone = {DAW_MPE_OFF, 0, 0, (float)DAW_MPE_BEND};
  int bend[16];

  for (int c = 0; c < 16; c++) {
    bend[c] = -1;
  }

  for (size_t track_index = 0; track_index < smf->n_tracks; track_index++) {
    uint8_t msb[16];
    uint8_t lsb[16];

    memset(msb, 127, sizeof msb);
    memset(lsb, 127, sizeof lsb);

    for (size_t i = 0; i < smf->tracks[track_index].n; i++) {
      const DAW_SMF_EVENT *event = &smf->tracks[track_index].ev[i];
      const int c = event->status & 0x0f;

      if ((event->status & 0xf0) != 0xb0) {
        continue;
      }

      if (event->d1 == 101 || event->d1 == 99) {
        msb[c] =
            event->d1 == 101 ? event->d2 : 127; /* an NRPN: none selected */
        lsb[c] = event->d1 == 101 ? lsb[c] : 127;
      }

      else if (event->d1 == 100 || event->d1 == 98) {
        lsb[c] = event->d1 == 100 ? event->d2 : 127;
      }

      else if (event->d1 == 6 && msb[c] == 0 && lsb[c] == 6 &&
               (c == 0 || c == 15) && event->d2 && !zone.zone) {
        zone.zone = c == 0 ? DAW_MPE_LOWER : DAW_MPE_UPPER;
        const int part = event->d2 > 15 ? 15 : event->d2;

        for (int k = 0; k < part; k++) {
          zone.members |= 1u << (c == 0 ? 1 + k : 14 - k);
        }

        zone.chans = zone.members | 1u << c;
      }

      else if (event->d1 == 6 && msb[c] == 0 && lsb[c] == 0 && bend[c] < 0) {
        bend[c] = event->d2;
      }
    }
  }

  for (int c = 0; c < 16; c++) {
    if (((zone.members >> c) & 1) && bend[c] > 0) {
      zone.bend = (float)bend[c];
      break;
    }
  }

  return zone;
}

/* the channels `track` plays on (a bit each), whether it has SysEx */
static unsigned channels(const DAW_SMF_TRACK *track, int *sysex) {
  unsigned count = 0;
  *sysex = 0;

  for (size_t i = 0; i < track->n; i++) {
    const uint8_t status = track->ev[i].status;
    count |= status >= 0x80 && status < 0xf0 ? 1u << (status & 0x0f) : 0;
    *sysex |= status == 0xf0 && track->ev[i].len > 0;
  }

  return count;
}

static void name_of(const DAW_SMF *smf, const DAW_SMF_TRACK *track, char *out,
                    size_t cap) {
  out[0] = '\0';
  for (int want = DAW_SMF_META_NAME; want <= DAW_SMF_META_INSTRUMENT && !out[0];
       want++) {
    for (size_t i = 0; i < track->n && !out[0]; i++) {
      if (track->ev[i].status == 0xff && track->ev[i].d1 == want) {
        text_of(smf, &track->ev[i], out, cap);
      }
    }
  }
}

/* the bar line at or after tick (a bar at least) */
static int64_t bar_after(const DAW_TEMPO_MAP *tempo_map, int64_t tick) {
  const DAW_TEMPO_SEG *seg =
      daw_tempo_map_at(tempo_map, tick > 0 ? tick - 1 : 0);
  const int64_t bar = daw_tempo_seg_bar(seg);
  const int64_t from = tick - seg->tick;
  const int64_t end = seg->tick + (from + bar - 1) / bar * bar;

  return end > 0 ? end : bar;
}

DAW_PROJECT *daw_smf_project(const DAW_SMF *smf, uint32_t rate, char *err,
                             size_t errlen, char *warn, size_t warnlen) {
  if (warn && warnlen) {
    warn[0] = '\0';
  }

  DAW_PROJECT *project = daw_project_new(rate);
  HELD *h = malloc(sizeof *h);

  if (!project || !h || !conductor(project, smf, warn, warnlen)) {
    snprintf(err, errlen, "out of memory");
    free(h);
    daw_project_free(project);

    return NULL;
  }

  if (smf->format == 2) {
    say(warn, warnlen, "format 2 (patterns): its tracks played together");
  }

  COUNTS counts = {0, 0};
  int ok = 1;
  int made = 0;
  const ZONE zone = zone_of(smf);

  for (size_t ti = 0; ok && ti < smf->n_tracks; ti++) {
    const DAW_SMF_TRACK *track = &smf->tracks[ti];
    int sx;
    const unsigned chs = channels(track, &sx);

    if (!chs && !sx) {
      continue; /* the conductor's, or empty */
    }

    char name[64];
    name_of(smf, track, name, sizeof name);
    const int split = smf->format == 0;

    if (!split && (chs & (chs - 1)) && (chs & ~zone.chans)) {
      say(warn, warnlen, "track %zu%s%s%s: its channels played as one", ti + 1,
          name[0] ? " (" : "", name, name[0] ? ")" : "");
    }

    for (int c = split ? 0 : -1; ok && c < (split ? 16 : 0); c++) {
      if (split && !(chs & (1u << c)) && !(sx && c == 0 && !chs)) {
        continue;
      }

      /* format 0's MPE zone one track, at its first channel played */
      const int in_zone = split && ((zone.chans >> c) & 1);
      if (in_zone && c != __builtin_ctz(zone.chans & chs)) {
        continue;
      }

      /* format 0's SysEx with its first channel's */
      const int first = split ? (chs ? c == __builtin_ctz(chs) : 1) : 1;
      char tn[96];

      if (in_zone) {
        snprintf(tn, sizeof tn, "%s%sMPE", name, name[0] ? " " : "");
      }

      else if (split && name[0]) {
        snprintf(tn, sizeof tn, "%s %d", name, c + 1);
      }

      else if (split) {
        snprintf(tn, sizeof tn, "Channel %d", c + 1);
      }

      else if (name[0]) {
        snprintf(tn, sizeof tn, "%s", name);
      }

      else {
        snprintf(tn, sizeof tn, "Track %d", made + 1);
      }

      DAW_TRACK *other_track = daw_track_add(project, tn, DAW_TRACK_MIDI, -1);
      DAW_CLIP *clip = other_track ? daw_clip_add(other_track, 0, 1) : NULL;

      if (!clip || !daw_chain_add(&other_track->chain, "daw.synth")) {
        ok = 0;
        break;
      }

      VOICE the_voice = {clip, NULL, 0, 0, 0, 1, NULL, 0, 0, 0};
      const unsigned mask = in_zone        ? zone.chans
                            : split && chs ? 1u << c
                                           : 0xffffu;

      ok = voice(&the_voice, h, smf, track, mask, first, &zone, &counts);
      clip->length = bar_after(&project->tempo, the_voice.last);
      project->length =
          clip->length > project->length ? clip->length : project->length;
      made++;
    }
  }

  free(h);
  if (!ok) {
    snprintf(err, errlen, "out of memory");
    daw_project_free(project);
    return NULL;
  }

  if (!made) {
    snprintf(err, errlen,
             "nothing in it plays (no notes, controllers or "
             "SysEx)");
    daw_project_free(project);
    return NULL;
  }

  if (!project->length) {
    project->length = bar_after(&project->tempo, 1);
  }

  if (zone.zone) {
    say(warn, warnlen,
        "MPE (%s zone, %d note channels): their bend, pressure and CC 74 "
        "the notes' curves",
        zone.zone == DAW_MPE_LOWER ? "lower" : "upper",
        __builtin_popcount(zone.members));
  }

  if (counts.poly) {
    say(warn, warnlen, "%zu poly pressure event%s left out", counts.poly,
        counts.poly == 1 ? "" : "s");
  }

  if (counts.sysex_bad) {
    say(warn, warnlen, "%zu SysEx message%s broken: left out", counts.sysex_bad,
        counts.sysex_bad == 1 ? "" : "s");
  }

  if (smf->cut) {
    say(warn, warnlen, "%zu track%s cut short: what came before kept", smf->cut,
        smf->cut == 1 ? "" : "s");
  }

  if (smf->skipped) {
    say(warn, warnlen, "%zu byte%s that made no event skipped", smf->skipped,
        smf->skipped == 1 ? "" : "s");
  }

  return project;
}

DAW_PROJECT *daw_smf_import(const char *path, uint32_t rate, char *err,
                            size_t errlen, char *warn, size_t warnlen) {
  DAW_SMF smf;
  if (!daw_smf_read(path, &smf, err, errlen)) {
    return NULL;
  }

  DAW_PROJECT *project =
      daw_smf_project(&smf, rate, err, errlen, warn, warnlen);
  daw_smf_free(&smf);
  return project;
}
