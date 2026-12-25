#ifndef DAW_SCREEN_ARRANGE_INTERNAL_H
#define DAW_SCREEN_ARRANGE_INTERNAL_H

/* The Arrangement's files' functions (arranger.c, arr_edit.c,
 * arr_keys.c, arr_menu.c, tempo_view.c, range_view.c, clip_view.c,
 * roll_view.c, roll_edit.c, input_view.c); screen_internal.h includes it. Only
 * src/ui/screen/ includes it. */

#include "screen_state_internal.h"

/* --- arranger.c -------------------------------------------------------- */
/* colours: a cell of RGB fg / bg; b mixed into a by pct_b percent; track
 * i's (its clips', its notes'), and its ANSI one without a look */
CTUI_CELL daw_screen_rgb(const unsigned char fg[3], const unsigned char bg[3],
                         unsigned attr);
void daw_screen_mix(unsigned char out[3], const unsigned char color_a[3],
                    const unsigned char color_b[3], int pct_b);
const unsigned char *daw_screen_track_rgb(const SCREEN *screen, int i);
int daw_screen_track_ansi(const SCREEN *screen, int i);
CTUI_CELL daw_screen_track_ink(const SCREEN *screen, int i);
/* the colours of track i's clips, as the painter wants them */
void daw_screen_clip_ink(void *user, const DAW_CLIP *clip, int selected,
                         DAW_LANE_INK *out);
void daw_screen_track_drop_view(SCREEN *screen, CTUI_COMPOSITOR *comp);
void daw_screen_lane_inks(const SCREEN *screen, int track, DAW_LANE_INK *ink,
                          DAW_LANE_INK *sel, DAW_LANE_INK *muted);
/* the lanes in pixels (lane_view.c): 1 while this frame's are images */
int daw_screen_lanes_on(const SCREEN *screen);
void daw_screen_lanes_none(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp);
void daw_screen_lanes_gfx(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp);
void daw_screen_lanes_free(SCREEN *screen);
/* waveforms taller / lower, linear or by dB (the status line says) */
void daw_screen_wave_zoom(SCREEN *screen, int in);
void daw_screen_wave_log(SCREEN *screen);
/* the time selection over track i */
int daw_screen_range_on(const SCREEN *screen, int track);
/* shape `idx` over the selection on its lanes */
void daw_screen_auto_shape(SCREEN *screen, int idx);
/* the curve menu's (a segment's at s->menu_tick on the selected track):
 * DAW_AUTO_SHAPE k, DAW_SCREEN_CURVE_RESET its tension none, or
 * DAW_SCREEN_CURVE_DELETE the point right clicked (s->menu_point) out */
#define DAW_SCREEN_CURVE_DELETE 14
#define DAW_SCREEN_CURVE_RESET 15
void daw_screen_auto_curve_act(SCREEN *screen, int idx);
/* the automation lane's chooser (auto_menu.c) for the selected track: at
 * row, col; under its header's lane name; its target k shown
 * (DAW_SCREEN_ARR_LANE + k) */
void daw_screen_auto_lanes_menu(SCREEN *screen, int row, int col);
void daw_screen_auto_lanes_open(SCREEN *screen);
void daw_screen_auto_pick(SCREEN *screen, int idx);
/* segment at's shape and tension on the line */
void daw_screen_auto_tension_say(SCREEN *screen, const DAW_ENVELOPE *env,
                                 size_t at);
/* the clip detail view's picture (detail_view.c): on, sent, its memory */
int daw_screen_detail_on(const SCREEN *screen);
void daw_screen_detail_gfx(SCREEN *screen);
void daw_screen_detail_free(SCREEN *screen);
/* the pointer's pixel in it, 0 while it isn't pixels; the tick under a
 * pixel; the warp marker at one, -1 */
int daw_screen_detail_px(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                         int *x);
int64_t daw_screen_detail_tick(SCREEN *screen, int x);
int daw_screen_detail_marker(SCREEN *screen, int x);
/* the clip's frame (from its start) at picture pixel x, and back */
double daw_screen_detail_frame(SCREEN *screen, int x);
int daw_screen_detail_frame_x(SCREEN *screen, double f);
/* zoomed about pixel x (-1 the middle), scrolled, back to the whole clip;
 * what's in view as text ("" the whole clip) */
void daw_screen_detail_zoom(SCREEN *screen, int in, int x);
void daw_screen_detail_scroll(SCREEN *screen, double clicks);
void daw_screen_detail_fit(SCREEN *screen);
void daw_screen_detail_status(SCREEN *screen, char *out, size_t cap);
/* the frames a clip plays */
int64_t daw_screen_clip_frames(const SCREEN *screen, const DAW_CLIP *clip);
/* a new file's path, "WHAT NAME-N.wav" (the first N not there), in the
 * project's samples/SUB once it's saved, else the data folder's
 * ctui-daw/SUB (a save collects it), the folder made (freeze_view.c);
 * 0 none */
int daw_screen_new_file(const SCREEN *screen, const char *sub, const char *what,
                        const char *name, char *buf, size_t cap);
/* the lanes as the project is now */
void daw_screen_lanes_make(SCREEN *screen);
/* the selected tracks dir rows taller */
void daw_screen_track_rows(SCREEN *screen, int dir);
/* the lanes h rows (the vertical zoom), the lane at row at of the lanes'
 * area kept where it is (-1: the selected one) */
void daw_screen_lane_h(SCREEN *screen, int h, int at);
/* the lanes as tall as shows every track (Ableton's Optimize Height), or,
 * fitted, back as they were */
void daw_screen_lane_fit(SCREEN *screen);
/* a header's bottom edge pressed: its drag begun, 1; the drag's events */
int daw_screen_lane_edge(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                         int row, int col);
int daw_screen_lane_edge_drag(SCREEN *screen,
                              const CTUI_MOUSE_EVENT_DATA *mouse);
/* the pointer's pixel in the timeline (y from a lane's top row, lane_top);
 * 0 while the lanes aren't pixels */
/* the tick under the pointer in timeline column `tile_cols`: to the pixel over
 * the lanes in pixels, else the column's first */
int64_t daw_screen_pointer_tick(const SCREEN *screen,
                                const CTUI_MOUSE_EVENT_DATA *mouse,
                                int tile_cols);
/* what's under the pointer at `row`: daw_arr_hit's, to the pixel */
DAW_ARR_HIT daw_screen_arr_hit(const SCREEN *screen,
                               const CTUI_MOUSE_EVENT_DATA *mouse, int row,
                               int tile_cols);
int daw_screen_lanes_pointer(const SCREEN *screen,
                             const CTUI_MOUSE_EVENT_DATA *mouse, int lane_top,
                             int *x, int *y);
/* the band a time selection shows in, [a, b) over track i's lane */
int daw_screen_range_tint(const SCREEN *screen, int track, DAW_LANE_TINT *out);
/* the song's length in the timeline's columns (its last clip's end, or
 * the view's right edge): the song's scrollbar's whole */
int daw_screen_time_cols(const SCREEN *screen);
/* the colours a track's menu offers */
typedef struct {
  const char *label;
  uint32_t rgb;
} DAW_SCREEN_COLOR;
#define DAW_SCREEN_N_COLORS 17
extern const DAW_SCREEN_COLOR DAW_SCREEN_COLORS[DAW_SCREEN_N_COLORS];
/* the tracks selected (or the one) given colour `idx` of DAW_SCREEN_COLORS
 * (-1: none, back to the palette's), an undo step */
void daw_screen_color_tracks(SCREEN *screen, int idx);
void daw_screen_color_clip(SCREEN *screen, int idx);
/* return t's output into `group` (NULL the master), an undo step; the
 * reason on the line if it can't build (a sidechain through it a loop) */
void daw_screen_return_into(SCREEN *screen, DAW_TRACK *track,
                            const DAW_TRACK *group);
/* the lines a view's lanes draw (2 a bar, 1 the grid's), and the
 * grid's style */
void daw_screen_grid_lines(SCREEN *screen, const DAW_ARR_VIEW *view,
                           DAW_ARR_GRID grid, int cols, uint8_t *lines);
CTUI_CELL daw_screen_fine_line(const SCREEN *screen);
/* after an edit of the clips: the song again (the loop kept) */
void daw_screen_clips_changed(SCREEN *screen);
/* the clip at the cursor muted or not (0, Ableton's clip activator), an
 * undo step */
void daw_screen_mute_clip(SCREEN *screen);
/* a warp marker dragged in the clip view: the mouse's while it lasts */
int daw_screen_clip_mdrag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                          int row, int col);
/* whether `clip` can go onto `track`: a MIDI clip a MIDI track, an
 * audio clip an audio track */
int daw_screen_fits(const DAW_TRACK *track, const DAW_CLIP *clip);
/* arranger.c, arr_edit.c, arr_keys.c: shared between the three */
DAW_ARR_GRID daw_screen_grid(const SCREEN *screen);
DAW_CLIP *daw_screen_take_clip(SCREEN *screen);
DAW_TRACK *daw_screen_sel_take(SCREEN *screen);
DAW_CLIP *daw_screen_clip(SCREEN *screen);
int daw_screen_like_lane(SCREEN *screen, const DAW_CLIP *clip, int dir);
void daw_screen_move_clip(SCREEN *screen, DAW_TRACK *track, DAW_CLIP *clip,
                          DAW_TRACK *to, int64_t start);
void daw_screen_cursor_to(SCREEN *screen, int64_t tick);
void daw_screen_comp_key(SCREEN *screen, int step);
void daw_screen_do_fold(SCREEN *screen, int i);
void daw_screen_delete_take(SCREEN *screen, int lane);
void daw_screen_delete_tracks(SCREEN *screen);
void daw_screen_delete_clip(SCREEN *screen);
void daw_screen_copy_clip(SCREEN *screen, int cut);
void daw_screen_paste(SCREEN *screen);
void daw_screen_duplicate(SCREEN *screen);
void daw_screen_do_split(SCREEN *screen);
void daw_screen_new_clip(SCREEN *screen);
void daw_screen_new_return(SCREEN *screen);
void daw_screen_new_track(SCREEN *screen, DAW_TRACK_KIND kind);
void daw_screen_group(SCREEN *screen);
/* the tracks selected all under one parent: they can be grouped */
int daw_screen_tracks_level(const SCREEN *screen);
void daw_screen_arm_selected(SCREEN *screen);
void daw_screen_begin_rename(SCREEN *screen);
void daw_screen_tracks_step(SCREEN *screen, int dir);
void daw_screen_device_step(SCREEN *screen, int dir);
/* the device dragged let go of where it was (Esc) */
void daw_screen_device_drag_end(SCREEN *screen);
/* a device held at the devices' left or right end: they scroll */
void daw_screen_device_drag_tick(SCREEN *screen, long long now);
/* where the device dragged would land: 0 where it is, else the line's
 * column and its panel's rows (the layout's cells) */
int daw_screen_device_drop(SCREEN *screen, int *col, int *row, int *h);
int daw_screen_device_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                           int r, int col);
int daw_screen_track_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                          int row);
void daw_screen_tracks_to(SCREEN *screen, int to, int parent);
void daw_screen_begin_clip_rename(SCREEN *screen);
void daw_screen_rename_clip(SCREEN *screen, const char *name);
void daw_screen_begin_track_preset(SCREEN *screen);
void daw_screen_save_track_preset(SCREEN *screen, const char *name);
void daw_screen_loop_toggle(SCREEN *screen, int again);
void daw_screen_takes_toggle(SCREEN *screen);
void daw_screen_comp(SCREEN *screen, int track, int take, int64_t a, int64_t b);
/* --- tempo_view.c: the tempo lane under the ruler -------------------- */
/* drawn (play: the playhead's tick); a press or the wheel at the screen's
 * (r, col) on its rows (1 taken); a point's drag going on: its motion
 * and its release */
void daw_screen_tempo_lane_view(SCREEN *screen, CTUI_COMPOSITOR *comp,
                                int64_t play);
int daw_screen_tempo_lane_mouse(SCREEN *screen,
                                const CTUI_MOUSE_EVENT_DATA *mouse, int row,
                                int col);
int daw_screen_tempo_lane_drag(SCREEN *screen,
                               const CTUI_MOUSE_EVENT_DATA *mouse);
/* shown / hidden (alt+T, the menus) */
void daw_screen_tempo_lane_toggle(SCREEN *screen);
/* the point at tick ramps to the next one / steps: an undo step */
void daw_screen_tempo_ramp(SCREEN *screen, int64_t tick, int on);

/* the lanes from the project, the view kept in range (each frame) */
void daw_screen_arranger_layout(SCREEN *screen);
void daw_screen_arranger_view(SCREEN *screen, CTUI_COMPOSITOR *comp);
/* arr_glide.c: the Arrangement's view eased this frame (layers drawn
 * here, nothing else: none); the view as drawn swapped in, the lanes a row
 * and the timeline a column wider, while the frame's drawn (begin) and
 * back (end); whether row is the lanes' row past them then (the spill's:
 * its pixel placements carry CTUI_GFX_PUT_SPILL); after end, the layers
 * made, the edges moved into their spills; a press: there at once */
void daw_screen_glide_step(SCREEN *screen, CTUI_COMPOSITOR *comp);
void daw_screen_glide_begin(SCREEN *screen);
void daw_screen_glide_end(SCREEN *screen);
int daw_screen_glide_spill_row(const SCREEN *screen, int row);
void daw_screen_glide_layers(SCREEN *screen, CTUI_COMPOSITOR *comp);
void daw_screen_glide_land(SCREEN *screen);
/* the devices' row the same across: its columns eased (step), the
 * columns as drawn swapped in, the area a column wider (begin .. end);
 * whether (row, col) is that column past the area then, or the lanes' and
 * the ruler's past the timeline (a spill's: its pixel placements carry
 * CTUI_GFX_PUT_SPILL); after end, its layer over the area's first rows */
void daw_screen_chain_glide_step(SCREEN *screen, CTUI_COMPOSITOR *comp);
void daw_screen_chain_glide_begin(SCREEN *screen);
void daw_screen_chain_glide_end(SCREEN *screen);
int daw_screen_glide_spill_col(const SCREEN *screen, int row, int col);
void daw_screen_chain_glide_layer(SCREEN *screen, CTUI_COMPOSITOR *comp,
                                  int rows);
/* the piano roll the same both ways: its view eased (step), the view as
 * drawn swapped in and the area a column wider (begin .. end; the notes'
 * rows drawn one more, daw_screen_roll_rows() + rglide.ext); while it's
 * swapped in, the layers over the notes (both ways), the keyboard (down)
 * and the ruler (across), drawn before the panel under them (the notes'
 * spill row is the panel's first), then the panel's h rows from y
 * (across) */
void daw_screen_roll_glide_step(SCREEN *screen, CTUI_COMPOSITOR *comp);
void daw_screen_roll_glide_begin(SCREEN *screen);
void daw_screen_roll_glide_end(SCREEN *screen);
void daw_screen_roll_glide_layers(SCREEN *screen, CTUI_COMPOSITOR *comp);
void daw_screen_roll_glide_panel(SCREEN *screen, CTUI_COMPOSITOR *comp, int y,
                                 int h);
/* a list the DAW draws itself, rows rows of cols columns from the
 * screen's (row, col), gliding to its first entry `scroll` (`count` entries:
 * another `count` lands at once, as a press does): the entry to draw from into
 * *first and the rows to draw from it, rows or one more while it moves
 * (on the row under the list, kept); then (layer) the list on a layer,
 * that row moved into its spill and what was there put back */
int daw_screen_list_glide(SCREEN *screen, CTUI_COMPOSITOR *comp,
                          DAW_SCREEN_LGLIDE *glide, int scroll, int row,
                          int col, int rows, int cols, int count, int *first);
void daw_screen_list_layer(SCREEN *screen, CTUI_COMPOSITOR *comp,
                           const DAW_SCREEN_LGLIDE *glide);
/* the Arrangement's keys while it has them: 1 taken */
int daw_screen_arranger_key(SCREEN *screen,
                            const CTUI_KEYPRESS_EVENT_DATA *keypress);
/* a press or the wheel at the screen's (r, col) over the Arrangement's
 * rows: 1 taken; a clip's drag going on: its motion and its release */
/* a fine scroll's sideways amount in steps, per_click of them a click
 * (right positive), the rest kept; 0 for anything else */
int daw_screen_wheel_x(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                       int per_click);
int daw_screen_arranger_mouse(SCREEN *screen,
                              const CTUI_MOUSE_EVENT_DATA *mouse, int row,
                              int col);
/* the tracks selected (first..last), the lane at the screen's row r (-1
 * none) */
void daw_screen_arr_range(const SCREEN *screen, int *first, int *last);
void daw_screen_tracks_one(SCREEN *screen);
int daw_screen_track_selected(const SCREEN *screen, int i);
/* track i the one with the cursor, what's selected kept if it's among it
 * (a right click's menu acts on them all), else i alone */
void daw_screen_track_cursor(SCREEN *screen, int i);
void daw_screen_track_pick(SCREEN *screen, int i);
void daw_screen_track_extend(SCREEN *screen, int i);
int daw_screen_arr_lane_at(const SCREEN *screen, int row);
/* --- range_view.c: the time selection ----------------------------------- */
/* a ctrl+press on the lanes or the ruler starting one (1 taken); its
 * drag's motion and release; dropped (Esc, a click, an undo) */
int daw_screen_range_press(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                           int row, int col);
int daw_screen_range_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                          int row, int col);
void daw_screen_range_clear(SCREEN *screen);
/* whether tick of track (-1: any) is in the selection */
int daw_screen_range_has(const SCREEN *screen, int track, int64_t tick);
/* drawn: over the lanes' grid (rows of it); a ruler's column (its style
 * changed: 1) */
void daw_screen_range_lanes(const SCREEN *screen, GCELL *grid, int rows);
int daw_screen_range_ruler(const SCREEN *screen, int col, CTUI_CELL *style);
/* the ruler's menu's first items (tick: the click's; the selection then
 * every track's), how many; a lane's menu inside the selection */
int daw_screen_range_ruler_items(SCREEN *screen, CTUI_POPMENU_ITEM *items,
                                 int64_t tick);
void daw_screen_range_lane_menu(SCREEN *screen, int row, int col);
/* one of DAW_SCREEN_ARR_RANGE_* or _TIME_*; its keys while there's one
 * (1 taken) */
void daw_screen_range_act(SCREEN *screen, int act);
void daw_screen_range_time(SCREEN *screen, int act);
int daw_screen_range_key(SCREEN *screen,
                         const CTUI_KEYPRESS_EVENT_DATA *keypress);
/* the browser's file for the selection on `track`: where it goes (1),
 * then the clip made, cut to the selection's end (inside its command) */
int daw_screen_range_fill(SCREEN *screen, DAW_TRACK *track, int64_t *at);
void daw_screen_range_filled(SCREEN *screen, DAW_TRACK *track, DAW_CLIP *clip);
void daw_screen_range_board_free(SCREEN *screen);

/* --- arr_menu.c: the Arrangement's menus ---------------------------------- */
/* the "+ MIDI  + Audio  + Return" row after the last lane; a press on it
 * (1 if it was on the row) */
void daw_screen_arranger_plus(SCREEN *screen, CTUI_COMPOSITOR *comp);
int daw_screen_arranger_plus_click(SCREEN *screen, int row, int col);
/* a right click's: the menu of what's under it, selecting it first */
void daw_screen_arranger_menu(SCREEN *screen,
                              const CTUI_MOUSE_EVENT_DATA *mouse, int row,
                              int col);
/* the selected track's menu (a header's right click: the Mixer's strips
 * too), the menu inserting tracks (an empty part's) */
void daw_screen_track_menu(SCREEN *screen, int row, int col);
void daw_screen_tracks_menu(SCREEN *screen, int row, int col);
/* one of the Arrangement's menu actions (DAW_SCREEN_ARR_*) */
void daw_screen_arranger_act(SCREEN *screen, int act);
int daw_screen_arranger_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                             int row, int col);
/* the clip under the cursor on the selected track, NULL none */
DAW_CLIP *daw_screen_clip(SCREEN *screen);

/* --- clip_view.c -------------------------------------------------------- */
/* an audio clip (screen->roll_clip) in the part: drawn, its keys and mouse */
void daw_screen_clip_view(SCREEN *screen, CTUI_COMPOSITOR *comp);
int daw_screen_clip_key(SCREEN *screen,
                        const CTUI_KEYPRESS_EVENT_DATA *keypress);
int daw_screen_clip_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                          int row, int col);
/* the clip view's waveform rows (between its info row and its controls:
 * one row of them, or two when they don't fit; the picture's height) */
int daw_screen_clip_wave_h(const SCREEN *screen);
/* audio clip c's file cut to what it plays: a new file (samples/cropped
 * once the project's saved), the clip on it, sounding as it did; one
 * undo (the clip view's shift+C, the clip's menu) */
void daw_screen_clip_crop(SCREEN *screen, DAW_CLIP *clip);

/* --- roll_view.c, roll_edit.c: the piano roll ---------------------------- */
/* `clip` (the selected track's) in the part under the Arrangement, its
 * notes in view; the keys go there */
void daw_screen_roll_open(SCREEN *screen, DAW_CLIP *clip);
/* the clip shown still the selected track's (else the devices again):
 * each frame, before the clip's used */
void daw_screen_roll_check(SCREEN *screen);
void daw_screen_roll_view(SCREEN *screen, CTUI_COMPOSITOR *comp);
int daw_screen_roll_key(SCREEN *screen,
                        const CTUI_KEYPRESS_EVENT_DATA *keypress);
void daw_screen_step_note(SCREEN *screen, int on, uint8_t pitch,
                          float velocity);
/* a press or the wheel over the part, at the screen's (`row`, col); a note's
 * drag going on */
int daw_screen_roll_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                          int row, int col);
/* one of the roll's menu actions (DAW_SCREEN_ROLL_*) */
void daw_screen_roll_act(SCREEN *screen, int act);
void daw_screen_roll_free(SCREEN *screen);
int daw_screen_roll_vel_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                             int row);
int daw_screen_roll_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                         int row, int col);
/* roll_view.c and roll_edit.c: shared between the two -- the part's rows
 * (the ruler, the pitches, the velocities), the grid's first column on
 * the screen and its width, the grid; a tick (from the clip's start) on
 * the song's grid; the song's key while it has one, locked or not; a
 * pitch for a new note (itself, or the nearest in key when locked) */
int daw_screen_roll_rows(const SCREEN *screen);
/* --- roll_lane.c: the panel under the notes (m2) -- its rows (1 the
 * velocities'), drawn from row y; shift+E's next lane (past the last the
 * new-lane menu at row, col), the keys while it has them, a press in it
 * (gr its row, gc the grid's column) and the drag, the menu's lane, the
 * CC typed */
int daw_screen_roll_panel(const SCREEN *screen);
void daw_screen_roll_lane_draw(SCREEN *screen, CTUI_COMPOSITOR *comp, int y);
void daw_screen_roll_lane_next(SCREEN *screen, int dir, int row, int col);
int daw_screen_roll_lane_key(SCREEN *screen,
                             const CTUI_KEYPRESS_EVENT_DATA *keypress);
void daw_screen_roll_lane_press(SCREEN *screen,
                                const CTUI_MOUSE_EVENT_DATA *mouse,
                                int grid_row, int grid_col);
int daw_screen_roll_lane_drag(SCREEN *screen,
                              const CTUI_MOUSE_EVENT_DATA *mouse, int row,
                              int col);
void daw_screen_roll_lane_menu(SCREEN *screen, int row, int col);
void daw_screen_roll_lane_pick(SCREEN *screen, int act);
void daw_screen_roll_lane_typed(SCREEN *screen);
/* --- roll_sysex.c: the panel's SysEx lane (m5c) -- the same parts as
 * roll_lane.c's for it (that file hands them on); the menu of the SysEx
 * folder's files at row, col and the one picked (act DAW_SCREEN_ROLL_SYX
 * + k); a .syx's messages put in at the roll's cursor (the browser's send
 * box's c) */
int daw_screen_roll_sysex_on(const SCREEN *screen);
void daw_screen_roll_sysex_draw(SCREEN *screen, CTUI_COMPOSITOR *comp, int y);
int daw_screen_roll_sysex_key(SCREEN *screen,
                              const CTUI_KEYPRESS_EVENT_DATA *keypress);
void daw_screen_roll_sysex_press(SCREEN *screen,
                                 const CTUI_MOUSE_EVENT_DATA *mouse,
                                 int grid_col);
int daw_screen_roll_sysex_drag(SCREEN *screen,
                               const CTUI_MOUSE_EVENT_DATA *mouse, int col);
void daw_screen_roll_sysex_files(SCREEN *screen, int row, int col);
void daw_screen_roll_sysex_pick(SCREEN *screen, int act);
int daw_screen_roll_sysex_put(SCREEN *screen, const DAW_SYX *syx,
                              double gap_ms);
int daw_screen_roll_col(const SCREEN *screen);
int daw_screen_roll_w(const SCREEN *screen);
DAW_ARR_GRID daw_screen_roll_grid(const SCREEN *screen);
int64_t daw_screen_roll_snap(const SCREEN *screen, int64_t tick, int dir);
int64_t daw_screen_roll_step(const SCREEN *screen, int64_t tick, int dir);
int daw_screen_roll_keyed(const SCREEN *screen);
int daw_screen_roll_locked(const SCREEN *screen);
int daw_screen_roll_new_pitch(const SCREEN *screen, int pitch);

/* input_view.c: audio inputs (d4a) */
void daw_screen_sources(SCREEN *screen);
void daw_screen_patch(SCREEN *screen);
int daw_screen_armed(const SCREEN *screen);
int daw_screen_midi_rec(const SCREEN *screen, uint32_t id);
void daw_screen_input_row(SCREEN *screen, CTUI_COMPOSITOR *comp, int row,
                          int x0, int w, const DAW_TRACK *track,
                          const CTUI_CELL *style);
void daw_screen_arm(SCREEN *screen, int i, int several);
void daw_screen_monitor_next(SCREEN *screen, int i);
/* the project's Reduced Latency When Monitoring (d9c) switched: saved,
 * not an undo step, as arming */
void daw_screen_reduced_toggle(SCREEN *screen);

#endif
