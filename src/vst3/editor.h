#ifndef DAW_VST3_EDITOR_H
#define DAW_VST3_EDITOR_H

/* A plugin's own editor (d6d; notes/daw.md "d6+: the calls",
 * 4: the helper's X11 window, through XWayland, floating -- the only
 * window type the plugins here draw into): the controller's "editor"
 * view attached to a top-level window of the helper's (an xcb one, the
 * plugin embedding its own in it), the window given the plugin's size
 * (fixed, a dialog for the window manager: floated at its own size)
 * and the plugin's IPlugFrame -- resizeView -- with VST3's Linux run loop
 * on it (IRunLoop, runloop.h: the process's, served from the helper's
 * main loop; what the editor's plugin left registered through the frame
 * goes with it). The helper's main thread's, as the controller is.
 * Windows' is editor_win.c: an HWND, no run loop (a plugin's messages
 * come through the helper's own). */

#include <stdint.h>

#include "host.h"

typedef struct DAW_VST3_EDITOR DAW_VST3_EDITOR;

/* ctl's editor in a window titled title, shown; NULL with why in err (no
 * editor, no X11 view, no X display) */
DAW_VST3_EDITOR *
daw_vst3_editor_open(struct Steinberg_Vst_IEditController *controller,
                     const char *title, char *err, size_t cap);
/* the view removed, the window gone, the plugin's fds and timers let go */
void daw_vst3_editor_close(DAW_VST3_EDITOR *editor);

/* the window (its X id, its HWND) and its size now */
uint32_t daw_vst3_editor_window(const DAW_VST3_EDITOR *editor);
/* mapped again and on top: asked to show one that's already open */
void daw_vst3_editor_raise(DAW_VST3_EDITOR *editor);
void daw_vst3_editor_size(const DAW_VST3_EDITOR *editor, int *w, int *h);

/* its window's connection: what to wait on (Linux only) */
int daw_vst3_editor_fd(const DAW_VST3_EDITOR *editor);
/* after the wait: the window's events. 0 once the window was closed (its
 * close button: the caller closes the editor) */
int daw_vst3_editor_dispatch(DAW_VST3_EDITOR *editor);

#endif
