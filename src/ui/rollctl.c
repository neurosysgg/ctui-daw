/* A clip's controller lanes in the piano roll (roll.h's last section):
 * their names, their values as they're sent, the new-lane menu, a lane
 * to and from an envelope. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "engine/automation.h"
#include "engine/midi.h"
#include "engine/tempo.h"
#include "import/syx.h"
#include "roll.h"

int daw_roll_lanes(const DAW_CLIP *c, DAW_ROLL_LANE *out, int max) {
  int n = 0;
  for (size_t i = 0; i < c->n_ctls && n < max; i++) {
    const DAW_CLIP_CTL *k = &c->ctls[i];
    if (i == 0 || k->kind != c->ctls[i - 1].kind ||
        k->number != c->ctls[i - 1].number) {
      out[n++] = (DAW_ROLL_LANE){k->kind, k->number};
    }
  }
  if (c->n_sysex && n < max) {
    out[n++] = (DAW_ROLL_LANE){DAW_EV_SYSEX, 0};
  }
  int has[DAW_EXPRS] = {0};
  for (size_t i = 0; i < c->n_ex; i++) {
    has[c->ex[i].dim < DAW_EXPRS ? c->ex[i].dim : 0] = 1;
  }
  for (int d = 0; d < DAW_EXPRS && n < max; d++) {
    if (has[d]) {
      out[n++] = (DAW_ROLL_LANE){DAW_EV_EXPR, (uint8_t)d};
    }
  }
  return n;
}

static const struct {
  uint8_t number;
  const char *name;
} CC_NAMES[] = {{1, "Mod wheel"},   {2, "Breath"},   {4, "Foot"},
                {5, "Glide time"},  {7, "Volume"},   {10, "Pan"},
                {11, "Expression"}, {64, "Sustain"}, {65, "Glide"},
                {71, "Resonance"},  {72, "Release"}, {73, "Attack"},
                {74, "Cutoff"},     {91, "Reverb"},  {93, "Chorus"}};
#define N_CC_NAMES (sizeof CC_NAMES / sizeof *CC_NAMES)

static const char *cc_name(uint16_t number) {
  for (size_t i = 0; i < N_CC_NAMES; i++) {
    if (CC_NAMES[i].number == number) {
      return CC_NAMES[i].name;
    }
  }
  return NULL;
}

/* the registered parameters MIDI 1.0 names (the MPE one MPE's) */
static const char *rpn_name(uint16_t number) {
  static const char *const NAMES[] = {
      "Bend range",  "Fine tune", "Coarse tune", "Tuning program",
      "Tuning bank", "Mod depth", "MPE"};
  return number < sizeof NAMES / sizeof *NAMES ? NAMES[number] : NULL;
}

void daw_roll_lane_name(DAW_ROLL_LANE l, int brief, char *buf, size_t len) {
  const char *nm = cc_name(l.number);
  switch (l.kind) {
  case DAW_EV_BEND:
    snprintf(buf, len, "Bend");
    break;
  case DAW_EV_PRESSURE:
    snprintf(buf, len, brief ? "Prs" : "Pressure");
    break;
  case DAW_EV_PROGRAM:
    snprintf(buf, len, brief ? "Prg" : "Program");
    break;
  case DAW_EV_SYSEX:
    snprintf(buf, len, brief ? "SysX" : "SysEx");
    break;
  case DAW_EV_EXPR: {
    static const char *const FULL[DAW_EXPRS] = {"Note pitch", "Note pressure",
                                                "Note timbre"};
    static const char *const BRIEF[DAW_EXPRS] = {"NPtch", "NPrs", "NTmbr"};
    const uint8_t d = l.number < DAW_EXPRS ? l.number : 0;
    snprintf(buf, len, "%s", brief ? BRIEF[d] : FULL[d]);
    break;
  }
  case DAW_EV_CC14:
    snprintf(buf, len, brief ? "C%u" : "CC14 %u%s%s", l.number,
             nm && !brief ? " " : "", nm && !brief ? nm : "");
    break;
  case DAW_EV_RPN: {
    const char *r = rpn_name(l.number);
    if (brief) {
      snprintf(buf, len, "R%u", l.number);
    } else if (l.number >> 7) {
      snprintf(buf, len, "RPN %u (%u:%u)", l.number, (unsigned)l.number >> 7,
               l.number & 127u);
    } else {
      snprintf(buf, len, "RPN %u%s%s", l.number, r ? " " : "", r ? r : "");
    }
    break;
  }
  case DAW_EV_NRPN:
    if (brief) {
      snprintf(buf, len, "N%u", l.number);
    } else {
      snprintf(buf, len, "NRPN %u (%u:%u)", l.number, (unsigned)l.number >> 7,
               l.number & 127u);
    }
    break;
  default:
    snprintf(buf, len, brief ? "CC%u" : "CC %u%s%s", l.number,
             nm && !brief ? " " : "", nm && !brief ? nm : "");
    break;
  }
}

void daw_roll_lane_text(DAW_ROLL_LANE l, double v, char *buf, size_t len) {
  DAW_CTL_EVENT ev;
  const uint32_t q = daw_clip_ctl_event(l.kind, l.number, v, &ev);
  if (l.kind == DAW_EV_BEND) {
    snprintf(buf, len, "%+d", (int)q - 8192);
  } else if ((l.kind == DAW_EV_RPN || l.kind == DAW_EV_NRPN) && q & 127u) {
    snprintf(buf, len, "%u:%u", q >> 7, q & 127u);
  } else if (l.kind == DAW_EV_RPN || l.kind == DAW_EV_NRPN) {
    snprintf(buf, len, "%u", q >> 7);
  } else {
    snprintf(buf, len, "%u", q);
  }
}

const DAW_ROLL_LANE *daw_roll_lane_menu(int *n) {
  static DAW_ROLL_LANE menu[4 + DAW_EXPRS + N_CC_NAMES];
  menu[0] = (DAW_ROLL_LANE){DAW_EV_BEND, 0};
  menu[1] = (DAW_ROLL_LANE){DAW_EV_PRESSURE, 0};
  menu[2] = (DAW_ROLL_LANE){DAW_EV_PROGRAM, 0};
  menu[3] = (DAW_ROLL_LANE){DAW_EV_SYSEX, 0};
  for (int d = 0; d < DAW_EXPRS; d++) {
    menu[4 + d] = (DAW_ROLL_LANE){DAW_EV_EXPR, (uint8_t)d};
  }
  for (size_t i = 0; i < N_CC_NAMES; i++) {
    menu[4 + DAW_EXPRS + i] = (DAW_ROLL_LANE){DAW_EV_CC, CC_NAMES[i].number};
  }
  *n = (int)(4 + DAW_EXPRS + N_CC_NAMES);
  return menu;
}

/* a number at *s (spaces before it skipped), or MSB:LSB where colon:
 * *s moved past it; -1 none, or past max */
static long lane_number(const char **s, int colon, long max) {
  while (**s == ' ') {
    (*s)++;
  }
  char *end;
  long n = strtol(*s, &end, 10);
  if (end == *s || n < 0) {
    return -1;
  }
  if (colon && *end == ':') {
    const char *l = end + 1;
    const long lsb = strtol(l, &end, 10);
    if (end == l || n > 127 || lsb < 0 || lsb > 127) {
      return -1;
    }
    n = n << 7 | lsb;
  }
  *s = end;
  return n > max ? -1 : n;
}

int daw_roll_lane_parse(const char *s, DAW_ROLL_LANE *out) {
  static const struct {
    const char *word;
    uint8_t kind;
    long max;
  } KINDS[] = {{"cc14", DAW_EV_CC14, 31},
               {"cc", DAW_EV_CC, 127},
               {"nrpn", DAW_EV_NRPN, 16383},
               {"rpn", DAW_EV_RPN, 16383}};
  while (*s == ' ') {
    s++;
  }
  uint8_t kind = DAW_EV_CC;
  long max = 127;
  for (size_t i = 0; i < sizeof KINDS / sizeof *KINDS; i++) {
    const size_t n = strlen(KINDS[i].word);
    if (!strncasecmp(s, KINDS[i].word, n)) {
      kind = KINDS[i].kind;
      max = KINDS[i].max;
      s += n;
      break;
    }
  }
  const long n =
      lane_number(&s, kind == DAW_EV_RPN || kind == DAW_EV_NRPN, max);
  while (*s == ' ') {
    s++;
  }
  if (n < 0 || *s) {
    return 0;
  }
  *out = (DAW_ROLL_LANE){kind, (uint16_t)n};
  return 1;
}

float daw_roll_lane_rest(DAW_ROLL_LANE l) {
  return l.kind == DAW_EV_BEND ? 0.5f : 0.0f;
}

int daw_roll_lane_env(const DAW_CLIP *c, DAW_ROLL_LANE l, DAW_ENVELOPE *e) {
  memset(e, 0, sizeof *e);
  size_t first;
  const size_t n = daw_clip_ctl_lane(c, l.kind, l.number, &first);
  if (!n) {
    return 1;
  }
  e->points = malloc(n * sizeof *e->points);
  if (!e->points) {
    return 0;
  }
  for (size_t i = 0; i < n; i++) {
    const DAW_CLIP_CTL *k = &c->ctls[first + i];
    e->points[i] = (DAW_AUTO_POINT){k->tick, k->value, k->curve, k->shape};
  }
  e->n_points = e->cap_points = n;
  return 1;
}

int daw_roll_lane_store(DAW_HISTORY *h, DAW_CLIP *c, DAW_ROLL_LANE l,
                        const DAW_ENVELOPE *e) {
  size_t first;
  const size_t n = daw_clip_ctl_lane(c, l.kind, l.number, &first);
  const size_t m = e->n_points, total = c->n_ctls - n + m;
  if (total > c->cap_ctls) {
    DAW_CLIP_CTL *a = realloc(c->ctls, total * sizeof *a);
    if (!a) {
      return 0;
    }
    c->ctls = a;
    c->cap_ctls = total;
  }
  daw_edit_touch_array(h, &c->ctls, &c->n_ctls, &c->cap_ctls, sizeof(*c->ctls));
  memmove(c->ctls + first + m, c->ctls + first + n,
          (c->n_ctls - first - n) * sizeof *c->ctls);
  for (size_t i = 0; i < m; i++) {
    const DAW_AUTO_POINT *p = &e->points[i];
    c->ctls[first + i] =
        (DAW_CLIP_CTL){l.kind, l.number, p->shape, p->value, p->curve, p->tick};
  }
  c->n_ctls = total;
  return 1;
}

/* --- a note's expressions (m7 e4) --------------------------------------- */

int daw_roll_expr_note(const DAW_CLIP *c, const DAW_ROLL_SEL *sel, int pitch,
                       int64_t tick) {
  size_t k = 0, one = 0;
  for (size_t i = 0; sel && i < sel->n && i < c->n_notes; i++) {
    if (sel->on[i]) {
      k++;
      one = i;
    }
  }
  return k == 1 ? (int)one : daw_roll_note_at(c, pitch, tick);
}

#define PITCH_SPAN 12.0f

/* the pitch lane's semitones either way */
static float span_of(const DAW_CLIP *c, const DAW_NOTE *n) {
  size_t first;
  const size_t k = daw_note_ex_lane(c, n->ex, DAW_EXPR_PITCH, &first);
  for (size_t i = 0; i < k; i++) {
    const float v = c->ex[first + i].value;
    if (v > PITCH_SPAN || v < -PITCH_SPAN) {
      return DAW_EXPR_PITCH_MAX;
    }
  }
  return PITCH_SPAN;
}

static double norm_of(uint8_t dim, float span, double v) {
  return dim == DAW_EXPR_PITCH ? 0.5 + v / (2.0 * span) : v;
}

static float real_of(uint8_t dim, float span, double x) {
  return daw_expr_clamp(
      dim, dim == DAW_EXPR_PITCH ? (float)((x - 0.5) * 2.0 * span) : (float)x);
}

double daw_roll_expr_at(const DAW_CLIP *c, size_t note, uint8_t dim,
                        int64_t tick) {
  const DAW_NOTE *n = &c->notes[note];
  return norm_of(dim, span_of(c, n),
                 daw_note_ex_value(c, n, dim, tick - n->start));
}

void daw_roll_expr_text(const DAW_CLIP *c, size_t note, uint8_t dim,
                        int64_t tick, char *buf, size_t len) {
  const DAW_NOTE *n = &c->notes[note];
  const double v = daw_note_ex_value(c, n, dim, tick - n->start);
  if (dim == DAW_EXPR_PITCH) {
    snprintf(buf, len, "%+.1f", v);
  } else {
    snprintf(buf, len, "%d%%", (int)(v * 100.0 + 0.5));
  }
}

float daw_roll_expr_step(const DAW_CLIP *c, size_t note, uint8_t dim,
                         int fine) {
  if (dim != DAW_EXPR_PITCH) {
    return (fine ? 1.0f : 8.0f) / 127.0f;
  }
  return (fine ? 0.125f : 1.0f) / (2.0f * span_of(c, &c->notes[note]));
}

int daw_roll_expr_env(const DAW_CLIP *c, size_t note, uint8_t dim,
                      DAW_ENVELOPE *e) {
  memset(e, 0, sizeof *e);
  const DAW_NOTE *n = &c->notes[note];
  size_t first;
  const size_t k = daw_note_ex_lane(c, n->ex, dim, &first);
  if (!k) {
    return 1;
  }
  e->points = malloc(k * sizeof *e->points);
  if (!e->points) {
    return 0;
  }
  const float span = span_of(c, n);
  for (size_t i = 0; i < k; i++) {
    const DAW_NOTE_EXPR *x = &c->ex[first + i];
    e->points[i] = (DAW_AUTO_POINT){n->start + x->tick,
                                    (float)norm_of(dim, span, x->value),
                                    x->curve, x->shape};
  }
  e->n_points = e->cap_points = k;
  return 1;
}

int daw_roll_expr_store(DAW_HISTORY *h, DAW_CLIP *c, size_t note, uint8_t dim,
                        const DAW_ENVELOPE *e) {
  if (note >= c->n_notes || dim >= DAW_EXPRS) {
    return 0;
  }
  const float span = span_of(c, &c->notes[note]);
  size_t first;
  const size_t had = daw_note_ex_lane(c, c->notes[note].ex, dim, &first);
  const size_t total = c->n_ex - had + e->n_points;
  if (total > c->cap_ex) { /* room first: the adds below can't fail */
    DAW_NOTE_EXPR *a = realloc(c->ex, total * sizeof *a);
    if (!a) {
      return 0;
    }
    c->ex = a;
    c->cap_ex = total;
  }
  daw_edit_touch_array(h, &c->notes, &c->n_notes, &c->cap_notes,
                       sizeof(*c->notes));
  daw_edit_touch_array(h, &c->ex, &c->n_ex, &c->cap_ex, sizeof(*c->ex));
  const DAW_NOTE n = c->notes[note];
  const uint32_t key = n.ex ? n.ex : daw_note_ex_key(c, note);
  memmove(c->ex + first, c->ex + first + had,
          (c->n_ex - first - had) * sizeof *c->ex);
  c->n_ex -= had;
  for (size_t i = 0; i < e->n_points; i++) {
    const DAW_AUTO_POINT *p = &e->points[i];
    int64_t t = p->tick - n.start;
    t = t < 0 ? 0 : (t > n.length ? n.length : t);
    const int at =
        daw_note_ex_add(c, key, dim, t, real_of(dim, span, p->value));
    if (at >= 0) {
      c->ex[at].shape = p->shape;
      c->ex[at].curve = p->curve;
    }
  }
  return 1;
}

/* --- the SysEx lane (m5c) ------------------------------------------------ */

void daw_roll_sysex_label(const DAW_CLIP *c, size_t i, char *buf, size_t len) {
  char maker[16];
  daw_syx_maker(daw_clip_sysex_bytes(c, i), c->sysex[i].len, maker,
                sizeof maker);
  snprintf(buf, len, "%s %uB", maker, c->sysex[i].len);
}

void daw_roll_sysex_text(const DAW_CLIP *c, size_t i, char *buf, size_t len) {
  const uint8_t *b = daw_clip_sysex_bytes(c, i);
  const uint32_t n = c->sysex[i].len;
  char maker[16];
  daw_syx_maker(b, n, maker, sizeof maker);
  int w = snprintf(buf, len, "SysEx %s, %u bytes:", maker, n);
  /* the first bytes, then its last (F7) after a gap */
  const uint32_t show = n > 12 ? 10 : n;
  for (uint32_t k = 0; k < show && w > 0 && (size_t)w < len; k++) {
    w += snprintf(buf + w, len - (size_t)w, " %02X", b[k]);
  }
  if (show < n && w > 0 && (size_t)w < len) {
    snprintf(buf + w, len - (size_t)w, " .. %02X", b[n - 1]);
  }
}

static void touch(DAW_HISTORY *h, DAW_CLIP *c) {
  daw_edit_touch_array(h, &c->sysex, &c->n_sysex, &c->cap_sysex,
                       sizeof(*c->sysex));
  daw_edit_touch_array(h, &c->sx_data, &c->n_sx_data, &c->cap_sx_data, 1);
}

int daw_roll_sysex_put(DAW_HISTORY *h, DAW_CLIP *c, int64_t tick,
                       const uint8_t *bytes, const size_t *at,
                       const size_t *len, size_t n, const DAW_TEMPO_MAP *tm,
                       uint32_t rate, double gap_ms) {
  touch(h, c);
  int64_t frame = daw_tempo_map_frame(tm, c->start + tick);
  int put = 0;
  for (size_t k = 0; k < n; k++) {
    if (len[k] > UINT32_MAX) {
      continue;
    }
    const int64_t t = k ? daw_tempo_map_tick(tm, frame) - c->start : tick;
    const int i = daw_clip_sysex_add(c, t, bytes + at[k], (uint32_t)len[k]);
    if (i < 0) {
      if (daw_midi_sysex_ok(bytes + at[k], len[k])) {
        return -1;
      }
      continue; /* not a message: skipped */
    }
    put++;
    /* the next once this one's gone, and the gap after it */
    frame = daw_tempo_map_frame(tm, c->start + t) +
            (int64_t)((double)len[k] * rate / 3125.0 + gap_ms * rate / 1000.0 +
                      0.5);
  }
  return put;
}

size_t daw_roll_sysex_move(DAW_HISTORY *h, DAW_CLIP *c, size_t i,
                           int64_t tick) {
  touch(h, c);
  return daw_clip_sysex_move(c, i, tick < 0 ? 0 : tick);
}

void daw_roll_sysex_remove(DAW_HISTORY *h, DAW_CLIP *c, size_t i) {
  touch(h, c);
  daw_clip_sysex_remove(c, i);
}
