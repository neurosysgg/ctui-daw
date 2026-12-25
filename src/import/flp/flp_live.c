/* FL's consolidated parts played from their MIDI (notes/render-tests.md
 * "Frozen tracks rebuilt"; DAW_FLP_LIVE). FL's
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
 * fades (a part fading in over 15 bars) -- goes where its parts'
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
  const char *file_name = sample;
  for (const char *c = sample; *c; c++) {
    if (*c == '/' || *c == '\\') {
      file_name = c + 1;
    }
  }

  static const char TAG[] = " (consolidated)";
  for (const char *c = file_name; *c; c++) {
    if (strncasecmp(c, TAG, sizeof TAG - 1) == 0) {
      size_t len = (size_t)(c - file_name);
      len = len < cap ? len : cap - 1;
      memcpy(out, file_name, len);
      out[len] = '\0';

      return len > 0;
    }
  }

  return 0;
}

/* `text`'s name as compared: FL's " #2" of a copy dropped, spaces around too */
static int same(const char *text, const char *name) {
  if (!text) {
    return 0;
  }

  while (*text == ' ') {
    text++;
  }

  size_t len = strlen(text);
  while (len && text[len - 1] == ' ') {
    len--;
  }

  size_t idx = len;
  while (idx && isdigit((unsigned char)text[idx - 1])) {
    idx--;
  }

  if (idx >= 2 && idx < len && text[idx - 1] == '#' && text[idx - 2] == ' ') {
    len = idx - 2;
  }

  return strlen(name) == len && strncasecmp(text, name, len) == 0;
}

static int overlap(const FLP_ITEM *a, const FLP_ITEM *b) {
  return (uint64_t)a->pos < (uint64_t)b->pos + b->len &&
         (uint64_t)a->pos + a->len > (uint64_t)b->pos;
}

/* item it's playlist row (-1 past the tracks) */
static int row(const FLP_DOC *doc, const FLP_ITEM *item) {
  const int top = doc->major >= 20 ? 500 : 200;
  const int row = top - (int)item->track;
  return row >= 0 && row < FLP_MAX_TRACKS ? row : -1;
}

/* the playlist track's name an item is on, FL's "Track N" unnamed */
static int on_track(const FLP_DOC *doc, const FLP_ITEM *item,
                    const char *name) {
  const int row_at = row(doc, item);
  if (row_at < 0) {
    return 0;
  }

  if (doc->track_name[row_at]) {
    return same(doc->track_name[row_at], name);
  }

  char text[24];
  snprintf(text, sizeof text, "Track %d", row_at + 1);
  return same(text, name);
}

static const FLP_PATTERN *pattern(const FLP_DOC *doc, int num) {
  for (size_t i = 0; i < doc->n_pat; i++) {
    if (doc->pat[i].num == num) {
      return &doc->pat[i];
    }
  }

  return NULL;
}

/* the inserts a channel's audio goes through from insert i (the routes
 * heard, not a sidechain's at 0) marked in on */
static void way(const FLP_DOC *doc, int i, char *on) {
  if (!doc->ins || i < 0 || i >= FLP_MAX_INSERTS || on[i]) {
    return;
  }

  on[i] = 1;
  for (int k = 0; k < FLP_MAX_INSERTS; k++) {
    if (k != i && doc->ins[i].route[k] && doc->ins[i].level[k] != 0) {
      way(doc, k, on);
    }
  }
}

/* the automation clip `channel` moves only what's brought back */
static int moves_live(const FLP_DOC *doc, const FLP_CHANNEL *channel,
                      const char *live_ch, const char *live_ins) {
  int any = 0;
  for (size_t r = 0; r < doc->n_remotes; r++) {
    if (doc->remotes[r].chan != channel->num) {
      continue;
    }

    int c;
    int i;
    daw_flp_target_owner(doc->remotes[r].target, &c, &i);

    const FLP_CHANNEL *tc = c >= 0 ? daw_flp_channel(doc, c) : NULL;
    if (tc ? !live_ch[tc - doc->ch]
           : i < 0 || i >= FLP_MAX_INSERTS || !live_ins[i]) {
      return 0;
    }

    any = 1;
  }

  return any;
}

/* the channels the parts under render it play (those woken, by name):
 * malloc'd into *out, how many (0 and *out NULL: none, or out of memory:
 * doc->failed) */
static size_t part_chans(FLP_DOC *doc, const FLP_ITEM *item, const char *wake,
                         const char *name, int **out) {
  size_t n_out = 0;
  *out = NULL;

  for (size_t count = 0; count < doc->n_items; count++) {
    const FLP_ITEM *other_item = &doc->items[count];
    const FLP_PATTERN *the_pattern =
        wake[count] && other_item->item > FLP_PATTERN_BASE &&
                overlap(other_item, item)
            ? pattern(doc, other_item->item - FLP_PATTERN_BASE)
            : NULL;

    if (!the_pattern ||
        !(same(the_pattern->name, name) || on_track(doc, other_item, name))) {
      continue;
    }

    for (size_t k = 0; k < the_pattern->n_notes; k++) {
      const FLP_CHANNEL *channel =
          daw_flp_channel(doc, the_pattern->notes[k].chan);
      const int ci = channel ? (int)(channel - doc->ch) : -1;
      int seen = ci < 0;

      for (size_t j = 0; j < n_out && !seen; j++) {
        seen = (*out)[j] == ci;
      }

      if (seen) {
        continue;
      }

      int *ch = realloc(*out, (n_out + 1) * sizeof *ch);
      if (!ch) {
        doc->failed = 1;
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
static void keep_gain(FLP_DOC *doc, const FLP_ITEM *item, int render_ins,
                      int *chans, size_t n_chans) {
  const int level = item->more && isfinite(item->volume) && item->volume > 0 &&
                    item->volume != 1;
  if (!item->more || (!level && item->fade_in <= 0 && item->fade_out <= 0)) {
    free(chans);
    return;
  }

  FLP_LIVE_GAIN *grown = realloc(doc->live_gains, (doc->n_live_gains + 1) *
                                                      sizeof *doc->live_gains);
  if (!grown) {
    doc->failed = 1;
    free(chans);
    return;
  }

  doc->live_gains = grown;
  grown[doc->n_live_gains++] =
      (FLP_LIVE_GAIN){item->pos,
                      item->len,
                      item->fade_in > 0 ? item->fade_in : 0,
                      item->fade_out > 0 ? item->fade_out : 0,
                      level ? item->volume : 1,
                      render_ins,
                      chans,
                      n_chans,
                      NULL,
                      0};
}

/* what processed render `row` after it processes its parts too: a render is
 * taken where the inserts FL then switched off (again: on once more
 * here) end, so the last of them on the parts' way -- routed out of
 * them -- is routed into `row`'s insert instead (a bass's post chain into
 * its render: an EQ and a multiband after the render, which the
 * parts went round); none switched off, nothing moves. How many routes
 * moved */
static int reroute(FLP_DOC *doc, int row, const int *chans, size_t n_chans,
                   const char *again) {
  char parts[FLP_MAX_INSERTS] = {0};
  if (!doc->ins || row < 0 || row >= FLP_MAX_INSERTS) {
    return 0;
  }

  for (size_t k = 0; k < n_chans; k++) {
    way(doc, doc->ch[chans[k]].insert, parts);
  }

  if (parts[row]) {
    return 0; /* they go through it already */
  }

  int moved = 0;
  for (int i = 0; i < FLP_MAX_INSERTS; i++) {
    if (!parts[i] || !again[i]) {
      continue;
    }

    for (int k = 0; k < FLP_MAX_INSERTS; k++) {
      if (k != i && k != row && !again[k] && doc->ins[i].route[k] &&
          doc->ins[i].level[k] != 0) {
        doc->ins[i].route[row] = 1;
        doc->ins[i].level[row] = doc->ins[i].level[k];
        doc->ins[i].route[k] = 0;
        moved++;
      }
    }
  }

  return moved;
}

/* where render `live_gain`'s level goes (its ins): the inserts on its parts'
 * way, off the render's -- an insert whose effects came back on (again) the
 * parts' --, routed into it */
static void gain_inserts(FLP_DOC *doc, FLP_LIVE_GAIN *live_gain,
                         const char *again) {
  char parts[FLP_MAX_INSERTS] = {0};
  char render[FLP_MAX_INSERTS] = {0};

  if (!doc->ins) {
    return;
  }

  way(doc, live_gain->render_ins, render);
  for (size_t k = 0; k < live_gain->n_chans; k++) {
    way(doc, doc->ch[live_gain->chans[k]].insert, parts);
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
      joins = k != i && render[k] && doc->ins[i].route[k] &&
              doc->ins[i].level[k] != 0;
    }

    int *in = joins
                  ? realloc(live_gain->ins, (live_gain->n_ins + 1) * sizeof *in)
                  : NULL;
    if (joins && !in) {
      doc->failed = 1;
      return;
    }

    if (in) {
      live_gain->ins = in;
      live_gain->ins[live_gain->n_ins++] = i;
    }
  }
}

void daw_flp_live(FLP_DOC *doc) {
  const size_t n_items = doc->n_items;
  char *wake = calloc(n_items + 1, 1);
  char *mute = calloc(n_items + 1, 1);
  size_t *found_r = calloc(n_items + 1, sizeof *found_r);
  size_t n_found = 0;
  char *live_ch = calloc(doc->n_ch + 1, 1);
  char *live_ins = calloc(5 * FLP_MAX_INSERTS, 1);

  if (!wake || !mute || !live_ch || !live_ins || !found_r) {
    doc->failed = 1;
    goto out;
  }

  /* the ways of the renders muted, of those kept, of the parts back */
  char *render_ins = live_ins + FLP_MAX_INSERTS;
  char *kept_ins = render_ins + FLP_MAX_INSERTS;
  char *ch_way = kept_ins + FLP_MAX_INSERTS;
  char *again = ch_way + FLP_MAX_INSERTS; /* effects on again */
  size_t renders = 0;
  size_t kept = 0;
  size_t parts = 0;
  size_t autos = 0;
  size_t fx = 0;
  int rerouted = 0;

  /* the renders and what's under them */
  for (size_t r = 0; r < n_items; r++) {
    const FLP_ITEM *item = &doc->items[r];
    const FLP_CHANNEL *channel =
        item->item < FLP_PATTERN_BASE ? daw_flp_channel(doc, item->item) : NULL;
    char name[256];

    if (!channel || channel->type != FLP_AUDIO ||
        (item->flags & FLP_ITEM_MUTED) || !channel->sample ||
        !render_of(channel->sample, name, sizeof name)) {
      continue;
    }

    int found = 0;
    for (size_t count = 0; count < n_items; count++) {
      const FLP_ITEM *other_item = &doc->items[count];
      if (!(other_item->flags & FLP_ITEM_MUTED) ||
          other_item->item <= FLP_PATTERN_BASE || !overlap(other_item, item)) {
        continue;
      }

      const FLP_PATTERN *the_pattern =
          pattern(doc, other_item->item - FLP_PATTERN_BASE);
      if ((the_pattern && same(the_pattern->name, name)) ||
          on_track(doc, other_item, name)) {
        parts += !wake[count];
        wake[count] = found = 1;
      }
    }

    if (found) {
      mute[r] = 1;
      renders++;
      way(doc, channel->insert, render_ins);
      found_r[n_found++] = r;
    }

    else {
      kept++;
      way(doc, channel->insert, kept_ins);
    }
  }

  /* the channels the woken patterns play, the inserts on their way */
  for (size_t count = 0; count < n_items; count++) {
    const FLP_PATTERN *the_pattern =
        wake[count] ? pattern(doc, doc->items[count].item - FLP_PATTERN_BASE)
                    : NULL;
    for (size_t k = 0; the_pattern && k < the_pattern->n_notes; k++) {
      const FLP_CHANNEL *channel =
          daw_flp_channel(doc, the_pattern->notes[k].chan);
      if (channel && !live_ch[channel - doc->ch]) {
        live_ch[channel - doc->ch] = 1;
        way(doc, channel->insert, ch_way);
      }
    }
  }

  char names[160] = "";
  for (int i = 0; i < FLP_MAX_INSERTS; i++) {
    live_ins[i] = ch_way[i] && !render_ins[i];
    /* an insert whose effects FL has off on a part's way back -- its
     * render went through them, then they went off so it wouldn't twice
     * -- on again, unless a render still playing goes through it */
    FLP_INSERT *in = doc->ins ? &doc->ins[i] : NULL;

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
  for (size_t frame = 0; frame < n_found && !doc->failed; frame++) {
    const FLP_ITEM *item = &doc->items[found_r[frame]];
    const FLP_CHANNEL *channel = daw_flp_channel(doc, item->item);
    char name[256];
    render_of(channel->sample, name, sizeof name);
    int *chans = NULL;
    const size_t n_chans = part_chans(doc, item, wake, name, &chans);

    rerouted += reroute(doc, channel->insert, chans, n_chans, again);
    keep_gain(doc, item, channel->insert, chans, n_chans);
  }

  for (size_t g = 0; g < doc->n_live_gains; g++) {
    gain_inserts(doc, &doc->live_gains[g], again);
  }

  /* their automation */
  for (size_t at = 0; at < n_items; at++) {
    const FLP_ITEM *item = &doc->items[at];
    const FLP_CHANNEL *channel =
        item->item < FLP_PATTERN_BASE ? daw_flp_channel(doc, item->item) : NULL;

    if (!channel || channel->type != FLP_AUTOMATION ||
        !(item->flags & FLP_ITEM_MUTED) ||
        !moves_live(doc, channel, live_ch, live_ins)) {
      continue;
    }

    for (size_t count = 0; count < n_items; count++) {
      if (wake[count] && overlap(&doc->items[count], item)) {
        wake[at] = 1;
        autos++;
        break;
      }
    }
  }

  for (size_t i = 0; i < n_items; i++) {
    if (wake[i]) {
      doc->items[i].flags &= (uint16_t)~FLP_ITEM_MUTED;
    }

    if (mute[i]) {
      doc->items[i].flags |= FLP_ITEM_MUTED;
    }
  }

  if (renders) {
    daw_flp_report(doc,
                   "consolidated: %zu renders muted, the MIDI under them "
                   "playing (%zu items, %zu automation clips)",
                   renders, parts, autos);
  }

  if (fx) {
    daw_flp_report(doc,
                   "consolidated: %zu inserts' effects on again, off in FL "
                   "once their part was rendered (%s)",
                   fx, names);
  }

  if (rerouted) {
    daw_flp_report(doc,
                   "consolidated: %d routes into a render's insert, its "
                   "parts processed by what processed it after it",
                   rerouted);
  }

  if (kept) {
    daw_flp_report(doc,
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

static void put(DAW_ENVELOPE *env, const DAW_PARAM_INFO *info, int64_t tick,
                double db, size_t *failed) {
  db = fmin(fmax(db, info->min), info->max);
  if (daw_env_insert(env, tick < 0 ? 0 : tick,
                     (float)daw_param_to_norm(info, (float)db)) < 0) {
    (*failed)++;
  }
}

/* the dB of amplitude x on top of `gain`, at the Utility's floor for silence */
static double ramp_db(double gain, double x) {
  return x > 1e-6 ? gain + 20 * log10(x) : DAW_UTILITY_FLOOR_DB;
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
  const FLP_LIVE_GAIN *x = *(FLP_LIVE_GAIN *const *)a;
  const FLP_LIVE_GAIN *y = *(FLP_LIVE_GAIN *const *)b;
  return (x->pos > y->pos) - (x->pos < y->pos);
}

/* the track channel ci's notes play on */
static DAW_TRACK *note_track(const FLP_BUILD *build, int ci) {
  return ci < 0 || (size_t)ci >= build->doc->n_ch ? NULL
         : build->noted[ci]                       ? build->noted[ci]
                                                  : build->track[ci];
}

/* whether `live_gain`'s level goes on `track`: an insert's of its, else a
 * channel's */
static int goes_on(const FLP_BUILD *build, const FLP_LIVE_GAIN *live_gain,
                   const DAW_TRACK *track) {
  for (size_t k = 0; k < live_gain->n_ins; k++) {
    if (build->placed && live_gain->ins[k] < build->doc->n_ins &&
        build->placed[live_gain->ins[k]].track == track) {
      return 1;
    }
  }

  for (size_t k = 0; !live_gain->n_ins && k < live_gain->n_chans; k++) {
    if (note_track(build, live_gain->chans[k]) == track) {
      return 1;
    }
  }

  return 0;
}

void daw_flp_live_gains(FLP_BUILD *build) {
  FLP_DOC *doc = build->doc;
  const DAW_TEMPO_MAP *tempo_map = &build->p->tempo;
  const FLP_LIVE_GAIN **mine = calloc(doc->n_live_gains + 1, sizeof *mine);

  if (!mine) {
    daw_flp_failed(build);
    return;
  }

  size_t tracks = 0;
  size_t failed = 0;

  for (size_t i = 0; i < build->p->n_tracks; i++) {
    DAW_TRACK *track = build->p->tracks[i];
    /* the renders whose parts play on `track`, in time */
    size_t count = 0;

    for (size_t g = 0; g < doc->n_live_gains; g++) {
      if (goes_on(build, &doc->live_gains[g], track)) {
        mine[count++] = &doc->live_gains[g];
      }
    }

    if (!count) {
      continue;
    }

    qsort(mine, count, sizeof *mine, by_pos);
    DAW_DEVICE *utility = daw_chain_add(&track->chain, "daw.utility");
    DAW_ENVELOPE *env =
        utility ? daw_env_get(track, DAW_AUTO_DEVICE, utility->id, UT_GAIN)
                : NULL;

    if (!env) {
      daw_flp_failed(build);
      break;
    }

    const DAW_PARAM_INFO *info = &utility->type->params[UT_GAIN];
    tracks++;
    int64_t prev = -2;

    for (size_t k = 0; k < count; k++) {
      const FLP_LIVE_GAIN *live_gain = mine[k];
      const int64_t t0 = daw_flp_tick(build, live_gain->pos);
      const int64_t t1 =
          daw_flp_tick(build, (uint64_t)live_gain->pos + live_gain->len);
      const int64_t f0 = daw_tempo_map_frame(tempo_map, t0);
      const int64_t frame = daw_tempo_map_frame(tempo_map, t1);
      const double db = 20 * log10(live_gain->volume);
      /* the fades in frames, held inside the clip */
      const int64_t span = frame > f0 ? frame - f0 : 0;
      const int64_t in = fade_frames(live_gain->fade_in, build->p->rate, span);
      const int64_t out =
          fade_frames(live_gain->fade_out, build->p->rate, span - in);
      const int64_t tin = in ? daw_tempo_map_tick(tempo_map, f0 + in) : t0;
      const int64_t tout =
          out ? daw_tempo_map_tick(tempo_map, frame - out) : t1;

      if (t0 > prev + 1 && t0 > 0) {
        put(env, info, t0 - 1, 0, &failed); /* 0 dB up to it */
      }

      for (int j = 0; j <= FADE_POINTS && tin > t0; j++) {
        put(env, info, t0 + (tin - t0) * j / FADE_POINTS,
            ramp_db(db, (double)j / FADE_POINTS), &failed);
      }

      if (tin <= t0) {
        put(env, info, t0, db, &failed);
      }

      for (int j = 0; j <= FADE_POINTS && t1 > tout; j++) {
        put(env, info, tout + (t1 - tout) * j / FADE_POINTS,
            ramp_db(db, 1 - (double)j / FADE_POINTS), &failed);
      }

      if (t1 <= tout) {
        put(env, info, t1, db, &failed);
      }

      if (k + 1 == count || daw_flp_tick(build, mine[k + 1]->pos) > t1 + 1) {
        put(env, info, t1 + 1, 0, &failed); /* and from after it */
      }

      prev = t1;
    }
  }

  free(mine);
  if (failed) {
    daw_flp_failed(build);
  }

  if (tracks) {
    daw_flp_report(doc,
                   "consolidated: %zu muted renders' gains / fades on the "
                   "%zu tracks playing their parts (a Gain Tool's gain lane)",
                   doc->n_live_gains, tracks);
  }
}
