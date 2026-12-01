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
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(warn + used, len - used - 1, fmt, ap);
  va_end(ap);
  used = strlen(warn);
  warn[used] = '\n';
  warn[used + 1] = '\0';
}

/* --- a track's events ------------------------------------------------------ */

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

static EV *add(EVS *v, int64_t tick, uint8_t cls) {
  if (!v->ok) {
    return NULL;
  }
  if (v->n == v->cap) {
    const size_t c = v->cap ? 2 * v->cap : 256;
    EV *a = realloc(v->e, c * sizeof *a);
    if (!a) {
      v->ok = 0;
      return NULL;
    }
    v->e = a;
    v->cap = c;
  }
  EV *e = &v->e[v->n];
  *e = (EV){.tick = tick, .cls = cls, .seq = (uint32_t)v->n};
  v->n++;
  return e;
}

static void msg(EVS *v, int64_t tick, uint8_t cls, uint8_t kind,
                uint16_t number, uint8_t st, uint8_t d1, uint8_t d2, int n) {
  EV *e = add(v, tick, cls);
  if (e) {
    e->kind = kind;
    e->number = number;
    e->msg[0] = st;
    e->msg[1] = d1;
    e->msg[2] = d2;
    e->n = (uint8_t)n;
  }
}

static int ev_cmp(const void *a, const void *b) {
  const EV *x = a, *y = b;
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
static void ctl(EVS *v, int64_t tick, uint8_t ch, uint8_t kind, uint16_t number,
                uint32_t q) {
  const uint8_t cc = (uint8_t)(0xb0 | ch);
  switch (kind) {
  case DAW_EV_CC:
    if (number == 6 || number == 38 || number == 96 || number == 97) {
      msg(v, tick, CLS_CTL, kind, number, cc, 101, 127, 3);
      msg(v, tick, CLS_CTL, kind, number, cc, 100, 127, 3);
    }
    msg(v, tick, CLS_CTL, kind, number, cc, (uint8_t)number, (uint8_t)q, 3);
    break;
  case DAW_EV_RPN:
  case DAW_EV_NRPN: {
    const int r = kind == DAW_EV_RPN;
    msg(v, tick, CLS_CTL, kind, number, cc, r ? 101 : 99,
        (uint8_t)(number >> 7 & 0x7f), 3);
    msg(v, tick, CLS_CTL, kind, number, cc, r ? 100 : 98,
        (uint8_t)(number & 0x7f), 3);
    msg(v, tick, CLS_CTL, kind, number, cc, 6, (uint8_t)(q >> 7 & 0x7f), 3);
    msg(v, tick, CLS_CTL, kind, number, cc, 38, (uint8_t)(q & 0x7f), 3);
    break;
  }
  case DAW_EV_CC14: /* its MSB, then its LSB */
    msg(v, tick, CLS_CTL, kind, number, 0xb0 | ch, number,
        (uint8_t)(q >> 7 & 0x7f), 3);
    msg(v, tick, CLS_CTL, kind, number, 0xb0 | ch, (uint8_t)(number + 32),
        (uint8_t)(q & 0x7f), 3);
    break;
  case DAW_EV_BEND:
    msg(v, tick, CLS_CTL, kind, number, 0xe0 | ch, (uint8_t)(q & 0x7f),
        (uint8_t)(q >> 7 & 0x7f), 3);
    break;
  case DAW_EV_PRESSURE:
    msg(v, tick, CLS_CTL, kind, number, 0xd0 | ch, (uint8_t)q, 0, 2);
    break;
  case DAW_EV_PROGRAM:
    msg(v, tick, CLS_CTL, kind, number, 0xc0 | ch, (uint8_t)q, 0, 2);
    break;
  default:
    break;
  }
}

/* a clip lane's n points as the score plays them (score.c's lane()), from
 * lo to end (ticks from the clip's start), at `at` + its ticks */
static void lane(EVS *v, uint8_t ch, int64_t at, const DAW_CLIP_CTL *pts,
                 size_t n, int64_t lo, int64_t end) {
  const uint8_t kind = pts[0].kind;
  const uint16_t number = pts[0].number;
  int64_t last = -1;
  size_t k = 0;
  for (int64_t tick = lo; tick < end;) {
    while (k < n && pts[k].tick <= tick) {
      k++;
    }
    DAW_CTL_EVENT ev;
    const int64_t q =
        daw_clip_ctl_event(kind, number, daw_clip_ctl_at(pts, n, tick), &ev);
    if (q != last) {
      ctl(v, at + tick, ch, kind, number, (uint32_t)q);
    }
    last = q;
    if (k >= n) {
      break;
    }
    const int moves = k > 0 && kind != DAW_EV_PROGRAM &&
                      pts[k - 1].shape != DAW_AUTO_HOLD &&
                      (pts[k - 1].value != pts[k].value ||
                       pts[k - 1].shape >= DAW_AUTO_PULSE);
    const int64_t grid = (tick / DAW_SCORE_CTL_GRID + 1) * DAW_SCORE_CTL_GRID;
    tick = moves && grid < pts[k].tick ? grid : pts[k].tick;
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
static size_t clip_out(EVS *v, NOTES_OUT *nl, uint8_t ch, const DAW_CLIP *c,
                       int64_t at, int64_t lo, int64_t end) {
  const size_t was = v->n;
  for (size_t i = 0; i < c->n_ctls;) {
    size_t n = 1;
    while (i + n < c->n_ctls && c->ctls[i + n].kind == c->ctls[i].kind &&
           c->ctls[i + n].number == c->ctls[i].number) {
      n++;
    }
    if (daw_clip_ctl_lane_ok(c->ctls[i].kind, c->ctls[i].number)) {
      lane(v, ch, at, c->ctls + i, n, lo, end);
    }
    i += n;
  }
  for (size_t i = 0; i < c->n_sysex; i++) {
    const DAW_CLIP_SYSEX *m = &c->sysex[i];
    if (m->tick < lo || m->tick >= end) {
      continue;
    }
    EV *e = add(v, at + m->tick, CLS_CTL);
    if (e) {
      e->kind = DAW_EV_SYSEX;
      e->data = c->sx_data + m->at;
      e->len = m->len;
    }
  }
  const size_t had = nl->n;
  for (size_t i = 0; i < c->n_notes && nl->ok; i++) {
    const DAW_NOTE *nt = &c->notes[i];
    int64_t off = nt->start + nt->length;
    off = off < end ? off : end;
    if (nt->start < lo || nt->start >= off || nt->pitch > 127) {
      continue;
    }
    if (nl->n == nl->cap) {
      const size_t cap = nl->cap ? 2 * nl->cap : 256;
      NOTE_OUT *a = realloc(nl->e, cap * sizeof *a);
      if (!a) {
        nl->ok = 0;
        break;
      }
      nl->e = a;
      nl->cap = cap;
    }
    nl->e[nl->n] = (NOTE_OUT){at + nt->start, at + off, c, nt, nl->n};
    nl->n++;
  }
  return v->n - was + nl->n - had;
}

/* the track's notes collected (notes()) */
static int by_on(const void *a, const void *b) {
  const NOTE_OUT *x = a, *y = b;
  if (x->on != y->on) {
    return x->on < y->on ? -1 : 1;
  }
  return x->seq < y->seq ? -1 : (x->seq > y->seq);
}

/* expression d's value v as its message's value: a bend's 14 bits over
 * MPE's 48 semitones (midi.c's rounding), a pressure's or CC 74's 7 */
static uint32_t expr_q(int d, float v) {
  if (d == DAW_EXPR_PITCH) {
    const float r = v / DAW_EXPR_PITCH_MAX * 8192.0f + 8192.5f;
    return r <= 0.0f ? 0 : r >= 16383.0f ? 16383 : (uint32_t)r;
  }
  const float r = v * 127.0f + 0.5f;
  return r <= 0.0f ? 0 : r >= 127.0f ? 127 : (uint32_t)r;
}

static void expr_msg(EVS *v, int64_t tick, uint8_t cls, uint8_t ch, int d,
                     uint32_t q) {
  if (d == DAW_EXPR_PITCH) {
    msg(v, tick, cls, DAW_EV_BEND, 0, 0xe0 | ch, (uint8_t)(q & 0x7f),
        (uint8_t)(q >> 7), 3);
  } else if (d == DAW_EXPR_PRESSURE) {
    msg(v, tick, cls, DAW_EV_PRESSURE, 0, 0xd0 | ch, (uint8_t)q, 0, 2);
  } else {
    msg(v, tick, cls, DAW_EV_CC, 74, 0xb0 | ch, 74, (uint8_t)q, 3);
  }
}

/* RPN n's data entry v (MSB; the LSB 0 where lsb) on ch at tick 0, then
 * the null RPN */
static void rpn(EVS *v, uint8_t ch, uint8_t n, uint8_t val, int lsb) {
  const uint8_t cc[][2] = {{101, 0}, {100, n}, {6, val}, {38, 0},
                           {101, 127}, {100, 127}};
  for (int i = 0; i < 6; i++) {
    if (i != 3 || lsb) {
      msg(v, 0, CLS_CTL, DAW_EV_CC, 0, 0xb0 | ch, cc[i][0], cc[i][1], 3);
    }
  }
}

/* the collected notes out: on ch as they came, or -- one has curves -- as
 * MPE's lower zone (m7 e5b): its configuration first (15 note channels,
 * their bend 48), each note on a channel of 2-16 of its own (the one
 * free longest, else the one ending first), its curves that channel's
 * bend, pressure and CC 74 -- its start just before its on, a value the
 * channel already has not again; 1 if MPE */
static int notes(EVS *v, uint8_t ch, NOTE_OUT *e, size_t n) {
  int mpe = 0;
  for (size_t i = 0; i < n && !mpe; i++) {
    mpe = daw_note_ex_has(e[i].clip, e[i].note);
  }
  if (mpe) {
    /* the track's controllers onto the master channel */
    for (size_t i = 0; i < v->n; i++) {
      EV *x = &v->e[i];
      if (!x->meta && !x->data && x->n && (x->msg[0] & 0x0f) == ch) {
        x->msg[0] &= 0xf0;
      }
    }
    rpn(v, 0, 6, 15, 0);
    rpn(v, 1, 0, (uint8_t)DAW_EXPR_PITCH_MAX, 1);
    if (n > 1) {
      qsort(e, n, sizeof *e, by_on);
    }
  }
  int64_t until[16];
  uint32_t has[16][DAW_EXPRS];
  for (int c = 0; c < 16; c++) {
    until[c] = INT64_MIN;
    for (int d = 0; d < DAW_EXPRS; d++) {
      has[c][d] = expr_q(d, 0.0f);
    }
  }
  for (size_t i = 0; i < n; i++) {
    const NOTE_OUT *o = &e[i];
    uint8_t c = ch;
    if (mpe) {
      c = 1;
      for (uint8_t k = 2; k < 16; k++) {
        const int free_k = until[k] <= o->on, free_c = until[c] <= o->on;
        c = free_k != free_c ? (free_k ? k : c) : until[k] < until[c] ? k : c;
      }
      until[c] = o->off > until[c] ? o->off : until[c];
      for (int d = 0; d < DAW_EXPRS; d++) {
        size_t first;
        const size_t np =
            daw_note_ex_lane(o->clip, o->note->ex, (uint8_t)d, &first);
        const DAW_NOTE_EXPR *pts = o->clip->ex + first;
        size_t k = 0;
        for (int64_t tick = 0; o->on + tick < o->off;) {
          while (k < np && pts[k].tick <= tick) {
            k++;
          }
          const uint32_t q =
              expr_q(d, np ? (float)daw_note_ex_at(pts, np, tick) : 0.0f);
          if (q != has[c][d]) {
            expr_msg(v, o->on + tick, tick ? CLS_CTL : CLS_PRE, c, d, q);
            has[c][d] = q;
          }
          if (k >= np) {
            break;
          }
          const int moves = k > 0 && pts[k - 1].shape != DAW_AUTO_HOLD &&
                            (pts[k - 1].value != pts[k].value ||
                             pts[k - 1].shape >= DAW_AUTO_PULSE);
          const int64_t grid =
              (tick / DAW_SCORE_CTL_GRID + 1) * DAW_SCORE_CTL_GRID;
          tick = moves && grid < pts[k].tick ? grid : pts[k].tick;
        }
      }
    }
    const uint8_t pitch = o->note->pitch;
    long vel = lroundf(o->note->velocity * 127.0f);
    vel = vel < 1 ? 1 : vel > 127 ? 127 : vel;
    msg(v, o->on, CLS_ON, 0, pitch, 0x90 | c, pitch, (uint8_t)vel, 3);
    msg(v, o->off, CLS_OFF, 0, pitch, 0x80 | c, pitch, 64, 3);
  }
  return mpe;
}

/* an automation lane driven by learned controller l, from `from` to `to`
 * (the song's ticks), as l's CC; 0 when it maps onto none (a range with
 * no travel) */
static int learned(EVS *v, const DAW_ENVELOPE *e, const DAW_LEARN *l,
                   const DAW_PARAM_INFO *info, int64_t from, int64_t to) {
  const double n0 = daw_param_to_norm(info, l->min);
  const double n1 = daw_param_to_norm(info, l->max);
  if (n0 == n1) {
    return 0;
  }
  const int wide = l->kind == DAW_LEARN_CC14;
  const uint8_t kind = wide ? DAW_EV_CC14 : DAW_EV_CC;
  const uint32_t steps = wide ? 16383 : 127;
  int64_t last = -1;
  size_t k = 0;
  for (int64_t tick = from; tick < to;) {
    while (k < e->n_points && e->points[k].tick <= tick) {
      k++;
    }
    double t = (daw_env_at(e, tick) - n0) / (n1 - n0);
    t = t < 0.0 ? 0.0 : t > 1.0 ? 1.0 : t;
    const int64_t q = (int64_t)floor(t * steps + 0.5);
    if (q != last) {
      ctl(v, tick - from, l->channel & 0x0f, kind, l->number, (uint32_t)q);
    }
    last = q;
    if (k >= e->n_points) {
      break;
    }
    const DAW_AUTO_POINT *a = k ? &e->points[k - 1] : NULL;
    const int moves = a && a->shape != DAW_AUTO_HOLD &&
                      (a->value != e->points[k].value ||
                       a->shape >= DAW_AUTO_PULSE);
    const int64_t grid = (tick / DAW_SCORE_CTL_GRID + 1) * DAW_SCORE_CTL_GRID;
    tick = moves && grid < e->points[k].tick ? grid : e->points[k].tick;
  }
  return 1;
}

/* --- the track's channel, what it can't write -------------------------- */

/* t's channel (0-15): its first sender's, its input's, else 0 */
static uint8_t channel_of(const DAW_TRACK *t) {
  for (size_t i = 0; i < t->chain.n_devices; i++) {
    const DAW_DEVICE *d = t->chain.devices[i];
    const int k = d->type->sends_midi ? daw_param_index(d->type, "channel")
                                      : -1;
    if (k >= 0) {
      const long c = lroundf(d->params[k]);
      return (uint8_t)(c < 1 ? 0 : c > 16 ? 15 : c - 1);
    }
  }
  return t->midi_channel >= 1 && t->midi_channel <= 16
             ? (uint8_t)(t->midi_channel - 1)
             : 0;
}

/* whether chain has a MIDI effect that changes what it's given (MIDI Out
 * passes its notes on) */
static int midi_fx(const DAW_CHAIN *c) {
  for (size_t i = 0; i < c->n_devices; i++) {
    const DAW_DEVICE *d = c->devices[i];
    if (d->type->role == DAW_ROLE_MIDI && !d->type->sends_midi) {
      return 1;
    }
    for (size_t k = 0; k < d->n_chains; k++) {
      if (midi_fx(d->chains[k])) {
        return 1;
      }
    }
  }
  return 0;
}

static const DAW_LEARN *learn_of(const DAW_PROJECT *p, const DAW_ENVELOPE *e) {
  for (size_t i = 0; i < p->n_learn; i++) {
    const DAW_LEARN *l = &p->learn[i];
    if (!l->by_id && l->device == e->device && l->param == e->param) {
      return l;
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

static void put(BUF *o, const void *d, size_t n) {
  if (!o->ok) {
    return;
  }
  if (o->n + n > o->cap) {
    size_t c = o->cap ? o->cap : 4096;
    while (c < o->n + n) {
      c *= 2;
    }
    uint8_t *a = realloc(o->b, c);
    if (!a) {
      o->ok = 0;
      return;
    }
    o->b = a;
    o->cap = c;
  }
  memcpy(o->b + o->n, d, n);
  o->n += n;
}

static void put1(BUF *o, uint8_t c) { put(o, &c, 1); }

static void be32(BUF *o, uint32_t x) {
  const uint8_t b[4] = {(uint8_t)(x >> 24), (uint8_t)(x >> 16),
                        (uint8_t)(x >> 8), (uint8_t)x};
  put(o, b, 4);
}

static void vlq(BUF *o, uint64_t x) {
  uint8_t b[10];
  int n = 0;
  b[n++] = (uint8_t)(x & 0x7f);
  while (x >>= 7) {
    b[n++] = (uint8_t)(0x80 | (x & 0x7f));
  }
  while (n--) {
    put1(o, b[n]);
  }
}

/* a delta of d ticks: past a delta's four bytes (2^28 - 1), empty text
 * metas in between */
#define DELTA_MAX 0x0fffffffu

static void delta(BUF *o, uint64_t d) {
  while (d > DELTA_MAX) {
    vlq(o, DELTA_MAX);
    put(o, (const uint8_t[]){0xff, DAW_SMF_META_TEXT, 0x00}, 3);
    d -= DELTA_MAX;
  }
  vlq(o, d);
}

/* v's events, sorted, as an MTrk chunk ending at `end` at least */
static void chunk(BUF *o, EVS *v, int64_t end) {
  if (v->n > 1) {
    qsort(v->e, v->n, sizeof *v->e, ev_cmp);
  }
  put(o, "MTrk", 4);
  const size_t len_at = o->n;
  be32(o, 0);
  int64_t now = 0;
  for (size_t i = 0; i < v->n; i++) {
    const EV *e = &v->e[i];
    delta(o, (uint64_t)(e->tick - now));
    now = e->tick;
    if (e->meta) {
      put1(o, 0xff);
      put1(o, e->meta);
      vlq(o, e->len);
      put(o, e->data ? e->data : e->own, e->len);
    } else if (e->data) { /* a SysEx: F0, its length, the rest */
      put1(o, 0xf0);
      vlq(o, e->len - 1);
      put(o, e->data + 1, e->len - 1);
    } else {
      put(o, e->msg, e->n);
    }
  }
  /* its end no further than a reader takes (smf.h's DAW_SMF_TICKS) */
  end = end < DAW_SMF_TICKS ? end : DAW_SMF_TICKS;
  delta(o, (uint64_t)(end > now ? end - now : 0));
  put(o, (const uint8_t[]){0xff, 0x2f, 0x00}, 3);
  if (o->ok) {
    const uint32_t len = (uint32_t)(o->n - len_at - 4);
    o->b[len_at] = (uint8_t)(len >> 24);
    o->b[len_at + 1] = (uint8_t)(len >> 16);
    o->b[len_at + 2] = (uint8_t)(len >> 8);
    o->b[len_at + 3] = (uint8_t)len;
  }
}

static void meta(EVS *v, int64_t tick, uint8_t type, const void *d,
                 uint32_t len, int own) {
  EV *e = add(v, tick, CLS_CTL);
  if (e) {
    e->meta = type;
    e->len = len;
    if (own) {
      memcpy(e->own, d, len);
    } else {
      e->data = d;
    }
  }
}

/* microseconds a quarter note at t, rounded, in the meta's 24 bits */
static uint32_t us_of(DAW_TEMPO t, uint32_t rate) {
  const unsigned __int128 num = (unsigned __int128)t.num * DAW_PPQN * 1000000u;
  const unsigned __int128 den = (unsigned __int128)t.den * rate;
  const unsigned __int128 us = den ? (num + den / 2) / den : 500000;
  return us < 1 ? 1 : us > 0xffffff ? 0xffffff : (uint32_t)us;
}

/* the tempo map over [from, to), the song's key (Major or Minor: what a
 * key signature says) and the markers there (markers: 1) */
static void conductor(EVS *v, const DAW_PROJECT *p, int64_t from, int64_t to,
                      int markers) {
  const int minor = p->key_scale == daw_scale_find("Minor");
  if ((minor || p->key_scale == daw_scale_find("Major")) &&
      p->key_root >= 0 && p->key_root < 12) {
    /* its major's sharps, -5 (Db) .. 6 (F#): 7 a fifth, its own inverse */
    const int major = (p->key_root + (minor ? 3 : 0)) % 12;
    const int sf = (major * 7 + 5) % 12 - 5;
    const uint8_t d[2] = {(uint8_t)(int8_t)sf, (uint8_t)minor};
    meta(v, 0, DAW_SMF_META_KEY, d, 2, 1);
  }
  uint32_t us = 0, num = 0, den = 0;
  for (size_t i = 0; i < p->tempo.n; i++) {
    const DAW_TEMPO_SEG *g = &p->tempo.segs[i];
    const int64_t end = i + 1 < p->tempo.n ? p->tempo.segs[i + 1].tick
                                           : INT64_MAX;
    if (end <= from || g->tick >= to) {
      continue;
    }
    const int64_t at = g->tick > from ? g->tick - from : 0;
    if (g->beats_per_bar != num || g->beat_unit != den) {
      num = g->beats_per_bar;
      den = g->beat_unit ? g->beat_unit : 4;
      const uint8_t d[4] = {(uint8_t)num, (uint8_t)__builtin_ctz(den),
                            (uint8_t)(96 / den ? 96 / den : 1), 8};
      meta(v, at, DAW_SMF_META_METER, d, 4, 1);
    }
    const uint32_t u = us_of(g->rate, p->rate);
    if (u != us) {
      us = u;
      const uint8_t d[3] = {(uint8_t)(u >> 16), (uint8_t)(u >> 8),
                            (uint8_t)u};
      meta(v, at, DAW_SMF_META_TEMPO, d, 3, 1);
    }
  }
  for (size_t i = 0; markers && i < p->n_markers; i++) {
    const DAW_MARKER *m = &p->markers[i];
    if (m->tick >= from && m->tick < to && m->name) {
      meta(v, m->tick - from, DAW_SMF_META_MARKER, m->name,
           (uint32_t)strlen(m->name), 0);
    }
  }
}

/* --- the file -------------------------------------------------------------- */

typedef struct {
  size_t audio, muted, lanes;
  char fx[256];
} LEFT;

static void name(EVS *v, const char *s) {
  if (s && s[0]) {
    meta(v, 0, DAW_SMF_META_NAME, s, (uint32_t)strlen(s), 0);
  }
}

/* track t's song events over [from, to) into v; what it wrote of them */
static size_t track_out(EVS *v, NOTES_OUT *nl, const DAW_PROJECT *p,
                        const DAW_TRACK *t, int64_t from, int64_t to,
                        LEFT *left) {
  const uint8_t ch = channel_of(t);
  size_t made = 0;
  for (size_t c = 0; c < t->n_clips; c++) {
    const DAW_CLIP *cl = t->clips[c];
    if (cl->muted) {
      left->muted++;
      continue;
    }
    int64_t end = cl->start + cl->length;
    end = end < p->length ? end : p->length;
    end = end < to ? end : to;
    const int64_t lo = from > cl->start ? from - cl->start : 0;
    if (end - cl->start > lo) {
      made += clip_out(v, nl, ch, cl, cl->start - from, lo, end - cl->start);
    }
  }
  for (size_t i = 0; i < t->n_envs; i++) {
    const DAW_ENVELOPE *e = t->envs[i];
    if (!e->n_points) {
      continue;
    }
    const DAW_LEARN *l =
        e->kind == DAW_AUTO_DEVICE && !e->by_id ? learn_of(p, e) : NULL;
    DAW_DEVICE *dev;
    const DAW_PARAM_INFO *info = l ? daw_env_info(p, t, e, &dev) : NULL;
    const size_t was = v->n;
    if (!info || l->kind == DAW_LEARN_NOTE ||
        !learned(v, e, l, info, from, to)) {
      left->lanes++;
    }
    made += v->n - was;
  }
  return made;
}

/* a track's notes collected written, the list emptied for the next; *mpe
 * counts the tracks written as MPE */
static void notes_out(EVS *v, NOTES_OUT *nl, uint8_t ch, size_t *mpe) {
  *mpe += (size_t)notes(v, ch, nl->e, nl->n);
  nl->n = 0;
}

int daw_smf_write(const DAW_PROJECT *p, const DAW_SMF_OUT *o, uint8_t **out,
                  size_t *n, char *err, size_t errlen, char *warn,
                  size_t warnlen) {
  *out = NULL;
  *n = 0;
  if (warn && warnlen) {
    warn[0] = '\0';
  }
  const DAW_CLIP *only = o ? o->clip : NULL;
  const DAW_TRACK *owner = NULL;
  for (size_t t = 0; only && !owner && t < p->n_tracks; t++) {
    for (size_t c = 0; c < p->tracks[t]->n_clips; c++) {
      owner = p->tracks[t]->clips[c] == only ? p->tracks[t] : owner;
    }
  }
  if (only && (!owner || owner->kind != DAW_TRACK_MIDI)) {
    snprintf(err, errlen, "not a MIDI clip of the song");
    return 0;
  }
  int64_t from = 0, to = p->length;
  if (only) {
    from = only->start;
    to = only->start + only->length;
  } else if (o && o->to > o->from) {
    from = o->from > 0 ? o->from : 0;
    to = o->to;
  }
  BUF b = {NULL, 0, 0, 1};
  EVS v = {NULL, 0, 0, 1};
  NOTES_OUT nl = {NULL, 0, 0, 1};
  size_t mpe = 0;
  LEFT left = {0};
  size_t tracks = 1, wrote = 0;
  put(&b, "MThd", 4);
  be32(&b, 6);
  put(&b, (const uint8_t[]){0, 1, 0, 0, DAW_PPQN >> 8, DAW_PPQN & 0xff}, 6);
  /* the whole song's: every point and marker, past its end too */
  const int whole = !only && !(o && o->to > o->from);
  conductor(&v, p, from, whole ? INT64_MAX : to, !only);
  int64_t cend = to - from;
  for (size_t i = 0; i < v.n; i++) {
    cend = v.e[i].tick > cend ? v.e[i].tick : cend;
  }
  chunk(&b, &v, cend);
  for (size_t ti = 0; ti < p->n_tracks && b.ok && v.ok && nl.ok; ti++) {
    const DAW_TRACK *t = p->tracks[ti];
    if (only && t != owner) {
      continue;
    }
    if (t->kind == DAW_TRACK_AUDIO) {
      left.audio += t->n_clips > 0;
      continue;
    }
    if (t->kind != DAW_TRACK_MIDI) {
      continue;
    }
    v.n = 0;
    name(&v, only && only->name[0] ? only->name : t->name);
    const uint8_t ch = channel_of(t);
    size_t made = only ? clip_out(&v, &nl, ch, only, 0, 0, only->length)
                       : track_out(&v, &nl, p, t, from, to, &left);
    if (!made || !nl.ok) {
      nl.n = 0;
      continue;
    }
    notes_out(&v, &nl, ch, &mpe);
    if (midi_fx(&t->chain)) {
      const size_t u = strlen(left.fx);
      snprintf(left.fx + u, sizeof left.fx - u, "%s%s", u ? ", " : "",
               t->name ? t->name : "?");
    }
    int64_t end = 0;
    for (size_t i = 0; i < v.n; i++) {
      end = v.e[i].tick > end ? v.e[i].tick : end;
    }
    chunk(&b, &v, end);
    tracks++;
    wrote += made;
  }
  const int ok = b.ok && v.ok && nl.ok;
  free(v.e);
  free(nl.e);
  if (!ok) {
    free(b.b);
    snprintf(err, errlen, "out of memory");
    return 0;
  }
  if (!wrote) {
    free(b.b);
    snprintf(err, errlen, only ? "the clip has nothing in it to write"
                               : "no MIDI in it to write (no notes, "
                                 "controllers or SysEx)");
    return 0;
  }
  b.b[10] = (uint8_t)(tracks >> 8);
  b.b[11] = (uint8_t)tracks;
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
    say(warn, warnlen,
        "%zu automation lane%s with no learned CC left out", left.lanes,
        left.lanes == 1 ? "" : "s");
  }
  if (left.muted) {
    say(warn, warnlen, "%zu muted clip%s left out", left.muted,
        left.muted == 1 ? "" : "s");
  }
  if (left.audio) {
    say(warn, warnlen, "%zu audio track%s left out", left.audio,
        left.audio == 1 ? "" : "s");
  }
  *out = b.b;
  *n = b.n;
  return 1;
}

int daw_smf_export(const DAW_PROJECT *p, const DAW_SMF_OUT *o,
                   const char *path, char *err, size_t errlen, char *warn,
                   size_t warnlen) {
  uint8_t *b;
  size_t n;
  if (!daw_smf_write(p, o, &b, &n, err, errlen, warn, warnlen)) {
    return 0;
  }
  const int ok = daw_file_write(path, b, n, err, errlen);
  free(b);
  return ok;
}
