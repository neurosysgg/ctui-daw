#ifndef DAW_PRESET_H
#define DAW_PRESET_H

#include <stddef.h>

#include "engine/model.h"

/* Presets (d2g; decided: JSON by parameter id): a device saved
 * and loaded -- an effect's or an instrument's knobs, or a whole rack
 * with its chains, their devices, zones and mixers, its macros and what
 * they're mapped to (Ableton's .adg). The device written here is what
 * the project file (d3) writes for each of its devices.
 *
 *   {"ctui-daw": "preset", "version": 1, "device": {
 *     "type": "daw.synth", "bypass": true,
 *     "params": {"9": 1200, ...},             by id, plain values
 *     "keymap": {"source": "sfz", "path": "...", "name": "..."},
 *     "chains": [{"name": "...", "volume": 1, "pan": 0, "mute": false,
 *                 "solo": false, "keys": [0, 127], "velocity": [0, 1],
 *                 "selector": [0, 127], "play": -1, "choke": 0,
 *                 "devices": [...]}],
 *     "macros": [{"macro": 1, "device": [0, 1], "param": 9,
 *                 "min": 200, "max": 2000}]}}
 *
 * A macro's target is a path from its rack: chain, device, chain,
 * device, ... ([] the rack's own selector). Hidden parameters (a
 * controller's state) and sidechain routes aren't saved; a parameter
 * the file doesn't name keeps its default, an id the type doesn't know
 * is skipped (a newer version's). */

/* `device` as a preset's text (malloc'd); NULL out of memory */
char *daw_preset_text(const DAW_DEVICE *device);

/* the preset in text built into `chain` at index at (clamped to its
 * end): its keymaps from the project when it has them (the same source),
 * else loaded (SFZ, a folder, a file; samples' heads of head frames).
 * The device, or NULL with the reason in err (a type unknown here, a
 * keymap that won't load, broken JSON). */
DAW_DEVICE *daw_preset_build(DAW_PROJECT *project, DAW_CHAIN *chain, size_t at,
                             const char *text, uint64_t head, char *err,
                             size_t errlen);

/* the preset's device type ("daw.synth"), into type; 0 if it isn't one */
int daw_preset_type(const char *text, char *type, size_t cap);

/* the folder presets live in: $XDG_DATA_HOME/ctui-daw/presets, else
 * ~/.local/share/ctui-daw/presets; 0 without either */
int daw_preset_dir(char *out, size_t cap);

/* the factory presets' folder (d8c: FM's sounds): $CTUI_DAW_FACTORY,
 * else presets/ beside the binary; 0 when there's none */
int daw_preset_factory_dir(char *out, size_t cap);

/* the file dir/sub/<name>.json for a preset (the folders made), a name
 * being one file's; 0 with the reason in err */
int daw_preset_path(const char *dir, const char *sub, const char *name,
                    char *path, size_t cap, char *err, size_t errlen);

/* `device` saved as dir/<type>/<name>.json (the folders made), its path in
 * path; 0 with the reason in err */
int daw_preset_save(const DAW_DEVICE *device, const char *dir, const char *name,
                    char *path, size_t cap, char *err, size_t errlen);

/* a file's whole text (malloc'd), or NULL with the reason in err */
char *daw_preset_read(const char *path, char *err, size_t errlen);

#endif
