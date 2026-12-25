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

int daw_roll_lanes(const DAW_CLIP *clip, DAW_ROLL_LANE *out, int max) {
  int count = 0;
  for (size_t i = 0; i < clip->n_ctls && count < max; i++) {
    const DAW_CLIP_CTL *point = &clip->ctls[i];
    if (i == 0 || point->kind != clip->ctls[i - 1].kind ||
        point->number != clip->ctls[i - 1].number) {
      out[count++] = (DAW_ROLL_LANE){point->kind, point->number};
    }
  }

  if (clip->n_sysex && count < max) {
    out[count++] = (DAW_ROLL_LANE){DAW_EV_SYSEX, 0};
  }

  int has[DAW_EXPRS] = {0};
  for (size_t i = 0; i < clip->n_ex; i++) {
    has[clip->ex[i].dim < DAW_EXPRS ? clip->ex[i].dim : 0] = 1;
  }

  for (int d = 0; d < DAW_EXPRS && count < max; d++) {
    if (has[d]) {
      out[count++] = (DAW_ROLL_LANE){DAW_EV_EXPR, (uint8_t)d};
    }
  }

  return count;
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

void daw_roll_lane_name(DAW_ROLL_LANE lane, int brief, char *buf, size_t len) {
  const char *name = cc_name(lane.number);
  switch (lane.kind) {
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
    const uint8_t number = lane.number < DAW_EXPRS ? lane.number : 0;

    snprintf(buf, len, "%s", brief ? BRIEF[number] : FULL[number]);
    break;
  }

  case DAW_EV_CC14:
    snprintf(buf, len, brief ? "C%u" : "CC14 %u%s%s", lane.number,
             name && !brief ? " " : "", name && !brief ? name : "");
    break;
  case DAW_EV_RPN: {
    const char *rest = rpn_name(lane.number);
    if (brief) {
      snprintf(buf, len, "R%u", lane.number);
    }

    else if (lane.number >> 7) {
      snprintf(buf, len, "RPN %u (%u:%u)", lane.number,
               (unsigned)lane.number >> 7, lane.number & 127u);
    }

    else {
      snprintf(buf, len, "RPN %u%s%s", lane.number, rest ? " " : "",
               rest ? rest : "");
    }

    break;
  }

  case DAW_EV_NRPN:
    if (brief) {
      snprintf(buf, len, "N%u", lane.number);
    }

    else {
      snprintf(buf, len, "NRPN %u (%u:%u)", lane.number,
               (unsigned)lane.number >> 7, lane.number & 127u);
    }

    break;
  default:
    snprintf(buf, len, brief ? "CC%u" : "CC %u%s%s", lane.number,
             name && !brief ? " " : "", name && !brief ? name : "");
    break;
  }
}

void daw_roll_lane_text(DAW_ROLL_LANE lane, double value, char *buf,
                        size_t len) {
  DAW_CTL_EVENT event;
  const uint32_t q = daw_clip_ctl_event(lane.kind, lane.number, value, &event);

  if (lane.kind == DAW_EV_BEND) {
    snprintf(buf, len, "%+d", (int)q - 8192);
  }

  else if ((lane.kind == DAW_EV_RPN || lane.kind == DAW_EV_NRPN) && q & 127u) {
    snprintf(buf, len, "%u:%u", q >> 7, q & 127u);
  }

  else if (lane.kind == DAW_EV_RPN || lane.kind == DAW_EV_NRPN) {
    snprintf(buf, len, "%u", q >> 7);
  }

  else {
    snprintf(buf, len, "%u", q);
  }
}

const DAW_ROLL_LANE *daw_roll_lane_menu(int *count) {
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

  *count = (int)(4 + DAW_EXPRS + N_CC_NAMES);
  return menu;
}

/* a number at *texts (spaces before it skipped), or MSB:LSB where colon:
 * *texts moved past it; -1 none, or past max */
static long lane_number(const char **texts, int colon, long max) {
  while (**texts == ' ') {
    (*texts)++;
  }

  char *end;
  long value = strtol(*texts, &end, 10);

  if (end == *texts || value < 0) {
    return -1;
  }

  if (colon && *end == ':') {
    const char *line = end + 1;
    const long number = strtol(line, &end, 10);

    if (end == line || value > 127 || number < 0 || number > 127) {
      return -1;
    }

    value = value << 7 | number;
  }

  *texts = end;
  return value > max ? -1 : value;
}

int daw_roll_lane_parse(const char *text, DAW_ROLL_LANE *out) {
  static const struct {
    const char *word;
    uint8_t kind;
    long max;
  } KINDS[] = {{"cc14", DAW_EV_CC14, 31},
               {"cc", DAW_EV_CC, 127},
               {"nrpn", DAW_EV_NRPN, 16383},
               {"rpn", DAW_EV_RPN, 16383}};
  while (*text == ' ') {
    text++;
  }

  uint8_t kind = DAW_EV_CC;
  long max = 127;

  for (size_t i = 0; i < sizeof KINDS / sizeof *KINDS; i++) {
    const size_t len = strlen(KINDS[i].word);
    if (!strncasecmp(text, KINDS[i].word, len)) {
      kind = KINDS[i].kind;
      max = KINDS[i].max;
      text += len;
      break;
    }
  }

  const long count =
      lane_number(&text, kind == DAW_EV_RPN || kind == DAW_EV_NRPN, max);
  while (*text == ' ') {
    text++;
  }

  if (count < 0 || *text) {
    return 0;
  }

  *out = (DAW_ROLL_LANE){kind, (uint16_t)count};
  return 1;
}

float daw_roll_lane_rest(DAW_ROLL_LANE lane) {
  return lane.kind == DAW_EV_BEND ? 0.5f : 0.0f;
}

int daw_roll_lane_env(const DAW_CLIP *clip, DAW_ROLL_LANE lane,
                      DAW_ENVELOPE *env) {
  memset(env, 0, sizeof *env);
  size_t first;
  const size_t count = daw_clip_ctl_lane(clip, lane.kind, lane.number, &first);

  if (!count) {
    return 1;
  }

  env->points = malloc(count * sizeof *env->points);
  if (!env->points) {
    return 0;
  }

  for (size_t i = 0; i < count; i++) {
    const DAW_CLIP_CTL *point = &clip->ctls[first + i];
    env->points[i] =
        (DAW_AUTO_POINT){point->tick, point->value, point->curve, point->shape};
  }

  env->n_points = env->cap_points = count;
  return 1;
}

int daw_roll_lane_store(DAW_HISTORY *history, DAW_CLIP *clip,
                        DAW_ROLL_LANE lane, const DAW_ENVELOPE *env) {
  size_t first;
  const size_t len = daw_clip_ctl_lane(clip, lane.kind, lane.number, &first);
  const size_t n_points = env->n_points;
  const size_t total = clip->n_ctls - len + n_points;

  if (total > clip->cap_ctls) {
    DAW_CLIP_CTL *grown = realloc(clip->ctls, total * sizeof *grown);
    if (!grown) {
      return 0;
    }

    clip->ctls = grown;
    clip->cap_ctls = total;
  }

  daw_edit_touch_array(history, &clip->ctls, &clip->n_ctls, &clip->cap_ctls,
                       sizeof(*clip->ctls));
  memmove(clip->ctls + first + n_points, clip->ctls + first + len,
          (clip->n_ctls - first - len) * sizeof *clip->ctls);

  for (size_t i = 0; i < n_points; i++) {
    const DAW_AUTO_POINT *point = &env->points[i];
    clip->ctls[first + i] =
        (DAW_CLIP_CTL){lane.kind,    lane.number,  point->shape,
                       point->value, point->curve, point->tick};
  }

  clip->n_ctls = total;
  return 1;
}

/* --- a note's expressions (m7 e4) --------------------------------------- */

int daw_roll_expr_note(const DAW_CLIP *clip, const DAW_ROLL_SEL *sel, int pitch,
                       int64_t tick) {
  size_t count = 0;
  size_t one = 0;

  for (size_t i = 0; sel && i < sel->n && i < clip->n_notes; i++) {
    if (sel->on[i]) {
      count++;
      one = i;
    }
  }

  return count == 1 ? (int)one : daw_roll_note_at(clip, pitch, tick);
}

#define PITCH_SPAN 12.0f

/* the pitch lane's semitones either way */
static float span_of(const DAW_CLIP *clip, const DAW_NOTE *note) {
  size_t first;
  const size_t idx = daw_note_ex_lane(clip, note->ex, DAW_EXPR_PITCH, &first);

  for (size_t i = 0; i < idx; i++) {
    const float value = clip->ex[first + i].value;
    if (value > PITCH_SPAN || value < -PITCH_SPAN) {
      return DAW_EXPR_PITCH_MAX;
    }
  }

  return PITCH_SPAN;
}

static double norm_of(uint8_t dim, float span, double value) {
  return dim == DAW_EXPR_PITCH ? 0.5 + value / (2.0 * span) : value;
}

static float real_of(uint8_t dim, float span, double x) {
  return daw_expr_clamp(
      dim, dim == DAW_EXPR_PITCH ? (float)((x - 0.5) * 2.0 * span) : (float)x);
}

double daw_roll_expr_at(const DAW_CLIP *clip, size_t note, uint8_t dim,
                        int64_t tick) {
  const DAW_NOTE *this_note = &clip->notes[note];
  return norm_of(
      dim, span_of(clip, this_note),
      daw_note_ex_value(clip, this_note, dim, tick - this_note->start));
}

void daw_roll_expr_text(const DAW_CLIP *clip, size_t note, uint8_t dim,
                        int64_t tick, char *buf, size_t len) {
  const DAW_NOTE *this_note = &clip->notes[note];
  const double value =
      daw_note_ex_value(clip, this_note, dim, tick - this_note->start);

  if (dim == DAW_EXPR_PITCH) {
    snprintf(buf, len, "%+.1f", value);
  }

  else {
    snprintf(buf, len, "%d%%", (int)(value * 100.0 + 0.5));
  }
}

float daw_roll_expr_step(const DAW_CLIP *clip, size_t note, uint8_t dim,
                         int fine) {
  if (dim != DAW_EXPR_PITCH) {
    return (fine ? 1.0f : 8.0f) / 127.0f;
  }

  return (fine ? 0.125f : 1.0f) / (2.0f * span_of(clip, &clip->notes[note]));
}

int daw_roll_expr_env(const DAW_CLIP *clip, size_t note, uint8_t dim,
                      DAW_ENVELOPE *env) {
  memset(env, 0, sizeof *env);
  const DAW_NOTE *this_note = &clip->notes[note];
  size_t first;
  const size_t idx = daw_note_ex_lane(clip, this_note->ex, dim, &first);

  if (!idx) {
    return 1;
  }

  env->points = malloc(idx * sizeof *env->points);
  if (!env->points) {
    return 0;
  }

  const float span = span_of(clip, this_note);
  for (size_t i = 0; i < idx; i++) {
    const DAW_NOTE_EXPR *expr = &clip->ex[first + i];
    env->points[i] = (DAW_AUTO_POINT){this_note->start + expr->tick,
                                      (float)norm_of(dim, span, expr->value),
                                      expr->curve, expr->shape};
  }

  env->n_points = env->cap_points = idx;
  return 1;
}

int daw_roll_expr_store(DAW_HISTORY *history, DAW_CLIP *clip, size_t note,
                        uint8_t dim, const DAW_ENVELOPE *env) {
  if (note >= clip->n_notes || dim >= DAW_EXPRS) {
    return 0;
  }

  const float span = span_of(clip, &clip->notes[note]);
  size_t first;
  const size_t had = daw_note_ex_lane(clip, clip->notes[note].ex, dim, &first);
  const size_t total = clip->n_ex - had + env->n_points;

  if (total > clip->cap_ex) {
    /* room first: the adds below can't fail */
    DAW_NOTE_EXPR *grown = realloc(clip->ex, total * sizeof *grown);
    if (!grown) {
      return 0;
    }

    clip->ex = grown;
    clip->cap_ex = total;
  }

  daw_edit_touch_array(history, &clip->notes, &clip->n_notes, &clip->cap_notes,
                       sizeof(*clip->notes));
  daw_edit_touch_array(history, &clip->ex, &clip->n_ex, &clip->cap_ex,
                       sizeof(*clip->ex));
  const DAW_NOTE this_note = clip->notes[note];
  const uint32_t key =
      this_note.ex ? this_note.ex : daw_note_ex_key(clip, note);

  memmove(clip->ex + first, clip->ex + first + had,
          (clip->n_ex - first - had) * sizeof *clip->ex);
  clip->n_ex -= had;

  for (size_t i = 0; i < env->n_points; i++) {
    const DAW_AUTO_POINT *point = &env->points[i];
    int64_t tick = point->tick - this_note.start;
    tick = tick < 0 ? 0 : (tick > this_note.length ? this_note.length : tick);
    const int at =
        daw_note_ex_add(clip, key, dim, tick, real_of(dim, span, point->value));

    if (at >= 0) {
      clip->ex[at].shape = point->shape;
      clip->ex[at].curve = point->curve;
    }
  }

  return 1;
}

/* --- the SysEx lane (m5c) ------------------------------------------------ */

void daw_roll_sysex_label(const DAW_CLIP *clip, size_t i, char *buf,
                          size_t len) {
  char maker[16];
  daw_syx_maker(daw_clip_sysex_bytes(clip, i), clip->sysex[i].len, maker,
                sizeof maker);
  snprintf(buf, len, "%s %uB", maker, clip->sysex[i].len);
}

void daw_roll_sysex_text(const DAW_CLIP *clip, size_t i, char *buf,
                         size_t len) {
  const uint8_t *bytes = daw_clip_sysex_bytes(clip, i);
  const uint32_t count = clip->sysex[i].len;
  char maker[16];
  daw_syx_maker(bytes, count, maker, sizeof maker);
  int w = snprintf(buf, len, "SysEx %s, %u bytes:", maker, count);
  /* the first bytes, then its last (F7) after a gap */
  const uint32_t show = count > 12 ? 10 : count;

  for (uint32_t k = 0; k < show && w > 0 && (size_t)w < len; k++) {
    w += snprintf(buf + w, len - (size_t)w, " %02X", bytes[k]);
  }

  if (show < count && w > 0 && (size_t)w < len) {
    snprintf(buf + w, len - (size_t)w, " .. %02X", bytes[count - 1]);
  }
}

static void touch(DAW_HISTORY *history, DAW_CLIP *clip) {
  daw_edit_touch_array(history, &clip->sysex, &clip->n_sysex, &clip->cap_sysex,
                       sizeof(*clip->sysex));
  daw_edit_touch_array(history, &clip->sx_data, &clip->n_sx_data,
                       &clip->cap_sx_data, 1);
}

int daw_roll_sysex_put(DAW_HISTORY *history, DAW_CLIP *clip, int64_t tick,
                       const uint8_t *bytes, const size_t *at,
                       const size_t *len, size_t count,
                       const DAW_TEMPO_MAP *tempo_map, uint32_t rate,
                       double gap_ms) {
  touch(history, clip);
  int64_t frame = daw_tempo_map_frame(tempo_map, clip->start + tick);
  int put = 0;

  for (size_t k = 0; k < count; k++) {
    if (len[k] > UINT32_MAX) {
      continue;
    }

    const int64_t when =
        k ? daw_tempo_map_tick(tempo_map, frame) - clip->start : tick;
    const int i =
        daw_clip_sysex_add(clip, when, bytes + at[k], (uint32_t)len[k]);

    if (i < 0) {
      if (daw_midi_sysex_ok(bytes + at[k], len[k])) {
        return -1;
      }

      continue; /* not a message: skipped */
    }

    put++;
    /* the next once this one's gone, and the gap after it */
    frame = daw_tempo_map_frame(tempo_map, clip->start + when) +
            (int64_t)((double)len[k] * rate / 3125.0 + gap_ms * rate / 1000.0 +
                      0.5);
  }

  return put;
}

size_t daw_roll_sysex_move(DAW_HISTORY *history, DAW_CLIP *clip, size_t i,
                           int64_t tick) {
  touch(history, clip);
  return daw_clip_sysex_move(clip, i, tick < 0 ? 0 : tick);
}

void daw_roll_sysex_remove(DAW_HISTORY *history, DAW_CLIP *clip, size_t i) {
  touch(history, clip);
  daw_clip_sysex_remove(clip, i);
}
