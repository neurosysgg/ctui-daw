/* A clip's controller lanes in the piano roll (roll.h's last section):
 * their names, their values as they're sent, the new-lane menu, a lane
 * to and from an envelope. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static const char *cc_name(uint8_t number) {
  for (size_t i = 0; i < N_CC_NAMES; i++) {
    if (CC_NAMES[i].number == number) {
      return CC_NAMES[i].name;
    }
  }
  return NULL;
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
  case DAW_EV_CC14:
    snprintf(buf, len, brief ? "C%u" : "CC14 %u%s%s", l.number,
             nm && !brief ? " " : "", nm && !brief ? nm : "");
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
  } else {
    snprintf(buf, len, "%u", q);
  }
}

const DAW_ROLL_LANE *daw_roll_lane_menu(int *n) {
  static DAW_ROLL_LANE menu[4 + N_CC_NAMES];
  menu[0] = (DAW_ROLL_LANE){DAW_EV_BEND, 0};
  menu[1] = (DAW_ROLL_LANE){DAW_EV_PRESSURE, 0};
  menu[2] = (DAW_ROLL_LANE){DAW_EV_PROGRAM, 0};
  menu[3] = (DAW_ROLL_LANE){DAW_EV_SYSEX, 0};
  for (size_t i = 0; i < N_CC_NAMES; i++) {
    menu[4 + i] = (DAW_ROLL_LANE){DAW_EV_CC, CC_NAMES[i].number};
  }
  *n = (int)(4 + N_CC_NAMES);
  return menu;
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
