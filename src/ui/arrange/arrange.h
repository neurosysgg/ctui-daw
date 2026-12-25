#ifndef DAW_UI_ARRANGE_H
#define DAW_UI_ARRANGE_H

#include <stddef.h>
#include <stdint.h>

#include "engine/edit.h"
#include "engine/model.h"

/* The Arrangement view's logic (d3b; Ableton's Arrangement: tracks down,
 * time across, clips on the lanes). No drawing: screen/arrange.c draws
 * it, the suites check this -- the view's time across columns, the
 * lanes with folded groups' tracks left out, the grid and its snapping,
 * the ruler, what a cell hits, and the clips' edits as commands.
 *
 * Clips follow Ableton's rules: they never overlap on a track (one put
 * onto others replaces what it covers: they're cut back, split or taken
 * out), and a clip is a window on its notes -- trimming one hides notes
 * rather than dropping them, so dragging it out again brings them back
 * (notes before its start have a negative start, the score skips them;
 * those past its end are cut there). An audio clip is a window on its
 * sample the same way: its offset moves with its start, and an edge a
 * cut makes (another clip over it, a split) gets a declick fade. */

/* --- the view ------------------------------------------------------------ */

#define DAW_ARR_ZOOM_MIN 30 /* ticks a column: a 32nd four columns */
#define DAW_ARR_ZOOM_MAX (DAW_PPQN * 64)
#define DAW_ARR_ZOOM_DEF (DAW_PPQN / 4) /* a beat four columns */
#define DAW_ARR_LANE_DEF 2              /* rows a lane at first */
#define DAW_ARR_LANE_MAX 8              /* rows a lane, zoomed in all the way */
#define DAW_ARR_TRACK_MAX 32            /* a track's own height, at most */
#define DAW_ARR_LANE_ZOOM 10            /* rows the selected one enlarged */

/* how a view's grid is set (Ableton's: the Arrangement and the piano roll
 * each have their own) -- adaptive, its lines following the zoom at least
 * so many columns apart (narrowest .. widest), or fixed at a note value
 * or a number of bars whatever the zoom; triplets (2/3 of a step: Ableton
 * names them 1/3, 1/6, 1/12, ...); and whether drags and clicks snap to
 * it (alt does the other) */
#define DAW_ARR_WIDTHS 5 /* narrowest, narrow, medium, wide, widest */
typedef DAW_GRIDSET DAW_ARR_GRIDSET; /* model.h's: the project keeps them */

typedef struct {
  int64_t zoom; /* ticks a column */
  int64_t left; /* the tick at the timeline's first column */
  int top;      /* rows of lanes scrolled off the top */
  int lane_h;   /* rows a lane, 1..DAW_ARR_LANE_MAX: the vertical zoom */
  DAW_ARR_GRIDSET grid;
} DAW_ARR_VIEW;

/* the start of the song in view, a beat four columns, lanes two rows; the
 * grid adaptive (medium), snapping */
void daw_arr_view_init(DAW_ARR_VIEW *view);

/* the tick at column col's left edge, and the column tick is in (floor:
 * left of the view is negative) */
int64_t daw_arr_col_tick(const DAW_ARR_VIEW *view, int col);
int daw_arr_tick_col(const DAW_ARR_VIEW *view, int64_t tick);

/* zoomed in (in > 0: half the ticks a column each step) or out, the tick
 * under column col staying under it; the left edge never before 0 */
void daw_arr_zoom(DAW_ARR_VIEW *view, int in, int col);
/* scrolled so tick is in view, cols wide: a page on when it ran off the
 * right (the playhead followed), back to it when it's left of the view */
void daw_arr_follow(DAW_ARR_VIEW *view, int64_t tick, int cols);
/* the same for a cursor: just enough to have it in view, margin columns
 * from the edges when there's room */
void daw_arr_reveal(DAW_ARR_VIEW *view, int64_t tick, int cols, int margin);

/* a wheel's amounts are 120ths of a click (ctui's CTUI_SCROLL_CLICK): a
 * plain wheel's clicks, a hi-res wheel's eighths, a touchpad's run; what
 * falls short of a step waits here for the next */
#define DAW_ARR_CLICK 120
#define DAW_ARR_WHEEL_COLS 8 /* columns a click across */
typedef struct {
  int rows;   /* toward a row, in 120ths of one */
  int ticks;  /* toward a tick, in 120ths of one */
  int clicks; /* toward a whole click (the zooms) */
} DAW_ARR_WHEEL;

/* the view scrolled by a wheel's amounts (v120y down, v120x right; both
 * 120 a click): a click a lane's rows down (the layout keeps the top in
 * range) or eight columns on (left never before 0), a finer amount its
 * share */
void daw_arr_wheel(DAW_ARR_VIEW *view, DAW_ARR_WHEEL *w, int v120x, int v120y);
/* the view as drawn from a position x px across and y px down (`view`'s left
 * and top as `cell_w` x ch px cells: left / zoom columns, top rows), on its
 * way to `view`: its top the whole rows, its left whole columns on from
 * `view`'s (the ticks' phase in a column kept, never before 0), the rest the
 * pixels it's drawn left (*dx) and up (*dy) by, each below a cell */
void daw_arr_view_at(const DAW_ARR_VIEW *view, double x, double y, int cell_w,
                     int ch, DAW_ARR_VIEW *out, int *dx, int *dy);
/* the whole clicks in v120 (a zoom's steps), the rest kept; turning round
 * drops the old way's rest */
int daw_arr_wheel_clicks(DAW_ARR_WHEEL *w, int v120);

/* --- the lanes ----------------------------------------------------------- */

typedef struct {
  int track; /* its index in the project */
  int depth; /* groups it is inside */
  int row;   /* its first row from the lanes' top, before scrolling */
  int take;  /* -1 the track's own lane, else its take lane (d4d) */
  int h;     /* its rows: its track's or the view's lane_h, 1 slim */
  int slim;  /* inside a folded group: a row of its clips as lines, not
              * a lane of its own to select or edit (the group's is) */
} DAW_ARR_LANE;

/* whether track i is inside a folded group (at any depth) */
int daw_arr_hidden(const DAW_PROJECT *project, int i);
/* the tracks, in order, lane_h rows each or their own (track enlarge, -1
 * none, at least DAW_ARR_LANE_ZOOM) -- a track's take lanes under it while
 * they're shown; those inside a folded group slim, a row each
 * (no take lanes); how many went into out */
int daw_arr_lanes(const DAW_PROJECT *project, int lane_h, int enlarge,
                  DAW_ARR_LANE *out, int cap);
/* a track's rows: lane_h, or its own height (in DAW_ARR_LANE_DEF's
 * rows) zoomed as lane_h is, a row at least */
int daw_arr_track_rows(const DAW_TRACK *track, int lane_h);
/* the own height that shows as rows at lane_h (the nearest, 1 at least,
 * DAW_ARR_TRACK_MAX at most) */
int daw_arr_own_rows(int rows, int lane_h);
/* the lanes' rows together */
int daw_arr_lanes_rows(const DAW_ARR_LANE *lane, int count);
/* the rows every lane would take at lane_h (as daw_arr_lanes, no cap) */
int daw_arr_lanes_height(const DAW_PROJECT *project, int lane_h, int enlarge);
/* the tallest lane_h that shows every lane in rows, 1 when none does */
int daw_arr_lane_fit(const DAW_PROJECT *project, int enlarge, int rows);
/* the lane at `row` from the lanes' top (scrolling counted), -1 none; a
 * slim one's folded group's (what a click there is on) */
int daw_arr_lane_at(const DAW_PROJECT *project, const DAW_ARR_LANE *lane,
                    int count, int row);
/* the lane showing track i, -1 if it's folded away (slim) */
int daw_arr_lane_of(const DAW_ARR_LANE *lane, int count, int track);
/* the lane showing track i's take lane take (-1: its own), -1 none (a
 * slim one isn't) */
int daw_arr_lane_find(const DAW_ARR_LANE *lane, int count, int track, int take);
/* the clips a lane shows: the track, or its take lane */
DAW_TRACK *daw_arr_lane_track(const DAW_PROJECT *project,
                              const DAW_ARR_LANE *lane);
/* the visible track before / after track i (dir -1 / 1), i itself when
 * there's none; a hidden i first moves to the group shown for it */
int daw_arr_step_track(const DAW_PROJECT *project, int i, int dir);
/* the group shown for a hidden track (the outermost folded one around
 * it), i itself when it's shown */
int daw_arr_shown(const DAW_PROJECT *project, int i);

/* --- the grid ------------------------------------------------------------ */

/* the grid's step. Adaptive (Ableton's adaptive grid): the finest of a
 * 32nd, 16th, 8th, beat, 1, 2, 4, 8, 16, 32 or 64 bars (triplets: a 32nd
 * triplet .. a half's, then the bars) at least the width's columns
 * (daw_arr_grid_cols; medium: DAW_ARR_GRID_COLS) wide; fixed: its value.
 * bars > 0: that many bars (their length is the tempo segment's), else
 * ticks. */
#define DAW_ARR_GRID_COLS 3
typedef struct {
  int64_t ticks;
  int bars;
} DAW_ARR_GRID;

DAW_ARR_GRID daw_arr_grid(const DAW_PROJECT *project, const DAW_ARR_VIEW *view);
int daw_arr_grid_cols(int width);
/* "1/16", "1/12" (an 8th triplet), "1 Bar", "4 Bars" */
void daw_arr_grid_name(DAW_ARR_GRID grid, char *buf, size_t len);
/* a width's name: "Narrowest" .. "Widest" */
const char *daw_arr_width_name(int width);
/* the fixed values in Ableton's order (8 Bars .. 1/32: a DAW_ARR_GRIDSET's
 * fixed), how many */
#define DAW_ARR_FIXED_N 9
extern const int daw_arr_fixed[DAW_ARR_FIXED_N];
/* the view's grid set one step narrower (dir < 0) or wider: adaptive its
 * width, fixed its value (ctrl+1 / ctrl+2, Ableton's) */
void daw_arr_grid_narrow(DAW_ARR_GRIDSET *grids, int dir);
/* the grid's step at tick in ticks (a bar's length where it is) */
int64_t daw_arr_grid_len(const DAW_PROJECT *project, DAW_ARR_GRID grid,
                         int64_t tick);
/* lines (cols entries) over the view's cols columns: 2 where a bar starts
 * in the column, 1 where another line of `grid` does, else 0 */
void daw_arr_grid_lines(const DAW_PROJECT *project, const DAW_ARR_VIEW *view,
                        DAW_ARR_GRID grid, int cols, uint8_t *lines);

/* tick on the grid: dir 0 the nearest line, -1 the line at or before it,
 * 1 the line at or after it. Steps shorter than a bar start again at each
 * bar (a 3/4 bar's halves: 2 beats, then 1), longer ones at the tempo
 * segment's start; a segment's start is always a line (it starts a bar).
 * Never before 0. */
int64_t daw_arr_snap(const DAW_PROJECT *project, DAW_ARR_GRID grid,
                     int64_t tick, int dir);
/* the line strictly before / after tick (dir -1 / 1): a cursor's step */
int64_t daw_arr_step(const DAW_PROJECT *project, DAW_ARR_GRID grid,
                     int64_t tick, int dir);
/* the length of the bar tick is in */
int64_t daw_arr_bar_ticks(const DAW_PROJECT *project, int64_t tick);

/* a tempo and / or a meter typed ("128", "6/8", "97.5 3/4", either
 * order): 1 set a tempo (*bpm_milli, 20 .. 999 BPM), 2 a meter (*beats /
 * *unit, a segment's: tempo.h), 3 both; 0 nothing or not one */
#define DAW_ARR_BPM_MIN 20000
#define DAW_ARR_BPM_MAX 999000
int daw_arr_tempo_parse(const char *text, uint32_t *bpm_milli, uint32_t *beats,
                        uint32_t *unit);

/* the ruler over cols columns as text, cols cells (UTF-8 into buf): a
 * bar's number at its column -- every bar, or every 2nd, 4th, ... when
 * they'd crowd -- and a dot on each beat with room for it */
/* lines (NULL: not wanted), cols entries: 1 where a named bar starts (a
 * dim line down the empty lanes there) */
void daw_arr_ruler(const DAW_PROJECT *project, const DAW_ARR_VIEW *view,
                   int cols, char *buf, size_t cap, uint8_t *lines);

/* --- the clips ----------------------------------------------------------- */

static inline int64_t daw_clip_end(const DAW_CLIP *clip) {
  return clip->start + clip->length;
}

/* the clip covering tick on `track` (start <= tick < end), -1 none */
int daw_arr_clip_at(const DAW_TRACK *track, int64_t tick);
/* the index of `clip` on `track`, -1 if it isn't there */
int daw_arr_clip_index(const DAW_TRACK *track, const DAW_CLIP *clip);
/* the clip edge (a start or an end) nearest after (dir 1) or before
 * (dir -1) tick on `track`; tick when there's none */
int64_t daw_arr_clip_edge(const DAW_TRACK *track, int64_t tick, int dir);
/* the lowest and highest pitch among c's notes that play (inside it),
 * 0 if none do */
int daw_arr_pitches(const DAW_CLIP *clip, int *lo, int *hi);

typedef enum {
  DAW_ARR_HIT_NONE,
  DAW_ARR_HIT_LANE,       /* an empty part of a lane */
  DAW_ARR_HIT_CLIP,       /* a clip's body: moves it */
  DAW_ARR_HIT_CLIP_START, /* its first column: trims its start */
  DAW_ARR_HIT_CLIP_END,   /* its last: trims its end */
} DAW_ARR_HIT_KIND;

typedef struct {
  DAW_ARR_HIT_KIND kind;
  int lane, track, clip; /* -1 where there's none */
  int take;              /* the lane's (DAW_ARR_LANE's); the clip its */
  int64_t tick;          /* the column's left edge */
} DAW_ARR_HIT;

/* what's at a cell of the lanes (row from the lanes' top on the screen,
 * scrolling counted; col from the timeline's left). A clip's edges are
 * its first and last columns when it's at least 4 wide, else its last
 * one alone. A slim lane is its folded group's (daw_arr_lane_at). */
DAW_ARR_HIT daw_arr_hit(const DAW_PROJECT *project, const DAW_ARR_VIEW *view,
                        const DAW_ARR_LANE *lanes, int count, int row, int col);

/* --- the clips' edits: inside a command (daw_edit_begin .. end) ---------- *
 *
 * A track's clips change only through the history's structure steps
 * (daw_edit_clip_added / _remove), their insides through data steps, so
 * every edit undoes and redoes whole; a clip moved to another track is a
 * copy there (the original goes to the history). The song's length grows
 * to the clips' furthest end, never shrinks. */

/* [a, b) on `track` made free: clips over it cut back, split or taken out;
 * keep (may be NULL) left alone. 0 out of memory. */
int daw_arr_clear(DAW_HISTORY *history, DAW_PROJECT *project, DAW_TRACK *track,
                  int64_t a, int64_t b, const DAW_CLIP *keep);
/* `clip` of `from` to start on `to` (a track of its kind: a MIDI clip's
 * a MIDI track, an audio clip's an audio track), replacing what it lands
 * on: the clip where it is now (a copy on another track), NULL out of
 * memory or a track of the other kind */
DAW_CLIP *daw_arr_move(DAW_HISTORY *history, DAW_PROJECT *project,
                       DAW_TRACK *from, DAW_CLIP *clip, DAW_TRACK *to,
                       int64_t start);
/* c's start to tick, its notes staying where they are on the timeline
 * (those before it hidden) -- an audio clip's sample too, its offset
 * following, never before the sample's first frame; its end to tick,
 * an audio clip's never past the sample's last. Both keep at least one
 * tick, and replace what they grow over. 0 out of memory or nothing to
 * do. */
int daw_arr_trim_start(DAW_HISTORY *history, DAW_PROJECT *project,
                       DAW_TRACK *track, DAW_CLIP *clip, int64_t tick);
int daw_arr_trim_end(DAW_HISTORY *history, DAW_PROJECT *project,
                     DAW_TRACK *track, DAW_CLIP *clip, int64_t tick);
/* `clip` split at tick (inside it): the notes starting from there on in the
 * new clip after it (returned), those before staying (a note across the
 * cut ends there); an audio clip's two halves play on as one did, a
 * declick fade either side of the cut. NULL outside `clip` or out of memory. */
DAW_CLIP *daw_arr_split(DAW_HISTORY *history, DAW_PROJECT *project,
                        DAW_TRACK *track, DAW_CLIP *clip, int64_t tick);
/* a copy of `clip` right after it (Ableton's ctrl+D), replacing what's there */
DAW_CLIP *daw_arr_duplicate(DAW_HISTORY *history, DAW_PROJECT *project,
                            DAW_TRACK *track, DAW_CLIP *clip);
/* a copy of src (a clip anywhere, or the clipboard's) at start on `track` (a
 * track of its kind), replacing what's there */
DAW_CLIP *daw_arr_paste(DAW_HISTORY *history, DAW_PROJECT *project,
                        DAW_TRACK *track, const DAW_CLIP *src, int64_t start);
/* `clip` copied out of any track (the clipboard's), freed with daw_clip_free;
 * NULL out of memory */
DAW_CLIP *daw_arr_clip_copy(const DAW_CLIP *clip);
/* audio `clip` turned around, recorded: the stretch it plays read from
 * its other end, in its mirror (DAW_CLIP.fx) or back out of it, its warp
 * markers with it, its fades where they are. 0 if its length isn't known */
int daw_arr_clip_reverse(DAW_HISTORY *history, const DAW_PROJECT *project,
                         DAW_CLIP *clip);
/* the sample's frames audio `clip` plays: [*first, *last) -- its offset to
 * where it stops, its end or the sample's (a reversed clip's in its
 * mirror's frames, DAW_CLIP.fx) */
void daw_arr_clip_span(const DAW_PROJECT *project, const DAW_CLIP *clip,
                       int64_t *first, int64_t *last);
/* the frame `clip` starts on to frame (the sample's start editor: Ableton's
 * sample start), `clip` staying where it is on the timeline and its last frame
 * kept -- its length follows, replacing what it grows over; held between
 * the sample's first frame (or where it starts, when that's before it) and
 * a frame short of its last. A warped clip
 * with markers moves them with its audio (on whole ticks). 0 nothing to
 * do, out of memory */
int daw_arr_clip_start(DAW_HISTORY *history, DAW_PROJECT *project,
                       DAW_TRACK *track, DAW_CLIP *clip, int64_t frame);
/* the frame `clip` stops before to frame (on the tick that reaches it; not
 * past the sample's end): daw_arr_trim_end's */
int daw_arr_clip_stop(DAW_HISTORY *history, DAW_PROJECT *project,
                      DAW_TRACK *track, DAW_CLIP *clip, int64_t frame);
/* `clip` plays sample `to` instead, a copy of its sample's frames from `first`
 * on (in its frames: its mirror's when reversed, the file's turned around
 * then): its offset and markers back by first, its normalizing kept to
 * the old file's loudest frame by its gain -- it sounds as it did. 0 if
 * to isn't loaded */
int daw_arr_clip_crop(DAW_HISTORY *history, const DAW_PROJECT *project,
                      DAW_CLIP *clip, const DAW_SAMPLE *to, int64_t first);
/* an empty clip on `track` (a MIDI track), replacing what's there */
DAW_CLIP *daw_arr_new_clip(DAW_HISTORY *history, DAW_PROJECT *project,
                           DAW_TRACK *track, int64_t start, int64_t length);
/* an audio clip of all of `sample` (its length known) at start on `track` (an
 * audio track), replacing what's there -- a loop's (32 s or less)
 * warped at the BPM its length guesses (d7), whole beats long; NULL out
 * of memory, not an audio track */
DAW_CLIP *daw_arr_new_audio(DAW_HISTORY *history, DAW_PROJECT *project,
                            DAW_TRACK *track, int64_t start,
                            const DAW_SAMPLE *sample);
/* the same of sample s's frames from offset on, length ticks long (a
 * take's stretch) */
DAW_CLIP *daw_arr_new_audio_part(DAW_HISTORY *history, DAW_PROJECT *project,
                                 DAW_TRACK *track, int64_t start,
                                 int64_t length, const DAW_SAMPLE *sample,
                                 int64_t offset);
/* `clip` taken out */
int daw_arr_delete(DAW_HISTORY *history, DAW_TRACK *track, DAW_CLIP *clip);

/* warp markers (d7b), on a warped audio clip, recorded: one added at
 * tick of the timeline pinning what plays there (the sound unchanged) --
 * its index, -1 if `clip` isn't warped, one's there, or out of memory; marker
 * i moved to tick (its frame kept: the stretches either side sped up or
 * slowed), held between its neighbours -- the tick it went to; marker i
 * taken out -- 0 if there's none. The offset follows them */
int daw_arr_marker_add(DAW_HISTORY *history, const DAW_PROJECT *project,
                       DAW_CLIP *clip, int64_t tick);
int64_t daw_arr_marker_move(DAW_HISTORY *history, const DAW_PROJECT *project,
                            DAW_CLIP *clip, size_t i, int64_t tick);
int daw_arr_marker_delete(DAW_HISTORY *history, const DAW_PROJECT *project,
                          DAW_CLIP *clip, size_t i);

/* --- take lanes (d4d, Ableton 12's): inside a command ------------------ */

/* a take lane at the end of t's, "Take N" (one past the highest N
 * there); NULL out of memory */
DAW_TRACK *daw_arr_take_new(DAW_HISTORY *history, DAW_TRACK *track);
/* t's take lane `idx` taken out */
int daw_arr_take_delete(DAW_HISTORY *history, DAW_TRACK *track, size_t idx);
/* [a, b) of take lane `lane` comped into `track` (Ableton's comping): `track`'s
 * clips there cleared, the stretches of the lane's clips inside it
 * copied in (their audio where it played, a declick on a cut edge; the
 * notes starting there) -- an empty stretch leaves silence. 0 out of
 * memory. */
int daw_arr_comp(DAW_HISTORY *history, DAW_PROJECT *project, DAW_TRACK *track,
                 const DAW_TRACK *lane, int64_t a, int64_t b);
/* whether take `clip` is what `track` plays at tick (the comp has it there):
 * `track`'s audio there the same sample at the same place; `track`'s notes
 * sounding there the same as `clip`'s */
int daw_arr_take_used(const DAW_PROJECT *project, const DAW_TRACK *track,
                      const DAW_CLIP *clip, int64_t tick);
/* the song's length out to every clip's end */
void daw_arr_fit(DAW_HISTORY *history, DAW_PROJECT *project);

/* --- a time selection (Ableton's, FL's): copy, cut, paste -------------- */

/* the stretches of t's clips inside [a, b) copied out (the clipboard's):
 * each a clip of its own, its start from a, cut where the range cuts it
 * (comp's way: a declick on a cut audio edge, the notes starting inside)
 * -- *out (NULL for none) and *count, freed with daw_arr_range_free; 0 out of
 * memory (nothing kept) */
int daw_arr_range_copy(const DAW_PROJECT *project, const DAW_TRACK *track,
                       int64_t a, int64_t b, DAW_CLIP ***out, size_t *count);
void daw_arr_range_free(DAW_CLIP **clips, size_t count);
/* a range's clips onto `track` from tick at, inside a command: [at, at +
 * length) cleared first (what was copied, its silence too), each clip a
 * copy at at + its start -- those of the other kind left out. 0 out of
 * memory. */
int daw_arr_range_paste(DAW_HISTORY *history, DAW_PROJECT *project,
                        DAW_TRACK *track, DAW_CLIP *const *clips, size_t count,
                        int64_t length, int64_t at);

/* --- the tracks' edits: inside a command ------------------------------- */

/* a MIDI or an audio track after track `after` (-1: at the start), in
 * the same group, named "N MIDI" / "N Audio": its index, -1 out of
 * memory */
int daw_arr_track_new(DAW_HISTORY *history, DAW_PROJECT *project, int after,
                      DAW_TRACK_KIND kind);
/* tracks first..last (siblings: the same group, with what's inside them)
 * into a new group track before them: its index, -1 if they aren't
 * siblings or out of memory */
int daw_arr_group(DAW_HISTORY *history, DAW_PROJECT *project, int first,
                  int last);
/* whether tracks which[0..count) (ascending) sit under one parent, a selected
 * group's own tracks counted as going with it */
int daw_arr_tracks_siblings(const DAW_PROJECT *project, const int *which,
                            size_t count);
/* those tracks moved side by side at the first one's place, each with what's
 * inside it, in their order: *first .. *last their run now. 0 if they aren't
 * siblings or a move was refused (a return) */
int daw_arr_tracks_gather(DAW_HISTORY *history, DAW_PROJECT *project,
                          const int *which, size_t count, int *first,
                          int *last);
/* those tracks into a new group where the first one was, in their order:
 * its index, -1 as daw_arr_group or a move refused */
int daw_arr_tracks_group(DAW_HISTORY *history, DAW_PROJECT *project,
                         const int *which, size_t count);
/* tracks first..last taken out, a group with everything inside it: how
 * many went. A return gone takes its sends with it (those to the returns
 * after it move down one). */
int daw_arr_track_delete(DAW_HISTORY *history, DAW_PROJECT *project, int first,
                         int last);
/* a return track at the end ("Return"): its index, -1 past DAW_SENDS of
 * them or out of memory */
int daw_arr_return_new(DAW_HISTORY *history, DAW_PROJECT *project);
/* tracks first..last (siblings, with what's inside them) moved before
 * index to of the tracks as they are, inside group parent (-1 none): to a
 * place between that group's own children, never a return's side. Their
 * first track's new index; -1 refused (returns don't move), first if
 * they're there already */
int daw_arr_tracks_move(DAW_HISTORY *history, DAW_PROJECT *project, int first,
                        int last, int to, int parent);
/* one place up (dir < 0) or down among their siblings, a group passed
 * whole; off the end of a group, out of it. As daw_arr_tracks_move */
int daw_arr_tracks_step(DAW_HISTORY *history, DAW_PROJECT *project, int first,
                        int last, int dir);
/* the last track inside group i (i itself for a track that isn't one or
 * an empty group) */
int daw_arr_subtree_end(const DAW_PROJECT *project, int i);

/* --- flatten and bounce (d9f, Ableton's) ----------------------------------
 * A track rendered from the song's first frame (io/freeze.h's file: a
 * freeze's, a bounce's) laid out as audio clips: a piece for each run of
 * the clips it played (overlapping or touching ones together) -- on its
 * own clips' ticks, so each piece's frames are the file's there to the
 * frame -- into the gap after it as long as the file isn't quiet there
 * (its waveform's peaks: -100 dBFS), never past the next run's start;
 * no fades (the pieces are the file's frames, back to back where they
 * meet). Clips of a group's tracks count as the group's. */

typedef struct {
  int64_t start, length; /* ticks */
  int64_t offset;        /* the file's frame at start */
} DAW_ARR_PART;

/* the pieces of track i's file `sample` (frames of it), at most cap into out:
 * how many (cap or fewer) */
size_t daw_arr_render_parts(const DAW_PROJECT *project, int i,
                            const DAW_SAMPLE *sample, int64_t frames,
                            DAW_ARR_PART *out, size_t cap);
/* the pieces as audio clips of `track` (an audio track); 0 out of memory */
int daw_arr_place_parts(DAW_HISTORY *history, DAW_PROJECT *project,
                        DAW_TRACK *track, const DAW_SAMPLE *sample,
                        const DAW_ARR_PART *parts, size_t count);
/* frozen track i flattened (Ableton's): its take lanes, clips and
 * devices out, an audio track now, its file's pieces its clips, thawed
 * -- its mixer, sends and mixer lanes kept; 0 not frozen or out of
 * memory */
int daw_arr_flatten(DAW_HISTORY *history, DAW_PROJECT *project, int i);
/* track (or group) i's file `sample`, frames of it, bounced: a new audio track
 * under it (after what's inside a group, in its group), "NAME bounce",
 * its volume and pan (the file is from before them; no sends), the
 * pieces its clips: its index, -1 out of memory */
int daw_arr_bounce(DAW_HISTORY *history, DAW_PROJECT *project, int i,
                   const DAW_SAMPLE *sample, int64_t frames);

#endif
