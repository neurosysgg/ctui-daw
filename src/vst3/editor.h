#ifndef DAW_VST3_EDITOR_H
#define DAW_VST3_EDITOR_H

/* A plugin's own editor (d6d; ctui-wm's notes/daw.md "d6+: the calls",
 * 4: the helper's X11 window, through XWayland, floating -- the only
 * window type the plugins here draw into): the controller's "editor"
 * view attached to a top-level window of the helper's (an xcb one, the
 * plugin embedding its own in it), the window given the plugin's size
 * (fixed, a dialog for the window manager: floated at its own size)
 * and the plugin's IPlugFrame -- resizeView -- with VST3's Linux run loop
 * on it (IRunLoop: the fds and timers the plugin's GUI runs on, served
 * from the helper's main loop). The helper's main thread's, as the
 * controller is. */

#include <poll.h>
#include <stdint.h>

#include "host.h"

typedef struct DAW_VST3_EDITOR DAW_VST3_EDITOR;

/* ctl's editor in a window titled title, shown; NULL with why in err (no
 * editor, no X11 view, no X display) */
DAW_VST3_EDITOR *daw_vst3_editor_open(struct Steinberg_Vst_IEditController *ctl,
                                      const char *title, char *err, size_t cap);
/* the view removed, the window gone, the plugin's fds and timers let go */
void daw_vst3_editor_close(DAW_VST3_EDITOR *e);

/* the window (its X id) and its size now */
uint32_t daw_vst3_editor_window(const DAW_VST3_EDITOR *e);
void daw_vst3_editor_size(const DAW_VST3_EDITOR *e, int *w, int *h);

/* what to wait on: the fds into p (at most max; their number), and
 * *timeout (ms) lowered to the next timer's */
int daw_vst3_editor_poll(DAW_VST3_EDITOR *e, struct pollfd *p, int max,
                         int *timeout);
/* after the wait (p, n as poll gave them back): the window's events, the
 * plugin's fds that are ready and timers that are due. 0 once the window
 * was closed (its close button: the caller closes the editor) */
int daw_vst3_editor_dispatch(DAW_VST3_EDITOR *e, const struct pollfd *p, int n);

#endif
