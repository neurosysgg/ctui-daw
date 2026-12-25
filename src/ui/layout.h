#ifndef DAW_UI_LAYOUT_H
#define DAW_UI_LAYOUT_H

#include "engine/automation.h"
#include "engine/model.h"

/* Where a chain's devices go on the screen (no drawing: screen.c draws
 * it, the suites check it). Devices side by side, left to right, each a
 * framed panel of knob slots -- DAW_UI_SLOT_W x DAW_UI_SLOT_H cells: the
 * name, the knob (two rows), its value -- in up to knob_rows rows, as
 * many columns as that takes, a new column for each of the type's
 * groups. A rack is Ableton's: a strip down its left edge (its switch,
 * what folds it, what shows its list and its knobs, its name upright),
 * its own part framed if shown -- its chain list (a row each: the name, M
 * and S; a drum rack's pads) and its own knobs (the macros, the selector)
 * --, then the devices of the chain it shows on the same rows as the
 * rack's own, a bracket closing it; racks in racks the same way, so
 * nothing moves down however deep. Coordinates are cells of the chain
 * area, from its top left. */

#define DAW_UI_SLOT_W 8
#define DAW_UI_SLOT_H 4
#define DAW_UI_LIST_W 14 /* a rack's chain list, inside its frame */
/* a drum rack's pads in place of the list: 4 a row, the lowest notes at
 * the bottom (Ableton's grid), a pad's name and its note */
#define DAW_UI_PAD_W 7
#define DAW_UI_PAD_H 2
#define DAW_UI_PADS_X 4
#define DAW_UI_PAD_ROWS 8
#define DAW_UI_PANELS 64
#define DAW_UI_SLOTS 512
#define DAW_UI_GROUPS 16 /* a panel's named sections */
/* a modulation matrix's table (device.h's DAW_MOD_MATRIX): a column of
 * rows this wide, a row a line -- its source, its destination, its
 * amount -- under a heading line */
#define DAW_UI_MOD_W 32
#define DAW_UI_MOD_SRC_X 1 /* from the column's left; an arrow after it */
#define DAW_UI_MOD_SRC_W 8
#define DAW_UI_MOD_DST_X 12
#define DAW_UI_MOD_DST_W 9
#define DAW_UI_MOD_AMT_X 22
#define DAW_UI_MOD_AMT_W 10
#define DAW_UI_VIEWS 16
/* a folded panel (DAW_DEVICE.folded) or group: a column this wide, its
 * name upright down the middle (Ableton's folded device) */
#define DAW_UI_FOLD_W 3
/* between a panel's groups: a column, a thin line down it (its first
 * group's has none before it) */
#define DAW_UI_GROUP_GAP 1
/* a rack's strip: the bracket's column, then its switch (DAW_UI_STRIP_POWER),
 * its fold, its list's and its knobs' toggles a row each, its name upright
 * below them; a column after it before what's inside */
#define DAW_UI_STRIP_W 2
/* a device's handle, dragged to move it: this far along its title, past
 * its switch (a folded one's and a rack's strip's at their foot) */
#define DAW_UI_HANDLE_X 2
enum {
  DAW_UI_STRIP_POWER,
  DAW_UI_STRIP_FOLD,
  DAW_UI_STRIP_LIST,
  DAW_UI_STRIP_KNOBS,
  DAW_UI_STRIP_NAME
};

typedef struct {
  DAW_DEVICE *dev; /* NULL: the chain's mixer (mixer) */
  DAW_MIXER *mixer;
  int depth;  /* racks it is inside */
  int folded; /* to its title: DAW_UI_FOLD_W wide, no knobs, no chain */
  int row, col, w, h;
  /* a rack's: the chain shown (its index), NULL for a device or a rack
   * without chains; its own part's frame from own_col, own_w across (0:
   * hidden), its list (list: shown) and its knobs (knobs: shown) inside;
   * a device's own_w is its w */
  DAW_CHAIN *shown;
  int chain;
  int own_col, own_w;
  int list, knobs;
  /* a rack whose shown chain is empty: a "[+]" there (DAW_UI_PLUS_W
   * across, its middle row the "+") adding into it, -1 none */
  int plus_col;
  /* a drum rack's grid: its first note (bottom left) and rows; 0 rows
   * for any other panel */
  int pad_lo, pad_rows;
  /* a device whose type names groups (VST3's units): where each starts
   * (its first column, the panel's bottom border naming it) and its
   * columns; every group starts a column of its own -- a folded one
   * (DAW_DEVICE.folded_groups) DAW_UI_FOLD_W wide, without its knobs --,
   * DAW_UI_GROUP_GAP before each but the first */
  struct {
    uint32_t group;
    int col, w;
    int folded;
  } groups[DAW_UI_GROUPS];
  int n_groups;
  /* a matrix's sources drawn in their groups (a knob slot's cells each,
   * the group's first): device.h's sources[v], where -- or (pic >= 0, v
   * -1) the type's pictures[pic], or (mod > 0, d13b) a rack's modulator
   * mod - 1 in its group, or (add) the cell after them adding modulator
   * mod - 1 (a rack's first not in use); w, h cells a wide picture takes
   * (device.h's cols; 0 a knob slot's) */
  struct {
    int v, pic, row, col;
    int mod, add;
    int w, h;
  } views[DAW_UI_VIEWS];
  int n_views;
  /* its table: the heading's row, the first column's left, the columns */
  int mod_row, mod_col, mod_cols;
} DAW_UI_PANEL;

/* what a slot is: a knob (a fader for a mixer's volume), or a part of a
 * matrix's row -- a line DAW_UI_MOD_*_W wide, its parameter the row's
 * source, destination or amount --, or a picture's handle (device.h's
 * DAW_PICTURE.handles): a mark on a track w columns across and h rows
 * down, drawn by its picture, set where the pointer is along it */
typedef enum {
  DAW_UI_SLOT_KNOB,
  DAW_UI_SLOT_MOD_SRC,
  DAW_UI_SLOT_MOD_DST,
  DAW_UI_SLOT_MOD_AMT,
  DAW_UI_SLOT_HANDLE,
} DAW_UI_SLOT_KIND;

typedef struct {
  int panel;
  uint32_t param; /* the index into its device type's params */
  int row, col;
  int h; /* rows: DAW_UI_SLOT_H, a mixer's fader the panel's height */
  DAW_UI_SLOT_KIND kind;
  int w;      /* columns; 0 a knob's DAW_UI_SLOT_W */
  int row_of; /* a matrix part's: its row (0..15) */
  /* a handle's track: the plain values at its first and last column (its
   * bottom and top row, axis 1), by their logs or not; pair the offset to
   * the slot of its node's other axis (an EQ's frequency and gain: a
   * press, a drag move both), 0 none; node: an EQ's node's (grabbed where
   * it's pressed, not put at the pointer); draw: a graphic EQ's band's (a
   * drag across its neighbours sets each it passes) */
  float lo, hi;
  int log;
  int axis, pair, node, draw;
} DAW_UI_SLOT;

static inline int daw_ui_slot_w(const DAW_UI_SLOT *slot) {
  return slot->w ? slot->w : DAW_UI_SLOT_W;
}

/* a knob or a handle: a parameter of its own the menus, the matrix and the
 * macros take as a knob's */
static inline int daw_ui_slot_knob(const DAW_UI_SLOT *slot) {
  return slot->kind == DAW_UI_SLOT_KNOB || slot->kind == DAW_UI_SLOT_HANDLE;
}

/* a handle's place along its track for the `value`: 0 its first column,
 * w - 1 its last (fractional, clamped; axis 1: its bottom row, h - 1 its
 * top); and the value at x */
double daw_ui_handle_x(const DAW_UI_SLOT *slot, float value);
float daw_ui_handle_value(const DAW_UI_SLOT *slot, double x);

typedef struct {
  DAW_UI_PANEL panel[DAW_UI_PANELS];
  int n_panels;
  DAW_UI_SLOT slot[DAW_UI_SLOTS];
  int n_slots;
  int w, h; /* the whole chain's cells */
  /* a "+" after the devices (before the mixer: DAW_UI_PLUS_W columns, its
   * middle row the "+"), -1 none */
  int plus_col;
} DAW_UI_LAYOUT;
#define DAW_UI_PLUS_W 3

/* which of rack's chains is shown (an index, clamped by the layout) */
typedef int (*DAW_UI_SHOWN)(void *user, const DAW_DEVICE *rack);

/* with_mixer: a "+" after the devices (adding one), then the chain's own
 * mixer, a panel of a
 * volume fader (DAW_UI_MIXER_VOLUME), a pan knob (DAW_UI_MIXER_PAN) and
 * a knob for each of its sends, bit k of `sends` send k (d5b; a track's
 * to the project's returns it reaches). A drum rack's pad or return shown gets
 * one too, inside the rack after its devices (a pad's sends to the rack's
 * returns), and the rack lists its returns under its pads. */
void daw_ui_layout(DAW_UI_LAYOUT *layout, DAW_CHAIN *the_chain, int knob_rows,
                   DAW_UI_SHOWN shown, void *user, int with_mixer,
                   uint32_t sends);

/* a mixer's slots' params: volume in dB (-60 is silence), pan, then send
 * k as DAW_UI_MIXER_SEND + k (dB, -60 off) */
enum {
  DAW_UI_MIXER_VOLUME = DAW_MIXER_VOLUME,
  DAW_UI_MIXER_PAN = DAW_MIXER_PAN,
  DAW_UI_MIXER_SEND = DAW_MIXER_SEND
};
#define daw_ui_mixer_params daw_mixer_params
#define daw_ui_send_param daw_mixer_params[DAW_MIXER_SEND]

/* what a knob shows: the short name, else the name */
const char *daw_ui_label(const DAW_PARAM_INFO *info);

/* a plugin's panel (decided, d6c2: Ableton's Configure): the
 * knobs are the parameters picked (DAW_DEVICE.shown), or -- not
 * configured yet -- all of them for a plugin of DAW_UI_CONFIGURE_ALL or
 * fewer, none for a bigger one (its list picks them) */
#define DAW_UI_CONFIGURE_ALL 32
/* whether parameter i could be a knob (not hidden, not an editor's) */
int daw_ui_knobbable(const DAW_DEVICE *device, uint32_t i);
/* a plugin device's knobs, in order, into out (cap at most); their count */
int daw_ui_plugin_knobs(const DAW_DEVICE *device, uint32_t *out, int cap);

/* slot i's parameter and its value, a device's or a mixer's */
const DAW_PARAM_INFO *daw_ui_slot_info(const DAW_UI_LAYOUT *layout, int i);
float daw_ui_slot_value(const DAW_UI_LAYOUT *layout, int i);
/* sets it in the model (clamped): 0 unchanged, 1 a device's parameter
 * (daw_engine_param takes it live), 2 the song must be built again (a
 * mixer's, a rack's selector: applied when a plan is built) */
int daw_ui_slot_set(const DAW_UI_LAYOUT *layout, int i, float value);
/* a mixer's volume in dB <-> its gain */
float daw_ui_gain_db(float gain);
float daw_ui_db_gain(float db);

typedef enum {
  DAW_UI_HIT_NONE,
  DAW_UI_HIT_SLOT,  /* index: the slot's */
  DAW_UI_HIT_POWER, /* a panel's on/off at its title's start */
  DAW_UI_HIT_PANEL, /* anywhere else on a panel */
  DAW_UI_HIT_CHAIN, /* index: a rack's chain, by its name */
  DAW_UI_HIT_MUTE,  /* index: the chain whose M */
  DAW_UI_HIT_SOLO,
  DAW_UI_HIT_PAD,        /* index: a drum rack's pad, by its note */
  DAW_UI_HIT_RETURN,     /* index: a drum rack's return, under its pads */
  DAW_UI_HIT_RETURN_PRE, /* index: the same, its Pre / Post at its end */
  DAW_UI_HIT_SOURCE,     /* index: a matrix's source view (sources[v]) */
  DAW_UI_HIT_PICTURE,    /* index: the type's pictures[index] */
  DAW_UI_HIT_PLUS,       /* the "+" after the devices; a panel's (a rack's
                          * empty chain's) into its chain */
  DAW_UI_HIT_TITLE,      /* a device's top edge past its switch, or all of a
                          * folded one: what folds it */
  DAW_UI_HIT_GROUP,      /* index: the type's group, by its name in the bottom
                          * edge or anywhere on its folded column */
  DAW_UI_HIT_MODULATOR,  /* index: a rack's modulator, by its view (d13b) */
  DAW_UI_HIT_MOD_ADD,    /* index: the modulator its "+ Mod" adds */
  DAW_UI_HIT_FOLD,       /* a rack's strip: its fold */
  DAW_UI_HIT_RACK_LIST,  /* a rack's strip: its list shown or hidden */
  DAW_UI_HIT_RACK_KNOBS, /* a rack's strip: its own knobs shown or hidden */
} DAW_UI_HIT_KIND;

typedef struct {
  DAW_UI_HIT_KIND kind;
  int panel, index;
} DAW_UI_HIT;

/* whether a rack shows its chain list (a drum rack's pads) and its own
 * knobs: DAW_DEVICE.show_list / show_knobs, or when those say nothing,
 * the list for more than one chain (a drum rack's pads always), the knobs
 * when they have something to say -- a macro mapped, a modulator in use,
 * a knob away from its default */
int daw_ui_rack_list(const DAW_DEVICE *rack);
int daw_ui_rack_knobs(const DAW_DEVICE *rack);

/* what's at the chain area's cell (row, col); the innermost panel; of the
 * handles sharing a track, the nearest */
DAW_UI_HIT daw_ui_hit(const DAW_UI_LAYOUT *layout, int row, int col);

/* d's panel, -1 when it isn't laid out */
int daw_ui_panel_of(const DAW_UI_LAYOUT *layout, const DAW_DEVICE *device);
/* c's device at index from dragged to column col: the index it'd take --
 * the place of the device there, the nearest it can go to among its own
 * kind; from: it stays --, and in *mark the column a line shows it at */
size_t daw_ui_drop(const DAW_UI_LAYOUT *layout, const DAW_CHAIN *chain,
                   size_t from, int col, int *mark);

/* a drum rack's pad on note: its chain's index, -1 none */
int daw_ui_pad_chain(const DAW_DEVICE *rack, int note);
/* the pad at a grid cell (gx 0..3 from the left, gy rows from the top)
 * of `panel`: its note */
int daw_ui_pad_note(const DAW_UI_PANEL *panel, int gx, int gy);

/* --- editing ------------------------------------------------------------ */

/* the effects a chain can take, in the registry's order (the effect
 * rack among them): how many went into out */
#define DAW_UI_PICK_MAX 96
int daw_ui_effects(const DAW_DEVICE_TYPE **out, int cap);

/* the instruments a track without one can take at its head (the
 * synth, FM, the granular, the External Instrument, the instrument
 * rack, the drum rack: what needs no file) */
int daw_ui_instruments(const DAW_DEVICE_TYPE **out, int cap);
/* the MIDI effects (d11), in the registry's order, then the MIDI Effect
 * Rack: how many into out */
int daw_ui_midi_effects(const DAW_DEVICE_TYPE **out, int cap);
/* where a MIDI effect goes in `chain`: past the ones at its head, before its
 * instrument */
size_t daw_ui_midi_end(const DAW_CHAIN *chain);
/* whether `chain` plays notes: a MIDI track's, an instrument or drum
 * rack's chain (not its returns) -- what MIDI effects can go into */
int daw_ui_takes_notes(DAW_PROJECT *project, DAW_CHAIN *chain);
/* whether `chain` is a MIDI Effect Rack's chain: MIDI effects only (d11b) */
int daw_ui_midi_chain(DAW_PROJECT *project, DAW_CHAIN *chain);
/* whether `chain` starts with an instrument (or an instrument rack),
 * past its MIDI effects */
int daw_ui_has_instrument(const DAW_CHAIN *chain);

/* d's first aux input's route (its bus in *bus), NULL if it has none */
DAW_ROUTE *daw_ui_route(DAW_DEVICE *device, uint32_t *bus);
const DAW_TRACK *daw_ui_track_by_id(const DAW_PROJECT *project, uint32_t id);
/* the sidechain source after the one with id `from` (0 none): the
 * tracks in order but `own` (the device's track's index, -1 the
 * master's) and the returns (they play after every send: none keys),
 * then none again */
uint32_t daw_ui_route_next(const DAW_PROJECT *project, uint32_t from, int own);

/* --- knobs -------------------------------------------------------------- */

/* a parameter's value after a drag of dy px (up is negative) from where
 * its knob's travel was norm0: range px for the whole travel, ten times
 * that with fine (shift) */
float daw_ui_drag(const DAW_PARAM_INFO *info, double norm0, int dy, int range,
                  int fine);
/* a step up (dir 1) or down (-1): a whole one for a discrete parameter,
 * else 1 % of the travel (0.1 % fine) */
float daw_ui_step(const DAW_PARAM_INFO *info, float value, int dir, int fine);
/* a level as cols cells of eighths blocks ("███▌  "), into buf (UTF-8) */
void daw_ui_bar(char *buf, size_t cap, double norm, int cols);

#endif
