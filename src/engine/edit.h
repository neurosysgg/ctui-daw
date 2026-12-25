#ifndef DAW_EDIT_H
#define DAW_EDIT_H

#include <stddef.h>
#include <stdint.h>

#include "model.h"

/* Undo (d3a; decided: reversible commands). Every edit of the
 * project is a command: daw_edit_begin, then the changes, then
 * daw_edit_end. A command is a list of steps, each with its inverse:
 *
 * - data: a region of the model touched before it changes (a device's
 *   parameters, a mixer, a flag, a route), or an array of plain
 *   elements (a rack's macro mappings, the learned controllers, a
 *   clip's notes) -- its bytes before, and at the command's end after;
 *   unchanged ones are dropped;
 * - structure: a device, a rack's chain, a track or a clip put in or
 *   taken out, a device grouped into a rack. Nothing taken out is
 *   freed while a command can bring it back: an undo puts the same
 *   object back (its id, so the engine keeps its instance), and the
 *   objects' pointers stay valid for the steps after them.
 *
 * Undo runs a command's steps backwards, each restoring its before;
 * redo forwards, each its after. A command begun with the same merge
 * key as the last one, touching the same things (a knob dragged), joins
 * it: one undo takes the whole drag back.
 *
 * The UI side's, as the model is; nothing here touches the engine (the
 * caller installs the song again after an undo). */

typedef struct DAW_HISTORY DAW_HISTORY;

/* the history of p's edits, at most limit commands kept (the oldest go);
 * NULL out of memory. Freed before the project. */
DAW_HISTORY *daw_history_new(DAW_PROJECT *project, size_t limit);
void daw_history_free(DAW_HISTORY *history);

/* a command named label ("Add EQ Eight"); merge 0 joins nothing. The
 * redo side is dropped once it changes anything. */
void daw_edit_begin(DAW_HISTORY *history, const char *label, uint64_t merge);
/* the command recorded: 1 if it changed anything, 0 if not (nothing to
 * undo, nothing kept) */
int daw_edit_end(DAW_HISTORY *history);
/* the command's changes so far undone and dropped (an edit that failed
 * half way) */
void daw_edit_cancel(DAW_HISTORY *history);

/* --- data: touched before it changes ----------------------------------- */

void daw_edit_touch(DAW_HISTORY *history, void *addr, size_t size);
/* d's parameters; a rack's with everything inside it (a macro moves
 * them) */
void daw_edit_touch_params(DAW_HISTORY *history, DAW_DEVICE *device);
/* an array of plain elements (*items, *len of them, *cap room; cap NULL
 * when there is no such field: exactly *len room) */
void daw_edit_touch_array(DAW_HISTORY *history, void *items, size_t *len,
                          size_t *cap, size_t elem);
/* every rack's macro mappings and modulators' routes, and the learned
 * controllers: what daw_project_prune and the mapping calls change */
void daw_edit_touch_mappings(DAW_HISTORY *history);
/* a string field (a chain's name) set to a copy of `text` (NULL: to NULL); 0
 * out of memory */
int daw_edit_name(DAW_HISTORY *history, char **field, const char *text);

/* --- structure ---------------------------------------------------------- */

/* a device of type id at index at of `chain` (daw_chain_insert); NULL as it */
DAW_DEVICE *daw_edit_insert(DAW_HISTORY *history, DAW_CHAIN *chain, size_t at,
                            const char *id);
/* the device at index at of `chain`, just put there by something else (a
 * preset, a sampler added), recorded; 0 if there's none */
int daw_edit_inserted(DAW_HISTORY *history, DAW_CHAIN *chain, size_t at);
/* the device at index at taken out of `chain` (and the mappings onto it
 * pruned); 0 if there's none */
int daw_edit_remove(DAW_HISTORY *history, DAW_CHAIN *chain, size_t at);
/* daw_chain_group's, recorded */
DAW_DEVICE *daw_edit_group(DAW_HISTORY *history, DAW_CHAIN *chain, size_t at);
/* the rack's chain at index at, just added, recorded */
int daw_edit_chain_added(DAW_HISTORY *history, DAW_DEVICE *rack, size_t at);
/* the rack's chain at index at taken out (the mappings onto what's in it
 * pruned); 0 if there's none */
int daw_edit_chain_remove(DAW_HISTORY *history, DAW_DEVICE *rack, size_t at);
/* where c's device at index at can move: *lo .. *hi, the indices of its own
 * part of the chain around it */
void daw_edit_device_range(const DAW_CHAIN *chain, size_t at, size_t *lo,
                           size_t *hi);
/* c's device at index from moved to index to, inside its own part of the
 * chain (MIDI effects, the instrument, audio effects; the plan's order):
 * 1 moved, 0 not */
int daw_edit_device_move(DAW_HISTORY *history, DAW_CHAIN *chain, size_t from,
                         size_t to);
/* a rack's return at index at (d5b), just added, recorded; taken out
 * (the sends into it are the caller's to move) */
int daw_edit_return_added(DAW_HISTORY *history, DAW_DEVICE *rack, size_t at);
int daw_edit_return_remove(DAW_HISTORY *history, DAW_DEVICE *rack, size_t at);
/* the project's track at index at, just added, recorded */
int daw_edit_track_added(DAW_HISTORY *history, size_t at);
/* the track at index at taken out (not a group with tracks in it) */
int daw_edit_track_remove(DAW_HISTORY *history, size_t at);
/* t's clip at index at, just added, recorded; taken out */
int daw_edit_clip_added(DAW_HISTORY *history, DAW_TRACK *track, size_t at);
int daw_edit_clip_remove(DAW_HISTORY *history, DAW_TRACK *track, size_t at);
/* t's take lane at index at, just added (daw_take_add), recorded; taken
 * out */
int daw_edit_take_added(DAW_HISTORY *history, DAW_TRACK *track, size_t at);
int daw_edit_take_remove(DAW_HISTORY *history, DAW_TRACK *track, size_t at);

/* --- undo and redo ------------------------------------------------------ */

/* the last command undone, or the last undone redone: its label, NULL
 * when there's none (or it couldn't be: out of memory) */
const char *daw_history_undo(DAW_HISTORY *history);
const char *daw_history_redo(DAW_HISTORY *history);
/* the label the next undo / redo would take, NULL none */
const char *daw_history_next_undo(const DAW_HISTORY *history);
const char *daw_history_next_redo(const DAW_HISTORY *history);
size_t daw_history_undos(const DAW_HISTORY *history);
size_t daw_history_redos(const DAW_HISTORY *history);

/* the project as it is now is the one saved */
void daw_history_saved(DAW_HISTORY *history);
/* whether it changed since (an undo back to it: not) */
int daw_history_dirty(const DAW_HISTORY *history);
/* it counts as changed whatever's undone: a project restored from an
 * autosave, which no file holds */
void daw_history_unsaved(DAW_HISTORY *history);
/* what the project is now, by the command it stands on: another value,
 * another project */
uint64_t daw_history_serial(const DAW_HISTORY *history);
/* a gesture's command open: the model in the middle of an edit */
int daw_history_busy(const DAW_HISTORY *history);

#endif
