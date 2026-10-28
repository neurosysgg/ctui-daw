/* FL's consolidated parts played from their MIDI (ctui-wm's
 * notes/render-tests.md "Frozen tracks rebuilt"; DAW_FLP_LIVE). FL's
 * Consolidate renders a part to "NAME (consolidated).wav" ("_2", " -
 * Part_1" after it on the next ones), lays the render on a playlist track
 * and mutes what it rendered (flp.h's mute bit) -- NAME its playlist
 * track's (or its pattern's). Here the mute bits move back: a render
 * (an audio clip playing a sample so named) with muted pattern items under
 * it in time, on a track or of a pattern by its name, is muted and they
 * play; so do the muted automation clips under them that move only what
 * they bring back -- their channels, or inserts on the way those go and
 * the renders' don't --, and an insert on their way with its effects off
 * (FL's way of not processing a render routed back through them twice)
 * has them on again, unless a render still playing goes through it. A
 * render with nothing under it (a copy laid elsewhere, its MIDI gone)
 * plays as it was. */

#include "flp_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* the name a render's sample stands for (the file's name before "
 * (consolidated)"), 0 not one */
static int render_of(const char *sample, char *out, size_t cap) {
  const char *f = sample;
  for (const char *c = sample; *c; c++) {
    if (*c == '/' || *c == '\\') {
      f = c + 1;
    }
  }
  static const char TAG[] = " (consolidated)";
  for (const char *c = f; *c; c++) {
    if (strncasecmp(c, TAG, sizeof TAG - 1) == 0) {
      size_t n = (size_t)(c - f);
      n = n < cap ? n : cap - 1;
      memcpy(out, f, n);
      out[n] = '\0';
      return n > 0;
    }
  }
  return 0;
}

/* s's name as compared: FL's " #2" of a copy dropped, spaces around too */
static int same(const char *s, const char *name) {
  if (!s) {
    return 0;
  }
  while (*s == ' ') {
    s++;
  }
  size_t n = strlen(s);
  while (n && s[n - 1] == ' ') {
    n--;
  }
  size_t k = n;
  while (k && isdigit((unsigned char)s[k - 1])) {
    k--;
  }
  if (k >= 2 && k < n && s[k - 1] == '#' && s[k - 2] == ' ') {
    n = k - 2;
  }
  return strlen(name) == n && strncasecmp(s, name, n) == 0;
}

static int overlap(const FLP_ITEM *a, const FLP_ITEM *b) {
  return (uint64_t)a->pos < (uint64_t)b->pos + b->len &&
         (uint64_t)a->pos + a->len > (uint64_t)b->pos;
}

/* item it's playlist row (-1 past the tracks) */
static int row(const FLP_DOC *d, const FLP_ITEM *it) {
  const int top = d->major >= 20 ? 500 : 200;
  const int r = top - (int)it->track;
  return r >= 0 && r < FLP_MAX_TRACKS ? r : -1;
}

/* the playlist track's name an item is on, FL's "Track N" unnamed */
static int on_track(const FLP_DOC *d, const FLP_ITEM *it, const char *name) {
  const int r = row(d, it);
  if (r < 0) {
    return 0;
  }
  if (d->track_name[r]) {
    return same(d->track_name[r], name);
  }
  char t[24];
  snprintf(t, sizeof t, "Track %d", r + 1);
  return same(t, name);
}

static const FLP_PATTERN *pattern(const FLP_DOC *d, int num) {
  for (size_t i = 0; i < d->n_pat; i++) {
    if (d->pat[i].num == num) {
      return &d->pat[i];
    }
  }
  return NULL;
}

/* the inserts a channel's audio goes through from insert i (the routes
 * heard, not a sidechain's at 0) marked in on */
static void way(const FLP_DOC *d, int i, char *on) {
  if (!d->ins || i < 0 || i >= FLP_MAX_INSERTS || on[i]) {
    return;
  }
  on[i] = 1;
  for (int k = 0; k < FLP_MAX_INSERTS; k++) {
    if (k != i && d->ins[i].route[k] && d->ins[i].level[k] != 0) {
      way(d, k, on);
    }
  }
}

/* the automation clip ch moves only what's brought back */
static int moves_live(const FLP_DOC *d, const FLP_CHANNEL *ch,
                      const char *live_ch, const char *live_ins) {
  int any = 0;
  for (size_t r = 0; r < d->n_remotes; r++) {
    if (d->remotes[r].chan != ch->num) {
      continue;
    }
    int c, i;
    daw_flp_target_owner(d->remotes[r].target, &c, &i);
    const FLP_CHANNEL *tc = c >= 0 ? daw_flp_channel(d, c) : NULL;
    if (tc ? !live_ch[tc - d->ch]
           : i < 0 || i >= FLP_MAX_INSERTS || !live_ins[i]) {
      return 0;
    }
    any = 1;
  }
  return any;
}

void daw_flp_live(FLP_DOC *d) {
  const size_t n = d->n_items;
  char *wake = calloc(n + 1, 1), *mute = calloc(n + 1, 1);
  char *live_ch = calloc(d->n_ch + 1, 1);
  char *live_ins = calloc(4 * FLP_MAX_INSERTS, 1);
  if (!wake || !mute || !live_ch || !live_ins) {
    d->failed = 1;
    goto out;
  }
  /* the ways of the renders muted, of those kept, of the parts back */
  char *render_ins = live_ins + FLP_MAX_INSERTS;
  char *kept_ins = render_ins + FLP_MAX_INSERTS;
  char *ch_way = kept_ins + FLP_MAX_INSERTS;
  size_t renders = 0, kept = 0, parts = 0, autos = 0, fx = 0;
  /* the renders and what's under them */
  for (size_t r = 0; r < n; r++) {
    const FLP_ITEM *it = &d->items[r];
    const FLP_CHANNEL *c =
        it->item < FLP_PATTERN_BASE ? daw_flp_channel(d, it->item) : NULL;
    char name[256];
    if (!c || c->type != FLP_AUDIO || (it->flags & FLP_ITEM_MUTED) ||
        !c->sample || !render_of(c->sample, name, sizeof name)) {
      continue;
    }
    int found = 0;
    for (size_t m = 0; m < n; m++) {
      const FLP_ITEM *s = &d->items[m];
      if (!(s->flags & FLP_ITEM_MUTED) || s->item <= FLP_PATTERN_BASE ||
          !overlap(s, it)) {
        continue;
      }
      const FLP_PATTERN *p = pattern(d, s->item - FLP_PATTERN_BASE);
      if ((p && same(p->name, name)) || on_track(d, s, name)) {
        parts += !wake[m];
        wake[m] = found = 1;
      }
    }
    if (found) {
      mute[r] = 1;
      renders++;
      way(d, c->insert, render_ins);
    } else {
      kept++;
      way(d, c->insert, kept_ins);
    }
  }
  /* the channels the woken patterns play, the inserts on their way */
  for (size_t m = 0; m < n; m++) {
    const FLP_PATTERN *p =
        wake[m] ? pattern(d, d->items[m].item - FLP_PATTERN_BASE) : NULL;
    for (size_t k = 0; p && k < p->n_notes; k++) {
      const FLP_CHANNEL *c = daw_flp_channel(d, p->notes[k].chan);
      if (c && !live_ch[c - d->ch]) {
        live_ch[c - d->ch] = 1;
        way(d, c->insert, ch_way);
      }
    }
  }
  char names[160] = "";
  for (int i = 0; i < FLP_MAX_INSERTS; i++) {
    live_ins[i] = ch_way[i] && !render_ins[i];
    /* an insert whose effects FL has off on a part's way back -- its
     * render went through them, then they went off so it wouldn't twice
     * -- on again, unless a render still playing goes through it */
    FLP_INSERT *in = d->ins ? &d->ins[i] : NULL;
    if (in && ch_way[i] && !kept_ins[i] && !(in->flags & FLP_INSERT_FX_ON)) {
      in->flags |= FLP_INSERT_FX_ON;
      fx++;
      const size_t at = strlen(names);
      snprintf(names + at, sizeof names - at, "%s%s", at ? ", " : "",
               in->name ? in->name : "an insert");
    }
  }
  /* their automation */
  for (size_t a = 0; a < n; a++) {
    const FLP_ITEM *it = &d->items[a];
    const FLP_CHANNEL *c =
        it->item < FLP_PATTERN_BASE ? daw_flp_channel(d, it->item) : NULL;
    if (!c || c->type != FLP_AUTOMATION || !(it->flags & FLP_ITEM_MUTED) ||
        !moves_live(d, c, live_ch, live_ins)) {
      continue;
    }
    for (size_t m = 0; m < n; m++) {
      if (wake[m] && overlap(&d->items[m], it)) {
        wake[a] = 1;
        autos++;
        break;
      }
    }
  }
  for (size_t i = 0; i < n; i++) {
    if (wake[i]) {
      d->items[i].flags &= (uint16_t)~FLP_ITEM_MUTED;
    }
    if (mute[i]) {
      d->items[i].flags |= FLP_ITEM_MUTED;
    }
  }
  if (renders) {
    daw_flp_report(d,
                   "consolidated: %zu renders muted, the MIDI under them "
                   "playing (%zu items, %zu automation clips)",
                   renders, parts, autos);
  }
  if (fx) {
    daw_flp_report(d,
                   "consolidated: %zu inserts' effects on again, off in FL "
                   "once their part was rendered (%s)",
                   fx, names);
  }
  if (kept) {
    daw_flp_report(d,
                   "consolidated: %zu renders with no muted MIDI under them "
                   "(copies, or their MIDI gone): played as they were",
                   kept);
  }
out:
  free(wake);
  free(mute);
  free(live_ch);
  free(live_ins);
}
