#ifndef DAW_VST3_RUNLOOP_H
#define DAW_VST3_RUNLOOP_H

/* VST3's Linux run loop (IRunLoop: the fds and timers a plugin's main
 * thread runs on), one a process -- the helper's main loop serves it,
 * an editor open or not. A plugin finds it two ways: on the host's
 * context (IPluginFactory3::setHostContext, the host application asked
 * for IRunLoop: Serum 2 won't run without it) and on an editor's frame
 * (IPlugFrame, VST3's usual way; d6d). The frame's is a loop of its own
 * over the same tables, so what an editor's plugin registered and didn't
 * unregister goes with the editor. The main thread's. */

#include <poll.h>

#include "host.h"

typedef struct DAW_VST3_LOOP DAW_VST3_LOOP;

/* the host context's: what the process's plugin registers outside an
 * editor */
struct Steinberg_Linux_IRunLoop *daw_vst3_loop(void);

/* a loop handed out with an object of the host's (an editor's frame):
 * asked for anything but IRunLoop, it answers as outer does */
DAW_VST3_LOOP *daw_vst3_loop_new(struct Steinberg_FUnknown *outer);
struct Steinberg_Linux_IRunLoop *daw_vst3_loop_iface(DAW_VST3_LOOP *loop);
/* what was registered through `loop` and is still there let go, `loop` freed */
void daw_vst3_loop_free(DAW_VST3_LOOP *loop);

/* what to wait on: the plugin's fds into `poll_fd` (at most max; their number),
 * and *timeout (ms, -1 none) lowered to the next timer's */
int daw_vst3_loop_poll(struct pollfd *poll_fd, int max, int *timeout);
/* after the wait (`poll_fd`, `count` as poll gave them back): the fds that
 * are ready and the timers that are due, told */
void daw_vst3_loop_dispatch(const struct pollfd *poll_fd, int count);
/* every handler let go: before the module that made them is unloaded */
void daw_vst3_loop_reset(void);

/* timers registered now (the suites') */
int daw_vst3_loop_timers(void);

#endif
