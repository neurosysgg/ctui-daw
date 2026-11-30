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
  int all = daw_mix_tracks(p, tracks, DAW_MIX_STRIPS - 1);
  /* the returns aren't scrolled: pinned left of the master's */
  int n_ret = 0;
  while (n_ret < all &&
         p->tracks[tracks[all - 1 - n_ret]]->kind == DAW_TRACK_RETURN) {
    n_ret++;
  }
  all -= n_ret;
  v->n_all = all;
  /* the rows: the pan's three go first when it's short; a send a row
   * each while the fader keeps three */
  const int pan = h >= DAW_MIX_MIN_H;
  const int base = (pan ? 4 : 1) + 1 + 3 + 2;
  v->n_sends = h - base < n_ret ? (h - base > 0 ? h - base : 0) : n_ret;
  v->name_row = h > 0 ? 0 : -1;
  v->pan_row = pan ? 1 : -1;
  v->pan_text_row = pan ? 3 : -1;
  v->send_row = pan ? 4 : 1;
  v->button_row = h > 1 ? v->send_row + v->n_sends : -1;
  v->vol_row = h > 3 ? h - 1 : -1;
  v->peak_row = h > 4 ? h - 2 : -1;
  v->fader_row = v->button_row + 1;
  v->fader_h = (v->peak_row >= 0 ? v->peak_row : h) - v->fader_row;
  v->lat_row = -1;
  if (v->lat_wanted && v->button_row >= 0 && v->fader_h > 3) {
    v->lat_row = v->fader_row++;
    v->fader_h--;
  }
  if (v->fader_h < 1) {
    v->fader_row = -1;
    v->fader_h = 0;
  }
  /* the tracks' room: all but the returns' and the master's strips */
  const int room = (w - (1 + n_ret) * DAW_MIX_STRIP_W) / DAW_MIX_STRIP_W;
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
  for (int k = 0; k < n_ret; k++) {
    const int col = w - (1 + n_ret - k) * DAW_MIX_STRIP_W;
    if (col >= 0) {
      DAW_MIX_STRIP *s = &v->strip[v->n++];
      s->track = tracks[all + k];
      s->col = col;
      s->depth = 0;
    }
  }
  if (w >= DAW_MIX_STRIP_W) {
    DAW_MIX_STRIP *s = &v->strip[v->n++];
    s->track = -1;
    s->col = w - DAW_MIX_STRIP_W;
    s->depth = 0;
  }
}

void daw_mix_label(const DAW_PROJECT *p, int i, char *buf, size_t cap) {
  const int r = daw_return_order(p, i);
  if (i < 0) {
    snprintf(buf, cap, "Master");
  } else if (r >= 0) {
    snprintf(buf, cap, "%c %s", 'A' + r, p->tracks[i]->name);
  } else {
    snprintf(buf, cap, "%s", p->tracks[i]->name);
  }
}

int daw_mix_out_label(const DAW_PROJECT *p, int i, char *buf, size_t cap) {
  if (cap) {
    buf[0] = 0;
  }
  if (daw_return_order(p, i) < 0) {
    return 0;
  }
  const int up = daw_track_up(p, i);
  snprintf(buf, cap, "→ %s", up >= 0 ? p->tracks[up]->name : "Master");
  return 1;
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
  DAW_MIX_HIT hit = {DAW_MIX_HIT_NONE, -1, -1, -1};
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
    } else if (row >= v->send_row && row < v->send_row + v->n_sends) {
      /* a send it has: to a return it reaches (daw_send_reaches), the
       * master's none */
      const int k = row - v->send_row;
      hit.kind = t && daw_send_reaches(p, s->track, k) ? DAW_MIX_HIT_SEND
                                                       : DAW_MIX_HIT_STRIP;
      hit.send = hit.kind == DAW_MIX_HIT_SEND ? k : -1;
    } else if (row == v->button_row && t) {
      const int ret = t->kind == DAW_TRACK_RETURN;
      const int armable =
          t->kind == DAW_TRACK_MIDI || t->kind == DAW_TRACK_AUDIO;
      hit.kind = x == DAW_MIX_MUTE_COL   ? DAW_MIX_HIT_MUTE
                 : x == DAW_MIX_SOLO_COL ? DAW_MIX_HIT_SOLO
                 : ret && x >= DAW_MIX_ARM_COL && x < DAW_MIX_ARM_COL + 3
                     ? DAW_MIX_HIT_PRE
                 : x == DAW_MIX_ARM_COL && armable ? DAW_MIX_HIT_ARM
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
