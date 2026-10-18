#ifndef DAW_PLUGINS_H
#define DAW_PLUGINS_H

/* The VST3 plugins this run knows (the user's call, d6c: the cache now,
 * the rest behind): at start the cache's classes become device types at
 * once (no helper run: projects naming them load), then a scan behind it
 * runs the helper on what's new or changed, its classes added when the
 * UI next polls. One set for the process, the UI side's. Also the hosts
 * a bridged device needs (vst3host.h): one live, one offline. */

#include <stdint.h>

#include "engine/model.h"
#include "engine/plan.h"
#include "engine/stream.h"
#include "vst3scan.h"

/* the helper found, the cache's types added (none: 0 -- no helper, or
 * nothing cached yet). Again after daw_plugins_fini, a fresh start */
int daw_plugins_init(void);
/* the scan behind: a thread (0 if one couldn't start, or none's needed:
 * no helper) */
int daw_plugins_rescan(void);
/* whether it's still going */
int daw_plugins_scanning(void);
/* the UI's tick: a scan finished is taken -- its new classes added as
 * types, its list the one shown. 1 if anything changed */
int daw_plugins_poll(void);
/* the scan's end awaited (a command line's, a test's), then polled */
void daw_plugins_wait(void);
/* what's known: every bundle, its classes and failures */
const DAW_VST3_PLUGINS *daw_plugins_list(void);
/* the types added and the threads stopped; the helpers bridged devices
 * started must be gone first */
void daw_plugins_fini(void);

/* a host's bridge filled in (bridge_open / bridge_close / bridge_user):
 * live with a block's length as the deadline, or offline (an export, a
 * render) */
void daw_plugins_bridge(DAW_HOST *h, int offline);
/* the last bridge's failure there ("" none) */
const char *daw_plugins_error(int offline);

/* the devices added fresh (bridge.h: a plugin just put on a chain) given
 * their plugin's own values and state, read from the instances the plan
 * made: the model then holds the plugin's patch, not the scan's
 * defaults. The number taken */
int daw_plugins_adopt(DAW_PROJECT *p, const DAW_PLAN *pl);

/* the plugins' states kept (d6c3): each bridged instance of pl whose
 * helper still answers gives its state to its device's data -- with
 * all, every one (a save's: the project's states are its plugins' now),
 * else only those the next plan won't keep (their device gone from p, or
 * given other data: a removal, a restart), so an undo brings a device
 * back as it was. The number taken */
int daw_plugins_keep(DAW_PROJECT *p, const DAW_PLAN *pl, int all);
/* d's alone (a preset's save); 0 if its instance didn't give it */
int daw_plugins_keep_device(DAW_DEVICE *d, const DAW_PLAN *pl);

/* the placeholders (missing.h) whose VST3 is installed now become it
 * (d6c4): a .dawproject's, its state a .vstpreset's chunks, or one a
 * project kept (d6c3: its .vst3state); in place, its bypass and
 * sidechains kept, fresh -- the instance starts from the state and its
 * values are read back (daw_plugins_adopt). Not an edit: on a project
 * just opened. A line in report for each state that wouldn't read (the
 * plugin starts from its own patch). The number loaded */
int daw_plugins_resolve(DAW_PROJECT *p, char *report, size_t cap);

typedef enum {
  DAW_PLUGIN_NONE,    /* not a plugin, or not in pl */
  DAW_PLUGIN_RUNNING, /* its helper answering */
  DAW_PLUGIN_FAILED,  /* it didn't load (daw_plugins_error says why) */
  DAW_PLUGIN_CRASHED, /* its helper's gone: silent until restarted */
} DAW_PLUGIN_STATUS;

/* how d's instance in pl is, and the latency it reports (frames; NULL
 * not asked) */
DAW_PLUGIN_STATUS daw_plugins_status(const DAW_DEVICE *d, const DAW_PLAN *pl,
                                     uint32_t *latency);

/* d played by a new instance from the state it last gave (its data a
 * copy, so the next plan won't keep the old one): a crashed or hung
 * plugin started again. Not an edit (the model's the same); the caller
 * installs the song. 0 out of memory or not a plugin */
int daw_plugins_restart(DAW_PROJECT *p, DAW_DEVICE *d);

#endif
