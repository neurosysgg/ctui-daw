#ifndef DAW_VST3HOST_H
#define DAW_VST3HOST_H

/* The DAW's side of a bridged plugin (engine/bridge.h): DAW_HOST's
 * bridge_open / bridge_close over ctui-daw-vst3 `host`. An instance gets
 * a block of its own both map, a control channel, and a helper started on
 * them (vst3link.h: each system's); its realtime wait spins a little, then
 * sleeps in slices, a helper that's gone told from one that's slow. */

#include <stddef.h>
#include <stdint.h>

#include "engine/bridge.h"
#include "engine/device.h"

typedef struct {
  char helper[4096]; /* the ctui-daw-vst3 binary */
  /* an export's, a test's: every block waited for (to a 30 s limit:
   * past it the helper's taken for hung, and killed), the plugins told
   * they process offline */
  int offline;
  /* live: of a block's own length, what a plugin may take before the
   * block goes without it (1: all of it) */
  double deadline;
  unsigned start_ms; /* loading a plugin, at most; 0: 30 s */
  /* live, the screen's (u1d): an open doesn't wait for its helper to
   * load -- the instance plays as one that doesn't answer (an effect
   * its input, an instrument silence) until daw_vst3_bridge_settle
   * finds it loaded */
  int behind;
  unsigned quit_ms; /* its helper ending once told to; 0: 2 s */
  /* the last open's failure */
  char error[256];
} DAW_VST3_HOST;

/* DAW_HOST's bridge_open / bridge_close, user a DAW_VST3_HOST */
DAW_BRIDGE *daw_vst3_bridge_open(void *user, const DAW_SETUP *setup,
                                 const void *data);
void daw_vst3_bridge_close(void *user, DAW_BRIDGE *bridge);
/* a bridge opened behind: 1 once its helper's loaded and the state and
 * the parameters are in (it plays from then on), 0 while it's still
 * loading, -1 if it won't (silent for good, why in its host's error).
 * The UI side's, asked until it isn't 0; nothing else asks its helper
 * before then (the calls below fail at once) */
int daw_vst3_bridge_settle(DAW_BRIDGE *bridge);

/* the instance's state as vst3proto.h's blob (malloc'd), or set from
 * one; the UI side's. 0 if the helper didn't answer (or refused) */
int daw_vst3_bridge_get_state(DAW_BRIDGE *bridge, void **blob, size_t *len);
int daw_vst3_bridge_set_state(DAW_BRIDGE *bridge, const void *blob, size_t len);
/* the state in two halves (u1e): asked now, taken later -- a save asks
 * every plugin first, then takes each, their helpers working side by
 * side. Ask: 0 if it can't be (loading, gone, not answering what it was
 * asked before). Take: the reply waited for until deadline
 * (daw_vst3_deadline's), the malloc'd blob into *blob; 0 if it didn't
 * come by then (dropped when it does) or wasn't one */
int daw_vst3_bridge_state_ask(DAW_BRIDGE *bridge);
int daw_vst3_bridge_state_take(DAW_BRIDGE *bridge, int64_t deadline,
                               void **blob, size_t *len);
/* ms from now, as the take's deadline */
int64_t daw_vst3_deadline(unsigned ms);

/* the plugin's parameters as its controller has them now -- after it
 * loaded, after a state -- as plain values into plain (the type's
 * order, n_params of them; one the plugin didn't report keeps its
 * value): what a device's model takes, not the scan's defaults (which
 * aren't a plugin's patch: Surge's and Dexed's are silent). The UI
 * side's; 0 if the helper didn't answer */
int daw_vst3_bridge_get_params(DAW_BRIDGE *bridge, const DAW_DEVICE_TYPE *type,
                               float *plain);

/* parameter index's plain value as the plugin writes it, its unit after
 * unless the text has it ("-6.0 dB"), into buf; asked once a value (kept
 * per parameter). Never waited for past a moment (u1e): a reply that's
 * slower is kept when it comes (the tick's daw_vst3_bridge_events reads
 * it), the parameter's last text given meanwhile. 0 if the plugin didn't
 * say, or hasn't yet: the caller's own text then. The UI side's */
int daw_vst3_bridge_text(DAW_BRIDGE *bridge, const DAW_DEVICE_TYPE *type,
                         uint32_t index, float plain, char *buf, size_t cap);
/* a text as the plugin reads it, into *plain; 0 if it isn't one */
int daw_vst3_bridge_parse(DAW_BRIDGE *bridge, const DAW_DEVICE_TYPE *type,
                          uint32_t index, const char *text, float *plain);

/* the plugin's own editor (d6d): shown in a window of the helper's,
 * titled title, or closed. Its size and X window when shown; 0 with why
 * in err (no editor, no X11 view, no display). The UI side's */
int daw_vst3_bridge_editor(DAW_BRIDGE *bridge, int show, const char *title,
                           int *w, int *h, uint32_t *window, char *err,
                           size_t cap);
/* whether it's shown (its window closed by the user: not, once the
 * event's read) */
int daw_vst3_bridge_editor_shown(const DAW_BRIDGE *bridge);

/* what the helper told unasked (vst3proto.h's DAW_VST3_EV_*): its kind,
 * a parameter's id and normalized value where it has them */
typedef struct {
  uint32_t kind;
  uint32_t id;
  double value;
} DAW_VST3_EVENT;
/* those that came, oldest first, into out (at most max; their number):
 * the UI's tick reads them */
int daw_vst3_bridge_events(DAW_BRIDGE *bridge, DAW_VST3_EVENT *out, int max);

/* the helper's pid (a test's: kill it), -1 none */
int daw_vst3_bridge_pid(const DAW_BRIDGE *bridge);

#endif
