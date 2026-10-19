#ifndef DAW_SCREEN_INTERNAL_H
#define DAW_SCREEN_INTERNAL_H

/* The screen's files' shared state (screen.c: the frame, the transport,
 * the keys and the mouse dispatched, undo and the project file;
 * chain_view.c: the device chain's knobs and edits; browser_view.c: the
 * browser and its loads). Only src/ui/screen/ includes it. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "ctui.h"
#include "look/control.h"
#include "look/drawn.h"
#include "look/icon.h"
#include "look/look.h"
#include "look/lookconf.h"
#include "widgets/popmenu.h"
#include "json/json.h"

#include "analyze.h"
#include "engine/clips.h"
#include "engine/control.h"
#include "engine/edit.h"
#include "engine/engine.h"
#include "engine/plan.h"
#include "engine/stream.h"
#include "import/audio_clip.h"
#include "import/dawproject.h"
#include "import/folder.h"
#include "import/preset.h"
#include "import/project.h"
#include "import/sample_load.h"
#include "import/sfz.h"
#include "io/audio.h"
#include "io/driver.h"
#include "io/export.h"
#include "io/plugins.h"
#include "io/recorder.h"
#include "io/streamer.h"
#include "io/vst3dev.h"
#include "io/vst3host.h"
#include "ui/arrange.h"
#include "ui/browser.h"
#include "ui/envelope.h"
#include "ui/fmedit.h"
#include "ui/help.h"
#include "ui/inputs.h"
#include "ui/keys.h"
#include "ui/layout.h"
#include "ui/lfoedit.h"
#include "ui/mapping.h"
#include "ui/mixer.h"
#include "ui/modmatrix.h"
#include "ui/paramlist.h"
#include "ui/record.h"
#include "ui/roll.h"

/* the rows the screen gives each part */
#define TRACKS_W 26  /* the track list's columns, its separator after */
#define BROWSER_W 34 /* the browser's, when it's open, left of them */
#define PREVIEW_S 30 /* the most of a file a preview plays */
#define PIANO_H 2    /* the piano strip, over the status line */
#define METER_W 6
#define KNOB_COLS 4 /* a knob's cells: about square */
#define KNOB_ROWS 2
#define NOTE_MS 300 /* a note's length where no release comes */
#define DOUBLE_MS 400
#define DRAG_PX 200 /* a knob's whole travel, dragged */
#define UNDO_STEPS 500
#define DAW_SCREEN_LANES 256      /* the tracks the Arrangement shows */
#define DAW_SCREEN_PARAMS_OLD 512 /* a device's, an editor's diffs */
/* the menu's actions the LFO editor's (lfo_view.c) and FM's view's
 * (fm_view.c); mod_view.c's below */
enum { DAW_SCREEN_ACT_LFO_SHAPE = 100, DAW_SCREEN_ACT_LFO_BACK };
enum {
  DAW_SCREEN_ACT_FM_ALGO = 110, /* arg: the algorithm */
  DAW_SCREEN_ACT_FM_PICK,       /* arg: the target */
  DAW_SCREEN_ACT_FM_USER,
  DAW_SCREEN_ACT_FM_CLEAR,
  DAW_SCREEN_ACT_FM_BACK,
};

typedef struct {
  uint8_t pitch;
  long long off_ms;
} PENDING;

typedef struct {
  DAW_PROJECT *p;
  DAW_ENGINE *e;
  DAW_DRIVER *d;
  /* undo (d3a): every edit a command; a knob's turns joined while the
   * gesture lasts (a new one: a drag, another knob) */
  DAW_HISTORY *h;
  uint64_t gesture;
  /* the project's folder (ctrl+S saves there; empty: not saved yet), its
   * name; a quit asked once with unsaved changes */
  char dir[4096];
  char title[256];
  int quit_asked;
  CTUI_APP app;
  CTUI_WIDGET w;
  int look_on;
  CTUI_LOOK look;
  CTUI_CELL text, dim, frame, sel, accent, warn;

  int track;       /* the selected one's index */
  int lane_take;   /* its take lane selected (d4d), -1 its own lane */
  uint32_t sel_id; /* its id */
  /* where the keyboard's and MIDI's notes go (daw_screen_route): an
   * armed MIDI track, else the selected one */
  uint32_t play_id;
  struct {
    uint32_t id;
    int chain;
  } shown[DAW_UI_PANELS];
  int n_shown;
  DAW_UI_LAYOUT lo;
  int area_row, area_col, area_w, area_h, scroll;
  int focus; /* a slot, -1 none */

  /* a knob dragged up / down (a matrix row's amount: across, from x0) */
  int drag, drag_slot, drag_y0, drag_px, drag_fine, drag_across, drag_x0;
  double drag_norm0;
  long long click_ms;
  int click_slot;
  int click_col; /* the last click's column (a clip's double click) */
  /* typing: a knob's value, its mapping's range, a preset's name, the
   * folder to save the project in */
  int typing;
  enum {
    TYPE_VALUE,
    TYPE_RANGE,
    TYPE_PRESET,
    TYPE_SAVE,
    TYPE_RENAME,
    TYPE_MIXER /* the Mixer's strip with the keys: its volume */
  } typing_for;
  char text_in[1024];
  /* MIDI learn ('l'): the focused knob takes the next controller */
  int learning;

  DAW_KEYS keys;
  int keys_on, releases, active;
  PENDING pending[DAW_KEYS_HELD];
  int n_pending;
  int held[128]; /* notes sounding per pitch, for the strip */
  /* MIDI in: the sources linked, the notes the keyboard holds, when the
   * last event came and what it was */
  char midi_names[128];
  long long midi_names_ms, midi_seen_ms;
  int midi_held[128];
  char midi_last[32];
  /* audio inputs (d4a): the sources the driver has (refreshed each
   * second) and as the screen's logic takes them; the patch last sent;
   * the input picker (ctrl+shift+I, a click on a track's input) */
  DAW_DRIVER_SOURCE srcs[DAW_DRIVER_SOURCES];
  DAW_UI_SOURCE ui_srcs[DAW_DRIVER_SOURCES];
  size_t n_srcs;
  long long srcs_ms;
  DAW_DRIVER_PATCH patch[DAW_DRIVER_INPUTS];
  size_t n_patch;
  int in_picking, in_sel, in_track;
  DAW_UI_INPUT_CHOICE in_choices[96];
  size_t n_in_choices;
  /* recording (d4b): the record button, the count-in (0 off, 1 or 2
   * bars), punch on the loop brace, the manual offset (config.json's
   * record_offset_ms), the writer and the take it's recording (NULL
   * none; the recorder's) */
  int rec, count_in, punch;
  double rec_offset_ms;
  DAW_RECORDER *recorder;
  DAW_TAKE *take;

  /* the keys' help ('?'): shown over everything while help is set */
  int help, help_scroll, help_n;
  DAW_HELP_LINE help_lines[DAW_HELP_MAX];
  DAW_HELP_BOX help_box;

  /* the browser (ctrl+B): open, the keys its, an empty pad picked for
   * the next sample (-1 none) */
  DAW_BROWSER br;
  int br_on, br_focus;
  int pad_note;
  long long preview_until; /* the driver kept going while a preview plays */
  DAW_STREAMS *streams;
  DAW_STREAMER *streamer;
  DAW_HOST host;
  /* a plugin's parameters (d6c2: 'c'): open, the device's id, the list */
  int plist_on;
  uint32_t plist_dev;
  DAW_UI_PLIST plist;
  /* the Plugins place's list (io/plugins.c's, as the browser shows it) */
  DAW_BROWSER_PLUGIN_INFO *plugin_info;
  size_t n_plugin_info;

  /* the effect picker ('a'): open, its types, the one under the cursor;
   * a device whose first knob takes the focus at the next layout */
  int picking, pick_sel, pick_n, pick_inst; /* instruments first: these */
  const DAW_DEVICE_TYPE *pick[DAW_UI_PICK_MAX];
  uint32_t focus_dev;

  /* the Arrangement (d3b): the view, the lanes shown, the cursor (the
   * insert marker on the selected track: what's under it is the clip
   * selected), the other end of the tracks selected (-1: the one), which
   * part has the keys, the playhead followed, the loop */
  DAW_ARR_VIEW view;
  DAW_ARR_LANE lanes[DAW_SCREEN_LANES];
  int n_lanes;
  int64_t cursor;
  int anchor;
  enum { PANE_ARRANGE, PANE_DEVICES } pane;
  int follow, looping, reveal;
  DAW_CLIP *board; /* the clipboard: a clip copied (ctrl+C, ctrl+X) */
  /* the part under the Arrangement: the devices, or a clip's notes (the
   * piano roll, d3c: shift+Tab) -- the clip, its view, the notes
   * selected, the cursor (a pitch, a tick from the clip's start), a
   * note's drag (how, the note pressed, where from, how far) */
  enum { DETAIL_DEVICES, DETAIL_CLIP, DETAIL_LFO, DETAIL_FM } detail;
  DAW_CLIP *roll_clip;
  int cv_sel; /* an audio clip's control picked (clip_view.c) */
  /* its warp marker picked (-1 none), one being dragged (d7b) */
  int cv_marker, cv_mdrag;
  DAW_ROLL_VIEW roll;
  DAW_ROLL_SEL rsel;
  int rpitch;
  int64_t rtick;
  DAW_UI_STEP step; /* step input's keys held (roll_view.c) */
  struct {
    int on, kind, note, moved, dp, row0;
    int64_t tick0, dt;
  } nd;
  int64_t loop[2];
  /* where it is: the ruler's row, the lanes' first row and their rows,
   * the timeline's first column and width; the separator's row over the
   * devices, their rows (-1: as many as three rows of knobs take) */
  int ruler_row, lane_row, lane_rows, tl_col, tl_w, sep_row;
  int chain_h, sep_drag;
  /* a clip dragged: how (a DAW_ARR_HIT_CLIP* kind), the clip and its
   * track, where it was and the tick taken, where it would go; on a take
   * lane (take >= 0) a range comped, to_start .. to_end */
  struct {
    int on, kind, track, to_track, moved, take;
    DAW_CLIP *clip;
    int64_t tick0, start0, end0, to_start, to_end;
  } cd;

  /* the Mixer (d5a): shown in the Arrangement's place (Tab), its strips,
   * the master's taking the keys (past the last track), each strip's
   * held peaks (by track index + 1, 0 the master's; left, right), a
   * fader or pan dragged (track -1: the master's; what: a
   * DAW_UI_MIXER_* param; where from, the travel's px) */
  int mixer, mix_master;
  /* the control on the strip with the keys that ↑ ↓ move: a DAW_UI_MIXER_*
   * param, or DAW_SCREEN_MIX_SEND + k (d5b) */
  int mix_ctl;
  DAW_MIX_VIEW mix;
  DAW_MIX_HOLD holds[DAW_MIX_STRIPS][2];
  struct {
    int on, track, what, y0, px, range, fine;
    double norm0;
  } md;

  /* automation (d5c): the tracks' lanes showing their envelopes (Ableton's
   * automation mode, A); a point dragged -- its track, its index, moved or
   * its segment bent (curve), where from (px or rows), the curve then */
  int auto_mode;
  /* recording moves (d5c3): Automation Arm, the stretch being written,
   * when it was last written to (a pause ends it) */
  int auto_arm;
  DAW_UI_ENV_REC arec;
  long long arec_ms;
  struct {
    int on, track, point, curve, px, y0;
    float c0;
  } ad;

  /* the export (d5d): its dialog open, the row with the keys, each row's
   * choice, the path (being typed), the render running and its own
   * streamer (pumped by hand) */
  struct {
    int on, row, editing;
    int pick[10];
    char path[4096];
    DAW_EXPORT *x;
    DAW_STREAMS *streams;
    DAW_STREAMER *streamer;
    DAW_HOST host;
  } ex;

  /* the right-click menu (mod_view.c): what it's about -- a knob's
   * device (NULL a mixer's) and parameter, a matrix part's row -- its
   * items and their labels */
  CTUI_POPMENU menu;
  CTUI_STYLE menu_style;
  struct {
    DAW_DEVICE *dev;
    DAW_MIXER *mixer;
    uint32_t param;
    int row;
  } mfor;
  CTUI_POPMENU_ITEM menu_items[24], menu_sub[3][64];
  char menu_text[160][64];
  int n_menu_text;
  /* the LFO editor (lfo_view.c, the part's DETAIL_LFO): its device (by
   * id) and source view, the cursor (0..1 of the cycle), a point dragged
   * (1) or a segment bent (2) -- which, the curve and row it started at;
   * the parameters before an edit (what changed is sent live) */
  struct {
    uint32_t dev;
    int v;
    double cursor;
    int drag, point, y0;
    float c0;
  } lfo;
  /* FM's view (fm_view.c, the part's DETAIL_FM, d8d): its device (by
   * id), what's picked (fmedit.h's targets), the part the keys move (0
   * the envelope, 1 the partials), the corner and the partial at the
   * cursor; a drag -- a corner (1), a segment bent (2), partials painted
   * (3) -- the row, slope, partial and amplitude it was at */
  struct {
    uint32_t dev;
    int target, part, corner, partial;
    int drag, y0, h0;
    float c0, a0;
  } fm;
  /* a device's parameters before an editor's edit (what changed is sent
   * live) */
  float params_old[DAW_SCREEN_PARAMS_OLD];
  /* a matrix's source dragged onto a knob (Serum's): its panel and view,
   * where the pointer is (screen cells), moved yet, the knob under it
   * that takes it (-1 none) */
  struct {
    int on, panel, v, row, col, moved, slot;
  } mdrag;

  DAW_ENGINE_STATE st;
  char msg[640];
  /* projects opened over (a .dawproject from the browser): kept to the
   * end, the realtime side may still be playing a plan of one */
  DAW_PROJECT **retired;
  size_t n_retired;
} SCREEN;

/* a cell of the Arrangement's grid, drawn after the lanes are (its glyph,
 * its style) */
typedef struct {
  char g[8];
  CTUI_CELL st;
} GCELL;

static inline void daw_screen_glyph(GCELL *g, const char *str,
                                    const CTUI_CELL *st) {
  snprintf(g->g, sizeof g->g, "%s", str);
  g->st = *st;
}

/* a braille cell's dots: 0..255 (U+2800 + bits) as UTF-8 */
static inline void daw_screen_braille(char out[4], unsigned bits) {
  out[0] = (char)0xe2;
  out[1] = (char)(0xa0 + (bits >> 6));
  out[2] = (char)(0x80 + (bits & 0x3f));
  out[3] = '\0';
}

/* dot (x, y) on in a braille field w cells wide: x in half columns, y
 * in quarter rows */
static inline void daw_screen_dot(unsigned char *bits, int w, int x, int y) {
  static const unsigned L[4] = {0x01, 0x02, 0x04, 0x40};
  static const unsigned R[4] = {0x08, 0x10, 0x20, 0x80};
  bits[(y / 4) * w + x / 2] |= (unsigned char)((x & 1) ? R[y % 4] : L[y % 4]);
}

/* the browser's columns, then the track list's: where the tracks start */
static inline int daw_screen_left(const SCREEN *s) {
  return s->br_on ? BROWSER_W + 1 : 0;
}

/* --- screen.c ---------------------------------------------------------- */
long long daw_screen_now_ms(void);
CTUI_JSON *daw_screen_read_json(const char *path);
double daw_screen_config_number(const char *key, double fallback);
DAW_TRACK *daw_screen_track(SCREEN *s);
int daw_screen_shown_chain(void *user, const DAW_DEVICE *rack);
void daw_screen_show_chain(SCREEN *s, const DAW_DEVICE *rack, int chain);
void daw_screen_reinstall(SCREEN *s);
/* the browser's Plugins place given what's known now (at start, when the
 * scan behind finishes) */
void daw_screen_plugins(SCREEN *s);
/* p in place of the open project (its folder dir, NULL none): undo,
 * the selection and the views start over. 0 (p freed, the reason in
 * msg) if it can't be installed. */
int daw_screen_open_project(SCREEN *s, DAW_PROJECT *p, const char *title,
                            const char *dir);
/* a .dawproject imported into a new folder under ~/Music/ctui-daw (its
 * report beside, import.txt) and opened */
void daw_screen_import(SCREEN *s, const char *path);
void daw_screen_edit(SCREEN *s, const char *label);
void daw_screen_done(SCREEN *s);
void daw_screen_activity(SCREEN *s);
void daw_screen_put(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                    const char *str, const CTUI_CELL *st);
void daw_screen_put_cut(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                        const char *str, int width, const CTUI_CELL *st);
void daw_screen_put_mid(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                        const char *str, int width, const CTUI_CELL *st);
void daw_screen_fill(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col, int n,
                     const char *glyph, const CTUI_CELL *st);
int daw_screen_drawn_put(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                         const CTUI_LOOK_CONTROL *ctl, int cols, int rows);
void daw_screen_select_track(SCREEN *s, int i);
void daw_screen_route(SCREEN *s);
/* a level with a held peak, METER_W cells */
void daw_screen_meter(SCREEN *s, CTUI_COMPOSITOR *c, int row, int col,
                      DAW_METER m);
/* a mixer's mute or solo flipped ("mute"), a command */
void daw_screen_toggle(int *flag, SCREEN *s, const char *what);
/* a note heard on the selected track, its off NOTE_MS later */
void daw_screen_preview(SCREEN *s, uint8_t pitch);
/* the transport started (from the cursor, or where it stopped) */
void daw_screen_play(SCREEN *s, int from_cursor);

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
DAW_DEVICE *daw_screen_focused(SCREEN *s);
void daw_screen_remove_focused(SCREEN *s);
void daw_screen_route_next(SCREEN *s, int tap);
void daw_screen_picker_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k);
/* 'a': the effects; the instruments first on a track without one */
void daw_screen_open_picker(SCREEN *s);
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
void daw_screen_drag_to(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m);
/* the chain area's cell (r, col) on the screen (0 outside it), and text
 * there cut at its right edge (centred with centre) */
int daw_screen_area_cell(const SCREEN *s, int r, int col, int *sr, int *sc);
void daw_screen_area_text(SCREEN *s, CTUI_COMPOSITOR *c, int r, int col,
                          const char *str, int width, const CTUI_CELL *st,
                          int centre);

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

/* --- mod_view.c: a device's modulation matrix, the knobs' menu ---------- */
/* the sources' views and the matrix's headings; a matrix row's part */
void daw_screen_mod_views(SCREEN *s, CTUI_COMPOSITOR *c);
void daw_screen_mod_part(SCREEN *s, CTUI_COMPOSITOR *c, int i);
/* the sweep knob slot i's rows give it around norm (0..1000, lo == hi
 * none); the lane moving it (with points), NULL none */
void daw_screen_knob_sweep(SCREEN *s, int i, double norm, int *lo, int *hi);
const DAW_ENVELOPE *daw_screen_slot_env(SCREEN *s, int slot);
/* a source's view pressed: dragged then; its motion and release (r, col
 * the screen's); whether slot i takes the source dragged (lit) */
void daw_screen_mod_drag_start(SCREEN *s, int panel, int v, int row, int col);
int daw_screen_mod_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                        int col);
int daw_screen_mod_target(const SCREEN *s, int i);
void daw_screen_mod_ghost(SCREEN *s, CTUI_COMPOSITOR *c);
/* slot's menu at the screen's (row, col) -- a right click's, a matrix
 * part's list on a click -- or the focused one's by key, under it */
void daw_screen_menu_open(SCREEN *s, int slot, int row, int col);
void daw_screen_menu_key_open(SCREEN *s);
/* while it's open: the keys and the mouse its (1), drawn over all */
int daw_screen_menu_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k);
int daw_screen_menu_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m);
void daw_screen_menu_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols);
void daw_screen_menu_style(SCREEN *s);

/* --- browser_view.c ---------------------------------------------------- */
int daw_screen_browser_rows(int rows);
void daw_screen_browser_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows);
void daw_screen_load_path(SCREEN *s, const char *path, int folder);
int daw_screen_browser_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k,
                           int rows);
void daw_screen_browser_places(DAW_BROWSER *b);

/* --- arranger.c -------------------------------------------------------- */
/* colours: a cell of RGB fg / bg; b mixed into a by pct_b percent; track
 * i's (its clips', its notes'), and its ANSI one without a look */
CTUI_CELL daw_screen_rgb(const unsigned char fg[3], const unsigned char bg[3],
                         unsigned attr);
void daw_screen_mix(unsigned char out[3], const unsigned char a[3],
                    const unsigned char b[3], int pct_b);
const unsigned char *daw_screen_track_rgb(int i);
int daw_screen_track_ansi(int i);
/* after an edit of the clips: the song again (the loop kept) */
void daw_screen_clips_changed(SCREEN *s);
/* a warp marker dragged in the clip view: the mouse's while it lasts */
int daw_screen_clip_mdrag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                          int col);
/* whether clip c can go onto track t: a MIDI clip a MIDI track, an
 * audio clip an audio track */
int daw_screen_fits(const DAW_TRACK *t, const DAW_CLIP *c);
/* the lanes from the project, the view kept in range (each frame) */
void daw_screen_arranger_layout(SCREEN *s);
void daw_screen_arranger_view(SCREEN *s, CTUI_COMPOSITOR *c);
/* the Arrangement's keys while it has them: 1 taken */
int daw_screen_arranger_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k);
/* a press or the wheel at the screen's (r, col) over the Arrangement's
 * rows: 1 taken; a clip's drag going on: its motion and its release */
int daw_screen_arranger_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                              int col);
int daw_screen_arranger_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                             int col);
/* the clip under the cursor on the selected track, NULL none */
DAW_CLIP *daw_screen_clip(SCREEN *s);

/* the lowest and highest sample of frames [f0, f1) of smp, both
 * channels, from its peaks' level that fits; 0 if there's none */
int daw_screen_peak_range(const DAW_SAMPLE *smp, int64_t f0, int64_t f1,
                          float *lo, float *hi);

/* --- clip_view.c -------------------------------------------------------- */
/* an audio clip (s->roll_clip) in the part: drawn, its keys and mouse */
void daw_screen_clip_view(SCREEN *s, CTUI_COMPOSITOR *c);
int daw_screen_clip_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k);
int daw_screen_clip_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                          int col);

/* --- roll_view.c -------------------------------------------------------- */
/* clip c (the selected track's) in the part under the Arrangement, its
 * notes in view; the keys go there */
void daw_screen_roll_open(SCREEN *s, DAW_CLIP *c);
/* the clip shown still the selected track's (else the devices again):
 * each frame, before the clip's used */
void daw_screen_roll_check(SCREEN *s);
void daw_screen_roll_view(SCREEN *s, CTUI_COMPOSITOR *c);
int daw_screen_roll_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k);
void daw_screen_step_note(SCREEN *s, int on, uint8_t pitch, float velocity);
/* a press or the wheel over the part, at the screen's (r, col); a note's
 * drag going on */
int daw_screen_roll_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                          int col);
int daw_screen_roll_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                         int col);

/* input_view.c: audio inputs (d4a) */
void daw_screen_sources(SCREEN *s);
void daw_screen_patch(SCREEN *s);
int daw_screen_armed(const SCREEN *s);
uint32_t daw_screen_midi_rec(const SCREEN *s);
void daw_screen_input_row(SCREEN *s, CTUI_COMPOSITOR *c, int row, int x0, int w,
                          const DAW_TRACK *t, const CTUI_CELL *st);
void daw_screen_arm(SCREEN *s, int i, int several);
void daw_screen_monitor_next(SCREEN *s, int i);
void daw_screen_input_default(SCREEN *s, DAW_TRACK *t);
void daw_screen_open_inputs(SCREEN *s, int i);
void daw_screen_inputs_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols);
void daw_screen_inputs_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k);
void daw_screen_inputs_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                             int col, int rows, int cols);

/* mixer_view.c: the Mixer (d5a); a send's "what" (d5b): this + k */
#define DAW_SCREEN_MIX_SEND DAW_UI_MIXER_SEND
void daw_screen_mixer_view(SCREEN *s, CTUI_COMPOSITOR *c);
int daw_screen_mixer_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k);
int daw_screen_mixer_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                           int col);
int daw_screen_mixer_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m);
/* mixer m's volume or pan (a DAW_UI_MIXER_* param; volume in dB) or
 * send k (DAW_SCREEN_MIX_SEND + k; dB) set, one undo while the gesture
 * lasts; heard at once without a new song when it's a track's or the
 * master's (a rack chain's builds one, as a send turned on does) */
void daw_screen_mixer_set(SCREEN *s, DAW_MIXER *m, int what, float v);
/* Enter on a volume typed (TYPE_MIXER): set, or the reason in msg */
void daw_screen_mixer_typed(SCREEN *s);
/* return track i's sends taken pre / post fader, flipped (a command) */
void daw_screen_mixer_pre(SCREEN *s, int i);

/* auto_view.c: automation in the Arrangement (d5c) */
void daw_screen_auto_toggle(SCREEN *s);
/* the envelope over lane L's clips while the mode's on (r0: its first row
 * in the grid, w columns) */
void daw_screen_auto_lane(SCREEN *s, GCELL *grid, int r0,
                          const DAW_ARR_LANE *L);
/* the shown envelope's name and value in a track header's second row */
void daw_screen_auto_header(SCREEN *s, CTUI_COMPOSITOR *c, int row, int x0,
                            int w, int i, const CTUI_CELL *st);
int daw_screen_auto_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k);
/* a press on a lane at the screen's (r, col): 1 taken; a point's drag */
int daw_screen_auto_mouse(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r,
                          int col);
int daw_screen_auto_drag(SCREEN *s, const CTUI_MOUSE_EVENT_DATA *m, int r);
/* a parameter moved by hand (or a learned controller) to plain value v:
 * recording with the automation armed, written into its lane on track t
 * at the playhead (inside the caller's command); else its lane (if it
 * has points) off -- Ableton's override -- the song built again */
void daw_screen_auto_moved(SCREEN *s, DAW_TRACK *t, DAW_AUTO_KIND kind,
                           uint32_t device, uint32_t param, float v);
/* Automation Arm on / off (alt+F9) */
void daw_screen_auto_arm(SCREEN *s);
/* once a frame: a stretch written to ends after a pause or the
 * recording's end */
void daw_screen_auto_tick(SCREEN *s);
/* the track whose chain holds the device with id (in a rack too), NULL
 * none (the master's) */
DAW_TRACK *daw_screen_device_track(const SCREEN *s, uint32_t id);
/* a learned controller moved d's parameter index (daw_ui_learned's) */
void daw_screen_auto_learned(void *user, DAW_DEVICE *d, uint32_t index,
                             float v);
/* every lane overridden back on; whether any was off */
void daw_screen_auto_reenable(SCREEN *s);
int daw_screen_auto_any_off(const SCREEN *s);
/* the plain value a knob shows: its lane's at the playhead while it has
 * one on, else the model's (v) */
float daw_screen_auto_value(const SCREEN *s, const DAW_TRACK *t,
                            DAW_AUTO_KIND kind, uint32_t device, uint32_t param,
                            float v);

/* export_view.c: export (d5d) */
void daw_screen_export_open(SCREEN *s);
void daw_screen_export_view(SCREEN *s, CTUI_COMPOSITOR *c, int rows, int cols);
void daw_screen_export_key(SCREEN *s, const CTUI_KEYPRESS_EVENT_DATA *k);
/* once a frame: the running export a slice on */
void daw_screen_export_tick(SCREEN *s);

/* record_view.c: recording (d4b) */
void daw_screen_record(SCREEN *s);
uint32_t daw_screen_record_play(SCREEN *s);
void daw_screen_record_stop(SCREEN *s);
void daw_screen_count_next(SCREEN *s);
void daw_screen_punch(SCREEN *s);
void daw_screen_takes(SCREEN *s);
int daw_screen_recording(const SCREEN *s, uint32_t id);
int daw_screen_record_bar(SCREEN *s, CTUI_COMPOSITOR *c, int col);

#endif
