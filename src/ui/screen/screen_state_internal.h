#ifndef DAW_SCREEN_STATE_INTERNAL_H
#define DAW_SCREEN_STATE_INTERNAL_H

/* The screen's state (SCREEN), the sizes and the menus' actions its files
 * share, and the small inline helpers; screen_internal.h includes it with
 * the files' functions. Only src/ui/screen/ includes it. */

#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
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

#include "analysis/analyze.h"
#include "engine/clips.h"
#include "engine/control.h"
#include "engine/edit.h"
#include "engine/effects/convolver.h"
#include "engine/engine.h"
#include "engine/plan/plan.h"
#include "engine/pool.h"
#include "engine/stream.h"
#include "import/audio_clip.h"
#include "import/dawproject/dawproject.h"
#include "import/flp/flp.h"
#include "import/folder.h"
#include "import/impulses.h"
#include "import/preset.h"
#include "import/project.h"
#include "import/sample_load.h"
#include "import/sfz/sfz.h"
#include "import/smf/smf.h"
#include "import/syx.h"
#include "io/audio.h"
#include "io/driver.h"
#include "io/export.h"
#include "io/freeze.h"
#include "io/loader.h"
#include "io/plugins/plugins.h"
#include "io/plugins/vst3dev.h"
#include "io/plugins/vst3host.h"
#include "io/recorder.h"
#include "io/streamer.h"
#include "ui/arrange/arrange.h"
#include "ui/bands.h"
#include "ui/bars.h"
#include "ui/browser.h"
#include "ui/curve.h"
#include "ui/decay.h"
#include "ui/detailpaint.h"
#include "ui/envelope.h"
#include "ui/filterbank.h"
#include "ui/fmedit.h"
#include "ui/help.h"
#include "ui/inputs.h"
#include "ui/keys.h"
#include "ui/lanepaint.h"
#include "ui/layout.h"
#include "ui/levels.h"
#include "ui/lfoedit.h"
#include "ui/mapping.h"
#include "ui/midifile.h"
#include "ui/mixer.h"
#include "ui/modmatrix.h"
#include "ui/monitor.h"
#include "ui/onset.h"
#include "ui/paramlist.h"
#include "ui/picker.h"
#include "ui/projects.h"
#include "ui/projinfo.h"
#include "ui/rackmod.h"
#include "ui/recent.h"
#include "ui/record.h"
#include "ui/response.h"
#include "ui/roll.h"
#include "ui/settings.h"
#include "ui/shaper.h"
#include "ui/steps.h"
#include "ui/sysex.h"
#include "ui/taps.h"
#include "ui/templates.h"
#include "ui/tempolane.h"
#include "ui/timeedit.h"
#include "ui/transfer.h"
#include "ui/widths.h"
#include "ui/winframe.h"

/* the rows the screen gives each part */
#define DAW_SCREEN_BAR_H                                                       \
  1                  /* the menu bar's rows, the screen's widget under         \
                      */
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
#define DAW_SCREEN_LANES 256       /* the tracks the Arrangement shows */
#define DAW_SCREEN_PARAMS_OLD 1024 /* a device's, an editor's diffs */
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
/* menus.c's (refinements round 2): the grid (arg: view * 64 + what),
 * the tempo and the key, the Arrangement's clips, lanes and tracks, the
 * piano roll's notes, the devices */
enum {
  DAW_SCREEN_ACT_GRID_WIDTH = 200, /* what: the width */
  DAW_SCREEN_ACT_GRID_FIXED,       /* what: daw_arr_fixed's index */
  DAW_SCREEN_ACT_GRID_TRIPLET,
  DAW_SCREEN_ACT_GRID_SNAP,
  DAW_SCREEN_ACT_TEMPO_TYPE,  /* the transport's prompt */
  DAW_SCREEN_ACT_TEMPO_SCALE, /* arg: 2 doubled, -2 halved */
  DAW_SCREEN_ACT_TEMPO_AT,    /* a change at the menu's bar: its prompt */
  DAW_SCREEN_ACT_TEMPO_DROP,  /* arg: the segment */
  DAW_SCREEN_ACT_TEMPO_RAMP,  /* arg: the point * 2 + 1 ramps, + 0 steps */
  DAW_SCREEN_ACT_TEMPO_LANE,  /* the tempo lane shown / hidden */
  DAW_SCREEN_ACT_LOOP_BAR,
  DAW_SCREEN_ACT_LOOP_OFF,
  DAW_SCREEN_ACT_KEY_ROOT,  /* arg: 0 .. 11 */
  DAW_SCREEN_ACT_KEY_SCALE, /* arg: daw_scales' index */
  DAW_SCREEN_ACT_KEY_LOCK,
  DAW_SCREEN_ACT_KEY_FIT,
  DAW_SCREEN_ACT_ARR = 240,   /* arg: arranger.c's DAW_SCREEN_ARR_* */
  DAW_SCREEN_ACT_ROLL,        /* arg: roll_view.c's DAW_SCREEN_ROLL_* */
  DAW_SCREEN_ACT_DEV,         /* arg: DAW_SCREEN_DEV_* */
  DAW_SCREEN_ACT_DEV_ADD,     /* arg: the picker's entry */
  DAW_SCREEN_ACT_FREEZE_TAIL, /* arg: the ms, 0 auto (d9e) */
  DAW_SCREEN_ACT_RECOVER,     /* arg: 1 the autosave restored */
  DAW_SCREEN_ACT_BAR,         /* arg: menubar.c's */
  DAW_SCREEN_ACT_PICKER,      /* the picker opened */
};
/* what the Arrangement's menus do (daw_screen_arranger_act) */
enum {
  DAW_SCREEN_ARR_OPEN,
  DAW_SCREEN_ARR_CUT,
  DAW_SCREEN_ARR_COPY,
  DAW_SCREEN_ARR_PASTE,
  DAW_SCREEN_ARR_DUPLICATE,
  DAW_SCREEN_ARR_SPLIT,
  DAW_SCREEN_ARR_DELETE,
  DAW_SCREEN_ARR_LOOP,
  DAW_SCREEN_ARR_CLIP_MUTE,
  DAW_SCREEN_ARR_CLIP_RENAME,
  DAW_SCREEN_ARR_NEW_CLIP,
  DAW_SCREEN_ARR_MIDI_TRACK,
  DAW_SCREEN_ARR_AUDIO_TRACK,
  DAW_SCREEN_ARR_RETURN,
  DAW_SCREEN_ARR_GROUP,
  DAW_SCREEN_ARR_DELETE_TRACKS,
  DAW_SCREEN_ARR_RENAME,
  DAW_SCREEN_ARR_SAVE_PRESET,
  DAW_SCREEN_ARR_ARM,
  DAW_SCREEN_ARR_MUTE,
  DAW_SCREEN_ARR_SOLO,
  DAW_SCREEN_ARR_FOLD,
  DAW_SCREEN_ARR_TAKES,
  DAW_SCREEN_ARR_INPUT,
  DAW_SCREEN_ARR_REDUCED, /* Reduced Latency When Monitoring (d9c) */
  DAW_SCREEN_ARR_FREEZE,  /* frozen or not (d9e) */
  DAW_SCREEN_ARR_FLATTEN, /* d9f */
  DAW_SCREEN_ARR_BOUNCE,
  DAW_SCREEN_ARR_DEVICES,
  DAW_SCREEN_ARR_BROWSE,
  /* the time selection's (range_view.c) */
  DAW_SCREEN_ARR_RANGE_LOOP,
  DAW_SCREEN_ARR_RANGE_COPY,
  DAW_SCREEN_ARR_RANGE_CUT,
  DAW_SCREEN_ARR_RANGE_DELETE,
  DAW_SCREEN_ARR_RANGE_PASTE,
  DAW_SCREEN_ARR_RANGE_CLIP,
  /* ... over the song's time, every track (Ableton's) */
  DAW_SCREEN_ARR_TIME_DELETE,
  DAW_SCREEN_ARR_TIME_INSERT,
  DAW_SCREEN_ARR_TIME_CUT,
  DAW_SCREEN_ARR_TIME_PASTE,
  DAW_SCREEN_ARR_TIME_DUPLICATE,
  DAW_SCREEN_ARR_CLIP_MIDI, /* the clip as a MIDI file (m6b) */
  DAW_SCREEN_ARR_CLIP_CROP, /* an audio clip's file cut to what it plays */
  DAW_SCREEN_ARR_LANES,     /* the automation lane's chooser (auto_menu.c) */
  /* + k: DAW_UI_SHAPE k over the selection on its lanes (auto_view.c) */
  DAW_SCREEN_ARR_SHAPE = 200,
  /* + k: a segment's DAW_AUTO_SHAPE k, + DAW_SCREEN_CURVE_RESET its tension
   * none (the curve menu's, auto_view.c) */
  DAW_SCREEN_ARR_CURVE = 224,
  /* + 0: the tracks' colours taken off; + 1 + k: DAW_SCREEN_COLORS[k] */
  DAW_SCREEN_ARR_COLOR = 256,
  /* the same for the clip at the cursor */
  DAW_SCREEN_ARR_CLIP_COLOR = 512,
  /* + 0: a return's output into the master; + 1 + i: into group track i */
  DAW_SCREEN_ARR_INTO = 1024,
  /* + k: the lane chooser's target k shown (auto_menu.c) */
  DAW_SCREEN_ARR_LANE = 4096,
  DAW_SCREEN_ARR_LANE_END = 8192,
};
/* the piano roll's (daw_screen_roll_act) */
enum {
  DAW_SCREEN_ROLL_ADD,
  DAW_SCREEN_ROLL_DELETE,
  DAW_SCREEN_ROLL_DUPLICATE,
  DAW_SCREEN_ROLL_QUANTIZE,
  DAW_SCREEN_ROLL_ALL,
  DAW_SCREEN_ROLL_NONE,
  DAW_SCREEN_ROLL_UP, /* a semitone, or a degree locked */
  DAW_SCREEN_ROLL_DOWN,
  DAW_SCREEN_ROLL_OCT_UP,
  DAW_SCREEN_ROLL_OCT_DOWN,
  DAW_SCREEN_ROLL_DRAW,
  DAW_SCREEN_ROLL_COPY,
  DAW_SCREEN_ROLL_CUT,
  DAW_SCREEN_ROLL_PASTE,
  DAW_SCREEN_ROLL_FIT,       /* out of key into it (the selected, else all) */
  DAW_SCREEN_ROLL_VEL = 100, /* + the velocity in 1/8ths (1 .. 8) */
  DAW_SCREEN_ROLL_LANE_CC = 199, /* a new lane: its CC number typed */
  DAW_SCREEN_ROLL_LANE = 200,    /* + k: the new-lane menu's lane k */
  DAW_SCREEN_ROLL_SYX = 300,     /* + k: the SysEx lane's file k (m5c) */
};
/* a device's (daw_screen_device_act) */
enum {
  DAW_SCREEN_DEV_BYPASS,
  DAW_SCREEN_DEV_REMOVE,
  DAW_SCREEN_DEV_GROUP,
  DAW_SCREEN_DEV_PRESET,
  DAW_SCREEN_DEV_EDIT,
  DAW_SCREEN_DEV_CONFIGURE,
  DAW_SCREEN_DEV_PICKER,
  DAW_SCREEN_DEV_FOLD,
  DAW_SCREEN_DEV_CHAIN_ADD,    /* a rack's: an empty chain at its end */
  DAW_SCREEN_DEV_CHAIN_REMOVE, /* the chain it shows taken out */
  DAW_SCREEN_DEV_SC_TAP,       /* its sidechain post FX <-> post mixer */
  DAW_SCREEN_DEV_RACK_LIST,    /* a rack's chain list shown or hidden */
  DAW_SCREEN_DEV_RACK_KNOBS,   /* a rack's own knobs shown or hidden */
  DAW_SCREEN_DEV_PORT,         /* a MIDI Out's port picked (m4a) */
  DAW_SCREEN_DEV_AUDIO,        /* an External Instrument's input (m4c) */
  DAW_SCREEN_DEV_LEFT,         /* a place back along its chain */
  DAW_SCREEN_DEV_RIGHT,        /* ... on */
  DAW_SCREEN_DEV_SECTION = 64, /* + the type's group: folded or not */
  DAW_SCREEN_DEV_SPLIT = 128,  /* + an effect rack's DAW_RACK_SPLIT_MODE */
  /* + 0: an effect rack's modulators hear its own track; + 1 + i: track
   * i's notes (d13b) */
  DAW_SCREEN_DEV_NOTES = 1024,
  /* + 0: no sidechain; + 1 + i: track i's audio */
  DAW_SCREEN_DEV_SIDECHAIN = 2048,
};

/* a track's stretch of a time selection copied (range_view.c): which
 * track (from the first selected; the ruler's: its index), its kind,
 * its clips (starts from the selection's), its lanes' stretches */
/* a monitor on screen: its analysis and the picture last sent (monitor_view.c)
 */
#define DAW_SCREEN_MONS 16
#define DAW_SCREEN_BANDS 8
/* a band display's band as an image (bands_view.c) */
typedef struct {
  unsigned char *rgba, *shown;
  size_t cap;
  int w, h, flip;
  uint64_t key; /* daw_screen_img_same()'s: what was last painted */
  int same;     /* this frame's is that: no paint, no compare */
} DAW_SCREEN_BAND_IMG;
typedef struct {
  uint32_t id; /* the device's */
  DAW_MON_VIEW *view;
  long long seen, last_ms;
  unsigned char *rgba, *shown;
  size_t cap;
  int w, h, cols, flip;
} DAW_SCREEN_MON;

typedef struct {
  int track;
  DAW_TRACK_KIND kind;
  DAW_CLIP **clips;
  size_t n;
  DAW_TIME_ENV *envs;
  size_t n_envs;
} RANGE_ROW;

typedef struct {
  uint8_t pitch;
  long long off_ms;
} PENDING;

/* the lanes in pixels (lane_view.c): an image a visible lane, the thin
 * marks */
#define DAW_SCREEN_LANE_IMAGES 128
typedef struct {
  CTUI_GFX_KITTY_IMAGE *img;
  uint64_t key;
  int shown;
} DAW_SCREEN_LANE_IMG;
/* where the terminal crops a put (ctui_gfx_kitty_put_src_ok()): a lane as
 * tiles instead, strips DAW_SCREEN_TILE_PX wide of the whole lane's height
 * at the timeline's columns, held at the terminal and shown by a cropped
 * put each -- moving along or down the timeline puts them again, paints
 * only the tiles coming into view; the ones out of it stay, while they fit
 * DAW_SCREEN_TILE_BYTES, for coming back */
#define DAW_SCREEN_TILES 1024
#define DAW_SCREEN_REST_MS 150 /* a wheel's rest rounds off, still */
#define DAW_SCREEN_TILE_PX 512
#define DAW_SCREEN_TILE_BYTES (96u << 20)
typedef struct {
  CTUI_GFX_KITTY_IMAGE *img;
  uint64_t key;  /* what it shows: the lane's, the tile's place (0 none) */
  unsigned used; /* the frame it was last shown in */
  size_t bytes;  /* its pixels' */
  int put;       /* shown, by its put: where (row col cols rows, the crop) */
  int at[8];
  int spill; /* the put's in the lanes' layer's spill row (arr_glide.c) */
} DAW_SCREEN_TILE;
typedef struct {
  CTUI_GFX_KITTY_IMAGE *img;
  int shown, col, off, row, rows;
  unsigned clears;
  uint8_t rgb[3];
} DAW_SCREEN_MARK;
/* a list the DAW draws itself gliding to its first row (arr_glide.c's
 * daw_screen_list_glide()): ctui's ease, the length it was for (another,
 * a folder or a search: there at once), the press it last landed at;
 * while it moves this frame's pixels up, where it is, and the cells of
 * the row under it (the incoming entry's drawn there meanwhile) */
#define DAW_SCREEN_LIST_W 512 /* the widest list that glides */
typedef struct {
  CTUI_GLIDE g;
  int n;
  unsigned land;
  int dy, live, row, col, rows, cols;
  CTUI_CELL under[DAW_SCREEN_LIST_W]; /* the row under it, put back */
} DAW_SCREEN_LGLIDE;
/* an audio clip's waveform in pixels (detail_view.c) */
typedef struct {
  const DAW_CLIP *clip; /* what from and fpp are of */
  int whole;            /* of its whole sample (cv_whole) */
  double from, fpp;     /* fpp 0: fit */
  CTUI_GFX_KITTY_IMAGE *img;
  uint64_t key;
  int shown;
  float *raw; /* the samples in view, mono */
  const DAW_SAMPLE *raw_smp;
  int64_t raw_base, raw_n, raw_cap;
  int64_t raw_ask, raw_ask_n; /* what was asked for, as the clip plays it */
  uint32_t raw_fx;            /* of it: reversed, inverted */
} DAW_SCREEN_DETAIL;
typedef struct {
  int on; /* kitty: the terminal takes them */
  DAW_SCREEN_LANE_IMG img[DAW_SCREEN_LANE_IMAGES];
  DAW_SCREEN_MARK cursor, playhead;
  uint8_t *lines; /* the grid's, per px (tiles: a tile's, per tile in view) */
  int lines_cap;
  DAW_SCREEN_TILE tile[DAW_SCREEN_TILES];
  unsigned frame;    /* lane_view.c's, counting */
  size_t tile_bytes; /* every tile's pixels */
  int tiled;         /* the last frame's lanes were tiles */
} DAW_SCREEN_PX;

typedef struct {
  DAW_PROJECT *p;
  DAW_ENGINE *e;
  DAW_DRIVER *d;
  /* undo (d3a): every edit a command; a knob's turns joined while the
   * gesture lasts (a new one: a drag, another knob) */
  DAW_HISTORY *h;
  uint64_t gesture;
  /* a DAW_PARAM_REBUILD knob dragged: the song built again when the drag
   * ends */
  int rebuild;
  /* the project's folder (ctrl+S saves there; empty: not saved yet), its
   * name; a quit asked once with unsaved changes, File > New the same */
  char dir[4096];
  char title[256];
  int quit_asked, new_asked;
  /* the window of its own (-w with no ctui-host: ctui's vk/host.h, built
   * in with DAW_OWN_WINDOW), NULL in a terminal or over a link */
  struct CTUI_HOST *window;
  /* its text at 100 %, not the desktop's scale for the output (View's
   * Desktop scaling off; config.json's "desktop_scaling": false) */
  int native_scale;
  /* the glyphs its font lacks, from the system's (glyphs.c), NULL none */
  struct DAW_SCREEN_GLYPHS *glyphs;
  /* or ctui-host's over a link (a ctui-term pane's too); the title either
   * was last given (the project's name, a dot while unsaved) */
  struct CTUI_HOSTWIN *hostwin;
  char win_title[300];
  /* its frame on the menu bar's row (winframe.h): drawn this frame (the
   * frame ours, not fullscreen), the window maximized, its keyboard
   * focus; the row's layout; the button under the pointer and the one
   * pressed (DAW_UI_FRAME_*); the look's pictures under it (the
   * buttons, the load meter: the bar's widget's, not the screen's) */
  int framed, maximized, win_active;
  DAW_UI_FRAME winframe;
  int frame_hover, frame_pressed;
  CTUI_DRAWN_UNDER bar_under;
  CTUI_APP app;
  CTUI_WIDGET w;
  int look_on;
  CTUI_LOOK look;
  /* the look's pictures under the text (the groups' wells), put afresh
   * every frame */
  CTUI_DRAWN_UNDER under;
  /* the lanes in pixels (lane_view.c), kitty's only */
  CTUI_WIDGET lanes_w;
  CTUI_WIDGET bar_w;   /* the menu bar */
  CTUI_WIDGET popup_w; /* the popup menus, over everything */
  DAW_SCREEN_PX px;
  DAW_SCREEN_DETAIL cz;
  CTUI_CELL text, dim, frame, sel, accent, warn;
  /* a dialog being drawn (the overlays, screen_frame.c): its cells on
   * dialog_bg where they'd be on the terminal's (daw_screen_put) */
  int dialog;
  unsigned char dialog_bg[3];
  CTUI_CELL zone[3]; /* a level meter's: green, yellow, red */
  CTUI_CELL spec;    /* an EQ's spectrum behind its curve */

  int track;       /* the selected one's index */
  int lane_take;   /* its take lane selected (d4d), -1 its own lane */
  uint32_t sel_id; /* its id */
  /* the tracks hearing the MIDI in and the keyboard (daw_screen_route,
   * m3: ui/inputs.h's daw_ui_midi_listen), as last sent */
  DAW_ENGINE_LISTENER listen[DAW_ENGINE_LISTENERS];
  size_t n_listen;
  uint32_t ahead_kept; /* the track last asked to be kept live (a4) */
  struct {
    uint32_t id;
    int chain;
  } shown[DAW_UI_PANELS];
  int n_shown;
  DAW_UI_LAYOUT lo;
  int area_row, area_col, area_w, area_h, scroll;
  /* the focused knob last brought into view: the view follows the focus
   * only when it moves (a scrollbar or the wheel may leave it off) */
  int focus_seen;
  /* a scrollbar dragged: SB_LANES the lanes' (its last column), SB_CHAIN
   * the devices' (the area's last row) */
  enum { SB_NONE, SB_LANES, SB_CHAIN, SB_TIME } sb_drag;
  /* the overviews' maps (daw_screen_overview), one drawn at a time */
  uint32_t *mini;
  size_t mini_cap;
  int focus; /* a slot, -1 none */

  /* a knob dragged up / down (a matrix row's amount: across, from x0; a
   * picture's handle, drag_handle: to the pointer along its track) */
  int drag, drag_slot, drag_y0, drag_px, drag_fine, drag_across, drag_x0;
  int drag_handle;
  /* a node's two parameters set as one step: the first's index + 1, the
   * undo's key for both (0: each its own); where a node was grabbed, the
   * cells from the pointer to it (across, up) */
  uint32_t key_param;
  double grab_x, grab_y;
  /* a graphic EQ's bars drawn (.draw handles): the column and the height
   * set last, -1 none yet */
  int draw_col;
  double draw_up;
  /* alt held: the depth of mroute's route dragged instead (d13b), from
   * depth0 */
  int drag_depth;
  float depth0;
  double drag_norm0;
  long long click_ms;
  int click_slot;
  /* a device's title (-8 in click_slot) or one of its groups' names (-9)
   * clicked last: which (a double click folds it) */
  uint32_t click_dev;
  int click_group;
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
    TYPE_MIXER,    /* the Mixer's strip with the keys: its volume */
    TYPE_TEMPO,    /* the tempo and meter where the playhead is ("128 3/4") */
    TYPE_TEMPO_AT, /* a change from the bar at tempo_at */
    TYPE_DEPTH,    /* a rack modulator's route's depth (mroute, d13b) */
    TYPE_TRACK_PRESET,
    TYPE_LIBRARY_PRESET,
    TYPE_CLIP_NAME,
    TYPE_LANE_CC, /* the roll's new lane: a CC's number (roll_lane.c) */
    TYPE_TEMPLATE /* File > Save as template...: its name */
  } typing_for;
  int64_t tempo_at;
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
  DAW_UI_MPE_SEEN mpe_seen; /* m7 e5a: MPE's configuration heard */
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
  /* MIDI out (m4a): the hardware's MIDI ports (refreshed with the
   * sources), the MIDI patch last sent; the picker for a MIDI Out's port
   * (the input picker's box, in_device its device's id; 0 an audio
   * track's input) */
  DAW_DRIVER_PORT ports[DAW_DRIVER_PORTS];
  DAW_UI_PORT ui_ports[DAW_DRIVER_PORTS];
  size_t n_ports;
  char mpatch[DAW_DRIVER_MIDI_OUTS][96];
  size_t n_mpatch;
  uint32_t in_device;
  long long mdelay_ms;
  /* MIDI in (m3): the hardware's MIDI sources (refreshed with the
   * sources), the input patch last sent; the picker for a MIDI track's
   * input (in_track's; the box's), its port picked first (in_midi 1),
   * then its channel (2: in_midi_port the port's choice, -1 every port,
   * -2 the keyboard), an MPE zone's bend range last (3: in_midi_zone the
   * zone picked) */
  DAW_DRIVER_PORT msrcs[DAW_DRIVER_PORTS];
  DAW_UI_PORT ui_msrcs[DAW_DRIVER_PORTS];
  size_t n_msrcs;
  char mipatch[DAW_MIDI_IN_SLOTS][96];
  size_t n_mipatch;
  int in_midi, in_midi_port, in_midi_zone;
  /* the librarian (m5b; sysex_view.c): its box open, receiving a port's
   * dump or sending a .syx (its messages, the job the engine sends,
   * whether it's going: the messages kept until it's done); the port's
   * line and name, the slot the patch gave it (0xff none: an in slot
   * 1-based, an out slot 0-based); the name typed to save under */
  struct {
    int on, send, sel, naming, sending;
    uint8_t slot;
    char port[96];
    DAW_UI_DUMP dump;
    DAW_SYX syx;
    char file[1024];
    DAW_ENGINE_SYSEX job;
    double gap_ms;
    char name[128];
  } sx;
  /* the MIDI outputs' list (m4b; the picker's box again): the clock on
   * or off per port, the box open on it; an External Instrument's Audio
   * From (m4c: in_device's source, the box the input picker's) */
  int in_clock, in_audio;
  /* recording (d4b): the record button, the count-in (0 off, 1 or 2
   * bars), punch on the loop brace, the manual offset (config.json's
   * record_offset_ms), the writer and the take it's recording (NULL
   * none; the recorder's) */
  int rec, count_in, punch;
  double rec_offset_ms;
  DAW_RECORDER *recorder;
  DAW_LOADER *loader; /* the slow work off this thread (u1) */
  /* the clips' renders posted to it and those that failed (tonal_jobs.c:
   * a render no clip wants any more is cancelled, a failed one not
   * asked for again) */
  struct {
    const DAW_PROJECT *p;
    uint64_t key;
    int failed, wanted;
  } *tonal;
  size_t n_tonal, cap_tonal;
  /* an import done while a save waited for the loads (u1f): opened at
   * the next tick */
  int in_wait;
  DAW_PROJECT *opened;
  char opened_name[256], opened_dir[4096];
  size_t opened_lines;
  int opened_as_is;     /* a project's folder opened, not an import */
  int opened_recovered; /* an autosave's: unsaved from the start */
  int opened_untitled;  /* a template's: a new project, no folder */
  /* the autosave (autosave_view.c): every auto_ms (config.json's
   * "autosave", seconds; 0 never), the command it was written at, its
   * file while there is one, one left over and offered */
  long long auto_ms, auto_last;
  uint64_t auto_serial;
  char auto_file[4096], auto_old[4096];
  /* the Projects view (session 90; ctrl+O, and at the start without a
   * song): over everything while pj_on; pj_ask once Enter met unsaved
   * changes; a click's time and row (a double click opens) */
  int pj_on, pj_ask, pj_rows;
  DAW_SCREEN_LGLIDE pj_glide;
  DAW_PROJECTS pj;
  long long pj_click_ms;
  int pj_click_row;
  /* the start screen (start_view.c; at the start without a song, File >
   * Start screen): over everything while sv_on -- the recent projects
   * (ui/recent.h) and the actions, the column picked (0 the recent, 1 the
   * actions) and each's cursor; sv_ask once Enter met unsaved changes; a
   * click's time and row (a double click opens); the box as drawn; the
   * templates (ui/templates.h), as many as the box shows */
  int sv_on, sv_col, sv_cur[2], sv_scroll, sv_ask, sv_rows;
  DAW_SCREEN_LGLIDE sv_glide;
  DAW_RECENT sv_recent;
  DAW_TEMPLATE sv_tpl[DAW_TEMPLATES];
  int sv_n_tpl, sv_tpl_shown;
  /* File > Save as template...: the name a template has, asked over once */
  char tpl_over[256];
  long long sv_click_ms;
  int sv_click_row;
  int sv_x, sv_y, sv_w, sv_h, sv_split;
  /* the Settings view (settings_view.c; File > Settings..., ctrl+,): over
   * everything while set_on */
  int set_on, set_x, set_y, set_w, set_h; /* the box, as drawn */
  unsigned look_serial; /* a look changed in the session: pictures again */
  DAW_SETTINGS set;
  DAW_SCREEN_LGLIDE keys_glide; /* Settings > Keys' list */
  /* the global commands' keys (keys_view.c: config.json's "keys" over
   * ui/actions.h's defaults); act: the key being handled's command (-1
   * none), key: it before chord() (what the Keys section takes); act_menu:
   * each command's first key as the menus spell it */
  DAW_ACTMAP keymap;
  int act, key_ok;
  DAW_KEY key;
  char act_menu[DAW_ACTS][32];
  DAW_TAKE *take;

  /* the keys' help ('?'): shown over everything while help is set */
  int help, help_scroll, help_n;
  DAW_HELP_LINE help_lines[DAW_HELP_MAX];
  DAW_HELP_BOX help_box;

  /* the browser (ctrl+B): open, the keys its, an empty pad picked for
   * the next sample (-1 none) */
  DAW_BROWSER br;
  DAW_SCREEN_LGLIDE br_glide; /* its entries gliding (browser_view.c) */
  int br_on, br_focus;
  int pad_note;
  long long preview_until; /* the driver kept going while a preview plays */
  long long moving_until;  /* frames drawn on till then: meters falling */
  /* idle (nothing moving): the tick draws when what it handles changed
   * (idle_sig), the last frame showed something live that changed (a
   * picture's pixels, an LFO: live), or idle_ms ago at the latest */
  int live_drawn;
  long long idle_ms;
  uint64_t idle_sig;
  DAW_STREAMS *streams;
  DAW_STREAMER *streamer;
  DAW_HOST host;
  /* the threads an export's, a freeze's or a bounce's ops run on
   * (config.json's "threads": 0 or missing a physical core each, 1
   * none; notes/daw-threads.md p2), NULL one */
  DAW_POOL *pool;
  /* the live songs' threads (the same count at most, as many as the song
   * needs; the driver's: realtime as its thread -- p3), NULL one */
  DAW_POOL *live;
  uint32_t quantum; /* the driver's while active, as asked */
  /* a plugin's parameters (d6c2: 'c'): open, the device's id, the list */
  int plist_on;
  uint32_t plist_dev;
  DAW_UI_PLIST plist;
  DAW_SCREEN_LGLIDE plist_glide;
  /* the Plugins place's list (io/plugins/plugins.c's, as the browser shows it)
   */
  DAW_BROWSER_PLUGIN_INFO *plugin_info;
  size_t n_plugin_info;

  /* the device picker ('a'): open, its entries and rows (ui/picker.h),
   * the menus' items made from it (ours, a submenu per category); a
   * device whose first knob takes the focus at the next layout */
  int picking;
  DAW_PICKER pk;
  CTUI_POPMENU_ITEM pick_menu[DAW_UI_PICK_MAX];
  uint32_t focus_dev;
  /* the device selected with none of its knobs focused (its title, its
   * picture or its panel clicked, one folded; 0 none; a focused knob's
   * is, without this), and its panel's column when last in view */
  uint32_t dev_sel;
  int dev_sel_col;

  /* the Arrangement (d3b): the view, the lanes shown, the cursor (the
   * insert marker on the selected track: what's under it is the clip
   * selected), the other end of the tracks selected (-1: the one), which
   * part has the keys, the playhead followed (the loop's the project's) */
  DAW_ARR_VIEW view;
  DAW_ARR_WHEEL wheel; /* the Arrangement's: the wheel's rests */
  uint64_t wheel_at;   /* its last scroll down or up (arr_glide.c's rest) */
  /* the Arrangement gliding to its view on scroll layers (arr_glide.c):
   * the position drawn, in px (the view's left / zoom columns, top
   * rows), its last step, what it was measured in (another zoom, cell or
   * lane height lands at once); this frame's view as drawn (moving: on
   * layers, a row and a column wider -- swapped in while it's drawn,
   * ext) and the pixels it's drawn left and up by; land: a press, the
   * next frame there at once. A wheel's rest short of a row is drawn as
   * pixels down from the top (on layers, settled too) until it rounds to
   * a row, DAW_SCREEN_REST_MS after the last scroll or at a press */
  struct {
    double x, y;
    uint64_t at_ns;
    int on, cw, ch, lane_h;
    int64_t zoom;
    int live, moving, ext, dx, dy, land;
    DAW_ARR_VIEW shown, keep;
  } glide;
  /* the devices' row the same way across (arr_glide.c): its position in
   * px (scroll columns), the track it was for (another lands at once),
   * this frame's columns as drawn and the pixels left of them */
  struct {
    double x;
    uint64_t at_ns;
    int on, cw, track;
    int live, ext, dx, land, shown, keep;
  } cglide;
  /* the piano roll the same way both ways (arr_glide.c): its position in
   * px (the time's left / zoom columns, rows down from pitch 127), the
   * clip and what it was measured in (another lands at once), this
   * frame's view as drawn and the pixels left and up of it */
  struct {
    double x, y;
    uint64_t at_ns;
    int on, cw, ch;
    int64_t zoom;
    const DAW_CLIP *clip;
    int live, ext, dx, dy, land;
    DAW_ROLL_VIEW shown, keep;
  } rglide;
  unsigned list_land; /* a press: every list's glide there at once */
  /* a fine scroll (screen_mouse.c): its rest short of a whole click for
   * everything else, the event itself while its clicks go round (the
   * Arrangement takes it as it is, once) */
  int wheel_rest;
  int wheel_x_rest; /* sideways, short of a step (daw_screen_wheel_x()) */
  const CTUI_MOUSE_EVENT_DATA *fine;
  int fine_took;
  DAW_ARR_LANE lanes[DAW_SCREEN_LANES];
  int n_lanes;
  int zoomed;                 /* the track Auto Zoom enlarged, + 1 */
  int fit_back;               /* the lanes' rows before alt+H fitted them */
  DAW_UI_ENV_BOARD env_board; /* a stretch of automation copied */
  /* a track's height dragged by its header's edge */
  struct {
    int on, track, rows0, y0;
  } he;
  int64_t cursor;
  int anchor;
  int bar_open; /* the menu bar's title opened, -1 none */
  int picks;    /* tracks with DAW_TRACK.picked: selected one by one, 0 none */
  enum { PANE_ARRANGE, PANE_DEVICES } pane;
  int follow, reveal;
  DAW_CLIP *board; /* the clipboard: a clip copied (ctrl+C, ctrl+X) */
  /* a time selection (range_view.c, ctrl+drag): [a, b) on tracks
   * first..last, or every track (all: the ruler's); its drag -- from
   * tick0 (col0) on lane k0, the modifiers but ctrl (alt: off the grid);
   * the range copied last (rows, all, its length, the tempo's stretch
   * when all: rb.n 0 none; the clip's board and it are never both
   * kept); a file from the browser for the selection (an audio track's:
   * fill) */
  struct {
    int on, drag, moved, all, first, last, k0, col0;
    unsigned mods;
    int64_t a, b, tick0;
  } rs;
  struct {
    RANGE_ROW *row;
    int n, all;
    int64_t length;
    DAW_TIME_TEMPO tempo;
  } rb;
  struct {
    int on;
    uint32_t track;
    int64_t a, b;
  } fill;
  /* the part under the Arrangement: the devices, or a clip's notes (the
   * piano roll, d3c: shift+Tab) -- the clip, its view, the notes
   * selected, the cursor (a pitch, a tick from the clip's start), a
   * note's drag (how, the note pressed, where from, how far) */
  enum { DETAIL_DEVICES, DETAIL_CLIP, DETAIL_LFO, DETAIL_FM } detail;
  DAW_CLIP *roll_clip;
  int cv_sel; /* an audio clip's control picked (clip_view.c) */
  /* its warp marker picked (-1 none), what a drag moves (d7b: a marker;
   * a fade's length or curve: clip_view.c's DRAG_*); a curve's drag's
   * start: the pointer (in the waveform's heights) and the curve */
  int cv_marker, cv_mdrag;
  int cv_whole; /* the whole sample shown: its start / end edited (se2) */
  double cv_y0;
  float cv_curve0;
  DAW_ROLL_VIEW roll;
  DAW_ROLL_SEL rsel;
  int rpitch;
  int64_t rtick;
  DAW_UI_STEP step; /* step input's keys held (roll_view.c) */
  struct {
    int on, kind, note, moved, dp, row0;
    int steps; /* dp as degrees of the key, locked */
    int64_t tick0, dt;
  } nd;
  /* a rubber band (nd.kind DAW_ROLL_HIT_EMPTY, Ableton's): its corners
   * in ticks and pitches, what was selected before it, on once dragged */
  struct {
    int on, p0, p1;
    int64_t t0, t1;
    DAW_ROLL_SEL base;
  } band;
  /* notes copied (ctrl+C in the roll), their curves with them */
  DAW_CLIP *notes_board;
  /* the roll's draw mode (b, Ableton's B: a press draws a note, a press
   * on one takes it out); a velocity dragged in its row -- the note, where
   * from (px or rows), its velocity then */
  int roll_draw;
  struct {
    int on, note, px, y0;
    float v0;
  } vd;
  /* the roll's panel (m2, roll_lane.c): a clip lane shown instead of the
   * velocities (rlane_on), the keys its (shift+A), a point dragged (its
   * index in the lane) */
  int rlane_on, rlane_keys;
  DAW_ROLL_LANE rlane;
  struct {
    int on, at;
  } ld;
  /* the SysEx lane's (m5c, roll_sysex.c): the .syx files its Enter
   * offered, from the SysEx folder */
  char rsx_dir[4096];
  char rsx_file[24][DAW_UI_SYSEX_NAME];
  int n_rsx_file;
  /* where it is: the ruler's row, the lanes' first row and their rows,
   * the timeline's first column and width; the separator's row over the
   * devices, their rows (-1: as many as three rows of knobs take) */
  int ruler_row, lane_row, lane_rows, tl_col, tl_w, sep_row;
  int chain_h, sep_drag;
  /* a clip dragged: how (a DAW_ARR_HIT_CLIP* kind), the clip and its
   * track, where it was and the tick taken, where it would go; on a take
   * lane (take >= 0) a range comped, to_start .. to_end; a fade's handle
   * instead (fade: lanepaint.h's DAW_LANE_FADE_* + 1, 0 none), the
   * pointer's y and the curve when it was taken, the body's px high */
  struct {
    int on, kind, track, to_track, moved, take;
    DAW_CLIP *clip;
    int64_t tick0, start0, end0, to_start, to_end;
    int fade, fade_y0, fade_body;
    float curve0;
  } cd;
  /* a track's header dragged: where it'd land (to, parent as
   * daw_arr_tracks_move), the screen row of the line drawn, the track a
   * press inside a selection of several selects alone if it isn't
   * dragged after all (+ 1, 0 none); a device's title dragged (id, 0
   * none) */
  struct {
    int on, moved, to, parent, row, alone;
  } tmove;
  uint32_t dev_drag;
  /* the pointer of that drag, once it moved (dev_moved): the area's row,
   * the screen's column */
  int dev_moved, dev_row, dev_col;
  int br_typing; /* the browser's search taking the keys */

  /* the Mixer (d5a): shown in the Arrangement's place (Tab), its strips,
   * the master's taking the keys (past the last track), each strip's
   * held peaks (by track index + 1, 0 the master's; left, right), a
   * fader or pan dragged (track -1: the master's; what: a
   * DAW_UI_MIXER_* param; where from, the travel's px) */
  int mixer, mix_master;
  /* the control on the strip with the keys that ↑ ↓ move: a DAW_UI_MIXER_*
   * param, or DAW_SCREEN_MIX_SEND + k (d5b); held: a click or alt+↑ ↓
   * took it, the wheel turns it (over it only; elsewhere the strips
   * scroll), a click off it or Esc lets go */
  int mix_ctl, mix_held;
  DAW_MIX_VIEW mix;
  DAW_MIX_HOLD holds[DAW_MIX_STRIPS][2];
  struct {
    int on, track, what, y0, px, range, fine;
    double norm0;
    float *from; /* each track's value at the start, when they move together */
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
    int on, track, point, curve, px, y0, trim;
    float c0;
  } ad;

  /* the export (d5d): its dialog open, the row with the keys, each row's
   * choice, the path (being typed), the render running and its own
   * streamer (pumped by hand) */
  struct {
    int on, row, editing;
    int waiting; /* started, for the loads to be done first */
    /* the path asked about replacing, the files that were there */
    char over[4096];
    int over_n;
    int pick[10];
    char path[4096];
    DAW_EXPORT *x;
    DAW_STREAMS *streams;
    DAW_STREAMER *streamer;
    DAW_HOST host;
    /* the render's own thread (x is its until it's joined): asked to
     * stop, how it ended (1 still rendering, 0 done, -1 failed: why in
     * err, read after), how far in millionths */
    pthread_t thread;
    int threaded;
    atomic_int quit, state;
    atomic_uint done_ppm;
    char err[512];
  } ex;
  /* Export MIDI (m6b, midiexport_view.c): its box open, the row with the
   * keys, the range picked (1 the loop), the path (being typed), the clip
   * it's for (NULL the song) and the path asked about replacing */
  struct {
    int on, row, editing, pick;
    const DAW_CLIP *clip;
    char path[4096];
    char over[4096];
  } mx;
  /* Project info (info_view.c): its box open, the row with the keys, the
   * field being typed (its text, put in on Enter) */
  struct {
    int on, row, editing;
    char text[DAW_UI_INFO_TEXT];
  } nf;

  /* a freeze rendering (d9e): its track, its file, its own streamer as
   * the export's */
  struct {
    DAW_FREEZE *f;
    int waiting; /* track_id's, for the loads to be done first */
    int bounce;  /* d9f: to a new track, not frozen */
    uint32_t track_id;
    char path[4096];
    DAW_STREAMS *streams;
    DAW_STREAMER *streamer;
    DAW_HOST host;
  } fz;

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
    /* the racks whose modulators can move it, innermost first (d13b) */
    DAW_DEVICE *racks[4];
    int n_racks;
    int into; /* the add menu of dev's empty chain's [+] */
  } mfor;
  /* the rack a picker opened from its empty chain's [+] adds into (its
   * id; 0: after the focused device) */
  uint32_t pick_after;
  /* a rack modulator's route whose depth is typed (d13b): the rack's id,
   * the modulator, the target's id and parameter */
  struct {
    uint32_t rack, dev, param;
    int k;
  } mroute;
  DAW_LIBRARY *library; /* the Library place's scan */
  CTUI_POPMENU_ITEM menu_items[32], menu_sub[8][64];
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

  /* the transport bar's tempo, meter and key (where drawn: a click's), a
   * tempo dragged -- the segment's tick, where from, its BPM then; the
   * menus' context -- the tick and view (0 the Arrangement, 1 the roll)
   * a right click was on */
  int bpm_col, bpm_w, meter_col, meter_w, key_col, key_w;
  struct {
    int on, moved, x0;
    int64_t tick;
    uint32_t bpm0;
  } td;
  /* the tempo lane (tempo_view.c): its first row (-1 not shown), a point
   * dragged in it -- where it is, the BPM range kept while it moves */
  int tempo_row;
  struct {
    int on;
    int64_t tick;
    uint32_t lo, hi;
  } tl;
  int64_t menu_tick;
  int menu_view;
  int menu_point; /* the curve menu's point (auto_view.c), -1 none */

  /* the monitors on screen (monitor_view.c) */
  DAW_SCREEN_MON mon[DAW_SCREEN_MONS];
  /* the band displays on screen, their readings as shown (bands_view.c):
   * by device, the one longest unseen reused */
  struct {
    uint32_t id;
    long long seen, last_ms;
    DAW_UI_BANDS_SHOWN v;
    /* a band's bars as an image (kitty): the pixels painted, the ones in
     * the file last sent (of the two it flips between) */
    DAW_SCREEN_BAND_IMG img[DAW_UI_BANDS_MAX];
  } bands[DAW_SCREEN_BANDS];
  long long bands_tick;
  /* the EQ curves on screen (curve_view.c), by device: the spectrum of
   * what it puts out, as an image (kitty) */
  struct DAW_SCREEN_CURVE {
    uint32_t id;
    long long seen, last_ms;
    DAW_MON_VIEW *spectrum;
    DAW_SCREEN_BAND_IMG img;
    /* the curve's two layers (ui/curve.h), what they were painted from,
     * the spectrum's tops the image shows (-1: not known) and the image
     * they're in */
    unsigned char *under, *over;
    int *top, *was;
    size_t cap;
    uint64_t layers_key;
    const unsigned char *composed;
  } curves[DAW_SCREEN_BANDS];
  long long curves_tick;
  /* the transfer curves on screen (transfer_view.c), by device: their
   * readings as shown, as an image (kitty) */
  struct {
    uint32_t id;
    long long seen, last_ms;
    DAW_UI_TRANSFER_SHOWN v;
    DAW_SCREEN_BAND_IMG img;
  } transfers[DAW_SCREEN_BANDS];
  long long transfers_tick;
  /* the graphic EQs' bars on screen (bars_view.c), by device: the
   * spectrum of what it puts out, as an image (kitty) */
  struct {
    uint32_t id;
    long long seen, last_ms;
    DAW_MON_VIEW *spectrum;
    DAW_SCREEN_BAND_IMG img;
  } bars[DAW_SCREEN_BANDS];
  long long bars_tick;
  /* the vocoders' filterbanks on screen (fbank_view.c), by device: their
   * readings as shown, as an image (kitty) */
  struct {
    uint32_t id;
    long long seen, last_ms;
    DAW_UI_FBANK_SHOWN v;
    DAW_SCREEN_BAND_IMG img;
  } fbanks[DAW_SCREEN_BANDS];
  long long fbanks_tick;
  /* the saturators' curves on screen (shaper_view.c), by device: their
   * readings as shown, as an image (kitty) */
  struct {
    uint32_t id;
    long long seen, last_ms;
    DAW_UI_SHAPER_SHOWN v;
    DAW_SCREEN_BAND_IMG img;
  } shapers[DAW_SCREEN_BANDS];
  long long shapers_tick;
  /* the gain tools' levels on screen (levels_view.c), by device: their
   * readings as shown, as an image (kitty) */
  struct {
    uint32_t id;
    long long seen, last_ms;
    DAW_UI_LEVELS_SHOWN v;
    DAW_SCREEN_BAND_IMG img;
  } levels[DAW_SCREEN_BANDS];
  long long levels_tick;
  /* the transient shapers' pictures on screen (onset_view.c), by device:
   * their history as shown, the shape's and the history's images (kitty) */
  struct {
    uint32_t id;
    long long seen, last_ms;
    DAW_UI_ONSET_SHOWN v;
    DAW_SCREEN_BAND_IMG img[2];
  } onsets[DAW_SCREEN_BANDS];
  long long onsets_tick;
  /* the delays' repeats on screen (taps_view.c), by device: worked out
   * once a setting, as an image (kitty) */
  struct {
    uint32_t id;
    long long seen;
    DAW_UI_TAPS_RESPONSE r;
    DAW_SCREEN_BAND_IMG img;
  } taps[DAW_SCREEN_BANDS];
  long long taps_tick;
  /* the reverbs' decays on screen (decay_view.c), by device: worked out
   * once a setting, as an image (kitty) */
  struct {
    uint32_t id;
    long long seen;
    DAW_UI_DECAY_RESPONSE r;
    DAW_SCREEN_BAND_IMG img;
  } decays[DAW_SCREEN_BANDS];
  long long decays_tick;
  /* the stereo imagers' bands on screen (widths_view.c), by device: as an
   * image (kitty) */
  struct {
    uint32_t id;
    long long seen;
    DAW_SCREEN_BAND_IMG img;
  } widths[DAW_SCREEN_BANDS];
  long long widths_tick;
  /* the frequency responses on screen (response_view.c), by device: worked
   * out once a setting, as an image (kitty) */
  struct {
    uint32_t id;
    long long seen;
    DAW_UI_RESPONSE_KEPT r;
    DAW_SCREEN_BAND_IMG img;
  } responses[DAW_SCREEN_BANDS];
  long long responses_tick;
  /* the arpeggiators' patterns on screen (steps_view.c), by device: worked
   * out once a setting, as an image (kitty) */
  struct {
    uint32_t id;
    long long seen;
    DAW_UI_STEPS st;
    DAW_SCREEN_BAND_IMG img;
  } steps[DAW_SCREEN_BANDS];
  long long steps_tick;
  long long mon_tick;

  DAW_ENGINE_STATE st;
  char msg[640];
  /* the last failure logged (daw_screen_fail), how often since */
  char fail_last[640];
  unsigned fail_repeats;
  /* the engine busy (its ring full): the driver's cycles then and since
   * when they haven't moved (ms), to tell a stopped driver */
  uint64_t busy_cycles;
  long long busy_ms;
  char save_over[4096];   /* the project a save was warned it'd replace */
  char opened_warn[8192]; /* what loading the one opened left to say */
  char import_ask[4096];  /* the file an import was warned about */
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

static inline void daw_screen_glyph(GCELL *cell, const char *str,
                                    const CTUI_CELL *style) {
  /* snprintf's cut, without its cost a cell */
  char *out = cell->g;
  const char *end = cell->g + sizeof cell->g - 1;

  while (*str && out < end) {
    *out++ = *str++;
  }

  *out = '\0';
  cell->st = *style;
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
static inline int daw_screen_left(const SCREEN *screen) {
  return screen->br_on ? BROWSER_W + 1 : 0;
}

#endif
