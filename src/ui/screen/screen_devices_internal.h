#ifndef DAW_SCREEN_DEVICES_INTERNAL_H
#define DAW_SCREEN_DEVICES_INTERNAL_H

/* The device part's files' functions (chain_view.c, chain_menu.c,
 * param_view.c, lfo_view.c, fm_view.c, menus.c, mod_view.c, mod_menu.c,
 * conv_view.c, browser_view.c); screen_internal.h includes it. Only
 * src/ui/screen/ includes it. */

#include "screen_state_internal.h"

/* --- chain_view.c ------------------------------------------------------ */
void daw_screen_set_param(SCREEN *s, int slot, float v);
/* a plugin's parameters (param_view.c): d's opened, drawn, its keys and
 * mouse while open (1 taken) */
void daw_screen_params_open(SCREEN *s, DAW_DEVICE *d);
void daw_screen_params_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols);
void daw_screen_params_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k);
int daw_screen_params_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                            int col, int rows, int cols);
/* the plugin 'c' opens: the focused one, else the selected track's first */
DAW_DEVICE *daw_screen_params_target(SCREEN *s);
/* d's own editor shown or closed ('e', its panel's ⧉) */
void daw_screen_plugin_editor(SCREEN *s, DAW_DEVICE *d);
/* the helpers' news, the tick's: an editor's window closed */
void daw_screen_plugin_events(SCREEN *s);
/* a latency (frames) as " 3.0 ms " (d9c): the device titles', the Mixer's */
void daw_screen_ms_text(const SCREEN *s, int64_t frames, char *buf, size_t cap);
/* d's plugin started again from its last state (crashed, hung: 'C', a
 * click on its panel's "crashed") */
void daw_screen_plugin_restart(SCREEN *s, DAW_DEVICE *d);
/* what a plugin's panel says in its top edge: its latency, or that it
 * crashed or didn't load (into buf, "" nothing); its status */
DAW_PLUGIN_STATUS daw_screen_plugin_status(SCREEN *s, const DAW_DEVICE *d,
                                           char *buf, size_t cap);
/* parameter param of d moved by hand wherever it's shown (a knob, a
 * plugin's list): an undo step, the lane, the engine told */
void daw_screen_device_param(SCREEN *s, DAW_DEVICE *d, uint32_t param, float v);
/* d's parameter i at v as text: a plugin's in its own words (asked over
 * its socket, kept per value), the rest by their type's */
void daw_screen_param_text(const SCREEN *s, const DAW_DEVICE *d, uint32_t i,
                           float v, char *buf, size_t cap);
/* text read back as parameter i's value, the plugin's way first */
int daw_screen_param_parse(const SCREEN *s, const DAW_DEVICE *d, uint32_t i,
                           const char *text, float *v);
const DAW_PARAM_INFO *daw_screen_slot_info(const SCREEN *s, int slot,
                                           DAW_DEVICE **dev);
float daw_screen_slot_value(const SCREEN *s, int slot);
void daw_screen_chain_view(SCREEN *s, CTUI_COMPOSITOR *c);
void daw_screen_picker_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols);
void daw_screen_move_focus(SCREEN *s, int dir);
void daw_screen_step_focus(SCREEN *s, int dir, int fine, int big);
void daw_screen_begin_typing(SCREEN *s);
void daw_screen_bypass(SCREEN *s, DAW_DEVICE *d);
/* the focused knob's device (what takes s->focus as its slot) */
DAW_DEVICE *daw_screen_focused(SCREEN *s);
/* the device what acts on a whole one takes -- loads, moves, x, b --: the
 * focused knob's, else the one clicked (dev_sel); NULL none */
DAW_DEVICE *daw_screen_selected(SCREEN *s);
/* d selected: a knob of its own focused stays, another's is let go */
void daw_screen_select_device(SCREEN *s, const DAW_DEVICE *d);
void daw_screen_remove_focused(SCREEN *s);
void daw_screen_route_next(SCREEN *s, int tap);
/* d's sidechain from track id (0 none), or the reason it can't (a loop)
 * on the line; an undo step */
void daw_screen_route_set(SCREEN *s, DAW_DEVICE *d, uint32_t id);
void daw_screen_picker_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k);
/* 'a': the effects; the instruments first on a track without one */
void daw_screen_open_picker(SCREEN *s);
/* type after device `after` in its chain (NULL: the track's end) -- into
 * the shown chain of a rack `after` is when it's empty --; an instrument
 * at the head of the track's (after its MIDI effects), a MIDI effect where
 * daw_screen_midi_place says; never an audio device into a MIDI Effect
 * Rack's chain */
void daw_screen_add_device(SCREEN *s, const DAW_DEVICE_TYPE *type,
                           int instrument, DAW_DEVICE *after);
/* where a MIDI effect goes (d11): after f if it's one, else ahead of the
 * instrument in f's chain if that plays notes, else in t's (a MIDI
 * track's); the chain and *at, NULL nowhere */
DAW_CHAIN *daw_screen_midi_place(SCREEN *s, DAW_TRACK *t, DAW_DEVICE *f,
                                 size_t *at);
/* d folded to its title (group -1) or its group folded, or back: the
 * view's, no undo step */
void daw_screen_fold(SCREEN *s, DAW_DEVICE *d, int group);
/* a rack's chain list (knobs 0) or its own knobs (1) shown or hidden */
void daw_screen_rack_view(SCREEN *s, DAW_DEVICE *rack, int knobs);
/* the add menu at (row, col) for rack's empty shown chain: into it */
void daw_screen_add_menu_in(SCREEN *s, DAW_DEVICE *rack, int row, int col);
/* a rack's chains (d10d): one added at its end, named for the part of
 * the rack's split it takes, and shown; the shown one taken out; an
 * effect rack's split set (chains added up to what it splits into) */
void daw_screen_chain_add(SCREEN *s, DAW_DEVICE *rack);
void daw_screen_chain_remove(SCREEN *s, DAW_DEVICE *rack);
void daw_screen_split(SCREEN *s, DAW_DEVICE *rack, int mode);
/* the devices' menus: a panel's (dev), or the empty part's (dev NULL) */
void daw_screen_device_menu(SCREEN *s, DAW_DEVICE *dev, int row, int col);
void daw_screen_device_act(SCREEN *s, DAW_DEVICE *dev, int act);
/* the types to add, a menu at (row, col): at the track's end */
void daw_screen_add_menu(SCREEN *s, int row, int col);
/* the picker's box (a): the mouse */
void daw_screen_picker_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                             int rows, int cols);
/* whether t's name is the one a new track got ("3 MIDI"): what a device
 * loaded onto it renames */
int daw_screen_default_name(const DAW_TRACK *t);
void daw_screen_group_focused(SCREEN *s);
void daw_screen_macro_key(SCREEN *s, uint32_t m);
/* a drum rack's return (d5b): made at the end of the one the keys are
 * about (ctrl+alt+T), the one shown deleted (ctrl+Del) */
void daw_screen_rack_return_new(SCREEN *s);
void daw_screen_rack_return_delete(SCREEN *s);
void daw_screen_learn_toggle(SCREEN *s);
void daw_screen_learn_event(SCREEN *s, const DAW_MIDI_EVENT *ev);
void daw_screen_learn_forget(SCREEN *s);
void daw_screen_begin_range(SCREEN *s);
void daw_screen_range_set(SCREEN *s, const char *text);
void daw_screen_begin_preset(SCREEN *s);
void daw_screen_save_preset(SCREEN *s, const char *name);
/* browser_view.c, for library_view.c */
const char *daw_screen_base_name(const char *path);
void daw_screen_load_preset(SCREEN *s, const char *path);
DAW_TRACK *daw_screen_add_track(SCREEN *s, const char *name, int *reused);
void daw_screen_took(SCREEN *s, DAW_TRACK *t);
/* library_view.c: a track preset's tracks added (text the file at path);
 * its devices into the selected track instead (after the device in
 * focus); path inside a project brought in */
void daw_screen_load_track_preset(SCREEN *s, const char *path,
                                  const char *text);
void daw_screen_load_track_preset_into(SCREEN *s, const char *path,
                                       const char *text);
void daw_screen_load_inside(SCREEN *s, const char *path);
void daw_screen_library_scan(SCREEN *s);
void daw_screen_library_open(SCREEN *s);
void daw_screen_library_run(SCREEN *s, const DAW_LIB_CANDIDATE *c);
/* the Library place's: the candidate under the cursor saved as a preset
 * (its name asked), the scan let go */
void daw_screen_library_ask(SCREEN *s);
void daw_screen_library_save(SCREEN *s, const char *name);
void daw_screen_library_free(SCREEN *s);
void daw_screen_drag_to(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m);
/* a handle pressed (s->drag_slot): put at the pointer, or a node grabbed
 * where it's pressed (the drag keeping it as far off the pointer) */
void daw_screen_handle_press(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m);
/* the chain area's cell (r, col) on the screen (0 outside it), and text
 * there cut at its right edge (centred with centre) */
int daw_screen_area_cell(const SCREEN *s, int r, int col, int *sr, int *sc);
/* whether any of cols x rows cells from the area's (r, col) is in it; a
 * picture there (image id, 0 none) put as far as it's in the area -- its
 * cells cropped as text is, a side scrolled off included -- 1 when some of
 * it was; the look's control ctl drawn so (0: none of it, or not drawn
 * here: the caller's text) */
int daw_screen_area_any(const SCREEN *s, int r, int col, int cols, int rows);
int daw_screen_area_pic(SCREEN *s, CTUI_COMPOSITOR *c, int r, int col,
                        unsigned id, int cols, int rows);
int daw_screen_area_drawn(SCREEN *s, CTUI_COMPOSITOR *c, int r, int col,
                          const CTUI_LOOK_CONTROL *ctl, int cols, int rows);
void daw_screen_area_text(SCREEN *s, CTUI_COMPOSITOR *c, int r, int col,
                          const char *str, int width, const CTUI_CELL *st,
                          int centre);

/* chain_view.c and chain_menu.c: shared between the two */
int daw_screen_pick_box(SCREEN *s, int rows, int cols, int *x0, int *y0, int *w,
                        int *h);
void daw_screen_pick_add(SCREEN *s, size_t k);
int daw_screen_pick_menu(SCREEN *s, CTUI_POPMENU_ITEM *top);
/* --- lfo_view.c: an LFO's editor in the part --------------------------- */
/* d's source view v (an LFO drawn by points) in the part; each frame its
 * device still there (else the devices again) */
void daw_screen_lfo_open(SCREEN *s, const DAW_DEVICE *d, int v);
void daw_screen_lfo_check(SCREEN *s);
/* 'e': the editor of the LFO whose knob has the focus */
void daw_screen_lfo_open_focused(SCREEN *s);
void daw_screen_lfo_view(SCREEN *s, CTUI_COMPOSITOR *c);
int daw_screen_lfo_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k);
/* a press or the wheel over the part (the screen's r, col); a drag's on */
int daw_screen_lfo_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                         int col);
int daw_screen_lfo_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                        int col);
/* its points from a list shape (sine .. random; -1 none), a command */
void daw_screen_lfo_shape(SCREEN *s, int shape);
void daw_screen_lfo_menu(SCREEN *s, int row, int col);
/* an editor's edit of d's parameters: a command (merge: a drag's moves
 * joined), the parameters kept; done, what changed sent live */
void daw_screen_params_begin(SCREEN *s, DAW_DEVICE *d, const char *label,
                             uint64_t merge);
void daw_screen_params_end(SCREEN *s, DAW_DEVICE *d);

/* --- fm_view.c: FM's own view in the part (d8d) ------------------------- */
/* d's view, target picked (fmedit.h's; -1 the one it had), part the keys
 * move; each frame its device still there (else the devices again) */
void daw_screen_fm_open(SCREEN *s, const DAW_DEVICE *d, int target, int part);
void daw_screen_fm_check(SCREEN *s);
/* 'e' on one of FM's knobs: its view, what the knob is part of picked */
void daw_screen_fm_open_focused(SCREEN *s);
void daw_screen_fm_view(SCREEN *s, CTUI_COMPOSITOR *c);
int daw_screen_fm_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k);
/* a press or the wheel over the part (the screen's r, col); a drag's on */
int daw_screen_fm_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                        int col);
int daw_screen_fm_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                       int col);
void daw_screen_fm_menu(SCREEN *s, int row, int col);
/* one of its menu's actions (DAW_SCREEN_ACT_FM_*) */
void daw_screen_fm_act(SCREEN *s, int act, int arg);
/* a type's picture on its panel (layout.h's views[k], pic >= 0), and its
 * click: the view, what it shows picked */
void daw_screen_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k);
void daw_screen_picture_open(SCREEN *s, int panel, int pic);
/* monitor_view.c */
void daw_screen_monitor_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel,
                                int k);
void daw_screen_monitor_click(SCREEN *s, const DAW_DEVICE *d);
void daw_screen_monitors_free(SCREEN *s);
/* d's instance, in the plan or the one ahead of it; NULL none */
const void *daw_screen_instance(SCREEN *s, const DAW_DEVICE *d);
/* bands_view.c: a multiband's band display (ui/bands.h), its handles too */
void daw_screen_bands_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k);
/* their images' buffers and files let go (the run's end) */
void daw_screen_bands_free(SCREEN *s);
/* a picture's pixels as a kitty image (bands_view.c): im's buffer for w x
 * rows cells from the area's (row, x0), *cw x *ch px a cell (NULL: no
 * images, or none of it in the area); then put there, its file name's part
 * name (two files it flips between: kitty maybe still reading the last),
 * 1 shown; and let go, its files gone */
unsigned char *daw_screen_img_pixels(SCREEN *s, DAW_SCREEN_BAND_IMG *im,
                                     int row, int x0, int w, int rows, int *cw,
                                     int *ch);
int daw_screen_img_put(SCREEN *s, CTUI_COMPOSITOR *c, DAW_SCREEN_BAND_IMG *im,
                       const char *name, int row, int x0, int w, int rows);
void daw_screen_img_drop(DAW_SCREEN_BAND_IMG *im, const char *name);
/* 1 when key (everything the picture is drawn from, its size included) is
 * what im last showed: put it again without painting it; else key kept
 * for the paint that follows */
int daw_screen_img_same(DAW_SCREEN_BAND_IMG *im, uint64_t key);
/* curve_view.c: an EQ's curve (ui/curve.h), its nodes too */
void daw_screen_curve_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k);
void daw_screen_curve_free(SCREEN *s);
/* transfer_view.c: a dynamics device's transfer curve (ui/transfer.h), its
 * handles and its meter too */
void daw_screen_transfer_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel,
                                 int k);
void daw_screen_transfer_free(SCREEN *s);
/* bars_view.c: a graphic EQ's bars (ui/bars.h); a click on picture pic of
 * panel at (row, col) of the layout: a tab picking its curve (1: its) */
void daw_screen_bars_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k);
int daw_screen_bars_click(SCREEN *s, int panel, int pic, int row, int col);
void daw_screen_bars_free(SCREEN *s);
/* fbank_view.c: a vocoder's filterbank (ui/filterbank.h), live */
void daw_screen_fbank_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k);
void daw_screen_fbank_free(SCREEN *s);
/* shaper_view.c: a saturator's curve (ui/shaper.h), its input live */
void daw_screen_shaper_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k);
void daw_screen_shaper_free(SCREEN *s);
/* levels_view.c: a gain tool's levels (ui/levels.h), live */
void daw_screen_levels_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k);
void daw_screen_levels_free(SCREEN *s);
/* onset_view.c: a transient shaper's hit shaped (ui/onset.h), its gain
 * live */
void daw_screen_onset_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k);
void daw_screen_onset_free(SCREEN *s);
/* taps_view.c: a delay's repeats (ui/taps.h) */
void daw_screen_taps_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k);
void daw_screen_taps_free(SCREEN *s);
/* decay_view.c: a reverb's decay (ui/decay.h) */
void daw_screen_decay_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k);
void daw_screen_decay_free(SCREEN *s);
/* widths_view.c: a stereo imager's bands (ui/widths.h) */
void daw_screen_widths_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k);
void daw_screen_widths_free(SCREEN *s);
/* response_view.c: a device's frequency response (ui/response.h) */
void daw_screen_response_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel,
                                 int k);
void daw_screen_response_free(SCREEN *s);
/* steps_view.c: an arpeggiator's pattern (ui/steps.h) */
void daw_screen_steps_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k);
void daw_screen_steps_free(SCREEN *s);

/* --- menus.c: the right-click menus (refinements round 2), the grid, the
 * tempo and meter, the song's key ----------------------------------- */

/* the grid's items for view (0 the Arrangement, 1 the roll) into sub
 * (64 room): how many */
int daw_screen_grid_items(SCREEN *s, int view, CTUI_POPMENU_ITEM *sub);
/* the key's items (its root and scale as submenus, lock, fit) into sub;
 * how many */
int daw_screen_key_items(SCREEN *s, CTUI_POPMENU_ITEM *sub, int fit);
/* view's grid set (ctrl+1 narrower, ctrl+2 wider, ctrl+3 triplets,
 * ctrl+4 snap, ctrl+5 fixed <-> adaptive): 1 when k is one of those */
int daw_screen_grid_key(SCREEN *s, int view, const CTUI_KEYPRESS_EVENT_DATA *k);
DAW_ARR_GRIDSET *daw_screen_gridset(SCREEN *s, int view);
/* whether a drag lands on the grid (snap on, alt the other way) */
int daw_screen_snaps(SCREEN *s, int view, unsigned mods);
/* the tempo segment from tick (one made there if none starts there) set
 * to bpm (thousandths; 0 kept) and the meter (beats 0: kept), an undo
 * step (merged while merge is the same, 0 none); 0 if nothing changed */
int daw_screen_tempo_set(SCREEN *s, int64_t tick, uint32_t bpm_milli,
                         uint32_t beats, uint32_t unit, uint64_t merge);
/* the tempo / meter prompt (T, a click on the transport's tempo): where
 * the playhead is, or from bar `at` (at >= 0) */
void daw_screen_tempo_prompt(SCREEN *s, int64_t at);
void daw_screen_tempo_typed(SCREEN *s);
/* the transport bar's tempo, meter and key: a press, the wheel, a
 * right click (1 if it took it); a tempo drag's moves and release */
int daw_screen_transport_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m,
                               int col);
int daw_screen_tempo_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m);
/* the menus at the screen's (row, col): the ruler's at tick, the tempo's,
 * the key's */
void daw_screen_ruler_menu(SCREEN *s, int64_t tick, int row, int col);
void daw_screen_tempo_menu(SCREEN *s, int row, int col);
void daw_screen_key_menu(SCREEN *s, int row, int col);
/* a menu item of these: 1 if it was one */
int daw_screen_menus_do(SCREEN *s, const CTUI_POPMENU_ITEM *it);
/* the menu opened with n of s->menu_items at (row, col) */
void daw_screen_menu_show(SCREEN *s, int n, int row, int col);
/* a label kept while the menu is open (printf) */
const char *daw_screen_menu_text(SCREEN *s, const char *fmt, ...);

/* --- mod_view.c: a device's modulation matrix ----------------------------- */
/* the sources' views and the matrix's headings; a matrix row's part */
void daw_screen_mod_views(SCREEN *s, CTUI_COMPOSITOR *c);
void daw_screen_mod_part(SCREEN *s, CTUI_COMPOSITOR *c, int i);
/* the sweep knob slot i's rows give it around norm (0..1000, lo == hi
 * none); the lane moving it (with points), NULL none */
void daw_screen_knob_sweep(SCREEN *s, int i, double norm, int *lo, int *hi);
/* where a rack's modulators have knob slot i now (0..1000, the playing
 * plan's): 1, or 0 none (not modulated, not playing yet) */
int daw_screen_knob_now(SCREEN *s, int i, int *at);
const DAW_ENVELOPE *daw_screen_slot_env(SCREEN *s, int slot);
/* a source's view pressed: dragged then; its motion and release (r, col
 * the screen's); whether slot i takes the source dragged (lit) */
void daw_screen_mod_drag_start(SCREEN *s, int panel, int v, int row, int col);
int daw_screen_mod_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                        int col);
int daw_screen_mod_target(const SCREEN *s, int i);
void daw_screen_mod_ghost(SCREEN *s, CTUI_COMPOSITOR *c);
/* mod_view.c and mod_menu.c: the rack's modulator k onto d's knob param,
 * a command (d13b); the rows' parameters that moved sent live (a row's
 * three); source src of d onto its knob param, a command */
void daw_screen_mod_rack_route(SCREEN *s, DAW_DEVICE *rack, int k,
                               DAW_DEVICE *d, uint32_t param);
void daw_screen_mod_send_row(SCREEN *s, DAW_DEVICE *d, int r);
void daw_screen_modulate(SCREEN *s, DAW_DEVICE *d, int src, uint32_t param);

/* --- mod_menu.c: the knobs' menu ------------------------------------------ */
/* a rack's modulator's menu (its kind, taking it out) at the screen's
 * (row, col); add: the "+ Mod" cell's (LFO, random) for modulator k */
void daw_screen_rack_mod_menu(SCREEN *s, int panel, int k, int add, int row,
                              int col);
/* alt+press on the focused knob slot: its route's depth dragged (the
 * one picked from its menu last, else its innermost rack's first) --
 * 0 when no route is on it; the drag's moves, one undo step */
int daw_screen_depth_drag_start(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m);
void daw_screen_depth_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m);
/* the depth typed for mroute's route (Enter) */
void daw_screen_depth_typed(SCREEN *s);
/* slot's menu at the screen's (row, col) -- a right click's, a matrix
 * part's list on a click -- or the focused one's by key, under it */
void daw_screen_menu_open(SCREEN *s, int slot, int row, int col);
void daw_screen_menu_key_open(SCREEN *s);
/* while it's open: the keys and the mouse its (1), drawn over all */
int daw_screen_menu_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k);
int daw_screen_menu_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m);
void daw_screen_menu_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols);
void daw_screen_menu_style(SCREEN *s);

/* --- conv_view.c (d12) -------------------------------------------------- */
void daw_screen_ir_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k);
void daw_screen_grain_picture(SCREEN *s, CTUI_COMPOSITOR *c, int panel, int k);
void daw_screen_grain_browse(SCREEN *s, const DAW_DEVICE *d);
/* the browser at the Impulses folder, d's response picked in it */
void daw_screen_ir_browse(SCREEN *s, const DAW_DEVICE *d);

/* --- browser_view.c ---------------------------------------------------- */
int daw_screen_browser_rows(int rows);
void daw_screen_browser_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows);
void daw_screen_load_path(SCREEN *s, const char *path, int folder);
int daw_screen_browser_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k,
                           int rows);
void daw_screen_browser_places(DAW_BROWSER *b);

#endif
