#ifndef DAW_VST3_SCAN_H
#define DAW_VST3_SCAN_H

/* What a bundle holds, as `ctui-daw-vst3 scan BUNDLE` prints it: each
 * audio class instantiated once for its buses, parameters and units.
 *
 *   {"ctui-daw-vst3": "scan", "version": 1, "bundle": "...",
 *    "vendor": "...",
 *    "classes": [{"cid": "32 hex digits", "name", "vendor", "version",
 *       "sdk", "sub": "Instrument|Synth",
 *       "inputs": [{"name", "aux": 0|1, "channels", "active": 0|1}],
 *       "outputs": [...], "events": event input buses,
 *       "params": [{"id", "title", "short", "units", "steps", "default",
 *         "unit", "flags"}],
 *       "units": [{"id", "parent", "name"}],
 *       "midi": [[channel, controller, parameter id], ...]}
 *     -- or {"cid", "name", ..., "error": "why it wouldn't be made"}]}
 *
 * A bundle that won't load: {"ctui-daw-vst3": "scan", "bundle",
 * "error"}. */

#include "json/buf.h"

/* the scan's JSON into `buf`; 0 if the module wouldn't load (`buf` holds the
 * error object then). flush (NULL: none) is called with `buf` after each
 * class, and may empty it: a long scan (LSP's 198 classes take ~17 s)
 * shows it's alive as it goes */
int daw_vst3_scan(const char *bundle, CTUI_BUF *buf,
                  void (*flush)(CTUI_BUF *buf, void *ctx), void *ctx);

#define DAW_VST3_SCAN_VERSION 3

#endif
