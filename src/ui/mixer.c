#include "mixer.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* `track` is inside a folded group */
static int hidden(const DAW_PROJECT *project, const DAW_TRACK *track) {
  for (int parent = track->parent; parent >= 0;
       parent = project->tracks[parent]->parent) {
    if (project->tracks[parent]->folded) {
      return 1;
    }
  }

  return 0;
}

static int depth(const DAW_PROJECT *project, const DAW_TRACK *track) {
  int d = 0;
  for (int parent = track->parent; parent >= 0;
       parent = project->tracks[parent]->parent) {
    d++;
  }

  return d;
}

int daw_mix_tracks(const DAW_PROJECT *project, int *out, int cap) {
  int count = 0;
  /* the first cap tracks (the meters' 256) */
  for (size_t i = 0; i < project->n_tracks && (int)i < cap; i++) {
    if (!hidden(project, project->tracks[i])) {
      out[count++] = (int)i;
    }
  }

  return count;
}

void daw_mix_layout(DAW_MIX_VIEW *view, const DAW_PROJECT *project, int w,
                    int h, int selected) {
  view->w = w;
  view->h = h;
  view->n = 0;
  int tracks[DAW_MIX_STRIPS];
  int all = daw_mix_tracks(project, tracks, DAW_MIX_STRIPS - 1);
  /* the returns aren't scrolled: pinned left of the master's */
  int n_ret = 0;

  while (n_ret < all &&
         project->tracks[tracks[all - 1 - n_ret]]->kind == DAW_TRACK_RETURN) {
    n_ret++;
  }

  all -= n_ret;
  view->n_all = all;
  /* the rows: the pan's three go first when it's short; a send a row
   * each while the fader keeps three */
  const int pan = h >= DAW_MIX_MIN_H;
  const int base = (pan ? 4 : 1) + 1 + 3 + 2;

  view->n_sends = h - base < n_ret ? (h - base > 0 ? h - base : 0) : n_ret;
  view->name_row = h > 0 ? 0 : -1;
  view->pan_row = pan ? 1 : -1;
  view->pan_text_row = pan ? 3 : -1;
  view->send_row = pan ? 4 : 1;
  view->button_row = h > 1 ? view->send_row + view->n_sends : -1;
  view->vol_row = h > 3 ? h - 1 : -1;
  view->peak_row = h > 4 ? h - 2 : -1;
  view->fader_row = view->button_row + 1;
  view->fader_h = (view->peak_row >= 0 ? view->peak_row : h) - view->fader_row;
  view->lat_row = -1;

  if (view->lat_wanted && view->button_row >= 0 && view->fader_h > 3) {
    view->lat_row = view->fader_row++;
    view->fader_h--;
  }

  if (view->fader_h < 1) {
    view->fader_row = -1;
    view->fader_h = 0;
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

  if (at >= 0 && at < view->first) {
    view->first = at;
  }

  else if (at >= 0 && fit > 0 && at >= view->first + fit) {
    view->first = at - fit + 1;
  }

  if (view->first > all - fit) {
    view->first = all - fit;
  }

  if (view->first < 0) {
    view->first = 0;
  }

  for (int k = view->first; k < all && k - view->first < fit; k++) {
    DAW_MIX_STRIP *strip = &view->strip[view->n++];
    strip->track = tracks[k];
    strip->col = (k - view->first) * DAW_MIX_STRIP_W;
    strip->depth = depth(project, project->tracks[tracks[k]]);
  }

  for (int k = 0; k < n_ret; k++) {
    const int col = w - (1 + n_ret - k) * DAW_MIX_STRIP_W;
    if (col >= 0) {
      DAW_MIX_STRIP *strip = &view->strip[view->n++];
      strip->track = tracks[all + k];
      strip->col = col;
      strip->depth = 0;
    }
  }

  if (w >= DAW_MIX_STRIP_W) {
    DAW_MIX_STRIP *strip = &view->strip[view->n++];
    strip->track = -1;
    strip->col = w - DAW_MIX_STRIP_W;
    strip->depth = 0;
  }
}

void daw_mix_label(const DAW_PROJECT *project, int i, char *buf, size_t cap) {
  const int ret = daw_return_order(project, i);
  if (i < 0) {
    snprintf(buf, cap, "Master");
  }

  else if (ret >= 0) {
    snprintf(buf, cap, "%c %s", 'A' + ret, project->tracks[i]->name);
  }

  else {
    snprintf(buf, cap, "%s", project->tracks[i]->name);
  }
}

int daw_mix_out_label(const DAW_PROJECT *project, int i, char *buf,
                      size_t cap) {
  if (cap) {
    buf[0] = 0;
  }

  if (daw_return_order(project, i) < 0) {
    return 0;
  }

  const int up = daw_track_up(project, i);
  snprintf(buf, cap, "→ %s", up >= 0 ? project->tracks[up]->name : "Master");
  return 1;
}

int daw_mix_strip_of(const DAW_MIX_VIEW *view, int track) {
  for (int i = 0; i < view->n; i++) {
    if (view->strip[i].track == track) {
      return i;
    }
  }

  return -1;
}

DAW_MIX_HIT daw_mix_hit(const DAW_MIX_VIEW *view, const DAW_PROJECT *project,
                        int row, int col) {
  DAW_MIX_HIT hit = {DAW_MIX_HIT_NONE, -1, -1, -1};
  for (int i = 0; i < view->n; i++) {
    const DAW_MIX_STRIP *strip = &view->strip[i];
    const int x = col - strip->col;

    if (x < 0 || x >= DAW_MIX_STRIP_W - 1 || row < 0 || row >= view->h) {
      continue;
    }

    hit.strip = i;
    hit.track = strip->track;
    const DAW_TRACK *track =
        strip->track >= 0 ? project->tracks[strip->track] : NULL;

    if (row == view->name_row) {
      hit.kind = track && track->kind == DAW_TRACK_GROUP && x <= 1
                     ? DAW_MIX_HIT_FOLD
                     : DAW_MIX_HIT_NAME;
    }

    else if (view->pan_row >= 0 && row >= view->pan_row &&
             row <= view->pan_text_row) {
      hit.kind = DAW_MIX_HIT_PAN;
    }

    else if (row >= view->send_row && row < view->send_row + view->n_sends) {
      /* a send it has: to a return it reaches (daw_send_reaches), the
       * master's none */
      const int send_idx = row - view->send_row;
      hit.kind = track && daw_send_reaches(project, strip->track, send_idx)
                     ? DAW_MIX_HIT_SEND
                     : DAW_MIX_HIT_STRIP;
      hit.send = hit.kind == DAW_MIX_HIT_SEND ? send_idx : -1;
    }

    else if (row == view->button_row && track) {
      const int returns = track->kind == DAW_TRACK_RETURN;
      const int armable =
          track->kind == DAW_TRACK_MIDI || track->kind == DAW_TRACK_AUDIO;

      hit.kind = x == DAW_MIX_MUTE_COL   ? DAW_MIX_HIT_MUTE
                 : x == DAW_MIX_SOLO_COL ? DAW_MIX_HIT_SOLO
                 : returns && x >= DAW_MIX_ARM_COL && x < DAW_MIX_ARM_COL + 3
                     ? DAW_MIX_HIT_PRE
                 : x == DAW_MIX_ARM_COL && armable ? DAW_MIX_HIT_ARM
                                                   : DAW_MIX_HIT_STRIP;
    }

    else if (view->fader_h > 0 && row >= view->fader_row &&
             row < view->fader_row + view->fader_h) {
      hit.kind = x >= DAW_MIX_FADER_COL && x < DAW_MIX_FADER_COL + 2
                     ? DAW_MIX_HIT_FADER
                 : x >= DAW_MIX_METER_COL && x < DAW_MIX_METER_COL + 2
                     ? DAW_MIX_HIT_METER
                     : DAW_MIX_HIT_STRIP;
    }

    else if (row == view->peak_row) {
      hit.kind = DAW_MIX_HIT_PEAK;
    }

    else if (row == view->vol_row) {
      hit.kind = DAW_MIX_HIT_VOLUME;
    }

    else {
      hit.kind = DAW_MIX_HIT_STRIP;
    }

    return hit;
  }

  return hit;
}

void daw_mix_hold(DAW_MIX_HOLD *hold, float peak, long long now_ms) {
  if (peak >= hold->held) {
    hold->held = peak;
    hold->held_ms = now_ms;
  }

  else if (now_ms - hold->held_ms >= DAW_MIX_HOLD_MS) {
    hold->held = peak; /* let go: it follows what plays down */
  }

  hold->top = peak > hold->top ? peak : hold->top;
}

void daw_mix_pan_text(float pan, char *buf, size_t cap) {
  const int count = (int)lroundf(pan * 50.0f); /* Ableton's 50L .. 50R */
  if (count == 0) {
    snprintf(buf, cap, "C");
  }

  else {
    snprintf(buf, cap, "%d%c", count < 0 ? -count : count,
             count < 0 ? 'L' : 'R');
  }
}

void daw_mix_db_text(float db, char *buf, size_t cap) {
  if (db <= -60.0f) {
    snprintf(buf, cap, "-inf");
  }

  else if (db > 0.05f) {
    snprintf(buf, cap, "+%.1f", db);
  }

  else {
    snprintf(buf, cap, "%.1f", db <= -0.05f ? db : 0.0f);
  }
}
