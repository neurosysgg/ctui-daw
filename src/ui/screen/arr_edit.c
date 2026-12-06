#define _POSIX_C_SOURCE 200809L
#include "fx/dyn.h"
#include "screen_internal.h"

/* --- edits -------------------------------------------------------------- */

/* the cursor at tick, the view following it */
int daw_screen_fits(const DAW_TRACK *t, const DAW_CLIP *c) {
  return c->sample ? t->kind == DAW_TRACK_AUDIO : t->kind == DAW_TRACK_MIDI;
}

void daw_screen_cursor_to(SCREEN *s, int64_t tick) {
  s->cursor = tick < 0 ? 0 : tick;
  daw_arr_reveal(&s->view, s->cursor, s->tl_w, 4);
}

/* after an edit of the clips: the song again, the cursor kept */
void daw_screen_clips_changed(SCREEN *s) {
  daw_screen_reinstall(s);
  if (s->p->looping) {
    daw_engine_loop(s->e, 1, s->p->loop[0], s->p->loop[1]);
  }
}

/* clip c of track t to start on track to (the cursor kept on it) */
void daw_screen_move_clip(SCREEN *s, DAW_TRACK *t, DAW_CLIP *c, DAW_TRACK *to,
                          int64_t start) {
  if (!t || !c) {
    snprintf(s->msg, sizeof s->msg, "No clip at the cursor.");
    return;
  }
  if (!daw_screen_fits(to, c) || daw_screen_frozen(s, t) ||
      daw_screen_frozen(s, to)) {
    return;
  }
  const int64_t off = s->cursor - c->start;
  start = start < 0 ? 0 : start;
  daw_screen_edit(s, "Move clip");
  DAW_CLIP *now = daw_arr_move(s->h, s->p, t, c, to, start);
  if (!now) {
    daw_edit_cancel(s->h); /* half done: back */
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  daw_screen_done(s);
  const int ti = daw_track_index(s->p, to);
  if (ti != s->track) {
    daw_screen_select_track(s, ti);
  }
  daw_screen_cursor_to(s, now->start + off);
  s->reveal = 1;
  daw_screen_clips_changed(s);
}

/* the nearest track shown above / below the selected one that clip c
 * can go onto (its kind), -1 */
int daw_screen_like_lane(SCREEN *s, const DAW_CLIP *c, int dir) {
  int i = s->track;
  for (;;) {
    int j = daw_arr_step_track(s->p, i, dir);
    if (j == i) {
      return -1;
    }
    if (daw_screen_fits(s->p->tracks[j], c)) {
      return j;
    }
    i = j;
  }
}

void daw_screen_do_split(SCREEN *s) {
  DAW_CLIP *c = daw_screen_clip(s);
  if (!c || s->cursor <= c->start) {
    snprintf(s->msg, sizeof s->msg, "%s",
             c ? "The cursor is at the clip's start."
               : "No clip at the cursor.");
    return;
  }
  if (daw_screen_frozen(s, daw_screen_track(s))) {
    return;
  }
  daw_screen_edit(s, "Split clip");
  DAW_CLIP *tail = daw_arr_split(s->h, s->p, daw_screen_track(s), c, s->cursor);
  if (!tail) {
    daw_edit_cancel(s->h);
    return;
  }
  daw_screen_done(s);
  daw_screen_clips_changed(s);
}

void daw_screen_duplicate(SCREEN *s) {
  DAW_CLIP *c = daw_screen_clip(s);
  if (!c) {
    snprintf(s->msg, sizeof s->msg, "No clip at the cursor.");
    return;
  }
  if (daw_screen_frozen(s, daw_screen_track(s))) {
    return;
  }
  const int64_t off = s->cursor - c->start;
  daw_screen_edit(s, "Duplicate clip");
  DAW_CLIP *d = daw_arr_duplicate(s->h, s->p, daw_screen_track(s), c);
  if (!d) {
    daw_edit_cancel(s->h);
    return;
  }
  daw_screen_done(s);
  daw_screen_cursor_to(s, d->start + off); /* the copy selected */
  daw_screen_clips_changed(s);
}

/* ctrl+shift+M: an empty clip a bar long from the grid line at the
 * cursor */
void daw_screen_new_clip(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t || t->kind != DAW_TRACK_MIDI) {
    snprintf(s->msg, sizeof s->msg,
             "Select a MIDI track (ctrl+alt+M makes one).");
    return;
  }
  if (daw_screen_frozen(s, t)) {
    return;
  }
  const int64_t at = daw_arr_snap(s->p, daw_screen_grid(s), s->cursor, -1);
  daw_screen_edit(s, "Insert MIDI clip");
  DAW_CLIP *c =
      daw_arr_new_clip(s->h, s->p, t, at, daw_arr_bar_ticks(s->p, at));
  if (!c) {
    daw_edit_cancel(s->h);
    return;
  }
  daw_screen_done(s);
  daw_screen_cursor_to(s, at);
  daw_screen_clips_changed(s);
}

/* ctrl+C, ctrl+X: the clip at the cursor onto the clipboard (cut: out) */
void daw_screen_copy_clip(SCREEN *s, int cut) {
  DAW_CLIP *c = daw_screen_clip(s);
  DAW_CLIP *d = c ? daw_arr_clip_copy(c) : NULL;
  if (!d) {
    snprintf(s->msg, sizeof s->msg, "%s",
             c ? "Out of memory." : "No clip at the cursor.");
    return;
  }
  daw_screen_range_board_free(s);
  daw_clip_free(s->board);
  s->board = d;
  if (cut && !daw_screen_frozen(s, daw_screen_track(s))) {
    daw_screen_edit(s, "Cut clip");
    daw_arr_delete(s->h, daw_screen_track(s), c);
    daw_screen_done(s);
    daw_screen_clips_changed(s);
  }
}

/* ctrl+V: the clipboard's clip at the grid line at the cursor, the
 * cursor after it (pasting again lays them end to end) */
void daw_screen_paste(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!s->board || !t || !daw_screen_fits(t, s->board)) {
    snprintf(s->msg, sizeof s->msg, "%s",
             !s->board          ? "Nothing copied (ctrl+C)."
             : s->board->sample ? "Select an audio track."
                                : "Select a MIDI track.");
    return;
  }
  if (daw_screen_frozen(s, t)) {
    return;
  }
  const int64_t at = daw_arr_snap(s->p, daw_screen_grid(s), s->cursor, -1);
  daw_screen_edit(s, "Paste clip");
  DAW_CLIP *c = daw_arr_paste(s->h, s->p, t, s->board, at);
  if (!c) {
    daw_edit_cancel(s->h);
    return;
  }
  daw_screen_done(s);
  daw_screen_cursor_to(s, daw_clip_end(c));
  daw_screen_clips_changed(s);
}

void daw_screen_delete_clip(SCREEN *s) {
  DAW_CLIP *c = daw_screen_clip(s);
  if (!c || daw_screen_frozen(s, daw_screen_track(s))) {
    return;
  }
  daw_screen_edit(s, "Delete clip");
  daw_arr_delete(s->h, daw_screen_track(s), c);
  daw_screen_done(s);
  daw_screen_clips_changed(s);
}

void daw_screen_mute_clip(SCREEN *s) {
  DAW_CLIP *c = daw_screen_clip(s);
  if (!c || daw_screen_frozen(s, daw_screen_track(s))) {
    return;
  }
  daw_screen_edit(s, c->muted ? "Unmute clip" : "Mute clip");
  daw_edit_touch(s->h, &c->muted, sizeof c->muted);
  c->muted = !c->muted;
  daw_screen_done(s);
  daw_screen_clips_changed(s);
}

/* --- take lanes (d4d) --------------------------------------------------- */

/* [a, b) of track's take lane `take` comped into it */
void daw_screen_comp(SCREEN *s, int track, int take, int64_t a, int64_t b) {
  DAW_TRACK *t =
      track >= 0 && track < (int)s->p->n_tracks ? s->p->tracks[track] : NULL;
  if (!t || take < 0 || (size_t)take >= t->n_takes || b <= a ||
      daw_screen_frozen(s, t)) {
    return;
  }
  daw_screen_edit(s, "Comp");
  if (!daw_arr_comp(s->h, s->p, t, t->takes[take], a, b)) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
  }
  daw_screen_done(s);
  daw_screen_clips_changed(s);
}

/* Enter on a take lane: its clip at the cursor into the track; ctrl:
 * the grid step there, the cursor on (a comp swiped by key) */
void daw_screen_comp_key(SCREEN *s, int step) {
  if (step) {
    const int64_t a = daw_arr_snap(s->p, daw_screen_grid(s), s->cursor, -1);
    const int64_t b = daw_arr_step(s->p, daw_screen_grid(s), a, 1);
    daw_screen_comp(s, s->track, s->lane_take, a, b);
    daw_screen_cursor_to(s, b);
    return;
  }
  const DAW_CLIP *c = daw_screen_take_clip(s);
  if (!c) {
    snprintf(s->msg, sizeof s->msg,
             "No take at the cursor (ctrl+Enter comps the grid step).");
    return;
  }
  daw_screen_comp(s, s->track, s->lane_take, c->start, daw_clip_end(c));
}

/* Del on a take lane: its clip at the cursor; ctrl: the lane */
void daw_screen_delete_take(SCREEN *s, int lane) {
  DAW_TRACK *t = daw_screen_track(s);
  DAW_TRACK *l = daw_screen_sel_take(s);
  if (!t || !l || daw_screen_frozen(s, t)) {
    return;
  }
  if (lane) {
    char label[64];
    snprintf(label, sizeof label, "Delete %.40s", l->name);
    daw_screen_edit(s, label);
    daw_arr_take_delete(s->h, t, (size_t)s->lane_take);
    daw_screen_done(s);
    s->lane_take = s->lane_take > 0 ? s->lane_take - 1 : t->n_takes ? 0 : -1;
    if (!t->n_takes) {
      t->takes_shown = 0;
    }
    return;
  }
  DAW_CLIP *c = daw_screen_take_clip(s);
  if (c) {
    daw_screen_edit(s, "Delete take clip");
    daw_arr_delete(s->h, l, c);
    daw_screen_done(s);
  }
}

/* ctrl+alt+U (Ableton's): the selected track's take lanes shown or not */
void daw_screen_takes_toggle(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t || !t->n_takes) {
    snprintf(s->msg, sizeof s->msg,
             "No take lanes: a loop recorded, or a take over clips, makes "
             "them.");
    return;
  }
  t->takes_shown = !t->takes_shown; /* the view's: saved, not undone */
  if (!t->takes_shown) {
    s->lane_take = -1;
  }
  s->reveal = 1;
}

/* ctrl+T an audio track, ctrl+shift+T a MIDI one (Ableton's) */
/* ctrl+shift+R: the tracks selected armed (the others disarmed), or
 * disarmed when the selected one is armed */
void daw_screen_arm_selected(SCREEN *s) {
  int first, last;
  daw_screen_arr_range(s, &first, &last);
  if (first < 0 || s->track < 0) {
    return;
  }
  if (first == last || s->p->tracks[s->track]->arm) {
    daw_screen_arm(s, s->track, 0);
    return;
  }
  for (size_t k = 0; k < s->p->n_tracks; k++) {
    s->p->tracks[k]->arm = 0;
  }
  for (int i = first; i <= last; i++) {
    if (daw_screen_track_selected(s, i) &&
        (s->p->tracks[i]->kind == DAW_TRACK_MIDI ||
         s->p->tracks[i]->kind == DAW_TRACK_AUDIO)) {
      daw_screen_arm(s, i, 1);
    }
  }
}

void daw_screen_new_return(SCREEN *s) {
  daw_screen_edit(s, "Insert return track");
  const int at = daw_arr_return_new(s->h, s->p);
  if (at < 0) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "%d return tracks at most.", DAW_SENDS);
    return;
  }
  daw_screen_done(s);
  daw_screen_reinstall(s);
  daw_screen_tracks_one(s);
  daw_screen_select_track(s, at);
  s->reveal = 1;
  snprintf(s->msg, sizeof s->msg,
           "%c %s: a adds an effect; the tracks' sends %c feed it (Tab: the "
           "Mixer).",
           'A' + daw_return_order(s->p, at), s->p->tracks[at]->name,
           'A' + daw_return_order(s->p, at));
}

void daw_screen_new_track(SCREEN *s, DAW_TRACK_KIND kind) {
  daw_screen_edit(s, kind == DAW_TRACK_AUDIO ? "Insert audio track"
                                             : "Insert MIDI track");
  int at = daw_arr_track_new(
      s->h, s->p, s->p->n_tracks ? daw_arr_shown(s->p, s->track) : -1, kind);
  if (at < 0) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Out of memory.");
    return;
  }
  if (kind == DAW_TRACK_AUDIO) {
    daw_screen_input_default(s, s->p->tracks[at]);
  }
  daw_screen_done(s);
  daw_screen_reinstall(s);
  daw_screen_tracks_one(s);
  daw_screen_select_track(s, at);
  s->reveal = 1;
  snprintf(s->msg, sizeof s->msg, "%s: %s", s->p->tracks[at]->name,
           kind == DAW_TRACK_AUDIO
               ? "ctrl+B, Enter on an audio file puts it here as a clip."
               : "ctrl+B loads an instrument onto it, a adds one.");
}

/* the tracks selected, moved: selected where they land */
/* the run first..last moved to at (at == first: nothing, unless gathered
 * says picked tracks were brought together for it); still selected there */
static void tracks_moved(SCREEN *s, int at, int first, int last, int gathered) {
  if (at < 0) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Those tracks can't go there.");
    return;
  }
  if (at == first && !gathered) {
    daw_edit_cancel(s->h);
    return;
  }
  daw_screen_done(s);
  daw_screen_reinstall(s);
  daw_screen_tracks_one(s);
  daw_screen_select_track(s, at + (last - first));
  s->anchor = last > first ? at : -1;
  s->reveal = 1;
}

/* the selected tracks' indices, ascending, malloc'd; NULL none */
static int *selected(const SCREEN *s, size_t *n) {
  int *which = malloc(s->p->n_tracks * sizeof(*which));
  *n = 0;
  for (int i = 0; which && i < (int)s->p->n_tracks; i++) {
    if (daw_screen_track_selected(s, i)) {
      which[(*n)++] = i;
    }
  }
  return which;
}

int daw_screen_tracks_level(const SCREEN *s) {
  size_t n;
  int *which = selected(s, &n);
  const int ok = which && daw_arr_tracks_siblings(s->p, which, n);
  free(which);
  return ok;
}

/* inside an edit: tracks picked one by one side by side, the first's
 * place, selected as a run; 0 they can't be */
static int gather(SCREEN *s) {
  if (!s->picks) {
    return 1;
  }
  size_t n;
  int *which = selected(s, &n);
  int first = -1, last = -1;
  const int ok =
      which && daw_arr_tracks_gather(s->h, s->p, which, n, &first, &last);
  free(which);
  if (ok) {
    daw_screen_tracks_one(s);
    s->anchor = first;
    s->track = last;
  }
  return ok;
}

void daw_screen_tracks_step(SCREEN *s, int dir) {
  daw_screen_edit(s, "Move tracks");
  if (!gather(s)) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Those tracks aren't on one level.");
    return;
  }
  int first, last;
  daw_screen_arr_range(s, &first, &last);
  tracks_moved(s, daw_arr_tracks_step(s->h, s->p, first, last, dir), first,
               last, 0);
}

void daw_screen_tracks_to(SCREEN *s, int to, int parent) {
  /* where a drag ended, as tracks: the gathering moves the indices */
  const int n = (int)s->p->n_tracks;
  DAW_TRACK *before = to >= 0 && to < n ? s->p->tracks[to] : NULL;
  DAW_TRACK *in = parent >= 0 && parent < n ? s->p->tracks[parent] : NULL;
  DAW_TRACK **was = s->picks ? malloc((size_t)n * sizeof *was) : NULL;
  if (was) {
    memcpy(was, s->p->tracks, (size_t)n * sizeof *was);
  }
  daw_screen_edit(s, "Move tracks");
  if ((s->picks && !was) || !gather(s)) {
    free(was);
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Those tracks aren't on one level.");
    return;
  }
  const int gathered =
      was && memcmp(was, s->p->tracks, (size_t)n * sizeof *was) != 0;
  free(was);
  for (int i = 0; i < n; i++) {
    to = before && s->p->tracks[i] == before ? i : to;
    parent = in && s->p->tracks[i] == in ? i : parent;
  }
  int first, last;
  daw_screen_arr_range(s, &first, &last);
  tracks_moved(s, daw_arr_tracks_move(s->h, s->p, first, last, to, parent),
               first, last, gathered);
}

void daw_screen_group(SCREEN *s) {
  if (!daw_screen_tracks_level(s)) {
    snprintf(s->msg, sizeof s->msg,
             "Those tracks aren't on one level: they need the same group "
             "around them.");
    return;
  }
  size_t n;
  int *which = selected(s, &n);
  if (!which) {
    return;
  }
  daw_screen_edit(s, "Group tracks");
  const int g = daw_arr_tracks_group(s->h, s->p, which, n);
  free(which);
  if (g < 0) {
    daw_edit_cancel(s->h);
    snprintf(s->msg, sizeof s->msg, "Those tracks can't be grouped.");
    return;
  }
  daw_screen_done(s);
  daw_screen_reinstall(s);
  daw_screen_tracks_one(s);
  daw_screen_select_track(s, g);
  s->reveal = 1;
}

void daw_screen_delete_tracks(SCREEN *s) {
  int first, last;
  daw_screen_arr_range(s, &first, &last);
  if (!s->p->n_tracks) {
    return;
  }
  daw_screen_edit(s, last > first ? "Delete tracks" : "Delete track");
  int gone = 0;
  if (s->picks) {
    for (int i = last; i >= first; i--) { /* from the end: indices hold */
      if ((size_t)i < s->p->n_tracks && s->p->tracks[i]->picked) {
        gone += daw_arr_track_delete(s->h, s->p, i, i);
      }
    }
  } else {
    gone = daw_arr_track_delete(s->h, s->p, first, last);
  }
  daw_screen_done(s);
  if (!gone) {
    return;
  }
  daw_screen_tracks_one(s);
  int sel = first < (int)s->p->n_tracks ? first : (int)s->p->n_tracks - 1;
  daw_screen_reinstall(s);
  if (sel >= 0) {
    daw_screen_select_track(s, daw_arr_shown(s->p, sel));
  } else { /* none left */
    s->track = 0;
    s->sel_id = 0;
    daw_screen_route(s);
  }
  snprintf(s->msg, sizeof s->msg, "%d track%s deleted (ctrl+Z brings %s back).",
           gone, gone > 1 ? "s" : "", gone > 1 ? "them" : "it");
}

void daw_screen_do_fold(SCREEN *s, int i) {
  DAW_TRACK *t = s->p->tracks[i];
  if (t->kind == DAW_TRACK_GROUP) {
    t->folded = !t->folded; /* the view's: no undo step */
  }
}

/* ctrl+L: the loop over the clip at the cursor (else its bar), or off */
void daw_screen_loop_toggle(SCREEN *s, int again) {
  if (s->p->looping && !again) {
    daw_screen_loop_set(s, 0, s->p->loop[0], s->p->loop[1]);
    return;
  }
  DAW_CLIP *c = daw_screen_clip(s);
  if (c) {
    daw_screen_loop_set(s, 1, c->start, daw_clip_end(c));
  } else {
    DAW_ARR_GRID bar = {daw_arr_bar_ticks(s->p, s->cursor), 1};
    const int64_t a = daw_arr_snap(s->p, bar, s->cursor, -1);
    daw_screen_loop_set(s, 1, a, a + bar.ticks);
  }
}

void daw_screen_begin_rename(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t) {
    return;
  }
  snprintf(s->text_in, sizeof s->text_in, "%s", t->name);
  s->typing = 1;
  s->typing_for = TYPE_RENAME;
}

void daw_screen_begin_clip_rename(SCREEN *s) {
  const DAW_CLIP *c = daw_screen_clip(s);
  if (!c || daw_screen_frozen(s, daw_screen_track(s))) {
    return;
  }
  snprintf(s->text_in, sizeof s->text_in, "%s",
           c->name[0] ? c->name : daw_screen_track(s)->name);
  s->typing = 1;
  s->typing_for = TYPE_CLIP_NAME;
}

/* empty, or the track's: its track's name again */
void daw_screen_rename_clip(SCREEN *s, const char *name) {
  DAW_CLIP *c = daw_screen_clip(s);
  if (!c) {
    return;
  }
  const char *to = strcmp(name, daw_screen_track(s)->name) ? name : "";
  if (strncmp(to, c->name, sizeof c->name - 1)) {
    daw_screen_edit(s, "Rename clip");
    daw_edit_touch(s->h, c->name, sizeof c->name);
    snprintf(c->name, sizeof c->name, "%s", to);
    daw_screen_done(s);
  }
}

void daw_screen_begin_track_preset(SCREEN *s) {
  DAW_TRACK *t = daw_screen_track(s);
  if (!t) {
    return;
  }
  snprintf(s->text_in, sizeof s->text_in, "%s", t->name);
  s->typing = 1;
  s->typing_for = TYPE_TRACK_PRESET;
}

/* the selected tracks (a group's with it) as a preset, in Presets/tracks */
void daw_screen_save_track_preset(SCREEN *s, const char *name) {
  int first, last;
  daw_screen_arr_range(s, &first, &last);
  size_t *which = malloc(((size_t)(last - first) + 1) * sizeof(*which));
  char dir[2048], path[4096], err[512];
  if (!which) {
    return;
  }
  size_t n = 0;
  for (int i = first; i <= last; i++) {
    if (daw_screen_track_selected(s, i)) {
      which[n++] = (size_t)i;
    }
  }
  /* a plugin's state as it is now */
  daw_plugins_keep(s->p, daw_engine_plan(s->e), 1);
  if (!daw_preset_dir(dir, sizeof dir)) {
    snprintf(s->msg, sizeof s->msg, "No home to save presets in.");
  } else if (!daw_track_preset_save(s->p, which, n, dir, name, path,
                                    sizeof path, err, sizeof err)) {
    daw_screen_fail(s, "%s", err);
  } else {
    daw_browser_add_place(&s->br, "Presets", dir);
    snprintf(s->msg, sizeof s->msg, "Saved as Presets/%.512s",
             path + strlen(dir) + 1);
  }
  free(which);
}

/* --- the menus' actions -----------------------------------------------------
 */

void daw_screen_arranger_act(SCREEN *s, int act) {
  DAW_TRACK *t = daw_screen_track(s);
  switch (act) {
  case DAW_SCREEN_ARR_OPEN:
    if (daw_screen_clip(s)) {
      daw_screen_roll_open(s, daw_screen_clip(s));
    }
    return;
  case DAW_SCREEN_ARR_CUT:
  case DAW_SCREEN_ARR_COPY:
    daw_screen_copy_clip(s, act == DAW_SCREEN_ARR_CUT);
    return;
  case DAW_SCREEN_ARR_PASTE:
    daw_screen_paste(s);
    return;
  case DAW_SCREEN_ARR_DUPLICATE:
    daw_screen_duplicate(s);
    return;
  case DAW_SCREEN_ARR_SPLIT:
    daw_screen_do_split(s);
    return;
  case DAW_SCREEN_ARR_DELETE:
    daw_screen_delete_clip(s);
    return;
  case DAW_SCREEN_ARR_LOOP:
    daw_screen_loop_toggle(s, 1);
    return;
  case DAW_SCREEN_ARR_CLIP_RENAME:
    daw_screen_begin_clip_rename(s);
    return;
  case DAW_SCREEN_ARR_CLIP_MIDI:
    daw_screen_midi_export_clip(s);
    return;
  case DAW_SCREEN_ARR_CLIP_CROP:
    daw_screen_clip_crop(s, daw_screen_clip(s));
    return;
  case DAW_SCREEN_ARR_CLIP_MUTE:
    daw_screen_mute_clip(s);
    return;
  case DAW_SCREEN_ARR_NEW_CLIP:
    daw_screen_new_clip(s);
    return;
  case DAW_SCREEN_ARR_MIDI_TRACK:
  case DAW_SCREEN_ARR_AUDIO_TRACK:
    daw_screen_new_track(s, act == DAW_SCREEN_ARR_MIDI_TRACK ? DAW_TRACK_MIDI
                                                             : DAW_TRACK_AUDIO);
    return;
  case DAW_SCREEN_ARR_RETURN:
    daw_screen_new_return(s);
    return;
  case DAW_SCREEN_ARR_GROUP:
    daw_screen_group(s);
    return;
  case DAW_SCREEN_ARR_DELETE_TRACKS:
    daw_screen_delete_tracks(s);
    return;
  case DAW_SCREEN_ARR_RENAME:
    daw_screen_begin_rename(s);
    return;
  case DAW_SCREEN_ARR_SAVE_PRESET:
    daw_screen_begin_track_preset(s);
    return;
  case DAW_SCREEN_ARR_ARM:
    if (t) {
      daw_screen_arm(s, s->track, 0);
    }
    return;
  case DAW_SCREEN_ARR_MUTE:
  case DAW_SCREEN_ARR_SOLO:
    if (t) {
      daw_screen_mute(s, &t->chain.mixer, act == DAW_SCREEN_ARR_SOLO);
    }
    return;
  case DAW_SCREEN_ARR_FOLD:
    if (t) {
      daw_screen_do_fold(s, s->track);
    }
    return;
  case DAW_SCREEN_ARR_TAKES:
    daw_screen_takes_toggle(s);
    return;
  case DAW_SCREEN_ARR_INPUT:
    daw_screen_open_inputs(s, s->track);
    return;
  case DAW_SCREEN_ARR_REDUCED:
    daw_screen_reduced_toggle(s);
    return;
  case DAW_SCREEN_ARR_FREEZE:
    daw_screen_freeze_toggle(s, s->track);
    return;
  case DAW_SCREEN_ARR_FLATTEN:
    daw_screen_flatten(s, s->track);
    return;
  case DAW_SCREEN_ARR_BOUNCE:
    daw_screen_bounce(s, s->track);
    return;
  case DAW_SCREEN_ARR_DEVICES:
    s->detail = DETAIL_DEVICES;
    s->pane = PANE_DEVICES;
    return;
  case DAW_SCREEN_ARR_RANGE_LOOP:
  case DAW_SCREEN_ARR_RANGE_COPY:
  case DAW_SCREEN_ARR_RANGE_CUT:
  case DAW_SCREEN_ARR_RANGE_DELETE:
  case DAW_SCREEN_ARR_RANGE_PASTE:
  case DAW_SCREEN_ARR_RANGE_CLIP:
  case DAW_SCREEN_ARR_TIME_DELETE:
  case DAW_SCREEN_ARR_TIME_INSERT:
  case DAW_SCREEN_ARR_TIME_CUT:
  case DAW_SCREEN_ARR_TIME_PASTE:
  case DAW_SCREEN_ARR_TIME_DUPLICATE:
    daw_screen_range_act(s, act);
    return;
  case DAW_SCREEN_ARR_LANES:
    daw_screen_auto_lanes_open(s);
    return;
  case DAW_SCREEN_ARR_BROWSE:
    s->fill.on = 0;
    s->br_on = s->br_focus = 1;
    snprintf(s->msg, sizeof s->msg,
             "Enter on an audio file puts it on the track at the cursor.");
    return;
  default:
    if (act >= DAW_SCREEN_ARR_SHAPE &&
        act < DAW_SCREEN_ARR_SHAPE + DAW_UI_SHAPES) {
      daw_screen_auto_shape(s, act - DAW_SCREEN_ARR_SHAPE);
      return;
    }
    if (act >= DAW_SCREEN_ARR_CURVE && act < DAW_SCREEN_ARR_CURVE + 16) {
      daw_screen_auto_curve_act(s, act - DAW_SCREEN_ARR_CURVE);
      return;
    }
    if (act >= DAW_SCREEN_ARR_LANE && act < DAW_SCREEN_ARR_LANE_END) {
      daw_screen_auto_pick(s, act - DAW_SCREEN_ARR_LANE);
      return;
    }
    if (act >= DAW_SCREEN_ARR_COLOR &&
        act <= DAW_SCREEN_ARR_COLOR + DAW_SCREEN_N_COLORS) {
      daw_screen_color_tracks(s, act - DAW_SCREEN_ARR_COLOR - 1);
    }
    if (act >= DAW_SCREEN_ARR_CLIP_COLOR &&
        act <= DAW_SCREEN_ARR_CLIP_COLOR + DAW_SCREEN_N_COLORS) {
      daw_screen_color_clip(s, act - DAW_SCREEN_ARR_CLIP_COLOR - 1);
    }
    if (act >= DAW_SCREEN_ARR_INTO) {
      const int i = act - DAW_SCREEN_ARR_INTO - 1;
      daw_screen_return_into(s, daw_screen_track(s),
                             i >= 0 && i < (int)s->p->n_tracks ? s->p->tracks[i]
                                                               : NULL);
    }
    return;
  }
}

void daw_screen_return_into(SCREEN *s, DAW_TRACK *t, const DAW_TRACK *g) {
  const uint32_t id = g && g->kind == DAW_TRACK_GROUP ? g->id : 0;
  if (!t || t->kind != DAW_TRACK_RETURN || t->into == id) {
    return;
  }
  char err[256] = "";
  const uint32_t was = t->into;
  daw_screen_edit(s, "Return's output");
  daw_edit_touch(s->h, &t->into, sizeof t->into);
  t->into = id;
  if (daw_engine_install(s->e, s->p, err, sizeof err)) {
    daw_screen_done(s);
    if (id) {
      snprintf(s->msg, sizeof s->msg,
               "Into %.200s: only its tracks' sends reach it.", g->name);
    } else {
      snprintf(s->msg, sizeof s->msg, "Into the master.");
    }
    return;
  }
  t->into = was;
  daw_screen_done(s); /* nothing changed: nothing to undo */
  daw_screen_reinstall(s);
  daw_screen_fail(s, "%s", err);
}

void daw_screen_color_clip(SCREEN *s, int k) {
  DAW_CLIP *c = daw_screen_clip(s);
  if (!c || k >= DAW_SCREEN_N_COLORS ||
      daw_screen_frozen(s, daw_screen_track(s))) {
    return;
  }
  daw_screen_edit(s, k < 0 ? "No clip colour" : "Clip colour");
  daw_edit_touch(s->h, &c->color, sizeof c->color);
  c->color = k < 0 ? 0 : DAW_SCREEN_COLORS[k].rgb | DAW_COLOR_SET;
  daw_screen_done(s);
}

void daw_screen_color_tracks(SCREEN *s, int k) {
  int first, last;
  daw_screen_arr_range(s, &first, &last);
  if (first < 0 || (size_t)last >= s->p->n_tracks || k >= DAW_SCREEN_N_COLORS) {
    return;
  }
  const uint32_t to = k < 0 ? 0 : DAW_SCREEN_COLORS[k].rgb | DAW_COLOR_SET;
  daw_screen_edit(s, k < 0 ? "No colour" : "Colour");
  for (int i = first; i <= last; i++) {
    DAW_TRACK *t = s->p->tracks[i];
    if (daw_screen_track_selected(s, i)) {
      daw_edit_touch(s->h, &t->color, sizeof t->color);
      t->color = to;
    }
  }
  daw_screen_done(s);
}
