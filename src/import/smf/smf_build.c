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
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(warn + used, len - used - 1, fmt, ap);
  va_end(ap);
  used = strlen(warn);
  warn[used] = '\n';
  warn[used + 1] = '\0';
}

/* a meta's text as a name: UTF-8 kept where it is UTF-8, other bytes '?',
 * controls as spaces, cut at cap; "" for none */
static void text_of(const DAW_SMF *s, const DAW_SMF_EVENT *e, char *out,
                    size_t cap) {
  const uint8_t *b = s->bytes + e->at;
  size_t o = 0;
  for (uint32_t i = 0; i < e->len && o + 5 < cap;) {
    const uint8_t c = b[i];
    int n = c < 0x80 ? 1 : (c & 0xe0) == 0xc0 ? 2 : (c & 0xf0) == 0xe0 ? 3
                          : (c & 0xf8) == 0xf0 ? 4 : 0;
    for (int k = 1; n && k < n; k++) {
      n = i + (uint32_t)k < e->len && (b[i + k] & 0xc0) == 0x80 ? n : 0;
    }
    if (n > 1) {
      memcpy(out + o, b + i, (size_t)n);
      o += (size_t)n;
      i += (uint32_t)n;
      continue;
    }
    out[o++] = n == 0 ? '?' : c < 0x20 || c == 0x7f ? ' ' : (char)c;
    i++;
  }
  while (o && out[o - 1] == ' ') {
    o--;
  }
  out[o] = '\0';
}

/* --- the tempo map -------------------------------------------------------- */

static uint64_t gcd(uint64_t a, uint64_t b) {
  while (b) {
    const uint64_t t = a % b;
    a = b;
    b = t;
  }
  return a;
}

/* us microseconds a quarter note, exact: frames a tick = rate * us /
 * (10^6 * DAW_PPQN) */
static DAW_TEMPO rate_of(uint32_t us, uint32_t rate) {
  uint64_t num = (uint64_t)rate * us, den = 1000000ull * DAW_PPQN;
  const uint64_t g = gcd(num, den);
  return (DAW_TEMPO){num / g, den / g};
}

typedef struct {
  int64_t tick;
  uint32_t order;
  const DAW_SMF_EVENT *e;
} TIMED;

static int by_tick(const void *a, const void *b) {
  const TIMED *x = a, *y = b;
  if (x->tick != y->tick) {
    return x->tick < y->tick ? -1 : 1;
  }
  return x->order < y->order ? -1 : (x->order > y->order);
}

/* every track's tempos, meters, markers and its first key signature (the
 * song has one key), in the order they come; 0 out of memory */
static int conductor(DAW_PROJECT *p, const DAW_SMF *s, char *warn,
                     size_t warnlen) {
  size_t n = 0;
  for (size_t t = 0; t < s->n_tracks; t++) {
    for (size_t i = 0; i < s->tracks[t].n; i++) {
      const DAW_SMF_EVENT *e = &s->tracks[t].ev[i];
      n += e->status == 0xff && (e->d1 == DAW_SMF_META_TEMPO ||
                                 e->d1 == DAW_SMF_META_METER ||
                                 e->d1 == DAW_SMF_META_MARKER ||
                                 e->d1 == DAW_SMF_META_KEY);
    }
  }
  TIMED *v = malloc((n ? n : 1) * sizeof *v);
  if (!v) {
    return 0;
  }
  n = 0;
  for (size_t t = 0; t < s->n_tracks; t++) {
    for (size_t i = 0; i < s->tracks[t].n; i++) {
      const DAW_SMF_EVENT *e = &s->tracks[t].ev[i];
      if (e->status == 0xff && (e->d1 == DAW_SMF_META_TEMPO ||
                                e->d1 == DAW_SMF_META_METER ||
                                e->d1 == DAW_SMF_META_MARKER ||
                                e->d1 == DAW_SMF_META_KEY)) {
        v[n] = (TIMED){e->tick, (uint32_t)n, e};
        n++;
      }
    }
  }
  qsort(v, n, sizeof *v, by_tick);
  uint32_t us = 500000, num = 4, den = 4;
  int ok = 1, bad_meter = 0, tempos = 0, key = -1, key_changes = 0;
  for (size_t i = 0; ok && i < n;) {
    const int64_t tick = v[i].tick;
    const uint32_t was_us = us, was_num = num, was_den = den;
    for (; i < n && v[i].tick == tick; i++) {
      const DAW_SMF_EVENT *e = v[i].e;
      const uint8_t *d = s->bytes + e->at;
      if (e->d1 == DAW_SMF_META_TEMPO && e->len >= 3 && !s->smpte) {
        const uint32_t u = (uint32_t)d[0] << 16 | (uint32_t)d[1] << 8 | d[2];
        us = u ? u : us;
        tempos++;
      } else if (e->d1 == DAW_SMF_META_METER && e->len >= 2) {
        const uint32_t nn = d[0], dd = d[1] < 6 ? 1u << d[1] : 0;
        if (daw_tempo_meter_ok(nn, dd)) {
          num = nn;
          den = dd;
        } else {
          bad_meter++;
        }
      } else if (e->d1 == DAW_SMF_META_MARKER) {
        char name[128];
        text_of(s, e, name, sizeof name);
        ok = daw_marker_add(p, tick, name[0] ? name : "Marker");
      } else if (e->d1 == DAW_SMF_META_KEY && e->len >= 2) {
        /* sharps (+) or flats (-), then major (0) or minor (1) */
        const int sf = (int8_t)d[0], mi = d[1];
        if (sf >= -7 && sf <= 7 && mi <= 1) {
          const int k = mi << 4 | ((sf * 7 % 12 + 12 + (mi ? 9 : 0)) % 12);
          key_changes += key >= 0 && k != key;
          key = key < 0 ? k : key;
        }
      }
    }
    if (ok && (tick == 0 || us != was_us || num != was_num || den != was_den)) {
      ok = daw_tempo_map_set_meter(&p->tempo, tick, rate_of(us, p->rate), num,
                                   den);
    }
  }
  free(v);
  if (key >= 0) {
    const int sc = daw_scale_find(key >> 4 ? "Minor" : "Major");
    p->key_root = key & 15;
    p->key_scale = sc > 0 ? sc : 0;
  }
  if (key_changes) {
    say(warn, warnlen, "%d key change%s: the first key kept", key_changes,
        key_changes == 1 ? "" : "s");
  }
  if (s->smpte) {
    say(warn, warnlen, "timed in SMPTE frames: played at 120 BPM%s",
        tempos ? " (its tempos ignored)" : "");
  }
  if (bad_meter) {
    say(warn, warnlen, "%d time signature%s it can't have: left out",
        bad_meter, bad_meter == 1 ? "" : "s");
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

static void note_out(VOICE *v, uint8_t pitch, const OPEN *o, int64_t end) {
  end = end > o->tick ? end : o->tick + 1; /* a tick long at least */
  if (v->ok && !daw_clip_note(v->c, o->tick, end - o->tick, pitch,
                              o->velocity)) {
    v->ok = 0;
  }
  if (v->ok) {
    v->c->notes[v->c->n_notes - 1].ex = o->key;
  }
  v->last = end > v->last ? end : v->last;
}

/* a point of note o's curve d at tick (the file's) */
static void ex_point(VOICE *v, const OPEN *o, int d, int64_t tick,
                     float value) {
  if (!v->ok) {
    return;
  }
  if (v->n_ex == v->cap_ex) {
    const size_t c = v->cap_ex ? 2 * v->cap_ex : 64;
    DAW_NOTE_EXPR *a = realloc(v->ex, c * sizeof *a);
    if (!a) {
      v->ok = 0;
      return;
    }
    v->ex = a;
    v->cap_ex = c;
  }
  v->ex[v->n_ex] = (DAW_NOTE_EXPR){
      o->key, (uint8_t)d, DAW_AUTO_HOLD, value, (float)v->n_ex, tick - o->tick};
  v->n_ex++;
}

/* ring (ch, pitch)'s entry k ended at tick and taken out */
static void end_at(VOICE *v, HELD *h, int ch, int pitch, int k, int64_t tick) {
  OPEN *r = h->at[ch][pitch];
  note_out(v, (uint8_t)pitch, &r[k], tick);
  memmove(r + k, r + k + 1, (size_t)(h->n[ch][pitch] - k - 1) * sizeof *r);
  h->n[ch][pitch]--;
}

static void note_on(VOICE *v, HELD *h, int ch, int pitch, float vel,
                    int64_t tick, int member) {
  /* one held by the pedal struck again ends there; past the room, the
   * oldest */
  for (int k = h->n[ch][pitch]; k-- > 0;) {
    if (h->at[ch][pitch][k].released) {
      end_at(v, h, ch, pitch, k, tick);
    }
  }
  if (h->n[ch][pitch] == RING) {
    end_at(v, h, ch, pitch, 0, tick);
  }
  OPEN *o = &h->at[ch][pitch][h->n[ch][pitch]++];
  *o = (OPEN){tick, vel, 0, member ? ++v->keys : 0};
  /* its start the channel's values now: a curve holds its first point's
   * value before it */
  for (int d = 0; member && d < DAW_EXPRS; d++) {
    ex_point(v, o, d, tick, h->ex[ch][d]);
  }
}

/* note channel ch's expression d now value: each of its notes' */
static void expr_in(VOICE *v, HELD *h, int ch, int pitch, int d, float value,
                    int64_t tick) {
  if (pitch < 0) {
    h->ex[ch][d] = value;
  }
  for (int p = pitch < 0 ? 0 : pitch; p < (pitch < 0 ? 128 : pitch + 1); p++) {
    for (int k = 0; k < h->n[ch][p]; k++) {
      ex_point(v, &h->at[ch][p][k], d, tick, value);
    }
  }
}

static void note_off(VOICE *v, HELD *h, int ch, int pitch, int64_t tick) {
  for (int k = 0; k < h->n[ch][pitch]; k++) {
    if (!h->at[ch][pitch][k].released) {
      if (h->pedal[ch]) {
        h->at[ch][pitch][k].released = 1;
      } else {
        end_at(v, h, ch, pitch, k, tick);
      }
      return;
    }
  }
}

/* channel ch's notes ended at tick: the released ones (the pedal up), or
 * all of them */
static void end_all(VOICE *v, HELD *h, int ch, int released, int64_t tick) {
  for (int p = 0; p < 128; p++) {
    for (int k = h->n[ch][p]; k-- > 0;) {
      if (!released || h->at[ch][p][k].released) {
        end_at(v, h, ch, p, k, tick);
      }
    }
  }
}

static void point(VOICE *v, uint8_t kind, uint16_t number, int64_t tick,
                  float value) {
  if (!v->ok) {
    return;
  }
  if (v->n_pts == v->cap_pts) {
    const size_t c = v->cap_pts ? 2 * v->cap_pts : 64;
    DAW_CLIP_CTL *a = realloc(v->pts, c * sizeof *a);
    if (!a) {
      v->ok = 0;
      return;
    }
    v->pts = a;
    v->cap_pts = c;
  }
  v->pts[v->n_pts++] =
      (DAW_CLIP_CTL){kind, number, DAW_AUTO_HOLD, value, 0.0f, tick};
}

/* track t's CC at *i through its channel's RPN / NRPN state: 0 not the
 * state's (a CC as it came), 1 a parameter number's part, 2 a data entry
 * -- a point of its parameter's lane, an LSB straight after its MSB (same
 * channel and tick) taken with it, *i moved past it */
static int rpn(VOICE *v, HELD *h, const DAW_SMF_TRACK *t, size_t *i,
               int64_t tick) {
  const DAW_SMF_EVENT *e = &t->ev[*i];
  DAW_MIDI_PARAM *p = &h->param[e->status & 0x0f];
  DAW_CTL_EVENT ev;
  const int r = daw_midi_param_in(p, e->d1, e->d2, &ev);
  if (r == DAW_MIDI_PARAM_CC) {
    return 0;
  }
  if (r == DAW_MIDI_PARAM_EVENT) {
    if (e->d1 == 6 && *i + 1 < t->n && t->ev[*i + 1].status == e->status &&
        t->ev[*i + 1].tick == tick && t->ev[*i + 1].d1 == 38) {
      (*i)++;
      daw_midi_param_in(p, 38, t->ev[*i].d2, &ev);
    }
    point(v, ev.kind, ev.number, tick, ev.value);
    return 2;
  }
  return 1;
}

static int by_lane(const void *a, const void *b) {
  const DAW_CLIP_CTL *x = a, *y = b;
  if (x->kind != y->kind || x->number != y->number) {
    return x->kind != y->kind ? (int)x->kind - (int)y->kind
                              : (int)x->number - (int)y->number;
  }
  /* the order made kept at a tick (lanes() put it in curve) */
  return x->tick != y->tick   ? (x->tick < y->tick ? -1 : 1)
         : x->curve != y->curve ? (x->curve < y->curve ? -1 : 1)
                                : 0;
}

/* the points into the clip, by lane and tick, two at a tick at most (its
 * first and last) */
static void lanes(VOICE *v) {
  if (!v->ok || !v->n_pts) {
    return;
  }
  /* the order made, for the sort (exact in a float below 2^24: the most
   * events a file has) */
  for (size_t i = 0; i < v->n_pts; i++) {
    v->pts[i].curve = (float)i; /* the order made, for the sort */
  }
  qsort(v->pts, v->n_pts, sizeof *v->pts, by_lane);
  size_t k = 0;
  for (size_t i = 0; i < v->n_pts; i++) {
    const DAW_CLIP_CTL *p = &v->pts[i];
    const int same = i > 0 && p[-1].kind == p->kind &&
                     p[-1].number == p->number && p[-1].tick == p->tick;
    const int next = i + 1 < v->n_pts && p[1].kind == p->kind &&
                     p[1].number == p->number && p[1].tick == p->tick;
    if (!same || !next) { /* a run's first and last */
      v->pts[k] = *p;
      v->pts[k].curve = 0.0f;
      k++;
    }
  }
  v->c->ctls = v->pts;
  v->c->n_ctls = k;
  v->c->cap_ctls = v->cap_pts;
  v->pts = NULL;
}

static int by_start(const void *a, const void *b) {
  const DAW_NOTE *x = a, *y = b;
  if (x->start != y->start) {
    return x->start < y->start ? -1 : 1;
  }
  return (int)x->pitch - (int)y->pitch;
}

static int by_curve(const void *a, const void *b) {
  const DAW_NOTE_EXPR *x = a, *y = b;
  if (x->note != y->note || x->dim != y->dim) {
    return x->note != y->note ? (x->note < y->note ? -1 : 1)
                              : (int)x->dim - (int)y->dim;
  }
  return x->tick != y->tick   ? (x->tick < y->tick ? -1 : 1)
         : x->curve != y->curve ? (x->curve < y->curve ? -1 : 1)
                                : 0;
}

/* the points into the clip's curves: by note, dimension and tick, the
 * last at a tick, a value the curve already has left out, a curve that
 * never leaves its rest none; a note with none keyless */
static void curves(VOICE *v) {
  DAW_CLIP *c = v->c;
  if (!v->ok || !v->n_ex) {
    for (size_t i = 0; i < c->n_notes; i++) {
      c->notes[i].ex = 0;
    }
    return;
  }
  qsort(v->ex, v->n_ex, sizeof *v->ex, by_curve);
  size_t k = 0;
  for (size_t i = 0; i < v->n_ex;) {
    size_t j = i;
    int moves = 0;
    while (j < v->n_ex && v->ex[j].note == v->ex[i].note &&
           v->ex[j].dim == v->ex[i].dim) {
      moves |= v->ex[j].value != 0.0f;
      j++;
    }
    for (size_t r = i; moves && r < j; r++) {
      const DAW_NOTE_EXPR *e = &v->ex[r];
      if ((r + 1 < j && v->ex[r + 1].tick == e->tick) ||
          (k > 0 && v->ex[k - 1].note == e->note &&
           v->ex[k - 1].dim == e->dim && v->ex[k - 1].value == e->value)) {
        continue;
      }
      v->ex[k] = *e;
      v->ex[k].curve = 0.0f;
      k++;
    }
    i = j;
  }
  c->ex = v->ex;
  c->n_ex = k;
  c->cap_ex = v->cap_ex;
  v->ex = NULL;
  for (size_t i = 0; i < c->n_notes; i++) {
    size_t first;
    int any = 0;
    for (uint8_t d = 0; c->notes[i].ex && d < DAW_EXPRS && !any; d++) {
      any = daw_note_ex_lane(c, c->notes[i].ex, d, &first) > 0;
    }
    c->notes[i].ex = any ? c->notes[i].ex : 0;
  }
}

typedef struct {
  size_t poly, sysex_bad;
} COUNTS;

/* track t's events of the channels in mask (a bit each; SysEx with them
 * where sysex) into v's clip, the zone z's note channels' bend, pressure
 * and CC 74 their notes' curves; 0 out of memory */
static int voice(VOICE *v, HELD *h, const DAW_SMF *s, const DAW_SMF_TRACK *t,
                 unsigned mask, int sysex, const ZONE *z, COUNTS *n) {
  memset(h, 0, sizeof *h);
  int64_t end = 0;
  for (size_t i = 0; i < t->n && v->ok; i++) {
    const DAW_SMF_EVENT *e = &t->ev[i];
    end = e->tick > end ? e->tick : end;
    if (e->status == 0xf0) {
      if (!sysex) {
        continue;
      }
      if (!e->len || !daw_midi_sysex_ok(s->bytes + e->at, e->len)) {
        n->sysex_bad++;
        continue;
      }
      if (daw_clip_sysex_add(v->c, e->tick, s->bytes + e->at, e->len) < 0) {
        v->ok = 0;
      }
      v->last = e->tick + 1 > v->last ? e->tick + 1 : v->last;
      continue;
    }
    if (e->status < 0x80 || e->status >= 0xf0 ||
        !(mask & (1u << (e->status & 0x0f)))) {
      continue;
    }
    const int c = e->status & 0x0f;
    const int64_t tick = e->tick;
    const int member = (z->members >> c) & 1;
    int lane = 1; /* past the last event: for the clip's end */
    int taken;
    switch (e->status & 0xf0) {
    case 0x80:
    case 0x90: /* an on at velocity 0 is an off */
      if ((e->status & 0xf0) == 0x90 && e->d2) {
        note_on(v, h, c, e->d1, (float)e->d2 / 127.0f, tick, member);
      } else {
        note_off(v, h, c, e->d1, tick);
      }
      lane = 0;
      break;
    case 0xa0:
      if (member) {
        expr_in(v, h, c, e->d1, DAW_EXPR_PRESSURE, (float)e->d2 / 127.0f,
                tick);
      } else {
        n->poly++;
      }
      lane = 0;
      break;
    case 0xb0:
      if (member && e->d1 == 74) {
        expr_in(v, h, c, -1, DAW_EXPR_TIMBRE, (float)e->d2 / 127.0f, tick);
        lane = 0;
      } else if (((z->chans >> c) & 1) &&
                 (e->d1 == 6 || e->d1 == 38 ||
                  (e->d1 >= 98 && e->d1 <= 101))) {
        lane = 0; /* the zone's configuration, its bend range: no lane */
      } else if (e->d1 == DAW_MIDI_CC_SUSTAIN) {
        h->pedal[c] = e->d2 >= 64;
        if (!h->pedal[c]) {
          end_all(v, h, c, 1, tick);
        }
        lane = 0;
      } else if (e->d1 == 120 || e->d1 == 123) {
        end_all(v, h, c, 0, tick); /* all sound / notes off */
        lane = 0;
      } else if (e->d1 >= 120) {
        lane = 0; /* the channel's modes: no lane */
      } else if ((taken = rpn(v, h, t, &i, tick)) != 0) {
        lane = taken == 2; /* a number's part alone sends nothing */
      } else if (e->d1 < 32 && i + 1 < t->n &&
                 t->ev[i + 1].status == e->status &&
                 t->ev[i + 1].tick == tick && t->ev[i + 1].d1 == e->d1 + 32) {
        /* an MSB, its LSB straight after: one 14-bit point (a lane's
         * pair as written) */
        point(v, DAW_EV_CC14, e->d1, tick,
              (float)(e->d2 << 7 | t->ev[i + 1].d2) / 16383.0f);
        i++;
      } else {
        point(v, DAW_EV_CC, e->d1, tick, (float)e->d2 / 127.0f);
      }
      break;
    case 0xc0:
      point(v, DAW_EV_PROGRAM, 0, tick, (float)e->d1 / 127.0f);
      break;
    case 0xd0:
      if (member) {
        expr_in(v, h, c, -1, DAW_EXPR_PRESSURE, (float)e->d1 / 127.0f, tick);
        lane = 0;
      } else {
        point(v, DAW_EV_PRESSURE, 0, tick, (float)e->d1 / 127.0f);
      }
      break;
    case 0xe0:
      if (member) { /* midi.c's -1..1, over the zone's range */
        const float b = (float)((e->d2 << 7 | e->d1) - 8192) / 8192.0f;
        expr_in(v, h, c, -1, DAW_EXPR_PITCH,
                daw_expr_clamp(DAW_EXPR_PITCH, b * z->bend), tick);
        lane = 0;
      } else {
        point(v, DAW_EV_BEND, 0, tick,
              (float)((e->d2 << 7) | e->d1) / 16383.0f);
      }
      break;
    default:
      lane = 0;
      break;
    }
    if (lane) {
      v->last = tick + 1 > v->last ? tick + 1 : v->last;
    }
  }
  /* what's still sounding ends at the track's end */
  for (int c = 0; c < 16; c++) {
    end_all(v, h, c, 0, end);
  }
  lanes(v);
  free(v->pts);
  v->pts = NULL;
  curves(v);
  free(v->ex);
  v->ex = NULL;
  if (v->c->n_notes > 1) {
    qsort(v->c->notes, v->c->n_notes, sizeof *v->c->notes, by_start);
  }
  return v->ok;
}

/* --- the project ---------------------------------------------------------- */

/* the file's MPE zone: its first configuration message (RPN 6 on channel
 * 1 or 16, more than no note channels) in any track, the notes' bend range
 * an RPN 0 on one of its note channels (else MPE's 48); zone DAW_MPE_OFF
 * when there's none */
static ZONE zone_of(const DAW_SMF *s) {
  ZONE z = {DAW_MPE_OFF, 0, 0, (float)DAW_MPE_BEND};
  int bend[16];
  for (int c = 0; c < 16; c++) {
    bend[c] = -1;
  }
  for (size_t t = 0; t < s->n_tracks; t++) {
    uint8_t msb[16], lsb[16];
    memset(msb, 127, sizeof msb);
    memset(lsb, 127, sizeof lsb);
    for (size_t i = 0; i < s->tracks[t].n; i++) {
      const DAW_SMF_EVENT *e = &s->tracks[t].ev[i];
      const int c = e->status & 0x0f;
      if ((e->status & 0xf0) != 0xb0) {
        continue;
      }
      if (e->d1 == 101 || e->d1 == 99) {
        msb[c] = e->d1 == 101 ? e->d2 : 127; /* an NRPN: none selected */
        lsb[c] = e->d1 == 101 ? lsb[c] : 127;
      } else if (e->d1 == 100 || e->d1 == 98) {
        lsb[c] = e->d1 == 100 ? e->d2 : 127;
      } else if (e->d1 == 6 && msb[c] == 0 && lsb[c] == 6 &&
                 (c == 0 || c == 15) && e->d2 && !z.zone) {
        z.zone = c == 0 ? DAW_MPE_LOWER : DAW_MPE_UPPER;
        const int n = e->d2 > 15 ? 15 : e->d2;
        for (int k = 0; k < n; k++) {
          z.members |= 1u << (c == 0 ? 1 + k : 14 - k);
        }
        z.chans = z.members | 1u << c;
      } else if (e->d1 == 6 && msb[c] == 0 && lsb[c] == 0 && bend[c] < 0) {
        bend[c] = e->d2;
      }
    }
  }
  for (int c = 0; c < 16; c++) {
    if (((z.members >> c) & 1) && bend[c] > 0) {
      z.bend = (float)bend[c];
      break;
    }
  }
  return z;
}

/* the channels track t plays on (a bit each), whether it has SysEx */
static unsigned channels(const DAW_SMF_TRACK *t, int *sysex) {
  unsigned m = 0;
  *sysex = 0;
  for (size_t i = 0; i < t->n; i++) {
    const uint8_t st = t->ev[i].status;
    m |= st >= 0x80 && st < 0xf0 ? 1u << (st & 0x0f) : 0;
    *sysex |= st == 0xf0 && t->ev[i].len > 0;
  }
  return m;
}

static void name_of(const DAW_SMF *s, const DAW_SMF_TRACK *t, char *out,
                    size_t cap) {
  out[0] = '\0';
  for (int want = DAW_SMF_META_NAME; want <= DAW_SMF_META_INSTRUMENT &&
                                     !out[0];
       want++) {
    for (size_t i = 0; i < t->n && !out[0]; i++) {
      if (t->ev[i].status == 0xff && t->ev[i].d1 == want) {
        text_of(s, &t->ev[i], out, cap);
      }
    }
  }
}

/* the bar line at or after tick (a bar at least) */
static int64_t bar_after(const DAW_TEMPO_MAP *m, int64_t tick) {
  const DAW_TEMPO_SEG *g = daw_tempo_map_at(m, tick > 0 ? tick - 1 : 0);
  const int64_t bar = daw_tempo_seg_bar(g);
  const int64_t from = tick - g->tick;
  const int64_t end = g->tick + (from + bar - 1) / bar * bar;
  return end > 0 ? end : bar;
}

DAW_PROJECT *daw_smf_project(const DAW_SMF *s, uint32_t rate, char *err,
                             size_t errlen, char *warn, size_t warnlen) {
  if (warn && warnlen) {
    warn[0] = '\0';
  }
  DAW_PROJECT *p = daw_project_new(rate);
  HELD *h = malloc(sizeof *h);
  if (!p || !h || !conductor(p, s, warn, warnlen)) {
    snprintf(err, errlen, "out of memory");
    free(h);
    daw_project_free(p);
    return NULL;
  }
  if (s->format == 2) {
    say(warn, warnlen, "format 2 (patterns): its tracks played together");
  }
  COUNTS n = {0, 0};
  int ok = 1, made = 0;
  const ZONE z = zone_of(s);
  for (size_t ti = 0; ok && ti < s->n_tracks; ti++) {
    const DAW_SMF_TRACK *t = &s->tracks[ti];
    int sx;
    const unsigned chs = channels(t, &sx);
    if (!chs && !sx) {
      continue; /* the conductor's, or empty */
    }
    char name[64];
    name_of(s, t, name, sizeof name);
    const int split = s->format == 0;
    if (!split && (chs & (chs - 1)) && (chs & ~z.chans)) {
      say(warn, warnlen, "track %zu%s%s%s: its channels played as one", ti + 1,
          name[0] ? " (" : "", name, name[0] ? ")" : "");
    }
    for (int c = split ? 0 : -1; ok && c < (split ? 16 : 0); c++) {
      if (split && !(chs & (1u << c)) && !(sx && c == 0 && !chs)) {
        continue;
      }
      /* format 0's MPE zone one track, at its first channel played */
      const int in_zone = split && ((z.chans >> c) & 1);
      if (in_zone && c != __builtin_ctz(z.chans & chs)) {
        continue;
      }
      /* format 0's SysEx with its first channel's */
      const int first = split ? (chs ? c == __builtin_ctz(chs) : 1) : 1;
      char tn[96];
      if (in_zone) {
        snprintf(tn, sizeof tn, "%s%sMPE", name, name[0] ? " " : "");
      } else if (split && name[0]) {
        snprintf(tn, sizeof tn, "%s %d", name, c + 1);
      } else if (split) {
        snprintf(tn, sizeof tn, "Channel %d", c + 1);
      } else if (name[0]) {
        snprintf(tn, sizeof tn, "%s", name);
      } else {
        snprintf(tn, sizeof tn, "Track %d", made + 1);
      }
      DAW_TRACK *tr = daw_track_add(p, tn, DAW_TRACK_MIDI, -1);
      DAW_CLIP *cl = tr ? daw_clip_add(tr, 0, 1) : NULL;
      if (!cl || !daw_chain_add(&tr->chain, "daw.synth")) {
        ok = 0;
        break;
      }
      VOICE v = {cl, NULL, 0, 0, 0, 1, NULL, 0, 0, 0};
      const unsigned mask = in_zone       ? z.chans
                            : split && chs ? 1u << c
                                           : 0xffffu;
      ok = voice(&v, h, s, t, mask, first, &z, &n);
      cl->length = bar_after(&p->tempo, v.last);
      p->length = cl->length > p->length ? cl->length : p->length;
      made++;
    }
  }
  free(h);
  if (!ok) {
    snprintf(err, errlen, "out of memory");
    daw_project_free(p);
    return NULL;
  }
  if (!made) {
    snprintf(err, errlen, "nothing in it plays (no notes, controllers or "
                          "SysEx)");
    daw_project_free(p);
    return NULL;
  }
  if (!p->length) {
    p->length = bar_after(&p->tempo, 1);
  }
  if (z.zone) {
    say(warn, warnlen,
        "MPE (%s zone, %d note channels): their bend, pressure and CC 74 "
        "the notes' curves",
        z.zone == DAW_MPE_LOWER ? "lower" : "upper",
        __builtin_popcount(z.members));
  }
  if (n.poly) {
    say(warn, warnlen, "%zu poly pressure event%s left out", n.poly,
        n.poly == 1 ? "" : "s");
  }
  if (n.sysex_bad) {
    say(warn, warnlen, "%zu SysEx message%s broken: left out", n.sysex_bad,
        n.sysex_bad == 1 ? "" : "s");
  }
  if (s->cut) {
    say(warn, warnlen, "%zu track%s cut short: what came before kept", s->cut,
        s->cut == 1 ? "" : "s");
  }
  if (s->skipped) {
    say(warn, warnlen, "%zu byte%s that made no event skipped", s->skipped,
        s->skipped == 1 ? "" : "s");
  }
  return p;
}

DAW_PROJECT *daw_smf_import(const char *path, uint32_t rate, char *err,
                            size_t errlen, char *warn, size_t warnlen) {
  DAW_SMF s;
  if (!daw_smf_read(path, &s, err, errlen)) {
    return NULL;
  }
  DAW_PROJECT *p = daw_smf_project(&s, rate, err, errlen, warn, warnlen);
  daw_smf_free(&s);
  return p;
}
