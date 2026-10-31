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
 * plays as it was. A muted render's own level -- its clip's gain, its
 * fades (ill's growls fading in over 15 bars) -- goes where its parts'
 * audio meets the render's way, after what the render had baked in (a
 * distortion chain would flatten a fade before it): a Utility at the end
 * of each insert on the parts' way that routes into the render's (an
 * insert whose effects come back on counting as the parts'), else at the
 * end of the parts' own tracks; its gain a lane, 0 dB outside renders. */

#include "flp_internal.h"

#include "engine/automation.h"
#include "engine/effects/utility.h"

#include <ctype.h>
#include <math.h>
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

/* the channels the parts under render it play (those woken, by name):
 * malloc'd into *out, how many (0 and *out NULL: none, or out of memory:
 * d->failed) */
static size_t part_chans(FLP_DOC *d, const FLP_ITEM *it, const char *wake,
                         const char *name, int **out) {
  size_t n_out = 0;
  *out = NULL;
  for (size_t m = 0; m < d->n_items; m++) {
    const FLP_ITEM *s = &d->items[m];
    const FLP_PATTERN *p =
        wake[m] && s->item > FLP_PATTERN_BASE && overlap(s, it)
            ? pattern(d, s->item - FLP_PATTERN_BASE)
            : NULL;
    if (!p || !(same(p->name, name) || on_track(d, s, name))) {
      continue;
    }
    for (size_t k = 0; k < p->n_notes; k++) {
      const FLP_CHANNEL *c = daw_flp_channel(d, p->notes[k].chan);
      const int ci = c ? (int)(c - d->ch) : -1;
      int seen = ci < 0;
      for (size_t j = 0; j < n_out && !seen; j++) {
        seen = (*out)[j] == ci;
      }
      if (seen) {
        continue;
      }
      int *ch = realloc(*out, (n_out + 1) * sizeof *ch);
      if (!ch) {
        d->failed = 1;
        free(*out);
        *out = NULL;
        return 0;
      }
      *out = ch;
      (*out)[n_out++] = ci;
    }
  }
  return n_out;
}

/* render it's level (a gain or a fade on its clip) kept with its parts'
 * channels (chans, taken over) */
static void keep_gain(FLP_DOC *d, const FLP_ITEM *it, int render_ins,
                      int *chans, size_t n_chans) {
  const int level =
      it->more && isfinite(it->volume) && it->volume > 0 && it->volume != 1;
  if (!it->more || (!level && it->fade_in <= 0 && it->fade_out <= 0)) {
    free(chans);
    return;
  }
  FLP_LIVE_GAIN *g =
      realloc(d->live_gains, (d->n_live_gains + 1) * sizeof *d->live_gains);
  if (!g) {
    d->failed = 1;
    free(chans);
    return;
  }
  d->live_gains = g;
  g[d->n_live_gains++] = (FLP_LIVE_GAIN){it->pos,
                                         it->len,
                                         it->fade_in > 0 ? it->fade_in : 0,
                                         it->fade_out > 0 ? it->fade_out : 0,
                                         level ? it->volume : 1,
                                         render_ins,
                                         chans,
                                         n_chans,
                                         NULL,
                                         0};
}

/* what processed render r after it processes its parts too: a render is
 * taken where the inserts FL then switched off (again: on once more
 * here) end, so the last of them on the parts' way -- routed out of
 * them -- is routed into r's insert instead (ill's GROWL POST CHAIN into
 * [C] GROWLS: an EQ and a multiband after the growls' render, which the
 * parts went round); none switched off, nothing moves. How many routes
 * moved */
static int reroute(FLP_DOC *d, int r, const int *chans, size_t n_chans,
                   const char *again) {
  char parts[FLP_MAX_INSERTS] = {0};
  if (!d->ins || r < 0 || r >= FLP_MAX_INSERTS) {
    return 0;
  }
  for (size_t k = 0; k < n_chans; k++) {
    way(d, d->ch[chans[k]].insert, parts);
  }
  if (parts[r]) {
    return 0; /* they go through it already */
  }
  int moved = 0;
  for (int i = 0; i < FLP_MAX_INSERTS; i++) {
    if (!parts[i] || !again[i]) {
      continue;
    }
    for (int k = 0; k < FLP_MAX_INSERTS; k++) {
      if (k != i && k != r && !again[k] && d->ins[i].route[k] &&
          d->ins[i].level[k] != 0) {
        d->ins[i].route[r] = 1;
        d->ins[i].level[r] = d->ins[i].level[k];
        d->ins[i].route[k] = 0;
        moved++;
      }
    }
  }
  return moved;
}

/* where render g's level goes (its ins): the inserts on its parts' way,
 * off the render's -- an insert whose effects came back on (again) the
 * parts' --, routed into it */
static void gain_inserts(FLP_DOC *d, FLP_LIVE_GAIN *g, const char *again) {
  char parts[FLP_MAX_INSERTS] = {0}, render[FLP_MAX_INSERTS] = {0};
  if (!d->ins) {
    return;
  }
  way(d, g->render_ins, render);
  for (size_t k = 0; k < g->n_chans; k++) {
    way(d, d->ch[g->chans[k]].insert, parts);
  }
  for (int i = 0; i < FLP_MAX_INSERTS; i++) {
    render[i] = render[i] && !again[i];
  }
  for (int i = 0; i < FLP_MAX_INSERTS; i++) {
    if (!parts[i] || render[i]) {
      continue;
    }
    int joins = 0;
    for (int k = 0; k < FLP_MAX_INSERTS && !joins; k++) {
      joins =
          k != i && render[k] && d->ins[i].route[k] && d->ins[i].level[k] != 0;
    }
    int *in = joins ? realloc(g->ins, (g->n_ins + 1) * sizeof *in) : NULL;
    if (joins && !in) {
      d->failed = 1;
      return;
    }
    if (in) {
      g->ins = in;
      g->ins[g->n_ins++] = i;
    }
  }
}

void daw_flp_live(FLP_DOC *d) {
  const size_t n = d->n_items;
  char *wake = calloc(n + 1, 1), *mute = calloc(n + 1, 1);
  size_t *found_r = calloc(n + 1, sizeof *found_r), n_found = 0;
  char *live_ch = calloc(d->n_ch + 1, 1);
  char *live_ins = calloc(5 * FLP_MAX_INSERTS, 1);
  if (!wake || !mute || !live_ch || !live_ins || !found_r) {
    d->failed = 1;
    goto out;
  }
  /* the ways of the renders muted, of those kept, of the parts back */
  char *render_ins = live_ins + FLP_MAX_INSERTS;
  char *kept_ins = render_ins + FLP_MAX_INSERTS;
  char *ch_way = kept_ins + FLP_MAX_INSERTS;
  char *again = ch_way + FLP_MAX_INSERTS; /* effects on again */
  size_t renders = 0, kept = 0, parts = 0, autos = 0, fx = 0;
  int rerouted = 0;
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
      found_r[n_found++] = r;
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
      again[i] = 1;
      fx++;
      const size_t at = strlen(names);
      snprintf(names + at, sizeof names - at, "%s%s", at ? ", " : "",
               in->name ? in->name : "an insert");
    }
  }
  /* the renders' parts through what processed them after them, their
   * levels kept */
  for (size_t f = 0; f < n_found && !d->failed; f++) {
    const FLP_ITEM *it = &d->items[found_r[f]];
    const FLP_CHANNEL *c = daw_flp_channel(d, it->item);
    char name[256];
    render_of(c->sample, name, sizeof name);
    int *chans = NULL;
    const size_t n_chans = part_chans(d, it, wake, name, &chans);
    rerouted += reroute(d, c->insert, chans, n_chans, again);
    keep_gain(d, it, c->insert, chans, n_chans);
  }
  for (size_t g = 0; g < d->n_live_gains; g++) {
    gain_inserts(d, &d->live_gains[g], again);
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
  if (rerouted) {
    daw_flp_report(d,
                   "consolidated: %d routes into a render's insert, its "
                   "parts processed by what processed it after it",
                   rerouted);
  }
  if (kept) {
    daw_flp_report(d,
                   "consolidated: %zu renders with no muted MIDI under them "
                   "(copies, or their MIDI gone): played as they were",
                   kept);
  }
out:
  free(found_r);
  free(wake);
  free(mute);
  free(live_ch);
  free(live_ins);
}

/* --- the renders' levels on the live tracks ------------------------------ */

/* points along a fade, a ramp of amplitude (linear, as an audio clip's) */
#define FADE_POINTS 24

static void put(DAW_ENVELOPE *e, const DAW_PARAM_INFO *pi, int64_t tick,
                double db, size_t *failed) {
  db = fmin(fmax(db, pi->min), pi->max);
  if (daw_env_insert(e, tick < 0 ? 0 : tick,
                     (float)daw_param_to_norm(pi, (float)db)) < 0) {
    (*failed)++;
  }
}

/* the dB of amplitude x on top of g, at the Utility's floor for silence */
static double ramp_db(double g, double x) {
  return x > 1e-6 ? g + 20 * log10(x) : DAW_UTILITY_FLOOR_DB;
}

/* ms as frames, 0 .. most (not a length: 0) */
static int64_t fade_frames(float ms, uint32_t rate, int64_t most) {
  if (!isfinite(ms) || ms <= 0 || most <= 0) {
    return 0;
  }
  const double f = ms / 1000.0 * rate;
  return f >= (double)most ? most : (int64_t)llround(f);
}

static int by_pos(const void *a, const void *b) {
  const FLP_LIVE_GAIN *x = *(FLP_LIVE_GAIN *const *)a,
                      *y = *(FLP_LIVE_GAIN *const *)b;
  return (x->pos > y->pos) - (x->pos < y->pos);
}

/* the track channel ci's notes play on */
static DAW_TRACK *note_track(const FLP_BUILD *b, int ci) {
  return ci < 0 || (size_t)ci >= b->doc->n_ch ? NULL
         : b->noted[ci]                       ? b->noted[ci]
                                              : b->track[ci];
}

/* whether lg's level goes on t: an insert's of its, else a channel's */
static int goes_on(const FLP_BUILD *b, const FLP_LIVE_GAIN *lg,
                   const DAW_TRACK *t) {
  for (size_t k = 0; k < lg->n_ins; k++) {
    if (b->placed && lg->ins[k] < b->doc->n_ins &&
        b->placed[lg->ins[k]].track == t) {
      return 1;
    }
  }
  for (size_t k = 0; !lg->n_ins && k < lg->n_chans; k++) {
    if (note_track(b, lg->chans[k]) == t) {
      return 1;
    }
  }
  return 0;
}

void daw_flp_live_gains(FLP_BUILD *b) {
  FLP_DOC *d = b->doc;
  const DAW_TEMPO_MAP *m = &b->p->tempo;
  const FLP_LIVE_GAIN **mine = calloc(d->n_live_gains + 1, sizeof *mine);
  if (!mine) {
    daw_flp_failed(b);
    return;
  }
  size_t tracks = 0, failed = 0;
  for (size_t i = 0; i < b->p->n_tracks; i++) {
    DAW_TRACK *t = b->p->tracks[i];
    /* the renders whose parts play on t, in time */
    size_t n = 0;
    for (size_t g = 0; g < d->n_live_gains; g++) {
      if (goes_on(b, &d->live_gains[g], t)) {
        mine[n++] = &d->live_gains[g];
      }
    }
    if (!n) {
      continue;
    }
    qsort(mine, n, sizeof *mine, by_pos);
    DAW_DEVICE *u = daw_chain_add(&t->chain, "daw.utility");
    DAW_ENVELOPE *e =
        u ? daw_env_get(t, DAW_AUTO_DEVICE, u->id, UT_GAIN) : NULL;
    if (!e) {
      daw_flp_failed(b);
      break;
    }
    const DAW_PARAM_INFO *pi = &u->type->params[UT_GAIN];
    tracks++;
    int64_t prev = -2;
    for (size_t k = 0; k < n; k++) {
      const FLP_LIVE_GAIN *lg = mine[k];
      const int64_t t0 = daw_flp_tick(b, lg->pos),
                    t1 = daw_flp_tick(b, (uint64_t)lg->pos + lg->len);
      const int64_t f0 = daw_tempo_map_frame(m, t0),
                    f1 = daw_tempo_map_frame(m, t1);
      const double g = 20 * log10(lg->volume);
      /* the fades in frames, held inside the clip */
      const int64_t span = f1 > f0 ? f1 - f0 : 0;
      const int64_t in = fade_frames(lg->fade_in, b->p->rate, span),
                    out = fade_frames(lg->fade_out, b->p->rate, span - in);
      const int64_t tin = in ? daw_tempo_map_tick(m, f0 + in) : t0;
      const int64_t tout = out ? daw_tempo_map_tick(m, f1 - out) : t1;
      if (t0 > prev + 1 && t0 > 0) {
        put(e, pi, t0 - 1, 0, &failed); /* 0 dB up to it */
      }
      for (int j = 0; j <= FADE_POINTS && tin > t0; j++) {
        put(e, pi, t0 + (tin - t0) * j / FADE_POINTS,
            ramp_db(g, (double)j / FADE_POINTS), &failed);
      }
      if (tin <= t0) {
        put(e, pi, t0, g, &failed);
      }
      for (int j = 0; j <= FADE_POINTS && t1 > tout; j++) {
        put(e, pi, tout + (t1 - tout) * j / FADE_POINTS,
            ramp_db(g, 1 - (double)j / FADE_POINTS), &failed);
      }
      if (t1 <= tout) {
        put(e, pi, t1, g, &failed);
      }
      if (k + 1 == n || daw_flp_tick(b, mine[k + 1]->pos) > t1 + 1) {
        put(e, pi, t1 + 1, 0, &failed); /* and from after it */
      }
      prev = t1;
    }
  }
  free(mine);
  if (failed) {
    daw_flp_failed(b);
  }
  if (tracks) {
    daw_flp_report(d,
                   "consolidated: %zu muted renders' gains / fades on the "
                   "%zu tracks playing their parts (a Gain Tool's gain lane)",
                   d->n_live_gains, tracks);
  }
}
