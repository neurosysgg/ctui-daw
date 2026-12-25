#ifndef DAW_SCREEN_DEVICES_INTERNAL_H
#define DAW_SCREEN_DEVICES_INTERNAL_H

/* The device part's files' functions (chain_view.c, chain_menu.c,
 * param_view.c, lfo_view.c, fm_view.c, menus.c, mod_view.c, mod_menu.c,
 * conv_view.c, browser_view.c); screen_internal.h includes it. Only
 * src/ui/screen/ includes it. */

#include "screen_state_internal.h"

/* --- chain_view.c ------------------------------------------------------ */
void daw_screen_set_param(SCREEN *screen, int slot, float value);
/* a plugin's parameters (param_view.c): d's opened, drawn, its keys and
 * mouse while open (1 taken) */
void daw_screen_params_open(SCREEN *screen, DAW_DEVICE *device);
void daw_screen_params_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                            int cols);
void daw_screen_params_key(SCREEN *screen,
                           const CTUI_KEYPRESS_EVENT_DATA *keypress);
int daw_screen_params_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                            int row, int col, int rows, int cols);
/* the plugin 'c' opens: the focused one, else the selected track's first */
DAW_DEVICE *daw_screen_params_target(SCREEN *screen);
/* d's own editor shown or closed ('e', its panel's ⧉) */
void daw_screen_plugin_editor(SCREEN *screen, DAW_DEVICE *device);
/* the helpers' news, the tick's: an editor's window closed */
void daw_screen_plugin_events(SCREEN *screen);
/* a latency (frames) as " 3.0 ms " (d9c): the device titles', the Mixer's */
void daw_screen_ms_text(const SCREEN *screen, int64_t frames, char *buf,
                        size_t cap);
/* d's plugin started again from its last state (crashed, hung: 'C', a
 * click on its panel's "crashed") */
void daw_screen_plugin_restart(SCREEN *screen, DAW_DEVICE *device);
/* what a plugin's panel says in its top edge: its latency, or that it
 * crashed or didn't load (into buf, "" nothing); its status */
DAW_PLUGIN_STATUS daw_screen_plugin_status(SCREEN *screen,
                                           const DAW_DEVICE *device, char *buf,
                                           size_t cap);
/* parameter param of `device` moved by hand wherever it's shown (a knob, a
 * plugin's list): an undo step, the lane, the engine told */
void daw_screen_device_param(SCREEN *screen, DAW_DEVICE *device, uint32_t param,
                             float value);
/* d's parameter i at `value` as text: a plugin's in its own words (asked over
 * its socket, kept per value), the rest by their type's */
void daw_screen_param_text(const SCREEN *screen, const DAW_DEVICE *device,
                           uint32_t i, float value, char *buf, size_t cap);
/* text read back as parameter i's value, the plugin's way first */
int daw_screen_param_parse(const SCREEN *screen, const DAW_DEVICE *device,
                           uint32_t i, const char *text, float *values);
const DAW_PARAM_INFO *daw_screen_slot_info(const SCREEN *screen, int slot,
                                           DAW_DEVICE **device);
float daw_screen_slot_value(const SCREEN *screen, int slot);
void daw_screen_chain_view(SCREEN *screen, CTUI_COMPOSITOR *comp);
void daw_screen_picker_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                            int cols);
void daw_screen_move_focus(SCREEN *screen, int dir);
void daw_screen_step_focus(SCREEN *screen, int dir, int fine, int big);
void daw_screen_begin_typing(SCREEN *screen);
void daw_screen_bypass(SCREEN *screen, DAW_DEVICE *device);
/* the focused knob's device (what takes screen->focus as its slot) */
DAW_DEVICE *daw_screen_focused(SCREEN *screen);
/* the device what acts on a whole one takes -- loads, moves, x, b --: the
 * focused knob's, else the one clicked (dev_sel); NULL none */
DAW_DEVICE *daw_screen_selected(SCREEN *screen);
/* `device` selected: a knob of its own focused stays, another's is let go */
void daw_screen_select_device(SCREEN *screen, const DAW_DEVICE *device);
void daw_screen_remove_focused(SCREEN *screen);
void daw_screen_route_next(SCREEN *screen, int tap);
/* d's sidechain from track id (0 none), or the reason it can't (a loop)
 * on the line; an undo step */
void daw_screen_route_set(SCREEN *screen, DAW_DEVICE *device, uint32_t id);
void daw_screen_picker_key(SCREEN *screen,
                           const CTUI_KEYPRESS_EVENT_DATA *keypress);
/* 'a': the effects; the instruments first on a track without one */
void daw_screen_open_picker(SCREEN *screen);
/* type after device `after` in its chain (NULL: the track's end) -- into
 * the shown chain of a rack `after` is when it's empty --; an instrument
 * at the head of the track's (after its MIDI effects), a MIDI effect where
 * daw_screen_midi_place says; never an audio device into a MIDI Effect
 * Rack's chain */
void daw_screen_add_device(SCREEN *screen, const DAW_DEVICE_TYPE *type,
                           int instrument, DAW_DEVICE *after);
/* where a MIDI effect goes (d11): after `device` if it's one, else ahead of the
 * instrument in `device`'s chain if that plays notes, else in t's (a MIDI
 * track's); the chain and *at, NULL nowhere */
DAW_CHAIN *daw_screen_midi_place(SCREEN *screen, DAW_TRACK *track,
                                 DAW_DEVICE *device, size_t *at);
/* `device` folded to its title (group -1) or its group folded, or back: the
 * view's, no undo step */
void daw_screen_fold(SCREEN *screen, DAW_DEVICE *device, int group);
/* a rack's chain list (knobs 0) or its own knobs (1) shown or hidden */
void daw_screen_rack_view(SCREEN *screen, DAW_DEVICE *rack, int knobs);
/* the add menu at (row, col) for rack's empty shown chain: into it */
void daw_screen_add_menu_in(SCREEN *screen, DAW_DEVICE *rack, int row, int col);
/* a rack's chains (d10d): one added at its end, named for the part of
 * the rack's split it takes, and shown; the shown one taken out; an
 * effect rack's split set (chains added up to what it splits into) */
void daw_screen_chain_add(SCREEN *screen, DAW_DEVICE *rack);
void daw_screen_chain_remove(SCREEN *screen, DAW_DEVICE *rack);
void daw_screen_split(SCREEN *screen, DAW_DEVICE *rack, int mode);
/* the devices' menus: a panel's (`device`), or the empty part's (`device`
 * NULL) */
void daw_screen_device_menu(SCREEN *screen, DAW_DEVICE *device, int row,
                            int col);
void daw_screen_device_act(SCREEN *screen, DAW_DEVICE *device, int act);
/* the types to add, a menu at (row, col): at the track's end */
void daw_screen_add_menu(SCREEN *screen, int row, int col);
/* the picker's box (a): the mouse */
void daw_screen_picker_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                             int rows, int cols);
/* whether t's name is the one a new track got ("3 MIDI"): what a device
 * loaded onto it renames */
int daw_screen_default_name(const DAW_TRACK *track);
void daw_screen_group_focused(SCREEN *screen);
void daw_screen_macro_key(SCREEN *screen, uint32_t count);
/* a drum rack's return (d5b): made at the end of the one the keys are
 * about (ctrl+alt+T), the one shown deleted (ctrl+Del) */
void daw_screen_rack_return_new(SCREEN *screen);
void daw_screen_rack_return_delete(SCREEN *screen);
void daw_screen_learn_toggle(SCREEN *screen);
void daw_screen_learn_event(SCREEN *screen, const DAW_MIDI_EVENT *event);
void daw_screen_learn_forget(SCREEN *screen);
void daw_screen_begin_range(SCREEN *screen);
void daw_screen_range_set(SCREEN *screen, const char *text);
void daw_screen_begin_preset(SCREEN *screen);
void daw_screen_save_preset(SCREEN *screen, const char *name);
/* browser_view.c, for library_view.c */
const char *daw_screen_base_name(const char *path);
void daw_screen_load_preset(SCREEN *screen, const char *path);
DAW_TRACK *daw_screen_add_track(SCREEN *screen, const char *name, int *reused);
void daw_screen_took(SCREEN *screen, DAW_TRACK *track);
/* library_view.c: a track preset's tracks added (text the file at path);
 * its devices into the selected track instead (after the device in
 * focus); path inside a project brought in */
void daw_screen_load_track_preset(SCREEN *screen, const char *path,
                                  const char *text);
void daw_screen_load_track_preset_into(SCREEN *screen, const char *path,
                                       const char *text);
void daw_screen_load_inside(SCREEN *screen, const char *path);
void daw_screen_library_scan(SCREEN *screen);
void daw_screen_library_open(SCREEN *screen);
void daw_screen_library_run(SCREEN *screen, const DAW_LIB_CANDIDATE *candidate);
/* the Library place's: the candidate under the cursor saved as a preset
 * (its name asked), the scan let go */
void daw_screen_library_ask(SCREEN *screen);
void daw_screen_library_save(SCREEN *screen, const char *name);
void daw_screen_library_free(SCREEN *screen);
void daw_screen_drag_to(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse);
/* a handle pressed (screen->drag_slot): put at the pointer, or a node grabbed
 * where it's pressed (the drag keeping it as far off the pointer) */
void daw_screen_handle_press(SCREEN *screen,
                             const CTUI_MOUSE_EVENT_DATA *mouse);
/* the chain area's cell (`row`, col) on the screen (0 outside it), and text
 * there cut at its right edge (centred with centre) */
int daw_screen_area_cell(const SCREEN *screen, int row, int col, int *sr,
                         int *screen_col);
/* whether any of cols x rows cells from the area's (`row`, col) is in it; a
 * picture there (image id, 0 none) put as far as it's in the area -- its
 * cells cropped as text is, a side scrolled off included -- 1 when some of
 * it was; the look's control ctl drawn so (0: none of it, or not drawn
 * here: the caller's text) */
int daw_screen_area_any(const SCREEN *screen, int row, int col, int cols,
                        int rows);
int daw_screen_area_pic(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                        unsigned id, int cols, int rows);
int daw_screen_area_drawn(SCREEN *screen, CTUI_COMPOSITOR *comp, int row,
                          int col, const CTUI_LOOK_CONTROL *control, int cols,
                          int rows);
void daw_screen_area_text(SCREEN *screen, CTUI_COMPOSITOR *comp, int row,
                          int col, const char *str, int width,
                          const CTUI_CELL *style, int centre);

/* chain_view.c and chain_menu.c: shared between the two */
int daw_screen_pick_box(SCREEN *screen, int rows, int cols, int *x0, int *y0,
                        int *w, int *h);
void daw_screen_pick_add(SCREEN *screen, size_t idx);
int daw_screen_pick_menu(SCREEN *screen, CTUI_POPMENU_ITEM *top);
/* --- lfo_view.c: an LFO's editor in the part --------------------------- */
/* d's source view `value` (an LFO drawn by points) in the part; each frame its
 * device still there (else the devices again) */
void daw_screen_lfo_open(SCREEN *screen, const DAW_DEVICE *device, int value);
void daw_screen_lfo_check(SCREEN *screen);
/* 'e': the editor of the LFO whose knob has the focus */
void daw_screen_lfo_open_focused(SCREEN *screen);
void daw_screen_lfo_view(SCREEN *screen, CTUI_COMPOSITOR *comp);
int daw_screen_lfo_key(SCREEN *screen,
                       const CTUI_KEYPRESS_EVENT_DATA *keypress);
/* a press or the wheel over the part (the screen's `row`, col); a drag's on */
int daw_screen_lfo_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                         int row, int col);
int daw_screen_lfo_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                        int row, int col);
/* its points from a list shape (sine .. random; -1 none), a command */
void daw_screen_lfo_shape(SCREEN *screen, int shape);
void daw_screen_lfo_menu(SCREEN *screen, int row, int col);
/* an editor's edit of d's parameters: a command (merge: a drag's moves
 * joined), the parameters kept; done, what changed sent live */
void daw_screen_params_begin(SCREEN *screen, DAW_DEVICE *device,
                             const char *label, uint64_t merge);
void daw_screen_params_end(SCREEN *screen, DAW_DEVICE *device);

/* --- fm_view.c: FM's own view in the part (d8d) ------------------------- */
/* d's view, target picked (fmedit.h's; -1 the one it had), part the keys
 * move; each frame its device still there (else the devices again) */
void daw_screen_fm_open(SCREEN *screen, const DAW_DEVICE *device, int target,
                        int part);
void daw_screen_fm_check(SCREEN *screen);
/* 'e' on one of FM's knobs: its view, what the knob is part of picked */
void daw_screen_fm_open_focused(SCREEN *screen);
void daw_screen_fm_view(SCREEN *screen, CTUI_COMPOSITOR *comp);
int daw_screen_fm_key(SCREEN *screen, const CTUI_KEYPRESS_EVENT_DATA *keypress);
/* a press or the wheel over the part (the screen's `row`, col); a drag's on */
int daw_screen_fm_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                        int row, int col);
int daw_screen_fm_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                       int row, int col);
void daw_screen_fm_menu(SCREEN *screen, int row, int col);
/* one of its menu's actions (DAW_SCREEN_ACT_FM_*) */
void daw_screen_fm_act(SCREEN *screen, int act, int arg);
/* a type's picture on its panel (layout.h's views[`idx`], pic >= 0), and its
 * click: the view, what it shows picked */
void daw_screen_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                        int idx);
void daw_screen_picture_open(SCREEN *screen, int panel, int pic);
/* monitor_view.c */
void daw_screen_monitor_picture(SCREEN *screen, CTUI_COMPOSITOR *comp,
                                int panel, int idx);
void daw_screen_monitor_click(SCREEN *screen, const DAW_DEVICE *device);
void daw_screen_monitors_free(SCREEN *screen);
/* d's instance, in the plan or the one ahead of it; NULL none */
const void *daw_screen_instance(SCREEN *screen, const DAW_DEVICE *device);
/* bands_view.c: a multiband's band display (ui/bands.h), its handles too */
void daw_screen_bands_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                              int idx);
/* their images' buffers and files let go (the run's end) */
void daw_screen_bands_free(SCREEN *screen);
/* a picture's pixels as a kitty image (bands_view.c): im's buffer for w x
 * rows cells from the area's (row, x0), *cell_w x *cell_h px a cell (NULL: no
 * images, or none of it in the area); then put there, its file name's part
 * name (two files it flips between: kitty maybe still reading the last),
 * 1 shown; and let go, its files gone */
unsigned char *daw_screen_img_pixels(SCREEN *screen, DAW_SCREEN_BAND_IMG *image,
                                     int row, int x0, int w, int rows,
                                     int *cell_w, int *cell_h);
int daw_screen_img_put(SCREEN *screen, CTUI_COMPOSITOR *comp,
                       DAW_SCREEN_BAND_IMG *image, const char *name, int row,
                       int x0, int w, int rows);
void daw_screen_img_drop(DAW_SCREEN_BAND_IMG *image, const char *name);
/* 1 when key (everything the picture is drawn from, its size included) is
 * what `image` last showed: put it again without painting it; else key kept
 * for the paint that follows */
int daw_screen_img_same(DAW_SCREEN_BAND_IMG *image, uint64_t key);
/* curve_view.c: an EQ's curve (ui/curve.h), its nodes too */
void daw_screen_curve_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                              int idx);
void daw_screen_curve_free(SCREEN *screen);
/* transfer_view.c: a dynamics device's transfer curve (ui/transfer.h), its
 * handles and its meter too */
void daw_screen_transfer_picture(SCREEN *screen, CTUI_COMPOSITOR *comp,
                                 int panel, int idx);
void daw_screen_transfer_free(SCREEN *screen);
/* bars_view.c: a graphic EQ's bars (ui/bars.h); a click on picture pic of
 * panel at (row, col) of the layout: a tab picking its curve (1: its) */
void daw_screen_bars_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                             int idx);
int daw_screen_bars_click(SCREEN *screen, int panel, int pic, int row, int col);
void daw_screen_bars_free(SCREEN *screen);
/* fbank_view.c: a vocoder's filterbank (ui/filterbank.h), live */
void daw_screen_fbank_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                              int idx);
void daw_screen_fbank_free(SCREEN *screen);
/* shaper_view.c: a saturator's curve (ui/shaper.h), its input live */
void daw_screen_shaper_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                               int idx);
void daw_screen_shaper_free(SCREEN *screen);
/* levels_view.c: a gain tool's levels (ui/levels.h), live */
void daw_screen_levels_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                               int idx);
void daw_screen_levels_free(SCREEN *screen);
/* onset_view.c: a transient shaper's hit shaped (ui/onset.h), its gain
 * live */
void daw_screen_onset_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                              int idx);
void daw_screen_onset_free(SCREEN *screen);
/* taps_view.c: a delay's repeats (ui/taps.h) */
void daw_screen_taps_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                             int idx);
void daw_screen_taps_free(SCREEN *screen);
/* decay_view.c: a reverb's decay (ui/decay.h) */
void daw_screen_decay_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                              int idx);
void daw_screen_decay_free(SCREEN *screen);
/* widths_view.c: a stereo imager's bands (ui/widths.h) */
void daw_screen_widths_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                               int idx);
void daw_screen_widths_free(SCREEN *screen);
/* response_view.c: a device's frequency response (ui/response.h) */
void daw_screen_response_picture(SCREEN *screen, CTUI_COMPOSITOR *comp,
                                 int panel, int idx);
void daw_screen_response_free(SCREEN *screen);
/* steps_view.c: an arpeggiator's pattern (ui/steps.h) */
void daw_screen_steps_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                              int idx);
void daw_screen_steps_free(SCREEN *screen);

/* --- menus.c: the right-click menus (refinements round 2), the grid, the
 * tempo and meter, the song's key ----------------------------------- */

/* the grid's items for view (0 the Arrangement, 1 the roll) into sub
 * (64 room): how many */
int daw_screen_grid_items(SCREEN *screen, int view, CTUI_POPMENU_ITEM *sub);
/* the key's items (its root and scale as submenus, lock, fit) into sub;
 * how many */
int daw_screen_key_items(SCREEN *screen, CTUI_POPMENU_ITEM *sub, int fit);
/* view's grid set (ctrl+1 narrower, ctrl+2 wider, ctrl+3 triplets,
 * ctrl+4 snap, ctrl+5 fixed <-> adaptive): 1 when `keypress` is one of those */
int daw_screen_grid_key(SCREEN *screen, int view,
                        const CTUI_KEYPRESS_EVENT_DATA *keypress);
DAW_ARR_GRIDSET *daw_screen_gridset(SCREEN *screen, int view);
/* whether a drag lands on the grid (snap on, alt the other way) */
int daw_screen_snaps(SCREEN *screen, int view, unsigned mods);
/* the tempo segment from tick (one made there if none starts there) set
 * to bpm (thousandths; 0 kept) and the meter (beats 0: kept), an undo
 * step (merged while merge is the same, 0 none); 0 if nothing changed */
int daw_screen_tempo_set(SCREEN *screen, int64_t tick, uint32_t bpm_milli,
                         uint32_t beats, uint32_t unit, uint64_t merge);
/* the tempo / meter prompt (T, a click on the transport's tempo): where
 * the playhead is, or from bar `at` (at >= 0) */
void daw_screen_tempo_prompt(SCREEN *screen, int64_t at);
void daw_screen_tempo_typed(SCREEN *screen);
/* the transport bar's tempo, meter and key: a press, the wheel, a
 * right click (1 if it took it); a tempo drag's moves and release */
int daw_screen_transport_mouse(SCREEN *screen,
                               const CTUI_MOUSE_EVENT_DATA *mouse, int col);
int daw_screen_tempo_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse);
/* the menus at the screen's (row, col): the ruler's at tick, the tempo's,
 * the key's */
void daw_screen_ruler_menu(SCREEN *screen, int64_t tick, int row, int col);
void daw_screen_tempo_menu(SCREEN *screen, int row, int col);
void daw_screen_key_menu(SCREEN *screen, int row, int col);
/* a menu item of these: 1 if it was one */
int daw_screen_menus_do(SCREEN *screen, const CTUI_POPMENU_ITEM *items);
/* the menu opened with `count` of screen->menu_items at (row, col) */
void daw_screen_menu_show(SCREEN *screen, int count, int row, int col);
/* a label kept while the menu is open (printf) */
const char *daw_screen_menu_text(SCREEN *screen, const char *fmt, ...);

/* --- mod_view.c: a device's modulation matrix ----------------------------- */
/* the sources' views and the matrix's headings; a matrix row's part */
void daw_screen_mod_views(SCREEN *screen, CTUI_COMPOSITOR *comp);
void daw_screen_mod_part(SCREEN *screen, CTUI_COMPOSITOR *comp, int i);
/* the sweep knob slot i's rows give it around norm (0..1000, lo == hi
 * none); the lane moving it (with points), NULL none */
void daw_screen_knob_sweep(SCREEN *screen, int i, double norm, int *lo,
                           int *hi);
/* where a rack's modulators have knob slot i now (0..1000, the playing
 * plan's): 1, or 0 none (not modulated, not playing yet) */
int daw_screen_knob_now(SCREEN *screen, int i, int *at);
const DAW_ENVELOPE *daw_screen_slot_env(SCREEN *screen, int slot);
/* a source's view pressed: dragged then; its motion and release (r, col
 * the screen's); whether slot i takes the source dragged (lit) */
void daw_screen_mod_drag_start(SCREEN *screen, int panel, int value, int row,
                               int col);
int daw_screen_mod_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                        int row, int col);
int daw_screen_mod_target(const SCREEN *screen, int i);
void daw_screen_mod_ghost(SCREEN *screen, CTUI_COMPOSITOR *comp);
/* mod_view.c and mod_menu.c: the rack's modulator `idx` onto `device`'s knob
 * param, a command (d13b); the rows' parameters that moved sent live (a row's
 * three); source src of `device` onto its knob param, a command */
void daw_screen_mod_rack_route(SCREEN *screen, DAW_DEVICE *rack, int idx,
                               DAW_DEVICE *device, uint32_t param);
void daw_screen_mod_send_row(SCREEN *screen, DAW_DEVICE *device, int row);
void daw_screen_modulate(SCREEN *screen, DAW_DEVICE *device, int src,
                         uint32_t param);

/* --- mod_menu.c: the knobs' menu ------------------------------------------ */
/* a rack's modulator's menu (its kind, taking it out) at the screen's
 * (row, col); add: the "+ Mod" cell's (LFO, random) for modulator `idx` */
void daw_screen_rack_mod_menu(SCREEN *screen, int panel, int idx, int add,
                              int row, int col);
/* alt+press on the focused knob slot: its route's depth dragged (the
 * one picked from its menu last, else its innermost rack's first) --
 * 0 when no route is on it; the drag's moves, one undo step */
int daw_screen_depth_drag_start(SCREEN *screen,
                                const CTUI_MOUSE_EVENT_DATA *mouse);
void daw_screen_depth_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse);
/* the depth typed for mroute's route (Enter) */
void daw_screen_depth_typed(SCREEN *screen);
/* slot's menu at the screen's (row, col) -- a right click's, a matrix
 * part's list on a click -- or the focused one's by key, under it */
void daw_screen_menu_open(SCREEN *screen, int slot, int row, int col);
void daw_screen_menu_key_open(SCREEN *screen);
/* while it's open: the keys and the mouse its (1), drawn over all */
int daw_screen_menu_key(SCREEN *screen,
                        const CTUI_KEYPRESS_EVENT_DATA *keypress);
int daw_screen_menu_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse);
void daw_screen_menu_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                          int cols);
void daw_screen_menu_style(SCREEN *screen);

/* --- conv_view.c (d12) -------------------------------------------------- */
void daw_screen_ir_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                           int idx);
void daw_screen_grain_picture(SCREEN *screen, CTUI_COMPOSITOR *comp, int panel,
                              int idx);
void daw_screen_grain_browse(SCREEN *screen, const DAW_DEVICE *device);
/* the browser at the Impulses folder, d's response picked in it */
void daw_screen_ir_browse(SCREEN *screen, const DAW_DEVICE *device);

/* --- browser_view.c ---------------------------------------------------- */
int daw_screen_browser_rows(int rows);
void daw_screen_browser_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows);
void daw_screen_load_path(SCREEN *screen, const char *path, int folder);
int daw_screen_browser_key(SCREEN *screen,
                           const CTUI_KEYPRESS_EVENT_DATA *keypress, int rows);
void daw_screen_browser_places(DAW_BROWSER *browser);

#endif
