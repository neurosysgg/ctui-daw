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

/* every track's tempos, meters and markers, in the order they come; 0 out
 * of memory */
static int conductor(DAW_PROJECT *p, const DAW_SMF *s, char *warn,
                     size_t warnlen) {
  size_t n = 0;
  for (size_t t = 0; t < s->n_tracks; t++) {
    for (size_t i = 0; i < s->tracks[t].n; i++) {
      const DAW_SMF_EVENT *e = &s->tracks[t].ev[i];
      n += e->status == 0xff && (e->d1 == DAW_SMF_META_TEMPO ||
                                 e->d1 == DAW_SMF_META_METER ||
                                 e->d1 == DAW_SMF_META_MARKER);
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
                                e->d1 == DAW_SMF_META_MARKER)) {
        v[n] = (TIMED){e->tick, (uint32_t)n, e};
        n++;
      }
    }
  }
  qsort(v, n, sizeof *v, by_tick);
  uint32_t us = 500000, num = 4, den = 4;
  int ok = 1, bad_meter = 0, tempos = 0;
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
      }
    }
    if (ok && (tick == 0 || us != was_us || num != was_num || den != was_den)) {
      ok = daw_tempo_map_set_meter(&p->tempo, tick, rate_of(us, p->rate), num,
                                   den);
    }
  }
  free(v);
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
} OPEN;

typedef struct {
  OPEN at[16][128][RING];
  uint8_t n[16][128];
  uint8_t pedal[16];
} HELD;

typedef struct {
  DAW_CLIP *c;
  DAW_CLIP_CTL *pts;
  size_t n_pts, cap_pts;
  int64_t last; /* past the last event, ticks */
  int ok;
} VOICE;

static void note_out(VOICE *v, uint8_t pitch, const OPEN *o, int64_t end) {
  end = end > o->tick ? end : o->tick + 1; /* a tick long at least */
  if (v->ok && !daw_clip_note(v->c, o->tick, end - o->tick, pitch,
                              o->velocity)) {
    v->ok = 0;
  }
  v->last = end > v->last ? end : v->last;
}

/* ring (ch, pitch)'s entry k ended at tick and taken out */
static void end_at(VOICE *v, HELD *h, int ch, int pitch, int k, int64_t tick) {
  OPEN *r = h->at[ch][pitch];
  note_out(v, (uint8_t)pitch, &r[k], tick);
  memmove(r + k, r + k + 1, (size_t)(h->n[ch][pitch] - k - 1) * sizeof *r);
  h->n[ch][pitch]--;
}

static void note_on(VOICE *v, HELD *h, int ch, int pitch, float vel,
                    int64_t tick) {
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
  h->at[ch][pitch][h->n[ch][pitch]++] = (OPEN){tick, vel, 0};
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

static void point(VOICE *v, uint8_t kind, uint8_t number, int64_t tick,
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

typedef struct {
  size_t poly, sysex_bad;
} COUNTS;

/* track t's events of channel ch (-1 every channel, SysEx with them) into
 * v's clip; 0 out of memory */
static int voice(VOICE *v, HELD *h, const DAW_SMF *s, const DAW_SMF_TRACK *t,
                 int ch, int sysex, COUNTS *n) {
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
        (ch >= 0 && (e->status & 0x0f) != ch)) {
      continue;
    }
    const int c = e->status & 0x0f;
    const int64_t tick = e->tick;
    int lane = 1; /* past the last event: for the clip's end */
    switch (e->status & 0xf0) {
    case 0x80:
    case 0x90: /* an on at velocity 0 is an off */
      if ((e->status & 0xf0) == 0x90 && e->d2) {
        note_on(v, h, c, e->d1, (float)e->d2 / 127.0f, tick);
      } else {
        note_off(v, h, c, e->d1, tick);
      }
      lane = 0;
      break;
    case 0xa0:
      n->poly++;
      lane = 0;
      break;
    case 0xb0:
      if (e->d1 == DAW_MIDI_CC_SUSTAIN) {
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
      } else {
        point(v, DAW_EV_CC, e->d1, tick, (float)e->d2 / 127.0f);
      }
      break;
    case 0xc0:
      point(v, DAW_EV_PROGRAM, 0, tick, (float)e->d1 / 127.0f);
      break;
    case 0xd0:
      point(v, DAW_EV_PRESSURE, 0, tick, (float)e->d1 / 127.0f);
      break;
    case 0xe0:
      point(v, DAW_EV_BEND, 0, tick,
            (float)((e->d2 << 7) | e->d1) / 16383.0f);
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
  if (v->c->n_notes > 1) {
    qsort(v->c->notes, v->c->n_notes, sizeof *v->c->notes, by_start);
  }
  return v->ok;
}

/* --- the project ---------------------------------------------------------- */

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
    if (!split && (chs & (chs - 1))) {
      say(warn, warnlen, "track %zu%s%s%s: its channels played as one", ti + 1,
          name[0] ? " (" : "", name, name[0] ? ")" : "");
    }
    for (int c = split ? 0 : -1; ok && c < (split ? 16 : 0); c++) {
      if (split && !(chs & (1u << c)) && !(sx && c == 0 && !chs)) {
        continue;
      }
      /* format 0's SysEx with its first channel's */
      const int first = split ? (chs ? c == __builtin_ctz(chs) : 1) : 1;
      char tn[96];
      if (split && name[0]) {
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
      VOICE v = {cl, NULL, 0, 0, 0, 1};
      ok = voice(&v, h, s, t, split && chs ? c : -1, first, &n);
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
