#define _POSIX_C_SOURCE 200809L
#include "screen_internal.h"

/* --- edits -------------------------------------------------------------- */

/* the cursor at tick, the view following it */
int daw_screen_fits(const DAW_TRACK *track, const DAW_CLIP *clip) {
  return clip->sample ? track->kind == DAW_TRACK_AUDIO
                      : track->kind == DAW_TRACK_MIDI;
}

void daw_screen_cursor_to(SCREEN *screen, int64_t tick) {
  screen->cursor = tick < 0 ? 0 : tick;
  daw_arr_reveal(&screen->view, screen->cursor, screen->tl_w, 4);
}

/* after an edit of the clips: the song again, the cursor kept */
void daw_screen_clips_changed(SCREEN *screen) {
  daw_screen_reinstall(screen);
  if (screen->p->looping) {
    daw_engine_loop(screen->e, 1, screen->p->loop[0], screen->p->loop[1]);
  }
}

/* `clip` of `track` to start on track to (the cursor kept on it) */
void daw_screen_move_clip(SCREEN *screen, DAW_TRACK *track, DAW_CLIP *clip,
                          DAW_TRACK *to, int64_t start) {
  if (!track || !clip) {
    snprintf(screen->msg, sizeof screen->msg, "No clip at the cursor.");
    return;
  }

  if (!daw_screen_fits(to, clip) || daw_screen_frozen(screen, track) ||
      daw_screen_frozen(screen, to)) {
    return;
  }

  const int64_t off = screen->cursor - clip->start;
  start = start < 0 ? 0 : start;
  daw_screen_edit(screen, "Move clip");
  DAW_CLIP *now = daw_arr_move(screen->h, screen->p, track, clip, to, start);

  if (!now) {
    daw_edit_cancel(screen->h); /* half done: back */
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  daw_screen_done(screen);
  const int at = daw_track_index(screen->p, to);

  if (at != screen->track) {
    daw_screen_select_track(screen, at);
  }

  daw_screen_cursor_to(screen, now->start + off);
  screen->reveal = 1;
  daw_screen_clips_changed(screen);
}

/* the nearest track shown above / below the selected one that `clip`
 * can go onto (its kind), -1 */
int daw_screen_like_lane(SCREEN *screen, const DAW_CLIP *clip, int dir) {
  int i = screen->track;
  for (;;) {
    int j = daw_arr_step_track(screen->p, i, dir);
    if (j == i) {
      return -1;
    }

    if (daw_screen_fits(screen->p->tracks[j], clip)) {
      return j;
    }

    i = j;
  }
}

void daw_screen_do_split(SCREEN *screen) {
  DAW_CLIP *clip = daw_screen_clip(screen);
  if (!clip || screen->cursor <= clip->start) {
    snprintf(screen->msg, sizeof screen->msg, "%s",
             clip ? "The cursor is at the clip's start."
                  : "No clip at the cursor.");
    return;
  }

  if (daw_screen_frozen(screen, daw_screen_track(screen))) {
    return;
  }

  daw_screen_edit(screen, "Split clip");
  DAW_CLIP *tail = daw_arr_split(screen->h, screen->p, daw_screen_track(screen),
                                 clip, screen->cursor);

  if (!tail) {
    daw_edit_cancel(screen->h);
    return;
  }

  daw_screen_done(screen);
  daw_screen_clips_changed(screen);
}

void daw_screen_duplicate(SCREEN *screen) {
  DAW_CLIP *clip = daw_screen_clip(screen);
  if (!clip) {
    snprintf(screen->msg, sizeof screen->msg, "No clip at the cursor.");
    return;
  }

  if (daw_screen_frozen(screen, daw_screen_track(screen))) {
    return;
  }

  const int64_t off = screen->cursor - clip->start;
  daw_screen_edit(screen, "Duplicate clip");
  DAW_CLIP *other_clip =
      daw_arr_duplicate(screen->h, screen->p, daw_screen_track(screen), clip);

  if (!other_clip) {
    daw_edit_cancel(screen->h);
    return;
  }

  daw_screen_done(screen);
  daw_screen_cursor_to(screen, other_clip->start + off); /* the copy selected */
  daw_screen_clips_changed(screen);
}

/* ctrl+shift+M: an empty clip a bar long from the grid line at the
 * cursor */
void daw_screen_new_clip(SCREEN *screen) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track || track->kind != DAW_TRACK_MIDI) {
    snprintf(screen->msg, sizeof screen->msg,
             "Select a MIDI track (ctrl+alt+M makes one).");
    return;
  }

  if (daw_screen_frozen(screen, track)) {
    return;
  }

  const int64_t at =
      daw_arr_snap(screen->p, daw_screen_grid(screen), screen->cursor, -1);
  daw_screen_edit(screen, "Insert MIDI clip");
  DAW_CLIP *clip = daw_arr_new_clip(screen->h, screen->p, track, at,
                                    daw_arr_bar_ticks(screen->p, at));

  if (!clip) {
    daw_edit_cancel(screen->h);
    return;
  }

  daw_screen_done(screen);
  daw_screen_cursor_to(screen, at);
  daw_screen_clips_changed(screen);
}

/* ctrl+C, ctrl+X: the clip at the cursor onto the clipboard (cut: out) */
void daw_screen_copy_clip(SCREEN *screen, int cut) {
  DAW_CLIP *clip = daw_screen_clip(screen);
  DAW_CLIP *other_clip = clip ? daw_arr_clip_copy(clip) : NULL;

  if (!other_clip) {
    snprintf(screen->msg, sizeof screen->msg, "%s",
             clip ? "Out of memory." : "No clip at the cursor.");
    return;
  }

  daw_screen_range_board_free(screen);
  daw_clip_free(screen->board);
  screen->board = other_clip;

  if (cut && !daw_screen_frozen(screen, daw_screen_track(screen))) {
    daw_screen_edit(screen, "Cut clip");
    daw_arr_delete(screen->h, daw_screen_track(screen), clip);
    daw_screen_done(screen);
    daw_screen_clips_changed(screen);
  }
}

/* ctrl+V: the clipboard's clip at the grid line at the cursor, the
 * cursor after it (pasting again lays them end to end) */
void daw_screen_paste(SCREEN *screen) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!screen->board || !track || !daw_screen_fits(track, screen->board)) {
    snprintf(screen->msg, sizeof screen->msg, "%s",
             !screen->board          ? "Nothing copied (ctrl+C)."
             : screen->board->sample ? "Select an audio track."
                                     : "Select a MIDI track.");
    return;
  }

  if (daw_screen_frozen(screen, track)) {
    return;
  }

  const int64_t at =
      daw_arr_snap(screen->p, daw_screen_grid(screen), screen->cursor, -1);
  daw_screen_edit(screen, "Paste clip");
  DAW_CLIP *clip =
      daw_arr_paste(screen->h, screen->p, track, screen->board, at);

  if (!clip) {
    daw_edit_cancel(screen->h);
    return;
  }

  daw_screen_done(screen);
  daw_screen_cursor_to(screen, daw_clip_end(clip));
  daw_screen_clips_changed(screen);
}

void daw_screen_delete_clip(SCREEN *screen) {
  DAW_CLIP *clip = daw_screen_clip(screen);
  if (!clip || daw_screen_frozen(screen, daw_screen_track(screen))) {
    return;
  }

  daw_screen_edit(screen, "Delete clip");
  daw_arr_delete(screen->h, daw_screen_track(screen), clip);
  daw_screen_done(screen);
  daw_screen_clips_changed(screen);
}

void daw_screen_mute_clip(SCREEN *screen) {
  DAW_CLIP *clip = daw_screen_clip(screen);
  if (!clip || daw_screen_frozen(screen, daw_screen_track(screen))) {
    return;
  }

  daw_screen_edit(screen, clip->muted ? "Unmute clip" : "Mute clip");
  daw_edit_touch(screen->h, &clip->muted, sizeof clip->muted);
  clip->muted = !clip->muted;
  daw_screen_done(screen);
  daw_screen_clips_changed(screen);
}

/* --- take lanes (d4d) --------------------------------------------------- */

/* [a, b) of track's take lane `take` comped into it */
void daw_screen_comp(SCREEN *screen, int track, int take, int64_t a,
                     int64_t b) {
  DAW_TRACK *other_track = track >= 0 && track < (int)screen->p->n_tracks
                               ? screen->p->tracks[track]
                               : NULL;
  if (!other_track || take < 0 || (size_t)take >= other_track->n_takes ||
      b <= a || daw_screen_frozen(screen, other_track)) {
    return;
  }

  daw_screen_edit(screen, "Comp");
  if (!daw_arr_comp(screen->h, screen->p, other_track, other_track->takes[take],
                    a, b)) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
  }

  daw_screen_done(screen);
  daw_screen_clips_changed(screen);
}

/* Enter on a take lane: its clip at the cursor into the track; ctrl:
 * the grid step there, the cursor on (a comp swiped by key) */
void daw_screen_comp_key(SCREEN *screen, int step) {
  if (step) {
    const int64_t a =
        daw_arr_snap(screen->p, daw_screen_grid(screen), screen->cursor, -1);
    const int64_t b = daw_arr_step(screen->p, daw_screen_grid(screen), a, 1);

    daw_screen_comp(screen, screen->track, screen->lane_take, a, b);
    daw_screen_cursor_to(screen, b);
    return;
  }

  const DAW_CLIP *clip = daw_screen_take_clip(screen);
  if (!clip) {
    snprintf(screen->msg, sizeof screen->msg,
             "No take at the cursor (ctrl+Enter comps the grid step).");
    return;
  }

  daw_screen_comp(screen, screen->track, screen->lane_take, clip->start,
                  daw_clip_end(clip));
}

/* Del on a take lane: its clip at the cursor; ctrl: the lane */
void daw_screen_delete_take(SCREEN *screen, int lane) {
  DAW_TRACK *track = daw_screen_track(screen);
  DAW_TRACK *other_track = daw_screen_sel_take(screen);

  if (!track || !other_track || daw_screen_frozen(screen, track)) {
    return;
  }

  if (lane) {
    char label[64];
    snprintf(label, sizeof label, "Delete %.40s", other_track->name);
    daw_screen_edit(screen, label);
    daw_arr_take_delete(screen->h, track, (size_t)screen->lane_take);
    daw_screen_done(screen);
    screen->lane_take = screen->lane_take > 0 ? screen->lane_take - 1
                        : track->n_takes      ? 0
                                              : -1;

    if (!track->n_takes) {
      track->takes_shown = 0;
    }

    return;
  }

  DAW_CLIP *clip = daw_screen_take_clip(screen);
  if (clip) {
    daw_screen_edit(screen, "Delete take clip");
    daw_arr_delete(screen->h, other_track, clip);
    daw_screen_done(screen);
  }
}

/* ctrl+alt+U (Ableton's): the selected track's take lanes shown or not */
void daw_screen_takes_toggle(SCREEN *screen) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track || !track->n_takes) {
    snprintf(screen->msg, sizeof screen->msg,
             "No take lanes: a loop recorded, or a take over clips, makes "
             "them.");
    return;
  }

  track->takes_shown = !track->takes_shown; /* the view's: saved, not undone */
  if (!track->takes_shown) {
    screen->lane_take = -1;
  }

  screen->reveal = 1;
}

/* ctrl+T an audio track, ctrl+shift+T a MIDI one (Ableton's) */
/* ctrl+shift+R: the tracks selected armed (the others disarmed), or
 * disarmed when the selected one is armed */
void daw_screen_arm_selected(SCREEN *screen) {
  int first;
  int last;
  daw_screen_arr_range(screen, &first, &last);

  if (first < 0 || screen->track < 0) {
    return;
  }

  if (first == last || screen->p->tracks[screen->track]->arm) {
    daw_screen_arm(screen, screen->track, 0);
    return;
  }

  for (size_t k = 0; k < screen->p->n_tracks; k++) {
    screen->p->tracks[k]->arm = 0;
  }

  for (int i = first; i <= last; i++) {
    if (daw_screen_track_selected(screen, i) &&
        (screen->p->tracks[i]->kind == DAW_TRACK_MIDI ||
         screen->p->tracks[i]->kind == DAW_TRACK_AUDIO)) {
      daw_screen_arm(screen, i, 1);
    }
  }
}

void daw_screen_new_return(SCREEN *screen) {
  daw_screen_edit(screen, "Insert return track");
  const int at = daw_arr_return_new(screen->h, screen->p);

  if (at < 0) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "%d return tracks at most.",
             DAW_SENDS);
    return;
  }

  daw_screen_done(screen);
  daw_screen_reinstall(screen);
  daw_screen_tracks_one(screen);
  daw_screen_select_track(screen, at);
  screen->reveal = 1;
  snprintf(screen->msg, sizeof screen->msg,
           "%c %s: a adds an effect; the tracks' sends %c feed it (Tab: the "
           "Mixer).",
           'A' + daw_return_order(screen->p, at), screen->p->tracks[at]->name,
           'A' + daw_return_order(screen->p, at));
}

void daw_screen_new_track(SCREEN *screen, DAW_TRACK_KIND kind) {
  daw_screen_edit(screen, kind == DAW_TRACK_AUDIO ? "Insert audio track"
                                                  : "Insert MIDI track");
  int at = daw_arr_track_new(
      screen->h, screen->p,
      screen->p->n_tracks ? daw_arr_shown(screen->p, screen->track) : -1, kind);

  if (at < 0) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "Out of memory.");
    return;
  }

  if (kind == DAW_TRACK_AUDIO) {
    daw_screen_input_default(screen, screen->p->tracks[at]);
  }

  daw_screen_done(screen);
  daw_screen_reinstall(screen);
  daw_screen_tracks_one(screen);
  daw_screen_select_track(screen, at);
  screen->reveal = 1;
  snprintf(screen->msg, sizeof screen->msg, "%s: %s",
           screen->p->tracks[at]->name,
           kind == DAW_TRACK_AUDIO
               ? "ctrl+B, Enter on an audio file puts it here as a clip."
               : "ctrl+B loads an instrument onto it, a adds one.");
}

/* the tracks selected, moved: selected where they land */
/* the run first..last moved to at (at == first: nothing, unless gathered
 * says picked tracks were brought together for it); still selected there */
static void tracks_moved(SCREEN *screen, int at, int first, int last,
                         int gathered) {
  if (at < 0) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "Those tracks can't go there.");
    return;
  }

  if (at == first && !gathered) {
    daw_edit_cancel(screen->h);
    return;
  }

  daw_screen_done(screen);
  daw_screen_reinstall(screen);
  daw_screen_tracks_one(screen);
  daw_screen_select_track(screen, at + (last - first));
  screen->anchor = last > first ? at : -1;
  screen->reveal = 1;
}

/* the selected tracks' indices, ascending, malloc'd; NULL none */
static int *selected(const SCREEN *screen, size_t *count) {
  int *which = malloc(screen->p->n_tracks * sizeof(*which));
  *count = 0;

  for (int i = 0; which && i < (int)screen->p->n_tracks; i++) {
    if (daw_screen_track_selected(screen, i)) {
      which[(*count)++] = i;
    }
  }

  return which;
}

int daw_screen_tracks_level(const SCREEN *screen) {
  size_t len;
  int *which = selected(screen, &len);
  const int ok = which && daw_arr_tracks_siblings(screen->p, which, len);

  free(which);
  return ok;
}

/* inside an edit: tracks picked one by one side by side, the first's
 * place, selected as a run; 0 they can't be */
static int gather(SCREEN *screen) {
  if (!screen->picks) {
    return 1;
  }

  size_t len;
  int *which = selected(screen, &len);
  int first = -1;
  int last = -1;
  const int ok = which && daw_arr_tracks_gather(screen->h, screen->p, which,
                                                len, &first, &last);

  free(which);
  if (ok) {
    daw_screen_tracks_one(screen);
    screen->anchor = first;
    screen->track = last;
  }

  return ok;
}

void daw_screen_tracks_step(SCREEN *screen, int dir) {
  daw_screen_edit(screen, "Move tracks");
  if (!gather(screen)) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg,
             "Those tracks aren't on one level.");
    return;
  }

  int first;
  int last;
  daw_screen_arr_range(screen, &first, &last);
  tracks_moved(screen,
               daw_arr_tracks_step(screen->h, screen->p, first, last, dir),
               first, last, 0);
}

void daw_screen_tracks_to(SCREEN *screen, int to, int parent) {
  /* where a drag ended, as tracks: the gathering moves the indices */
  const int n_tracks = (int)screen->p->n_tracks;
  DAW_TRACK *before = to >= 0 && to < n_tracks ? screen->p->tracks[to] : NULL;
  DAW_TRACK *in_track =
      parent >= 0 && parent < n_tracks ? screen->p->tracks[parent] : NULL;
  DAW_TRACK **was =
      screen->picks ? malloc((size_t)n_tracks * sizeof *was) : NULL;

  if (was) {
    memcpy(was, screen->p->tracks, (size_t)n_tracks * sizeof *was);
  }

  daw_screen_edit(screen, "Move tracks");
  if ((screen->picks && !was) || !gather(screen)) {
    free(was);
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg,
             "Those tracks aren't on one level.");

    return;
  }

  const int gathered = was && memcmp(was, screen->p->tracks,
                                     (size_t)n_tracks * sizeof *was) != 0;
  free(was);

  for (int i = 0; i < n_tracks; i++) {
    to = before && screen->p->tracks[i] == before ? i : to;
    parent = in_track && screen->p->tracks[i] == in_track ? i : parent;
  }

  int first;
  int last;
  daw_screen_arr_range(screen, &first, &last);
  tracks_moved(
      screen,
      daw_arr_tracks_move(screen->h, screen->p, first, last, to, parent), first,
      last, gathered);
}

void daw_screen_group(SCREEN *screen) {
  if (!daw_screen_tracks_level(screen)) {
    snprintf(screen->msg, sizeof screen->msg,
             "Those tracks aren't on one level: they need the same group "
             "around them.");
    return;
  }

  size_t len;
  int *which = selected(screen, &len);

  if (!which) {
    return;
  }

  daw_screen_edit(screen, "Group tracks");
  const int g = daw_arr_tracks_group(screen->h, screen->p, which, len);

  free(which);
  if (g < 0) {
    daw_edit_cancel(screen->h);
    snprintf(screen->msg, sizeof screen->msg, "Those tracks can't be grouped.");
    return;
  }

  daw_screen_done(screen);
  daw_screen_reinstall(screen);
  daw_screen_tracks_one(screen);
  daw_screen_select_track(screen, g);
  screen->reveal = 1;
}

void daw_screen_delete_tracks(SCREEN *screen) {
  int first;
  int last;
  daw_screen_arr_range(screen, &first, &last);

  if (!screen->p->n_tracks) {
    return;
  }

  daw_screen_edit(screen, last > first ? "Delete tracks" : "Delete track");
  int gone = 0;

  if (screen->picks) {
    for (int i = last; i >= first; i--) {
      /* from the end: indices hold */
      if ((size_t)i < screen->p->n_tracks && screen->p->tracks[i]->picked) {
        gone += daw_arr_track_delete(screen->h, screen->p, i, i);
      }
    }
  }

  else {
    gone = daw_arr_track_delete(screen->h, screen->p, first, last);
  }

  daw_screen_done(screen);
  if (!gone) {
    return;
  }

  daw_screen_tracks_one(screen);
  int sel =
      first < (int)screen->p->n_tracks ? first : (int)screen->p->n_tracks - 1;

  daw_screen_reinstall(screen);
  if (sel >= 0) {
    daw_screen_select_track(screen, daw_arr_shown(screen->p, sel));
  }

  else {
    /* none left */
    screen->track = 0;
    screen->sel_id = 0;
    daw_screen_route(screen);
  }

  snprintf(screen->msg, sizeof screen->msg,
           "%d track%s deleted (ctrl+Z brings %s back).", gone,
           gone > 1 ? "s" : "", gone > 1 ? "them" : "it");
}

void daw_screen_do_fold(SCREEN *screen, int i) {
  DAW_TRACK *track = screen->p->tracks[i];
  if (track->kind == DAW_TRACK_GROUP) {
    track->folded = !track->folded; /* the view's: no undo step */
  }
}

/* ctrl+L: the loop over the clip at the cursor (else its bar), or off */
void daw_screen_loop_toggle(SCREEN *screen, int again) {
  if (screen->p->looping && !again) {
    daw_screen_loop_set(screen, 0, screen->p->loop[0], screen->p->loop[1]);
    return;
  }

  DAW_CLIP *clip = daw_screen_clip(screen);
  if (clip) {
    daw_screen_loop_set(screen, 1, clip->start, daw_clip_end(clip));
  }

  else {
    DAW_ARR_GRID bar = {daw_arr_bar_ticks(screen->p, screen->cursor), 1};
    const int64_t a = daw_arr_snap(screen->p, bar, screen->cursor, -1);

    daw_screen_loop_set(screen, 1, a, a + bar.ticks);
  }
}

void daw_screen_begin_rename(SCREEN *screen) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track) {
    return;
  }

  snprintf(screen->text_in, sizeof screen->text_in, "%s", track->name);
  screen->typing = 1;
  screen->typing_for = TYPE_RENAME;
}

void daw_screen_begin_clip_rename(SCREEN *screen) {
  const DAW_CLIP *clip = daw_screen_clip(screen);
  if (!clip || daw_screen_frozen(screen, daw_screen_track(screen))) {
    return;
  }

  snprintf(screen->text_in, sizeof screen->text_in, "%s",
           clip->name[0] ? clip->name : daw_screen_track(screen)->name);
  screen->typing = 1;
  screen->typing_for = TYPE_CLIP_NAME;
}

/* empty, or the track's: its track's name again */
void daw_screen_rename_clip(SCREEN *screen, const char *name) {
  DAW_CLIP *clip = daw_screen_clip(screen);
  if (!clip) {
    return;
  }

  const char *to = strcmp(name, daw_screen_track(screen)->name) ? name : "";
  if (strncmp(to, clip->name, sizeof clip->name - 1)) {
    daw_screen_edit(screen, "Rename clip");
    daw_edit_touch(screen->h, clip->name, sizeof clip->name);
    snprintf(clip->name, sizeof clip->name, "%s", to);
    daw_screen_done(screen);
  }
}

void daw_screen_begin_track_preset(SCREEN *screen) {
  DAW_TRACK *track = daw_screen_track(screen);
  if (!track) {
    return;
  }

  snprintf(screen->text_in, sizeof screen->text_in, "%s", track->name);
  screen->typing = 1;
  screen->typing_for = TYPE_TRACK_PRESET;
}

/* the selected tracks (a group's with it) as a preset, in Presets/tracks */
void daw_screen_save_track_preset(SCREEN *screen, const char *name) {
  int first;
  int last;
  daw_screen_arr_range(screen, &first, &last);

  size_t *which = malloc(((size_t)(last - first) + 1) * sizeof(*which));
  char dir[2048];
  char path[4096];
  char err[512];

  if (!which) {
    return;
  }

  size_t count = 0;
  for (int i = first; i <= last; i++) {
    if (daw_screen_track_selected(screen, i)) {
      which[count++] = (size_t)i;
    }
  }

  /* a plugin's state as it is now */
  daw_plugins_keep(screen->p, daw_engine_plan(screen->e), 1);
  if (!daw_preset_dir(dir, sizeof dir)) {
    snprintf(screen->msg, sizeof screen->msg, "No home to save presets in.");
  }

  else if (!daw_track_preset_save(screen->p, which, count, dir, name, path,
                                  sizeof path, err, sizeof err)) {
    daw_screen_fail(screen, "%s", err);
  }

  else {
    daw_browser_add_place(&screen->br, "Presets", dir);
    snprintf(screen->msg, sizeof screen->msg, "Saved as Presets/%.512s",
             path + strlen(dir) + 1);
  }

  free(which);
}

/* --- the menus' actions -----------------------------------------------------
 */

void daw_screen_arranger_act(SCREEN *screen, int act) {
  DAW_TRACK *track = daw_screen_track(screen);
  switch (act) {
  case DAW_SCREEN_ARR_OPEN:
    if (daw_screen_clip(screen)) {
      daw_screen_roll_open(screen, daw_screen_clip(screen));
    }

    return;
  case DAW_SCREEN_ARR_CUT:
  case DAW_SCREEN_ARR_COPY:
    daw_screen_copy_clip(screen, act == DAW_SCREEN_ARR_CUT);
    return;
  case DAW_SCREEN_ARR_PASTE:
    daw_screen_paste(screen);
    return;
  case DAW_SCREEN_ARR_DUPLICATE:
    daw_screen_duplicate(screen);
    return;
  case DAW_SCREEN_ARR_SPLIT:
    daw_screen_do_split(screen);
    return;
  case DAW_SCREEN_ARR_DELETE:
    daw_screen_delete_clip(screen);
    return;
  case DAW_SCREEN_ARR_LOOP:
    daw_screen_loop_toggle(screen, 1);
    return;
  case DAW_SCREEN_ARR_CLIP_RENAME:
    daw_screen_begin_clip_rename(screen);
    return;
  case DAW_SCREEN_ARR_CLIP_MIDI:
    daw_screen_midi_export_clip(screen);
    return;
  case DAW_SCREEN_ARR_CLIP_CROP:
    daw_screen_clip_crop(screen, daw_screen_clip(screen));
    return;
  case DAW_SCREEN_ARR_CLIP_MUTE:
    daw_screen_mute_clip(screen);
    return;
  case DAW_SCREEN_ARR_NEW_CLIP:
    daw_screen_new_clip(screen);
    return;
  case DAW_SCREEN_ARR_MIDI_TRACK:
  case DAW_SCREEN_ARR_AUDIO_TRACK:
    daw_screen_new_track(screen, act == DAW_SCREEN_ARR_MIDI_TRACK
                                     ? DAW_TRACK_MIDI
                                     : DAW_TRACK_AUDIO);
    return;
  case DAW_SCREEN_ARR_RETURN:
    daw_screen_new_return(screen);
    return;
  case DAW_SCREEN_ARR_GROUP:
    daw_screen_group(screen);
    return;
  case DAW_SCREEN_ARR_DELETE_TRACKS:
    daw_screen_delete_tracks(screen);
    return;
  case DAW_SCREEN_ARR_RENAME:
    daw_screen_begin_rename(screen);
    return;
  case DAW_SCREEN_ARR_SAVE_PRESET:
    daw_screen_begin_track_preset(screen);
    return;
  case DAW_SCREEN_ARR_ARM:
    if (track) {
      daw_screen_arm(screen, screen->track, 0);
    }

    return;
  case DAW_SCREEN_ARR_MUTE:
  case DAW_SCREEN_ARR_SOLO:
    if (track) {
      daw_screen_mute(screen, &track->chain.mixer, act == DAW_SCREEN_ARR_SOLO);
    }

    return;
  case DAW_SCREEN_ARR_FOLD:
    if (track) {
      daw_screen_do_fold(screen, screen->track);
    }

    return;
  case DAW_SCREEN_ARR_TAKES:
    daw_screen_takes_toggle(screen);
    return;
  case DAW_SCREEN_ARR_INPUT:
    daw_screen_open_inputs(screen, screen->track);
    return;
  case DAW_SCREEN_ARR_REDUCED:
    daw_screen_reduced_toggle(screen);
    return;
  case DAW_SCREEN_ARR_FREEZE:
    daw_screen_freeze_toggle(screen, screen->track);
    return;
  case DAW_SCREEN_ARR_FLATTEN:
    daw_screen_flatten(screen, screen->track);
    return;
  case DAW_SCREEN_ARR_BOUNCE:
    daw_screen_bounce(screen, screen->track);
    return;
  case DAW_SCREEN_ARR_DEVICES:
    screen->detail = DETAIL_DEVICES;
    screen->pane = PANE_DEVICES;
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
    daw_screen_range_act(screen, act);
    return;
  case DAW_SCREEN_ARR_LANES:
    daw_screen_auto_lanes_open(screen);
    return;
  case DAW_SCREEN_ARR_BROWSE:
    screen->fill.on = 0;
    screen->br_on = screen->br_focus = 1;
    snprintf(screen->msg, sizeof screen->msg,
             "Enter on an audio file puts it on the track at the cursor.");
    return;
  default:
    if (act >= DAW_SCREEN_ARR_SHAPE &&
        act < DAW_SCREEN_ARR_SHAPE + DAW_UI_SHAPES) {
      daw_screen_auto_shape(screen, act - DAW_SCREEN_ARR_SHAPE);
      return;
    }

    if (act >= DAW_SCREEN_ARR_CURVE && act < DAW_SCREEN_ARR_CURVE + 16) {
      daw_screen_auto_curve_act(screen, act - DAW_SCREEN_ARR_CURVE);
      return;
    }

    if (act >= DAW_SCREEN_ARR_LANE && act < DAW_SCREEN_ARR_LANE_END) {
      daw_screen_auto_pick(screen, act - DAW_SCREEN_ARR_LANE);
      return;
    }

    if (act >= DAW_SCREEN_ARR_COLOR &&
        act <= DAW_SCREEN_ARR_COLOR + DAW_SCREEN_N_COLORS) {
      daw_screen_color_tracks(screen, act - DAW_SCREEN_ARR_COLOR - 1);
    }

    if (act >= DAW_SCREEN_ARR_CLIP_COLOR &&
        act <= DAW_SCREEN_ARR_CLIP_COLOR + DAW_SCREEN_N_COLORS) {
      daw_screen_color_clip(screen, act - DAW_SCREEN_ARR_CLIP_COLOR - 1);
    }

    if (act >= DAW_SCREEN_ARR_INTO) {
      const int i = act - DAW_SCREEN_ARR_INTO - 1;
      daw_screen_return_into(
          screen, daw_screen_track(screen),
          i >= 0 && i < (int)screen->p->n_tracks ? screen->p->tracks[i] : NULL);
    }

    return;
  }
}

void daw_screen_return_into(SCREEN *screen, DAW_TRACK *track,
                            const DAW_TRACK *group) {
  const uint32_t id = group && group->kind == DAW_TRACK_GROUP ? group->id : 0;
  if (!track || track->kind != DAW_TRACK_RETURN || track->into == id) {
    return;
  }

  char err[256] = "";
  const uint32_t was = track->into;

  daw_screen_edit(screen, "Return's output");
  daw_edit_touch(screen->h, &track->into, sizeof track->into);
  track->into = id;

  if (daw_engine_install(screen->e, screen->p, err, sizeof err)) {
    daw_screen_done(screen);
    if (id) {
      snprintf(screen->msg, sizeof screen->msg,
               "Into %.200s: only its tracks' sends reach it.", group->name);
    }

    else {
      snprintf(screen->msg, sizeof screen->msg, "Into the master.");
    }

    return;
  }

  track->into = was;
  daw_screen_done(screen); /* nothing changed: nothing to undo */
  daw_screen_reinstall(screen);
  daw_screen_fail(screen, "%s", err);
}

void daw_screen_color_clip(SCREEN *screen, int idx) {
  DAW_CLIP *clip = daw_screen_clip(screen);
  if (!clip || idx >= DAW_SCREEN_N_COLORS ||
      daw_screen_frozen(screen, daw_screen_track(screen))) {
    return;
  }

  daw_screen_edit(screen, idx < 0 ? "No clip colour" : "Clip colour");
  daw_edit_touch(screen->h, &clip->color, sizeof clip->color);
  clip->color = idx < 0 ? 0 : DAW_SCREEN_COLORS[idx].rgb | DAW_COLOR_SET;
  daw_screen_done(screen);
}

void daw_screen_color_tracks(SCREEN *screen, int idx) {
  int first;
  int last;
  daw_screen_arr_range(screen, &first, &last);

  if (first < 0 || (size_t)last >= screen->p->n_tracks ||
      idx >= DAW_SCREEN_N_COLORS) {
    return;
  }

  const uint32_t to = idx < 0 ? 0 : DAW_SCREEN_COLORS[idx].rgb | DAW_COLOR_SET;
  daw_screen_edit(screen, idx < 0 ? "No colour" : "Colour");

  for (int i = first; i <= last; i++) {
    DAW_TRACK *track = screen->p->tracks[i];
    if (daw_screen_track_selected(screen, i)) {
      daw_edit_touch(screen->h, &track->color, sizeof track->color);
      track->color = to;
    }
  }

  daw_screen_done(screen);
}
