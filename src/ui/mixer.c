#include "mixer.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* t is inside a folded group */
static int hidden(const DAW_PROJECT *p, const DAW_TRACK *t) {
  for (int g = t->parent; g >= 0; g = p->tracks[g]->parent) {
    if (p->tracks[g]->folded) {
      return 1;
    }
  }
  return 0;
}

static int depth(const DAW_PROJECT *p, const DAW_TRACK *t) {
  int d = 0;
  for (int g = t->parent; g >= 0; g = p->tracks[g]->parent) {
    d++;
  }
  return d;
}

int daw_mix_tracks(const DAW_PROJECT *p, int *out, int cap) {
  int n = 0;
  /* the first cap tracks (the meters' 256) */
  for (size_t i = 0; i < p->n_tracks && (int)i < cap; i++) {
    if (!hidden(p, p->tracks[i])) {
      out[n++] = (int)i;
    }
  }
  return n;
}

void daw_mix_layout(DAW_MIX_VIEW *v, const DAW_PROJECT *p, int w, int h,
                    int selected) {
  v->w = w;
  v->h = h;
  v->n = 0;
  int tracks[DAW_MIX_STRIPS];
  const int all = daw_mix_tracks(p, tracks, DAW_MIX_STRIPS - 1);
  v->n_all = all;
  /* the rows: the pan's three go first when it's short */
  const int pan = h >= DAW_MIX_MIN_H;
  v->name_row = h > 0 ? 0 : -1;
  v->pan_row = pan ? 1 : -1;
  v->pan_text_row = pan ? 3 : -1;
  v->button_row = h > 1 ? (pan ? 4 : 1) : -1;
  v->vol_row = h > 3 ? h - 1 : -1;
  v->peak_row = h > 4 ? h - 2 : -1;
  v->fader_row = v->button_row + 1;
  v->fader_h = (v->peak_row >= 0 ? v->peak_row : h) - v->fader_row;
  if (v->fader_h < 1) {
    v->fader_row = -1;
    v->fader_h = 0;
  }
  /* the tracks' room: all but the master's strip */
  const int room = (w - DAW_MIX_STRIP_W) / DAW_MIX_STRIP_W;
  const int fit = room < 0 ? 0 : room;
  int at = -1;
  for (int k = 0; k < all; k++) {
    if (tracks[k] == selected) {
      at = k;
    }
  }
  if (at >= 0 && at < v->first) {
    v->first = at;
  } else if (at >= 0 && fit > 0 && at >= v->first + fit) {
    v->first = at - fit + 1;
  }
  if (v->first > all - fit) {
    v->first = all - fit;
  }
  if (v->first < 0) {
    v->first = 0;
  }
  for (int k = v->first; k < all && k - v->first < fit; k++) {
    DAW_MIX_STRIP *s = &v->strip[v->n++];
    s->track = tracks[k];
    s->col = (k - v->first) * DAW_MIX_STRIP_W;
    s->depth = depth(p, p->tracks[tracks[k]]);
  }
  if (w >= DAW_MIX_STRIP_W) {
    DAW_MIX_STRIP *s = &v->strip[v->n++];
    s->track = -1;
    s->col = w - DAW_MIX_STRIP_W;
    s->depth = 0;
  }
}

int daw_mix_strip_of(const DAW_MIX_VIEW *v, int track) {
  for (int i = 0; i < v->n; i++) {
    if (v->strip[i].track == track) {
      return i;
    }
  }
  return -1;
}

DAW_MIX_HIT daw_mix_hit(const DAW_MIX_VIEW *v, const DAW_PROJECT *p, int row,
                        int col) {
  DAW_MIX_HIT hit = {DAW_MIX_HIT_NONE, -1, -1};
  for (int i = 0; i < v->n; i++) {
    const DAW_MIX_STRIP *s = &v->strip[i];
    const int x = col - s->col;
    if (x < 0 || x >= DAW_MIX_STRIP_W - 1 || row < 0 || row >= v->h) {
      continue;
    }
    hit.strip = i;
    hit.track = s->track;
    const DAW_TRACK *t = s->track >= 0 ? p->tracks[s->track] : NULL;
    if (row == v->name_row) {
      hit.kind = t && t->kind == DAW_TRACK_GROUP && x <= 1 ? DAW_MIX_HIT_FOLD
                                                           : DAW_MIX_HIT_NAME;
    } else if (v->pan_row >= 0 && row >= v->pan_row && row <= v->pan_text_row) {
      hit.kind = DAW_MIX_HIT_PAN;
    } else if (row == v->button_row && t) {
      hit.kind = x == DAW_MIX_MUTE_COL   ? DAW_MIX_HIT_MUTE
                 : x == DAW_MIX_SOLO_COL ? DAW_MIX_HIT_SOLO
                 : x == DAW_MIX_ARM_COL && t->kind != DAW_TRACK_GROUP
                     ? DAW_MIX_HIT_ARM
                     : DAW_MIX_HIT_STRIP;
    } else if (v->fader_h > 0 && row >= v->fader_row &&
               row < v->fader_row + v->fader_h) {
      hit.kind = x >= DAW_MIX_FADER_COL && x < DAW_MIX_FADER_COL + 2
                     ? DAW_MIX_HIT_FADER
                 : x >= DAW_MIX_METER_COL && x < DAW_MIX_METER_COL + 2
                     ? DAW_MIX_HIT_METER
                     : DAW_MIX_HIT_STRIP;
    } else if (row == v->peak_row) {
      hit.kind = DAW_MIX_HIT_PEAK;
    } else if (row == v->vol_row) {
      hit.kind = DAW_MIX_HIT_VOLUME;
    } else {
      hit.kind = DAW_MIX_HIT_STRIP;
    }
    return hit;
  }
  return hit;
}

void daw_mix_hold(DAW_MIX_HOLD *h, float peak, long long now_ms) {
  if (peak >= h->held) {
    h->held = peak;
    h->held_ms = now_ms;
  } else if (now_ms - h->held_ms >= DAW_MIX_HOLD_MS) {
    h->held = peak; /* let go: it follows what plays down */
  }
  h->top = peak > h->top ? peak : h->top;
}

void daw_mix_pan_text(float pan, char *buf, size_t cap) {
  const int n = (int)lroundf(pan * 50.0f); /* Ableton's 50L .. 50R */
  if (n == 0) {
    snprintf(buf, cap, "C");
  } else {
    snprintf(buf, cap, "%d%c", n < 0 ? -n : n, n < 0 ? 'L' : 'R');
  }
}

void daw_mix_db_text(float db, char *buf, size_t cap) {
  if (db <= -60.0f) {
    snprintf(buf, cap, "-inf");
  } else if (db > 0.05f) {
    snprintf(buf, cap, "+%.1f", db);
  } else {
    snprintf(buf, cap, "%.1f", db <= -0.05f ? db : 0.0f);
  }
}
