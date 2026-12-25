#ifndef DAW_SCREEN_INTERNAL_H
#define DAW_SCREEN_INTERNAL_H

/* The screen's files' shared state (screen.c: the frame, the transport,
 * the keys and the mouse dispatched, undo and the project file;
 * chain_view.c: the device chain's knobs and edits; browser_view.c: the
 * browser and its loads). Only src/ui/screen/ includes it. */

/* the state (SCREEN) and its helpers; the device part's and the
 * Arrangement's files' functions are in screen_devices_internal.h and
 * screen_arrange_internal.h, included below in their place */

#include "screen.h"
#include "screen_state_internal.h"

/* --- screen.c ---------------------------------------------------------- */
long long daw_screen_now_ms(void);
const CTUI_JSON *daw_screen_config_shared(const char *key);
int daw_screen_find_look(CTUI_LOOK *out, char *why, size_t cap);
/* config.json's theme into the palette (and the look it brings): 1, or 0
 * with why (the default palette then) */
int daw_screen_theme_load(char *why, size_t cap);
/* the look found again (the config changed) and every style from it */
void daw_screen_look_apply(SCREEN *screen);
DAW_TRACK *daw_screen_track(SCREEN *screen);
int daw_screen_shown_chain(void *user, const DAW_DEVICE *rack);
void daw_screen_show_chain(SCREEN *screen, const DAW_DEVICE *rack, int chain);
void daw_screen_reinstall(SCREEN *screen);
/* --- tonal_jobs.c ------------------------------------------------------ */
/* every clip given its render, the missing ones made behind (before an
 * install) */
void daw_screen_renders(SCREEN *screen);
/* what the loader still has collected before going on (a save: every
 * sample whole first; u1) */
void daw_screen_loads_wait(SCREEN *screen);
/* the loader's jobs a save, an export or a freeze waits for (not an
 * import's, nor a package's) */
size_t daw_screen_loads_left(SCREEN *screen);
/* the loader's key of a project imported behind (u1f), or opened */
#define IMPORT_KEY 1
/* ... of a search's walk (the browser's /) */
#define SEARCH_KEY 3
/* ... of a project packed behind (the Projects view's p) */
#define PACK_KEY 2
/* the browser's Plugins place given what's known now (at start, when the
 * scan behind finishes) */
void daw_screen_plugins(SCREEN *screen);
/* `project` in place of the open project (its folder dir, NULL none): undo,
 * the selection and the views start over. 0 (`project` freed, the reason in
 * msg) if it can't be installed. */
int daw_screen_open_project(SCREEN *screen, DAW_PROJECT *project,
                            const char *title, const char *dir);
/* the starter project in place of the open one (File > New, the start
 * screen's New) */
void daw_screen_new_project(SCREEN *screen);
/* the open project (its folder: screen->dir, saved or opened) put first in the
 * recent projects (ui/recent.h); nothing when it has no folder */
void daw_screen_recent_note(SCREEN *screen);
/* a .dawproject or an FL Studio project (.flp, FL's zip) imported into
 * a new folder under ~/Music/ctui-daw (its report beside, import.txt)
 * and opened */
void daw_screen_import(SCREEN *screen, const char *path);
/* a project's folder, or a package (unpacked into the folder beside it
 * first), loaded behind and opened as it is */
void daw_screen_open_folder(SCREEN *screen, const char *path);
/* a template's folder (ui/templates.h) loaded behind and opened as a new
 * project: untitled, its first save asking where */
void daw_screen_open_template(SCREEN *screen, const char *path);
/* File > Save as template...: its name asked (the project's offered), then
 * the project saved as that template (asked once over one of that name) */
void daw_screen_begin_template(SCREEN *screen);
void daw_screen_save_template(SCREEN *screen, const char *name);
void daw_screen_recover(SCREEN *screen, const char *file);
/* what a load left in its warn: said on the line, each logged */
void daw_screen_load_warnings(SCREEN *screen, const char *warn);
void daw_screen_edit(SCREEN *screen, const char *label);
/* the menu bar (menubar.c) */
void daw_screen_bar_render(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp);
void daw_screen_bar_layout(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp);
void daw_screen_popup_render(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp);
void daw_screen_popup_layout(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp);
int daw_screen_bar_key(SCREEN *screen,
                       const CTUI_KEYPRESS_EVENT_DATA *keypress);
int daw_screen_bar_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse);
/* the window's own frame (screen.c; nothing without DAW_OWN_WINDOW):
 * screen->framed and screen->maximized as the window is now, and a button's act
 * (DAW_UI_FRAME_MIN, _MAX, _CLOSE) */
void daw_screen_frame_sync(SCREEN *screen);
/* the window's fallback glyphs (glyphs.c): fontconfig's fonts for what
 * its own lacks, daw_screen_glyph_provide() its provider
 * (ctui_host_set_glyph_fn) */
typedef struct DAW_SCREEN_GLYPHS DAW_SCREEN_GLYPHS;
#ifdef DAW_OWN_WINDOW
#include "vk/vk.h"
DAW_SCREEN_GLYPHS *daw_screen_glyphs_new(void);
void daw_screen_glyphs_free(DAW_SCREEN_GLYPHS *glyphs);
int daw_screen_glyph_provide(void *ctx, const CTUI_VK_GLYPH_ASK *vk_glyph_ask);
#endif
void daw_screen_frame_act(SCREEN *screen, int part);
/* a window of its own: its text at the desktop's scale for the output
 * (on) or at 100 % (off: more cells); nothing elsewhere */
void daw_screen_desktop_scaling(SCREEN *screen, int on);
/* a true / false from ctui-daw's config.json, fallback when it isn't one */
int daw_screen_config_bool(const char *key, int fallback);
void daw_screen_bar_do(SCREEN *screen, int arg);
/* the loop brace at [a, b) and looping or not: an undo step, played */
void daw_screen_loop_set(SCREEN *screen, int on, int64_t a, int64_t b);
void daw_screen_done(SCREEN *screen);
void daw_screen_activity(SCREEN *screen);
/* the ms between frames while something moves: through a graphics sink
 * (a window, ctui-wm) a 240 Hz display's (its presenter holds what comes
 * faster), in a terminal the tick's (its pictures go as PNG files) */
int daw_screen_frame_ms(const SCREEN *screen);
/* at a frame's start: the engine's state read again; while it plays,
 * records, monitors an input or sounds (and a while after, the meters
 * falling), the next frame asked for: at the display's next in a window
 * of its own, else in daw_screen_frame_ms() */
void daw_screen_moving(SCREEN *screen);
/* a failure on the status line, and in ctui.log (the line's gone at the
 * next message) */
void daw_screen_fail(SCREEN *screen, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
void daw_screen_put(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                    const char *str, const CTUI_CELL *style);
void daw_screen_put_cut(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                        const char *str, int width, const CTUI_CELL *style);
void daw_screen_put_mid(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                        const char *str, int width, const CTUI_CELL *style);
void daw_screen_fill(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                     int count, const char *glyph, const CTUI_CELL *style);
int daw_screen_drawn_put(SCREEN *screen, CTUI_COMPOSITOR *comp, int row,
                         int col, const CTUI_LOOK_CONTROL *control, int cols,
                         int rows);
/* every plugin's automated parameters among its knobs (an opened
 * project's: what moves shows on its panel) */
void daw_screen_automated_knobs(SCREEN *screen);
/* whether the look's pictures go under the text now: a look, in kitty,
 * no box over the screen (the picker's, the help's, ... leave their
 * cells clear: what's under would show through) */
int daw_screen_look_drawn(const SCREEN *screen);
/* `control` under cols cells of row from col, at z (CTUI_DRAWN_UNDER_Z and
 * below): 0 when it won't be (the text alone then) */
int daw_screen_under(SCREEN *screen, int row, int col,
                     const CTUI_LOOK_CONTROL *control, int cols, int z);
/* `style` over a picture under the text: its background left clear */
CTUI_CELL daw_screen_clear_bg(const CTUI_CELL *style);
/* a toggle's glyph (M, S, ●) in st, on a one-cell button of the look
 * under it, latched down while on; as text the glyph alone */
void daw_screen_toggle(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                       const char *glyph, int on, const CTUI_CELL *style);
/* ... over a miniature of all it scrolls over (an overview, Ableton's):
 * `map_w` x `map_h` colours, rows first (0xRRGGBB with CTUI_LOOK_CTL_TINT: one
 * there), the first along its axis at 0 -- ctui's drawn control, else
 * half blocks, dimmed outside the thumb; NULL map: the plain one. key
 * names the map's contents (0: none, ctui reads them each time) */
void daw_screen_overview(SCREEN *screen, CTUI_COMPOSITOR *comp, int row,
                         int col, int len, int vertical, int first, int total,
                         int shown, const uint32_t *map, int map_w, int map_h,
                         uint64_t key);
/* the overviews' map, w x h cleared (the screen's, until the next
 * one); NULL out of memory or empty */
uint32_t *daw_screen_mini(SCREEN *screen, int w, int h);
/* the first shown for the pointer at pos of a scrollbar len long: the
 * thumb's middle there, held inside */
int daw_screen_scroll_at(int pos, int len, int total, int shown);
void daw_screen_select_track(SCREEN *screen, int i);
void daw_screen_route(SCREEN *screen);
int daw_screen_listens(const SCREEN *screen, uint32_t id);
int daw_screen_hears(const SCREEN *screen, uint32_t id, uint8_t port,
                     uint8_t channel);
/* a level with a held peak, METER_W cells */
void daw_screen_meter(SCREEN *screen, CTUI_COMPOSITOR *comp, int row, int col,
                      DAW_METER meter);
/* a mixer's mute or solo flipped ("mute"), a command */
/* m's mute (solo 0) or solo toggled, an undo step, heard live (d9a) */
void daw_screen_mute(SCREEN *screen, DAW_MIXER *mixer, int solo);
/* m's change -- a track's, the master's or a rack chain's -- taken live
 * (d9a): its fader and pan, its mute and solo, or its send k (k >= 0);
 * one the engine can't take builds the song again */
enum { DAW_SCREEN_LIVE_FADER = -1, DAW_SCREEN_LIVE_HEARD = -2 };
void daw_screen_mixer_live(SCREEN *screen, DAW_MIXER *mixer, int idx);
/* a note heard on the selected track, its off NOTE_MS later */
void daw_screen_preview(SCREEN *screen, uint8_t pitch);
/* the transport started (from the cursor, or where it stopped) */
void daw_screen_play(SCREEN *screen, int from_cursor);
/* screen.c, screen_frame.c, screen_keys.c, screen_mouse.c, screen_file.c:
 * shared between them */
void daw_screen_open_imported(SCREEN *screen);
void daw_screen_live_start(SCREEN *screen);
void daw_screen_render(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp);
void daw_screen_layout_full(CTUI_WIDGET *self, CTUI_COMPOSITOR *comp);
int daw_screen_on_key(CTUI_WIDGET *self, CTUI_EVENT *event);
int daw_screen_on_release(CTUI_WIDGET *self, CTUI_EVENT *event);
int daw_screen_on_mouse(CTUI_WIDGET *self, CTUI_EVENT *event);
void daw_screen_live_end(SCREEN *screen);
void daw_screen_save_project(SCREEN *screen, const char *folder);
long long daw_screen_now_ms(void);
void daw_screen_undo(SCREEN *screen, int redo);
void daw_screen_begin_save(SCREEN *screen, int as);
int daw_screen_quit(SCREEN *screen);
void daw_screen_note(SCREEN *screen, int on, uint8_t pitch);
void daw_screen_all_notes_off(SCREEN *screen);

#include "screen_arrange_internal.h"
#include "screen_devices_internal.h"

/* --- freeze_view.c (d9e) --- */
/* track i frozen (its render started, a box showing it) or unfrozen */
void daw_screen_freeze_toggle(SCREEN *screen, int i);
/* d9f: frozen track i flattened (its file its clips, its devices gone);
 * track or group i bounced to a new audio track under it (its render
 * started, the box showing it) */
void daw_screen_flatten(SCREEN *screen, int i);
void daw_screen_bounce(SCREEN *screen, int i);
/* the render's slice a frame, done: the track frozen */
void daw_screen_freeze_tick(SCREEN *screen);
void daw_screen_freeze_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                            int cols);
/* while it renders: Esc cancels, nothing else */
void daw_screen_freeze_key(SCREEN *screen,
                           const CTUI_KEYPRESS_EVENT_DATA *keypress);
/* 1 (and says so) if `track` is frozen: what would edit its clips or devices
 * stops there (Ableton's lock) */
int daw_screen_frozen(SCREEN *screen, const DAW_TRACK *track);
/* the devices pane's key on a frozen track: 1 if it was stopped there
 * (its mixer's knobs, moving, playing still work) */
int daw_screen_frozen_key(SCREEN *screen,
                          const CTUI_KEYPRESS_EVENT_DATA *keypress);
/* the freeze tail's items (DAW_SCREEN_ACT_FREEZE_TAIL), into sub */
int daw_screen_freeze_tail_items(SCREEN *screen, CTUI_POPMENU_ITEM *sub);
void daw_screen_input_default(SCREEN *screen, DAW_TRACK *track);
void daw_screen_open_inputs(SCREEN *screen, int i);
/* a MIDI Out's port picker (m4a), and the hardware's delay kept up with
 * the graph's output latency */
void daw_screen_open_ports(SCREEN *screen, const DAW_DEVICE *device);
/* the librarian's box (m5b; sysex_view.c): Edit > SysEx... (a dump
 * received), a .syx sent (the browser's); the incoming SysEx drained
 * every frame; freed at the end, after the engine */
void daw_screen_sysex_open(SCREEN *screen);
void daw_screen_sysex_send_open(SCREEN *screen, const char *path);
void daw_screen_sysex_tick(SCREEN *screen);
void daw_screen_sysex_free(SCREEN *screen);
void daw_screen_sysex_key(SCREEN *screen,
                          const CTUI_KEYPRESS_EVENT_DATA *keypress);
void daw_screen_sysex_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                           int cols);

/* the MIDI outputs' list (m4b): the clock on or off per port */
void daw_screen_open_clock(SCREEN *screen);
/* an External Instrument's Audio From picker (m4c) */
void daw_screen_open_audio_from(SCREEN *screen, const DAW_DEVICE *device);
void daw_screen_midi_delay(SCREEN *screen);
void daw_screen_inputs_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                            int cols);
void daw_screen_inputs_key(SCREEN *screen,
                           const CTUI_KEYPRESS_EVENT_DATA *keypress);
void daw_screen_inputs_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                             int row, int col, int rows, int cols);

/* mixer_view.c: the Mixer (d5a); a send's "what" (d5b): this + k */
#define DAW_SCREEN_MIX_SEND DAW_UI_MIXER_SEND
void daw_screen_mixer_view(SCREEN *screen, CTUI_COMPOSITOR *comp);
int daw_screen_mixer_key(SCREEN *screen,
                         const CTUI_KEYPRESS_EVENT_DATA *keypress);
int daw_screen_mixer_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                           int row, int col);
int daw_screen_mixer_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse);
/* mixer m's volume or pan (a DAW_UI_MIXER_* param; volume in dB) or
 * send k (DAW_SCREEN_MIX_SEND + k; dB) set, one undo while the gesture
 * lasts; heard at once without a new song when it's a track's or the
 * master's (a rack chain's builds one, as a send turned on does) */
void daw_screen_mixer_set(SCREEN *screen, DAW_MIXER *mixer, int what,
                          float level);
/* autosave_view.c */
void daw_screen_autosave_tick(SCREEN *screen, long long now);
void daw_screen_autosave_drop(SCREEN *screen);
int daw_screen_autosave_offer(SCREEN *screen);

/* Enter on a volume typed (TYPE_MIXER): set, or the reason in msg */
void daw_screen_mixer_typed(SCREEN *screen);
/* return track i's sends taken pre / post fader, flipped (a command) */
void daw_screen_mixer_pre(SCREEN *screen, int i);

/* auto_view.c: automation in the Arrangement (d5c) */
void daw_screen_auto_toggle(SCREEN *screen);
/* the envelope over lane L's clips while the mode's on (`row0`: its first row
 * in the grid, w columns) */
void daw_screen_auto_lane(SCREEN *screen, GCELL *grid, int row0,
                          const DAW_ARR_LANE *lane);
/* the shown envelope's name and value in a track header's second row */
void daw_screen_auto_header(SCREEN *screen, CTUI_COMPOSITOR *comp, int row,
                            int x0, int w, int i, const CTUI_CELL *style);
int daw_screen_auto_key(SCREEN *screen,
                        const CTUI_KEYPRESS_EVENT_DATA *keypress);
/* a press on a lane at the screen's (`row`, col): 1 taken; a point's drag */
int daw_screen_auto_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                          int row, int col);
int daw_screen_auto_drag(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                         int row);
/* a parameter moved by hand (or a learned controller) to plain `value`:
 * recording with the automation armed, written into its lane on `track`
 * at the playhead (inside the caller's command); else its lane (if it
 * has points) off -- Ableton's override -- the song built again */
void daw_screen_auto_moved(SCREEN *screen, DAW_TRACK *track, DAW_AUTO_KIND kind,
                           uint32_t device, uint32_t param, float value);
/* Automation Arm on / off (alt+F9) */
void daw_screen_auto_arm(SCREEN *screen);
/* once a frame: a stretch written to ends after a pause or the
 * recording's end */
void daw_screen_auto_tick(SCREEN *screen);
/* the track whose chain holds the device with id (in a rack too), NULL
 * none (the master's) */
DAW_TRACK *daw_screen_device_track(const SCREEN *screen, uint32_t id);
/* a learned controller moved d's parameter index (daw_ui_learned's) */
void daw_screen_auto_learned(void *user, DAW_DEVICE *device, uint32_t index,
                             float value);
/* every lane overridden back on; whether any was off */
void daw_screen_auto_reenable(SCREEN *screen);
int daw_screen_auto_any_off(const SCREEN *screen);
/* the plain value a knob shows: its lane's at the playhead while it has
 * one on, else the model's (`value`) */
float daw_screen_auto_value(const SCREEN *screen, const DAW_TRACK *track,
                            DAW_AUTO_KIND kind, uint32_t device, uint32_t param,
                            float value);

/* settings_view.c: the Settings view (notes/settings.md st1) */
void daw_screen_settings_open(SCREEN *screen);
/* --- keys_view.c: the global commands' keys ----------------------------- */
/* config.json's "keys" over the defaults (a fault said in the message) */
void daw_screen_keys_load(SCREEN *screen);
/* what shows the keys made again: the menus' text, the help */
void daw_screen_keys_changed(SCREEN *screen);
/* `keypress` as a key (its modifiers in; 0 for one that isn't: super, a
 * release) and the command it is, -1 for none */
int daw_screen_key_of(const CTUI_KEYPRESS_EVENT_DATA *keypress, DAW_KEY *out);
int daw_screen_key_act(const SCREEN *screen,
                       const CTUI_KEYPRESS_EVENT_DATA *keypress);
/* a command's first key as the menus spell it, NULL for none */
const char *daw_screen_act_keys(const SCREEN *screen, int act);
/* the Settings' Keys section: its rows from y (rows of them), its line on
 * the picked command, its keys and clicks (r: the row clicked, wheel -1 /
 * 1 / 0) */
void daw_screen_keys_rows(SCREEN *screen, CTUI_COMPOSITOR *comp, int x, int y,
                          int w, int rows);
void daw_screen_keys_line(const SCREEN *screen, char *out, size_t cap);
const char *daw_screen_keys_hint(const SCREEN *screen);
void daw_screen_keys_key(SCREEN *screen,
                         const CTUI_KEYPRESS_EVENT_DATA *keypress);
void daw_screen_keys_click(SCREEN *screen, int row, int wheel);
void daw_screen_settings_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                              int cols);
void daw_screen_settings_key(SCREEN *screen,
                             const CTUI_KEYPRESS_EVENT_DATA *keypress);
void daw_screen_settings_mouse(SCREEN *screen,
                               const CTUI_MOUSE_EVENT_DATA *mouse, int row_at,
                               int col_at);

/* projects_view.c: the Projects view (session 90) */
void daw_screen_projects_open(SCREEN *screen);
void daw_screen_projects_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                              int cols);
void daw_screen_projects_key(SCREEN *screen,
                             const CTUI_KEYPRESS_EVENT_DATA *keypress);
void daw_screen_projects_mouse(SCREEN *screen,
                               const CTUI_MOUSE_EVENT_DATA *mouse, int row_at,
                               int col_at);

/* start_view.c: the start screen (notes/settings.md st4) */
void daw_screen_start_open(SCREEN *screen);
void daw_screen_start_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                           int cols);
void daw_screen_start_key(SCREEN *screen,
                          const CTUI_KEYPRESS_EVENT_DATA *keypress);
void daw_screen_start_mouse(SCREEN *screen, const CTUI_MOUSE_EVENT_DATA *mouse,
                            int row_at, int col_at);

/* midiexport_view.c: Export MIDI (m6b), the song's or the selected clip's */
void daw_screen_midi_export_open(SCREEN *screen);
void daw_screen_midi_export_clip(SCREEN *screen);
void daw_screen_midi_export_view(SCREEN *screen, CTUI_COMPOSITOR *comp,
                                 int rows, int cols);
void daw_screen_midi_export_key(SCREEN *screen,
                                const CTUI_KEYPRESS_EVENT_DATA *keypress);
/* Project info (info_view.c): File > Project info...'s box */
void daw_screen_info_open(SCREEN *screen);
void daw_screen_info_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                          int cols);
void daw_screen_info_key(SCREEN *screen,
                         const CTUI_KEYPRESS_EVENT_DATA *keypress);

/* export_view.c: export (d5d) */
void daw_screen_export_open(SCREEN *screen);
void daw_screen_export_view(SCREEN *screen, CTUI_COMPOSITOR *comp, int rows,
                            int cols);
void daw_screen_export_key(SCREEN *screen,
                           const CTUI_KEYPRESS_EVENT_DATA *keypress);
/* once a frame: a finished export's thread joined, its files reported */
void daw_screen_export_tick(SCREEN *screen);
/* an export's thread is rendering: it reads the model, so nothing may
 * write it meanwhile (on_tick holds what would back) */
int daw_screen_export_busy(const SCREEN *screen);
/* a running export stopped, its files removed (the screen's end) */
void daw_screen_export_end(SCREEN *screen);

/* record_view.c: recording (d4b) */
void daw_screen_record(SCREEN *screen);
uint32_t daw_screen_record_play(SCREEN *screen);
void daw_screen_record_stop(SCREEN *screen);
void daw_screen_count_next(SCREEN *screen);
void daw_screen_punch(SCREEN *screen);
void daw_screen_takes(SCREEN *screen);
int daw_screen_recording(const SCREEN *screen, uint32_t id);
int daw_screen_record_bar(SCREEN *screen, CTUI_COMPOSITOR *comp, int col);

#endif
