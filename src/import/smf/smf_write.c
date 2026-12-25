/* A project's MIDI as a Standard MIDI File (smf.h's third part; m6b):
 * format 1, a conductor track and a track a MIDI track, at DAW_PPQN. */

#include "smf.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine/automation.h"
#include "engine/scale.h"
#include "engine/score.h"
#include "import/files.h"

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

/* --- a track's events ------------------------------------------------------
 */

/* the order at one tick: controllers, offs, an MPE note's starting values
 * (m7 e5b), ons */
enum { CLS_CTL, CLS_OFF, CLS_PRE, CLS_ON };

typedef struct {
  int64_t tick;
  uint8_t cls;
  uint8_t kind;
  uint16_t number; /* a controller's lane, for the order */
  uint32_t seq;
  uint8_t msg[3], n;   /* a channel message's bytes */
  uint8_t meta;        /* a meta's type (0 none) */
  const uint8_t *data; /* a meta's data, a SysEx's F0 .. F7 */
  uint32_t len;
  uint8_t own[5]; /* a tempo's or meter's data */
} EV;

typedef struct {
  EV *e;
  size_t n, cap;
  int ok;
} EVS;

static EV *add(EVS *events, int64_t tick, uint8_t cls) {
  if (!events->ok) {
    return NULL;
  }

  if (events->n == events->cap) {
    const size_t new_cap = events->cap ? 2 * events->cap : 256;
    EV *grown = realloc(events->e, new_cap * sizeof *grown);

    if (!grown) {
      events->ok = 0;
      return NULL;
    }

    events->e = grown;
    events->cap = new_cap;
  }

  EV *event = &events->e[events->n];
  *event = (EV){.tick = tick, .cls = cls, .seq = (uint32_t)events->n};
  events->n++;

  return event;
}

static void msg(EVS *events, int64_t tick, uint8_t cls, uint8_t kind,
                uint16_t number, uint8_t status, uint8_t data1, uint8_t data2,
                int count) {
  EV *event = add(events, tick, cls);
  if (event) {
    event->kind = kind;
    event->number = number;
    event->msg[0] = status;
    event->msg[1] = data1;
    event->msg[2] = data2;
    event->n = (uint8_t)count;
  }
}

static int ev_cmp(const void *a, const void *b) {
  const EV *x = a;
  const EV *y = b;

  if (x->tick != y->tick) {
    return x->tick < y->tick ? -1 : 1;
  }

  if (x->cls != y->cls) {
    return (int)x->cls - (int)y->cls;
  }

  if (x->kind != y->kind || x->number != y->number) {
    return x->kind != y->kind ? (int)x->kind - (int)y->kind
                              : (int)x->number - (int)y->number;
  }

  return x->seq < y->seq ? -1 : (x->seq > y->seq);
}

/* a lane's value q (daw_clip_ctl_event's: the kind's steps) on ch at tick:
 * an RPN / NRPN its number then its data entry, every time; a data entry
 * CC of its own after the null RPN, so it reads back as itself */
static void ctl(EVS *events, int64_t tick, uint8_t ch, uint8_t kind,
                uint16_t number, uint32_t q) {
  const uint8_t cc = (uint8_t)(0xb0 | ch);
  switch (kind) {
  case DAW_EV_CC:
    if (number == 6 || number == 38 || number == 96 || number == 97) {
      msg(events, tick, CLS_CTL, kind, number, cc, 101, 127, 3);
      msg(events, tick, CLS_CTL, kind, number, cc, 100, 127, 3);
    }

    msg(events, tick, CLS_CTL, kind, number, cc, (uint8_t)number, (uint8_t)q,
        3);
    break;
  case DAW_EV_RPN:
  case DAW_EV_NRPN: {
    const int is_rpn = kind == DAW_EV_RPN;
    msg(events, tick, CLS_CTL, kind, number, cc, is_rpn ? 101 : 99,
        (uint8_t)(number >> 7 & 0x7f), 3);
    msg(events, tick, CLS_CTL, kind, number, cc, is_rpn ? 100 : 98,
        (uint8_t)(number & 0x7f), 3);
    msg(events, tick, CLS_CTL, kind, number, cc, 6, (uint8_t)(q >> 7 & 0x7f),
        3);
    msg(events, tick, CLS_CTL, kind, number, cc, 38, (uint8_t)(q & 0x7f), 3);
    break;
  }

  case DAW_EV_CC14: /* its MSB, then its LSB */
    msg(events, tick, CLS_CTL, kind, number, 0xb0 | ch, number,
        (uint8_t)(q >> 7 & 0x7f), 3);
    msg(events, tick, CLS_CTL, kind, number, 0xb0 | ch, (uint8_t)(number + 32),
        (uint8_t)(q & 0x7f), 3);
    break;
  case DAW_EV_BEND:
    msg(events, tick, CLS_CTL, kind, number, 0xe0 | ch, (uint8_t)(q & 0x7f),
        (uint8_t)(q >> 7 & 0x7f), 3);
    break;
  case DAW_EV_PRESSURE:
    msg(events, tick, CLS_CTL, kind, number, 0xd0 | ch, (uint8_t)q, 0, 2);
    break;
  case DAW_EV_PROGRAM:
    msg(events, tick, CLS_CTL, kind, number, 0xc0 | ch, (uint8_t)q, 0, 2);
    break;
  default:
    break;
  }
}

/* a clip lane's `count` points as the score plays them (score.c's lane()), from
 * lo to end (ticks from the clip's start), at `at` + its ticks */
static void lane(EVS *events, uint8_t ch, int64_t at, const DAW_CLIP_CTL *pts,
                 size_t count, int64_t lo, int64_t end) {
  const uint8_t kind = pts[0].kind;
  const uint16_t number = pts[0].number;
  int64_t last = -1;
  size_t idx = 0;

  for (int64_t tick = lo; tick < end;) {
    while (idx < count && pts[idx].tick <= tick) {
      idx++;
    }

    DAW_CTL_EVENT event;
    const int64_t q = daw_clip_ctl_event(
        kind, number, daw_clip_ctl_at(pts, count, tick), &event);

    if (q != last) {
      ctl(events, at + tick, ch, kind, number, (uint32_t)q);
    }

    last = q;
    if (idx >= count) {
      break;
    }

    const int moves = idx > 0 && kind != DAW_EV_PROGRAM &&
                      pts[idx - 1].shape != DAW_AUTO_HOLD &&
                      (pts[idx - 1].value != pts[idx].value ||
                       pts[idx - 1].shape >= DAW_AUTO_PULSE);
    const int64_t grid = (tick / DAW_SCORE_CTL_GRID + 1) * DAW_SCORE_CTL_GRID;

    tick = moves && grid < pts[idx].tick ? grid : pts[idx].tick;
  }
}

/* a note to write, at the song's ticks less the range's start (seq: the
 * order collected) */
typedef struct {
  int64_t on, off;
  const DAW_CLIP *clip;
  const DAW_NOTE *note;
  size_t seq;
} NOTE_OUT;

typedef struct {
  NOTE_OUT *e;
  size_t n, cap;
  int ok;
} NOTES_OUT;

/* a clip's lanes and SysEx from lo to end (ticks from its start), at `at`
 * + its ticks, on ch; its notes there into nl (notes() writes them); how
 * many of both */
static size_t clip_out(EVS *events, NOTES_OUT *nl, uint8_t ch,
                       const DAW_CLIP *clip, int64_t at, int64_t lo,
                       int64_t end) {
  const size_t was = events->n;
  for (size_t i = 0; i < clip->n_ctls;) {
    size_t count = 1;
    while (i + count < clip->n_ctls &&
           clip->ctls[i + count].kind == clip->ctls[i].kind &&
           clip->ctls[i + count].number == clip->ctls[i].number) {
      count++;
    }

    if (daw_clip_ctl_lane_ok(clip->ctls[i].kind, clip->ctls[i].number)) {
      lane(events, ch, at, clip->ctls + i, count, lo, end);
    }

    i += count;
  }

  for (size_t i = 0; i < clip->n_sysex; i++) {
    const DAW_CLIP_SYSEX *sysex = &clip->sysex[i];
    if (sysex->tick < lo || sysex->tick >= end) {
      continue;
    }

    EV *event = add(events, at + sysex->tick, CLS_CTL);
    if (event) {
      event->kind = DAW_EV_SYSEX;
      event->data = clip->sx_data + sysex->at;
      event->len = sysex->len;
    }
  }

  const size_t had = nl->n;
  for (size_t i = 0; i < clip->n_notes && nl->ok; i++) {
    const DAW_NOTE *note = &clip->notes[i];
    int64_t off = note->start + note->length;

    off = off < end ? off : end;
    if (note->start < lo || note->start >= off || note->pitch > 127) {
      continue;
    }

    if (nl->n == nl->cap) {
      const size_t cap = nl->cap ? 2 * nl->cap : 256;
      NOTE_OUT *grown = realloc(nl->e, cap * sizeof *grown);

      if (!grown) {
        nl->ok = 0;
        break;
      }

      nl->e = grown;
      nl->cap = cap;
    }

    nl->e[nl->n] = (NOTE_OUT){at + note->start, at + off, clip, note, nl->n};
    nl->n++;
  }

  return events->n - was + nl->n - had;
}

/* the track's notes collected (notes()) */
static int by_on(const void *a, const void *b) {
  const NOTE_OUT *x = a;
  const NOTE_OUT *y = b;

  if (x->on != y->on) {
    return x->on < y->on ? -1 : 1;
  }

  return x->seq < y->seq ? -1 : (x->seq > y->seq);
}

/* expression `dim`'s `value` as its message's value: a bend's 14 bits over
 * MPE's 48 semitones (midi.c's rounding), a pressure's or CC 74's 7 */
static uint32_t expr_q(int dim, float value) {
  if (dim == DAW_EXPR_PITCH) {
    const float r = value / DAW_EXPR_PITCH_MAX * 8192.0f + 8192.5f;
    return r <= 0.0f ? 0 : r >= 16383.0f ? 16383 : (uint32_t)r;
  }

  const float r = value * 127.0f + 0.5f;
  return r <= 0.0f ? 0 : r >= 127.0f ? 127 : (uint32_t)r;
}

static void expr_msg(EVS *events, int64_t tick, uint8_t cls, uint8_t ch,
                     int dim, uint32_t q) {
  if (dim == DAW_EXPR_PITCH) {
    msg(events, tick, cls, DAW_EV_BEND, 0, 0xe0 | ch, (uint8_t)(q & 0x7f),
        (uint8_t)(q >> 7), 3);
  }

  else if (dim == DAW_EXPR_PRESSURE) {
    msg(events, tick, cls, DAW_EV_PRESSURE, 0, 0xd0 | ch, (uint8_t)q, 0, 2);
  }

  else {
    msg(events, tick, cls, DAW_EV_CC, 74, 0xb0 | ch, 74, (uint8_t)q, 3);
  }
}

/* RPN `count`'s data entry `events` (MSB; the LSB 0 where lsb) on ch at tick
 * 0, then the null RPN */
static void rpn(EVS *events, uint8_t ch, uint8_t count, uint8_t val, int lsb) {
  const uint8_t cc[][2] = {{101, 0}, {100, count}, {6, val},
                           {38, 0},  {101, 127},   {100, 127}};
  for (int i = 0; i < 6; i++) {
    if (i != 3 || lsb) {
      msg(events, 0, CLS_CTL, DAW_EV_CC, 0, 0xb0 | ch, cc[i][0], cc[i][1], 3);
    }
  }
}

/* the collected notes out: on ch as they came, or -- one has curves -- as
 * MPE's lower zone (m7 e5b): its configuration first (15 note channels,
 * their bend 48), each note on a channel of 2-16 of its own (the one
 * free longest, else the one ending first), its curves that channel's
 * bend, pressure and CC 74 -- its start just before its on, a value the
 * channel already has not again; 1 if MPE */
static int notes(EVS *events, uint8_t ch, NOTE_OUT *note, size_t count) {
  int mpe = 0;
  for (size_t i = 0; i < count && !mpe; i++) {
    mpe = daw_note_ex_has(note[i].clip, note[i].note);
  }

  if (mpe) {
    /* the track's controllers onto the master channel */
    for (size_t i = 0; i < events->n; i++) {
      EV *x = &events->e[i];
      if (!x->meta && !x->data && x->n && (x->msg[0] & 0x0f) == ch) {
        x->msg[0] &= 0xf0;
      }
    }

    rpn(events, 0, 6, 15, 0);
    rpn(events, 1, 0, (uint8_t)DAW_EXPR_PITCH_MAX, 1);

    if (count > 1) {
      qsort(note, count, sizeof *note, by_on);
    }
  }

  int64_t until[16];
  uint32_t has[16][DAW_EXPRS];

  for (int c = 0; c < 16; c++) {
    until[c] = INT64_MIN;
    for (int dim = 0; dim < DAW_EXPRS; dim++) {
      has[c][dim] = expr_q(dim, 0.0f);
    }
  }

  for (size_t i = 0; i < count; i++) {
    const NOTE_OUT *this_note = &note[i];
    uint8_t c = ch;

    if (mpe) {
      c = 1;
      for (uint8_t k = 2; k < 16; k++) {
        const int free_k = until[k] <= this_note->on;
        const int free_c = until[c] <= this_note->on;

        c = free_k != free_c ? (free_k ? k : c) : until[k] < until[c] ? k : c;
      }

      until[c] = this_note->off > until[c] ? this_note->off : until[c];
      for (int dim = 0; dim < DAW_EXPRS; dim++) {
        size_t first;
        const size_t point_count = daw_note_ex_lane(
            this_note->clip, this_note->note->ex, (uint8_t)dim, &first);
        const DAW_NOTE_EXPR *pts = this_note->clip->ex + first;
        size_t idx = 0;

        for (int64_t tick = 0; this_note->on + tick < this_note->off;) {
          while (idx < point_count && pts[idx].tick <= tick) {
            idx++;
          }

          const uint32_t q = expr_q(
              dim, point_count ? (float)daw_note_ex_at(pts, point_count, tick)
                               : 0.0f);
          if (q != has[c][dim]) {
            expr_msg(events, this_note->on + tick, tick ? CLS_CTL : CLS_PRE, c,
                     dim, q);
            has[c][dim] = q;
          }

          if (idx >= point_count) {
            break;
          }

          const int moves = idx > 0 && pts[idx - 1].shape != DAW_AUTO_HOLD &&
                            (pts[idx - 1].value != pts[idx].value ||
                             pts[idx - 1].shape >= DAW_AUTO_PULSE);
          const int64_t grid =
              (tick / DAW_SCORE_CTL_GRID + 1) * DAW_SCORE_CTL_GRID;

          tick = moves && grid < pts[idx].tick ? grid : pts[idx].tick;
        }
      }
    }

    const uint8_t pitch = this_note->note->pitch;
    long vel = lroundf(this_note->note->velocity * 127.0f);

    vel = vel < 1 ? 1 : vel > 127 ? 127 : vel;
    msg(events, this_note->on, CLS_ON, 0, pitch, 0x90 | c, pitch, (uint8_t)vel,
        3);
    msg(events, this_note->off, CLS_OFF, 0, pitch, 0x80 | c, pitch, 64, 3);
  }

  return mpe;
}

/* an automation lane driven by learned controller `learn`, from `from` to `to`
 * (the song's ticks), as `learn`'s CC; 0 when it maps onto none (a range with
 * no travel) */
static int learned(EVS *events, const DAW_ENVELOPE *env, const DAW_LEARN *learn,
                   const DAW_PARAM_INFO *info, int64_t from, int64_t to) {
  const double n0 = daw_param_to_norm(info, learn->min);
  const double n1 = daw_param_to_norm(info, learn->max);

  if (n0 == n1) {
    return 0;
  }

  const int wide = learn->kind == DAW_LEARN_CC14;
  const uint8_t kind = wide ? DAW_EV_CC14 : DAW_EV_CC;
  const uint32_t steps = wide ? 16383 : 127;
  int64_t last = -1;
  size_t idx = 0;

  for (int64_t tick = from; tick < to;) {
    while (idx < env->n_points && env->points[idx].tick <= tick) {
      idx++;
    }

    double t = (daw_env_at(env, tick) - n0) / (n1 - n0);
    t = t < 0.0 ? 0.0 : t > 1.0 ? 1.0 : t;
    const int64_t q = (int64_t)floor(t * steps + 0.5);

    if (q != last) {
      ctl(events, tick - from, learn->channel & 0x0f, kind, learn->number,
          (uint32_t)q);
    }

    last = q;
    if (idx >= env->n_points) {
      break;
    }

    const DAW_AUTO_POINT *point = idx ? &env->points[idx - 1] : NULL;
    const int moves = point && point->shape != DAW_AUTO_HOLD &&
                      (point->value != env->points[idx].value ||
                       point->shape >= DAW_AUTO_PULSE);
    const int64_t grid = (tick / DAW_SCORE_CTL_GRID + 1) * DAW_SCORE_CTL_GRID;

    tick = moves && grid < env->points[idx].tick ? grid : env->points[idx].tick;
  }

  return 1;
}

/* --- the track's channel, what it can't write -------------------------- */

/* `track`'s channel (0-15): its first sender's, its input's, else 0 */
static uint8_t channel_of(const DAW_TRACK *track) {
  for (size_t i = 0; i < track->chain.n_devices; i++) {
    const DAW_DEVICE *device = track->chain.devices[i];
    const int at = device->type->sends_midi
                       ? daw_param_index(device->type, "channel")
                       : -1;

    if (at >= 0) {
      const long c = lroundf(device->params[at]);
      return (uint8_t)(c < 1 ? 0 : c > 16 ? 15 : c - 1);
    }
  }

  return track->midi_channel >= 1 && track->midi_channel <= 16
             ? (uint8_t)(track->midi_channel - 1)
             : 0;
}

/* whether chain has a MIDI effect that changes what it's given (MIDI Out
 * passes its notes on) */
static int midi_fx(const DAW_CHAIN *chain) {
  for (size_t i = 0; i < chain->n_devices; i++) {
    const DAW_DEVICE *device = chain->devices[i];
    if (device->type->role == DAW_ROLE_MIDI && !device->type->sends_midi) {
      return 1;
    }

    for (size_t k = 0; k < device->n_chains; k++) {
      if (midi_fx(device->chains[k])) {
        return 1;
      }
    }
  }

  return 0;
}

static const DAW_LEARN *learn_of(const DAW_PROJECT *project,
                                 const DAW_ENVELOPE *env) {
  for (size_t i = 0; i < project->n_learn; i++) {
    const DAW_LEARN *learn = &project->learn[i];
    if (!learn->by_id && learn->device == env->device &&
        learn->param == env->param) {
      return learn;
    }
  }

  return NULL;
}

/* --- the bytes ------------------------------------------------------------ */

typedef struct {
  uint8_t *b;
  size_t n, cap;
  int ok;
} BUF;

static void put(BUF *bytes, const void *ctx, size_t len) {
  if (!bytes->ok) {
    return;
  }

  if (bytes->n + len > bytes->cap) {
    size_t new_cap = bytes->cap ? bytes->cap : 4096;
    while (new_cap < bytes->n + len) {
      new_cap *= 2;
    }

    uint8_t *a = realloc(bytes->b, new_cap);
    if (!a) {
      bytes->ok = 0;
      return;
    }

    bytes->b = a;
    bytes->cap = new_cap;
  }

  memcpy(bytes->b + bytes->n, ctx, len);
  bytes->n += len;
}

static void put1(BUF *bytes, uint8_t c) { put(bytes, &c, 1); }

static void be32(BUF *bytes, uint32_t x) {
  const uint8_t b[4] = {(uint8_t)(x >> 24), (uint8_t)(x >> 16),
                        (uint8_t)(x >> 8), (uint8_t)x};
  put(bytes, b, 4);
}

static void vlq(BUF *bytes, uint64_t x) {
  uint8_t buf[10];
  int count = 0;

  buf[count++] = (uint8_t)(x & 0x7f);
  while (x >>= 7) {
    buf[count++] = (uint8_t)(0x80 | (x & 0x7f));
  }

  while (count--) {
    put1(bytes, buf[count]);
  }
}

/* a delta of d ticks: past a delta's four bytes (2^28 - 1), empty text
 * metas in between */
#define DELTA_MAX 0x0fffffffu

static void delta(BUF *bytes, uint64_t d) {
  while (d > DELTA_MAX) {
    vlq(bytes, DELTA_MAX);
    put(bytes, (const uint8_t[]){0xff, DAW_SMF_META_TEXT, 0x00}, 3);
    d -= DELTA_MAX;
  }

  vlq(bytes, d);
}

/* `events`'s events, sorted, as an MTrk chunk ending at `end` at least */
static void chunk(BUF *bytes, EVS *events, int64_t end) {
  if (events->n > 1) {
    qsort(events->e, events->n, sizeof *events->e, ev_cmp);
  }

  put(bytes, "MTrk", 4);
  const size_t len_at = bytes->n;
  be32(bytes, 0);
  int64_t now = 0;

  for (size_t i = 0; i < events->n; i++) {
    const EV *event = &events->e[i];
    delta(bytes, (uint64_t)(event->tick - now));
    now = event->tick;

    if (event->meta) {
      put1(bytes, 0xff);
      put1(bytes, event->meta);
      vlq(bytes, event->len);
      put(bytes, event->data ? event->data : event->own, event->len);
    }

    else if (event->data) {
      /* a SysEx: F0, its length, the rest */
      put1(bytes, 0xf0);
      vlq(bytes, event->len - 1);
      put(bytes, event->data + 1, event->len - 1);
    }

    else {
      put(bytes, event->msg, event->n);
    }
  }

  /* its end no further than a reader takes (smf.h's DAW_SMF_TICKS) */
  end = end < DAW_SMF_TICKS ? end : DAW_SMF_TICKS;
  delta(bytes, (uint64_t)(end > now ? end - now : 0));
  put(bytes, (const uint8_t[]){0xff, 0x2f, 0x00}, 3);

  if (bytes->ok) {
    const uint32_t len = (uint32_t)(bytes->n - len_at - 4);
    bytes->b[len_at] = (uint8_t)(len >> 24);
    bytes->b[len_at + 1] = (uint8_t)(len >> 16);
    bytes->b[len_at + 2] = (uint8_t)(len >> 8);
    bytes->b[len_at + 3] = (uint8_t)len;
  }
}

static void meta(EVS *events, int64_t tick, uint8_t type, const void *ctx,
                 uint32_t len, int own) {
  EV *event = add(events, tick, CLS_CTL);
  if (event) {
    event->meta = type;
    event->len = len;

    if (own) {
      memcpy(event->own, ctx, len);
    }

    else {
      event->data = ctx;
    }
  }
}

/* microseconds a quarter note at `tempo`, rounded, in the meta's 24 bits */
static uint32_t us_of(DAW_TEMPO tempo, uint32_t rate) {
  const unsigned __int128 num =
      (unsigned __int128)tempo.num * DAW_PPQN * 1000000u;
  const unsigned __int128 den = (unsigned __int128)tempo.den * rate;
  const unsigned __int128 us = den ? (num + den / 2) / den : 500000;

  return us < 1 ? 1 : us > 0xffffff ? 0xffffff : (uint32_t)us;
}

/* the tempo map over [from, to), the song's key (Major or Minor: what a
 * key signature says) and the markers there (markers: 1) */
static void conductor(EVS *events, const DAW_PROJECT *project, int64_t from,
                      int64_t to, int markers) {
  const int minor = project->key_scale == daw_scale_find("Minor");
  if ((minor || project->key_scale == daw_scale_find("Major")) &&
      project->key_root >= 0 && project->key_root < 12) {
    /* its major's sharps, -5 (Db) .. 6 (F#): 7 a fifth, its own inverse */
    const int major = (project->key_root + (minor ? 3 : 0)) % 12;
    const int sf = (major * 7 + 5) % 12 - 5;
    const uint8_t data[2] = {(uint8_t)(int8_t)sf, (uint8_t)minor};

    meta(events, 0, DAW_SMF_META_KEY, data, 2, 1);
  }

  uint32_t us = 0;
  uint32_t num = 0;
  uint32_t den = 0;

  for (size_t i = 0; i < project->tempo.n; i++) {
    const DAW_TEMPO_SEG *seg = &project->tempo.segs[i];
    const int64_t end =
        i + 1 < project->tempo.n ? project->tempo.segs[i + 1].tick : INT64_MAX;

    if (end <= from || seg->tick >= to) {
      continue;
    }

    const int64_t at = seg->tick > from ? seg->tick - from : 0;
    if (seg->beats_per_bar != num || seg->beat_unit != den) {
      num = seg->beats_per_bar;
      den = seg->beat_unit ? seg->beat_unit : 4;
      const uint8_t color[4] = {(uint8_t)num, (uint8_t)__builtin_ctz(den),
                                (uint8_t)(96 / den ? 96 / den : 1), 8};

      meta(events, at, DAW_SMF_META_METER, color, 4, 1);
    }

    const uint32_t bits = us_of(seg->rate, project->rate);
    if (bits != us) {
      us = bits;
      const uint8_t color[3] = {(uint8_t)(bits >> 16), (uint8_t)(bits >> 8),
                                (uint8_t)bits};

      meta(events, at, DAW_SMF_META_TEMPO, color, 3, 1);
    }
  }

  for (size_t i = 0; markers && i < project->n_markers; i++) {
    const DAW_MARKER *marker = &project->markers[i];
    if (marker->tick >= from && marker->tick < to && marker->name) {
      meta(events, marker->tick - from, DAW_SMF_META_MARKER, marker->name,
           (uint32_t)strlen(marker->name), 0);
    }
  }
}

/* --- the file --------------------------------------------------------------
 */

typedef struct {
  size_t audio, muted, lanes;
  char fx[256];
} LEFT;

static void name(EVS *events, const char *text) {
  if (text && text[0]) {
    meta(events, 0, DAW_SMF_META_NAME, text, (uint32_t)strlen(text), 0);
  }
}

/* track `track`'s song events over [from, to) into `events`; what it wrote of
 * them */
static size_t track_out(EVS *events, NOTES_OUT *nl, const DAW_PROJECT *project,
                        const DAW_TRACK *track, int64_t from, int64_t to,
                        LEFT *left) {
  const uint8_t ch = channel_of(track);
  size_t made = 0;

  for (size_t c = 0; c < track->n_clips; c++) {
    const DAW_CLIP *clip = track->clips[c];
    if (clip->muted) {
      left->muted++;
      continue;
    }

    int64_t end = clip->start + clip->length;
    end = end < project->length ? end : project->length;
    end = end < to ? end : to;
    const int64_t lo = from > clip->start ? from - clip->start : 0;

    if (end - clip->start > lo) {
      made += clip_out(events, nl, ch, clip, clip->start - from, lo,
                       end - clip->start);
    }
  }

  for (size_t i = 0; i < track->n_envs; i++) {
    const DAW_ENVELOPE *env = track->envs[i];
    if (!env->n_points) {
      continue;
    }

    const DAW_LEARN *learn = env->kind == DAW_AUTO_DEVICE && !env->by_id
                                 ? learn_of(project, env)
                                 : NULL;
    DAW_DEVICE *device;
    const DAW_PARAM_INFO *info =
        learn ? daw_env_info(project, track, env, &device) : NULL;
    const size_t was = events->n;

    if (!info || learn->kind == DAW_LEARN_NOTE ||
        !learned(events, env, learn, info, from, to)) {
      left->lanes++;
    }

    made += events->n - was;
  }

  return made;
}

/* a track's notes collected written, the list emptied for the next; *mpe
 * counts the tracks written as MPE */
static void notes_out(EVS *events, NOTES_OUT *nl, uint8_t ch, size_t *mpe) {
  *mpe += (size_t)notes(events, ch, nl->e, nl->n);
  nl->n = 0;
}

int daw_smf_write(const DAW_PROJECT *project, const DAW_SMF_OUT *smf_out,
                  uint8_t **out, size_t *count, char *err, size_t errlen,
                  char *warn, size_t warnlen) {
  *out = NULL;
  *count = 0;

  if (warn && warnlen) {
    warn[0] = '\0';
  }

  const DAW_CLIP *only = smf_out ? smf_out->clip : NULL;
  const DAW_TRACK *owner = NULL;

  for (size_t track_index = 0;
       only && !owner && track_index < project->n_tracks; track_index++) {
    for (size_t c = 0; c < project->tracks[track_index]->n_clips; c++) {
      owner = project->tracks[track_index]->clips[c] == only
                  ? project->tracks[track_index]
                  : owner;
    }
  }

  if (only && (!owner || owner->kind != DAW_TRACK_MIDI)) {
    snprintf(err, errlen, "not a MIDI clip of the song");
    return 0;
  }

  int64_t from = 0;
  int64_t to = project->length;

  if (only) {
    from = only->start;
    to = only->start + only->length;
  }

  else if (smf_out && smf_out->to > smf_out->from) {
    from = smf_out->from > 0 ? smf_out->from : 0;
    to = smf_out->to;
  }

  BUF bytes = {NULL, 0, 0, 1};
  EVS events = {NULL, 0, 0, 1};
  NOTES_OUT nl = {NULL, 0, 0, 1};
  size_t mpe = 0;
  LEFT left = {0};
  size_t tracks = 1;
  size_t wrote = 0;

  put(&bytes, "MThd", 4);
  be32(&bytes, 6);
  put(&bytes, (const uint8_t[]){0, 1, 0, 0, DAW_PPQN >> 8, DAW_PPQN & 0xff}, 6);
  /* the whole song's: every point and marker, past its end too */
  const int whole = !only && !(smf_out && smf_out->to > smf_out->from);
  conductor(&events, project, from, whole ? INT64_MAX : to, !only);
  int64_t cend = to - from;

  for (size_t i = 0; i < events.n; i++) {
    cend = events.e[i].tick > cend ? events.e[i].tick : cend;
  }

  chunk(&bytes, &events, cend);
  for (size_t ti = 0; ti < project->n_tracks && bytes.ok && events.ok && nl.ok;
       ti++) {
    const DAW_TRACK *track = project->tracks[ti];
    if (only && track != owner) {
      continue;
    }

    if (track->kind == DAW_TRACK_AUDIO) {
      left.audio += track->n_clips > 0;
      continue;
    }

    if (track->kind != DAW_TRACK_MIDI) {
      continue;
    }

    events.n = 0;
    name(&events, only && only->name[0] ? only->name : track->name);
    const uint8_t ch = channel_of(track);
    size_t made =
        only ? clip_out(&events, &nl, ch, only, 0, 0, only->length)
             : track_out(&events, &nl, project, track, from, to, &left);

    if (!made || !nl.ok) {
      nl.n = 0;
      continue;
    }

    notes_out(&events, &nl, ch, &mpe);
    if (midi_fx(&track->chain)) {
      const size_t len = strlen(left.fx);
      snprintf(left.fx + len, sizeof left.fx - len, "%s%s", len ? ", " : "",
               track->name ? track->name : "?");
    }

    int64_t end = 0;
    for (size_t i = 0; i < events.n; i++) {
      end = events.e[i].tick > end ? events.e[i].tick : end;
    }

    chunk(&bytes, &events, end);
    tracks++;
    wrote += made;
  }

  const int ok = bytes.ok && events.ok && nl.ok;
  free(events.e);
  free(nl.e);

  if (!ok) {
    free(bytes.b);
    snprintf(err, errlen, "out of memory");
    return 0;
  }

  if (!wrote) {
    free(bytes.b);
    snprintf(err, errlen,
             only ? "the clip has nothing in it to write"
                  : "no MIDI in it to write (no notes, "
                    "controllers or SysEx)");
    return 0;
  }

  bytes.b[10] = (uint8_t)(tracks >> 8);
  bytes.b[11] = (uint8_t)tracks;

  if (mpe) {
    say(warn, warnlen,
        "%zu track%s with note expressions written as MPE (lower zone, "
        "channels 2-16)",
        mpe, mpe == 1 ? "" : "s");
  }

  if (left.fx[0]) {
    say(warn, warnlen, "MIDI effects not applied: %s", left.fx);
  }

  if (left.lanes) {
    say(warn, warnlen, "%zu automation lane%s with no learned CC left out",
        left.lanes, left.lanes == 1 ? "" : "s");
  }

  if (left.muted) {
    say(warn, warnlen, "%zu muted clip%s left out", left.muted,
        left.muted == 1 ? "" : "s");
  }

  if (left.audio) {
    say(warn, warnlen, "%zu audio track%s left out", left.audio,
        left.audio == 1 ? "" : "s");
  }

  *out = bytes.b;
  *count = bytes.n;
  return 1;
}

int daw_smf_export(const DAW_PROJECT *project, const DAW_SMF_OUT *smf_out,
                   const char *path, char *err, size_t errlen, char *warn,
                   size_t warnlen) {
  uint8_t *bytes;
  size_t len;

  if (!daw_smf_write(project, smf_out, &bytes, &len, err, errlen, warn,
                     warnlen)) {
    return 0;
  }

  const int ok = daw_file_write(path, bytes, len, err, errlen);
  free(bytes);
  return ok;
}
